#include "nvrcore/edition.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <vector>

namespace nvr {

namespace {

namespace fs = std::filesystem;

// 제품 폴더 · 레지스트리 · IPC 이름의 뿌리. 개발 판은 뒤에 -Dev 를 붙여 설치판과 겹치지 않게 한다.
constexpr std::string_view kInstalledName = "OpenNVR";
constexpr std::string_view kDevName = "OpenNVR-Dev";
constexpr uint16_t kInstalledBase = 7000, kDevBase = 17000;
// 개발 판 포트 이름 공간 — 설치판은 이 범위의 포트를 받지 않는다.
constexpr int kDevRangeFirst = 17000, kDevRangeLast = 17999;
constexpr int kRestOffset = 443, kMediaOffset = 81, kPeerOffset = 444, kPlainOffset = 80;

fs::path u8(std::string_view s) { return fs::path(std::u8string(s.begin(), s.end())); }

std::string utf8(const fs::path& p) {
  const auto u = p.u8string();
  return {u.begin(), u.end()};
}

// 환경 변수 값을 경로로(없으면 "").
fs::path envPath(const char* name) {
#ifdef _WIN32
  // getenv 는 ANSI 코드 페이지로 주므로 넓은 문자로 읽는다(%LOCALAPPDATA% 의 사용자 이름이 한글일 수 있다).
  std::wstring wname;
  for (const char* p = name; *p; ++p) wname.push_back(static_cast<wchar_t>(*p));
  const wchar_t* v = _wgetenv(wname.c_str());
#else
  const char* v = std::getenv(name);
#endif
  return v ? fs::path(v) : fs::path();
}

#ifdef _WIN32
fs::path envOr(const char* name, const char* fallback) {
  fs::path p = envPath(name);
  return p.empty() ? fs::path(fallback) : p;
}

fs::path programData() { return envOr("ProgramData", "C:\\ProgramData"); }
#endif

// 설치판이 차지하는 폴더들(서버 · 클라이언트 데이터와 프로그램 — PRD R22.12 표). 개발 판은 이 아래를 쓰지 않는다.
// 사용자 폴더의 OpenNVR-Dev 는 이름이 달라 OpenNVR 아래로 보지 않는다(within 은 경로 구분자까지 맞춘다).
std::vector<fs::path> installedRoots() {
#ifdef _WIN32
  std::vector<fs::path> roots = {programData() / u8(kInstalledName),
                                 envOr("ProgramFiles", "C:\\Program Files") / u8(kInstalledName)};
  for (const char* user : {"APPDATA", "LOCALAPPDATA"})
    if (fs::path p = envPath(user); !p.empty()) roots.push_back(p / u8(kInstalledName));
  return roots;
#else
  std::vector<fs::path> roots = {"/etc/opennvr", "/var/lib/opennvr", "/var/log/opennvr", "/opt/open-nvr"};
  if (fs::path home = envPath("HOME"); !home.empty()) {
    roots.push_back(home / ".config" / u8(kInstalledName));
    roots.push_back(home / ".local" / "state" / u8(kInstalledName));
  }
  return roots;
#endif
}

fs::path devUserBase() {
#ifdef _WIN32
  return envPath("LOCALAPPDATA") / u8(kDevName);
#else
  return envPath("HOME") / ".local" / "share" / u8(kDevName);
#endif
}

bool hasRepo(const fs::path& root) {
  std::error_code ec;
  return !root.empty() && fs::is_directory(root, ec);
}

// 경로 비교는 철자만 본다(아직 없는 폴더도 검사해야 한다). Windows 는 대소문자를 가리지 않는다.
std::string comparable(const fs::path& p) {
  const auto u = fs::absolute(p).lexically_normal().generic_u8string();
  std::string s(u.begin(), u.end());
  while (s.size() > 1 && s.back() == '/') s.pop_back();
#ifdef _WIN32
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
#endif
  return s;
}

bool within(const fs::path& p, const fs::path& root) {
  const std::string a = comparable(p), r = comparable(root);
  return a == r || (a.size() > r.size() && a.compare(0, r.size(), r) == 0 && a[r.size()] == '/');
}

bool sameName(std::string_view a, std::string_view b) {
#ifdef _WIN32
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) {
           return std::tolower(x) == std::tolower(y);
         });
#else
  return a == b;
#endif
}

