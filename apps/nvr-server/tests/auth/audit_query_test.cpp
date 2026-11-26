// 감사 보강(V4): 조회 정렬 · 여러 값(OR) · 조건 결합(match) · 부분 일치(q), 60초 묶음(writeBundled), kcrypto 실패 감사
// (crypto.op_failed · crypto.keygen_failed), 새 카탈로그 분류, 자체시험(AuditLog::selfTest).
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "auth/audit_log.h"
#include "db/database.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;

namespace {

constexpr int64_t kStartUs = 1'790'000'000'000'000;

class AuditQueryTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    auth::AuditOptions o;
    o.node_id = "node-a";
    o.background = false;
    o.now_us = [this] { return clock_.load(); };
    log_ = auth::AuditLog::open(dir_.path() / "audit.db", std::vector<uint8_t>(32, 0x42), o);
  }
  void TearDown() override { auth::setCryptoFailureAudit(nullptr); }

  // 행 하나를 쓰고 시계를 1초 늘린다(ts 가 seq 와 같은 순서).
  static void put(auth::AuditLog& log, std::atomic<int64_t>* clock, const std::string& action,
                  const std::string& user, const std::string& result, const std::string& target,
                  const std::string& reason = {}) {
    auth::AuditEvent e;
    e.action = action;
    e.user_id = "id-" + user;
    e.username = user;
    e.result = result;
    e.target = target;
    e.reason = reason;
    ASSERT_TRUE(log.write(e));
    if (clock) *clock += 1'000'000;
  }
  void seed(auth::AuditLog& log, std::atomic<int64_t>* clock) {
    put(log, clock, "auth.login", "kim", "ok", "u-kim");                     // 1 auth
    put(log, clock, "camera.update", "lee", "ok", "Cam-North", "이름 변경");  // 2 config
    put(log, clock, "auth.lockout", "park", "failed", "u-park", "bad_password");  // 3 auth
    put(log, clock, "export.create", "kim", "ok", "cam-2");                  // 4 export
    put(log, clock, "auth.login", "lee", "denied", "u-lee", "mgmt_ip");      // 5 auth
  }
  static std::vector<std::string> col(const json& rows, const char* key) {
    std::vector<std::string> out;
    for (const auto& r : rows) out.push_back(r[key].is_string() ? r[key].get<std::string>() : r[key].dump());
    return out;
  }
  static std::vector<int64_t> seqs(const json& rows, const char* key = "seq") {
    std::vector<int64_t> out;
    for (const auto& r : rows) out.push_back(r[key].get<int64_t>());
    return out;
  }

  nvr::test::TempDir dir_;
  std::atomic<int64_t> clock_{kStartUs};
  std::unique_ptr<auth::AuditLog> log_;
};

TEST_F(AuditQueryTest, SortsByEachKeyBothDirections) {
  seed(*log_, &clock_);
  auth::AuditQuery q;
  EXPECT_EQ(seqs(log_->list(q)), (std::vector<int64_t>{5, 4, 3, 2, 1}));  // 기본 ts desc
  q.order = "asc";
  EXPECT_EQ(seqs(log_->list(q)), (std::vector<int64_t>{1, 2, 3, 4, 5}));
  q.sort = "seq";
  q.order = "desc";
  EXPECT_EQ(seqs(log_->list(q)), (std::vector<int64_t>{5, 4, 3, 2, 1}));
  // 같은 값끼리는 seq 를 같은 방향으로
  q.sort = "user";
  q.order = "asc";
  EXPECT_EQ(seqs(log_->list(q)), (std::vector<int64_t>{1, 4, 2, 5, 3}));  // kim kim lee lee park
  q.order = "desc";
  EXPECT_EQ(seqs(log_->list(q)), (std::vector<int64_t>{3, 5, 2, 4, 1}));
  q.sort = "action";
  q.order = "asc";
  EXPECT_EQ(seqs(log_->list(q)), (std::vector<int64_t>{3, 1, 5, 2, 4}));  // lockout login login camera export
  q.sort = "result";
  EXPECT_EQ(seqs(log_->list(q)), (std::vector<int64_t>{5, 3, 1, 2, 4}));  // denied failed ok ok ok
  q.sort = "category";
  EXPECT_EQ(seqs(log_->list(q)), (std::vector<int64_t>{1, 3, 5, 2, 4}));  // auth auth auth config export
}

