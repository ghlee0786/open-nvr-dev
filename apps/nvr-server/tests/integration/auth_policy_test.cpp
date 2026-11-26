// 인증 · 세션 정책을 실제 서버 프로세스로 본다: 관리 단말 IP 규칙 · 직무 분리 · 동시 세션 · 강제 변경 가드.
#include <gtest/gtest.h>

#include "server_env.h"

using namespace itest;

namespace {

constexpr const char* kPw = "Tq7!mZr4#k";

TEST(AuthPolicy, TerminalsSeparationSessionsAndForcedChange) {
  nvr::test::TempDir tmp;
  ServerProcess srv(tmp.path() / "srv");
  ASSERT_NO_THROW(srv.start());
  const uint16_t port = srv.apiPort();
  json resp;
  const std::string admin = srv.login(kAdminUser, kAdminPw, &resp);
  ASSERT_FALSE(admin.empty()) << resp.dump() << srv.output();
  EXPECT_EQ(resp["session"]["kind"], "mgmt");

  // 관리 단말: 대역은 400, 요청한 단말 자신의 IP 를 지우면 409
  EXPECT_EQ(http(port, "PUT", "/api/v1/system/mgmt-terminals", admin, json::array({{{"ip", "10.0.0.0/8"}}})).code(),
            "single_host_only");
  EXPECT_EQ(http(port, "PUT", "/api/v1/system/mgmt-terminals", admin, json::array({{{"ip", "10.0.0.5"}}})).code(),
            "self_lockout");

  // 직무 분리: 기본 프로파일 PUT 409 · 시스템관리자의 감사 조회 403 · 감사자는 200
  EXPECT_EQ(http(port, "PUT", "/api/v1/roles/role-operator", admin, {{"name", "x"}}).code(), "builtin");
  EXPECT_EQ(http(port, "GET", "/api/v1/audit", admin).status, 403);
  ASSERT_EQ(http(port, "POST", "/api/v1/users", admin, {{"username", "aud1"}, {"password", kPw}, {"roles", {"role-auditor"}}})
                .status,
            201);
  const std::string auditor = srv.login("aud1", kPw);
  ASSERT_FALSE(auditor.empty());
  auto denied = http(port, "GET", "/api/v1/audit?action=perm.denied", auditor);
  ASSERT_EQ(denied.status, 200);
  ASSERT_EQ(denied.body.size(), 1u) << denied.body.dump();
  EXPECT_NE(denied.body[0].dump().find("builtin"), std::string::npos) << denied.body.dump();

  // 동시 세션: 정책을 켜면 두 번째 로그인 409, force 로 교체
  auto user = http(port, "POST", "/api/v1/users", admin, {{"username", "oper"}, {"password", kPw}, {"roles", {"role-operator"}}});
  ASSERT_EQ(user.status, 201) << user.body.dump();
  ASSERT_EQ(http(port, "PUT", "/api/v1/system/security-policy", admin, {{"single_session", true}}).status, 200);
  const std::string first = srv.login("oper", kPw);
  ASSERT_FALSE(first.empty());
  auto second = http(port, "POST", "/api/v1/auth/login", {}, {{"user", "oper"}, {"password", kPw}});
  EXPECT_EQ(second.status, 409);
  EXPECT_EQ(second.code(), "session_exists");
  auto forced = http(port, "POST", "/api/v1/auth/login", {}, {{"user", "oper"}, {"password", kPw}, {"force", true}});
  ASSERT_EQ(forced.status, 200);
  EXPECT_EQ(http(port, "GET", "/api/v1/me", first).status, 401);

  // 관리자 초기화 뒤에는 비밀번호를 바꾸기 전까지 다른 요청을 403 으로 막는다.
  const std::string id = user.body["id"].get<std::string>();
  ASSERT_EQ(http(port, "POST", "/api/v1/users/" + id + "/password-reset", admin,
                 {{"password", "Bv8@nWq3$x"}, {"reason", "분실"}})
                .status,
            200);
  const std::string reset = srv.login("oper", "Bv8@nWq3$x", &resp);
  ASSERT_FALSE(reset.empty()) << resp.dump();
  EXPECT_TRUE(resp["must_change_password"]);
  EXPECT_EQ(http(port, "GET", "/api/v1/cameras", reset).code(), "password_change_required");
}

}  // namespace