// 개발 판 데이터 경로의 표지: 사용자 폴더의 OpenNVR-Dev 이거나, 저장소 안 <저장소>/data/dev/<인스턴스>.
// 설치판 바이너리는 저장소 위치를 모르므로 data/dev 이어진 두 이름으로 알아본다.
bool looksLikeDevData(const fs::path& p) {
  std::string prev;
  for (const auto& part : fs::absolute(p).lexically_normal()) {
    const std::string s = utf8(part);
    if (sameName(s, kDevName) || (sameName(prev, "data") && sameName(s, "dev"))) return true;
    prev = s;
  }
  return false;
}

}  // namespace

Edition::Edition(EditionKind kind) : kind_(kind) {}
Edition::Edition(EditionKind kind, fs::path dev_root) : kind_(kind), dev_root_(std::move(dev_root)) {}

const Edition& Edition::current() {
#ifdef NVR_EDITION_DEV
  // 개발 판 데이터는 빌드한 저장소 안에 둔다 — 구성할 때 그 경로를 넣는다(libs/nvrcore/CMakeLists.txt).
  static const Edition e(EditionKind::Dev, fs::path(u8"" NVR_DEV_ROOT));
#else
  static const Edition e(EditionKind::Installed);
#endif
  return e;
}

std::string Edition::productName() const { return "Open NVR"; }

std::string Edition::serviceName() const { return isDev() ? std::string() : std::string("nvr-server"); }

std::string Edition::registryKey() const {
  return isDev() ? "HKCU\\Software\\" + std::string(kDevName) : "HKLM\\SOFTWARE\\" + std::string(kInstalledName);
}

std::string Edition::singleInstanceName(std::string_view instance) const {
  return isDev() ? "Local\\" + std::string(kDevName) + ".Client." + std::string(instance)
                 : "Local\\" + std::string(kInstalledName) + ".Client";
}

std::string Edition::appUserModelId(std::string_view instance) const {
  return isDev() ? std::string(kInstalledName) + ".Dev.Client." + std::string(instance)
                 : std::string(kInstalledName) + ".Client";
}

std::string Edition::windowTitleSuffix() const { return isDev() ? " [DEV]" : ""; }

uint16_t Edition::portBase() const { return isDev() ? kDevBase : kInstalledBase; }

EditionPorts Edition::portsFromBase(uint16_t base) const {
  auto at = [&](int offset) { return static_cast<uint16_t>(base + offset); };
  return {at(kRestOffset), at(kMediaOffset), at(kPeerOffset), isDev() ? at(kPlainOffset) : uint16_t{0}};
}

fs::path Edition::defaultDataDir(std::string_view instance) const {
  if (!isDev()) {
#ifdef _WIN32
    return programData() / u8(kInstalledName) / "Server";
#else
    return "/var/lib/opennvr";
#endif
  }
  if (hasRepo(dev_root_)) return dev_root_ / "data" / "dev" / u8(instance);
  return devUserBase() / u8(instance);
}

fs::path Edition::defaultConfigPath() const {
  if (!isDev()) {
#ifdef _WIN32
    return defaultDataDir() / "nvr-server.json";
#else
    return "/etc/opennvr/nvr-server.json";
#endif
  }
  if (!hasRepo(dev_root_)) return {};
  return dev_root_ / "apps" / "nvr-server" / "config" / "nvr-server.dev.json";
}

fs::path Edition::logDirFor(const fs::path& data_dir) const {
#ifndef _WIN32
  if (!isDev()) return "/var/log/opennvr";
#endif
  return data_dir / "logs";
}

