// 비밀번호 조합 규칙 · 재사용 · 실패 계수 · 로그인 자원 보호(속도 제한 · 없는 계정 더미 해시)
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <chrono>

#include "auth/auth.h"
#include "db/repos.h"
#include "support/test_support.h"

using namespace nvr::server;
namespace dto = nvr::dto;
using Violations = std::vector<std::string>;

namespace {

constexpr const char* kPw = "Tq7!mZr4#k";

class PasswordTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    dto::User u;
    u.id = "u-kim";
    u.username = "kim";
    u.roles = {"role-operator"};
    db::UserRepo(*db_).put(u, std::nullopt);
    auth_.setPassword(u.id, kPw, false);
  }

  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_ = db::Database::open(dir_.path() / "nvr.db");
  auth::AuthService auth_{*db_, auth::AuthOptions{1000}};
};

TEST(PasswordPolicy, CompositionRules) {
  EXPECT_EQ(auth::passwordPolicy(kPw, "kim"), Violations{});
  EXPECT_EQ(auth::passwordPolicy("password1!", ""), Violations{"upper"});
  EXPECT_EQ(auth::passwordPolicy("Abc12345!", ""), Violations{"sequence"});
  EXPECT_EQ(auth::passwordPolicy("Aaaa1234!", ""), (Violations{"repeat", "sequence"}));
  EXPECT_EQ(auth::passwordPolicy("Xkim7!Tqz", "KIM"), Violations{"user_id"});  // 대소문자 무시
  EXPECT_EQ(auth::passwordPolicy("Xkim7!Tqz", "ki"), Violations{});            // 3자 미만 ID 는 보지 않는다
  EXPECT_EQ(auth::passwordPolicy("Tq7!mZr4", ""), Violations{"length"});
  std::string long_pw;
  for (int i = 0; i < 7; ++i) long_pw += kPw;  // 70자
  EXPECT_EQ(auth::passwordPolicy(long_pw, ""), Violations{"length"});
  EXPECT_EQ(auth::passwordPolicy("Tq7 mZr4 k", ""), Violations{"special"});  // 공백은 특수 문자가 아니다
  EXPECT_EQ(auth::passwordPolicy("Tqwe7!mZr", ""), Violations{"sequence"});  // 키보드 가로 줄
  EXPECT_EQ(auth::passwordPolicy("Tewq7!mZr", ""), Violations{"sequence"});  // 역방향
  EXPECT_EQ(auth::passwordPolicy("TQ7!MZR4#K", ""), Violations{"lower"});
}

TEST(PasswordPolicy, BootstrapRejectsWeakPassword) {
  ASSERT_EQ(kc_init(), KC_OK);
  nvr::test::TempDir dir;
  auto db = db::Database::open(dir.path() / "nvr.db");
  auth::AuthService auth(*db, auth::AuthOptions{1000});
  EXPECT_THROW(auth.bootstrapAdmin("Admin123!"), std::invalid_argument);  // ID 포함 · 순차
  EXPECT_TRUE(db::UserRepo(*db).empty());
}

TEST(SingleHost, NormalizesAndRejectsRanges) {
  std::string err;
  EXPECT_EQ(auth::normalizeSingleHost(" 10.0.0.5 "), "10.0.0.5");
  EXPECT_EQ(auth::normalizeSingleHost("2001:DB8:0:0:0:0:0:1"), "2001:db8::1");
  EXPECT_EQ(auth::normalizeSingleHost("::ffff:192.168.1.7"), "192.168.1.7");
  EXPECT_EQ(auth::normalizeSingleHost("::1"), "::1");
  for (const char* bad : {"10.0.0.0/24", "10.0.0.1-10.0.0.9", "10.0.0.*", "0.0.0.0", "::", "any"}) {
    EXPECT_FALSE(auth::normalizeSingleHost(bad, &err)) << bad;
    EXPECT_EQ(err, "single_host_only") << bad;
  }
  EXPECT_FALSE(auth::normalizeSingleHost("10.0.0.256", &err));
  EXPECT_EQ(err, "bad_request");
}

