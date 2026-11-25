// 로그 비밀 스캔(PRD R22.3 '로그' 시험 · 작업 목록 O14): 알려진 비밀(관리자 · 사용자 비밀번호, 틀린 비밀번호 시도,
// 카메라 비밀번호, 비밀번호가 든 RTSP · ONVIF 주소, 패스프레이즈, 발급된 세션 토큰 · 미디어 티켓, 진단 패키지 비밀번호)을
// 심은 시나리오를 실제 서버로 돌린 뒤 서버 로그 폴더 전체와 server.out 을 바이트로 훑어 0건인지 본다.
#include <gtest/gtest.h>

#include <fstream>
#include <sstream>

#include "server_env.h"

using namespace itest;

namespace {

constexpr const char* kUserPw = "Us3r!scan-passw0rd";
constexpr const char* kWrongPw = "Wr0ng!scan-guess-58";
constexpr const char* kCamPw = "C4mS3cret-scan-91";
constexpr const char* kOnvifPw = "0nvifS3cret-scan-27";
constexpr const char* kPackagePw = "Pkg!pass-scan-64";

std::string readAll(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

// path 의 줄 가운데 secret 이 든 것(최대 3줄) — 실패 메시지용
std::string linesWith(const std::string& text, const std::string& secret) {
  std::istringstream in(text);
  std::string line, out;
  for (int n = 0; std::getline(in, line) && n < 3;)
    if (line.find(secret) != std::string::npos) {
      out += line + "\n";
      ++n;
    }
  return out;
}

bool hasLine(const ServerProcess& srv, const std::function<bool(const json&)>& pred) {
  for (const auto& l : srv.logLines())
    if (pred(l)) return true;
  return false;
}

}  // namespace

TEST(LogSecretScan, SeededSecretsNeverReachServerLogs) {
  nvr::test::TempDir tmp;
  const fs::path dir = tmp.path() / "srv";
  ServerProcess srv(dir);
  ASSERT_NO_THROW(srv.start());
  const uint16_t port = srv.apiPort();

  // ---- 로그인 · 사용자: 관리자 로그인, 틀린 비밀번호 시도, 새 사용자 로그인
  const std::string admin = srv.login(kAdminUser, kAdminPw);
  ASSERT_FALSE(admin.empty()) << srv.output();
  EXPECT_TRUE(srv.login(kAdminUser, kWrongPw).empty());
  ASSERT_EQ(http(port, "POST", "/api/v1/users", admin,
                 {{"username", "op-scan"}, {"password", kUserPw}, {"roles", {"role-monitor"}}})
                .status,
            201);
  const std::string user = srv.login("op-scan", kUserPw);
  ASSERT_FALSE(user.empty());

  // ---- 비밀번호가 든 RTSP 주소로 카메라 등록 — 닿지 않는 포트라 수집기가 연결 단계 로그를 되풀이해 남긴다
  // 카드 I(R15): 계정이 든 주소는 400 으로 거절하고 응답에 비밀을 싣지 않는다 — 비밀은 요청으로 서버를 지나간다.
  const std::string port_part = "127.0.0.1:" + std::to_string(nvr::test::allocatePort()) + "/main";
  auto rejected = http(port, "POST", "/api/v1/cameras", admin,
                       {{"name", "스캔 카메라"},
                        {"host", "127.0.0.1"},
                        {"media_profiles", {{{"token", "main"}, {"rtsp_uri", "rtsp://cam:" + std::string(kCamPw) + "@" + port_part}}}}});
  ASSERT_EQ(rejected.status, 400) << rejected.body.dump();
  EXPECT_EQ(rejected.body.dump().find(kCamPw), std::string::npos) << rejected.body.dump();
  const std::string rtsp = "rtsp://" + port_part;
  auto cam = http(port, "POST", "/api/v1/cameras", admin,
                  {{"name", "스캔 카메라"},
                   {"host", "127.0.0.1"},
                   {"username", "cam"},
                   {"password", kCamPw},
                   {"media_profiles", {{{"token", "main"}, {"rtsp_uri", rtsp}}}},
                   {"record_profile", "main"},
                   {"live_profile", "main"}});
  ASSERT_EQ(cam.status, 201) << cam.body.dump();
  const std::string cam_id = cam.body["id"];
  ASSERT_TRUE(waitUntil([&] { return hasLine(srv, [&](const json& l) { return l.value("cam", "") == cam_id && l.contains("stage"); }); },
                        60s))
      << srv.output();

  // ---- 미디어 티켓 발급 · 비밀번호를 건 진단 패키지
  auto ep = http(port, "GET", "/api/v1/cameras/" + cam_id + "/media-endpoint?mode=live", admin);
  ASSERT_EQ(ep.status, 200) << ep.body.dump();
  const std::string ticket = ep.body.value("ticket", "");
  ASSERT_FALSE(ticket.empty());
  EXPECT_EQ(http(port, "POST", "/api/v1/system/diagnostics", admin, {{"reason", "스캔 시험"}, {"password", kPackagePw}})
                .status,
            200);

  // ---- 마지막으로 비밀번호가 든 ONVIF 주소의 카메라 — 조사(onvif.probe) 줄이 파일에 보이면 그 앞의 줄도 모두 쓰인 것이다
  const std::string onvif_part = "127.0.0.1:" + std::to_string(nvr::test::allocatePort()) + "/onvif/device_service";
  auto rejected2 = http(port, "POST", "/api/v1/cameras", admin,
                        {{"name", "스캔 ONVIF 카메라"},
                         {"host", "127.0.0.1"},
                         {"onvif_url", "http://onvif:" + std::string(kOnvifPw) + "@" + onvif_part}});
  ASSERT_EQ(rejected2.status, 400) << rejected2.body.dump();
  EXPECT_EQ(rejected2.body.dump().find(kOnvifPw), std::string::npos) << rejected2.body.dump();
  const std::string onvif = "http://" + onvif_part;
  auto cam2 = http(port, "POST", "/api/v1/cameras", admin,
                   {{"name", "스캔 ONVIF 카메라"},
                    {"host", "127.0.0.1"},
                    {"onvif_url", onvif},
                    {"username", "onvif"},
                    {"password", kOnvifPw}});
  ASSERT_EQ(cam2.status, 201) << cam2.body.dump();
  const std::string cam2_id = cam2.body["id"];
  ASSERT_TRUE(waitUntil(
      [&] {
        return hasLine(srv, [&](const json& l) {
          return l.value("event", "") == "onvif.probe" && l.value("camera_id", "") == cam2_id;
        });
      },
      60s))
      << srv.output();

  // ---- 스캔: 로그 폴더 전체(회전 파일 포함) + server.out
  std::vector<fs::path> files;
  for (const auto& e : fs::recursive_directory_iterator(srv.dataDir() / "logs"))
    if (e.is_regular_file()) files.push_back(e.path());
  files.push_back(dir / "server.out");
  ASSERT_GE(files.size(), 2u);

  const std::vector<std::string> secrets = {kAdminPw, kUserPw, kWrongPw, kCamPw,  kOnvifPw,
                                            kTestPassphrase, admin, user, ticket, kPackagePw};
  size_t scanned = 0;
  for (const auto& f : files) {
    const std::string text = readAll(f);
    scanned += text.size();
    for (const auto& s : secrets)
      EXPECT_EQ(text.find(s), std::string::npos)
          << nvr::test::utf8Path(f) << " 에 비밀이 있다:\n" << linesWith(text, s);
  }
  EXPECT_GT(scanned, 0u);
}
