// 이중화(PRD R7.1 · R7.2 · R7.3 · R7.9 · R7.10 1~5) — 한 프로세스 안에 노드 둘(A · B)과 증인(WitnessService)을 띄운다.
// 노드 사이 · 노드→증인 요청은 노드 간 리스너(mTLS, 시험 PKI 의 노드 인증서)로 가고, 끊었다 이을 수 있는 TCP 중계(Gate)를
// 지난다. 시간 상수는 줄여서 쓴다(임대 2초 · 하트비트 0.2초).
#include <gtest/gtest.h>

#include <future>
#include <kcrypto/kcrypto.h>

#include <algorithm>
#include <array>
#include <asio.hpp>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <thread>

#include "api/api_server.h"
#include "auth/audit_log.h"
#include "auth/auth.h"
#include "cluster/checkpoint_sink.h"
#include "cluster/cluster_service.h"
#include "cluster/force_active.h"
#include "cluster/versions.h"
#include "cluster/witness_service.h"
#include "db/database.h"
#include "db/repos.h"
#include "nvrcore/time.h"
#include "peer_test_util.h"
#include "nvrcore/encoding.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;
using cluster::State;
using namespace std::chrono_literals;

namespace {

constexpr const char* kAdminPw = "Adm1n!pass";
constexpr const char* kWitnessId = "witness";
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
std::string httpsUrl(uint16_t port) { return "https://127.0.0.1:" + std::to_string(port); }

// 노드 사이 연결을 끊었다 이었다 하는 TCP 중계. TLS 는 끝과 끝(노드 ↔ 노드)이 그대로 맺는다. 끊긴 동안은 받자마자 닫고,
// 이어진 연결도 다음 바이트에서 끊는다(요청 실패와 같다).
class Gate {
 public:
  explicit Gate(uint16_t target) : target_(target), acceptor_(io_) {
    const asio::ip::tcp::endpoint ep(asio::ip::make_address("127.0.0.1"), port_);
    acceptor_.open(ep.protocol());
    acceptor_.set_option(asio::ip::tcp::acceptor::reuse_address(true));
    acceptor_.bind(ep);
    acceptor_.listen();
    thread_ = std::thread([this] { acceptLoop(); });
  }
  ~Gate() {
    stopping_ = true;
    {
      asio::io_context io;
      asio::ip::tcp::socket wake(io);
      asio::error_code ec;
      wake.connect({asio::ip::make_address("127.0.0.1"), port_}, ec);  // 막힌 accept 를 깨운다
    }
    thread_.join();
    std::unique_lock lk(mu_);
    for (auto& w : socks_)
      if (auto sp = w.lock()) {
        asio::error_code ec;
        sp->shutdown(asio::ip::tcp::socket::shutdown_both, ec);
      }
    cv_.wait(lk, [this] { return live_ == 0; });
  }
  void retarget(uint16_t target) { target_ = target; }
  std::string url() const { return httpsUrl(port_); }

  std::atomic<bool> cut{false};

 private:
  using Sock = std::shared_ptr<asio::ip::tcp::socket>;

  void acceptLoop() {
    for (;;) {
      auto client = std::make_shared<asio::ip::tcp::socket>(io_);
      asio::error_code ec;
      acceptor_.accept(*client, ec);
      if (stopping_) return;
      if (ec) continue;
      if (cut) continue;  // client 가 사라지며 닫힌다
      auto server = std::make_shared<asio::ip::tcp::socket>(io_);
      server->connect({asio::ip::make_address("127.0.0.1"), target_.load()}, ec);
      if (ec) continue;
      {
        std::lock_guard lk(mu_);
        live_ += 2;
        socks_.push_back(client);
        socks_.push_back(server);
        socks_.erase(std::remove_if(socks_.begin(), socks_.end(), [](const auto& w) { return w.expired(); }),
                     socks_.end());
      }
      std::thread([this, client, server] { pump(client, server); }).detach();
      std::thread([this, client, server] { pump(server, client); }).detach();
    }
  }
  void pump(const Sock& from, const Sock& to) {
    std::array<char, 16384> buf;
    asio::error_code ec;
    for (;;) {
      const size_t n = from->read_some(asio::buffer(buf), ec);
      if (ec || cut || stopping_) break;
      asio::write(*to, asio::buffer(buf.data(), n), ec);
      if (ec) break;
    }
    // 반대 방향 pump 도 깨운다. close 는 두 pump 가 다 끝나 마지막 shared_ptr 가 사라질 때 한다.
    from->shutdown(asio::ip::tcp::socket::shutdown_both, ec);
    to->shutdown(asio::ip::tcp::socket::shutdown_both, ec);
    std::lock_guard lk(mu_);
    --live_;
    cv_.notify_all();
  }

  std::atomic<uint16_t> target_;
  uint16_t port_ = nvr::test::allocatePort();
  std::atomic<bool> stopping_{false};
  asio::io_context io_;
  asio::ip::tcp::acceptor acceptor_;
  std::thread thread_;
  std::mutex mu_;
  std::condition_variable cv_;
  int live_ = 0;
  std::vector<std::weak_ptr<asio::ip::tcp::socket>> socks_;
};

// 증인 — 같은 witness.db · 포트로 다시 띄우면 재시작이다. 노드 간 리스너(mTLS)만 연다.
struct WitnessNode {
  std::filesystem::path dir;
  const peertest::Pki* pki = nullptr;
  uint16_t port = nvr::test::allocatePort();
  std::unique_ptr<db::Database> db;
  std::unique_ptr<auth::AuthService> auth;
  std::unique_ptr<api::ApiServer> api;
  std::unique_ptr<cluster::WitnessService> svc;

  void up() {
    std::filesystem::create_directories(dir);
    db = db::Database::open(dir / "nvr.db");
    auth = std::make_unique<auth::AuthService>(*db, auth::AuthOptions{1000});
    const std::vector<std::string> members{"node-a", "node-b"};
    api = std::make_unique<api::ApiServer>(*auth, pki->provider(kWitnessId, members));
    svc = std::make_unique<cluster::WitnessService>(*api, cluster::WitnessConfig{dir / "witness.db", members, kLeaseMs, kGraceMs});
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

  // 증인이 아는 임대(op=status, node-a 의 인증서로) — 약속 만료까지 남은 시간을 본다.
  json lease() {
    auto r = peertest::peerCall(pki->tls("node-a"), port, kWitnessId, "POST", "/api/v1/witness/lease",
                                json{{"op", "status"}, {"node", "node-a"}}.dump());
    return r.status == 200 ? r.body : json::object();
  }
  // 증인 보관함(반동기 — 보안 변경을 CK 암호문으로 맡김)의 항목들
  json holds() {
    auto r = peertest::peerCall(pki->tls("node-a"), port, kWitnessId, "GET", "/api/v1/witness/holds?after=0");
    return r.status == 200 ? r.body.value("holds", json::array()) : json::array();
  }
};

// 노드 하나 — 각자 nvr.db(임시) · AuthService · REST ApiServer(평문, 시험용) · 노드 간 리스너(mTLS) · ClusterService
struct Node {
  std::filesystem::path db_path;
  cluster::ClusterConfig cfg;
  std::shared_ptr<nvr::tls::TlsProvider> peer_tls;  // 받는 쪽(자기 노드 인증서 · 피어 목록)
  uint16_t port = 0, peer_port = 0;
  std::unique_ptr<db::Database> db;
  std::unique_ptr<auth::AuthService> auth;
  std::unique_ptr<api::ApiServer> api, peer_api;
  std::unique_ptr<cluster::ClusterService> cluster;
  std::atomic<int> promoted{0}, demoted{0}, fenced{0};
  std::mutex mu;
  std::vector<std::string> audits;
  std::vector<json> events;  // on_event(SSE cluster 본문)
  auth::AuditEvent force_audit;
  std::function<json()> camera_sessions;  // 하트비트 camera_sessions(정하면 up 이 클러스터에 건다)
  std::function<json()> node_load;        // 하트비트 · status 의 cameras · live_relay(정하면 up 이 건다)
  std::function<json()> recording_digest;  // 하트비트 recording_digest(정하면 up 이 건다)
  std::function<json()> record_blocked;    // 하트비트 record_blocked(정하면 up 이 건다)

  // 띄울 때마다 상태 변화 횟수 · 감사를 새로 센다(다시 띄운 노드의 시험).
  void up() {
    promoted = demoted = fenced = 0;
    audits.clear();
    {
      std::lock_guard lk(mu);
      events.clear();
    }
    db = db::Database::open(db_path);
    auth = std::make_unique<auth::AuthService>(*db, auth::AuthOptions{1000});
    api = std::make_unique<api::ApiServer>(*auth);
    peer_api = std::make_unique<api::ApiServer>(*auth, peer_tls);
    cluster = std::make_unique<cluster::ClusterService>(*db, *api, peer_api.get(), cfg);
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
    cluster->on_event = [this](const json& e) {
      std::lock_guard lk(mu);
      events.push_back(e);
    };
    if (camera_sessions) cluster->camera_sessions = camera_sessions;
    if (node_load) cluster->node_load = node_load;
    if (recording_digest) cluster->recording_digest = recording_digest;
    if (record_blocked) cluster->record_blocked = record_blocked;
    ASSERT_TRUE(api->start("127.0.0.1", port));
    cluster->start();
    ASSERT_TRUE(peer_api->start("127.0.0.1", peer_port));
  }
  std::optional<json> lastEvent(const std::string& name) {
    std::lock_guard lk(mu);
    for (auto it = events.rbegin(); it != events.rend(); ++it)
      if ((*it)["event"] == name) return *it;
    return std::nullopt;
  }
  // 프로세스가 죽은 것처럼 — 라우트가 this 를 쓰므로 ApiServer 를 먼저 멈춘다.
  void down() {
    if (api) api->stop();
    if (peer_api) peer_api->stop();
    cluster.reset();
    peer_api.reset();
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
  void SetUp() override {
    peertest::ignoreSigpipe();
    ASSERT_EQ(kc_init(), KC_OK);
  }

  // A(priority 100) · B(priority 0) — 둘 다 member, 둘 다 standby 로 시작한다. 각 노드의 피어 · 증인 요청은 Gate 를
  // 지난다. start 면 띄운 뒤 A 가 찬 시동으로 Active 가 되기를 기다리고 admin 을 만들어 B 까지 복제한다.
  void makeNodes(bool start = true) {
    witness_.dir = dir_.path() / "w";
    witness_.pki = &pki_;
    ASSERT_NO_FATAL_FAILURE(witness_.up());
    a_.port = nvr::test::allocatePort();
    b_.port = nvr::test::allocatePort();
    a_.peer_port = nvr::test::allocatePort();
    b_.peer_port = nvr::test::allocatePort();
    a_.peer_tls = pki_.provider("node-a", {"node-b"});
    b_.peer_tls = pki_.provider("node-b", {"node-a"});
    to_a_ = std::make_unique<Gate>(a_.peer_port);
    to_b_ = std::make_unique<Gate>(b_.peer_port);
    wa_ = std::make_unique<Gate>(witness_.port);
    wb_ = std::make_unique<Gate>(witness_.port);
    auto config = [&](const char* id, uint16_t self, const char* peer_id, const Gate& peer, const Gate& witness,
                      int priority) {
      cluster::ClusterConfig c;
      c.role = "member";
      c.node_id = id;
      c.node_name = id;
      c.self_url = httpUrl(self);
      c.media_url = "tcp://127.0.0.1:" + std::to_string(nvr::test::allocatePort());
      c.peers = {{peer_id, peer.url()}};
      c.witness = {kWitnessId, witness.url()};
      c.tls = pki_.tls(id);
      c.priority = priority;
      c.heartbeat_ms = kHeartbeatMs;
      c.lease_ms = kLeaseMs;
      c.grace_ms = kGraceMs;
      c.acquire_retry_ms = kHeartbeatMs;
      c.cold_start_wait_ms = kColdStartMs;
      c.ack_wait_ms = 1000;
      c.hold_page = 10;  // 보관함 페이지 — 시험은 작게(끝까지 읽는지 본다)
      if (tweak_) tweak_(c);
      // CK(시험 값 — 노드 id 의 첫 글자로 채운 32바이트)를 내보내고, 받은 것은 시험이 모은다
      c.ck_export = [nid = std::string(id)] {
        return json{{"keys", json::array({{{"version", 1}, {"state", "active"},
                                           {"key", nvr::base64Encode(std::vector<uint8_t>(32, static_cast<uint8_t>(nid.back())))}}})}};
      };
      c.ck_import = [this, nid = std::string(id)](const json& keys) {
        std::lock_guard lk(ck_mu_);
        ck_imports_[nid].push_back(keys);
      };
      c.ck_check = [] { return 2; };  // 받은 뒤 안 열리는 봉인 수(시험 값)
      c.replication_timeout_ms = 2000;
      c.hold_seal = [](std::string_view aad, const std::vector<uint8_t>& plain) {
        std::vector<uint8_t> out(aad.begin(), aad.end());
        out.push_back('|');
        out.insert(out.end(), plain.begin(), plain.end());
        return out;
      };
      c.hold_open = [](std::string_view aad, const std::vector<uint8_t>& blob) -> std::optional<std::vector<uint8_t>> {
        const std::string head = std::string(aad) + "|";
        if (blob.size() < head.size() || !std::equal(head.begin(), head.end(), blob.begin())) return std::nullopt;
        return std::vector<uint8_t>(blob.begin() + static_cast<std::ptrdiff_t>(head.size()), blob.end());
      };
      return c;
    };
    a_.db_path = dir_.path() / "a" / "nvr.db";
    b_.db_path = dir_.path() / "b" / "nvr.db";
    std::filesystem::create_directories(a_.db_path.parent_path());
    std::filesystem::create_directories(b_.db_path.parent_path());
    a_.cfg = config("node-a", a_.port, "node-b", *to_b_, *wa_, 100);
    b_.cfg = config("node-b", b_.port, "node-a", *to_a_, *wb_, 0);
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
  peertest::Pki pki_{dir_.path() / "pki", {"node-a", "node-b", "node-x", kWitnessId}};
  peertest::Pki other_{dir_.path() / "other-pki", {"node-a", "node-b"}};  // 다른 사이트 CA(같은 node_id)
  std::mutex ck_mu_;
  std::map<std::string, std::vector<json>> ck_imports_;  // 노드 id → 받은 CK 묶음들
  WitnessNode witness_;
  std::function<void(cluster::ClusterConfig&)> tweak_;  // 시험마다 두 노드 설정을 바꾼다(makeNodes 전에)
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
  EXPECT_EQ(st["replication"]["source"], b_.cfg.peers[0].url);
  EXPECT_EQ(st["replication"]["snapshots"], 0);
}

// 보존 밖(410 oplog_truncated)이면 스냅숏으로 따라잡는다(PRD R7.4 — 건수 임계값은 쓰지 않는다).
TEST_F(ClusterTest, ResyncsWithSnapshotWhenFarBehind) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  b_.cluster->stop();
  for (int i = 0; i < 30; ++i) a_.db->upsert("cameras", camera("cam-" + std::to_string(i), "카메라"));
  a_.db->remove("cameras", {{"id", "cam-0"}});
  ASSERT_GT(a_.db->pruneOplog(0, 5), 0);  // B 가 받은 끝이 보존 구간 밖이 되게
  const auto as_b = pki_.tls("node-b");
  const auto gone = peertest::peerCall(as_b, a_.peer_port, "node-a", "GET", "/api/v1/cluster/oplog?after=0");
  EXPECT_EQ(gone.status, 410);
  EXPECT_EQ(gone.code(), "oplog_truncated");
  b_.cluster->start();
  ASSERT_TRUE(waitSynced());
  EXPECT_EQ(b_.count("cameras"), 29);
  EXPECT_FALSE(b_.has("cameras", "cam-0"));
  EXPECT_GE(b_.cluster->status()["replication"]["snapshots"].get<int>(), 1);

  // 스냅숏 뒤에도 oplog 로 이어 받는다.
  a_.db->upsert("cameras", camera("cam-new", "새 카메라"));
  ASSERT_TRUE(waitFor([&] { return b_.has("cameras", "cam-new"); }));
}

// 롱 폴링(PRD R7.4 · R7.9): 새 항목이 없으면 wait_ms 동안 기다렸다 빈 답, 기다리는 중 새 쓰기가 오면 바로 답한다.
// node 를 실으면 그 after 가 그 피어의 확인(ack)이다 — 하트비트의 acked_seq. oplog 당기기는 peer_down 근거가 아니다
// (하트비트 실패만 — ui2 E2 의 peer_down/up 과 같은 기준).
TEST_F(ClusterTest, LongPollWaitsForNewEntryAndRecordsAck) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitSynced());
  b_.cluster->stop();  // 시험이 직접 당긴다
  const auto as_b = pki_.tls("node-b");
  const int64_t last = a_.db->lastSeq();
  const std::string q = "/api/v1/cluster/oplog?after=" + std::to_string(last) + "&node=node-b&wait_ms=";

