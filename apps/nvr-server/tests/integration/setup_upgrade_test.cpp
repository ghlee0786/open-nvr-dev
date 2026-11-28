// --setup 3장(PRD R22.13 창 4 · R22.12 업그레이드): TlsMode self 면 --setup 이 REST 자체 서명 인증서를 만든다(SAN 은 TlsSan),
// 이미 설치된 노드(사용자 · 설정 MAC 이 있음)에서 설정을 바꾸면 --setup 이 설정 MAC 을 다시 봉인해 서버가 다시 선다.
#include <gtest/gtest.h>

#include <fstream>

#include <httplib.h>

#include "nvrcore/edition.h"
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
  // 인증서를 따로 넣지 않고(이미 있음) 그 자체 서명 인증서로 선다 — srv.start() 의 준비 확인은 시험 CA 만 믿으므로 직접 띄우고,
  // active.pem 하나만 믿는 연결로 health 401(REST 가 떠 있음)을 본다.
  std::vector<std::string> args = {"--config", nvr::test::utf8Path(tmp.path() / "srv" / "nvr-server.json")};
  if (nvr::Edition::current().isDev()) args.insert(args.end(), {"--data-dir", nvr::test::utf8Path(srv.dataDir())});
  nvr::test::Process p(fs::path(NVR_SERVER_EXE), args, tmp.path() / "srv" / "server-self.out");
  const std::string pem = slurpFile(active);
  int status = 0;
  EXPECT_TRUE(waitUntil(
      [&] {
        httplib::SSLClient cli("127.0.0.1", srv.apiPort());
        cli.load_ca_cert_store(pem.data(), pem.size());
        cli.set_connection_timeout(2);
        auto r = cli.Get("/api/v1/system/health");
        status = r ? r->status : 0;
        return status == 401 || !p.running();
      },
      std::chrono::seconds(60)))
      << slurpFile(tmp.path() / "srv" / "server-self.out");
  EXPECT_EQ(status, 401) << slurpFile(tmp.path() / "srv" / "server-self.out");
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
