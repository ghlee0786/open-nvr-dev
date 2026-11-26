// 모르는 토큰 감사(auth.token_reuse)의 IP 당 상한(PRD R8.11): 토큰을 바꿔 가며 보내도 감사 행이 요청마다 늘지 않고, 실제로
// 끝난 세션의 토큰(revoked · expired)은 상한과 상관없이 남는다.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <atomic>

#include "auth/audit_log.h"
#include "auth/auth.h"
#include "db/repos.h"
#include "support/test_support.h"

using namespace nvr::server;

namespace {

constexpr const char* kPw = "Tq7!mZr4#k";
constexpr int64_t kSecUs = 1000000;

class TokenReuseTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    db_ = db::Database::open(dir_.path() / "nvr.db");
    auth::AuthOptions opts;
    opts.password_iterations = 1000;
    opts.background = false;
    opts.now_us = [this] { return clock_.load(); };
    auth_ = std::make_unique<auth::AuthService>(*db_, opts);
    auth_->bootstrapAdmin(kPw);
    auth::AuditOptions ao;
    ao.node_id = "node-a";
    ao.background = false;
    audit_ = auth::AuditLog::open(dir_.path() / "audit.db", std::vector<uint8_t>(32, 0x42), ao);
    auth_->setAudit(audit_.get());
  }
  void TearDown() override { auth_->setAudit(nullptr); }

  static std::string hashOf(int i) { return auth::AuthService::tokenHash("token-" + std::to_string(i)); }
  nlohmann::json rows() { return audit_->list(0, 0, "", "auth.token_reuse", 1000); }  // 새것부터

  nvr::test::TempDir dir_;
  std::atomic<int64_t> clock_{1'790'000'000 * kSecUs};
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::AuditLog> audit_;
  std::unique_ptr<auth::AuthService> auth_;
};

}  // namespace

TEST_F(TokenReuseTest, UnknownTokensAreCappedPerIpAndSummarized) {
  for (int i = 0; i < 50; ++i) auth_->auditTokenReuse(hashOf(i), "10.0.0.9");
  EXPECT_EQ(rows().size(), 10u);
  // 다른 IP 는 따로 센다.
  auth_->auditTokenReuse(hashOf(0), "10.0.0.8");
  EXPECT_EQ(rows().size(), 11u);
  // 끝난 세션의 토큰은 상한을 넘긴 IP 에서 와도 남는다.
  auto login = auth_->login("admin", kPw, "127.0.0.1", nullptr);
  ASSERT_TRUE(login);
  auth_->logout(login->first);
  auth_->auditTokenReuse(auth::AuthService::tokenHash(login->first), "10.0.0.9");
  auto r = rows();
  ASSERT_EQ(r.size(), 12u);
  EXPECT_NE(r[0].dump().find("revoked"), std::string::npos) << r[0].dump();

  // 창이 지나면 행을 만들지 않은 횟수를 한 행으로 남기고 다시 센다.
  clock_ += 61 * kSecUs;
  auth_->sweep();
  r = rows();
  ASSERT_EQ(r.size(), 13u);
  EXPECT_EQ(r[0]["ip"], "10.0.0.9");
  EXPECT_NE(r[0].dump().find("\"count\":40"), std::string::npos) << r[0].dump();
  for (int i = 100; i < 150; ++i) auth_->auditTokenReuse(hashOf(i), "10.0.0.9");
  EXPECT_EQ(rows().size(), 23u);
}