  auto t0 = std::chrono::steady_clock::now();
  auto empty = peertest::peerCall(as_b, a_.peer_port, "node-a", "GET", q + "400");
  const auto waited = std::chrono::steady_clock::now() - t0;
  ASSERT_EQ(empty.status, 200) << empty.body.dump();
  EXPECT_TRUE(empty.body["entries"].empty());
  EXPECT_GE(waited, std::chrono::milliseconds(350));

  auto pending = std::async(std::launch::async, [&] {
    return peertest::peerCall(as_b, a_.peer_port, "node-a", "GET", q + "5000");
  });
  ASSERT_TRUE(waitFor([&] { return a_.cluster->status()["peers"][0].value("acked_seq", int64_t{-1}) == last; }));
  t0 = std::chrono::steady_clock::now();
  a_.db->upsert("cameras", camera("cam-lp", "롱 폴링"));
  const auto got = pending.get();
  EXPECT_LT(std::chrono::steady_clock::now() - t0, std::chrono::milliseconds(3000));
  ASSERT_EQ(got.status, 200);
  ASSERT_EQ(got.body["entries"].size(), 1u) << got.body.dump();
  EXPECT_EQ(got.body["entries"][0]["seq"], last + 1);

  // 하트비트 acked_seq 는 롱 폴링이 알린 after(피어가 하트비트로 알린 oplog_seq 가 아니라)
  auto hb = peertest::peerCall(as_b, a_.peer_port, "node-a", "GET", "/api/v1/cluster/heartbeat").body;
  EXPECT_EQ(hb["acked_seq"], last);
  EXPECT_EQ(a_.cluster->status()["peers"][0]["heartbeat_failures"], 0);  // oplog 당기기는 peer_down 근거가 아님

  // 종료(stop)는 기다리는 롱 폴링을 바로 깨운다 — 서버 종료가 노드 간 API 를 멈출 때 wait_ms 만큼 묶이지 않게(리뷰2 MINOR 2)
  const int64_t now_seq = a_.db->lastSeq();
  auto parked = std::async(std::launch::async, [&] {
    return peertest::peerCall(as_b, a_.peer_port, "node-a", "GET",
                              "/api/v1/cluster/oplog?after=" + std::to_string(now_seq) + "&wait_ms=5000");
  });
  ASSERT_TRUE(waitFor([&] { return a_.cluster->status()["peers"][0].value("acked_seq", int64_t{-1}) == now_seq; }));
  a_.cluster->stop();
  EXPECT_TRUE(waitFor([&] { return parked.wait_for(std::chrono::seconds(0)) == std::future_status::ready; },
                      std::chrono::seconds(2)));
  EXPECT_EQ(parked.get().status, 200);
}

TEST_F(ClusterTest, StandbyRejectsWrites) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  auto r = call(b_.port, "POST", "/api/v1/cameras", {}, camera("cam-x", "x").dump());
  EXPECT_EQ(r.status, 503);
  EXPECT_EQ(r.code(), "not_active");
  EXPECT_EQ(writeStatus(a_), 404);
}

// 노드 간 경로는 7444(mTLS)에만 있다: 피어 목록의 노드 인증서만 받고, 다른 CA · 목록 밖 node_id · 인증서 없음(옛 공유 비밀
// 헤더)은 TLS 에서 끊긴다. REST(7443)에서는 404 다(R7.9 · R17.4).
TEST_F(ClusterTest, ClusterRoutesNeedPeerCertificate) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  const auto as_b = pki_.tls("node-b");
  for (const char* path : {"/api/v1/cluster/heartbeat", "/api/v1/cluster/oplog?after=0", "/api/v1/cluster/snapshot",
                           "/api/v1/cluster/config-key"}) {
    EXPECT_EQ(peertest::peerCall(as_b, a_.peer_port, "node-a", "GET", path).status, 200) << path;
    EXPECT_EQ(peertest::peerCall(pki_.tls("node-x"), a_.peer_port, "node-a", "GET", path).status, 0) << path;
    EXPECT_EQ(peertest::peerCall(other_.tls("node-b"), a_.peer_port, "node-a", "GET", path).status, 0) << path;
    // 옛 공유 비밀 헤더는 어디서도 통하지 않는다 — 7443 에는 경로가 없고, 7444 는 클라이언트 인증서 없이 끊긴다.
    const httplib::Headers secret{{"X-NVR-Cluster-Secret", "cluster-secret-1"}};
    auto rest = call(a_.port, "GET", path, secret);
    EXPECT_EQ(rest.status, 404) << path;
    EXPECT_EQ(rest.code(), "not_found") << path;
    httplib::SSLClient raw("127.0.0.1", a_.peer_port);
    raw.enable_server_certificate_verification(false);
    EXPECT_FALSE(raw.Get(path, secret)) << path;
  }
  EXPECT_EQ(call(a_.port, "GET", "/api/v1/cluster/oplog?after=0").status, 404);
  EXPECT_EQ(call(b_.port, "POST", "/api/v1/cluster/lease", {}, json{{"op", "renew"}, {"node", "node-a"}}.dump()).status,
            404);
  // 거는 쪽도 상대를 인증서로 본다 — 기대한 node_id 가 아니면 닿지 않은 것과 같다.
  EXPECT_EQ(peertest::peerCall(as_b, a_.peer_port, "node-b", "GET", "/api/v1/cluster/heartbeat").status, 0);
  // 계약 밖이던 승격 요청 라우트는 없앴다 — 임대는 증인 CAS 와 표(lease)로만 옮겨 간다.
  EXPECT_EQ(peertest::peerCall(pki_.tls("node-a"), b_.peer_port, "node-b", "POST", "/api/v1/cluster/promote").status, 404);
  EXPECT_EQ(b_.state(), State::Standby);

  auto hb = peertest::peerCall(as_b, a_.peer_port, "node-a", "GET", "/api/v1/cluster/heartbeat").body;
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

  auto log = peertest::peerCall(as_b, a_.peer_port, "node-a", "GET", "/api/v1/cluster/oplog?after=0&limit=1").body;
  ASSERT_EQ(log["entries"].size(), 1u);
  EXPECT_EQ(log["entries"][0]["seq"], 1);
  EXPECT_EQ(log["last_seq"], a_.db->lastSeq());

  // 노드 간 경로는 노드 간 리스너에만 있다(REST 에는 status · switchover · maintenance · 대장 · whois 만 — PRD R7.4 포트).
  for (const auto& r : a_.api->routes())
    EXPECT_TRUE(r == "GET /api/v1/cluster/status" || r == "POST /api/v1/cluster/switchover" || r == "GET /api/v1/cluster/whois" ||
                r == "POST /api/v1/cluster/maintenance" || r == "GET /api/v1/cluster/conflicts" ||
                r == "POST /api/v1/cluster/conflicts/:id" || r == "POST /api/v1/cluster/resync")
        << r;
  auto peer_routes = a_.peer_api->routes();
  EXPECT_NE(std::find(peer_routes.begin(), peer_routes.end(), "GET /api/v1/cluster/oplog"), peer_routes.end());
}

// 비 Active 노드의 복제 표 쓰기(Standby 수집의 rtsp_cache · hold_status 같은 노드별 값)는 행만 바꾸고 oplog 를 남기지
// 않는다 — 남기면 Active 와 seq 가 갈라진다(H2 C4 요구 · 6093/f304 리뷰2 MINOR 3). Active 의 쓰기는 그대로 복제.
TEST_F(ClusterTest, StandbyLocalWritesStayOutOfOplog) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  a_.db->upsert("cameras", camera("cam-r", "녹화"));
  ASSERT_TRUE(waitSynced());
  const int64_t b_seq = b_.db->lastSeq();
  b_.db->upsert("cameras", {{"id", "cam-r"}, {"rtsp_cache", R"({"record":{"sdp":"v=0 b"}})"}});
  EXPECT_EQ(b_.db->lastSeq(), b_seq);  // 항목 없음 — 행은 바뀜
  EXPECT_NE(b_.db->query("SELECT rtsp_cache FROM cameras WHERE id='cam-r'")[0]["rtsp_cache"].get<std::string>().find("v=0 b"),
            std::string::npos);
  // Active 의 다음 쓰기가 그대로 이어 붙는다(갈라짐 · 스냅숏 없음)
  const int snaps = b_.cluster->status()["replication"]["snapshots"].get<int>();
  a_.db->upsert("cameras", camera("cam-r2", "다음"));
  ASSERT_TRUE(waitFor([&] { return b_.has("cameras", "cam-r2"); }));
  EXPECT_EQ(b_.db->lastSeq(), a_.db->lastSeq());
  EXPECT_EQ(b_.cluster->status()["replication"]["snapshots"].get<int>(), snaps);
}

// 리뷰2 M1 — 쓰기 가드를 지난 요청의 트랜잭션이 Fenced 로 바뀐 뒤 돌아도 oplog 에 남는다(행만 바뀌고 흔적이 사라지지
// 않게 — 반동기 확인(C6)이 그 seq 로 504 를 낸다). 기록을 빼는 것은 따르는 상태(Standby · Syncing · Candidate)뿐.
TEST_F(ClusterTest, FencedNodeStillRecordsLocalWrites) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  witness_.down();
  b_.down();
  ASSERT_TRUE(waitFor([&] { return a_.state() == State::Fenced; }));
  const int64_t n = a_.db->lastSeq();
  a_.db->upsert("cameras", camera("cam-f", "격리 중 쓰기"));
  EXPECT_EQ(a_.db->lastSeq(), n + 1);  // 항목이 남는다
  EXPECT_EQ(a_.db->oplogAfter(n, 1).at(0).table, "cameras");
}

// 새 판(schema_version 이 더 큰) 항목을 받은 옛 판 Standby 는 적용을 멈추고 syncing(schema_behind)로 남는다(PRD R7.4 ·
// R7.8 · R7.10-11). 그 앞 항목은 적용, 그 뒤는 적용 안 함, 감사 cluster.schema_behind 는 들어갈 때 한 번, status 에
// sync_reason. 장애 때 승격은 한다(R7.8 — 화면 경고) — can_promote 는 true.
TEST_F(ClusterTest, NewerSchemaEntryStopsStandbyAsSchemaBehind) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitSynced());
  b_.cluster->stop();
  a_.db->upsert("cameras", camera("cam-old", "옛 판 항목"));
  a_.db->upsert("cameras", camera("cam-new", "새 판 항목"));
  const int64_t newer = a_.db->lastSeq();
  a_.db->exec("UPDATE oplog SET schema_version = ? WHERE seq = ?", {db::Database::schemaVersion() + 1, newer});
  a_.db->upsert("cameras", camera("cam-after", "그 뒤"));
  b_.cluster->start();
  ASSERT_TRUE(waitFor([&] { return b_.state() == State::Syncing; })) << b_.cluster->status().dump();
  EXPECT_TRUE(b_.has("cameras", "cam-old"));
  EXPECT_FALSE(b_.has("cameras", "cam-new"));
  EXPECT_FALSE(b_.has("cameras", "cam-after"));
  EXPECT_EQ(b_.db->lastSeq(), newer - 1);
  const json st = b_.cluster->status();
  EXPECT_EQ(st["sync_reason"], "schema_behind");
  EXPECT_EQ(st["role"], "syncing");
  EXPECT_TRUE(st["can_promote"].get<bool>());
  // 여러 바퀴가 지나도 syncing 그대로 · 감사는 한 번
  EXPECT_TRUE(holdsFor([&] { return b_.state() == State::Syncing; }, std::chrono::milliseconds(kHeartbeatMs * 5)));
  {
    std::lock_guard lk(b_.mu);
    EXPECT_EQ(std::count(b_.audits.begin(), b_.audits.end(), "cluster.schema_behind"), 1);
  }
  EXPECT_TRUE(a_.cluster->status()["sync_reason"].is_null());
  // SSE cluster(H2-B1): syncing 으로 들어가면 event syncing(reason schema_behind) — failover 로 떨어지지 않는다
  const auto sy = b_.lastEvent("syncing");
  ASSERT_TRUE(sy);
  EXPECT_EQ((*sy)["reason"], "schema_behind");
  EXPECT_EQ((*sy)["state"], "syncing");
  EXPECT_FALSE(b_.lastEvent("failover"));

  // 장애 때 승격은 한다(R7.8) — Active 가 되면 sync_reason 을 지운다(리뷰 MINOR — 승격 뒤에도 syncing 이유가 남지 않게)
  a_.down();
  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  EXPECT_TRUE(b_.cluster->status()["sync_reason"].is_null()) << b_.cluster->status().dump();
  ASSERT_TRUE(waitFor([&] { return b_.lastEvent("failover").has_value(); }));  // 상태를 바꾼 뒤 낸다(위 묶음 ⑥ 불안정과 같은 꼴)
  const auto fo = b_.lastEvent("failover");  // Active 가 A → B 로 바뀌었다
  EXPECT_EQ((*fo)["active_node"], "node-b");
}

// 반동기(PRD R7.4 · H2 C6): 보안 분류 쓰기는 Standby 확인(ack) 또는 증인 보관함에 맡긴 뒤에 돌아온다. 둘 다 안 되면
// 504 replication_pending(감사 cluster.replication_pending) — 이 노드에는 커밋됐다. 일반 쓰기는 기다리지 않는다.
TEST_F(ClusterTest, SecurityWriteWaitsForStandbyAckOrWitnessHold) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitSynced());
  // ① Standby 가 받아 확인 — 보관함은 쓰지 않는다
  EXPECT_NO_THROW(a_.db->upsert("users", {{"id", "u-ack"}, {"username", "ack"}}));
  EXPECT_TRUE(witness_.holds().empty());
  // ② Standby 가 없으면 증인 보관함에 맡긴다(그 seq · 이 노드 · CK 암호문)
  b_.down();
  EXPECT_NO_THROW(a_.db->upsert("users", {{"id", "u-held"}, {"username", "held"}}));
  const json h = witness_.holds();
  ASSERT_EQ(h.size(), 1u) << h.dump();
  EXPECT_EQ(h[0]["seq"], a_.db->lastSeq());
  EXPECT_EQ(h[0]["node"], "node-a");
  // ③ 증인에도 닿지 않으면 504(ReplicationPending) · 감사 — 쓰기는 이 노드에 남는다
  wa_->cut = true;
  EXPECT_THROW(a_.db->upsert("users", {{"id", "u-pending"}, {"username", "pending"}}), db::ReplicationPending);
  EXPECT_TRUE(a_.has("users", "u-pending"));
  EXPECT_TRUE(a_.audited("cluster.replication_pending"));
  // 일반 쓰기는 기다리지 않는다
  EXPECT_NO_THROW(a_.db->upsert("layouts", {{"user_id", "u-held"}, {"version", 1}}));
}

// 리뷰2 M1(C6) — 실제 두 노드 복제에서 Standby 의 확인이 Active 의 마지막 seq 까지 닿는다: 증인이 끊겨도 보안 쓰기가
// 1초(ack_wait_ms) 안에 성공하고 보관함을 쓰지 않는다. 롱 폴링은 따라잡은 Standby 를 기다리게 한다(바로 깨어남).
TEST_F(ClusterTest, RealReplicationAcksLatestSeqWithoutWitness) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitSynced());
  ASSERT_TRUE(waitFor([&] {
    return a_.cluster->status()["peers"][0].value("acked_seq", int64_t{-1}) == a_.db->lastSeq();
  }));  // 확인이 lastSeq − 1 에 멈추지 않는다
  wa_->cut = true;  // 증인 보관함으로는 못 간다 — Standby 확인만으로
  for (int i = 0; i < 3; ++i) {
    const auto t0 = std::chrono::steady_clock::now();
    EXPECT_NO_THROW(a_.db->upsert("users", {{"id", "u-real-" + std::to_string(i)}, {"username", "real-" + std::to_string(i)}}));
    EXPECT_LT(std::chrono::steady_clock::now() - t0, std::chrono::milliseconds(1000)) << i;
  }
  EXPECT_TRUE(witness_.holds().empty());
  EXPECT_FALSE(a_.audited("cluster.replication_pending"));
}

