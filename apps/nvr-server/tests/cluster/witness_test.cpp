// 증인(WitnessService · WitnessClient, PRD R7.2 · R7.4 · R7.9) — 임대 CAS · epoch 이력 · 재시작 영속 · 보관함 ·
// 노드 인증서 인증(mTLS: members 의 node_id 만 · 본문 node 는 인증서의 node_id).
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>
#include <sqlite3.h>

#include <chrono>
#include <map>
#include <memory>

#include "api/api_server.h"
#include "auth/auth.h"
#include "cluster/witness_service.h"
#include "db/database.h"
#include "peer_test_util.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;

namespace {

constexpr const char* kWitnessId = "w";

struct History {
  int64_t epoch = 0, start_seq = 0;
  std::string node, reason, prev;
};

// 노드마다 자기 노드 인증서로 거는 WitnessClient — 시험 본문은 노드 이름으로 부른다(본문 node = 인증서 node_id).
struct Clients {
  std::map<std::string, cluster::WitnessClient> by;
  cluster::WitnessClient& as(const std::string& n) { return by.at(n); }
  cluster::WitnessLease acquire(const std::string& n, int64_t e, int prio, int64_t seq) {
    return as(n).acquire(n, e, prio, seq);
  }
  cluster::WitnessLease renew(const std::string& n, int64_t e) { return as(n).renew(n, e); }
  cluster::WitnessLease transfer(const std::string& n, int64_t e, const std::string& to, int64_t seq) {
    return as(n).transfer(n, e, to, seq);
  }
  cluster::WitnessHoldReply hold(const std::string& n, int64_t e, int64_t seq, const std::vector<uint8_t>& blob) {
    return as(n).hold(n, e, seq, blob);
  }
  cluster::WitnessHolds holds(int64_t after) { return as("a").holds(after); }
};

class WitnessTest : public ::testing::Test {
 protected:
  void SetUp() override {
    peertest::ignoreSigpipe();
    ASSERT_EQ(kc_init(), KC_OK);
    cfg_.db_path = dir_.path() / "witness.db";
    cfg_.members = {"a", "b"};
    port_ = nvr::test::allocatePort();
  }
  void TearDown() override { down(); }

  // 증인 프로세스(서비스) 하나 — 같은 witness.db 로 다시 띄우면 재시작이다.
  void up() {
    db_ = db::Database::open(dir_.path() / "nvr.db");
    auth_ = std::make_unique<auth::AuthService>(*db_, auth::AuthOptions{1000});
    api_ = std::make_unique<api::ApiServer>(*auth_, pki_.provider(kWitnessId, cfg_.members));
    witness_ = std::make_unique<cluster::WitnessService>(*api_, cfg_);
    ASSERT_TRUE(api_->start("127.0.0.1", port_));
  }
  // 라우트가 this 를 쓰므로 ApiServer 를 먼저 멈춘다.
  void down() {
    if (api_) api_->stop();
    witness_.reset();
    api_.reset();
    auth_.reset();
    db_.reset();
  }

  std::string url() const { return "https://127.0.0.1:" + std::to_string(port_); }
  // 시험에서는 부하로 늦은 응답에 흔들리지 않게 시간 초과를 넉넉히 준다(운영 기본값은 짧다).
  Clients client() {
    Clients c;
    for (const char* n : {"a", "b", "x"}) c.by.emplace(n, cluster::WitnessClient(url(), kWitnessId, pki_.tls(n), 10000));
    return c;
  }

  std::vector<History> history() {
    sqlite3* db = nullptr;
    EXPECT_EQ(sqlite3_open_v2(nvr::test::utf8Path(cfg_.db_path).c_str(), &db, SQLITE_OPEN_READONLY, nullptr),
              SQLITE_OK);
    sqlite3_stmt* s = nullptr;
    EXPECT_EQ(sqlite3_prepare_v2(db, "SELECT epoch, node_id, start_seq, reason, prev_node FROM epoch_history "
                                     "ORDER BY epoch", -1, &s, nullptr),
              SQLITE_OK);
    std::vector<History> out;
    auto text = [&](int c) { return std::string(reinterpret_cast<const char*>(sqlite3_column_text(s, c))); };
    while (sqlite3_step(s) == SQLITE_ROW)
      out.push_back({sqlite3_column_int64(s, 0), sqlite3_column_int64(s, 2), text(1), text(3), text(4)});
    sqlite3_finalize(s);
    sqlite3_close(db);
    return out;
  }