fs::path Edition::serverProgramDir() const {
  if (isDev()) return {};
#ifdef _WIN32
  return envOr("ProgramFiles", "C:\\Program Files") / u8(kInstalledName) / "Server";
#else
  return "/opt/open-nvr/server";
#endif
}

std::optional<std::string> Edition::rejectPort(int port) const {
  if (port < 1 || port > 65535) return "포트는 1~65535 여야 한다: " + std::to_string(port);
  if (!isDev() && port >= kDevRangeFirst && port <= kDevRangeLast)
    return "설치판은 개발 판 포트 대역(" + std::to_string(kDevRangeFirst) + "~" + std::to_string(kDevRangeLast) +
           ")을 쓰지 않는다: " + std::to_string(port);
  if (isDev()) {
    const EditionPorts p = Edition(EditionKind::Installed).defaultPorts();
    if (port == p.rest || port == p.media || port == p.peer)
      return "개발 판은 설치판 포트를 쓰지 않는다: " + std::to_string(port);
  }
  return std::nullopt;
}

std::optional<std::string> Edition::rejectPortBase(int base) const {
  if (!isDev()) return "설치판은 --port-base 를 받지 않는다(포트는 설치 때 정한 설정 파일에서 읽는다)";
  if (base < 0 || base + kPeerOffset > 65535) return "--port-base 가 범위를 벗어난다: " + std::to_string(base);
  const EditionPorts p = portsFromBase(static_cast<uint16_t>(base));
  for (int port : {int{p.rest}, int{p.media}, int{p.peer}, int{p.plain}})
    if (auto why = rejectPort(port)) return why;
  return std::nullopt;
}

std::optional<std::string> Edition::rejectDataDir(const fs::path& dir) const {
  if (dir.empty()) return std::nullopt;
  if (isDev()) {
    for (const auto& root : installedRoots())
      if (within(dir, root)) return "개발 판은 설치판 폴더를 쓰지 않는다: " + utf8(dir);
    return std::nullopt;
  }
  if (looksLikeDevData(dir)) return "설치판은 개발 판 데이터 폴더를 쓰지 않는다: " + utf8(dir);
  return std::nullopt;
}

std::optional<std::string> Edition::rejectServiceName(std::string_view name) const {
  if (!isDev()) return std::nullopt;
  if (sameName(name, Edition(EditionKind::Installed).serviceName()))
    return "개발 판은 설치판 서비스 이름을 쓰지 않는다: " + std::string(name);
  return std::nullopt;
}

std::optional<std::string> Edition::rejectInstance(std::string_view instance) const {
  if (!isDev()) return "설치판은 --instance 를 받지 않는다(한 PC 에 하나만 설치한다)";
  // 폴더 · IPC 이름에 그대로 들어가므로 구분자 · 상위 폴더가 될 수 있는 글자를 막는다.
  const bool ok = !instance.empty() && instance.size() <= 64 && instance != "." && instance != ".." &&
                  std::all_of(instance.begin(), instance.end(), [](unsigned char c) {
                    return std::isalnum(c) || c == '-' || c == '_' || c == '.';
                  });
  if (!ok) return "인스턴스 이름은 영문 · 숫자 · '-' · '_' · '.' 로 된 1~64자여야 한다: " + std::string(instance);
  return std::nullopt;
}

std::optional<std::string> Edition::rejectOption(std::string_view option) const {
  if (isDev()) {
    if (option == "--install-service" || option == "--uninstall-service")
      return "개발 판은 서비스를 등록하지 않는다(" + std::string(option) + ") — 빌드 폴더에서 바로 실행한다";
    return std::nullopt;
  }
  if (option == "--data-dir" || option == "--instance" || option == "--port-base")
    return "설치판은 " + std::string(option) + " 를 받지 않는다 — 경로 · 포트는 설치 때 정한 설정 파일(--config)에서 읽는다";
  return std::nullopt;
}

}  // namespace nvr