// 리뷰2 MINOR 3(C6) — 갈라진 꼬리를 가진 노드의 acked 는 확인으로 치지 않는다(거짓 확인 → 보안 쓰기 유실 방지):
// 그 seq 의 Active 항목 epoch 와 acked_epoch 가 같을 때만 확인이 그 seq 까지 오른다.
TEST_F(ClusterTest, DivergedAckedDoesNotRaiseAck) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitSynced());
  b_.cluster->stop();  // 시험이 직접 부른다
  a_.db->upsert("cameras", camera("cam-tail", "Active 의 마지막"));
  const int64_t n = a_.db->lastSeq();
  const int64_t ep = a_.db->oplogAfter(n - 1, 1).at(0).epoch;
  const auto as_b = pki_.tls("node-b");
  auto ask = [&](int64_t acked_epoch) {
    return peertest::peerCall(as_b, a_.peer_port, "node-a", "GET",
                              "/api/v1/cluster/oplog?after=" + std::to_string(n - 1) + "&acked=" + std::to_string(n) +
                                  "&acked_epoch=" + std::to_string(acked_epoch))
        .status;
  };
  ASSERT_EQ(ask(ep + 7), 200);  // 같은 seq 를 다른 epoch 로 가졌다 — 갈라진 꼬리(옛 Active)
  EXPECT_EQ(a_.cluster->status()["peers"][0]["acked_seq"], n - 1);  // after 까지만
  ASSERT_EQ(ask(ep), 200);  // 같은 항목 — 확인이 n 까지
  EXPECT_EQ(a_.cluster->status()["peers"][0]["acked_seq"], n);
}

// 리뷰2 M1(C4)의 짝 — 쓰기 가드를 지나 Fenced 뒤 커밋된 보안 쓰기는 그 seq 로 504(새 Active 에 없을 수 있다)
TEST_F(ClusterTest, SecurityWriteCommittedAfterFencedIsPending) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  witness_.down();
  b_.down();
  ASSERT_TRUE(waitFor([&] { return a_.state() == State::Fenced; }));
  try {
    a_.db->upsert("users", {{"id", "u-fenced"}, {"username", "fenced"}});
    ADD_FAILURE() << "Fenced 뒤 보안 쓰기가 성공으로 돌아왔다";
  } catch (const db::ReplicationPending& e) {
    EXPECT_EQ(e.seq, a_.db->lastSeq());
  }
}

// C5 리뷰 MINOR 3 — schema_behind Standby 는 새 판을 확인하지 못한다: 그 ack 를 기다리지 않고 바로 증인 보관함으로
TEST_F(ClusterTest, SchemaBehindStandbyIsNotWaitedFor) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitSynced());
  b_.cluster->stop();
  a_.db->upsert("cameras", camera("cam-new", "새 판"));
  a_.db->exec("UPDATE oplog SET schema_version = ? WHERE seq = ?", {db::Database::schemaVersion() + 1, a_.db->lastSeq()});
  b_.cluster->start();
  ASSERT_TRUE(waitFor([&] { return a_.cluster->status()["peers"][0].value("state", "") == "syncing"; }));
  EXPECT_NO_THROW(a_.db->upsert("users", {{"id", "u-behind"}, {"username", "behind"}}));
  EXPECT_EQ(witness_.holds().size(), 1u);
}

// 성공 응답을 받은 보안 변경은 잃지 않는다(PRD R7.4): Standby 가 없어 증인 보관함에 맡긴 변경을, 승격한 노드가 첫 쓰기
// 전에 받아 새 epoch 의 새 seq 로 다시 적고 origin 을 남긴다. 같은 원본은 두 번 적지 않는다.
TEST_F(ClusterTest, RevocationHeldByWitnessSurvivesFailover) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitSynced());
  b_.cluster->stop();  // Standby 가 받지 못한다 — 보안 쓰기는 증인 보관함으로
  ASSERT_NO_THROW(a_.db->upsert("users", {{"id", "u-revoked"}, {"username", "revoked"}}));
  const int64_t held = a_.db->lastSeq();
  ASSERT_EQ(witness_.holds().size(), 1u);
  EXPECT_FALSE(b_.has("users", "u-revoked"));
  a_.down();
  b_.cluster->start();
  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  EXPECT_TRUE(b_.has("users", "u-revoked"));
  const std::string origin = "node-a:1:" + std::to_string(held);
  EXPECT_TRUE(b_.db->hasOrigin(origin));
  const auto again = b_.db->query("SELECT COUNT(*) AS n FROM oplog WHERE origin = ?", {origin});
  EXPECT_EQ(again[0]["n"], 1);
  // 다시 승격해도(같은 보관함) 같은 원본은 두 번 적지 않는다 — 내려갔다 오르는 경우는 다음 epoch 에서
  EXPECT_EQ(b_.cluster->epoch(), 2);
}

// 리뷰 F1(C7) — 승격 노드는 보관함을 끝까지(페이지마다) 읽어 가장 최근 보안 변경까지 다시 적는다. 열 수 없는 항목은
// 감사 cluster.holds_incomplete 와 status holds_warning 으로 드러내고 승격은 계속한다.
TEST_F(ClusterTest, RewriteReadsEveryHoldPageAndReportsUnreadable) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitSynced());
  const auto as_a = pki_.tls("node-a");
  auto post = [&](int64_t seq, const std::vector<uint8_t>& blob) {
    const json body = {{"node", "node-a"}, {"epoch", 1}, {"seq", seq}, {"blob", nvr::base64Encode(blob)}};
    return peertest::peerCall(as_a, witness_.port, kWitnessId, "POST", "/api/v1/witness/hold", body.dump()).status;
  };
  // 페이지(10)를 두 번 넘는 25건 — 각 항목은 users 한 행(시험 봉인 「aad|평문」)
  const int64_t base = 100000;
  for (int i = 0; i < 25; ++i) {
    const int64_t seq = base + i;
    const json entry = {{"seq", seq}, {"epoch", 1}, {"ts_us", 1}, {"table", "users"}, {"op", "upsert"},
                        {"pk", {{"id", "u-h" + std::to_string(i)}}},
                        {"json", {{"id", "u-h" + std::to_string(i)}, {"username", "held-" + std::to_string(i)}}}, {"class", "security"}};
    const std::string text = "nvr-hold/1/" + std::to_string(seq) + "|" + json::array({entry}).dump();
    ASSERT_EQ(post(seq, std::vector<uint8_t>(text.begin(), text.end())), 200);
  }
  const std::string junk = "열 수 없는 암호문";
  ASSERT_EQ(post(base + 99, std::vector<uint8_t>(junk.begin(), junk.end())), 200);  // CK 가 다른 노드의 것처럼

  a_.down();
  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  EXPECT_TRUE(b_.has("users", "u-h0"));
  EXPECT_TRUE(b_.has("users", "u-h24"));  // 마지막 페이지의 가장 최근 항목까지
  EXPECT_TRUE(b_.audited("cluster.holds_incomplete"));
  const json w = b_.cluster->status()["holds_warning"];
  ASSERT_TRUE(w.is_object()) << b_.cluster->status().dump();
  EXPECT_EQ(w["unreadable"], 1);
  EXPECT_EQ(w["rewritten"], 25);
}

// CK 합류 배포(PRD R1.5 · H2 C10): Standby 는 따르는 Active 에서 CK 를 노드 간 mTLS 로 한 번 받아 같은 버전으로 자기
// KEK 에 감싼다(ck_import) · 감사 cluster.ck_received(키 값은 싣지 않음). Active 만 내준다 — Standby 에 물으면 409.
TEST_F(ClusterTest, StandbyReceivesClusterConfigKeyFromActive) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitFor([&] {
    std::lock_guard lk(ck_mu_);
    return !ck_imports_["node-b"].empty();
  }));
  EXPECT_TRUE(holdsFor([&] {
    std::lock_guard lk(ck_mu_);
    return ck_imports_["node-b"].size() == 1;  // 같은 Active 에서는 한 번
  }, std::chrono::milliseconds(kHeartbeatMs * 5)));
  {
    std::lock_guard lk(ck_mu_);
    const json got = ck_imports_["node-b"][0]["keys"];
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0]["version"], 1);
    EXPECT_EQ(nvr::base64Decode(got[0]["key"].get<std::string>()), std::vector<uint8_t>(32, 'a'));  // A 의 CK
    EXPECT_TRUE(ck_imports_["node-a"].empty());  // Active 는 받지 않는다
  }
  EXPECT_TRUE(b_.audited("cluster.ck_received"));
  // 같은 번호의 자기 CK(값 'b')와 받은 것('a')이 다르다 — 덮기 전에 감사(리뷰2 MINOR ①)
  EXPECT_TRUE(b_.audited("cluster.ck_replaced"));
  // 받은 뒤 안 열리는 봉인(카메라 비밀번호 등)은 세어 감사 · status 경고 — 조용한 유실을 드러낸다
  EXPECT_TRUE(b_.audited("cluster.ck_secrets_unreadable"));
  const json w = b_.cluster->status()["ck_warning"];
  ASSERT_TRUE(w.is_object()) << b_.cluster->status().dump();
  EXPECT_EQ(w["unreadable_secrets"], 2);
  EXPECT_TRUE(a_.cluster->status()["ck_warning"].is_null());
  const auto asked_standby =
      peertest::peerCall(pki_.tls("node-a"), b_.peer_port, "node-b", "GET", "/api/v1/cluster/config-key");
  EXPECT_EQ(asked_standby.status, 409);
}

// 리뷰 F2(C7) — 보존 나이(hold_max_age_ms)보다 오래된 보관 항목은 세지도 다시 적지도 않는다: 그 나이면 정상 복제나 앞
// 승격이 이미 처리했고, 그 seq · origin 은 oplog 보존 정리로 지워져 「건너뜀」 거짓 경고만 낸다. 보존 안의 못 여는 항목은
// 여전히 감사한다.
TEST_F(ClusterTest, HoldsOlderThanRetentionAreIgnored) {
  ASSERT_NO_FATAL_FAILURE(makeNodes(false));
  // 보존 나이는 장애 승격(임대 2초 만료 — 약 2초)보다 넉넉히 길어야 「보존 안」 항목이 승격 때도 보존 안이다(리뷰2 MINOR ①)
  b_.cfg.hold_max_age_ms = 8000;
  ASSERT_NO_FATAL_FAILURE(a_.up());
  ASSERT_NO_FATAL_FAILURE(b_.up());
  ASSERT_TRUE(waitFor([&] { return a_.active() && a_.cluster->status()["peers"][0]["state"] == "standby"; }));
  const auto as_a = pki_.tls("node-a");
  const int64_t a_epoch = a_.cluster->epoch();  // A 를 내린 뒤에도 그 epoch 로 올린다(임대는 아직 A)
  auto post = [&](int64_t seq, const std::string& text) {
    const json body = {{"node", "node-a"}, {"epoch", a_epoch}, {"seq", seq},
                       {"blob", nvr::base64Encode(std::vector<uint8_t>(text.begin(), text.end()))}};
    return peertest::peerCall(as_a, witness_.port, kWitnessId, "POST", "/api/v1/witness/hold", body.dump()).status;
  };
  const json old_entry = {{"seq", 1}, {"epoch", 1}, {"ts_us", 1}, {"table", "users"}, {"op", "upsert"},
                          {"pk", {{"id", "u-old"}}}, {"json", {{"id", "u-old"}, {"username", "old"}}}, {"class", "security"}};
  ASSERT_EQ(post(1, "nvr-hold/1/1|" + json::array({old_entry}).dump()), 200);  // seq 1 — 보존 정리로 지워진 자리처럼
  ASSERT_EQ(post(2, "깨진 옛 항목"), 200);
  // 옛 항목이 이미 보존 나이를 넘은 뒤에 A 를 내린다(증인 · 승격 노드가 쓰는 같은 시계 nowUs 로 조건 대기) — 승격이
  // 얼마나 걸리든 옛 항목은 늙었고, 보존 안 항목은 승격이 8초 안이면 보존 안이다(평소 약 2초 — 여유 약 6초)
  const int64_t posted_us = nvr::nowUs();
  ASSERT_TRUE(waitFor([&] { return nvr::nowUs() - posted_us > int64_t{8000} * 1000; }, std::chrono::milliseconds(12000)));
  a_.down();
  ASSERT_EQ(post(100000, "보존 안의 깨진 항목"), 200);  // 이것만 센다

  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  const json w = b_.cluster->status()["holds_warning"];
  ASSERT_TRUE(w.is_object()) << b_.cluster->status().dump();
  EXPECT_EQ(w["unreadable"], 1);  // 보존 안의 것만
  EXPECT_EQ(w["skipped"], 0);     // 옛 항목은 건너뜀으로 세지 않는다
  EXPECT_EQ(w["rewritten"], 0);
  EXPECT_FALSE(b_.has("users", "u-old"));
}

TEST_F(ClusterTest, LeaseVoteRejectsBadRequests) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  const auto as_a = pki_.tls("node-a");
  auto lease = [&](const json& body) {
    return peertest::peerCall(as_a, b_.peer_port, "node-b", "POST", "/api/v1/cluster/lease", body.dump());
  };
  EXPECT_EQ(lease({{"op", "steal"}, {"node", "node-a"}}).status, 400);
  // 다른 노드(여기서는 B 자신)의 이름으로 표를 달라는 요청 — 본문 node 는 인증서의 node_id 여야 한다.
  EXPECT_EQ(lease({{"op", "renew"}, {"node", "node-b"}}).status, 403);
  EXPECT_EQ(lease({{"op", "renew"}, {"node", "node-x"}, {"epoch_seen", 1}}).code(), "forbidden");
  // 지금 기록({node-a, 1})과 epoch 가 다른 갱신은 거절하고 기록을 그대로 돌려준다.
  auto r = lease({{"op", "renew"}, {"node", "node-a"}, {"epoch_seen", 0}});
  ASSERT_EQ(r.status, 200);
  EXPECT_FALSE(r.body["granted"].get<bool>());
  EXPECT_EQ(r.body["holder"], "node-a");
  EXPECT_EQ(r.body["epoch"], 1);
  EXPECT_GT(r.body["remaining_ms"].get<int>(), 0);
}

// R20.2 세션 예산 — 노드는 하트비트 camera_sessions 로 카메라별 세션 수를 알리고, 피어는 그 합을 센다. 하트비트가 끊긴
// 노드의 마지막 값은 부르는 쪽이 준 나이(카메라 Session timeout) 안에서만 센다.
TEST_F(ClusterTest, HeartbeatCarriesCameraSessionsAndPeersSumThem) {
  a_.camera_sessions = [] { return json{{"cam-1", 2}, {"cam-2", 1}}; };
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitFor([&] { return b_.cluster->peerCameraSessions("cam-1", 3'000'000) == 2; }));
  EXPECT_EQ(b_.cluster->peerCameraSessions("cam-2", 3'000'000), 1);
  EXPECT_EQ(b_.cluster->peerCameraSessions("cam-x", 3'000'000), 0);
  EXPECT_EQ(a_.cluster->peerCameraSessions("cam-1", 3'000'000), 0);  // B 는 세션이 없다(빈 값)
  to_a_->cut = true;  // B 가 A 의 하트비트를 못 받는다
  ASSERT_TRUE(waitFor([&] { return b_.cluster->peerCameraSessions("cam-1", 1'000'000) == 0; }));
  EXPECT_EQ(b_.cluster->peerCameraSessions("cam-1", 600'000'000), 2);  // 끊긴 노드의 남은 세션으로는 아직 센다
}

// S14 이중화 상태 화면(U-019 S14a) — GET /cluster/status 는 자기 · 피어의 역할을 role 로(state 와 같은 값), 임대 길이
// lease_ms, 노드별 녹화 카메라 수 · 라이브 중계 수(피어 것은 하트비트로), 피어 하트비트 왕복 · 연속 실패를 낸다.
TEST_F(ClusterTest, StatusCarriesRoleLeaseLoadAndHeartbeatHealth) {
  a_.node_load = [] { return json{{"cameras", 3}, {"live_relay", 1}}; };
  b_.node_load = [] { return json{{"cameras", 2}, {"live_relay", 0}}; };
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitFor([&] {
    const auto s = a_.cluster->status();
    return s["peers"][0].value("role", "") == "standby" && s["peers"][0].value("cameras", -1) == 2;
  }));
  const json s = a_.cluster->status();
  EXPECT_EQ(s["role"], "active");
  EXPECT_EQ(s["role"], s["state"]);
  EXPECT_EQ(s["lease_ms"], a_.cfg.lease_ms);
  EXPECT_EQ(s["cameras"], 3);
  EXPECT_EQ(s["live_relay"], 1);
  const json& peer = s["peers"][0];
  EXPECT_EQ(peer["role"], peer["state"]);
  EXPECT_EQ(peer["live_relay"], 0);
  EXPECT_GE(peer["heartbeat_rtt_ms"].get<double>(), 0.0);
  EXPECT_EQ(peer["heartbeat_failures"], 0);
  // 피어의 수(B 2 · 0)는 B 의 하트비트로 왔다 — B 쪽에서 본 A 도 같다
  ASSERT_TRUE(waitFor([&] { return b_.cluster->status()["peers"][0].value("live_relay", -1) == 1; }));
  EXPECT_EQ(b_.cluster->status()["peers"][0]["cameras"], 3);

  to_b_->cut = true;  // A 가 B 의 하트비트를 못 받는다 — 연속 실패가 쌓이고 역할은 모름
  ASSERT_TRUE(waitFor([&] { return a_.cluster->status()["peers"][0].value("heartbeat_failures", 0) >= 2; }));
  EXPECT_EQ(a_.cluster->status()["peers"][0]["role"], "unknown");
}

