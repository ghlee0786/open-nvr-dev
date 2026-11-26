// 이중화(PRD R7.1 · R7.2 · R7.3 · R7.10 1~5) — 한 프로세스 안에 노드 둘(A · B)과 증인(WitnessService)을 띄운다.
// 노드 사이 · 노드→증인 요청은 끊었다 이을 수 있는 중계(Gate)를 지난다. 시간 상수는 줄여서 쓴다(임대 2초 · 하트비트 0.2초).
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <thread>

#include "api/api_server.h"
#include "auth/auth.h"
#include "cluster/cluster_service.h"
#include "cluster/force_active.h"
#include "cluster/witness_service.h"
#include "db/database.h"
#include "nvrcore/time.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;
using cluster::State;
using namespace std::chrono_literals;

namespace {

constexpr const char* kSecret = "cluster-secret-1";
constexpr const char* kAdminPw = "Adm1n!pass";
constexpr int kLeaseMs = 2000, kHeartbeatMs = 200, kGraceMs = 500, kColdStartMs = 2000;

bool waitFor(const std::function<bool()>& cond, std::chrono::milliseconds timeout = 15s) {
  return nvr::test::waitUntil(cond, timeout);
}

// 조건이 window 동안 한 번도 깨지지 않는가(끝까지 지켜본다). "일어나지 않음" 을 보는 창이다.
bool holdsFor(const std::function<bool()>& cond, std::chrono::milliseconds window) {
  const auto until = std::chrono::steady_clock::now() + window;
  while (std::chrono::steady_clock::now() < until) {
    if (!cond()) return false;
    std::this_thread::sleep_for(10ms);
  }
  return cond();
}

std::string httpUrl(uint16_t port) { return "http://127.0.0.1:" + std::to_string(port); }

// 노드 사이 연결을 끊었다 이었다 하는 HTTP 중계. 끊긴 동안은 502 로 답한다(요청 실패와 같다).
class Gate {
 public:
  explicit Gate(uint16_t target) : target_(target) {
    auto forward = [this](const httplib::Request& req, httplib::Response& res) {
      if (cut) {
        res.status = 502;
        return;
      }
      httplib::Client cli("127.0.0.1", target_);
      cli.set_connection_timeout(5s);
      cli.set_read_timeout(15s);
      httplib::Headers h;
      if (req.has_header("X-NVR-Cluster-Secret"))
        h.emplace("X-NVR-Cluster-Secret", req.get_header_value("X-NVR-Cluster-Secret"));
      auto r = req.method == "GET" ? cli.Get(req.target, h) : cli.Post(req.target, h, req.body, "application/json");
      if (!r) {
        res.status = 502;
        return;
      }
      res.status = r->status;
      res.set_content(r->body, "application/json");
    };
    svr_.Get(".*", forward);
    svr_.Post(".*", forward);
    thread_ = std::thread([this] { svr_.listen("127.0.0.1", port_); });
    svr_.wait_until_ready();
  }
  ~Gate() {
    svr_.stop();
    thread_.join();
  }
  void retarget(uint16_t target) { target_ = target; }
  std::string url() const { return httpUrl(port_); }

  std::atomic<bool> cut{false};

 private:
  std::atomic<uint16_t> target_;
  uint16_t port_ = nvr::test::allocatePort();
  httplib::Server svr_;
  std::thread thread_;
};

// 증인 — 같은 witness.db · 포트로 다시 띄우면 재시작이다.
struct WitnessNode {
  std::filesystem::path dir;
  uint16_t port = nvr::test::allocatePort();
  std::unique_ptr<db::Database> db;
  std::unique_ptr<auth::AuthService> auth;
  std::unique_ptr<api::ApiServer> api;
  std::unique_ptr<cluster::WitnessService> svc;

  void up() {
    std::filesystem::create_directories(dir);
    db = db::Database::open(dir / "nvr.db");
    auth = std::make_unique<auth::AuthService>(*db, auth::AuthOptions{1000});
    api = std::make_unique<api::ApiServer>(*auth);
    svc = std::make_unique<cluster::WitnessService>(*api, cluster::WitnessConfig{dir / "witness.db", kSecret, kLeaseMs, kGraceMs});
    ASSERT_TRUE(api->start("127.0.0.1", port));
  }
  void down() {
    if (api) api->stop();
    svc.reset();
    api.reset();
    auth.reset();
    db.reset();
  }
  ~WitnessNode() { down(); }

  // 증인이 아는 임대(op=status) — 약속 만료까지 남은 시간을 본다.
  json lease() {
    httplib::Client cli("127.0.0.1", port);
    auto r = cli.Post("/api/v1/witness/lease", httplib::Headers{{"X-NVR-Cluster-Secret", kSecret}},
                      json{{"op", "status"}, {"node", "probe"}}.dump(), "application/json");
    return r && r->status == 200 ? json::parse(r->body) : json::object();
  }
};

// 노드 하나 — 각자 nvr.db(임시) · AuthService · ApiServer · ClusterService
struct Node {
  std::filesystem::path db_path;
  cluster::ClusterConfig cfg;
  uint16_t port = 0;
  std::unique_ptr<db::Database> db;
  std::unique_ptr<auth::AuthService> auth;
  std::unique_ptr<api::ApiServer> api;
  std::unique_ptr<cluster::ClusterService> cluster;
  std::atomic<int> promoted{0}, demoted{0}, fenced{0};
  std::mutex mu;
  std::vector<std::string> audits;
  auth::AuditEvent force_audit;

