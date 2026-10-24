#include <gtest/gtest.h>

#include <cstdlib>
#include <cwctype>
#include <fstream>
#include <iterator>
#include <regex>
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

// 개발 판 데이터의 저장소 루트로 쓸, 실제로 있는 폴더(시험 실행 파일이 있는 곳과 무관하게 현재 폴더).
fs::path existingRoot() { return fs::current_path(); }

}  // namespace

// 두 판의 기본 이름 · 경로 · 포트 표 — 바꾸면 설치 관리자 · 공존 시험 · 문서도 함께 바꿔야 한다.
TEST(Edition, InstalledTable) {
  const Edition e(EditionKind::Installed);
  EXPECT_FALSE(e.isDev());
  EXPECT_EQ(e.productName(), "Open NVR");
  EXPECT_EQ(e.serviceName(), "nvr-server");
  EXPECT_EQ(e.portBase(), 7000);
  const EditionPorts p = e.ports();
  EXPECT_EQ(p.rest, 7443);
  EXPECT_EQ(p.media, 7081);
  EXPECT_EQ(p.peer, 7444);
  EXPECT_EQ(p.plain, 0);  // 설치판은 평문이 없다
  EXPECT_EQ(e.registryKey(), "HKLM\\SOFTWARE\\OpenNVR");
  EXPECT_EQ(e.singleInstanceName(), "Local\\OpenNVR.Client");
  EXPECT_EQ(e.appUserModelId(), "OpenNVR.Client");
  EXPECT_EQ(e.windowTitleSuffix(), "");
#ifdef _WIN32
  const fs::path data = env("ProgramData") / "OpenNVR" / "Server";
  EXPECT_EQ(e.defaultDataDir(), data);
  EXPECT_EQ(e.defaultDataDir("b"), data);  // 설치판은 인스턴스가 없다
  EXPECT_EQ(e.defaultConfigFile(), data / "nvr-server.json");
  EXPECT_EQ(e.defaultLogDir(data), data / "logs");
#else
  EXPECT_EQ(e.defaultDataDir(), fs::path("/var/lib/opennvr"));
  EXPECT_EQ(e.defaultConfigFile(), fs::path("/etc/opennvr/nvr-server.json"));
  EXPECT_EQ(e.defaultLogDir("/var/lib/opennvr"), fs::path("/var/log/opennvr"));
#endif
}

TEST(Edition, DevTable) {
  const fs::path root = existingRoot();
  const Edition e(EditionKind::Dev, root);
  EXPECT_TRUE(e.isDev());
  EXPECT_EQ(e.productName(), "Open NVR");
  EXPECT_EQ(e.serviceName(), "");  // 서비스를 만들지 않는다
  EXPECT_EQ(e.portBase(), 17000);
  const EditionPorts p = e.ports();
  EXPECT_EQ(p.rest, 17443);
  EXPECT_EQ(p.media, 17081);
  EXPECT_EQ(p.peer, 17444);
  EXPECT_EQ(p.plain, 17080);
  EXPECT_EQ(e.registryKey(), "HKCU\\Software\\OpenNVR-Dev");
  EXPECT_EQ(e.singleInstanceName(), "Local\\OpenNVR-Dev.Client.default");
  EXPECT_EQ(e.singleInstanceName("b"), "Local\\OpenNVR-Dev.Client.b");
  EXPECT_EQ(e.appUserModelId("b"), "OpenNVR.Dev.Client.b");
  EXPECT_EQ(e.windowTitleSuffix(), " [DEV]");
  EXPECT_EQ(e.defaultDataDir(), root / "data" / "dev" / "default");
  EXPECT_EQ(e.defaultDataDir("a"), root / "data" / "dev" / "a");
  EXPECT_EQ(e.defaultLogDir(root / "x"), root / "x" / "logs");
  EXPECT_EQ(e.defaultConfigFile(), root / "apps" / "nvr-server" / "config" / "nvr-server.dev.json");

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
  EXPECT_TRUE(e.defaultConfigFile().empty());
  EXPECT_EQ(Edition(EditionKind::Dev).defaultDataDir("a"), e.defaultDataDir("a"));
}

// 교차 거부: 한 판의 기본값은 다른 판에서 모두 거부되고, 자기 판에서는 모두 받는다.
TEST(Edition, CrossRejection) {
  const fs::path root = existingRoot();
  const Edition inst(EditionKind::Installed), dev(EditionKind::Dev, root);

  for (int port : {inst.ports().rest, inst.ports().media, inst.ports().peer}) {
    EXPECT_FALSE(inst.rejectPort(port)) << port;
    EXPECT_TRUE(dev.rejectPort(port)) << port;
  }
  for (int port : {dev.ports().rest, dev.ports().media, dev.ports().peer, dev.ports().plain, 17000, 17999}) {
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
  EXPECT_TRUE(inst.rejectPortBase(17000));  // 설치판은 --port-base 를 받지 않는다

  // 경로: 설치판 데이터 · 설정 · 프로그램 폴더 ↔ 개발 판 데이터(저장소 안 · 사용자 폴더)
  const std::vector<fs::path> inst_dirs = {inst.defaultDataDir(), inst.defaultDataDir() / "vol0",
                                           inst.defaultConfigFile().parent_path()};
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

TEST(Edition, BuildEditionMatchesOption) {
#ifdef NVR_EDITION_DEV
  EXPECT_EQ(edition().kind(), EditionKind::Dev);
  EXPECT_EQ(edition().defaultDataDir("a"), fs::path(u8"" NVR_DEV_ROOT) / "data" / "dev" / "a");
#else
  EXPECT_EQ(edition().kind(), EditionKind::Installed);
#endif
}

// 정적 검사: 판 정보 밖의 서버 실행 진입점 · 설정, nvr-export, nvrcore 는 제품 폴더 이름과 포트 숫자를 직접 쓰지 않는다.
// 이름 · 포트는 nvr::Edition 에서만 꺼낸다(한 곳만 바꾸면 두 판이 함께 바뀌게).
#ifdef NVR_DEV_ROOT
TEST(Edition, NoNameOrPortLiteralsOutsideEdition) {
  const fs::path root(u8"" NVR_DEV_ROOT);
  std::vector<fs::path> files = {root / "apps/nvr-server/src/app/main.cpp", root / "apps/nvr-server/src/app/config.h",
                                 root / "apps/nvr-server/src/app/config.cpp"};
  for (const fs::path dir : {root / "apps/nvr-export/src", root / "libs/nvrcore/src", root / "libs/nvrcore/include"})
    for (const auto& e : fs::recursive_directory_iterator(dir))
      if (e.is_regular_file() && e.path().filename().string().rfind("edition", 0) != 0) files.push_back(e.path());

  const std::regex banned(R"((open-?nvr)|\b1?7(443|081|444|080|000)\b)", std::regex::icase);
  for (const auto& f : files) {
    ASSERT_TRUE(fs::exists(f)) << f;
    std::ifstream in(f, std::ios::binary);
    std::string line;
    for (int n = 1; std::getline(in, line); ++n)
      EXPECT_FALSE(std::regex_search(line, banned)) << f.generic_string() << ":" << n << ": " << line;
  }
}
#endif