// S14b — 노드 부하(cpu_pct · rx_mbps · write_mbs)도 하트비트로 피어에 가고 status 에 실린다. 음수 · 숫자 아닌 값은 뺀다.
TEST_F(ClusterTest, NodeLoadNumbersTravelInHeartbeat) {
  a_.node_load = [] { return json{{"cpu_pct", 12.5}, {"rx_mbps", 40.0}, {"write_mbs", 3.5}, {"cameras", 1}, {"live_relay", -1}}; };
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  const json self = a_.cluster->status();
  EXPECT_DOUBLE_EQ(self["cpu_pct"].get<double>(), 12.5);
  EXPECT_FALSE(self.contains("live_relay"));
  ASSERT_TRUE(waitFor([&] { return b_.cluster->status()["peers"][0].contains("cpu_pct"); }));
  const json peer = b_.cluster->status()["peers"][0];
  EXPECT_DOUBLE_EQ(peer["cpu_pct"].get<double>(), 12.5);
  EXPECT_DOUBLE_EQ(peer["rx_mbps"].get<double>(), 40.0);
  EXPECT_DOUBLE_EQ(peer["write_mbs"].get<double>(), 3.5);
  EXPECT_EQ(peer["cameras"], 1);
  EXPECT_FALSE(peer.contains("live_relay"));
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
  EXPECT_EQ(na[1].url, b_.cfg.self_url);  // 클라이언트에 알리는 주소는 피어 하트비트의 REST 주소다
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
  ASSERT_NO_FATAL_FAILURE(makeNodes(false));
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
  // active() 는 state_ 가 Active 가 된 순간 참 — promoted 는 그 뒤 on_state_change 에서 는다(상태 확인 직후 단언, 같은 꼴 찾기)
  ASSERT_TRUE(waitFor([&] { return b_.promoted >= 1; }));
  EXPECT_EQ(b_.promoted, 1);
  EXPECT_EQ(b_.cluster->nodes()[0].role, "active");
  // SSE cluster: A 가 하트비트에 답하지 않으면 peer_down(peer = node-a), 승격은 failover · active_node node-b
  const auto down = b_.lastEvent("peer_down");
  ASSERT_TRUE(down);
  EXPECT_EQ((*down)["peer"], "node-a");
  ASSERT_TRUE(waitFor([&] { return b_.lastEvent("failover").has_value(); }));  // 상태를 바꾼 뒤 낸다(묶음 ⑥ 불안정과 같은 꼴)
  const auto fo = b_.lastEvent("failover");
  EXPECT_EQ((*fo)["state"], "active");
  EXPECT_EQ((*fo)["active_node"], "node-b");
  EXPECT_EQ((*fo)["epoch"], 2);
  auto h = b_.history();
  ASSERT_FALSE(h.empty());
  EXPECT_EQ(h.back()["epoch"], 2);
  EXPECT_EQ(h.back()["node_id"], "node-b");
  EXPECT_EQ(h.back()["reason"], "failover");
  EXPECT_EQ(h.back()["prev_node"], "node-a");
  // 승격 순간의 마지막 seq — 새 epoch 의 첫 oplog 항목이 바로 그 epoch_history 행이다(복제된다, H2 C7)
  const int64_t start = h.back()["start_seq"].get<int64_t>();
  const auto first = b_.db->oplogAfter(start, 1);
  ASSERT_EQ(first.size(), 1u);
  EXPECT_EQ(first[0].table, "epoch_history");
  EXPECT_EQ(first[0].epoch, 2);  // epoch 를 먼저 올린 뒤 적었다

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
  a_.peer_port = nvr::test::allocatePort();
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
  // SSE cluster(R12.4): 두 노드 모두 event switchover — 새 Active 는 B, epoch 2, nodes 에 두 노드
  const auto ea = a_.lastEvent("switchover"), eb = b_.lastEvent("switchover");
  ASSERT_TRUE(ea && eb);
  EXPECT_EQ((*ea)["state"], "standby");
  EXPECT_EQ((*eb)["state"], "active");
  EXPECT_EQ((*eb)["active_node"], "node-b");
  EXPECT_EQ((*eb)["epoch"], 2);
  ASSERT_EQ((*eb)["nodes"].size(), 2u);
  EXPECT_EQ((*eb)["nodes"][0]["id"], "node-b");
  EXPECT_EQ((*eb)["nodes"][0]["state"], "active");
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
// S14c 유지보수 모드(PRD R7.9): Active 가 받아 하트비트로 그 Standby 에 알린다. 켜진 동안 그 노드는 자동 승격하지 않고
// (Active 가 죽어도), 그 노드로의 수동 전환은 409. 끄기는 유지보수 노드 자신도 받는다 — 끄면 정상 획득으로 오른다.
TEST_F(ClusterTest, MaintenanceStopsAutoPromotionUntilEndedOnThatNode) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  const std::string token = login(a_);
  ASSERT_FALSE(token.empty());
  httplib::Headers bearer{{"Authorization", "Bearer " + token}};
  ASSERT_TRUE(waitFor([&] { return a_.cluster->status()["peers"][0]["state"] == "standby"; }));
  auto maint = [&](uint16_t port, const httplib::Headers& h, const json& body) {
    return call(port, "POST", "/api/v1/cluster/maintenance", h, body.dump());
  };

  EXPECT_EQ(maint(a_.port, {}, {{"enable", true}, {"node", "node-b"}, {"reason", "점검"}}).status, 401);
  EXPECT_EQ(maint(a_.port, bearer, {{"enable", true}, {"node", "node-b"}, {"reason", "  "}}).status, 400);  // 사유 필수
  EXPECT_EQ(maint(a_.port, bearer, {{"enable", true}, {"node", "node-a"}, {"reason", "점검"}}).status, 400);  // 자기
  EXPECT_EQ(maint(a_.port, bearer, {{"enable", true}, {"node", "node-x"}, {"reason", "점검"}}).status, 400);  // 모르는 노드
  EXPECT_FALSE(a_.audited("cluster.maintenance"));

  auto on = maint(a_.port, bearer, {{"enable", true}, {"node", "node-b"}, {"reason", "디스크 교체"}});
  ASSERT_EQ(on.status, 200) << on.body.dump();
  EXPECT_EQ(on.body["role"], "active");  // 응답은 새 status
  EXPECT_EQ(on.body["maintenance"]["node"], "node-b");
  EXPECT_EQ(on.body["maintenance"]["reason"], "디스크 교체");
  EXPECT_TRUE(a_.audited("cluster.maintenance"));
  // 이미 켜져 있으면 다른 노드는 못 켠다 · 켜기는 Active 만
  EXPECT_EQ(maint(a_.port, bearer, {{"enable", true}, {"node", "node-b"}, {"reason", "또"}}).status, 409);

  // B 가 하트비트로 안다 — 자기 status 에도 보이고 승격 불가
  ASSERT_TRUE(waitFor([&] { return b_.cluster->status().contains("maintenance"); }));
  EXPECT_EQ(b_.cluster->status()["maintenance"]["node"], "node-b");
  EXPECT_FALSE(b_.cluster->status()["can_promote"].get<bool>());
  // A 는 B 의 다음 하트비트(유지보수를 안 뒤)로 안다 — 그 전 하트비트의 true 가 남아 있을 수 있다
  ASSERT_TRUE(waitFor([&] { return a_.cluster->status()["peers"][0].value("can_promote", true) == false; }));
  EXPECT_EQ(call(a_.port, "POST", "/api/v1/cluster/switchover", bearer).status, 409);  // 먼저 끝낸다
  EXPECT_EQ(a_.state(), State::Active);

  // Active 가 살아 있으면 B 자신은 끄지 못한다 — B 에서 끄면 다음 하트비트가 다시 켜 200 · 감사가 거짓이 된다(리뷰2 ②)
  const std::string tb = login(b_);
  ASSERT_FALSE(tb.empty());
  httplib::Headers bearer_b{{"Authorization", "Bearer " + tb}};
  const auto early = maint(b_.port, bearer_b, {{"enable", false}, {"node", "node-b"}, {"reason", "B 에서"}});
  EXPECT_EQ(early.status, 409) << early.body.dump();
  EXPECT_FALSE(b_.audited("cluster.maintenance"));
  EXPECT_EQ(b_.cluster->status()["maintenance"]["node"], "node-b");

  // Active 가 죽어도 B 는 오르지 않는다(임대 L + Δ 가 끝나고 실패가 쌓인 뒤에도)
  a_.down();
  ASSERT_TRUE(waitFor([&] { return b_.cluster->status()["fail_count"].get<int>() >= 3; }));
  EXPECT_TRUE(holdsFor([&] { return !b_.active(); }, std::chrono::milliseconds((kLeaseMs + kGraceMs) * 2)));
  EXPECT_EQ(b_.promoted, 0);

  // 남은 노드 자신이 끝낸다(Active 가 없을 때 자동 승격을 되살리는 길) — 그 뒤 정상 획득으로 오른다
  EXPECT_EQ(maint(b_.port, bearer_b, {{"enable", true}, {"node", "node-a"}, {"reason", "x"}}).status, 409);  // 켜기는 Active 만
  auto off = maint(b_.port, bearer_b, {{"enable", false}, {"node", "node-b"}, {"reason", "교체 끝"}});
  ASSERT_EQ(off.status, 200) << off.body.dump();
  EXPECT_FALSE(off.body.contains("maintenance"));
  EXPECT_TRUE(b_.audited("cluster.maintenance"));
  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  EXPECT_EQ(b_.cluster->epoch(), 2);
}

// 리뷰2 ① — 유지보수 중인 노드가 Active 가 되면(여기서는 force-active) 자기 이름 기록을 지운다. 남겨 두면 그 노드가 뒤에
// Fenced · Standby 로 내려왔을 때 스스로 재획득하지 못한다.
TEST_F(ClusterTest, BecomingActiveClearsOwnMaintenance) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  const std::string token = login(a_);
  httplib::Headers bearer{{"Authorization", "Bearer " + token}};
  ASSERT_TRUE(waitFor([&] { return a_.cluster->status()["peers"][0]["state"] == "standby"; }));
  ASSERT_EQ(call(a_.port, "POST", "/api/v1/cluster/maintenance", bearer,
                 json{{"enable", true}, {"node", "node-b"}, {"reason", "점검"}}.dump())
                .status,
            200);
  ASSERT_TRUE(waitFor([&] { return b_.cluster->status().contains("maintenance"); }));
  ASSERT_FALSE(b_.db->localGet("cluster.maintenance").empty());

  witness_.down();
  a_.down();
  ASSERT_EQ(cluster::forceActive(b_.db_path, "", "A · 증인 동시 장애", {"DOMAIN-op", "elevated"}), 0);
  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  EXPECT_FALSE(b_.cluster->status().contains("maintenance"));
  EXPECT_EQ(b_.db->localGet("cluster.maintenance"), "");
}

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
  // setState 는 state_ 를 바꾼 뒤 감사 cluster.fenced → on_state_change(fenced 수) 순으로 부른다 — 둘 다 기다린다(묶음 ⑦-2 불안정)
  ASSERT_TRUE(waitFor([&] { return a_.fenced >= 1 && a_.audited("cluster.fenced"); }));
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

// conflict 대장(PRD R7.4 · H2 C8): 격리된 옛 Active 가 그 사이 쓴 꼬리(새 Active 의 epoch_history 갈래점 뒤 · 옛 epoch)는
// 돌아와서 POST /cluster/conflicts 로 새 Active 에 올린 **뒤에만** 스냅숏을 받는다. 새 Active 는 repl_conflicts 에
// pending 으로 남기고(감사 cluster.conflict), GET /cluster/conflicts 로 본다. 다시 따라도 같은 항목은 두 번 올라가지 않는다.
TEST_F(ClusterTest, DivergedTailGoesToConflictLedger) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitSynced());
  to_a_->cut = true;  // B 가 A 의 oplog 를 당기지 못한다(끊지 않으면 꼬리가 그냥 복제된다)
  to_b_->cut = true;
  wa_->cut = true;
  a_.db->upsert("cameras", camera("cam-lost", "격리 중 쓴 것"));  // A 는 아직 임대 안 — 옛 epoch 의 꼬리
  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  EXPECT_FALSE(b_.has("cameras", "cam-lost"));
  to_a_->cut = false;
  to_b_->cut = false;
  wa_->cut = false;
  ASSERT_TRUE(waitFor([&] { return a_.state() == State::Standby && a_.cluster->epoch() == 2; }));
  ASSERT_TRUE(waitFor([&] { return b_.count("repl_conflicts") == 1; }));
  // SSE cluster(H2-B2): 대장에 항목이 생기면 event conflict_ledger{pending} — 분할 뇌 conflict 와 다른 이름
  ASSERT_TRUE(waitFor([&] { return b_.lastEvent("conflict_ledger").has_value(); }));
  EXPECT_EQ((*b_.lastEvent("conflict_ledger"))["pending"], 1);
  EXPECT_FALSE(b_.lastEvent("conflict"));
  ASSERT_TRUE(waitFor([&] { return !a_.has("cameras", "cam-lost"); }));  // 올린 뒤 스냅숏을 받았다
  const auto row = b_.db->query("SELECT * FROM repl_conflicts")[0];
  EXPECT_EQ(row["origin_node"], "node-a");
  EXPECT_EQ(row["table"], "cameras");
  EXPECT_EQ(row["state"], "pending");
  EXPECT_EQ(row["epoch"], 1);
  EXPECT_TRUE(b_.audited("cluster.conflict"));
  // 관리 REST 로 본다
  const std::string token = login(b_);
  ASSERT_FALSE(token.empty());
  auto got = call(b_.port, "GET", "/api/v1/cluster/conflicts", {{"Authorization", "Bearer " + token}});
  ASSERT_EQ(got.status, 200) << got.body.dump();
  ASSERT_EQ(got.body.size(), 1u);
  EXPECT_EQ(got.body[0]["pk"]["id"], "cam-lost");
  EXPECT_TRUE(holdsFor([&] { return b_.count("repl_conflicts") == 1; }, std::chrono::milliseconds(kHeartbeatMs * 5)));
}