  // 띄울 때마다 상태 변화 횟수 · 감사를 새로 센다(다시 띄운 노드의 시험).
  void up() {
    promoted = demoted = fenced = 0;
    audits.clear();
    db = db::Database::open(db_path);
    auth = std::make_unique<auth::AuthService>(*db, auth::AuthOptions{1000});
    api = std::make_unique<api::ApiServer>(*auth);
    cluster = std::make_unique<cluster::ClusterService>(*db, *api, cfg);
    cluster->on_state_change = [this](State s) {
      if (s == State::Active) ++promoted;
      if (s == State::Standby) ++demoted;
      if (s == State::Fenced) ++fenced;
    };
    cluster->on_audit = [this](const auth::AuditEvent& e) {
      std::lock_guard lk(mu);
      audits.push_back(e.action);
      if (e.action == "cluster.force_active") force_audit = e;
    };
    ASSERT_TRUE(api->start("127.0.0.1", port));
    cluster->start();
  }
  // 프로세스가 죽은 것처럼 — 라우트가 this 를 쓰므로 ApiServer 를 먼저 멈춘다.
  void down() {
    if (api) api->stop();
    cluster.reset();
    api.reset();
    auth.reset();
    db.reset();
  }
  ~Node() { down(); }

  bool active() { return cluster && cluster->holdsLease(); }
  State state() { return cluster->state(); }
  bool audited(const std::string& action) {
    std::lock_guard lk(mu);
    return std::find(audits.begin(), audits.end(), action) != audits.end();
  }
  int64_t count(const std::string& table) {
    return db->query("SELECT COUNT(*) AS n FROM \"" + table + "\"")[0]["n"].get<int64_t>();
  }
  bool has(const std::string& table, const std::string& id) {
    return !db->query("SELECT id FROM \"" + table + "\" WHERE id = ?", {id}).empty();
  }
  std::vector<json> history() { return db->query("SELECT * FROM epoch_history ORDER BY epoch"); }
};

struct Reply {
  int status = 0;
  json body;
  std::string code() const { return body.is_object() && body.contains("error") ? body["error"].value("code", "") : ""; }
};

Reply call(uint16_t port, const std::string& method, const std::string& path, httplib::Headers headers = {},
           const std::string& body = {}) {
  httplib::Client cli("127.0.0.1", port);
  cli.set_connection_timeout(5);
  cli.set_read_timeout(15);
  auto r = method == "GET" ? cli.Get(path, headers) : cli.Post(path, headers, body, "application/json");
  Reply out;
  if (!r) return out;
  out.status = r->status;
  out.body = json::parse(r->body, nullptr, false);
  return out;
}

json camera(const std::string& id, const std::string& name) {
  return {{"id", id}, {"name", name}, {"host", "10.0.0.1"}, {"created_us", nvr::nowUs()}};
}

// 쓰기 가드 결과: 임대를 가진 Active 는 가드를 지나간다(이 시험에는 카메라 라우트가 없어 404), 아니면 503.
int writeStatus(Node& n) { return call(n.port, "POST", "/api/v1/cameras", {}, camera("cam-x", "x").dump()).status; }

class ClusterTest : public ::testing::Test {
 protected:
  void SetUp() override { ASSERT_EQ(kc_init(), KC_OK); }

  // A(priority 100) · B(priority 0) — 둘 다 member, 둘 다 standby 로 시작한다. 각 노드의 피어 · 증인 요청은 Gate 를
  // 지난다. start 면 띄운 뒤 A 가 찬 시동으로 Active 가 되기를 기다리고 admin 을 만들어 B 까지 복제한다.
  void makeNodes(int resync_threshold = 10000, bool start = true) {
    witness_.dir = dir_.path() / "w";
    ASSERT_NO_FATAL_FAILURE(witness_.up());
    a_.port = nvr::test::allocatePort();
    b_.port = nvr::test::allocatePort();
    to_a_ = std::make_unique<Gate>(a_.port);
    to_b_ = std::make_unique<Gate>(b_.port);
    wa_ = std::make_unique<Gate>(witness_.port);
    wb_ = std::make_unique<Gate>(witness_.port);
    auto config = [&](const char* id, uint16_t self, const Gate& peer, const Gate& witness, int priority) {
      cluster::ClusterConfig c;
      c.role = "member";
      c.node_id = id;
      c.node_name = id;
      c.self_url = httpUrl(self);
      c.media_url = "tcp://127.0.0.1:" + std::to_string(nvr::test::allocatePort());
      c.peers = {peer.url()};
      c.witness = witness.url();
      c.secret = kSecret;
      c.priority = priority;
      c.heartbeat_ms = kHeartbeatMs;
      c.lease_ms = kLeaseMs;
      c.grace_ms = kGraceMs;
      c.acquire_retry_ms = kHeartbeatMs;
      c.cold_start_wait_ms = kColdStartMs;
      c.resync_threshold = resync_threshold;
      return c;
    };
    a_.db_path = dir_.path() / "a" / "nvr.db";
    b_.db_path = dir_.path() / "b" / "nvr.db";
    std::filesystem::create_directories(a_.db_path.parent_path());
    std::filesystem::create_directories(b_.db_path.parent_path());
    a_.cfg = config("node-a", a_.port, *to_b_, *wa_, 100);
    b_.cfg = config("node-b", b_.port, *to_a_, *wb_, 0);
    if (!start) return;
    ASSERT_NO_FATAL_FAILURE(a_.up());
    ASSERT_NO_FATAL_FAILURE(b_.up());
    // B 의 표까지 A 에게 가 있어야 평상시다(증인 하나가 빠져도 임대가 이어진다).
    ASSERT_TRUE(waitFor([&] {
      return a_.active() && b_.state() == State::Standby && b_.cluster->epoch() == 1 &&
             b_.cluster->status()["vote"]["holder"] == "node-a";
    }));
    a_.auth->bootstrapAdmin(kAdminPw);  // users 에 쓰므로 B 로 복제된다(B 는 따로 만들지 않는다).
    ASSERT_TRUE(waitSynced());
  }

