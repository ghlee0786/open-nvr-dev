#include <gtest/gtest.h>

#include <cstdlib>
#include <cwctype>
#include <string>
#include <vector>

#include "nvrcore/edition.h"

using namespace nvr;
namespace fs = std::filesystem;

namespace {

fs::path env(const char* name) {
#ifdef _WIN32
  std::wstring w;
  for (const char* p = name; *p; ++p) w.push_back(static_cast<wchar_t>(*p));
  const wchar_t* v = _wgetenv(w.c_str());
#else
  const char* v = std::getenv(name);
#endif
  return v ? fs::path(v) : fs::path();
}

// 개발 판 데이터의 저장소 루트로 쓸, 실제로 있는 폴더.
fs::path existingRoot() { return fs::current_path(); }

}  // namespace

// 두 판의 기본 이름 · 경로 · 포트 표(PRD R22.14) — 바꾸면 설치 관리자 · 공존 시험 · 문서도 함께 바꿔야 한다.
TEST(Edition, InstalledTable) {
  const Edition e(EditionKind::Installed);
  EXPECT_FALSE(e.isDev());
  EXPECT_EQ(e.productName(), "Open NVR");
  EXPECT_EQ(e.serviceName(), "nvr-server");
  EXPECT_EQ(e.portBase(), 7000);
  const EditionPorts p = e.defaultPorts();
  EXPECT_EQ(p.rest, 7443);
  EXPECT_EQ(p.media, 7081);
  EXPECT_EQ(p.peer, 7444);
  EXPECT_EQ(p.plain, 0);  // 설치판은 평문이 없다
  EXPECT_EQ(e.registryKey(), "HKLM\\SOFTWARE\\OpenNVR");
  EXPECT_EQ(e.singleInstanceName(), "Local\\OpenNVR.Client");
  EXPECT_EQ(e.appUserModelId(), "OpenNVR.Client");
  EXPECT_EQ(e.windowTitleSuffix(), "");
  EXPECT_TRUE(e.updatesEnabled());
#ifdef _WIN32
  const fs::path data = env("ProgramData") / "OpenNVR" / "Server";
  EXPECT_EQ(e.defaultDataDir(), data);
  EXPECT_EQ(e.defaultDataDir("b"), data);  // 설치판은 인스턴스가 없다
  EXPECT_EQ(e.defaultConfigPath(), data / "nvr-server.json");
  EXPECT_EQ(e.logDir(), data / "logs");
  EXPECT_EQ(e.serverProgramDir(), env("ProgramFiles") / "OpenNVR" / "Server");
#else
  EXPECT_EQ(e.defaultDataDir(), fs::path("/var/lib/opennvr"));
  EXPECT_EQ(e.defaultConfigPath(), fs::path("/etc/opennvr/nvr-server.json"));
  EXPECT_EQ(e.logDir(), fs::path("/var/log/opennvr"));
  EXPECT_EQ(e.logDirFor("/srv/nvr"), fs::path("/var/log/opennvr"));
  EXPECT_EQ(e.serverProgramDir(), fs::path("/opt/open-nvr/server"));  // --restore-upgrade 의 Linux 프로그램 폴더(R22.12 표)
#endif
}

