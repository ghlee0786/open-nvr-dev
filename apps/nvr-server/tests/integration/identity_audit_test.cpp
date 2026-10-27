// 실제 서버로 보는 V4 · V5 · V8 의 서버 조립 부분: nvr-server --version 출력, audit.start(비정상 종료 뒤 previous:"abnormal"),
// 시동 자체시험(system.selftest) · 볼륨 연결(storage.volume_attach) 감사, 로그인 뒤 /system/version 의 해시.
#include <gtest/gtest.h>

#include <fstream>
#include <iterator>

#include "server_env.h"

using namespace itest;

namespace {

constexpr const char* kUserPw = "Us3r!passw0rd";

std::string readFile(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

}  // namespace

TEST(ServerIdentity, VersionCommandPrintsHashesAndOpenSsl) {
  nvr::test::TempDir tmp;
  nvr::test::Process p(fs::path(NVR_SERVER_EXE), {"--version"}, tmp.path() / "version.out");
  ASSERT_EQ(p.wait(60000), 0) << readFile(tmp.path() / "version.out");
  const std::string out = readFile(tmp.path() / "version.out");
  const json j = json::parse(out.substr(out.find('{')), nullptr, false);
  ASSERT_TRUE(j.is_object()) << out;
  EXPECT_FALSE(j["version"].get<std::string>().empty());
  ASSERT_GE(j["binaries"].size(), 2u) << out;  // nvr-server · kcrypto
  for (const auto& b : j["binaries"]) EXPECT_EQ(b["sha256"].get<std::string>().size(), 64u) << b.dump();
  EXPECT_FALSE(j["openssl"]["version_text"].get<std::string>().empty());
}

TEST(ServerIdentity, StartAuditSelftestAndAbnormalRestart) {
  nvr::test::TempDir tmp;
  ServerProcess srv(tmp.path() / "srv");
  ASSERT_NO_THROW(srv.start());
  auto admin = srv.login(kAdminUser, kAdminPw);
  ASSERT_FALSE(admin.empty()) << srv.output();
  auto u = http(srv.apiPort(), "POST", "/api/v1/users", admin,
                {{"username", "auditor1"}, {"password", kUserPw}, {"roles", {"role-auditor"}}});
  ASSERT_EQ(u.status, 201) << u.body.dump();
  auto auditor = srv.login("auditor1", kUserPw);
  ASSERT_FALSE(auditor.empty());

  auto ver = http(srv.apiPort(), "GET", "/api/v1/system/version", auditor);
  ASSERT_EQ(ver.status, 200);
  EXPECT_EQ(ver.body["binaries"][0]["sha256"].get<std::string>().size(), 64u) << ver.body.dump();
  EXPECT_TRUE(ver.body.contains("openssl"));
  EXPECT_EQ(http(srv.apiPort(), "GET", "/api/v1/system/version").body.size(), 2u);

  auto rows = [&](const std::string& query) {
    auto r = http(srv.apiPort(), "GET", "/api/v1/audit?" + query, auditor);
    EXPECT_EQ(r.status, 200) << r.body.dump();
    return r.body;
  };
  auto starts = rows("action=audit.start");
  ASSERT_EQ(starts.size(), 1u);
  const auto detail = json::parse(starts[0]["detail"].get<std::string>());  // 옛 nvr.db 표 — {result, reason, detail}
  EXPECT_EQ(detail["detail"]["previous"], "normal");
  EXPECT_TRUE(detail["detail"]["config"].contains("time"));
  EXPECT_EQ(rows("action=system.selftest").size(), 1u);  // 시동 자체시험 — 모두 통과면 한 행
  EXPECT_GE(rows("action=storage.volume_attach").size(), 1u);

  auto st = http(srv.apiPort(), "POST", "/api/v1/system/selftest", auditor);
  ASSERT_EQ(st.status, 200) << st.body.dump();
  EXPECT_TRUE(st.body["ok"].get<bool>()) << st.body.dump();
  std::vector<std::string> names;
  for (const auto& i : st.body["items"]) names.push_back(i["name"]);
  EXPECT_EQ(names, (std::vector<std::string>{"kcrypto", "auth", "audit", "netfilter", "record", "media", "integrity", "tls"}));

  srv.kill();  // 정상 종료 표지가 남는다
  ASSERT_NO_THROW(srv.start());
  auditor = srv.login("auditor1", kUserPw);
  ASSERT_FALSE(auditor.empty());
  starts = rows("action=audit.start");
  ASSERT_EQ(starts.size(), 2u);
  EXPECT_EQ(json::parse(starts[0]["detail"].get<std::string>())["detail"]["previous"], "abnormal");
}