// conflict 대장 처리(PRD R7.4 · H2 C8b): 관리자가 항목마다 재적용(현재 epoch 의 새 쓰기 — 복제 · 반동기를 거친다) 또는
// 폐기를 고른다. 처리한 항목은 다시 못 고르고(409), 재적용할 수 없는 표(epoch_history 등)는 400. 감사 cluster.conflict_resolved.
TEST_F(ClusterTest, ConflictReapplyOrDiscard) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitSynced());
  int64_t seq = 900;  // (origin_node, epoch, seq) 는 UNIQUE — 항목마다 다른 seq
  auto put = [&](const std::string& id, const std::string& table, const json& pk, const json& row) {
    a_.db->upsert("repl_conflicts", {{"id", id}, {"origin_node", "node-b"}, {"epoch", 1}, {"seq", seq++},
                                     {"table", table}, {"op", "upsert"}, {"pk", pk.dump()}, {"json", row.dump()},
                                     {"detected_us", 1}, {"state", "pending"}});
  };
  put("c-re", "cameras", {{"id", "cam-re"}}, camera("cam-re", "되살림"));
  put("c-dis", "cameras", {{"id", "cam-dis"}}, camera("cam-dis", "버림"));
  put("c-eh", "epoch_history", {{"epoch", 99}}, {{"epoch", 99}, {"node_id", "node-b"}, {"start_seq", 1}});
  const std::string token = login(a_);
  httplib::Headers bearer{{"Authorization", "Bearer " + token}};
  auto act = [&](const std::string& id, const std::string& action) {
    json body{{"action", action}, {"note", "확인함"}};
    const auto list = call(a_.port, "GET", "/api/v1/cluster/conflicts", bearer);
    EXPECT_EQ(list.status, 200) << list.body.dump();
    if (list.body.is_array())
      for (const auto& r : list.body)
        if (r.value("id", "") == id && r.contains("current_hash") && r["current_hash"].is_string()) body["current_hash"] = r["current_hash"];
    return call(a_.port, "POST", "/api/v1/cluster/conflicts/" + id, bearer, body.dump());
  };
  auto re = act("c-re", "reapply");
  ASSERT_EQ(re.status, 200) << re.body.dump();
  EXPECT_EQ(re.body["state"], "reapplied");
  EXPECT_TRUE(a_.has("cameras", "cam-re"));
  ASSERT_TRUE(waitFor([&] { return b_.has("cameras", "cam-re"); }));  // 새 쓰기라 복제된다
  EXPECT_EQ(act("c-dis", "discard").status, 200);
  EXPECT_FALSE(a_.has("cameras", "cam-dis"));
  // SSE cluster(H2-B2): 처리할 때마다 남은 pending 수 — c-re · c-dis 를 처리해 c-eh 하나
  ASSERT_TRUE(a_.lastEvent("conflict_ledger"));
  EXPECT_EQ((*a_.lastEvent("conflict_ledger"))["pending"], 1);
  const auto rows = a_.db->query("SELECT id, state, resolved_by, note FROM repl_conflicts ORDER BY id");
  for (const auto& r : rows) {
    if (r["id"] == "c-re") EXPECT_EQ(r["state"], "reapplied");
    if (r["id"] == "c-dis") EXPECT_EQ(r["state"], "discarded");
    if (r["id"] != "c-eh") {
      EXPECT_EQ(r["resolved_by"], "admin");
      EXPECT_EQ(r["note"], "확인함");
    }
  }
  EXPECT_EQ(act("c-re", "discard").status, 409);    // 이미 처리
  EXPECT_EQ(act("c-eh", "reapply").status, 400);    // 재적용할 수 없는 표
  EXPECT_EQ(act("c-none", "reapply").status, 404);
  EXPECT_EQ(act("c-eh", "keep").status, 400);       // 모르는 action
  EXPECT_TRUE(a_.audited("cluster.conflict_resolved"));
  // Standby 에서는 처리하지 않는다
  const std::string tb = login(b_);
  EXPECT_EQ(call(b_.port, "POST", "/api/v1/cluster/conflicts/c-eh", {{"Authorization", "Bearer " + tb}},
                 json{{"action", "discard"}}.dump())
                .status,
            409);
}

// 리뷰 F1(C8b) — 재적용은 관리자가 본 지금 행이 그대로일 때만: GET 은 항목마다 지금 행(비밀 가림)과 그 해시를 싣고,
// POST reapply 는 그 해시(current_hash)를 받아 지금과 다르면 409 current_changed(행 그대로) — 갈라진 뒤 바뀐 값을 조용히
// 되돌리지 않는다. 폐기도 그 표 권한이 있어야 한다(cluster.manage 만으로 보안 표 항목을 묻지 못한다).
TEST_F(ClusterTest, ConflictReapplyRefusesChangedCurrent) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitSynced());
  a_.db->upsert("cameras", camera("cam-x", "지금"));
  const std::string admin_id = a_.db->query("SELECT id FROM users WHERE username='admin'")[0]["id"];
  int64_t seq = 900;  // (origin_node, epoch, seq) 는 UNIQUE — 항목마다 다른 seq
  auto put = [&](const std::string& id, const std::string& table, const json& pk, const json& row) {
    a_.db->upsert("repl_conflicts", {{"id", id}, {"origin_node", "node-b"}, {"epoch", 1}, {"seq", seq++}, {"table", table},
                                     {"op", "upsert"}, {"pk", pk.dump()}, {"json", row.dump()}, {"detected_us", 1},
                                     {"state", "pending"}});
  };
  put("c-x", "cameras", {{"id", "cam-x"}}, camera("cam-x", "옛것"));
  put("c-u", "users", {{"id", admin_id}}, {{"id", admin_id}, {"username", "admin"}, {"password_hash", "old-hash"}});
  put("c-eh", "epoch_history", {{"epoch", 99}}, {{"epoch", 99}, {"node_id", "node-b"}, {"start_seq", 1}});
  httplib::Headers bearer{{"Authorization", "Bearer " + login(a_)}};
  auto list = [&] {
    auto g = call(a_.port, "GET", "/api/v1/cluster/conflicts", bearer);
    EXPECT_EQ(g.status, 200) << g.body.dump();
    EXPECT_EQ(g.body.dump().find("pbkdf2"), std::string::npos);  // 지금 행의 비밀번호 해시도 가린다
    std::map<std::string, json> by;
    for (const auto& r : g.body) by[r["id"].get<std::string>()] = r;
    return by;
  };
  auto post = [&](const std::string& id, const json& body, httplib::Headers h = {}) {
    return call(a_.port, "POST", "/api/v1/cluster/conflicts/" + id, h.empty() ? bearer : h, body.dump());
  };
  auto by = list();
  EXPECT_EQ(by["c-x"]["current"]["name"], "지금");
  EXPECT_EQ(by["c-x"]["json"]["name"], "옛것");
  ASSERT_TRUE(by["c-x"]["current_hash"].is_string()) << by["c-x"].dump();
  EXPECT_EQ(by["c-u"]["current"]["username"], "admin");
  EXPECT_TRUE(by["c-u"]["current"]["password_hash"].is_null());
  EXPECT_EQ(by["c-u"]["masked"], true);
  const std::string seen = by["c-x"]["current_hash"];
  // 본 해시 없이 재적용하지 않는다
  auto none = post("c-x", {{"action", "reapply"}});
  EXPECT_EQ(none.status, 400) << none.body.dump();
  // 본 뒤 지금 행이 바뀌었다 → 409 current_changed · 행 그대로 · 항목 pending
  a_.db->upsert("cameras", camera("cam-x", "바뀜"));
  auto stale = post("c-x", {{"action", "reapply"}, {"current_hash", seen}});
  EXPECT_EQ(stale.status, 409) << stale.body.dump();
  EXPECT_EQ(stale.body["error"]["details"]["reason"], "current_changed");
  EXPECT_EQ(a_.db->query("SELECT name FROM cameras WHERE id='cam-x'")[0]["name"], "바뀜");
  EXPECT_EQ(a_.db->query("SELECT state FROM repl_conflicts WHERE id='c-x'")[0]["state"], "pending");
  // 바뀐 지금 값을 보고 다시 고르면 된다
  by = list();
  EXPECT_EQ(by["c-x"]["current"]["name"], "바뀜");
  EXPECT_NE(by["c-x"]["current_hash"], seen);
  auto ok = post("c-x", {{"action", "reapply"}, {"current_hash", by["c-x"]["current_hash"]}});
  EXPECT_EQ(ok.status, 200) << ok.body.dump();
  EXPECT_EQ(a_.db->query("SELECT name FROM cameras WHERE id='cam-x'")[0]["name"], "옛것");
  // 폐기도 그 표 권한 — cluster.manage 만 가진 사람은 users 항목을 묻지 못하고, 표 권한이 없는 표(epoch_history)는 된다
  nvr::dto::RoleProfile role;
  role.id = "role-cluster-only";
  role.name = "이중화만";
  role.global = {"cluster.manage"};
  db::RoleRepo(*a_.db).put(role);
  nvr::dto::User ops;
  ops.id = "u-ops";
  ops.username = "ops";
  ops.roles = {role.id};
  db::UserRepo(*a_.db).put(ops, std::nullopt);
  a_.auth->setPassword(ops.id, kAdminPw, false);
  std::string err;
  const auto lo = a_.auth->login("ops", kAdminPw, "127.0.0.1", &err);
  ASSERT_TRUE(lo) << err;
  const httplib::Headers opsh{{"Authorization", "Bearer " + lo->first}};
  auto denied = post("c-u", {{"action", "discard"}}, opsh);
  EXPECT_EQ(denied.status, 403) << denied.body.dump();
  EXPECT_EQ(a_.db->query("SELECT state FROM repl_conflicts WHERE id='c-u'")[0]["state"], "pending");
  EXPECT_EQ(post("c-eh", {{"action", "discard"}}, opsh).status, 200);
}

// 리뷰2 M1(C8a) — force-active 로 오른 노드도 epoch_history 를 남긴다(복제) — 이중 장애 비상 뒤 돌아온 옛 Active 가
// 갈래점을 찾아 꼬리를 대장에 올린다(말없이 덮지 않는다).
TEST_F(ClusterTest, ForceActiveLeavesEpochHistoryForReturningTail) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitSynced());
  witness_.down();
  to_a_->cut = true;
  to_b_->cut = true;
  a_.db->upsert("cameras", camera("cam-lost", "격리 중 쓴 것"));
  ASSERT_TRUE(waitFor([&] { return a_.state() == State::Fenced; }));
  ASSERT_EQ(cluster::forceActive(b_.db_path, "", "A · 증인 동시 장애", {"DOMAIN-op", "elevated"}), 0);
  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  const auto h = b_.history();
  ASSERT_FALSE(h.empty());
  EXPECT_EQ(h.back()["reason"], "force");
  to_a_->cut = false;
  to_b_->cut = false;
  ASSERT_TRUE(waitFor([&] { return a_.state() == State::Standby; }));
  ASSERT_TRUE(waitFor([&] { return b_.count("repl_conflicts") == 1; }));
  EXPECT_EQ(b_.db->query("SELECT pk FROM repl_conflicts")[0]["pk"].get<std::string>().find("cam-lost") != std::string::npos, true);
}

// 리뷰2 M2(C8a) — 대장 조회는 cluster.manage 만으로 비밀 열을 보이지 않는다(R8.4 직무 분리): 비밀번호 해시 · 토큰 해시 ·
// 카메라 비밀번호 봉투 · 보안 설정 값은 가리고(null + masked), 표 · op · pk 는 그대로.
TEST_F(ClusterTest, ConflictListMasksSecrets) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  int64_t seq = 900;  // (origin_node, epoch, seq) 는 UNIQUE — 항목마다 다른 seq
  auto put = [&](const std::string& id, const std::string& table, const json& pk, const json& row) {
    a_.db->upsert("repl_conflicts", {{"id", id}, {"origin_node", "node-b"}, {"epoch", 1}, {"seq", seq++}, {"table", table},
                                     {"op", "upsert"}, {"pk", pk.dump()}, {"json", row.dump()}, {"detected_us", 1},
                                     {"state", "pending"}});
  };
  put("u", "users", {{"id", "u9"}}, {{"id", "u9"}, {"username", "kim"}, {"password_hash", "pbkdf2$1$c2FsdA$aGFzaA"}});
  put("s", "sessions", {{"session_id", "s9"}}, {{"session_id", "s9"}, {"token_hash", "abc"}, {"resume_hash", "def"}, {"user_id", "u9"}});
  put("c", "cameras", {{"id", "cam9"}}, {{"id", "cam9"}, {"name", "카메라"}, {"password_enc", {{"$b64", "AQID"}}}});
  put("p", "settings", {{"key", "security_policy"}}, {{"key", "security_policy"}, {"value", "{\"lockout\":5}"}});
  put("l", "settings", {{"key", "remote_desktop"}}, {{"key", "remote_desktop"}, {"value", "{\"x\":1}"}});
  const std::string token = login(a_);
  auto got = call(a_.port, "GET", "/api/v1/cluster/conflicts", {{"Authorization", "Bearer " + token}});
  ASSERT_EQ(got.status, 200) << got.body.dump();
  const std::string all = got.body.dump();
  for (const char* secret : {"pbkdf2", "abc", "def", "AQID", "lockout"}) EXPECT_EQ(all.find(secret), std::string::npos) << secret;
  std::map<std::string, json> by;
  for (const auto& r : got.body) by[r["id"].get<std::string>()] = r;
  EXPECT_EQ(by["u"]["pk"]["id"], "u9");
  EXPECT_EQ(by["u"]["json"]["username"], "kim");
  EXPECT_TRUE(by["u"]["json"]["password_hash"].is_null());
  EXPECT_EQ(by["u"]["masked"], true);
  EXPECT_EQ(by["c"]["json"]["name"], "카메라");
  // 공개 설정 키(허용 목록 — db/column_class) 밖의 설정 값은 보안 키가 아니어도 가린다(spare 23 — 거부 목록 → 허용 목록)
  EXPECT_TRUE(by["l"]["json"]["value"].is_null());
  EXPECT_EQ(by["l"]["json"]["key"], "remote_desktop");
  EXPECT_EQ(by["l"]["masked"], true);
}

// 같은 epoch 의 Active 가 둘이면 둘 다 fenced + cluster.split_brain_detected, 증인 CAS 로 다시 하나만 오른다.
TEST_F(ClusterTest, SplitBrainFencesBothAndWitnessPicksOne) {
  ASSERT_NO_FATAL_FAILURE(makeNodes(false));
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
  // applyForce 는 setState(Active) 뒤에 감사를 쓴다 — 감사도 기다린다(상태 확인 직후 단언, 같은 꼴 찾기)
  ASSERT_TRUE(waitFor([&] { return a_.audited("cluster.force_active"); }));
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
  ASSERT_NO_FATAL_FAILURE(makeNodes(false));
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

// 단일 구성(피어 · 증인 없음)은 /cluster/* 를 하나도 등록하지 않는다 — 인증과 상관없이 404(R21.5 · O4).
TEST_F(ClusterTest, SingleConfigRegistersNoClusterRoutes) {
  Node n;
  n.db_path = dir_.path() / "single" / "nvr.db";
  std::filesystem::create_directories(n.db_path.parent_path());
  n.port = nvr::test::allocatePort();
  n.cfg.node_id = "solo";
  n.db = db::Database::open(n.db_path);
  n.auth = std::make_unique<auth::AuthService>(*n.db, auth::AuthOptions{1000});
  n.api = std::make_unique<api::ApiServer>(*n.auth);
  n.cluster = std::make_unique<cluster::ClusterService>(*n.db, *n.api, nullptr, n.cfg);
  ASSERT_TRUE(n.api->start("127.0.0.1", n.port));
  n.cluster->start();
  EXPECT_TRUE(n.active());
  for (const auto& r : n.api->routes()) EXPECT_EQ(r.find("/cluster/"), std::string::npos) << r;
  n.auth->bootstrapAdmin(kAdminPw);
  std::string err;
  const auto token = n.auth->login("admin", kAdminPw, "127.0.0.1", &err);
  ASSERT_TRUE(token) << err;
  for (const auto& h : {httplib::Headers{}, httplib::Headers{{"Authorization", "Bearer " + token->first}}}) {
    EXPECT_EQ(call(n.port, "GET", "/api/v1/cluster/status", h).status, 404);
    EXPECT_EQ(call(n.port, "POST", "/api/v1/cluster/switchover", h).status, 404);
    EXPECT_EQ(call(n.port, "GET", "/api/v1/cluster/heartbeat", h).status, 404);
  }
  // 이중화 구성인데 노드 간 리스너가 없으면 만들지 않는다.
  auto ha = n.cfg;
  ha.peers = {{"node-b", httpsUrl(nvr::test::allocatePort())}};
  EXPECT_THROW(cluster::ClusterService(*n.db, *n.api, nullptr, ha), std::invalid_argument);
}

// 감사 체크포인트(R8.11 노드 밖 앵커)가 mTLS 로 피어에 닿고, 되읽기 · 검증의 앵커가 된다. 피어는 앞으로만 받는다.
TEST_F(ClusterTest, AuditCheckpointReachesPeer) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  auth::AuditOptions opt;
  opt.node_id = "node-a";
  opt.background = false;
  auto audit = auth::AuditLog::open(dir_.path() / "a" / "audit.db", std::vector<uint8_t>(32, 7), opt);
  auto sink = std::make_shared<cluster::PeerCheckpointSink>(a_.cfg.peers, a_.cfg.tls);
  audit->setCheckpointSink("peer", sink);
  for (int i = 0; i < 3; ++i) {
    auth::AuditEvent e;
    e.action = "camera.update";
    e.target = "cam-" + std::to_string(i);
    ASSERT_TRUE(audit->write(e));
  }
  const auto cp = audit->checkpoint();
  ASSERT_TRUE(cp);

  // B 가 A 몫으로 받아 두었다.
  const std::string raw = b_.db->localGet(std::string(cluster::kPeerCheckpointKey) + "node-a");
  ASSERT_FALSE(raw.empty());
  const auto held = json::parse(raw).get<auth::AuditCheckpoint>();
  EXPECT_EQ(held.seq, cp->seq);
  EXPECT_EQ(held.chain_head, cp->chain_head);
  // 싱크가 되읽고, 검증이 그것을 앵커로 쓴다.
  const auto back = sink->latest();
  ASSERT_TRUE(back);
  EXPECT_EQ(back->seq, cp->seq);
  const json v = audit->verify();
  EXPECT_TRUE(v["ok"].get<bool>()) << v.dump();
  EXPECT_EQ(v["anchor"]["source"], "peer") << v.dump();
  EXPECT_TRUE(v["anchor"]["ok"].get<bool>()) << v.dump();

  // 피어는 뒤로 가는 체크포인트 · 다른 노드 이름의 체크포인트를 받지 않는다.
  const auto as_a = pki_.tls("node-a");
  json older = *cp;
  older["seq"] = cp->seq - 1;
  EXPECT_EQ(peertest::peerCall(as_a, b_.peer_port, "node-b", "POST", "/api/v1/cluster/audit-checkpoint", older.dump()).status,
            409);
  json forged = *cp;
  forged["node_id"] = "node-x";
  forged["seq"] = cp->seq + 100;
  EXPECT_EQ(peertest::peerCall(as_a, b_.peer_port, "node-b", "POST", "/api/v1/cluster/audit-checkpoint", forged.dump()).status,
            400);
  // 피어가 아닌 노드는 맡기지도 되읽지도 못한다.
  EXPECT_EQ(peertest::peerCall(pki_.tls("node-x"), b_.peer_port, "node-b", "GET", "/api/v1/cluster/audit-checkpoint").status,
            0);
  EXPECT_EQ(json::parse(b_.db->localGet(std::string(cluster::kPeerCheckpointKey) + "node-a"))["seq"], cp->seq);
}