TEST(Edition, DevTable) {
  const fs::path root = existingRoot();
  const Edition e(EditionKind::Dev, root);
  EXPECT_TRUE(e.isDev());
  EXPECT_EQ(e.productName(), "Open NVR");
  EXPECT_EQ(e.serviceName(), "");  // 서비스를 만들지 않는다
  EXPECT_EQ(e.portBase(), 17000);
  const EditionPorts p = e.defaultPorts();
  EXPECT_EQ(p.rest, 17443);
  EXPECT_EQ(p.media, 17081);
  EXPECT_EQ(p.peer, 17444);
  EXPECT_EQ(p.plain, 17080);
  EXPECT_EQ(e.registryKey(), "HKCU\\Software\\OpenNVR-Dev");
  EXPECT_EQ(e.singleInstanceName(), "Local\\OpenNVR-Dev.Client.default");
  EXPECT_EQ(e.singleInstanceName("b"), "Local\\OpenNVR-Dev.Client.b");
  EXPECT_EQ(e.appUserModelId("b"), "OpenNVR.Dev.Client.b");
  EXPECT_EQ(e.windowTitleSuffix(), " [DEV]");
  EXPECT_FALSE(e.updatesEnabled());
  EXPECT_EQ(e.defaultDataDir(), root / "data" / "dev" / "default");
  EXPECT_EQ(e.defaultDataDir("a"), root / "data" / "dev" / "a");
  EXPECT_EQ(e.logDir(), root / "data" / "dev" / "default" / "logs");
  EXPECT_EQ(e.logDirFor(root / "x"), root / "x" / "logs");
  EXPECT_EQ(e.defaultConfigPath(), root / "apps" / "nvr-server" / "config" / "nvr-server.dev.json");
  EXPECT_EQ(e.serverProgramDir(), fs::path());  // 개발 판은 설치하지 않는다

  // --port-base n → REST n+443 · Media n+81 · 노드 간 n+444 · 평문 n+80
  const EditionPorts q = e.portsFromBase(18000);
  EXPECT_EQ(q.rest, 18443);
  EXPECT_EQ(q.media, 18081);
  EXPECT_EQ(q.peer, 18444);
  EXPECT_EQ(q.plain, 18080);
}

// 저장소가 없는 곳(실행 파일만 옮김)에서는 사용자 폴더의 OpenNVR-Dev 아래를 쓰고 설정 파일 없이 뜬다.
TEST(Edition, DevOutsideRepositoryUsesUserFolder) {
  const Edition e(EditionKind::Dev, existingRoot() / "edition-test-no-such-dir");
#ifdef _WIN32
  EXPECT_EQ(e.defaultDataDir("a"), env("LOCALAPPDATA") / "OpenNVR-Dev" / "a");
#else
  EXPECT_EQ(e.defaultDataDir("a"), env("HOME") / ".local" / "share" / "OpenNVR-Dev" / "a");
#endif
  EXPECT_TRUE(e.defaultConfigPath().empty());
  EXPECT_EQ(Edition(EditionKind::Dev).defaultDataDir("a"), e.defaultDataDir("a"));
}

