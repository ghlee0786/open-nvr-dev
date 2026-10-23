#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <asio.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <thread>

#include "api/api_server.h"
#include "auth/auth.h"
#include "cluster/cluster_service.h"
#include "db/database.h"
#include "nvrcore/time.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;

namespace {

constexpr const char* kSecret = "cluster-secret-1";
constexpr const char* kAdminPw = "Adm1n!pass";

bool waitFor(const std::function<bool()>& cond, int timeout_ms = 10000) {
  auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (std::chrono::steady_clock::now() < until) {
    if (cond()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return cond();
}

std::string httpUrl(uint16_t port) { return "http://127.0.0.1:" + std::to_string(port); }

// 연결만 받는 TCP 리스너(증인). accept 하지 않아도 backlog 로 연결이 된다.
struct Witness {
  asio::io_context io;
  uint16_t port = nvr::test::allocatePort();
  asio::ip::tcp::acceptor acceptor{io, {asio::ip::make_address("127.0.0.1"), port}};
  std::string url() const { return "tcp://127.0.0.1:" + std::to_string(port); }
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
  std::atomic<int> promoted{0}, demoted{0};

  void up() {
    db = db::Database::open(db_path);
    auth = std::make_unique<auth::AuthService>(*db, auth::AuthOptions{1000});
    api = std::make_unique<api::ApiServer>(*auth);
    cluster = std::make_unique<cluster::ClusterService>(*db, *api, cfg);
    cluster->on_role_change = [this](bool active) { ++(active ? promoted : demoted); };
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

  int64_t count(const std::string& table) {
    return db->query("SELECT COUNT(*) AS n FROM \"" + table + "\"")[0]["n"].get<int64_t>();
  }
  bool has(const std::string& table, const std::string& id) {
    return !db->query("SELECT id FROM \"" + table + "\" WHERE id = ?", {id}).empty();
  }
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

class ClusterTest : public ::testing::Test {
 protected:
  void SetUp() override { ASSERT_EQ(kc_init(), KC_OK); }

  // A = primary(active), B = standby. witness_alive 면 살아 있는 TCP 증인, 아니면 아무도 듣지 않는 포트.
  void makeNodes(bool witness_alive, int resync_threshold = 10000) {
    if (witness_alive) witness_ = std::make_unique<Witness>();
    std::string witness = witness_ ? witness_->url() : "tcp://127.0.0.1:" + std::to_string(nvr::test::allocatePort());
    a_.port = nvr::test::allocatePort();
    b_.port = nvr::test::allocatePort();
    auto config = [&](const char* role, const char* id, uint16_t self, uint16_t peer) {
      cluster::ClusterConfig c;
      c.role = role;
      c.node_id = id;
      c.node_name = id;
      c.self_url = httpUrl(self);
      c.media_url = "tcp://127.0.0.1:" + std::to_string(nvr::test::allocatePort());
      c.peers = {httpUrl(peer)};
      c.witness = witness;
      c.secret = kSecret;
      c.heartbeat_ms = 200;
      c.lease_ms = 1000;
      c.resync_threshold = resync_threshold;
      return c;
    };
    a_.db_path = dir_.path() / "a" / "nvr.db";
    b_.db_path = dir_.path() / "b" / "nvr.db";
    std::filesystem::create_directories(a_.db_path.parent_path());
    std::filesystem::create_directories(b_.db_path.parent_path());
    a_.cfg = config("primary", "node-a", a_.port, b_.port);
    b_.cfg = config("standby", "node-b", b_.port, a_.port);
    ASSERT_NO_FATAL_FAILURE(a_.up());
    a_.auth->bootstrapAdmin(kAdminPw);  // users 에 쓰므로 B 로 복제된다(B 는 따로 만들지 않는다).
    ASSERT_NO_FATAL_FAILURE(b_.up());
    ASSERT_TRUE(waitSynced());
  }

  bool waitSynced(int timeout_ms = 10000) {
    return waitFor([&] { return b_.db->lastSeq() == a_.db->lastSeq(); }, timeout_ms);
  }

  std::string login(Node& n) {
    std::string err;
    auto r = n.auth->login("admin", kAdminPw, "127.0.0.1", &err);
    return r ? r->first : std::string{};
  }

  nvr::test::TempDir dir_;
  std::unique_ptr<Witness> witness_;
  Node a_, b_;
};

TEST_F(ClusterTest, ReplicatesUpsertAndDelete) {
  ASSERT_NO_FATAL_FAILURE(makeNodes(true));
  EXPECT_TRUE(a_.cluster->isActive());
  EXPECT_FALSE(b_.cluster->isActive());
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
  EXPECT_EQ(st["replication"]["source"], a_.cfg.self_url);
  EXPECT_EQ(st["replication"]["snapshots"], 0);
}

TEST_F(ClusterTest, ResyncsWithSnapshotWhenFarBehind) {
  ASSERT_NO_FATAL_FAILURE(makeNodes(true, 5));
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
  ASSERT_NO_FATAL_FAILURE(makeNodes(true));
  auto r = call(b_.port, "POST", "/api/v1/cameras", {}, camera("cam-x", "x").dump());
  EXPECT_EQ(r.status, 503);
  EXPECT_EQ(r.code(), "not_active");
  // active 는 가드를 지나간다(이 시험에는 카메라 라우트가 없어 404).
  EXPECT_EQ(call(a_.port, "POST", "/api/v1/cameras", {}, camera("cam-x", "x").dump()).status, 404);
}

TEST_F(ClusterTest, ClusterRoutesNeedSecret) {
  ASSERT_NO_FATAL_FAILURE(makeNodes(true));
  for (const char* path : {"/api/v1/cluster/heartbeat", "/api/v1/cluster/oplog?after=0", "/api/v1/cluster/snapshot"}) {
    auto wrong = call(a_.port, "GET", path, {{"X-NVR-Cluster-Secret", "wrong"}});
    EXPECT_EQ(wrong.status, 401) << path;
    EXPECT_EQ(wrong.code(), "unauthorized") << path;
    EXPECT_EQ(call(a_.port, "GET", path).status, 401) << path;
    EXPECT_EQ(call(a_.port, "GET", path, {{"X-NVR-Cluster-Secret", kSecret}}).status, 200) << path;
  }
  EXPECT_EQ(call(b_.port, "POST", "/api/v1/cluster/promote", {{"X-NVR-Cluster-Secret", "wrong"}}).status, 401);
  EXPECT_FALSE(b_.cluster->isActive());

  auto hb = call(a_.port, "GET", "/api/v1/cluster/heartbeat", {{"X-NVR-Cluster-Secret", kSecret}}).body;
  EXPECT_EQ(hb["node"], "node-a");
  EXPECT_EQ(hb["epoch"], 1);
  EXPECT_EQ(hb["role"], "active");
  EXPECT_EQ(hb["oplog_seq"], a_.db->lastSeq());
  EXPECT_GT(hb["lease_until"].get<int64_t>(), nvr::nowUs());
  EXPECT_EQ(hb["url"], a_.cfg.self_url);
  EXPECT_EQ(hb["media"], a_.cfg.media_url);

  auto log = call(a_.port, "GET", "/api/v1/cluster/oplog?after=0&limit=1", {{"X-NVR-Cluster-Secret", kSecret}}).body;
  ASSERT_EQ(log["entries"].size(), 1u);
  EXPECT_EQ(log["entries"][0]["seq"], 1);
  EXPECT_EQ(log["last_seq"], a_.db->lastSeq());
}

TEST_F(ClusterTest, NodesReportRoles) {
  ASSERT_NO_FATAL_FAILURE(makeNodes(true));
  ASSERT_TRUE(waitFor([&] { return a_.cluster->nodes()[1].role == "standby" && b_.cluster->nodes()[1].role == "active"; }));
  auto na = a_.cluster->nodes();
  ASSERT_EQ(na.size(), 2u);
  EXPECT_EQ(na[0].id, "node-a");
  EXPECT_EQ(na[0].url, a_.cfg.self_url);
  EXPECT_EQ(na[0].media, a_.cfg.media_url);
  EXPECT_EQ(na[0].role, "active");
  EXPECT_EQ(na[1].id, "node-b");
  EXPECT_EQ(na[1].url, b_.cfg.self_url);
  EXPECT_EQ(na[1].media, b_.cfg.media_url);
  auto nb = b_.cluster->nodes();
  EXPECT_EQ(nb[0].id, "node-b");
  EXPECT_EQ(nb[0].role, "standby");
  EXPECT_EQ(nb[1].id, "node-a");

  a_.down();
  ASSERT_TRUE(waitFor([&] { return b_.cluster->nodes()[1].role == "unknown"; }));
  EXPECT_EQ(b_.cluster->nodes()[1].id, "node-a");  // 마지막으로 본 id 는 남긴다
}

TEST_F(ClusterTest, PromotesWhenActiveStopsAndWitnessVisible) {
  ASSERT_NO_FATAL_FAILURE(makeNodes(true));
  a_.down();
  auto t0 = std::chrono::steady_clock::now();
  ASSERT_TRUE(waitFor([&] { return b_.cluster->isActive(); }));
  auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0);
  // 3회 실패 + 임대(1초)가 지나야 오른다. 마지막 성공 하트비트가 stop 보다 최대 한 주기 앞설 수 있다.
  EXPECT_GE(took.count(), 1000 - 200 - 100);
  EXPECT_EQ(b_.cluster->epoch(), 2);
  EXPECT_EQ(b_.db->epoch(), 2);
  EXPECT_EQ(b_.promoted, 1);
  EXPECT_EQ(b_.cluster->nodes()[0].role, "active");

  // 쓰기 가드가 풀렸고, 새 쓰기는 epoch 2 를 단다.
  EXPECT_NE(call(b_.port, "POST", "/api/v1/cameras", {}, camera("cam-x", "x").dump()).status, 503);
  b_.db->upsert("cameras", camera("cam-b", "B"));
  EXPECT_EQ(b_.db->oplogAfter(b_.db->lastSeq() - 1, 1)[0].epoch, 2);
}

TEST_F(ClusterTest, DoesNotPromoteWithoutWitness) {
  ASSERT_NO_FATAL_FAILURE(makeNodes(false));
  a_.down();
  std::this_thread::sleep_for(std::chrono::milliseconds(3000));  // 오르지 않음을 보는 창
  // 부하로 하트비트가 늦게 돌 수 있어, 실패 3회가 실제로 쌓일 때까지는 기다린다(쌓인 뒤에도 오르면 안 된다).
  EXPECT_TRUE(waitFor([&] { return b_.cluster->status()["fail_count"].get<int>() >= 3; }, 30000));
  EXPECT_FALSE(b_.cluster->isActive());
  EXPECT_EQ(b_.cluster->epoch(), 1);
  EXPECT_EQ(b_.promoted, 0);
  EXPECT_GE(b_.cluster->status()["fail_count"].get<int>(), 3);
  EXPECT_EQ(call(b_.port, "POST", "/api/v1/cameras", {}, camera("cam-x", "x").dump()).status, 503);
}

TEST_F(ClusterTest, OldActiveStepsDownOnHigherEpoch) {
  ASSERT_NO_FATAL_FAILURE(makeNodes(true));
  a_.db->upsert("cameras", camera("cam-a", "A"));
  ASSERT_TRUE(waitSynced());
  a_.down();
  ASSERT_TRUE(waitFor([&] { return b_.cluster->isActive(); }));
  ASSERT_EQ(b_.cluster->epoch(), 2);
  b_.db->upsert("cameras", camera("cam-b", "새 active 의 쓰기"));

  // 꺼져 있던 옛 active 에만 남은 쓰기(epoch 1) — 다시 뜨면 갈라진 것으로 보고 스냅숏으로 버려야 한다.
  {
    auto offline = db::Database::open(a_.db_path);
    offline->upsert("cameras", camera("cam-lost", "옛 active 의 쓰기"));
  }

  // 옛 active 를 다시 띄운다(primary 그대로). B 의 피어 목록과 관계없이 A 가 B 를 폴링해 내려와야 하므로 새 포트를 쓴다.
  a_.port = nvr::test::allocatePort();
  a_.cfg.self_url = httpUrl(a_.port);
  ASSERT_NO_FATAL_FAILURE(a_.up());
  // start 는 첫 하트비트를 돌고 나서 돌아오므로 이미 내려와 있다(쓰기를 한 번도 받지 않는다).
  EXPECT_FALSE(a_.cluster->isActive());
  EXPECT_EQ(a_.cluster->epoch(), 2);
  EXPECT_EQ(a_.promoted, 0);
  EXPECT_EQ(call(a_.port, "POST", "/api/v1/cameras", {}, camera("cam-x", "x").dump()).status, 503);

  ASSERT_TRUE(waitFor([&] { return a_.has("cameras", "cam-b") && !a_.has("cameras", "cam-lost"); }));
  EXPECT_TRUE(a_.has("cameras", "cam-a"));
  EXPECT_GE(a_.cluster->status()["replication"]["snapshots"].get<int>(), 1);
  EXPECT_EQ(a_.db->epoch(), 2);
  EXPECT_TRUE(b_.cluster->isActive());
  auto na = a_.cluster->nodes();
  EXPECT_EQ(na[0].role, "standby");
  EXPECT_EQ(na[1].role, "active");
}

TEST_F(ClusterTest, ManualSwitchover) {
  ASSERT_NO_FATAL_FAILURE(makeNodes(true));
  std::string token = login(a_);
  ASSERT_FALSE(token.empty());
  httplib::Headers bearer{{"Authorization", "Bearer " + token}};

  EXPECT_EQ(call(a_.port, "GET", "/api/v1/cluster/status").status, 401);
  auto st = call(a_.port, "GET", "/api/v1/cluster/status", bearer);
  ASSERT_EQ(st.status, 200);
  EXPECT_EQ(st.body["role"], "active");
  EXPECT_EQ(st.body["epoch"], 1);
  ASSERT_EQ(st.body["peers"].size(), 1u);

  a_.db->upsert("cameras", camera("cam-last", "전환 직전 쓰기"));
  auto sw = call(a_.port, "POST", "/api/v1/cluster/switchover", bearer);
  ASSERT_EQ(sw.status, 200) << sw.body.dump();
  EXPECT_FALSE(a_.cluster->isActive());
  EXPECT_TRUE(b_.cluster->isActive());
  EXPECT_EQ(b_.cluster->epoch(), 2);
  EXPECT_TRUE(b_.has("cameras", "cam-last"));  // 승격 전에 끝까지 당긴다
  EXPECT_EQ(a_.demoted, 1);
  EXPECT_EQ(b_.promoted, 1);

  // 이제 standby 인 A 에서 다시 전환하면 거절한다. A 는 B 를 따라간다.
  EXPECT_EQ(call(a_.port, "POST", "/api/v1/cluster/switchover", bearer).status, 409);
  ASSERT_TRUE(waitFor([&] { return a_.cluster->epoch() == 2; }));
  b_.db->upsert("cameras", camera("cam-after", "전환 뒤 쓰기"));
  ASSERT_TRUE(waitFor([&] { return a_.has("cameras", "cam-after"); }));
}

}  // namespace