// oplog 보존 정리(PRD R7.4 · H2 C9): Active 만 oplog_prune_interval_ms 마다 최근 oplog_retention_ms 와 최소 oplog_min_keep 건을
// 남기고 앞을 잘라 낸다(oplog_base_seq). Standby 는 자르지 않는다. 기본값은 7일 · 10만 건.
TEST_F(ClusterTest, ActivePrunesOplogByRetention) {
  const cluster::ClusterConfig defaults;
  EXPECT_EQ(defaults.oplog_retention_ms, int64_t{7} * 24 * 3600 * 1000);
  EXPECT_EQ(defaults.oplog_min_keep, 100000);
  EXPECT_GT(defaults.oplog_prune_interval_ms, 0);
  tweak_ = [](cluster::ClusterConfig& c) {
    // 1초 — B 가 당긴 뒤에 잘린다(0 이면 쓰는 도중 잘려 B 가 truncated 스냅숏을 받는다). 그 뒤엔 건수만 남긴다
    c.oplog_retention_ms = 1000;
    c.oplog_min_keep = 5;
    c.oplog_prune_interval_ms = kHeartbeatMs;
  };
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  for (int i = 0; i < 20; ++i) a_.db->upsert("cameras", camera("cam-p" + std::to_string(i), "보존"));
  ASSERT_TRUE(waitSynced());
  ASSERT_TRUE(waitFor([&] {
    return a_.count("oplog") == 5 && a_.db->oplogBaseSeq() == a_.db->lastSeq() - 5;
  })) << a_.count("oplog") << " base " << a_.db->oplogBaseSeq() << " last " << a_.db->lastSeq();
  // Standby 는 자르지 않는다
  EXPECT_TRUE(holdsFor([&] { return b_.count("oplog") >= 20 && b_.db->oplogBaseSeq() < a_.db->oplogBaseSeq(); },
                       std::chrono::milliseconds(kHeartbeatMs * 4)));
  // 잘린 뒤에도 복제는 이어진다
  a_.db->upsert("cameras", camera("cam-after", "뒤"));
  ASSERT_TRUE(waitFor([&] { return b_.has("cameras", "cam-after"); }));
}

// 스냅숏을 미룬 노드(3e11 리뷰2 MINOR ④): 갈래점이 없어 꼬리를 올리지 못하면 status resync_blocked{reason, since_us, from}
// 로 드러내고(다음 바퀴에도 since_us 그대로), cluster.manage 가 재인증(password)한 뒤 POST /cluster/resync
// {action: discard_tail} 로 꼬리를 이 노드의 로컬 보관(cluster_state discarded_tail.*)에 남기고 버린 뒤 스냅숏을 받는다.
TEST_F(ClusterTest, BlockedResyncShowsAndDiscardsTailWithReauth) {
  tweak_ = [](cluster::ClusterConfig& c) { c.discarded_tail_max = 2; };  // 보관 상한(리뷰 MINOR) — 넘으면 오래된 것부터
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  a_.db->localSet("discarded_tail.1", "[]");  // 앞서 버린 것 둘(가장 오래된 1 이 밀려난다)
  a_.db->localSet("discarded_tail.2", "[]");
  ASSERT_TRUE(waitSynced());
  to_a_->cut = true;  // B 가 A 의 oplog 를 당기지 못한다
  to_b_->cut = true;
  wa_->cut = true;
  a_.db->upsert("cameras", camera("cam-lost", "격리 중 쓴 것"));
  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  b_.db->exec("DELETE FROM epoch_history WHERE epoch >= 2");  // 갈래점을 잃었다(oplog 없이 — 드문 손상 장면)
  to_a_->cut = false;
  to_b_->cut = false;
  wa_->cut = false;
  ASSERT_TRUE(waitFor([&] { return a_.cluster->status()["resync_blocked"].is_object(); })) << a_.cluster->status().dump();
  const json blocked = a_.cluster->status()["resync_blocked"];
  EXPECT_EQ(blocked["reason"], "branch_missing");
  EXPECT_EQ(blocked["from"], "node-b");
  EXPECT_GT(blocked["since_us"].get<int64_t>(), 0);
  EXPECT_TRUE(holdsFor([&] { return a_.cluster->status()["resync_blocked"] == blocked; },
                       std::chrono::milliseconds(kHeartbeatMs * 3)));
  EXPECT_TRUE(a_.has("cameras", "cam-lost"));  // 덮지 않았다
  EXPECT_TRUE(b_.cluster->status()["resync_blocked"].is_null());
  const std::string token = login(a_);
  ASSERT_FALSE(token.empty());
  const httplib::Headers bearer{{"Authorization", "Bearer " + token}};
  auto resync = [&](Node& n, const httplib::Headers& h, const json& body) {
    return call(n.port, "POST", "/api/v1/cluster/resync", h, body.dump());
  };
  // 재인증 없이 · 틀린 비밀번호 · 모르는 action 은 버리지 않는다
  EXPECT_EQ(resync(a_, bearer, {{"action", "discard_tail"}}).status, 401);
  EXPECT_EQ(resync(a_, bearer, {{"action", "discard_tail"}, {"password", "wrong-pass"}}).status, 401);
  EXPECT_EQ(resync(a_, bearer, {{"action", "keep"}, {"password", kAdminPw}}).status, 400);
  EXPECT_TRUE(holdsFor([&] { return a_.has("cameras", "cam-lost"); }, std::chrono::milliseconds(kHeartbeatMs * 2)));
  // 막히지 않은 노드는 409
  const httplib::Headers bb{{"Authorization", "Bearer " + login(b_)}};
  auto not_blocked = resync(b_, bb, {{"action", "discard_tail"}, {"password", kAdminPw}});
  EXPECT_EQ(not_blocked.status, 409) << not_blocked.body.dump();
  // 재인증하고 버린다 → 꼬리는 로컬 보관 · 스냅숏 · 막힘 풀림
  auto done = resync(a_, bearer, {{"action", "discard_tail"}, {"password", kAdminPw}, {"note", "점검 뒤 버림"}});
  ASSERT_EQ(done.status, 202) << done.body.dump();
  ASSERT_TRUE(waitFor([&] { return !a_.has("cameras", "cam-lost"); }));
  ASSERT_TRUE(waitFor([&] { return a_.cluster->status()["resync_blocked"].is_null(); }));
  const auto kept = a_.db->query("SELECT key, value FROM cluster_state WHERE key LIKE 'discarded_tail.%' ORDER BY CAST(substr(key, 16) AS INTEGER)");
  ASSERT_EQ(kept.size(), 2u);
  EXPECT_EQ(kept[0]["key"], "discarded_tail.2");
  EXPECT_NE(kept[1]["value"].get<std::string>().find("cam-lost"), std::string::npos);
  EXPECT_TRUE(a_.audited("cluster.resync_tail_pruned"));
  EXPECT_TRUE(a_.audited("cluster.resync_discard"));
  EXPECT_TRUE(a_.audited("cluster.resync_tail_discarded"));
}

// 리뷰 MINOR(C9): 큰 oplog 를 쪽 단위(oplog_prune_batch)로 자르는 동안에도 다른 스레드의 쓰기가 지나가고 복제된다 —
// 정리가 끝까지 가서 최근 oplog_min_keep 건만 남는다.
TEST_F(ClusterTest, LargePruneInBatchesLetsWritesThrough) {
  tweak_ = [](cluster::ClusterConfig& c) {
    c.oplog_retention_ms = 0;
    c.oplog_min_keep = 5;
    c.oplog_prune_batch = 50;
    c.oplog_prune_interval_ms = kHeartbeatMs;
  };
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  a_.db->transaction([&](db::Database& d) {
    for (int i = 0; i < 2000; ++i) d.upsert("layouts", {{"user_id", "bulk" + std::to_string(i)}, {"version", 1}});
  });
  std::atomic<int> written{0};
  std::thread writer([&] {
    for (int i = 0; i < 40; ++i) {
      a_.db->upsert("cameras", camera("cam-w" + std::to_string(i), "정리 중"));
      ++written;
    }
  });
  writer.join();
  EXPECT_EQ(written.load(), 40);
  ASSERT_TRUE(waitFor([&] { return a_.count("oplog") == 5; })) << a_.count("oplog");
  ASSERT_TRUE(waitFor([&] { return b_.has("cameras", "cam-w39") && b_.count("layouts") >= 2000; }));
  EXPECT_EQ(a_.db->oplogBaseSeq(), a_.db->lastSeq() - 5);
}

// 카드 A(PRD R7.4 · R7.7): auth 의 sessions(생성 · 잠금 · 폐기) · user_lockout · password_history 쓰기는 oplog 에 남아
// Standby 로 간다. 그리고 그 보안 쓰기는 nvr.db 잠금을 쥔 채 커밋 훅을 돌지 않는다 — 증인이 없어도 Standby 의 확인으로
// 끝나야 한다(잠금을 쥐고 있으면 Standby 가 oplog 를 당기지 못해 보관함으로 가고, 증인이 끊겼으니 504 가 된다).
TEST_F(ClusterTest, AuthSecurityWritesReplicateWithoutHoldingDbLock) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitSynced());
  wa_->cut = true;  // 보관함 없음 — Standby 확인만으로 끝나야 한다
  const std::string admin_id = a_.db->query("SELECT id FROM users WHERE username='admin'")[0]["id"];
  auto same = [&](const char* table) { return b_.count(table) == a_.count(table); };
  const std::string token = login(a_);
  ASSERT_FALSE(token.empty());
  EXPECT_FALSE(a_.db->query("SELECT seq FROM oplog WHERE \"table\"='sessions'").empty());
  ASSERT_TRUE(waitFor([&] { return a_.count("sessions") > 0 && same("sessions"); }));
  // 세션 잠금(locked_us) — 보안 분류
  ASSERT_TRUE(a_.auth->lock(token));
  ASSERT_TRUE(waitFor([&] {
    const auto r = b_.db->query("SELECT locked_us FROM sessions WHERE user_id=?", {admin_id});
    return !r.empty() && !r[0]["locked_us"].is_null();
  }));
  // 로그인 실패 계수(user_lockout)
  std::string err;
  EXPECT_FALSE(a_.auth->login("admin", "wrong-pass-1", "127.0.0.1", &err));
  EXPECT_FALSE(a_.auth->login("admin", "wrong-pass-2", "127.0.0.1", &err));
  ASSERT_TRUE(waitFor([&] {
    const auto r = b_.db->query("SELECT failed_count FROM user_lockout WHERE user_id=?", {admin_id});
    return !r.empty() && r[0]["failed_count"] == 2;
  }));
  // 비밀번호 이력
  a_.auth->setPassword(admin_id, std::string(kAdminPw) + "2", false);
  ASSERT_TRUE(waitFor([&] { return a_.count("password_history") > 0 && same("password_history"); }));
  // 폐기
  a_.auth->logout(token);
  ASSERT_TRUE(waitFor([&] { return same("sessions"); }));
  EXPECT_FALSE(a_.audited("cluster.replication_pending"));
  EXPECT_TRUE(witness_.holds().empty());  // 모두 Standby 확인으로 끝났다(보관함에 가지 않았다)
}

// 카드 A(C6 리뷰2 MINOR): 반동기의 증인 보관함 요청은 replication_timeout_ms 의 남은 시간만 기다린다 — 게이트가 증인
// 요청에 넘기는 시간 초과 값을 잰다(벽시계 없이). 남은 시간이 없으면 요청하지 않는다(0), 1ms 미만은 1ms 로.
TEST(ClusterGate, WitnessHoldTimeoutIsRemainingTime) {
  using std::chrono::milliseconds;
  using std::chrono::microseconds;
  EXPECT_EQ(cluster::ClusterService::holdTimeoutMs(milliseconds(300)), 300);
  EXPECT_EQ(cluster::ClusterService::holdTimeoutMs(milliseconds(1999)), 1999);
  EXPECT_EQ(cluster::ClusterService::holdTimeoutMs(microseconds(1500)), 2);  // 올림 — 마감을 넘기지 않게 남은 만큼
  EXPECT_EQ(cluster::ClusterService::holdTimeoutMs(microseconds(400)), 1);
  EXPECT_EQ(cluster::ClusterService::holdTimeoutMs(milliseconds(0)), 0);
  EXPECT_EQ(cluster::ClusterService::holdTimeoutMs(milliseconds(-5)), 0);
}

// 카드 A 리뷰2 M1: Standby 확인 · 증인이 모두 안 될 때도 있는 계정의 틀린 비밀번호는 없는 계정과 같은 401
// (invalid_credentials)이고, 잠그는 회차도 504 가 아니라 account_locked — 응답 코드로 계정 존재가 드러나지 않는다.
// 잠금은 이 노드에 커밋돼 지켜진다.
TEST_F(ClusterTest, WrongPasswordAnswersLikeUnknownUserWhenReplicationStalls) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitSynced());
  to_a_->cut = true;  // B 가 당기지 못한다 — 확인 없음(A→B 하트비트 · 임대는 그대로)
  wa_->cut = true;    // 보관함도 없음
  std::string err;
  EXPECT_FALSE(a_.auth->login("ghost-user", "wrong-pass-0", "127.0.0.1", &err));
  EXPECT_EQ(err, "invalid_credentials");
  for (int i = 1; i <= 4; ++i) {
    err.clear();
    EXPECT_FALSE(a_.auth->login("admin", "wrong-pass-" + std::to_string(i), "127.0.0.1", &err));
    EXPECT_EQ(err, "invalid_credentials") << i;
  }
  EXPECT_FALSE(a_.audited("cluster.replication_pending"));  // 계수만 — 기다리지 않았다
  err.clear();
  EXPECT_FALSE(a_.auth->login("admin", "wrong-pass-5", "127.0.0.1", &err));  // 잠그는 회차
  EXPECT_EQ(err, "account_locked");
  err.clear();
  EXPECT_FALSE(a_.auth->login("admin", kAdminPw, "127.0.0.1", &err));  // 잠금은 지켜진다
  EXPECT_EQ(err, "account_locked");
}

// 카드 A 리뷰2 MINOR ③: 게이트가 증인 보관함 요청에 마감까지 남은 시간을 실제로 넘긴다(배선) — 확인을 1.2초 기다린 뒤
// 남은 시간(≤ 1.8초)이 요청 시간 초과가 된다(기본 = 임대 / 2 = 3초가 아니다). 부하 여유를 넓히려 상한 3초 · 임대 6초.
TEST_F(ClusterTest, GatePassesRemainingTimeToWitnessHold) {
  tweak_ = [](cluster::ClusterConfig& c) {
    c.ack_wait_ms = 1200;
    c.replication_timeout_ms = 3000;
    c.lease_ms = 6000;  // 증인 요청 기본 시간 초과 = max(L/2, 1초) = 3초 — 남은 시간(≤ 1.8초)과 구별되게
  };
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitSynced());
  to_a_->cut = true;  // 확인 없음 — 보관함으로 간다
  a_.db->upsert("roles", {{"id", "role-wired"}, {"name", "배선"}});
  ASSERT_FALSE(witness_.holds().empty());
  const int t = a_.cluster->witnessClient()->lastHoldTimeoutMs();
  EXPECT_GT(t, 0);
  EXPECT_LE(t, 1800);
  to_a_->cut = false;
}

