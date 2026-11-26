// 로컬 관리 명령의 감사(U-015 ⓐ2 · PRD R8.11): 서버가 도는 중 같은 데이터 폴더에서 다른 프로세스로 돈 로컬 명령의
// 감사 행이 서버와 같은 audit.db · 같은 체인에 곧바로 들어간다 — 서버를 다시 띄우지 않아도 GET /audit 에 보이고 verify ok.
#include <gtest/gtest.h>

#include <fstream>
#include <map>
#include <sstream>

#include "server_env.h"

using namespace itest;

namespace {

constexpr const char* kAuditorPw = "Aud1t!passw0rd";

}  // namespace

TEST(LocalCommandAudit, LocalCommandWhileServerRunsLandsInSameChain) {
  nvr::test::TempDir tmp;
  ServerProcess srv(tmp.path() / "srv");
  ASSERT_NO_THROW(srv.start());
  const std::string admin = srv.login(kAdminUser, kAdminPw);
  ASSERT_FALSE(admin.empty()) << srv.output();
  ASSERT_EQ(http(srv.apiPort(), "POST", "/api/v1/users", admin,
                 {{"username", "auditor-local"}, {"password", kAuditorPw}, {"roles", {"role-auditor"}}})
                .status,
            201);
  const std::string auditor = srv.login("auditor-local", kAuditorPw);
  ASSERT_FALSE(auditor.empty()) << srv.output();

  // 서버가 도는 중 — 로컬 콘솔에서 관리 IP 복구(로컬 관리자 확인은 시험에서만 통과)
  nvr::test::Process p(fs::path(NVR_SERVER_EXE),
                       {"--config", nvr::test::utf8Path(tmp.path() / "srv" / "nvr-server.json"), "admin", "mgmt-ip", "add",
                        "10.20.30.40", "--label", "복구 단말"},  // 한글 인자 — Windows 명령줄에서도 UTF-8 로 받는다(spare 15)
                       tmp.path() / "mgmt-ip.out", {{"NVR_TEST_ASSUME_LOCAL_ADMIN", "1"}});
  const auto rc = p.wait(120000);
  ASSERT_TRUE(rc.has_value());
  std::stringstream out;
  out << std::ifstream(tmp.path() / "mgmt-ip.out").rdbuf();
  ASSERT_EQ(*rc, 0) << "명령 출력: " << out.str();

  auto rows = http(srv.apiPort(), "GET", "/api/v1/audit?action=mgmt_ip.recover", auditor);
  ASSERT_EQ(rows.status, 200) << rows.body.dump();
  ASSERT_EQ(rows.body.size(), 1u) << rows.body.dump(1);  // nvr.db 옛 표로 가면 서버가 다시 뜰 때까지 안 보인다
  EXPECT_EQ(rows.body[0]["result"], "ok");
  EXPECT_EQ(rows.body[0]["target"], "10.20.30.40");
  EXPECT_EQ(rows.body[0]["detail"]["local"], true);
  EXPECT_GT(rows.body[0]["seq"].get<int64_t>(), 0);
  // 한글 라벨이 깨지지 않고 그대로 저장됐다
  auto terms = http(srv.apiPort(), "GET", "/api/v1/system/mgmt-terminals", admin);
  ASSERT_EQ(terms.status, 200) << terms.body.dump();
  std::string label;
  for (const auto& t : terms.body)
    if (t.value("ip", "") == "10.20.30.40") label = t.value("label", "");
  EXPECT_EQ(label, "복구 단말") << terms.body.dump();

  // 명령 뒤에 서버가 쓴 행이 그 뒤에 이어진다 — 한 체인
  ASSERT_EQ(http(srv.apiPort(), "POST", "/api/v1/users", admin,
                 {{"username", "after-local"}, {"password", kAuditorPw}, {"roles", {"role-monitor"}}})
                .status,
            201);
  auto verify = http(srv.apiPort(), "POST", "/api/v1/audit/verify", auditor, json::object());
  ASSERT_EQ(verify.status, 200);
  EXPECT_EQ(verify.body["ok"], true) << verify.body.dump();
}