  nvr::test::TempDir dir_;
  peertest::Pki pki_{dir_.path() / "pki", {"a", "b", "x", kWitnessId}};
  peertest::Pki other_{dir_.path() / "other-pki", {"a"}};  // 다른 사이트 CA
  cluster::WitnessConfig cfg_;
  uint16_t port_ = 0;
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::AuthService> auth_;
  std::unique_ptr<api::ApiServer> api_;
  std::unique_ptr<cluster::WitnessService> witness_;
};

TEST_F(WitnessTest, AcquireEmptyLeaseBumpsEpochAndRecordsHistory) {
  up();
  auto w = client();
  auto r = w.acquire("a", 0, 100, 42);
  EXPECT_TRUE(r.reachable);
  EXPECT_EQ(r.status, 200);
  EXPECT_TRUE(r.granted);
  EXPECT_EQ(r.holder, "a");
  EXPECT_EQ(r.epoch, 1);
  EXPECT_EQ(r.lease_ms, 5000);
  EXPECT_GT(r.remaining_ms, 0);

  auto h = history();
  ASSERT_EQ(h.size(), 1u);
  EXPECT_EQ(h[0].epoch, 1);
  EXPECT_EQ(h[0].node, "a");
  EXPECT_EQ(h[0].start_seq, 42);
  EXPECT_EQ(h[0].reason, "bootstrap");
  EXPECT_EQ(h[0].prev, "");
}

TEST_F(WitnessTest, OtherNodeAcquireRejectedWhileHeld) {
  up();
  auto w = client();
  ASSERT_TRUE(w.acquire("a", 0, 100, 0).granted);
  auto r = w.acquire("b", 1, 200, 99);
  EXPECT_TRUE(r.reachable);
  EXPECT_FALSE(r.granted);
  EXPECT_EQ(r.holder, "a");
  EXPECT_EQ(r.epoch, 1);
  EXPECT_GT(r.remaining_ms, 0);
  EXPECT_EQ(history().size(), 1u);
}

TEST_F(WitnessTest, OnlyHolderRenewsWithSameEpoch) {
  up();
  auto w = client();
  ASSERT_TRUE(w.acquire("a", 0, 100, 0).granted);
  EXPECT_FALSE(w.renew("b", 1).granted);
  EXPECT_FALSE(w.renew("a", 0).granted);
  auto r = w.renew("a", 1);
  EXPECT_TRUE(r.granted);
  EXPECT_EQ(r.holder, "a");
  EXPECT_EQ(r.epoch, 1);
  EXPECT_EQ(history().size(), 1u);  // 갱신은 epoch 를 바꾸지 않는다
}

TEST_F(WitnessTest, AfterExpiryOtherNodeAcquiresAndOldHolderCannotReturnToSameEpoch) {
  cfg_.lease_ms = 200;
  cfg_.grace_ms = 100;
  up();
  auto w = client();
  ASSERT_TRUE(w.acquire("a", 0, 100, 0).granted);
  cluster::WitnessLease got;
  ASSERT_TRUE(nvr::test::waitUntil([&] {
    got = w.acquire("b", 1, 100, 7);
    return got.granted;
  }));
  EXPECT_EQ(got.holder, "b");
  EXPECT_EQ(got.epoch, 2);

  // 옛 holder 는 옛 epoch 로 갱신도 획득도 못 한다.
  EXPECT_FALSE(w.renew("a", 1).granted);
  auto back = w.acquire("a", 1, 100, 0);
  EXPECT_FALSE(back.granted);
  EXPECT_EQ(back.epoch, 2);

  auto h = history();
  ASSERT_EQ(h.size(), 2u);
  EXPECT_EQ(h[1].epoch, 2);
  EXPECT_EQ(h[1].node, "b");
  EXPECT_EQ(h[1].start_seq, 7);
  EXPECT_EQ(h[1].reason, "failover");
  EXPECT_EQ(h[1].prev, "a");

  // b 의 임대도 끝나면 a 는 새 epoch(3)으로만 돌아온다.
  ASSERT_TRUE(nvr::test::waitUntil([&] {
    got = w.acquire("a", 2, 100, 0);
    return got.granted;
  }));
  EXPECT_EQ(got.epoch, 3);
}

TEST_F(WitnessTest, TransferOnlyByHolder) {
  up();
  auto w = client();
  ASSERT_TRUE(w.acquire("a", 0, 100, 0).granted);
  EXPECT_FALSE(w.transfer("b", 1, "c", 0).granted);
  EXPECT_FALSE(w.transfer("a", 0, "b", 0).granted);

  auto r = w.transfer("a", 1, "b", 15);
  EXPECT_TRUE(r.granted);
  EXPECT_EQ(r.holder, "b");
  EXPECT_EQ(r.epoch, 2);
  EXPECT_FALSE(w.renew("a", 1).granted);
  EXPECT_FALSE(w.renew("a", 2).granted);
  EXPECT_TRUE(w.renew("b", 2).granted);

  auto h = history();
  ASSERT_EQ(h.size(), 2u);
  EXPECT_EQ(h[1].node, "b");
  EXPECT_EQ(h[1].start_seq, 15);
  EXPECT_EQ(h[1].reason, "switchover");
  EXPECT_EQ(h[1].prev, "a");
}

TEST_F(WitnessTest, LeaseEpochAndHoldsSurviveRestart) {
  up();
  {
    auto w = client();
    ASSERT_TRUE(w.acquire("a", 0, 100, 0).granted);
    ASSERT_TRUE(w.transfer("a", 1, "b", 3).granted);
    ASSERT_TRUE(w.hold("b", 2, 5, {1, 2, 3}).stored);
  }
  down();
  up();
  auto w = client();
  // 꺼져 있던 동안의 시간은 알 수 없으므로 다시 뜬 증인은 옛 holder 의 약속을 지킨다.
  auto other = w.acquire("a", 2, 100, 0);
  EXPECT_FALSE(other.granted);
  EXPECT_EQ(other.holder, "b");
  EXPECT_EQ(other.epoch, 2);
  auto r = w.renew("b", 2);
  EXPECT_TRUE(r.granted);
  EXPECT_EQ(r.epoch, 2);
  EXPECT_EQ(history().size(), 2u);
  auto hs = w.holds(0);
  ASSERT_EQ(hs.holds.size(), 1u);
  EXPECT_EQ(hs.holds[0].blob, (std::vector<uint8_t>{1, 2, 3}));
}

TEST_F(WitnessTest, HoldStoreAndList) {
  up();
  auto w = client();
  ASSERT_TRUE(w.acquire("a", 0, 100, 0).granted);
  auto s1 = w.hold("a", 1, 10, {0xAA, 0xBB});
  EXPECT_TRUE(s1.reachable);
  EXPECT_TRUE(s1.stored);
  EXPECT_TRUE(w.hold("a", 1, 11, {0xCC}).stored);
  // holder 가 아니거나 epoch 가 다르면 받지 않는다(밀려난 Active 의 늦은 항목).
  auto rej = w.hold("b", 1, 12, {0xDD});
  EXPECT_TRUE(rej.reachable);
  EXPECT_FALSE(rej.stored);
  EXPECT_EQ(rej.holder, "a");
  EXPECT_FALSE(w.hold("a", 0, 12, {0xDD}).stored);

  auto all = w.holds(0);
  EXPECT_TRUE(all.reachable);
  ASSERT_EQ(all.holds.size(), 2u);
  EXPECT_EQ(all.holds[0].seq, 10);
  EXPECT_EQ(all.holds[0].epoch, 1);
  EXPECT_EQ(all.holds[0].node, "a");
  EXPECT_EQ(all.holds[0].blob, (std::vector<uint8_t>{0xAA, 0xBB}));
  EXPECT_GT(all.holds[0].created_us, 0);
  EXPECT_EQ(all.holds[1].seq, 11);
  auto after = w.holds(10);
  ASSERT_EQ(after.holds.size(), 1u);
  EXPECT_EQ(after.holds[0].seq, 11);
}

// 공유 비밀은 없다 — members 밖 노드 · 다른 CA 의 인증서 · 인증서 없는 요청(옛 비밀 헤더 포함)은 TLS 에서 끊기고,
// 다른 노드의 이름으로 한 요청은 403 이다.
TEST_F(WitnessTest, OnlyMemberNodeCertificatesAreAccepted) {
  up();
  auto outsider = client().as("x").acquire("x", 0, 100, 0);  // 같은 CA, 피어 목록 밖
  EXPECT_FALSE(outsider.reachable);
  EXPECT_FALSE(outsider.granted);
  cluster::WitnessClient foreign(url(), kWitnessId, other_.tls("a"), 10000);  // node_id 는 같고 CA 가 다르다
  EXPECT_FALSE(foreign.acquire("a", 0, 100, 0).reachable);
  EXPECT_FALSE(foreign.holds(0).reachable);

  // 클라이언트 인증서 없이(옛 공유 비밀 헤더만) — 핸드셰이크에서 끊긴다.
  {
    httplib::SSLClient raw("127.0.0.1", port_);
    raw.enable_server_certificate_verification(false);
    auto r = raw.Post("/api/v1/witness/lease", httplib::Headers{{"X-NVR-Cluster-Secret", "witness-secret-1"}},
                      R"({"op":"acquire","node":"a","epoch_seen":0})", "application/json");
    EXPECT_FALSE(r);
  }

  // 본문 node 가 인증서의 node_id 와 다르면 403(b 가 a 의 이름으로 획득 · 보관하지 못한다).
  auto as_b = pki_.tls("b");
  auto r = peertest::peerCall(as_b, port_, kWitnessId, "POST", "/api/v1/witness/lease",
                              R"({"op":"acquire","node":"a","epoch_seen":0})");
  EXPECT_EQ(r.status, 403);
  EXPECT_EQ(r.code(), "forbidden");
  r = peertest::peerCall(as_b, port_, kWitnessId, "POST", "/api/v1/witness/hold",
                         R"({"node":"a","epoch":1,"seq":1,"blob":"AQ=="})");
  EXPECT_EQ(r.status, 403);
  // 본문이 틀리면 400
  r = peertest::peerCall(as_b, port_, kWitnessId, "POST", "/api/v1/witness/lease",
                         R"({"op":"steal","node":"b","epoch_seen":0})");
  EXPECT_EQ(r.status, 400);
  EXPECT_EQ(r.code(), "bad_request");
  // 앞의 거절은 임대를 바꾸지 않았다.
  EXPECT_TRUE(client().acquire("a", 0, 100, 0).granted);
  EXPECT_TRUE(history().size() == 1u);
}

// 거는 쪽도 증인을 인증서로 확인한다 — 기대한 증인 node_id 가 아니면 닿지 않은 것으로 본다.
TEST_F(WitnessTest, ClientRefusesUnexpectedWitnessIdentity) {
  up();
  cluster::WitnessClient wrong(url(), "b", pki_.tls("a"), 10000);  // 증인 인증서는 w 다
  EXPECT_FALSE(wrong.acquire("a", 0, 100, 0).reachable);
  EXPECT_TRUE(history().empty());
}

TEST_F(WitnessTest, ClientReportsUnreachableWhenWitnessDown) {
  // 아무도 듣지 않는 포트
  cluster::WitnessClient none(url(), kWitnessId, pki_.tls("a"), 500);
  auto r = none.acquire("a", 0, 100, 0);
  EXPECT_FALSE(r.reachable);
  EXPECT_EQ(r.status, 0);
  EXPECT_FALSE(r.granted);
  EXPECT_FALSE(none.hold("a", 1, 1, {1}).reachable);
  EXPECT_FALSE(none.holds(0).reachable);

  up();
  EXPECT_TRUE(client().renew("a", 0).reachable);
  down();
  EXPECT_FALSE(none.renew("a", 0).reachable);
}

}  // namespace
