// --setup 3장(PRD R22.13 창 4 · R22.12 업그레이드): TlsMode self 면 --setup 이 REST 자체 서명 인증서를 만든다(SAN 은 TlsSan),
// 이미 설치된 노드(사용자 · 설정 MAC 이 있음)에서 설정을 바꾸면 --setup 이 설정 MAC 을 다시 봉인해 서버가 다시 선다.
#include <gtest/gtest.h>

#include <fstream>

#include "nvrtls/cert_store.h"
#include "server_env.h"

using namespace itest;
namespace fs = std::filesystem;

namespace {

std::string slurpFile(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), {});
}

int setup(ServerProcess& srv, const fs::path& dir, const json& values, const std::string& out) {
  const fs::path answers = dir / (out + ".json");
  std::ofstream(answers, std::ios::binary) << values.dump();
  return srv.command({"--setup", "--answers", nvr::test::utf8Path(answers)}, out);
}

}  // namespace

TEST(SetupUpgrade, TlsSelfMakesTheRestCertificateBeforeFirstStart) {
  nvr::test::TempDir tmp;
  ServerProcess srv(tmp.path() / "srv");
  ASSERT_EQ(setup(srv, tmp.path(), {{"Scope", "TlsMode,TlsSan"}, {"TlsMode", "self"}, {"TlsSan", "nvr01.example.local, 127.0.0.1"}},
                  "setup-tls.out"),
            0)
      << slurpFile(tmp.path() / "srv" / "setup-tls.out");
  const fs::path active = srv.dataDir() / "tls" / "active.pem";
  ASSERT_TRUE(fs::exists(active));
  const auto info = nvr::tls::CertStore::describe(slurpFile(active));
  EXPECT_NE(std::find(info.san.begin(), info.san.end(), "DNS:nvr01.example.local"), info.san.end());
  srv.start();  // 인증서를 따로 넣지 않고(이미 있음) 그 인증서로 선다
  EXPECT_TRUE(srv.running());
}

TEST(SetupUpgrade, ChangingSettingsOnAnInstalledNodeResealsTheConfigMac) {
  nvr::test::TempDir tmp;
  ServerProcess srv(tmp.path() / "srv");
  srv.start();  // 첫 시동 — 사용자 · 설정 MAC 이 생긴다
  srv.kill();
  ASSERT_EQ(setup(srv, tmp.path(), {{"Scope", "LogLevel"}, {"LogLevel", "debug"}}, "setup-up.out"), 0)
      << slurpFile(tmp.path() / "srv" / "setup-up.out");
  const json r = json::parse(slurpFile(tmp.path() / "srv" / "setup-up.out"), nullptr, false);
  EXPECT_EQ(r.value("resealed", false), true) << r.dump();
  srv.start();  // 다시 봉인하지 않았으면 server.config_integrity_failed 로 서지 않는다
  EXPECT_TRUE(srv.running());
}