// 첫 빌드에서 찾은 가용성 결함(C7): 보관함 항목 하나를 다시 적다 지금 행과 부딪쳐도(UNIQUE 등 제약 위반) 승격은 끝난다 —
// 그 보안 변경은 말없이 버리지 않고 conflict 대장(repl_conflicts pending · 감사 cluster.conflict)에 남기고(리뷰2 MINOR ②)
// 감사 cluster.holds_incomplete · status holds_warning{conflicted} 로 드러낸다. 나머지 항목은 다시 적는다.
// 고치기 전에는 예외가 승격 바퀴를 끝내(round_failed) 임대만 다시 잡으며 Active 가 되지 못했다.
TEST_F(ClusterTest, HoldRewriteFailureSkipsEntryAndPromotionContinues) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitSynced());
  const auto as_a = pki_.tls("node-a");
  auto post = [&](int64_t seq, const json& row) {
    const json entry = {{"seq", seq}, {"epoch", 1}, {"ts_us", 1}, {"table", "users"}, {"op", "upsert"},
                        {"pk", {{"id", row["id"]}}}, {"json", row}, {"class", "security"}};
    const std::string text = "nvr-hold/1/" + std::to_string(seq) + "|" + json::array({entry}).dump();
    const json body = {{"node", "node-a"}, {"epoch", 1}, {"seq", seq},
                       {"blob", nvr::base64Encode(std::vector<uint8_t>(text.begin(), text.end()))}};
    return peertest::peerCall(as_a, witness_.port, kWitnessId, "POST", "/api/v1/witness/hold", body.dump()).status;
  };
  ASSERT_EQ(post(100000, {{"id", "u-clash"}, {"username", "admin"}}), 200);  // 다른 id · 같은 username — 다시 적으면 UNIQUE
  ASSERT_EQ(post(100001, {{"id", "u-fine"}, {"username", "fine"}}), 200);
  a_.down();
  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  EXPECT_TRUE(b_.has("users", "u-fine"));
  EXPECT_FALSE(b_.has("users", "u-clash"));
  EXPECT_TRUE(b_.audited("cluster.holds_incomplete"));
  EXPECT_TRUE(b_.audited("cluster.conflict"));
  const auto led = b_.db->query("SELECT origin_node, epoch, seq, \"table\", pk, state FROM repl_conflicts");
  ASSERT_EQ(led.size(), 1u);
  EXPECT_EQ(led[0]["origin_node"], "node-a");
  EXPECT_EQ(led[0]["seq"], 100000);
  EXPECT_EQ(led[0]["table"], "users");
  EXPECT_NE(led[0]["pk"].get<std::string>().find("u-clash"), std::string::npos);
  EXPECT_EQ(led[0]["state"], "pending");
  // 대장 항목도 복제된다(Active 의 oplog — 옛 Active 가 돌아와 따르면 같은 대장을 본다)
  EXPECT_FALSE(b_.db->query("SELECT seq FROM oplog WHERE \"table\"='repl_conflicts'").empty());
  const json w = b_.cluster->status()["holds_warning"];
  ASSERT_TRUE(w.is_object()) << b_.cluster->status().dump();
  EXPECT_EQ(w["conflicted"], 1);
  EXPECT_EQ(w["skipped"], 0);
  EXPECT_EQ(w["rewritten"], 1);
  ASSERT_TRUE(b_.lastEvent("conflict_ledger"));  // 보관함 충돌도 대장 SSE(H2-B2)
  EXPECT_EQ((*b_.lastEvent("conflict_ledger"))["pending"], 1);
  EXPECT_TRUE(holdsFor([&] { return b_.active() && b_.cluster->epoch() == 2; }, std::chrono::milliseconds(kHeartbeatMs * 5)));
}

// 리뷰2 MINOR ②: 보관함 재기록 예외의 분류 — 제약 위반은 대장, 깨진 항목은 못 엶으로 세고, 그 밖(SQLITE_BUSY · 디스크 등
// 지나가는 오류)은 이번 승격을 실패시켜 다음 바퀴에 다시 적는다(건너뛰면 그 보안 변경을 잃는다).
TEST(ClusterGate, HoldRewriteErrorIsClassified) {
  using E = cluster::ClusterService::HoldRewriteError;
  using cluster::ClusterService;
  EXPECT_EQ(ClusterService::classifyHoldRewriteError(db::ConstraintViolation("nvr.db step: UNIQUE constraint failed")),
            E::Conflict);
  EXPECT_EQ(ClusterService::classifyHoldRewriteError(std::invalid_argument("nvr.db: 모르는 oplog op: x")), E::Unreadable);
  EXPECT_EQ(ClusterService::classifyHoldRewriteError(std::runtime_error("nvr.db step: database is locked")), E::Retry);
}

// 재리뷰2 MINOR: 지나가는 오류로 분류된 재기록 실패(여기서는 datatype mismatch — 제약 위반이 아니다)가 계속되면 승격이 조용히
// 되풀이된다 — 연속 promote_blocked_rounds 바퀴면 감사 cluster.promote_blocked 한 번 · status promote_blocked{reason, since_us}.
TEST_F(ClusterTest, RepeatedPromoteFailureIsShownAsPromoteBlocked) {
  tweak_ = [](cluster::ClusterConfig& c) { c.promote_blocked_rounds = 2; };
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitSynced());
  EXPECT_EQ(cluster::ClusterConfig{}.promote_blocked_rounds, 5);
  const json entry = {{"seq", 100000}, {"epoch", 1}, {"ts_us", 1}, {"table", "epoch_history"}, {"op", "upsert"},
                      {"pk", {{"epoch", "x"}}}, {"json", {{"epoch", "x"}, {"node_id", "n"}, {"start_seq", 0}, {"started_us", 1}, {"reason", "r"}}},
                      {"class", "security"}};
  const std::string text = "nvr-hold/1/100000|" + json::array({entry}).dump();
  const json body = {{"node", "node-a"}, {"epoch", 1}, {"seq", 100000},
                     {"blob", nvr::base64Encode(std::vector<uint8_t>(text.begin(), text.end()))}};
  ASSERT_EQ(peertest::peerCall(pki_.tls("node-a"), witness_.port, kWitnessId, "POST", "/api/v1/witness/hold", body.dump()).status, 200);
  EXPECT_TRUE(b_.cluster->status()["promote_blocked"].is_null());
  a_.down();
  ASSERT_TRUE(waitFor([&] { return b_.cluster->status()["promote_blocked"].is_object(); }, std::chrono::milliseconds(30000)))
      << b_.cluster->status().dump();
  const json blocked = b_.cluster->status()["promote_blocked"];
  EXPECT_NE(blocked["reason"].get<std::string>().find("mismatch"), std::string::npos) << blocked.dump();
  EXPECT_GT(blocked["since_us"].get<int64_t>(), 0);
  EXPECT_FALSE(b_.active());
  // 다음 실패 바퀴에도 since_us 그대로 · 감사는 한 번
  const int64_t epoch_now = b_.cluster->epoch();
  ASSERT_TRUE(waitFor([&] { return b_.cluster->epoch() > epoch_now; }, std::chrono::milliseconds(30000)));
  EXPECT_EQ(b_.cluster->status()["promote_blocked"]["since_us"], blocked["since_us"]);
  std::lock_guard lk(b_.mu);
  EXPECT_EQ(std::count(b_.audits.begin(), b_.audits.end(), std::string("cluster.promote_blocked")), 1);
}

// ⑭ 묶음에서 찾음(Failover.UpgradeSubnetSeedRunsOnlyWhenActive · server.bootstrap_admin_failed): 강제 단독 운영(R7.2 이중
// 장애 비상 — 피어 · 증인이 함께 없다)의 보안 쓰기는 반동기 확인 · 보관함을 기다리지 않는다 — 운영자가 단독 운영을 골랐고
// 기다릴 대상이 없어 모든 보안 쓰기(관리자 만들기 · 대역 채움 · 비밀번호)가 504 가 되던 것.
TEST_F(ClusterTest, ForcedSoloActiveSecurityWritesDoNotWaitForReplication) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  witness_.down();
  b_.down();
  ASSERT_TRUE(waitFor([&] { return a_.state() == State::Fenced; }));
  ASSERT_EQ(cluster::forceActive(a_.db_path, "", "B · 증인 동시 장애", {"DOMAIN-op", "elevated"}), 0);
  ASSERT_TRUE(waitFor([&] { return a_.active(); }));
  EXPECT_NO_THROW(a_.db->upsert("roles", {{"id", "role-solo"}, {"name", "단독"}}));
  EXPECT_FALSE(a_.audited("cluster.replication_pending"));
}

// H2-B1(d51d MINOR 2): SSE failover 는 Active 노드가 바뀔 때만 — Standby 가 Active 의 하트비트를 잠시 못 받아 Candidate 로
// 갔다 돌아와도(Active 는 그대로 A) failover 를 내지 않는다(알람 콘솔이 failover 에 「다시 확인」 안내를 띄운다 — ui spare 27).
TEST_F(ClusterTest, CandidateFlapDoesNotEmitFailover) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitSynced());
  to_a_->cut = true;  // B 가 A 의 하트비트를 못 받는다 — 증인은 A 의 임대를 지켜 B 를 거절
  ASSERT_TRUE(waitFor([&] { return b_.state() == State::Candidate; })) << b_.cluster->status().dump();
  to_a_->cut = false;
  ASSERT_TRUE(waitFor([&] { return b_.state() == State::Standby; })) << b_.cluster->status().dump();
  EXPECT_TRUE(a_.active());
  EXPECT_FALSE(b_.lastEvent("failover"));
  EXPECT_FALSE(a_.lastEvent("failover"));
}

// H2-B1 리뷰 F1: 옛 Active 가 더 큰 epoch 의 Active 를 보고 내려갈 때(higher_epoch)도 failover — 같은 바퀴의 하트비트가
// 「마지막으로 안 Active」 를 새 Active 로 먼저 덮어도, 이 노드가 Active 였다가 내려가면 Active 가 바뀐 것이다.
TEST_F(ClusterTest, ActiveSteppingDownToHigherEpochEmitsFailover) {
  ASSERT_NO_FATAL_FAILURE(makeNodes(false));
  to_a_->cut = true;  // B 는 A · 증인과 끊긴 채 — 강제로 epoch 2 까지 올린다
  to_b_->cut = true;
  wb_->cut = true;
  ASSERT_NO_FATAL_FAILURE(a_.up());
  ASSERT_NO_FATAL_FAILURE(b_.up());
  ASSERT_TRUE(waitFor([&] { return a_.active(); }));
  ASSERT_EQ(a_.cluster->epoch(), 1);
  ASSERT_EQ(cluster::forceActive(b_.db_path, "node-b", "시험 — 더 큰 epoch 1"), 0);
  ASSERT_TRUE(waitFor([&] { return b_.active() && b_.cluster->epoch() == 1; }));
  ASSERT_EQ(cluster::forceActive(b_.db_path, "node-b", "시험 — 더 큰 epoch 2"), 0);
  ASSERT_TRUE(waitFor([&] { return b_.cluster->epoch() == 2; }));
  to_a_->cut = false;
  to_b_->cut = false;
  ASSERT_TRUE(waitFor([&] { return a_.state() == State::Standby && a_.cluster->epoch() == 2; })) << a_.cluster->status().dump();
  // setState 는 상태를 바꾼 뒤(로그 · on_state_change · 로컬 last_state 쓰기를 지나) 이벤트를 낸다 — 이벤트도 기다린다(묶음 ⑥ 불안정)
  ASSERT_TRUE(waitFor([&] { return a_.lastEvent("failover").has_value(); }));
  const auto fo = a_.lastEvent("failover");
  EXPECT_EQ((*fo)["state"], "standby");
  EXPECT_EQ((*fo)["active_node"], "node-b");
}

// 묶음 ⑥ 불안정(위 시험이 부하에서 active_node 빈 값): 옛 Active 가 하트비트로 새 Active 를 보기 전에, 새 Active 의 임대 갱신
// 요청(leaseVote)을 받고 더 큰 epoch 로 내려가도 failover 이벤트 · status 는 새 Active 를 안다 — 누가 Active 인지는 그 요청이
// 알려 준다. 여기서는 A → B 하트비트를 끊은 채(to_b_) B → A 임대 갱신만 닿게 해 그 경로를 늘 탄다.
TEST_F(ClusterTest, SteppingDownOnLeaseRequestNamesNewActive) {
  ASSERT_NO_FATAL_FAILURE(makeNodes(false));
  to_a_->cut = true;
  to_b_->cut = true;
  wb_->cut = true;
  ASSERT_NO_FATAL_FAILURE(a_.up());
  ASSERT_NO_FATAL_FAILURE(b_.up());
  ASSERT_TRUE(waitFor([&] { return a_.active(); }));
  ASSERT_EQ(cluster::forceActive(b_.db_path, "node-b", "시험 — 더 큰 epoch 1"), 0);
  ASSERT_TRUE(waitFor([&] { return b_.active() && b_.cluster->epoch() == 1; }));
  ASSERT_EQ(cluster::forceActive(b_.db_path, "node-b", "시험 — 더 큰 epoch 2"), 0);
  ASSERT_TRUE(waitFor([&] { return b_.cluster->epoch() == 2; }));
  to_a_->cut = false;  // B 의 임대 갱신만 A 에 닿는다 — A 는 B 의 하트비트를 못 본다
  ASSERT_TRUE(waitFor([&] { return a_.state() == State::Standby && a_.cluster->epoch() == 2; })) << a_.cluster->status().dump();
  ASSERT_TRUE(waitFor([&] { return a_.lastEvent("failover").has_value(); }));
  const auto fo = a_.lastEvent("failover");
  EXPECT_EQ((*fo)["state"], "standby");
  EXPECT_EQ((*fo)["active_node"], "node-b") << fo->dump();
  EXPECT_EQ((*fo)["epoch"], 2);
}

// H3-2 노드 발견(PRD R7.7): GET /cluster/whois 는 인증 없이 7443 에서 {node, state, epoch, versions} 만 — 클라이언트가 끊김 뒤
// 노드 목록에 1초마다 묻는다. Active · Standby 모두 답한다(Standby 도 자기 상태를 알린다). 그 밖의 값(피어 · 부하 · 임대)은 없다.
TEST_F(ClusterTest, WhoisAnswersWithoutAuth) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitFor([&] { return a_.active() && b_.cluster->status()["state"] == "standby"; }));
  const auto wa = call(a_.port, "GET", "/api/v1/cluster/whois");
  ASSERT_EQ(wa.status, 200) << wa.body.dump();
  EXPECT_EQ(wa.body["node"], "node-a");
  EXPECT_EQ(wa.body["state"], "active");
  const auto wb = call(b_.port, "GET", "/api/v1/cluster/whois");
  ASSERT_EQ(wb.status, 200) << wb.body.dump();
  EXPECT_EQ(wb.body["node"], "node-b");
  EXPECT_EQ(wb.body["state"], "standby");
  std::vector<std::string> keys;
  for (const auto& [k, v] : wa.body.items()) keys.push_back(k);
  EXPECT_EQ(keys, (std::vector<std::string>{"epoch", "node", "state", "versions"}));
  // 노드 사이 포트(7444)에는 두지 않는다
  for (const auto& r : a_.peer_api->routes()) EXPECT_EQ(r.find("/cluster/whois"), std::string::npos) << r;
  bool on_user_api = false;
  for (const auto& r : a_.api->routes()) on_user_api |= r.find("/cluster/whois") != std::string::npos;
  EXPECT_TRUE(on_user_api);
}