  bool waitSynced(std::chrono::milliseconds timeout = 15s) {
    return waitFor([&] { return b_.db->lastSeq() == a_.db->lastSeq(); }, timeout);
  }

  std::string login(Node& n) {
    std::string err;
    auto r = n.auth->login("admin", kAdminPw, "127.0.0.1", &err);
    return r ? r->first : std::string{};
  }

  nvr::test::TempDir dir_;
  WitnessNode witness_;
  std::unique_ptr<Gate> to_a_, to_b_, wa_, wb_;  // B→A · A→B · A→증인 · B→증인
  Node a_, b_;  // 중계보다 먼저 내린다(뒤에 선언)
};

TEST_F(ClusterTest, ReplicatesUpsertAndDelete) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  EXPECT_EQ(a_.cluster->epoch(), 1);
  EXPECT_EQ(b_.cluster->epoch(), 1);  // active 의 epoch 를 따른다
  ASSERT_TRUE(b_.has("users", a_.db->query("SELECT id FROM users WHERE username='admin'")[0]["id"].get<std::string>()));

  a_.db->upsert("users", {{"id", "u-1"}, {"username", "alice"}, {"display_name", "앨리스"}});
  a_.db->upsert("cameras", camera("cam-1", "정문"));
  ASSERT_TRUE(waitFor([&] { return b_.has("users", "u-1") && b_.has("cameras", "cam-1"); }));
  EXPECT_EQ(b_.db->query("SELECT display_name FROM users WHERE id='u-1'")[0]["display_name"], "앨리스");
  EXPECT_EQ(b_.db->query("SELECT name FROM cameras WHERE id='cam-1'")[0]["name"], "정문");

  a_.db->upsert("cameras", {{"id", "cam-1"}, {"name", "후문"}});
  ASSERT_TRUE(waitFor([&] { return b_.db->query("SELECT name FROM cameras WHERE id='cam-1'")[0]["name"] == "후문"; }));

  a_.db->remove("cameras", {{"id", "cam-1"}});
  a_.db->remove("users", {{"id", "u-1"}});
  ASSERT_TRUE(waitFor([&] { return !b_.has("users", "u-1") && !b_.has("cameras", "cam-1"); }));
  ASSERT_TRUE(waitSynced());
  // oplog 도 같은 seq · epoch 로 남는다.
  auto ea = a_.db->oplogAfter(0, 100), eb = b_.db->oplogAfter(0, 100);
  ASSERT_EQ(ea.size(), eb.size());
  for (size_t i = 0; i < ea.size(); ++i) {
    EXPECT_EQ(ea[i].seq, eb[i].seq);
    EXPECT_EQ(ea[i].epoch, eb[i].epoch);
  }

  ASSERT_TRUE(waitFor([&] { return b_.cluster->status()["replication"]["lag_seq"] == 0; }));
  auto st = b_.cluster->status();
  EXPECT_GT(st["replication"]["last_ok_us"].get<int64_t>(), 0);
  EXPECT_EQ(st["replication"]["source"], b_.cfg.peers[0]);
  EXPECT_EQ(st["replication"]["snapshots"], 0);
}

TEST_F(ClusterTest, ResyncsWithSnapshotWhenFarBehind) {
  ASSERT_NO_FATAL_FAILURE(makeNodes(5));
  b_.cluster->stop();
  for (int i = 0; i < 30; ++i) a_.db->upsert("cameras", camera("cam-" + std::to_string(i), "카메라"));
  a_.db->remove("cameras", {{"id", "cam-0"}});
  b_.cluster->start();
  ASSERT_TRUE(waitSynced());
  EXPECT_EQ(b_.count("cameras"), 29);
  EXPECT_FALSE(b_.has("cameras", "cam-0"));
  EXPECT_GE(b_.cluster->status()["replication"]["snapshots"].get<int>(), 1);

  // 스냅숏 뒤에도 oplog 로 이어 받는다.
  a_.db->upsert("cameras", camera("cam-new", "새 카메라"));
  ASSERT_TRUE(waitFor([&] { return b_.has("cameras", "cam-new"); }));
}

