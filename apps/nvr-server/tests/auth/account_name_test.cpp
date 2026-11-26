// 계정 이름 규칙 · 첫 관리자 이름 · 금지 이름 계정 가드(34장 3.4.1 ④) · 계정 잠금 통보 · 재사용 판정(34장 2.2.2 · 2.4.1 ④)
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include "auth/auth.h"
#include "db/repos.h"
#include "support/test_support.h"

using namespace nvr::server;
namespace dto = nvr::dto;

namespace {

constexpr const char* kPw = "Adm1n!pass";

TEST(AccountNameTest, UsernameRules) {
  for (const char* n : {"root", "admin", "Administrator", "SYSADMIN", "system", "Guest", "user", "test", "operator",
                        "nvr", "OpenNVR", "open-nvr"})
    EXPECT_EQ(auth::usernameViolation(n), "reserved_username") << n;
  EXPECT_EQ(auth::usernameViolation("acme-cam", {"ACME-Cam"}), "reserved_username");  // 설정 account.reserved_names
  for (const std::string n : {std::string("ab"), std::string(33, 'k'), std::string("kim lee"), std::string("kim@x"),
                              std::string("관리자"), std::string()})
    EXPECT_EQ(auth::usernameViolation(n), "bad_request") << n;
  for (const std::string n : {std::string("kim"), std::string(32, 'k'), std::string("ops.admin_1-a"), std::string("Admin2")})
    EXPECT_EQ(auth::usernameViolation(n), "") << n;
}

class AccountNameServiceTest : public ::testing::Test {
 protected:
  void SetUp() override { ASSERT_EQ(kc_init(), KC_OK); }
  std::unique_ptr<auth::AuthService> make(bool certified, std::vector<std::string> reserved = {}) {
    auth::AuthOptions o{1000};
    o.background = false;
    o.certified = certified;
    o.reserved_names = std::move(reserved);
    return std::make_unique<auth::AuthService>(*db_, o);
  }
  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_ = db::Database::open(dir_.path() / "nvr.db");
};

TEST_F(AccountNameServiceTest, BootstrapAdminTakesConfiguredNameAndAppliesRules) {
  auto auth = make(false, {"acme"});
  EXPECT_THROW(auth->bootstrapAdmin("admin", kPw), std::invalid_argument);
  EXPECT_THROW(auth->bootstrapAdmin("ACME", kPw), std::invalid_argument);
  EXPECT_THROW(auth->bootstrapAdmin("ab", kPw), std::invalid_argument);
  EXPECT_TRUE(db::UserRepo(*db_).empty());
  auth->bootstrapAdmin("ops.chief", kPw);
  auto u = db::UserRepo(*db_).findByUsername("ops.chief");
  ASSERT_TRUE(u);
  EXPECT_EQ(u->roles, std::vector<std::string>{"role-sysadmin"});
  EXPECT_FALSE(db::UserRepo(*db_).findByUsername("admin"));
  auto r = auth->login(auth::LoginAttempt{"ops.chief", kPw, "127.0.0.1"});
  ASSERT_TRUE(r);
  EXPECT_FALSE(r.principal.must_rename);
  EXPECT_TRUE(auth->reportReservedNames().empty());
}

TEST_F(AccountNameServiceTest, ExistingReservedAccountIsReportedAndMustRenameWhenCertified) {
  make(false)->bootstrapAdmin(kPw);  // 옛 설치 — 고정 admin
  std::vector<uint8_t> key(32, 0x11);
  auth::AuditLog audit(*db_, key);

  auto standard = make(false);
  standard->setAudit(&audit);
  EXPECT_EQ(standard->reportReservedNames(), std::vector<std::string>{"admin"});
  auto r = standard->login(auth::LoginAttempt{"admin", kPw, "127.0.0.1"});
  ASSERT_TRUE(r);
  EXPECT_FALSE(r.principal.must_rename);  // 표준 구성은 경고만
  standard->logout(r.token);

  auto certified = make(true);
  certified->setAudit(&audit);
  EXPECT_EQ(certified->reportReservedNames(), std::vector<std::string>{"admin"});
  EXPECT_EQ(audit.list(0, 0, "", "account.reserved_name_in_use", 10).size(), 2u);
  r = certified->login(auth::LoginAttempt{"admin", kPw, "127.0.0.1"});
  ASSERT_TRUE(r);
  EXPECT_TRUE(r.principal.must_rename);
  EXPECT_TRUE(certified->validate(r.token)->must_rename);
  // 이름을 바꾸면 가드가 풀린다.
  auto u = *db::UserRepo(*db_).findByUsername("admin");
  u.username = "ops.chief";
  db::UserRepo(*db_).put(u, std::nullopt);
  EXPECT_FALSE(certified->validate(r.token)->must_rename);
}

TEST_F(AccountNameServiceTest, LockoutNotifiesWithAdminFlag) {
  auto auth = make(false);
  auth->bootstrapAdmin("ops.chief", kPw);
  dto::User op;
  op.id = "u-op";
  op.username = "kim";
  op.roles = {"role-operator"};
  db::UserRepo(*db_).put(op, auth->hashPassword(kPw));

  std::vector<auth::AccountLocked> got;
  const int sub = auth->subscribeAccountLocked([&](const auth::AccountLocked& e) { got.push_back(e); });
  for (int i = 0; i < 5; ++i) auth->login(auth::LoginAttempt{"kim", "wrong", "10.0.0.7"});
  for (int i = 0; i < 5; ++i) auth->login(auth::LoginAttempt{"ops.chief", "wrong", "10.0.0.8"});
  for (int i = 0; i < 5; ++i) auth->login(auth::LoginAttempt{"ghost", "wrong", "10.0.0.9"});  // 없는 계정은 통보 없음
  auth->unsubscribe(sub);
  ASSERT_EQ(got.size(), 2u);
  EXPECT_EQ(got[0].username, "kim");
  EXPECT_EQ(got[0].ip, "10.0.0.7");
  EXPECT_FALSE(got[0].admin);
  EXPECT_GT(got[0].locked_until_us, got[0].ts_us);
  EXPECT_EQ(got[1].username, "ops.chief");
  EXPECT_TRUE(got[1].admin);
}

TEST_F(AccountNameServiceTest, TokenRejectReason) {
  auto auth = make(false);
  auth->bootstrapAdmin("ops.chief", kPw);
  auto a = auth->login(auth::LoginAttempt{"ops.chief", kPw, "127.0.0.1"});
  ASSERT_TRUE(a);
  const auto h = auth::AuthService::tokenHash(a.token);
  auth->logout(a.token);
  EXPECT_EQ(auth->tokenRejectReason(h), "revoked");
  EXPECT_EQ(auth->tokenRejectReason(auth::AuthService::tokenHash("never-issued")), "unknown");
}

}  // namespace
