// nvr-server 의 판 분리(PRD R22.14): 개발 판은 --data-dir · --port-base 로 기본값을 덮어써 뜨고 첫 실행에 자체 서명 인증서를
// 만든다. 다른 판의 경로 · 포트 · 서비스 등록 인자는 시작 전에 거부한다(설치판은 --config 만 받는다).
#include <gtest/gtest.h>

#include <asio.hpp>
#include <chrono>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "nvrcore/edition.h"
#include "support/test_support.h"

namespace fs = std::filesystem;
using nlohmann::json;
using nvr::test::utf8Path;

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
              {"password_iterations", 1000},
              {"bootstrap_admin_password", "Edition-Test-Pw-2026!"}};
#ifdef NVR_INSECURE_DEV
  // 개발 빌드는 시험 모드의 패스프레이즈 KWK, 그 밖은 플랫폼 기본 공급자(시험 모드를 거부한다, PRD R1.5).
  cfg.update({{"test_mode", true}, {"key_store", {{"provider", "test-passphrase"}, {"test_passphrase", "시험 패스프레이즈"}}}});
#endif
  cfg.update(extra);
  fs::create_directories(dir);
  const fs::path f = dir / "nvr-server.json";
  std::ofstream(f, std::ios::binary) << cfg.dump(2);
  return f;
}

// 끝날 때까지 기다린 종료 코드와 출력(표준 출력 · 오류).
std::pair<int, std::string> runToEnd(const fs::path& dir, const std::vector<std::string>& args) {
  fs::create_directories(dir);
  const fs::path out = dir / "run.out";
  int rc = -1;
  {
    nvr::test::Process p(fs::path(NVR_SERVER_EXE), args, out);
    rc = p.wait(120000).value_or(-1);
  }
  return {rc, readAll(out)};
}

bool listening(uint16_t port) {
  asio::io_context io;
  asio::ip::tcp::socket s(io);
  asio::error_code ec;
  s.connect({asio::ip::make_address("127.0.0.1"), port}, ec);
  return !ec;
}

}  // namespace

TEST(EditionServer, DevServerUsesArgumentsAndMakesSelfSignedCertificate) {
  const nvr::Edition& ed = nvr::Edition::current();
  if (!ed.isDev()) GTEST_SKIP() << "개발 판 빌드에서만 --data-dir · --port-base 를 받는다";
  nvr::test::TempDir tmp;
  const fs::path cfg = writeConfig(tmp.path());
  const fs::path data = tmp.path() / "data";

  // --port-base 의 REST · Media · 노드 간 포트가 모두 비어 있어야 한다. REST 자리는 OS 가 고른 빈 포트로 맞추고,
  // 나머지가 다른 프로세스와 겹쳐 못 뜨면 다른 대역으로 다시 해 본다.
  for (int attempt = 0; attempt < 5; ++attempt) {
    const int base = int{nvr::test::allocatePort()} - (int{ed.defaultPorts().rest} - int{ed.portBase()});
    if (ed.rejectPortBase(base)) continue;
    const nvr::EditionPorts ports = ed.portsFromBase(static_cast<uint16_t>(base));
    const fs::path out = tmp.path() / ("server" + std::to_string(attempt) + ".out");
    nvr::test::Process p(fs::path(NVR_SERVER_EXE),
                         {"--config", utf8Path(cfg), "--data-dir", utf8Path(data), "--port-base", std::to_string(base)},
                         out);
    const bool up = nvr::test::waitUntil(
        [&] { return !p.running() || (listening(ports.rest) && listening(ports.media)); }, std::chrono::seconds(90));
    if (!up || !p.running()) continue;
    // 설치 마법사 없이 첫 실행에 데이터 폴더에 자체 서명 인증서가 생기고, 로그도 --data-dir 아래로 간다.
    EXPECT_TRUE(fs::exists(data / "tls" / "active.pem"));
    EXPECT_TRUE(fs::exists(data / "logs"));
    EXPECT_NE(readAll(out).find("server.dev_self_signed"), std::string::npos) << readAll(out);
    return;
  }
  FAIL() << "nvr-server 가 --port-base 대역에서 뜨지 않았다";
}

TEST(EditionServer, DevServerRejectsInstalledNamespace) {
  const nvr::Edition& ed = nvr::Edition::current();
  if (!ed.isDev()) GTEST_SKIP() << "개발 판 빌드 시험";
  const nvr::Edition installed(nvr::EditionKind::Installed);
  nvr::test::TempDir tmp;

  {
    auto [rc, out] = runToEnd(tmp.path() / "svc", {"--install-service"});
    EXPECT_EQ(rc, 2) << out;
    EXPECT_NE(out.find("--install-service"), std::string::npos) << out;
  }
  {
    const fs::path cfg = writeConfig(tmp.path() / "a", {{"data_dir", "data"}});
    auto [rc, out] =
        runToEnd(tmp.path() / "a", {"--config", utf8Path(cfg), "--port-base", std::to_string(installed.portBase())});
    EXPECT_EQ(rc, 1) << out;
    EXPECT_NE(out.find("설치판 포트"), std::string::npos) << out;
  }
  {
    const fs::path cfg = writeConfig(tmp.path() / "b", {{"data_dir", utf8Path(installed.defaultDataDir())}});
    auto [rc, out] = runToEnd(tmp.path() / "b", {"--config", utf8Path(cfg)});
    EXPECT_EQ(rc, 1) << out;
    EXPECT_NE(out.find("설치판 폴더"), std::string::npos) << out;
  }
  {
    const fs::path cfg = writeConfig(tmp.path() / "c", {{"data_dir", "data"}, {"api_port", installed.defaultPorts().rest}});
    auto [rc, out] = runToEnd(tmp.path() / "c", {"--config", utf8Path(cfg)});
    EXPECT_EQ(rc, 1) << out;
    EXPECT_NE(out.find("설치판 포트"), std::string::npos) << out;
  }
  {
    const fs::path cfg = writeConfig(tmp.path() / "d");
    auto [rc, out] = runToEnd(tmp.path() / "d", {"--config", utf8Path(cfg), "--instance", "../up"});
    EXPECT_EQ(rc, 1) << out;
    EXPECT_NE(out.find("인스턴스"), std::string::npos) << out;
  }
}

TEST(EditionServer, InstalledServerAcceptsOnlyConfig) {
  const nvr::Edition& ed = nvr::Edition::current();
  if (ed.isDev()) GTEST_SKIP() << "설치판 빌드 시험";
  nvr::test::TempDir tmp;
  for (const char* opt : {"--data-dir", "--instance", "--port-base"}) {
    auto [rc, out] = runToEnd(tmp.path() / (std::string(opt).substr(2)), {opt, "x"});
    EXPECT_EQ(rc, 2) << opt << "\n" << out;
    EXPECT_NE(out.find(opt), std::string::npos) << out;
  }
}