TEST_F(ClusterTest, StandbyRejectsWrites) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  auto r = call(b_.port, "POST", "/api/v1/cameras", {}, camera("cam-x", "x").dump());
  EXPECT_EQ(r.status, 503);
  EXPECT_EQ(r.code(), "not_active");
  EXPECT_EQ(writeStatus(a_), 404);
}

TEST_F(ClusterTest, ClusterRoutesNeedSecret) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  for (const char* path : {"/api/v1/cluster/heartbeat", "/api/v1/cluster/oplog?after=0", "/api/v1/cluster/snapshot"}) {
    auto wrong = call(a_.port, "GET", path, {{"X-NVR-Cluster-Secret", "wrong"}});
    EXPECT_EQ(wrong.status, 401) << path;
    EXPECT_EQ(wrong.code(), "unauthorized") << path;
    EXPECT_EQ(call(a_.port, "GET", path).status, 401) << path;
    EXPECT_EQ(call(a_.port, "GET", path, {{"X-NVR-Cluster-Secret", kSecret}}).status, 200) << path;
  }
  const json renew = {{"op", "renew"}, {"node", "node-x"}, {"epoch_seen", 99}};
  EXPECT_EQ(call(b_.port, "POST", "/api/v1/cluster/lease", {{"X-NVR-Cluster-Secret", "wrong"}}, renew.dump()).status, 401);
  // 계약 밖이던 승격 요청 라우트는 없앴다 — 임대는 증인 CAS 와 표(lease)로만 옮겨 간다.
  EXPECT_EQ(call(b_.port, "POST", "/api/v1/cluster/promote", {{"X-NVR-Cluster-Secret", kSecret}}).status, 404);
  EXPECT_EQ(b_.state(), State::Standby);

  auto hb = call(a_.port, "GET", "/api/v1/cluster/heartbeat", {{"X-NVR-Cluster-Secret", kSecret}}).body;
  EXPECT_EQ(hb["node"], "node-a");
  EXPECT_EQ(hb["epoch"], 1);
  EXPECT_EQ(hb["state"], "active");
  EXPECT_EQ(hb["oplog_seq"], a_.db->lastSeq());
  EXPECT_TRUE(hb["acked_seq"].is_number_integer());
  EXPECT_GT(hb["lease_remaining_ms"].get<int64_t>(), 0);
  EXPECT_LE(hb["lease_remaining_ms"].get<int64_t>(), kLeaseMs);
  EXPECT_FALSE(hb.contains("lease_until"));  // 장비 사이에 절대 시각을 비교하지 않는다(R7.2)
  EXPECT_TRUE(hb["versions"]["sw"].is_string());
  EXPECT_GE(hb["versions"]["schema"].get<int64_t>(), 31);
  EXPECT_EQ(hb["versions"]["proto"], "1.0");
  EXPECT_TRUE(hb["recording_digest"].is_array());
  EXPECT_TRUE(hb["camera_sessions"].is_object());
  EXPECT_EQ(hb["url"], a_.cfg.self_url);
  EXPECT_EQ(hb["media"], a_.cfg.media_url);

  auto log = call(a_.port, "GET", "/api/v1/cluster/oplog?after=0&limit=1", {{"X-NVR-Cluster-Secret", kSecret}}).body;
  ASSERT_EQ(log["entries"].size(), 1u);
  EXPECT_EQ(log["entries"][0]["seq"], 1);
  EXPECT_EQ(log["last_seq"], a_.db->lastSeq());
}

TEST_F(ClusterTest, LeaseVoteRejectsBadRequests) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  httplib::Headers h{{"X-NVR-Cluster-Secret", kSecret}};
  EXPECT_EQ(call(b_.port, "POST", "/api/v1/cluster/lease", h, json{{"op", "steal"}, {"node", "node-a"}}.dump()).status,
            400);
  EXPECT_EQ(call(b_.port, "POST", "/api/v1/cluster/lease", h, json{{"op", "renew"}, {"node", "node-b"}}.dump()).status,
            400);  // 자기 자신에게 표를 달라는 요청
  // 지금 기록({node-a, 1})이 아닌 노드의 갱신은 거절하고 기록을 그대로 돌려준다.
  auto r = call(b_.port, "POST", "/api/v1/cluster/lease", h,
                json{{"op", "renew"}, {"node", "node-x"}, {"epoch_seen", 1}}.dump());
  ASSERT_EQ(r.status, 200);
  EXPECT_FALSE(r.body["granted"].get<bool>());
  EXPECT_EQ(r.body["holder"], "node-a");
  EXPECT_EQ(r.body["epoch"], 1);
  EXPECT_GT(r.body["remaining_ms"].get<int>(), 0);
}