// whois 의 epoch 는 그 노드가 본 epoch, versions 는 하트비트와 같은 {sw, schema, proto} — 전환 뒤 새 Active 는 더 큰 epoch 로 답한다
// (클라이언트는 아는 가장 큰 epoch 이상인 active 만 받아들인다). 한 IP 가 1초에 10번을 넘으면 429 rate_limited{retry_after_s}.
TEST_F(ClusterTest, WhoisCarriesEpochAndVersions) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitFor([&] { return a_.active() && b_.cluster->status()["state"] == "standby"; }));
  const auto before = call(a_.port, "GET", "/api/v1/cluster/whois");
  ASSERT_EQ(before.status, 200);
  EXPECT_EQ(before.body["epoch"], a_.cluster->epoch());
  EXPECT_EQ(before.body["versions"], cluster::versions(*a_.db));
  for (const char* k : {"sw", "schema", "proto"}) EXPECT_TRUE(before.body["versions"].contains(k)) << k;

  ASSERT_TRUE(waitFor([&] { return a_.cluster->status()["peers"][0]["state"] == "standby"; }));
  const std::string token = login(a_);
  ASSERT_FALSE(token.empty());
  auto sw = call(a_.port, "POST", "/api/v1/cluster/switchover", {{"Authorization", "Bearer " + token}});
  ASSERT_EQ(sw.status, 200) << sw.body.dump();
  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  ASSERT_TRUE(waitFor([&] { return call(b_.port, "GET", "/api/v1/cluster/whois").body.value("state", "") == "active"; }));
  const auto after = call(b_.port, "GET", "/api/v1/cluster/whois");
  EXPECT_GT(after.body["epoch"].get<int64_t>(), before.body["epoch"].get<int64_t>());

  int limited = 0;
  Reply last;
  for (int i = 0; i < 30; ++i) {
    auto r = call(a_.port, "GET", "/api/v1/cluster/whois");
    if (r.status == 429) {
      ++limited;
      last = r;
    }
  }
  EXPECT_GT(limited, 0);
  EXPECT_EQ(last.code(), "rate_limited");
  EXPECT_GE(last.body["error"]["details"]["retry_after_s"].get<int>(), 1) << last.body.dump();
}

// H3-3 — PRD R7.10 시험 8: A 에서 로그인 → A 장애 → B 에서 resume 성공(같은 세션 · single_session 한도에 걸리지 않음 —
// 같은 사용자의 새 로그인은 session_exists 라 한도는 살아 있다) → 되돌림(B → A 수동 전환) 뒤 A 에서도 resume.
TEST_F(ClusterTest, ResumeSurvivesFailoverAndFailback) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitSynced());
  auto pol = a_.auth->policy();
  pol.single_session = true;
  a_.auth->setPolicy(pol);
  const std::string pw = kAdminPw;
  auto lr = a_.auth->login(auth::LoginAttempt{"admin", pw, "127.0.0.1", true});
  ASSERT_TRUE(lr) << lr.error;
  ASSERT_EQ(lr.resume_secret.size(), 64u);
  const std::string sid = lr.principal.session_id;
  ASSERT_TRUE(waitFor([&] {
    return b_.auth->policy().single_session &&
           !b_.db->query("SELECT 1 AS x FROM sessions WHERE session_id=? AND resume_hash IS NOT NULL", {sid}).empty();
  }));
  a_.down();
  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  auto r = b_.auth->resume(lr.token, lr.resume_secret, "127.0.0.1");
  ASSERT_TRUE(r) << r.error;
  EXPECT_EQ(r.principal.session_id, sid);
  EXPECT_EQ(b_.auth->login(auth::LoginAttempt{"admin", pw, "127.0.0.1", false}).error, "session_exists");
  EXPECT_FALSE(b_.auth->resume(lr.token, lr.resume_secret, "127.0.0.1"));  // 옛 토큰 · secret 은 한 번 쓰면 끝

  // 되돌림: A 를 다시 올려 B 를 따르게 한 뒤 B → A 수동 전환
  ASSERT_NO_FATAL_FAILURE(a_.up());
  ASSERT_TRUE(waitFor([&] { return a_.state() == State::Standby && b_.cluster->status()["peers"][0]["state"] == "standby"; }));
  ASSERT_TRUE(waitFor([&] {
    return !a_.db->query("SELECT 1 AS x FROM sessions WHERE token_hash=?", {auth::AuthService::tokenHash(r.token)}).empty();
  }));
  // 재개한 세션 토큰으로 전환을 부른다(single_session 이라 새 로그인은 session_exists)
  auto sw = call(b_.port, "POST", "/api/v1/cluster/switchover", {{"Authorization", "Bearer " + r.token}});
  ASSERT_EQ(sw.status, 200) << sw.body.dump();
  ASSERT_TRUE(waitFor([&] { return a_.active(); }));
  auto r2 = a_.auth->resume(r.token, r.resume_secret, "127.0.0.1");
  ASSERT_TRUE(r2) << r2.error;
  EXPECT_EQ(r2.principal.session_id, sid);
}

// R7.10 시험 8 의 실패 쪽: 세션이 Standby 로 복제되기 전에 Active 가 죽으면 새 Active 에서 재개는 session_unknown —
// 클라이언트는 레이아웃을 둔 채 재인증 카드를 띄운다(R7.7).
TEST_F(ClusterTest, ResumeBeforeSessionReplicatedIsUnknown) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitSynced());
  to_a_->cut = true;  // B 가 A 의 oplog 를 당기지 못한다(세션 생성은 normal — 반동기를 기다리지 않는다)
  const std::string pw = kAdminPw;
  auto lr = a_.auth->login(auth::LoginAttempt{"admin", pw, "127.0.0.1", true});
  ASSERT_TRUE(lr) << lr.error;
  a_.down();
  to_a_->cut = false;
  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  auto r = b_.auth->resume(lr.token, lr.resume_secret, "127.0.0.1");
  EXPECT_FALSE(r);
  EXPECT_EQ(r.error, "session_unknown");
}
// H5-1(R7.3 · R7.5): 하트비트 recording_digest = 그 노드가 지금 녹화하고 있는 카메라. 피어는 Active 의 것을 본다 —
// Active 가 피어가 아니거나 하트비트가 준 나이보다 오래되면 「볼 수 없음」(nullopt — 내려간 노드는 계속 녹화).
TEST_F(ClusterTest, HeartbeatCarriesRecordingDigestAndPeersSeeActiveOne) {
  a_.recording_digest = [] { return json::array({"cam-1", "cam-2"}); };
  b_.recording_digest = [] { return json::array({"cam-3"}); };
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  using D = std::optional<std::set<std::string>>;
  ASSERT_TRUE(waitFor([&] { return b_.cluster->activeRecordingDigest(3'000'000) == D(std::set<std::string>{"cam-1", "cam-2"}); }));
  EXPECT_EQ(a_.cluster->activeRecordingDigest(3'000'000), std::nullopt);  // A 의 피어 B 는 Standby
  auto hb = peertest::peerCall(pki_.tls("node-b"), a_.peer_port, "node-a", "GET", "/api/v1/cluster/heartbeat").body;
  EXPECT_EQ(hb["recording_digest"], json::array({"cam-1", "cam-2"}));
  to_a_->cut = true;  // B 가 A 의 하트비트를 못 받는다 — 오래된 digest 로는 확인하지 않는다
  EXPECT_TRUE(waitFor([&] { return !b_.cluster->activeRecordingDigest(1'000'000).has_value(); }));
}

// H5-4(R7.5 예외): 하트비트 record_blocked = 녹화 채널이 세션 한도로 막힌 카메라. 피어는 Active 의 것을 그 하트비트의 시각과 함께
// 본다(같은 하트비트를 두 번 세지 않게) — Active 가 아니거나 오래되면 nullopt.
TEST_F(ClusterTest, HeartbeatCarriesRecordBlockedAndPeersSeeActiveOne) {
  a_.record_blocked = [] { return json::array({"cam-9"}); };
  b_.record_blocked = [] { return json::array({"cam-8"}); };
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitFor([&] {
    const auto v = b_.cluster->activeRecordBlocked(3'000'000);
    return v && v->cameras == std::set<std::string>{"cam-9"};
  }));
  EXPECT_EQ(a_.cluster->activeRecordBlocked(3'000'000), std::nullopt);  // A 의 피어 B 는 Standby
  const int64_t first = b_.cluster->activeRecordBlocked(3'000'000)->heartbeat_us;
  EXPECT_GT(first, 0);
  ASSERT_TRUE(waitFor([&] {
    const auto v = b_.cluster->activeRecordBlocked(3'000'000);
    return v && v->heartbeat_us > first;  // 다음 하트비트는 다른 시각
  }));
  auto hb = peertest::peerCall(pki_.tls("node-b"), a_.peer_port, "node-a", "GET", "/api/v1/cluster/heartbeat").body;
  EXPECT_EQ(hb["record_blocked"], json::array({"cam-9"}));
  to_a_->cut = true;
  EXPECT_TRUE(waitFor([&] { return !b_.cluster->activeRecordBlocked(1'000'000).has_value(); }));
}

// H1-b(PRD R7.2 되돌림): auto_failback 이 켜져 있으면 priority 가 높은 노드(A, 100)가 장애 뒤 돌아와 Standby 로 따라잡으면
// Active(B, 0)가 수동 전환과 같은 절차로 되돌린다(epoch +1 · 감사 cluster.switchover reason auto_failback).
TEST_F(ClusterTest, AutoFailbackReturnsToHigherPriorityNode) {
  tweak_ = [](cluster::ClusterConfig& c) { c.auto_failback = true; };
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  a_.down();
  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  const int64_t e = b_.cluster->epoch();
  ASSERT_NO_FATAL_FAILURE(a_.up());
  ASSERT_TRUE(waitFor([&] { return a_.active() && b_.state() == State::Standby; }, std::chrono::seconds(30)))
      << a_.cluster->status().dump() << b_.cluster->status().dump();
  EXPECT_GT(a_.cluster->epoch(), e);
  // B 는 대상(A)이 이전을 받아 준 응답을 받은 뒤에 감사를 쓴다 — A 가 active 가 된 순간에는 아직 없을 수 있다(묶음 ⑤ 불안정)
  EXPECT_TRUE(waitFor([&] { return b_.audited("cluster.switchover"); }));
  // 되돌린 뒤 흔들리지 않는다(낮은 priority 의 B 로 다시 넘기지 않는다)
  EXPECT_TRUE(holdsFor([&] { return a_.active(); }, std::chrono::milliseconds(kHeartbeatMs * 10)));
}

// 리뷰 f44e MAJOR: 돌아온 노드가 Standby 여도 아직 따라잡지 못했으면(여기서는 갈래점을 잃어 스냅숏을 미룬 채) 넘기지 않는다 —
// 넘기려 들면 쓰기를 멈춘 채 따라잡기를 기다리다 catch_up_timeout 실패 감사를 바퀴마다 되풀이한다.
TEST_F(ClusterTest, AutoFailbackWaitsUntilStandbyCaughtUp) {
  tweak_ = [](cluster::ClusterConfig& c) {
    c.auto_failback = true;
    c.switchover_catchup_ms = 600;  // 넘기려 들었으면 시험 창 안에 실패 감사가 남게 짧게
  };
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitSynced());
  to_a_->cut = true;
  to_b_->cut = true;
  wa_->cut = true;
  a_.db->upsert("cameras", camera("cam-lost", "격리 중 쓴 것"));
  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  for (int i = 0; i < 4; ++i) b_.db->upsert("cameras", camera("cam-b" + std::to_string(i), "B 가 쓴 것"));  // B 가 앞선다
  b_.db->exec("DELETE FROM epoch_history WHERE epoch >= 2");  // 갈래점을 잃었다 — A 는 Standby 로 따르되 따라잡지 못한다
  to_a_->cut = false;
  to_b_->cut = false;
  wa_->cut = false;
  ASSERT_TRUE(waitFor([&] { return a_.cluster->status()["resync_blocked"].is_object(); })) << a_.cluster->status().dump();
  ASSERT_EQ(a_.state(), State::Standby);
  EXPECT_TRUE(holdsFor([&] { return b_.active() && !b_.audited("cluster.switchover"); },
                       std::chrono::milliseconds(kHeartbeatMs * 15)))
      << "따라잡지 못한 Standby 로 넘기려 들었다";
}

// 기본(auto_failback 끔)은 되돌리지 않는다 — priority 가 높은 A 가 돌아와도 B 가 Active 그대로(R7.2 「되돌림은 수동이 기본」).
TEST_F(ClusterTest, NoAutoFailbackByDefault) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  EXPECT_FALSE(a_.cfg.auto_failback);
  a_.down();
  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  ASSERT_NO_FATAL_FAILURE(a_.up());
  ASSERT_TRUE(waitFor([&] { return a_.state() == State::Standby; }));
  EXPECT_TRUE(holdsFor([&] { return b_.active() && a_.state() == State::Standby; }, std::chrono::milliseconds(kHeartbeatMs * 15)));
  EXPECT_FALSE(b_.audited("cluster.switchover"));
}
// H5-2: 피어가 하트비트 digest 에 카메라를 마지막으로 넣은 시각을 그 노드가 사라져도 기억한다(공백의 옛 쪽 끝) · 마지막으로
// Active 가 된 까닭(녹화 위치 reason · cluster.failover)과 그 앞 Active.
TEST_F(ClusterTest, PeerRecordingSeenAndActivationOnFailover) {
  a_.recording_digest = [] { return json::array({"cam-1"}); };
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  ASSERT_TRUE(waitFor([&] { return b_.cluster->peerRecordingSeen("node-a").count("cam-1") > 0; }));
  EXPECT_TRUE(b_.cluster->peerRecordingSeen("node-x").empty());
  const int64_t seen = b_.cluster->peerRecordingSeen("node-a").at("cam-1");
  EXPECT_GT(seen, 0);
  EXPECT_LE(seen, nvr::nowUs());
  a_.down();
  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  const auto t = b_.cluster->lastActivation();
  EXPECT_EQ(t.reason, "failover");
  EXPECT_EQ(t.from, "node-a");
  EXPECT_EQ(t.epoch, b_.cluster->epoch());
  EXPECT_GE(b_.cluster->peerRecordingSeen("node-a").at("cam-1"), seen);  // 사라진 노드의 마지막 값이 남는다
}

TEST_F(ClusterTest, ActivationReasonOnSwitchover) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  httplib::Headers bearer{{"Authorization", "Bearer " + login(a_)}};
  ASSERT_TRUE(waitFor([&] { return a_.cluster->status()["peers"][0]["state"] == "standby"; }));
  auto sw = call(a_.port, "POST", "/api/v1/cluster/switchover", bearer);
  ASSERT_EQ(sw.status, 200) << sw.body.dump();
  ASSERT_TRUE(b_.active());
  const auto t = b_.cluster->lastActivation();
  EXPECT_EQ(t.reason, "switchover");
  EXPECT_EQ(t.from, "node-a");
  EXPECT_EQ(t.epoch, 2);
}

// O20 — 상태가 바뀔 때(그리고 시작할 때) 노드 로컬 값 cluster.last_state{state, epoch} 를 남긴다. 복제하지 않는 cluster_state
// 표라 oplog 에 들어가지 않는다. 설치판의 nvr-server --upgrade-precheck 가 읽어 Active 노드의 업그레이드를 멈춘다(PRD R22.12).
TEST_F(ClusterTest, StateChangesAreRecordedLocallyForUpgradePrecheck) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  auto last = [](Node& n) { return json::parse(n.db->localGet("cluster.last_state"), nullptr, false); };
  ASSERT_TRUE(waitFor([&] {
    const json a = last(a_), b = last(b_);
    return a.is_object() && b.is_object() && ((a["state"] == "active" && b["state"] == "standby") ||
                                              (b["state"] == "active" && a["state"] == "standby"));
  }));
  Node& active = last(a_)["state"] == "active" ? a_ : b_;
  EXPECT_EQ(last(active)["epoch"], active.cluster->epoch());
  for (Node* n : {&a_, &b_})
    for (const auto& e : n->db->oplogAfter(0, 100000)) EXPECT_NE(e.table, "cluster_state");
}
// SSE cluster 전환 이벤트(failover · switchover)는 max_gap_ms 를 싣는다 — 전환 순간에는 아직 못 쟀으므로 null(잰 뒤 서버가 같은
// event · epoch 로 값을 실어 한 번 더 낸다). 그 밖의 이벤트(peer_down 등)에는 없다.
TEST_F(ClusterTest, TransitionEventsCarryMaxGapMsNullUntilMeasured) {
  ASSERT_NO_FATAL_FAILURE(makeNodes());
  a_.down();
  ASSERT_TRUE(waitFor([&] { return b_.active(); }));
  ASSERT_TRUE(waitFor([&] { return b_.lastEvent("failover").has_value(); }));
  const json ev = *b_.lastEvent("failover");
  ASSERT_TRUE(ev.contains("max_gap_ms")) << ev.dump();
  EXPECT_TRUE(ev["max_gap_ms"].is_null());
  if (const auto pd = b_.lastEvent("peer_down")) EXPECT_FALSE(pd->contains("max_gap_ms")) << pd->dump();
}

}  // namespace