TEST_F(AuditQueryTest, CommaValuesAreOrAndMatchCombinesFilters) {
  seed(*log_, &clock_);
  auth::AuditQuery q;
  q.action = "auth.login,auth.lockout";
  EXPECT_EQ(seqs(log_->list(q)), (std::vector<int64_t>{5, 3, 1}));
  q.user = "kim, park";  // 공백은 버린다 · user_id 로도 맞는다
  EXPECT_EQ(seqs(log_->list(q)), (std::vector<int64_t>{3, 1}));  // AND(기본)
  q.match_any = true;  // action 이 맞거나 user 가 맞거나
  EXPECT_EQ(seqs(log_->list(q)), (std::vector<int64_t>{5, 4, 3, 1}));
  q = {};
  q.result = "denied,failed";
  q.sort = "seq";
  q.order = "asc";
  EXPECT_EQ(seqs(log_->list(q)), (std::vector<int64_t>{3, 5}));
  q = {};
  q.category = "export,config";
  EXPECT_EQ(seqs(log_->list(q)), (std::vector<int64_t>{4, 2}));
  // 기간은 match 와 무관하게 AND
  q = {};
  q.user = "kim";
  q.action = "camera.update";
  q.match_any = true;
  q.from_us = kStartUs + 2'000'000;
  EXPECT_EQ(seqs(log_->list(q)), (std::vector<int64_t>{4}));
}

TEST_F(AuditQueryTest, QueryMatchesTargetOrReasonSubstring) {
  seed(*log_, &clock_);
  auth::AuditQuery q;
  q.q = "cam-";  // 대소문자 무시: Cam-North · cam-2
  EXPECT_EQ(seqs(log_->list(q)), (std::vector<int64_t>{4, 2}));
  q.q = "MGMT";  // 사유
  EXPECT_EQ(seqs(log_->list(q)), (std::vector<int64_t>{5}));
  q.q = "이름";
  EXPECT_EQ(seqs(log_->list(q)), (std::vector<int64_t>{2}));
  q.q = "없는 말";
  EXPECT_TRUE(log_->list(q).empty());
}

TEST_F(AuditQueryTest, SortValues) {
  for (const char* v : {"ts", "seq", "user", "action", "result", "category"}) EXPECT_TRUE(auth::auditSortValid(v)) << v;
  for (const char* v : {"", "ip", "ts;DROP", "TS"}) EXPECT_FALSE(auth::auditSortValid(v)) << v;
}

// 옛 nvr.db 표(서버가 지금 쓰는 생성자)도 같은 조건을 따른다 — result · reason 은 detail 에, 분류는 카탈로그 식으로.
TEST_F(AuditQueryTest, LegacyTableSupportsSameQuery) {
  auto db = db::Database::open(dir_.path() / "nvr.db");
  auth::AuditLog legacy(*db, std::vector<uint8_t>(32, 1));
  seed(legacy, nullptr);
  auth::AuditQuery q;
  q.sort = "seq";
  EXPECT_EQ(seqs(legacy.list(q), "id"), (std::vector<int64_t>{5, 4, 3, 2, 1}));
  q.action = "auth.login,auth.lockout";
  q.user = "park,kim";
  q.order = "asc";
  EXPECT_EQ(seqs(legacy.list(q), "id"), (std::vector<int64_t>{1, 3}));
  q = {};
  q.result = "denied,failed";
  q.sort = "result";
  q.order = "asc";
  EXPECT_EQ(seqs(legacy.list(q), "id"), (std::vector<int64_t>{5, 3}));
  q = {};
  q.category = "export";
  EXPECT_EQ(seqs(legacy.list(q), "id"), (std::vector<int64_t>{4}));
  q = {};
  q.q = "mgmt";
  EXPECT_EQ(seqs(legacy.list(q), "id"), (std::vector<int64_t>{5}));
  q = {};
  q.sort = "user";
  q.order = "desc";
  EXPECT_EQ(seqs(legacy.list(q), "id"), (std::vector<int64_t>{3, 5, 2, 4, 1}));
}

TEST_F(AuditQueryTest, NewCatalogActionsHaveCategories) {
  EXPECT_EQ(auth::auditCategoryOf("crypto.op_failed"), "security");
  EXPECT_EQ(auth::auditCategoryOf("crypto.keygen_failed"), "security");
  EXPECT_EQ(auth::auditCategoryOf("audit.start"), "audit");
  EXPECT_EQ(auth::auditCategoryOf("audit.stop"), "audit");
  EXPECT_EQ(auth::auditCategoryOf("client.connect"), "auth");
  EXPECT_EQ(auth::auditCategoryOf("client.disconnect"), "auth");
  EXPECT_EQ(auth::auditCategoryOf("client.update"), "security");
  EXPECT_EQ(auth::auditCategoryOf("time.config"), "config");
  EXPECT_EQ(auth::auditCategoryOf("clock.step"), "security");
  EXPECT_EQ(auth::auditCategoryOf("storage.volume_attach"), "retention");
  EXPECT_EQ(auth::auditCategoryOf("storage.volume_detach"), "retention");
  EXPECT_EQ(auth::auditCategoryOf("system.selftest"), "security");
  EXPECT_EQ(auth::auditCategoryOf("auth.token_reuse"), "auth");
}