TEST_F(ClusterTest, NodesReportRoles) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitFor([&] { return a_.cluster->nodes()[1].role == "standby" && b_.cluster->nodes()[1].role == "active"; }));
  auto na = a_.cluster->nodes();
  ASSERT_EQ(na.size(), 2u);
  EXPECT_EQ(na[0].id, "node-a");
  EXPECT_EQ(na[0].url, a_.cfg.self_url);
  EXPECT_EQ(na[0].media, a_.cfg.media_url);
  EXPECT_EQ(na[0].role, "active");
  EXPECT_EQ(na[1].id, "node-b");
  EXPECT_EQ(na[1].url, a_.cfg.peers[0]);
  EXPECT_EQ(na[1].media, b_.cfg.media_url);
  auto nb = b_.cluster->nodes();
  EXPECT_EQ(nb[0].id, "node-b");
  EXPECT_EQ(nb[0].role, "standby");
  EXPECT_EQ(nb[1].id, "node-a");

  to_a_->cut = true;
  ASSERT_TRUE(waitFor([&] { return b_.cluster->nodes()[1].role == "unknown"; }));
  EXPECT_EQ(b_.cluster->nodes()[1].id, "node-a");  // 마지막으로 본 id 는 남긴다
}

// R7.10-1: priority 가 높은 노드도 standby 로 시작하고, 찬 시동에서 정확히 한 노드만 epoch +1 로 Active 가 된다.
TEST_F(ClusterTest, StartsStandbyAndColdStartElectsExactlyOne) {
  ASSERT_NO_FATAL_FAILURE(makeNodes(10000, false));
  ASSERT_NO_FATAL_FAILURE(a_.up());
  ASSERT_NO_FATAL_FAILURE(b_.up());
  EXPECT_EQ(a_.state(), State::Standby);
  EXPECT_EQ(b_.state(), State::Standby);
  EXPECT_FALSE(a_.active());
  EXPECT_EQ(writeStatus(a_), 503);

  // 두 노드가 같은 순간에 임대를 갖는 일이 한 번도 없어야 한다.
  std::atomic<bool> both{false}, done{false};
  std::thread watch([&] {
    while (!done) {
      if (a_.active() && b_.active()) both = true;
      std::this_thread::sleep_for(2ms);
    }
  });
  const bool one = waitFor([&] { return a_.active() || b_.active(); });
  const bool steady = holdsFor([&] { return a_.active() != b_.active(); }, std::chrono::milliseconds(kLeaseMs * 2));
  done = true;
  watch.join();
  ASSERT_TRUE(one);
  EXPECT_TRUE(steady);
  EXPECT_FALSE(both);
  // (epoch, oplog_seq, priority) 가 큰 A 만 시도한다.
  EXPECT_TRUE(a_.active());
  EXPECT_EQ(a_.cluster->epoch(), 1);
  EXPECT_EQ(a_.promoted, 1);
  EXPECT_EQ(b_.promoted, 0);
  EXPECT_TRUE(a_.audited("cluster.acquire"));
  auto h = a_.history();
  ASSERT_EQ(h.size(), 1u);
  EXPECT_EQ(h[0]["epoch"], 1);
  EXPECT_EQ(h[0]["node_id"], "node-a");
  EXPECT_EQ(h[0]["reason"], "bootstrap");
  EXPECT_EQ(witness_.lease()["holder"], "node-a");
  ASSERT_TRUE(waitFor([&] { return b_.cluster->epoch() == 1 && b_.state() == State::Standby; }));
}

// R7.10-2: A 정지 → B 가 임대 만료 뒤 epoch +1 로 승격, 승격 시각이 A 의 마지막 갱신 + L + Δ 이후다.
TEST_F(ClusterTest, PromotesWhenActiveStopsAndWitnessVisible) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  a_.down();
  // 증인의 약속 만료(= A 의 마지막 갱신을 받은 시각 + L + Δ)까지 남은 시간
  const auto t0 = std::chrono::steady_clock::now();
  const json held = witness_.lease();
  ASSERT_EQ(held["holder"], "node-a");
  const int64_t remaining = held["remaining_ms"].get<int64_t>();
  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0);
  EXPECT_GE(took.count(), remaining);
  EXPECT_EQ(b_.cluster->epoch(), 2);
  EXPECT_EQ(b_.db->epoch(), 2);
  EXPECT_EQ(b_.promoted, 1);
  EXPECT_EQ(b_.cluster->nodes()[0].role, "active");
  auto h = b_.history();
  ASSERT_FALSE(h.empty());
  EXPECT_EQ(h.back()["epoch"], 2);
  EXPECT_EQ(h.back()["node_id"], "node-b");
  EXPECT_EQ(h.back()["reason"], "failover");
  EXPECT_EQ(h.back()["prev_node"], "node-a");
  EXPECT_EQ(h.back()["start_seq"], b_.db->lastSeq());  // 승격 순간의 마지막 seq

  // 쓰기 가드가 풀렸고, 새 쓰기는 epoch 2 를 단다.
  EXPECT_EQ(writeStatus(b_), 404);
  b_.db->upsert("cameras", camera("cam-b", "B"));
  EXPECT_EQ(b_.db->oplogAfter(b_.db->lastSeq() - 1, 1)[0].epoch, 2);
}

