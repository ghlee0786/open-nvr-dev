// AuthService::validateHash — Media 주기 재검증(PRD R8.8)이 원본 토큰 없이 세션을 다시 본다.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include "auth/auth.h"
#include "db/repos.h"
#include "support/test_support.h"

using namespace nvr::server;
namespace dto = nvr::dto;

namespace {

constexpr const char* kPw = "Passw0rd!x";

class RevalidateTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    dto::User u;
    u.id = "u-kim";
    u.username = "kim";
    u.roles = {"role-operator"};
    db::UserRepo(*db_).put(u, auth_.hashPassword(kPw));
  }

  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_ = db::Database::open(dir_.path() / "nvr.db");
  auth::AuthService auth_{*db_, auth::AuthOptions{1000}};
};

}  // namespace

TEST_F(RevalidateTest, ValidateHashFollowsSessionAndAccountState) {
  std::string err;
  auto r = auth_.login("kim", kPw, "127.0.0.1", &err);
  ASSERT_TRUE(r) << err;
  const std::string h = auth::AuthService::tokenHash(r->first);
  auto p = auth_.validateHash(h);
  ASSERT_TRUE(p);
  EXPECT_EQ(p->user_id, "u-kim");
  EXPECT_EQ(p->session_id, r->second.session_id);
  EXPECT_EQ(p->token_hash, h);
  EXPECT_FALSE(auth_.validateHash(r->first));  // 원본 토큰은 해시가 아니다

  // 계정 비활성 — 세션도 끝난다.
  auto u = db::UserRepo(*db_).get("u-kim");
  ASSERT_TRUE(u);
  u->enabled = false;
  db::UserRepo(*db_).put(*u, std::nullopt);
  EXPECT_FALSE(auth_.validateHash(h));
  u->enabled = true;
  db::UserRepo(*db_).put(*u, std::nullopt);
  EXPECT_FALSE(auth_.validateHash(h));
  EXPECT_FALSE(auth_.validate(r->first));
}
