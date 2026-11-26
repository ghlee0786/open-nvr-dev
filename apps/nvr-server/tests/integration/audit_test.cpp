// 감사 라우트를 실제 서버로 본다: 감사 조회 권한이 없는 시스템관리자의 403 이 access.denied 로 남고,
// 감사 조회 자체가 audit.view 로 남으며, 검증 · 내보내기가 답한다.
#include <gtest/gtest.h>

#include "nvrcore/dto.h"
#include "server_env.h"

using namespace itest;

namespace {

constexpr const char* kUserPw = "Us3r!passw0rd";

class AuditApi : public ::testing::Test {
 protected:
  void SetUp() override {
    srv_ = std::make_unique<ServerProcess>(tmp_.path() / "srv");
    ASSERT_NO_THROW(srv_->start());
    admin_ = srv_->login(kAdminUser, kAdminPw);
    ASSERT_FALSE(admin_.empty()) << srv_->output();
  }

  std::string userWithRoles(const std::string& name, const std::vector<std::string>& roles) {
    auto r = http(srv_->apiPort(), "POST", "/api/v1/users", admin_,
                  {{"username", name}, {"password", kUserPw}, {"roles", roles}});
    EXPECT_EQ(r.status, 201) << r.body.dump();
    return srv_->login(name, kUserPw);
  }

  // 감사 행(최근 것부터)에서 action · username 이 맞는 것
  std::vector<json> rows(const std::string& token, const std::string& action, const std::string& username) {
    auto r = http(srv_->apiPort(), "GET", "/api/v1/audit?action=" + action, token);
    EXPECT_EQ(r.status, 200) << r.body.dump();
    std::vector<json> out;
    if (!r.body.is_array()) return out;
    for (const auto& row : r.body)
      if (row.value("username", "") == username) out.push_back(row);
    return out;
  }

  nvr::test::TempDir tmp_;
  std::unique_ptr<ServerProcess> srv_;
  std::string admin_;
};

}  // namespace

TEST_F(AuditApi, SysadminForbiddenIsRecordedAsAccessDenied) {
  // 직무 분리된 시스템관리자 — 감사 조회만 뺀 전역 권한 전부
  std::vector<std::string> global;
  for (const auto& g : nvr::perm::kGlobalAll)
    if (g != "audit.view") global.push_back(g);
  auto role = http(srv_->apiPort(), "POST", "/api/v1/roles", admin_,
                   {{"id", "role-sys-noaudit"}, {"name", "시스템관리자(감사 제외)"}, {"global", global}});
  ASSERT_EQ(role.status, 201) << role.body.dump();
  const auto sysadmin = userWithRoles("sys1", {"role-sys-noaudit"});
  const auto auditor = userWithRoles("auditor1", {"role-auditor"});
  ASSERT_FALSE(sysadmin.empty());
  ASSERT_FALSE(auditor.empty());

  auto denied = http(srv_->apiPort(), "GET", "/api/v1/audit", sysadmin);
  EXPECT_EQ(denied.status, 403);
  EXPECT_EQ(denied.code(), "forbidden");
  // 60초 안의 같은 거부는 한 행으로 묶인다.
  EXPECT_EQ(http(srv_->apiPort(), "GET", "/api/v1/audit", sysadmin).status, 403);

  auto got = rows(auditor, "access.denied", "sys1");
  ASSERT_EQ(got.size(), 1u);
  EXPECT_EQ(got[0]["target"], "GET /api/v1/audit");
}

TEST_F(AuditApi, ViewingTheAuditIsItselfAudited) {
  const auto auditor = userWithRoles("auditor2", {"role-auditor"});
  ASSERT_FALSE(auditor.empty());
  ASSERT_EQ(http(srv_->apiPort(), "GET", "/api/v1/audit?category=auth&result=ok", auditor).status, 200);
  auto got = rows(auditor, "audit.view", "auditor2");
  ASSERT_GE(got.size(), 1u);
  // 마지막 조회(이번 rows 호출)보다 앞의 조회 — 준 조건이 대상에 남는다.
  bool found = false;
  for (const auto& r : got) found = found || r.value("target", "").find("\"category\":\"auth\"") != std::string::npos;
  EXPECT_TRUE(found);

  auto v = http(srv_->apiPort(), "POST", "/api/v1/audit/verify", auditor, json::object());
  ASSERT_EQ(v.status, 200) << v.body.dump();
  EXPECT_TRUE(v.body["ok"]);
  EXPECT_FALSE(v.body["empty"]);
  EXPECT_GT(v.body["rows"].get<int64_t>(), 0);
  EXPECT_FALSE(rows(auditor, "audit.verify", "auditor2").empty());

  auto exp = http(srv_->apiPort(), "GET", "/api/v1/audit/export", auditor);
  EXPECT_EQ(exp.status, 200);
  EXPECT_FALSE(rows(auditor, "audit.export", "auditor2").empty());

  // 감사 조회 권한이 없으면 검증 · 내보내기도 403
  EXPECT_EQ(http(srv_->apiPort(), "POST", "/api/v1/audit/verify", userWithRoles("mon1", {"role-monitor"}),
                 json::object())
                .status,
            403);
}