TEST_F(ClusterTest, DoesNotPromoteWithoutWitness) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  witness_.down();
  a_.down();
  // 실패가 실제로 쌓이고 A 에게 한 약속(L + Δ)이 끝난 뒤에도 오르지 않는다.
  ASSERT_TRUE(waitFor([&] { return b_.cluster->status()["fail_count"].get<int>() >= 3; }));
  EXPECT_TRUE(holdsFor([&] { return !b_.active(); }, std::chrono::milliseconds((kLeaseMs + kGraceMs) * 2)));
  EXPECT_EQ(b_.cluster->epoch(), 1);
  EXPECT_EQ(b_.promoted, 0);
  EXPECT_EQ(b_.cluster->status()["vote"]["remaining_ms"], 0);
  EXPECT_EQ(writeStatus(b_), 503);
}

TEST_F(ClusterTest, OldActiveStepsDownOnHigherEpoch) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  a_.db->upsert("cameras", camera("cam-a", "A"));
  ASSERT_TRUE(waitSynced());
  a_.down();
  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  ASSERT_EQ(b_.cluster->epoch(), 2);
  b_.db->upsert("cameras", camera("cam-b", "새 active 의 쓰기"));

  // 꺼져 있던 옛 active 에만 남은 쓰기(epoch 1) — 다시 뜨면 갈라진 것으로 보고 스냅숏으로 버려야 한다.
  {
    auto offline = db::Database::open(a_.db_path);
    offline->upsert("cameras", camera("cam-lost", "옛 active 의 쓰기"));
  }

  // 옛 active 를 다시 띄운다(priority 100 그대로). B 가 A 를 못 봐도 A 가 B 를 폴링해 따라야 하므로 새 포트를 쓴다.
  a_.port = nvr::test::allocatePort();
  a_.cfg.self_url = httpUrl(a_.port);
  ASSERT_NO_FATAL_FAILURE(a_.up());
  // 언제나 standby 로 시작하고, start 는 첫 하트비트를 돌고 나서 돌아오므로 이미 새 epoch 를 따른다.
  EXPECT_EQ(a_.state(), State::Standby);
  EXPECT_EQ(a_.cluster->epoch(), 2);
  EXPECT_EQ(a_.promoted, 0);
  EXPECT_EQ(writeStatus(a_), 503);

  ASSERT_TRUE(waitFor([&] { return a_.has("cameras", "cam-b") && !a_.has("cameras", "cam-lost"); }));
  EXPECT_TRUE(a_.has("cameras", "cam-a"));
  EXPECT_GE(a_.cluster->status()["replication"]["snapshots"].get<int>(), 1);
  EXPECT_EQ(a_.db->epoch(), 2);
  EXPECT_TRUE(b_.active());
  auto na = a_.cluster->nodes();
  EXPECT_EQ(na[0].role, "standby");
  EXPECT_EQ(na[1].role, "active");
}

TEST_F(ClusterTest, ManualSwitchover) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  std::string token = login(a_);
  ASSERT_FALSE(token.empty());
  httplib::Headers bearer{{"Authorization", "Bearer " + token}};

  EXPECT_EQ(call(a_.port, "GET", "/api/v1/cluster/status").status, 401);
  auto st = call(a_.port, "GET", "/api/v1/cluster/status", bearer);
  ASSERT_EQ(st.status, 200);
  EXPECT_EQ(st.body["state"], "active");
  EXPECT_EQ(st.body["epoch"], 1);
  EXPECT_TRUE(st.body["holds_lease"].get<bool>());
  ASSERT_EQ(st.body["peers"].size(), 1u);
  ASSERT_TRUE(waitFor([&] { return a_.cluster->status()["peers"][0]["state"] == "standby"; }));

  a_.db->upsert("cameras", camera("cam-last", "전환 직전 쓰기"));
  auto sw = call(a_.port, "POST", "/api/v1/cluster/switchover", bearer);
  ASSERT_EQ(sw.status, 200) << sw.body.dump();
  EXPECT_FALSE(a_.active());
  EXPECT_EQ(a_.state(), State::Standby);
  EXPECT_TRUE(b_.active());
  EXPECT_EQ(b_.cluster->epoch(), 2);
  EXPECT_TRUE(b_.has("cameras", "cam-last"));  // ② 따라잡은 뒤에만 넘긴다
  EXPECT_EQ(a_.demoted, 1);
  EXPECT_EQ(b_.promoted, 1);
  EXPECT_TRUE(a_.audited("cluster.switchover"));
  auto h = b_.history();
  ASSERT_FALSE(h.empty());
  EXPECT_EQ(h.back()["epoch"], 2);
  EXPECT_EQ(h.back()["reason"], "switchover");
  EXPECT_EQ(h.back()["prev_node"], "node-a");
  auto w = witness_.lease();
  EXPECT_EQ(w["holder"], "node-b");
  EXPECT_EQ(w["epoch"], 2);

  // 이제 standby 인 A 에서 다시 전환하면 거절한다. A 는 B 를 따라간다. B 의 임대는 갱신으로 이어진다.
  EXPECT_EQ(call(a_.port, "POST", "/api/v1/cluster/switchover", bearer).status, 409);
  ASSERT_TRUE(waitFor([&] { return a_.cluster->epoch() == 2; }));
  b_.db->upsert("cameras", camera("cam-after", "전환 뒤 쓰기"));
  ASSERT_TRUE(waitFor([&] { return a_.has("cameras", "cam-after"); }));
  EXPECT_TRUE(holdsFor([&] { return b_.active(); }, std::chrono::milliseconds(kLeaseMs + kGraceMs)));
}