TEST_F(PasswordTest, RecentPasswordsCannotBeReused) {
  const std::string b = "Bv8@nWq3$x", c = "Cz5%pLm7&y";
  EXPECT_EQ(auth_.passwordViolations("u-kim", "kim", kPw), Violations{"reuse"});
  ASSERT_TRUE(auth_.changePassword("u-kim", kPw, b));
  EXPECT_EQ(auth_.changePassword("u-kim", b, kPw).details["violations"], nlohmann::json({"reuse"}));
  auto weak = auth_.changePassword("u-kim", b, "password1!");
  EXPECT_EQ(weak.error, "weak_password");
  EXPECT_EQ(weak.details["violations"], nlohmann::json({"upper"}));
  ASSERT_TRUE(auth_.changePassword("u-kim", b, c));
  EXPECT_EQ(auth_.passwordViolations("u-kim", "kim", kPw), Violations{"reuse"});  // 최근 3개 안
  ASSERT_TRUE(auth_.changePassword("u-kim", c, "Dk2^rTs9*w"));
  EXPECT_EQ(auth_.passwordViolations("u-kim", "kim", kPw), Violations{});  // 3개 밖으로 밀려났다
}

TEST_F(PasswordTest, FailedPasswordChangesShareLoginLockout) {
  auto s = auth_.login({"kim", kPw, "10.0.0.2", false});
  ASSERT_TRUE(s);
  for (int i = 1; i <= 4; ++i) {
    auto r = auth_.changePassword("u-kim", "wrong", "Bv8@nWq3$x");
    EXPECT_EQ(r.error, "invalid_credentials");
    EXPECT_EQ(r.details["remaining"], 5 - i);
  }
  auto locked = auth_.changePassword("u-kim", "wrong", "Bv8@nWq3$x");
  EXPECT_EQ(locked.error, "account_locked");
  EXPECT_GT(locked.details["locked_until_us"].get<int64_t>(), 0);
  EXPECT_FALSE(auth_.validate(s.token));  // 잠기면 그 계정의 세션을 끊는다
  EXPECT_EQ(auth_.login({"kim", kPw, "10.0.0.2", false}).error, "account_locked");
}

TEST_F(PasswordTest, WrongLoginsCountDownThenLock) {
  for (int remaining = 4; remaining >= 1; --remaining) {
    auto r = auth_.login({"kim", "wrong", "127.0.0.1", false});
    EXPECT_EQ(r.error, "invalid_credentials");
    EXPECT_EQ(r.details["remaining"], remaining);
  }
  EXPECT_EQ(auth_.login({"kim", "wrong", "127.0.0.1", false}).error, "account_locked");
  EXPECT_EQ(auth_.login({"kim", "wrong", "127.0.0.1", false}).error, "account_locked");
  // 없는 계정도 같은 모양으로 센다(계정 존재를 드러내지 않게).
  EXPECT_EQ(auth_.login({"nobody", "x", "127.0.0.1", false}).details["remaining"], 4);
}

TEST_F(PasswordTest, EleventhLoginFromOneIpIsRateLimited) {
  for (int i = 0; i < 10; ++i) EXPECT_NE(auth_.login({"kim", "wrong", "10.0.0.9", false}).error, "rate_limited") << i;
  auto r = auth_.login({"kim", kPw, "10.0.0.9", false});
  EXPECT_EQ(r.error, "rate_limited");
  EXPECT_GE(r.details["retry_after_s"].get<int>(), 1);
  EXPECT_NE(auth_.login({"nobody", "x", "10.0.0.10", false}).error, "rate_limited");  // IP 마다 따로
}

TEST(LoginTiming, UnknownAccountTakesAboutAsLongAsWrongPassword) {
  ASSERT_EQ(kc_init(), KC_OK);
  nvr::test::TempDir dir;
  auto db = db::Database::open(dir.path() / "nvr.db");
  auth::AuthOptions opts;
  opts.password_iterations = 60000;  // 해시가 응답 시간을 차지하게
  auth::AuthService auth(*db, opts);
  dto::User u;
  u.id = "u-kim";
  u.username = "kim";
  db::UserRepo(*db).put(u, std::nullopt);
  auth.setPassword(u.id, kPw, false);
  auth.login({"nobody", "x", "127.0.0.1", false});  // 더미 해시를 미리 만든다
  auto time = [&](const char* user) {
    const auto t0 = std::chrono::steady_clock::now();
    auth.login({user, "wrong", "127.0.0.1", false});
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  };
  // 번갈아 재고 각자 가장 빠른 값을 견준다 — 다른 작업이 CPU 를 잠깐 차지해도 한쪽에만 몰리지 않게.
  double known = 1e9, unknown = 1e9;
  for (int i = 0; i < 6; ++i) {
    known = std::min(known, time("kim"));
    unknown = std::min(unknown, time("nobody"));
  }
  // 넉넉한 비율 상한 — 다른 작업과 함께 도는 PC 에서도 흔들리지 않게(수치 단언은 하지 않는다).
  EXPECT_LT(unknown / known, 3.0);
  EXPECT_LT(known / unknown, 3.0);
}

}  // namespace