// 교차 거부: 한 판의 기본값은 다른 판에서 모두 거부되고, 자기 판에서는 모두 받는다.
TEST(Edition, CrossRejection) {
  const fs::path root = existingRoot();
  const Edition inst(EditionKind::Installed), dev(EditionKind::Dev, root);
  const EditionPorts ip = inst.defaultPorts(), dp = dev.defaultPorts();

  for (int port : {int{ip.rest}, int{ip.media}, int{ip.peer}}) {
    EXPECT_FALSE(inst.rejectPort(port)) << port;
    EXPECT_TRUE(dev.rejectPort(port)) << port;
  }
  for (int port : {int{dp.rest}, int{dp.media}, int{dp.peer}, int{dp.plain}, 17000, 17999}) {
    EXPECT_FALSE(dev.rejectPort(port)) << port;
    EXPECT_TRUE(inst.rejectPort(port)) << port;
  }
  EXPECT_FALSE(inst.rejectPort(16999));
  EXPECT_FALSE(inst.rejectPort(18000));
  EXPECT_FALSE(dev.rejectPort(50000));  // 시험이 받는 임시 포트
  EXPECT_TRUE(dev.rejectPort(0));
  EXPECT_TRUE(dev.rejectPort(70000));

  EXPECT_FALSE(dev.rejectPortBase(17000));
  EXPECT_FALSE(dev.rejectPortBase(18000));
  EXPECT_TRUE(dev.rejectPortBase(7000));    // 설치판 포트가 된다
  EXPECT_TRUE(dev.rejectPortBase(65500));   // 범위 밖
  EXPECT_TRUE(dev.rejectPortBase(-1));
  EXPECT_TRUE(inst.rejectPortBase(17000));  // 설치판은 --port-base 를 받지 않는다

  // 경로: 설치판 데이터 · 설정 · 프로그램 폴더 ↔ 개발 판 데이터(저장소 안 · 사용자 폴더)
  const std::vector<fs::path> inst_dirs = {inst.defaultDataDir(), inst.defaultDataDir() / "vol0",
                                           inst.defaultConfigPath().parent_path(), inst.logDir()};
  for (const auto& d : inst_dirs) {
    EXPECT_FALSE(inst.rejectDataDir(d)) << d;
    EXPECT_TRUE(dev.rejectDataDir(d)) << d;
  }
  const Edition dev_outside(EditionKind::Dev, root / "edition-test-no-such-dir");
  const std::vector<fs::path> dev_dirs = {dev.defaultDataDir(), dev.defaultDataDir("b") / "logs",
                                          dev_outside.defaultDataDir("a")};
  for (const auto& d : dev_dirs) {
    EXPECT_FALSE(dev.rejectDataDir(d)) << d;
    EXPECT_TRUE(inst.rejectDataDir(d)) << d;
  }
  // 시험 · 개발자가 고른 다른 폴더는 두 판 모두 받는다.
  EXPECT_FALSE(dev.rejectDataDir(root / "elsewhere"));
  EXPECT_FALSE(inst.rejectDataDir(root / "elsewhere"));
#ifdef _WIN32
  // Windows 경로는 대소문자를 가리지 않는다.
  std::wstring upper = inst.defaultDataDir().wstring();
  for (auto& c : upper) c = static_cast<wchar_t>(towupper(c));
  EXPECT_TRUE(dev.rejectDataDir(fs::path(upper)));
  // 설치판 클라이언트의 사용자 폴더(%APPDATA%\OpenNVR · %LOCALAPPDATA%\OpenNVR)도 거부하되, 개발 판 사용자 폴더는 받는다.
  EXPECT_TRUE(dev.rejectDataDir(env("APPDATA") / "OpenNVR"));
  EXPECT_TRUE(dev.rejectDataDir(env("LOCALAPPDATA") / "OpenNVR" / "logs"));
  EXPECT_FALSE(dev.rejectDataDir(env("LOCALAPPDATA") / "OpenNVR-Dev" / "a"));
#else
  EXPECT_TRUE(dev.rejectDataDir(env("HOME") / ".config" / "OpenNVR"));
  EXPECT_FALSE(dev.rejectDataDir(env("HOME") / ".local" / "share" / "OpenNVR-Dev" / "a"));
#endif

  // 서비스 이름 · 인자
  EXPECT_TRUE(dev.rejectServiceName(inst.serviceName()));
  EXPECT_FALSE(dev.rejectServiceName("other-service"));
  EXPECT_FALSE(inst.rejectServiceName(inst.serviceName()));
  for (const char* opt : {"--install-service", "--uninstall-service"}) {
    EXPECT_TRUE(dev.rejectOption(opt)) << opt;
    EXPECT_FALSE(inst.rejectOption(opt)) << opt;
  }
  for (const char* opt : {"--data-dir", "--instance", "--port-base"}) {
    EXPECT_FALSE(dev.rejectOption(opt)) << opt;
    EXPECT_TRUE(inst.rejectOption(opt)) << opt;
  }
  EXPECT_FALSE(inst.rejectOption("--config"));
  EXPECT_FALSE(dev.rejectOption("--config"));

  // 인스턴스 이름은 폴더 · IPC 이름에 그대로 들어간다.
  EXPECT_FALSE(dev.rejectInstance("a"));
  EXPECT_FALSE(dev.rejectInstance("node-2_x.y"));
  for (const char* bad : {"", ".", "..", "../x", "a/b", "a\\b", "a b", "가"}) EXPECT_TRUE(dev.rejectInstance(bad)) << bad;
  EXPECT_TRUE(dev.rejectInstance(std::string(65, 'a')));
  EXPECT_TRUE(inst.rejectInstance("a"));
}

// 이 빌드의 판은 NVR_EDITION 과 같고, 개발 판은 빌드한 저장소의 설정 파일 · data/dev 를 가리킨다.
TEST(Edition, CurrentMatchesBuildOption) {
  const Edition& e = Edition::current();
#ifdef NVR_EDITION_DEV
  EXPECT_EQ(e.kind(), EditionKind::Dev);
  EXPECT_TRUE(fs::exists(e.defaultConfigPath())) << e.defaultConfigPath();
  EXPECT_EQ(e.defaultDataDir("a"), e.defaultConfigPath().parent_path().parent_path().parent_path().parent_path() /
                                       "data" / "dev" / "a");
#else
  EXPECT_EQ(e.kind(), EditionKind::Installed);
#endif
}
