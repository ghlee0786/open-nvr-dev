#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include "auth/auth.h"
#include "db/repos.h"
#include "nvrcore/time.h"
#include "support/test_support.h"

using namespace nvr::server;
namespace dto = nvr::dto;

namespace {

constexpr const char* kGoodPw = "Passw0rd!x";

class AuthTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    addUser("u-kim", "kim", {"role-operator"});
  }

  void addUser(const std::string& id, const std::string& name, std::vector<std::string> roles,
               bool enabled = true) {
    dto::User u;
    u.id = id;
    u.username = name;
    u.roles = std::move(roles);
    u.enabled = enabled;
    db::UserRepo(*db_).put(u, auth_.hashPassword(kGoodPw));
  }

  std::optional<std::pair<std::string, auth::Principal>> login(const std::string& user, const std::string& pw,
                                                               std::string* err = nullptr,
                                                               const std::string& ip = "127.0.0.1") {
    std::string e;
    auto r = auth_.login(user, pw, ip, &e);
    if (err) *err = e;
    return r;
  }

  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_ = db::Database::open(dir_.path() / "nvr.db");
  auth::AuthService auth_{*db_, auth::AuthOptions{1000}};
};

TEST_F(AuthTest, HashFormatAndVerify) {
  auto h = auth_.hashPassword("비밀Passw0rd!");
  EXPECT_EQ(h.rfind("pbkdf2-sha256$1000$", 0), 0u);
  EXPECT_TRUE(auth_.verifyPassword("비밀Passw0rd!", h));
  EXPECT_FALSE(auth_.verifyPassword("비밀Passw0rd?", h));
  EXPECT_NE(auth_.hashPassword("x"), auth_.hashPassword("x"));  // salt
  EXPECT_FALSE(auth_.verifyPassword("x", "garbage"));
  EXPECT_FALSE(auth_.verifyPassword("x", ""));
}

TEST_F(AuthTest, LoginStoresOnlyTokenHash) {
  auto r = login("kim", kGoodPw);
  ASSERT_TRUE(r);
  const auto& [token, p] = *r;
  EXPECT_EQ(token.size(), 64u);
  EXPECT_EQ(token.find_first_not_of("0123456789abcdef"), std::string::npos);
  EXPECT_EQ(p.user_id, "u-kim");
  EXPECT_EQ(p.token_hash, auth::AuthService::tokenHash(token));
  ASSERT_EQ(p.profiles.size(), 1u);
  EXPECT_EQ(p.profiles[0].id, "role-operator");
  auto rows = db_->query("SELECT token_hash FROM sessions");
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0]["token_hash"], p.token_hash);
  EXPECT_NE(rows[0]["token_hash"], token);

  auto v = auth_.validate(token);
  ASSERT_TRUE(v);
  EXPECT_EQ(v->username, "kim");
  EXPECT_FALSE(auth_.validate(std::string(64, '0')));
  auth_.logout(token);
  EXPECT_FALSE(auth_.validate(token));
}

TEST_F(AuthTest, WrongPasswordAndUnknownUser) {
  std::string err;
  EXPECT_FALSE(login("kim", "wrong", &err));
  EXPECT_EQ(err, "invalid_credentials");
  EXPECT_FALSE(login("nobody", kGoodPw, &err));
  EXPECT_EQ(err, "invalid_credentials");
}

TEST_F(AuthTest, FiveFailuresLockForTenMinutes) {
  std::string err;
  for (int i = 0; i < 4; ++i) {
    EXPECT_FALSE(login("kim", "wrong", &err));
    EXPECT_EQ(err, "invalid_credentials");
  }
  EXPECT_FALSE(login("kim", "wrong", &err));
  EXPECT_EQ(err, "account_locked");
  EXPECT_FALSE(login("kim", kGoodPw, &err));  // 맞는 비밀번호도 거절
  EXPECT_EQ(err, "account_locked");
  auto until = db_->query("SELECT locked_until_us FROM user_lockout WHERE user_id='u-kim'")[0]["locked_until_us"];
  int64_t remain = until.get<int64_t>() - nvr::nowUs();
  EXPECT_GT(remain, int64_t{9} * 60 * 1000000);
  EXPECT_LE(remain, int64_t{10} * 60 * 1000000);

  // 10분이 지나면 풀린다.
  db_->exec("UPDATE user_lockout SET locked_until_us=? WHERE user_id='u-kim'", {nvr::nowUs() - 1});
  EXPECT_TRUE(login("kim", kGoodPw, &err));
  EXPECT_TRUE(db_->query("SELECT * FROM user_lockout").empty());
}

TEST_F(AuthTest, SuccessResetsFailureCount) {
  for (int i = 0; i < 4; ++i) EXPECT_FALSE(login("kim", "wrong"));
  EXPECT_TRUE(login("kim", kGoodPw));
  std::string err;
  for (int i = 0; i < 4; ++i) EXPECT_FALSE(login("kim", "wrong", &err));
  EXPECT_EQ(err, "invalid_credentials");
}

TEST_F(AuthTest, AbsoluteTimeoutEndsSession) {
  auto a = login("kim", kGoodPw);
  ASSERT_TRUE(a);
  db_->exec("UPDATE sessions SET absolute_until_us=? WHERE token_hash=?", {nvr::nowUs() - 1, a->second.token_hash});
  EXPECT_FALSE(auth_.validate(a->first));
  EXPECT_TRUE(db_->query("SELECT * FROM sessions WHERE token_hash=?", {a->second.token_hash}).empty());
}