TEST_F(AuditQueryTest, WriteBundledKeepsDetailAndCountsWithinWindow) {
  auth::AuditEvent e;
  e.action = "auth.token_reuse";
  e.ip = "10.0.0.9";
  e.result = "denied";
  e.reason = "revoked";
  e.detail = {{"token_hash", "abcd1234"}};
  for (int i = 0; i < 3; ++i) log_->writeBundled("k1", e);
  log_->writeBundled("k2", e);  // 다른 키는 따로
  auth::AuditQuery q;
  q.action = "auth.token_reuse";
  auto rows = log_->list(q);
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_EQ(rows[1]["detail"]["count"], 1);
  EXPECT_EQ(rows[1]["detail"]["token_hash"], "abcd1234");
  clock_ += 61'000'000;
  log_->tick();  // 창이 끝난 묶음을 남긴다
  rows = log_->list(q);
  ASSERT_EQ(rows.size(), 3u);
  EXPECT_EQ(rows[0]["detail"]["count"], 2);
  EXPECT_EQ(rows[0]["detail"]["token_hash"], "abcd1234");
  EXPECT_EQ(rows[0]["detail"]["from_us"], kStartUs);
  EXPECT_EQ(rows[0]["reason"], "revoked");
}

// kcrypto 가 거부한 연산(틀린 태그로 복호 — KC_ERR_AUTH)을 crypto.op_failed 로 남기고, 같은 유형은 60초에 묶는다.
TEST_F(AuditQueryTest, CryptoFailuresAreAuditedAndBundledPerOp) {
  auth::setCryptoFailureAudit(log_.get());
  const uint8_t key[32] = {1}, nonce[12] = {2};
  uint8_t ct[16] = {}, tag[16] = {}, out[16];
  for (int i = 0; i < 3; ++i)
    EXPECT_EQ(auth::cryptoCheck("decrypt", kc_aead_decrypt(KC_SUITE_ARIA256_GCM, key, nonce, nullptr, 0, ct, sizeof ct,
                                                           out, tag)),
              KC_ERR_AUTH);
  EXPECT_EQ(auth::cryptoCheck("random", kc_random(nullptr, 16)), KC_ERR_PARAM);
  EXPECT_EQ(auth::cryptoCheck("hash", KC_OK), KC_OK);  // 성공은 남기지 않는다
  EXPECT_EQ(auth::keygenCheck("DEK", KC_ERR_ENTROPY), KC_ERR_ENTROPY);
  EXPECT_EQ(auth::keygenCheck("DEK", KC_ERR_ENTROPY), KC_ERR_ENTROPY);  // 키 생성 실패는 묶지 않는다

  auth::AuditQuery q;
  q.action = "crypto.op_failed";
  q.sort = "seq";
  q.order = "asc";
  auto rows = log_->list(q);
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_EQ(rows[0]["target"], "decrypt");
  EXPECT_EQ(rows[0]["result"], "failed");
  EXPECT_EQ(rows[0]["reason"], "KC_ERR_AUTH");
  EXPECT_EQ(rows[0]["category"], "security");
  EXPECT_EQ(rows[0]["detail"]["op"], "decrypt");
  EXPECT_EQ(rows[0]["detail"]["count"], 1);
  EXPECT_EQ(rows[1]["target"], "random");
  EXPECT_EQ(rows[1]["reason"], "KC_ERR_PARAM");
  q.action = "crypto.keygen_failed";
  rows = log_->list(q);
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_EQ(rows[0]["detail"]["kind"], "DEK");
  EXPECT_EQ(rows[0]["reason"], "KC_ERR_ENTROPY");

  clock_ += 61'000'000;
  log_->tick();
  q.action = "crypto.op_failed";
  q.target = "decrypt";
  q.order = "desc";
  rows = log_->list(q);
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_EQ(rows[0]["detail"]["count"], 2);  // 창 안의 나머지 두 번

  // 감사 로그를 떼면 로그만 남긴다
  auth::setCryptoFailureAudit(nullptr);
  auth::cryptoCheck("mac", KC_ERR_PARAM);
  q = {};
  q.action = "crypto.op_failed";
  EXPECT_EQ(log_->list(q).size(), 3u);
}

TEST_F(AuditQueryTest, SelfTestWritesAndVerifiesChain) {
  std::string detail;
  EXPECT_TRUE(log_->selfTest(&detail)) << detail;
  auth::AuditQuery q;
  q.action = "audit.selftest";
  EXPECT_EQ(log_->list(q).size(), 1u);
  EXPECT_TRUE(log_->verifyChain());
}

}  // namespace