// 전환이 도중에 실패하면 A 는 같은 epoch 로 되돌아가지 않고 standby 로 남는다(R7.2).
TEST_F(ClusterTest, FailedSwitchoverLeavesStandbyAndNeverReturnsToSameEpoch) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  std::string token = login(a_);
  httplib::Headers bearer{{"Authorization", "Bearer " + token}};
  ASSERT_TRUE(waitFor([&] { return a_.cluster->status()["peers"][0]["state"] == "standby"; }));
  wa_->cut = true;  // ③ 의 증인 이전이 실패한다(B 의 따라잡기 확인은 된다)
  auto sw = call(a_.port, "POST", "/api/v1/cluster/switchover", bearer);
  EXPECT_EQ(sw.status, 409) << sw.body.dump();
  EXPECT_EQ(a_.state(), State::Standby);
  EXPECT_FALSE(a_.active());
  EXPECT_EQ(writeStatus(a_), 503);
  EXPECT_EQ(a_.promoted, 1);  // 찬 시동의 한 번뿐

  // 증인이 다시 보이면 정상 획득 절차로 새 epoch(2)의 Active 가 하나 선다 — epoch 1 로는 다시 오르지 않는다.
  wa_->cut = false;
  ASSERT_TRUE(waitFor([&] { return a_.active() || b_.active(); }));
  Node& now = a_.active() ? a_ : b_;
  EXPECT_EQ(now.cluster->epoch(), 2);
  EXPECT_EQ(witness_.lease()["epoch"], 2);
}

// R7.10-3: A–B 링크만 끊김(둘 다 증인 보임) → 그동안 Active 는 언제나 하나다.
TEST_F(ClusterTest, LinkCutKeepsExactlyOneActive) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  to_a_->cut = true;
  to_b_->cut = true;
  // B 가 획득을 시도하기 시작한(candidate) 뒤에도 증인이 거절해 A 하나만 남는다.
  ASSERT_TRUE(waitFor([&] { return b_.state() == State::Candidate; }));
  EXPECT_TRUE(holdsFor([&] { return a_.active() && !b_.active(); }, std::chrono::milliseconds(kLeaseMs * 4)));
  EXPECT_EQ(a_.cluster->epoch(), 1);
  EXPECT_EQ(b_.promoted, 0);

  to_a_->cut = false;
  to_b_->cut = false;
  ASSERT_TRUE(waitFor([&] { return b_.state() == State::Standby; }));
  EXPECT_TRUE(a_.active());
  EXPECT_EQ(b_.cluster->epoch(), 1);
}

// R7.10-4: 증인 정지 → A 는 B 의 표로 Active 를 유지한다. 증인 + B 정지 → A 는 L 안에 fenced.
TEST_F(ClusterTest, WitnessDownKeepsActiveAndLosingBothVotersFences) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  witness_.down();
  EXPECT_TRUE(holdsFor([&] { return a_.active(); }, std::chrono::milliseconds(kLeaseMs * 3)));
  EXPECT_EQ(a_.fenced, 0);

  b_.down();
  const auto t0 = std::chrono::steady_clock::now();
  ASSERT_TRUE(waitFor([&] { return !a_.active(); }));
  const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0);
  EXPECT_LE(took.count(), kLeaseMs + 100);  // 마지막으로 받아 준 갱신을 보낸 시각 + L(+ 확인 간격)
  ASSERT_TRUE(waitFor([&] { return a_.state() == State::Fenced; }));
  EXPECT_EQ(a_.fenced, 1);
  EXPECT_TRUE(a_.audited("cluster.fenced"));
  EXPECT_EQ(a_.cluster->epoch(), 1);
  EXPECT_EQ(a_.cluster->status()["state"], "fenced");
}

// R7.10-5: A 격리(B · 증인 모두에서 끊김) → A 의 쓰기가 L 안에 503, B 가 증인 표로 epoch 2 를 얻는다.
TEST_F(ClusterTest, IsolatedActiveRejectsWritesWithinLease) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  EXPECT_EQ(writeStatus(a_), 404);
  to_b_->cut = true;
  wa_->cut = true;
  const auto t0 = std::chrono::steady_clock::now();
  ASSERT_TRUE(waitFor([&] { return writeStatus(a_) == 503; }));
  const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0);
  EXPECT_LE(took.count(), kLeaseMs + 200);  // 마감 L 에 요청 한 번의 왕복만큼
  auto r = call(a_.port, "POST", "/api/v1/cameras", {}, camera("cam-x", "x").dump());
  EXPECT_EQ(r.code(), "not_active");

  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  EXPECT_EQ(b_.cluster->epoch(), 2);
  // 다시 닿으면 옛 Active 는 더 큰 epoch 를 보고 standby 로 내려와 따른다.
  to_b_->cut = false;
  wa_->cut = false;
  ASSERT_TRUE(waitFor([&] { return a_.state() == State::Standby && a_.cluster->epoch() == 2; }));
  EXPECT_TRUE(b_.active());
}

