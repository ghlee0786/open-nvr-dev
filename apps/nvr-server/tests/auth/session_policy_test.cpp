// 세션 정책(유휴 잠금 · 관리 세션 종료 · 동시 세션 · 관리 단말 IP · 권한 회수 알림) — 가짜 시계로 본다.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <atomic>
#include <tuple>

#include "auth/auth.h"
#include "db/repos.h"
#include "support/test_support.h"

using namespace nvr::server;
namespace dto = nvr::dto;

namespace {

constexpr const char* kPw = "Tq7!mZr4#k";
constexpr int64_t kMin = int64_t{60} * 1000000;

class SessionPolicyTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    auth::AuthOptions opts;
    opts.password_iterations = 1000;
    opts.background = false;
    opts.now_us = [this] { return clock_.load(); };
    auth_ = std::make_unique<auth::AuthService>(*db_, opts);
    auth_->bootstrapAdmin(kPw);
    addUser("u-kim", "kim", {"role-operator"});
    addUser("u-aud", "aud", {"role-auditor"});
    sub_ = auth_->subscribeSessionState([this](const std::string& sid, const std::string&, auth::SessionState s) {
      std::lock_guard lk(mu_);
      events_.emplace_back(sid, s);
    });
  }

  void addUser(const std::string& id, const std::string& name, std::vector<std::string> roles) {
    dto::User u;
    u.id = id;
    u.username = name;
    u.roles = std::move(roles);
    db::UserRepo(*db_).put(u, std::nullopt);
    auth_->setPassword(id, kPw, false);
  }

  auth::LoginResult login(const std::string& user, const std::string& ip = "127.0.0.1", bool force = false) {
    return auth_->login({user, kPw, ip, force});
  }

  std::vector<std::pair<std::string, auth::SessionState>> events() {
    std::lock_guard lk(mu_);
    return events_;
  }

  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_ = db::Database::open(dir_.path() / "nvr.db");
  std::atomic<int64_t> clock_{int64_t{1'800'000'000} * 1000000};
  std::unique_ptr<auth::AuthService> auth_;
  int sub_ = 0;
  std::mutex mu_;
  std::vector<std::pair<std::string, auth::SessionState>> events_;
};

TEST_F(SessionPolicyTest, IdleLockCountsOnlyHumanActivity) {
  auto s = login("kim");
  ASSERT_TRUE(s) << s.error;
  EXPECT_EQ(s.principal.session_kind, "work");
  clock_ += 9 * kMin;
  ASSERT_FALSE(auth_->validate(s.token, auth::Touch::Activity)->locked);  // 사람 입력 — 유휴를 다시 센다
  clock_ += 9 * kMin;
  ASSERT_FALSE(auth_->validate(s.token)->locked);  // 폴링 · SSE · Media(Touch::None)는 유휴를 늘리지 않는다
  clock_ += 2 * kMin;
  auto p = auth_->validate(s.token);
  ASSERT_TRUE(p);
  EXPECT_TRUE(p->locked);
  EXPECT_EQ(p->lock_mode, "screen");
  ASSERT_EQ(events().size(), 1u);
  EXPECT_EQ(events()[0], std::make_pair(s.principal.session_id, auth::SessionState::locked));

  // 잠긴 채 활동 신호는 풀지 못한다. 잠금 해제 실패는 로그인 실패와 같이 센다.
  EXPECT_TRUE(auth_->validate(s.token, auth::Touch::Activity)->locked);
  auto bad = auth_->unlock(s.token, "wrong");
  EXPECT_EQ(bad.error, "invalid_credentials");
  EXPECT_EQ(bad.details["remaining"], 4);
  ASSERT_TRUE(auth_->unlock(s.token, kPw));
  EXPECT_FALSE(auth_->validate(s.token)->locked);
  EXPECT_EQ(events().back().second, auth::SessionState::active);
  // 업무 세션은 잠긴 채 절대 시간(12시간)까지 남는다.
  auth_->lock(s.token);
  clock_ += 11 * 60 * kMin;
  ASSERT_TRUE(auth_->validate(s.token));
  clock_ += 61 * kMin;
  EXPECT_FALSE(auth_->validate(s.token));
}

TEST_F(SessionPolicyTest, ManagementSessionEndsAfterLockedForAnotherIdlePeriod) {
  auto s = login("admin");
  ASSERT_TRUE(s) << s.error;
  EXPECT_EQ(s.principal.session_kind, "mgmt");
  clock_ += 10 * kMin + 1;
  auth_->sweep();  // 요청이 없어도 서버가 잠근다
  ASSERT_FALSE(events().empty());
  EXPECT_EQ(events().back().second, auth::SessionState::locked);
  clock_ += 10 * kMin;
  auth_->sweep();
  EXPECT_EQ(events().back().second, auth::SessionState::ended);
  EXPECT_FALSE(auth_->validate(s.token));
}

TEST_F(SessionPolicyTest, PolicyIdleIsAdjustable) {
  auto pol = auth_->policy();
  pol.work_idle_s = 60;
  auth_->setPolicy(pol);
  auto s = login("kim");
  clock_ += kMin + 1;
  EXPECT_TRUE(auth_->validate(s.token)->locked);
  EXPECT_THROW(auth::policyFrom({{"mgmt_idle_s", 601}}, pol), std::invalid_argument);
  EXPECT_THROW(auth::policyFrom({{"no_such", 1}}, pol), std::invalid_argument);
}

TEST_F(SessionPolicyTest, SecondLoginConflictsUntilForced) {
  auto pol = auth_->policy();
  pol.single_session = true;
  auth_->setPolicy(pol);
  auto first = login("kim", "10.0.0.3");
  ASSERT_TRUE(first);
  clock_ += kMin;
  auto second = login("kim", "10.0.0.4");
  EXPECT_EQ(second.error, "session_exists");
  EXPECT_EQ(second.details["ip"], "10.0.0.3");
  EXPECT_EQ(second.details["since_us"], clock_.load() - kMin);
  auto forced = login("kim", "10.0.0.4", true);
  ASSERT_TRUE(forced) << forced.error;
  EXPECT_EQ(forced.replaced, std::vector<std::string>{first.principal.session_id});
  EXPECT_FALSE(auth_->validate(first.token));
  EXPECT_EQ(events().back(), std::make_pair(first.principal.session_id, auth::SessionState::ended));

  // 같은 관리 프로파일은 다른 계정도 동시에 쓰지 못한다.
  addUser("u-admin2", "admin2", {"role-sysadmin"});
  ASSERT_TRUE(login("admin"));
  EXPECT_EQ(login("admin2").error, "session_exists");
}

TEST_F(SessionPolicyTest, ManagementTerminalsGateManagementAccountsOnly) {
  auth_->setMgmtTerminals({});
  EXPECT_EQ(login("admin").error, "mgmt_ip_not_registered");
  EXPECT_EQ(login("aud").error, "mgmt_ip_not_registered");  // 감사자도 관리 권한이다
  EXPECT_TRUE(login("kim"));                                  // 관제 · 운영은 목록과 무관하다
  // 비밀번호가 틀리면 IP 거부를 드러내지 않는다.
  EXPECT_EQ(auth_->login({"admin", "wrong", "127.0.0.1", false}).error, "invalid_credentials");

  auth_->setMgmtTerminals({{"10.0.0.7", "감사 단말", "readonly"}, {"2001:DB8::5", "관리 단말", "admin"}});
  EXPECT_TRUE(login("aud", "10.0.0.7"));
  EXPECT_EQ(login("admin", "10.0.0.7").error, "mgmt_ip_not_registered");  // readonly 는 감사자만
  EXPECT_TRUE(login("admin", "2001:db8:0::5"));                          // IPv6 는 정규형으로 대조한다

  EXPECT_EQ(auth_->addMgmtTerminal("10.0.0.0/8", "대역"), "single_host_only");
  EXPECT_EQ(auth_->addMgmtTerminal("10.0.0.8", "추가"), "");
  EXPECT_EQ(auth_->removeMgmtTerminal("10.0.0.99"), "not_found");
  EXPECT_EQ(auth_->mgmtTerminals().size(), 3u);
}

TEST_F(SessionPolicyTest, PermEpochAndPrincipalNotifications) {
  std::vector<std::string> got;
  const int id = auth_->subscribePrincipalChanged([&](const std::vector<std::string>& ids) { got = ids; });
  const int64_t e = auth_->permEpoch();
  EXPECT_EQ(auth_->bumpPermEpoch(), e + 1);
  EXPECT_EQ(auth_->permEpoch(), e + 1);
  auth_->notifyPrincipalChanged({"u-kim"});
  EXPECT_EQ(got, std::vector<std::string>{"u-kim"});
  auth_->unsubscribe(id);
  auth_->notifyPrincipalChanged({"u-aud"});
  EXPECT_EQ(got, std::vector<std::string>{"u-kim"});

  // 계정이 잠기면 세션이 끝나고 권한 회수가 알려진다.
  const int id2 = auth_->subscribePrincipalChanged([&](const std::vector<std::string>& ids) { got = ids; });
  auto s = login("kim");
  for (int i = 0; i < 5; ++i) auth_->login({"kim", "wrong", "127.0.0.1", false});
  EXPECT_FALSE(auth_->validate(s.token));
  EXPECT_EQ(got, std::vector<std::string>{"u-kim"});
  EXPECT_GT(auth_->permEpoch(), e + 1);
  auth_->unsubscribe(id2);
}

}  // namespace