TEST_F(AuthTest, SessionLimitAndAllowedIps) {
  dto::RoleProfile r;
  r.id = "r-limited";
  r.name = "제한";
  r.session_limit = 1;
  r.allowed_ips = {"10.0.0.0/8", "192.168.1.5"};
  db::RoleRepo(*db_).put(r);
  addUser("u-lee", "lee", {"r-limited"});

  std::string err;
  EXPECT_FALSE(login("lee", kGoodPw, &err, "127.0.0.1"));
  EXPECT_EQ(err, "ip_not_allowed");
  EXPECT_TRUE(login("lee", kGoodPw, &err, "192.168.1.5"));
  EXPECT_FALSE(login("lee", kGoodPw, &err, "10.1.2.3"));
  EXPECT_EQ(err, "session_exists");

  // 결합은 엄격한 쪽 — 제한 없는 프로파일이 함께 있어도 IP 목록 · 세션 수 제한은 그대로다.
  addUser("u-park", "park", {"r-limited", "role-monitor"});
  EXPECT_FALSE(login("park", kGoodPw, &err, "127.0.0.1"));
  EXPECT_EQ(err, "ip_not_allowed");
  EXPECT_TRUE(login("park", kGoodPw, &err, "10.9.9.9"));
  EXPECT_FALSE(login("park", kGoodPw, &err, "10.9.9.9"));
  EXPECT_EQ(err, "session_exists");
}

TEST_F(AuthTest, DisabledUserCannotLoginAndLosesSessions) {
  auto r = login("kim", kGoodPw);
  ASSERT_TRUE(r);
  auto u = *db::UserRepo(*db_).get("u-kim");
  u.enabled = false;
  db::UserRepo(*db_).put(u, std::nullopt);
  EXPECT_FALSE(auth_.validate(r->first));
  std::string err;
  EXPECT_FALSE(login("kim", kGoodPw, &err));
  EXPECT_EQ(err, "account_disabled");
}

TEST_F(AuthTest, ChangePassword) {
  std::string err;
  EXPECT_FALSE(auth_.changePassword("u-kim", "wrong", "NewPassw0rd!", &err));
  EXPECT_EQ(err, "invalid_credentials");
  EXPECT_FALSE(auth_.changePassword("u-kim", kGoodPw, "short", &err));
  EXPECT_EQ(err, "weak_password");
  EXPECT_TRUE(auth_.changePassword("u-kim", kGoodPw, "NewPassw0rd!", &err));
  EXPECT_FALSE(login("kim", kGoodPw));
  EXPECT_TRUE(login("kim", "NewPassw0rd!"));
}

TEST_F(AuthTest, BootstrapAdminOnlyWhenNoUsers) {
  auth_.bootstrapAdmin("Adm1n!pass");
  EXPECT_FALSE(db::UserRepo(*db_).findByUsername("admin"));  // 이미 kim 이 있다

  nvr::test::TempDir dir;
  auto db = db::Database::open(dir.path() / "nvr.db");
  auth::AuthService auth(*db, auth::AuthOptions{1000});
  auth.bootstrapAdmin("Adm1n!pass");
  auto admin = db::UserRepo(*db).findByUsername("admin");
  ASSERT_TRUE(admin);
  EXPECT_EQ(admin->roles, std::vector<std::string>{"role-sysadmin"});
  auto r = auth.login("admin", "Adm1n!pass", "127.0.0.1", nullptr);
  ASSERT_TRUE(r);
  std::vector<std::string> sysadmin;  // 직무 분리 — 감사 조회만 뺀 전부
  for (const auto& g : nvr::perm::kGlobalAll)
    if (g != "audit.view") sysadmin.push_back(g);
  EXPECT_EQ(r->second.global, sysadmin);
  EXPECT_NO_THROW(auth.bootstrapAdmin("weak"));  // users 가 있으면 보지 않는다
  auth.bootstrapAdmin("Other1!pass");
  EXPECT_TRUE(auth.login("admin", "Adm1n!pass", "127.0.0.1", nullptr));
}

TEST_F(AuthTest, AuditChainDetectsTampering) {
  std::vector<uint8_t> key(32, 0x5a);
  auth::AuditLog audit(*db_, key);
  EXPECT_TRUE(audit.verifyChain());
  audit.write("u-kim", "kim", "auth.login", "", "", "127.0.0.1");
  audit.write("u-kim", "kim", "camera.update", "cam-1", "{\"name\":\"x\"}", "127.0.0.1");
  audit.write("u-kim", "kim", "auth.logout", "", "", "127.0.0.1");
  EXPECT_TRUE(audit.verifyChain());
  auto rows = audit.list(0, 0, "kim", "", 10);
  ASSERT_EQ(rows.size(), 3u);
  EXPECT_EQ(rows[0]["action"], "auth.logout");
  EXPECT_EQ(rows[0]["chain"].get<std::string>().size(), 64u);
  EXPECT_EQ(audit.list(0, 0, "", "camera.update", 10).size(), 1u);

  // 다른 키로는 맞지 않는다.
  EXPECT_FALSE(auth::AuditLog(*db_, std::vector<uint8_t>(32, 0x11)).verifyChain());

  db_->exec("UPDATE audit SET detail='{}' WHERE action='camera.update'");
  EXPECT_FALSE(audit.verifyChain());
}

TEST_F(AuthTest, AuditChainDetectsDeletedRow) {
  auth::AuditLog audit(*db_, std::vector<uint8_t>(32, 1));
  for (int i = 0; i < 3; ++i) audit.write("u", "kim", "a" + std::to_string(i), "", "", "");
  EXPECT_TRUE(audit.verifyChain());
  db_->exec("DELETE FROM audit WHERE action='a1'");
  EXPECT_FALSE(audit.verifyChain());
}

}  // namespace
