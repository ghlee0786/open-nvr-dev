// 판(설치판 · 개발 판) 분리: 실행 인자 --data-dir · --port-base 로 기본값을 덮어써 뜨고 첫 실행에 자체 서명 인증서를 만든다 ·
// 다른 판의 경로 · 포트 · 서비스 등록 인자는 시작 전에 거부한다.
#include <gtest/gtest.h>

#include <fstream>
#include <sstream>

#include "nvrcore/edition.h"
#include "server_env.h"

using namespace itest;

namespace {

std::string readAll(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

// 데이터 폴더 · 포트를 적지 않은 설정 — 그 값은 판의 기본값이나 실행 인자에서 와야 한다.
fs::path writeConfig(const fs::path& dir, const json& extra = json::object()) {
  json cfg = {{"bind", "127.0.0.1"},
              {"kek_passphrase", "시험 패스프레이즈"},
              {"kek_iterations", 1000},
              {"password_iterations", 1000},
              {"bootstrap_admin_password", kAdminPw}};
  cfg.update(extra);
  fs::create_directories(dir);
  const fs::path f = dir / "nvr-server.json";
  std::ofstream(f, std::ios::binary) << cfg.dump(2);
  return f;
}

// 끝날 때까지 기다린 종료 코드와 출력(표준 출력 · 오류).
std::pair<int, std::string> runToEnd(const fs::path& dir, const std::vector<std::string>& args) {
  const fs::path out = dir / "run.out";
  nvr::test::Process p(fs::path(NVR_SERVER_EXE), args, out);
  const auto rc = p.wait(60000);
  return {rc.value_or(-1), readAll(out)};
}

// 서버가 만든 자체 서명 인증서라 검증 없이 붙는다. 토큰 없는 health 가 401 이면 REST 가 떠 있다.
bool restUp(int port) {
  httplib::SSLClient cli("127.0.0.1", port);
  cli.enable_server_certificate_verification(false);
  cli.set_connection_timeout(2);
  auto r = cli.Get("/api/v1/system/health");
  return r && r->status == 401;
}

}  // namespace

TEST(Edition, DevServerUsesArgumentsAndMakesSelfSignedCertificate) {
  const nvr::Edition& ed = nvr::edition();
  if (!ed.isDev()) GTEST_SKIP() << "개발 판 빌드에서만 --data-dir · --port-base 를 받는다";
  nvr::test::TempDir tmp;
  const fs::path cfg = writeConfig(tmp.path());
  const fs::path data = tmp.path() / "data";

  // --port-base 의 REST · Media · 노드 간 포트가 모두 비어 있어야 하므로, 다른 프로세스와 겹쳐 못 뜨면 다른 대역으로 다시 해 본다.
  for (int attempt = 0; attempt < 3; ++attempt) {
    const int base = nvr::test::allocatePort() - ed.ports().rest + ed.portBase();
    if (ed.rejectPortBase(base)) continue;
    const nvr::EditionPorts ports = ed.portsFromBase(base);
    nvr::test::Process p(fs::path(NVR_SERVER_EXE),
                         {"--config", nvr::test::utf8Path(cfg), "--data-dir", nvr::test::utf8Path(data), "--port-base",
                          std::to_string(base)},
                         tmp.path() / "server.out");
    const bool up = waitUntil([&] { return !p.running() || restUp(ports.rest); }, 60s);
    if (!up || !p.running()) continue;
    // 설치 마법사 없이 첫 실행에 데이터 폴더에 자체 서명 인증서가 생기고, 로그도 --data-dir 아래로 간다.
    EXPECT_TRUE(fs::exists(data / "tls" / "active.pem"));
    EXPECT_TRUE(fs::exists(data / "logs"));
    asio::io_context io;
    asio::ip::tcp::socket media(io);
    asio::error_code ec;
    media.connect({asio::ip::make_address("127.0.0.1"), static_cast<uint16_t>(ports.media)}, ec);
    EXPECT_FALSE(ec) << "Media 포트 " << ports.media << ": " << ec.message();
    return;
  }
  FAIL() << "nvr-server 가 --port-base 대역에서 뜨지 않았다:\n" << readAll(tmp.path() / "server.out");
}

TEST(Edition, DevServerRejectsInstalledNamespace) {
  const nvr::Edition& ed = nvr::edition();
  if (!ed.isDev()) GTEST_SKIP() << "개발 판 빌드 시험";
  const nvr::Edition installed(nvr::EditionKind::Installed);
  nvr::test::TempDir tmp;

  {
    auto [rc, out] = runToEnd(tmp.path(), {"--install-service"});
    EXPECT_EQ(rc, 2) << out;
    EXPECT_NE(out.find("--install-service"), std::string::npos) << out;
  }
  {
    const fs::path cfg = writeConfig(tmp.path() / "a");
    auto [rc, out] = runToEnd(tmp.path() / "a", {"--config", nvr::test::utf8Path(cfg), "--port-base",
                                                 std::to_string(installed.portBase())});
    EXPECT_EQ(rc, 1) << out;
    EXPECT_NE(out.find("설치판 포트"), std::string::npos) << out;
  }
  {
    const fs::path cfg = writeConfig(tmp.path() / "b", {{"data_dir", nvr::test::utf8Path(installed.defaultDataDir())}});
    auto [rc, out] = runToEnd(tmp.path() / "b", {"--config", nvr::test::utf8Path(cfg)});
    EXPECT_EQ(rc, 1) << out;
    EXPECT_NE(out.find("설치판 폴더"), std::string::npos) << out;
  }
  {
    const fs::path cfg = writeConfig(tmp.path() / "c", {{"data_dir", "data"}, {"api_port", installed.ports().rest}});
    auto [rc, out] = runToEnd(tmp.path() / "c", {"--config", nvr::test::utf8Path(cfg)});
    EXPECT_EQ(rc, 1) << out;
    EXPECT_NE(out.find("설치판 포트"), std::string::npos) << out;
  }
  {
    const fs::path cfg = writeConfig(tmp.path() / "d");
    auto [rc, out] = runToEnd(tmp.path() / "d", {"--config", nvr::test::utf8Path(cfg), "--instance", "../up"});
    EXPECT_EQ(rc, 1) << out;
    EXPECT_NE(out.find("인스턴스"), std::string::npos) << out;
  }
}

TEST(Edition, InstalledServerAcceptsOnlyConfig) {
  const nvr::Edition& ed = nvr::edition();
  if (ed.isDev()) GTEST_SKIP() << "설치판 빌드 시험";
  nvr::test::TempDir tmp;
  for (const char* opt : {"--data-dir", "--instance", "--port-base"}) {
    auto [rc, out] = runToEnd(tmp.path(), {opt, "x"});
    EXPECT_EQ(rc, 2) << opt << "\n" << out;
    EXPECT_NE(out.find(opt), std::string::npos) << out;
  }
}