// 같은 epoch 의 Active 가 둘이면 둘 다 fenced + cluster.split_brain_detected, 증인 CAS 로 다시 하나만 오른다.
TEST_F(ClusterTest, SplitBrainFencesBothAndWitnessPicksOne) {
  ASSERT_NO_FATAL_FAILURE(makeNodes(10000, false));
  // B 는 처음부터 A · 증인과 끊긴 채 epoch 0 이다 — A 가 찬 시동으로 epoch 1 을 얻은 뒤 B 를 강제로 epoch 1 에 올린다.
  to_a_->cut = true;
  to_b_->cut = true;
  wb_->cut = true;
  ASSERT_NO_FATAL_FAILURE(a_.up());
  ASSERT_NO_FATAL_FAILURE(b_.up());
  ASSERT_TRUE(waitFor([&] { return a_.active(); }));
  ASSERT_EQ(a_.cluster->epoch(), 1);
  ASSERT_EQ(cluster::forceActive(b_.db_path, "node-b", "시험 — 분할 뇌 만들기"), 0);
  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  ASSERT_EQ(b_.cluster->epoch(), 1);

  to_a_->cut = false;
  to_b_->cut = false;
  ASSERT_TRUE(waitFor([&] { return a_.fenced >= 1 && b_.fenced >= 1; }));
  EXPECT_TRUE(a_.audited("cluster.split_brain_detected"));
  EXPECT_TRUE(b_.audited("cluster.split_brain_detected"));
  // B 는 증인에 닿지 않으므로 A 만 다시 얻는다(epoch 2). B 는 그것을 보고 따른다.
  ASSERT_TRUE(waitFor([&] { return a_.active() && b_.state() == State::Standby; }));
  EXPECT_EQ(a_.cluster->epoch(), 2);
  EXPECT_EQ(b_.cluster->epoch(), 2);
  EXPECT_FALSE(b_.active());
}

// 이중 장애 비상 수단: B 와 증인이 함께 없어 fenced 인 A 를 force-active 로 강제 승격한다(epoch +1 · 감사).
TEST_F(ClusterTest, ForceActiveWhenPeerAndWitnessAreGone) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  EXPECT_EQ(cluster::forceActive(a_.db_path, "node-a", ""), 2);  // 사유가 없으면 거절
  witness_.down();
  b_.down();
  ASSERT_TRUE(waitFor([&] { return a_.state() == State::Fenced; }));
  EXPECT_EQ(writeStatus(a_), 503);

  ASSERT_EQ(cluster::forceActive(a_.db_path, "", "B · 증인 동시 장애", {"DOMAIN-op", "elevated"}), 0);
  ASSERT_TRUE(waitFor([&] { return a_.active(); }));
  EXPECT_EQ(a_.cluster->epoch(), 2);
  EXPECT_TRUE(a_.cluster->status()["forced"].get<bool>());
  EXPECT_TRUE(a_.audited("cluster.force_active"));
  {  // 명령을 친 OS 사용자가 행위자다(R8.11)
    std::lock_guard lk(a_.mu);
    EXPECT_EQ(a_.force_audit.username, "DOMAIN-op");
    EXPECT_EQ(a_.force_audit.detail["local_admin"], "elevated");
    EXPECT_EQ(a_.force_audit.detail["local"], true);
  }
  EXPECT_EQ(writeStatus(a_), 404);
  auto h = a_.history();
  ASSERT_FALSE(h.empty());
  EXPECT_EQ(h.back()["epoch"], 2);
  EXPECT_EQ(h.back()["reason"], "force");
  // 임대 없이도 마감으로 내려오지 않는다.
  EXPECT_TRUE(holdsFor([&] { return a_.active(); }, std::chrono::milliseconds(kLeaseMs + kGraceMs)));
}

// 암호 모듈이 crypto_fail_ms 넘게 비정상이면 갱신을 멈춰 임대를 내려놓고, B 가 정상 획득으로 Active 가 된다(R7.2).
TEST_F(ClusterTest, CryptoFailureReleasesLease) {
  std::atomic<bool> crypto_ok{true};
  ASSERT_NO_FATAL_FAILURE(makeNodes(10000, false));
  a_.cfg.crypto_ok = [&] { return crypto_ok.load(); };
  a_.cfg.crypto_fail_ms = 500;
  ASSERT_NO_FATAL_FAILURE(a_.up());
  ASSERT_NO_FATAL_FAILURE(b_.up());
  ASSERT_TRUE(waitFor([&] { return a_.active() && b_.cluster->epoch() == 1; }));
  crypto_ok = false;
  ASSERT_TRUE(waitFor([&] { return a_.state() == State::Fenced; }));
  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  EXPECT_EQ(b_.cluster->epoch(), 2);
  EXPECT_FALSE(a_.active());
}

}  // namespace
