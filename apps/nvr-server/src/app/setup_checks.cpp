// 설치 관리자 즉시 검사(PRD R22.13). 키 · 조건 · 순서는 BuiltinServerChecks(installer/server/open-nvr-server.iss)를
// 그대로 따르고, 사유 문구는 installer/common/messages.iss 의 korean.V_* 와 같다 — 설치 관리자는 사유를 그대로 보인다.
// 비밀번호 규칙은 auth::passwordPolicy(R8.5), 관리 단말 IP 는 auth::normalizeSingleHost(R8.7), 인증서는 nvrtls 의
// CertStore 검사(R17.4)를 다시 쓰지 않고 부른다.
#include "app/setup_checks.h"

// asio 는 windows.h(kcrypto/secret_bytes.hpp 가 넣는다)보다 먼저 와야 winsock2 가 맞게 들어간다.
#include <asio/io_context.hpp>
#include <asio/ip/address.hpp>
#include <asio/ip/host_name.hpp>
#include <asio/ip/tcp.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <random>
#include <set>
#include <sstream>
#include <system_error>

#include <kcrypto/secret_bytes.hpp>

#include "app/keys_platform.h"
#include "auth/auth_service.h"
#include "nvrcore/edition.h"
#include "nvrtls/cert_store.h"
#include "record/paths.h"

namespace nvr::server::app {

namespace fs = std::filesystem;

std::string_view trimSecret(std::string_view raw) {
  if (raw.starts_with("\xEF\xBB\xBF")) raw.remove_prefix(3);
  while (!raw.empty() && static_cast<unsigned char>(raw.front()) <= ' ') raw.remove_prefix(1);
  while (!raw.empty() && static_cast<unsigned char>(raw.back()) <= ' ') raw.remove_suffix(1);
  return raw;
}

namespace {

// 설치 관리자 F_* 항목 이름(korean).
const std::map<std::string, std::string, std::less<>>& labels() {
  static const std::map<std::string, std::string, std::less<>> m = {
      {"InstallType", "설치 유형"},
      {"Profile", "인증 평가 구성으로 설치(무결성 certified · 업데이트 끔)"},
      {"DataDir", "데이터 폴더"},
      {"Volumes", "녹화 볼륨"},
      {"RetentionDays", "보존 기본 일수"},
      {"ApiPort", "REST 포트"},
      {"MediaPort", "Media 포트"},
      {"PeerPort", "노드 간 포트"},
      {"Firewall", "방화벽 규칙 만들기"},
      {"ClientCidrs", "클라이언트 · 관리 단말 허용 대역"},
      {"CameraCidrs", "카메라 대역"},
      {"TlsMode", "인증서"},
      {"TlsPfx", "PFX 파일"},
      {"PfxPassword", "PFX 비밀번호"},
      {"TlsCert", "인증서 체인(PEM)"},
      {"TlsKey", "개인 키(PEM)"},
      {"TlsSan", "인증서 주소(SAN)"},
      {"AdminUser", "관리자 ID"},
      {"AdminPassword", "비밀번호"},
      {"AdminMustChange", "첫 로그인 때 비밀번호 변경"},
      {"KeyProvider", "키 보호 방법"},
      {"EscrowDir", "에스크로 내보낼 위치"},
      {"NodeName", "노드 이름"},
      {"Priority", "우선순위"},
      {"Peers", "상대 노드 주소"},
      {"Witness", "증인 주소"},
      {"AutoFailback", "복구되면 자동으로 되돌리기(auto_failback)"},
      {"JoinToken", "조인 토큰"},
      {"NtpServers", "NTP 서버"},
      {"MgmtIps", "관리 단말 IP"},
      {"LogLevel", "로그 수준"},
  };
  return m;
}

// Scope "*" 가 뜻하는 키(BuiltinServerChecks 가 InScope 로 묻는 키).
constexpr const char* kAllScopes[] = {"InstallType", "Profile",   "DataDir",     "Volumes",     "RetentionDays",
                                      "ApiPort",     "MediaPort", "PeerPort",    "Firewall",    "ClientCidrs",
                                      "CameraCidrs", "TlsMode",   "AdminUser",   "KeyProvider", "EscrowDir",
                                      "NodeName",    "Priority",  "Peers",       "Witness",     "AutoFailback",
                                      "JoinTokenFile", "NtpServers", "MgmtIps",  "LogLevel"};

// messages.iss 처럼 %1 · %2 … 를 채운다.
std::string fill(std::string_view pattern, const std::vector<std::string>& a) {
  std::string out;
  for (size_t i = 0; i < pattern.size(); ++i) {
    if (pattern[i] == '%' && i + 1 < pattern.size() && pattern[i + 1] >= '1' && pattern[i + 1] <= '9') {
      const size_t n = static_cast<size_t>(pattern[i + 1] - '1');
      if (n < a.size()) out += a[n];
      ++i;
    } else {
      out += pattern[i];
    }
  }
  return out;
}

std::string trim(std::string_view s) {
  size_t b = 0, e = s.size();
  while (b < e && static_cast<unsigned char>(s[b]) <= ' ') ++b;
  while (e > b && static_cast<unsigned char>(s[e - 1]) <= ' ') --e;
  return std::string(s.substr(b, e - b));
}

std::string lowerAscii(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

// SplitTo 와 같다 — 쉼표로 나누고 앞뒤 공백을 지운 빈 아닌 조각.
std::vector<std::string> splitList(std::string_view s) {
  std::vector<std::string> out;
  std::string part;
  std::istringstream in{std::string(s)};
  while (std::getline(in, part, ','))
    if (auto t = trim(part); !t.empty()) out.push_back(t);
  return out;
}

bool isDigits(std::string_view s) {
  return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return c >= '0' && c <= '9'; });
}

// 9자리까지의 숫자열만 정수로 본다(기본 검사 ChkInt 와 같다).
std::optional<long> smallInt(std::string_view s) {
  if (!isDigits(s) || s.size() > 9) return std::nullopt;
  return std::stol(std::string(s));
}

bool isIPv4(const std::string& s) {
  std::error_code ec;
  asio::ip::make_address_v4(s, ec);
  return !ec;
}

bool isIPv6(const std::string& s) {
  std::error_code ec;
  asio::ip::make_address_v6(s, ec);
  return !ec;
}

bool isHostName(std::string_view s) {
  return !s.empty() && s.size() <= 253 && std::all_of(s.begin(), s.end(), [](unsigned char c) {
           return std::isalnum(c) || c == '.' || c == '-';
         });
}

bool isPort(std::string_view s) {
  const auto n = s.size() <= 5 ? smallInt(s) : std::nullopt;
  return n && *n >= 1 && *n <= 65535;
}

// host · host:port · [IPv6]:port
bool isHostPort(const std::string& s) {
  if (!s.empty() && s[0] == '[') {
    const size_t close = s.find(']');
    if (close == std::string::npos || close < 2 || !isIPv6(s.substr(1, close - 1))) return false;
    if (close + 1 == s.size()) return true;
    return s[close + 1] == ':' && isPort(std::string_view(s).substr(close + 2));
  }
  const size_t colon = s.find(':');
  if (colon == std::string::npos) return isHostName(s);
  return isHostName(std::string_view(s).substr(0, colon)) && isPort(std::string_view(s).substr(colon + 1));
}

// 아직 없는 폴더는 가장 가까운 있는 상위 폴더로 본다(검사가 폴더를 만들지 않게). 없으면 빈 경로.
fs::path existingAncestor(const fs::path& p) {
  std::error_code ec;
  fs::path cur = fs::absolute(p, ec).lexically_normal();
  if (ec) return {};
  while (!fs::is_directory(cur, ec)) {
    if (!cur.has_relative_path() || cur.parent_path() == cur) return {};
    cur = cur.parent_path();
  }
  return cur;
}

// 있는 상위 폴더에 시험 파일을 써 보고 지운다.
bool dirWritable(const fs::path& p) {
  const fs::path dir = existingAncestor(p);
  if (dir.empty()) return false;
  std::random_device rd;
  const fs::path probe = dir / (".nvr-setup-write-test-" + std::to_string(rd()) + ".tmp");
  bool ok;
  {
    std::ofstream f(probe, std::ios::binary);
    f << 'x';
    f.flush();
    ok = f.good();
  }
  std::error_code ec;
  fs::remove(probe, ec);
  return ok;
}

// 같은 폴더이거나 한쪽이 다른 쪽 안에 있다. 철자로만 본다(대소문자 없이 — 기본 검사 SamePathOrInside 와 같다).
bool samePathOrInside(const fs::path& a, const fs::path& b) {
  if (a.empty() || b.empty()) return false;
  auto norm = [](const fs::path& p) {
    std::error_code ec;
    std::string s = lowerAscii(record::utf8Path(fs::absolute(p, ec).lexically_normal()));
    std::replace(s.begin(), s.end(), '\\', '/');
    if (s.empty() || s.back() != '/') s += '/';
    return s;
  };
  const std::string x = norm(a), y = norm(b);
  return x.starts_with(y) || y.starts_with(x);
}

// 비밀 파일 내용(설치 관리자 TakeSecretFile 처럼 앞뒤 공백 · UTF-8 BOM 을 뺀다). 읽지 못하면 nullopt.
std::optional<kcrypto::SecretBytes> readSecret(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return std::nullopt;
  std::string raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  const std::string_view t = trimSecret(raw);
  kcrypto::SecretBytes out(reinterpret_cast<const uint8_t*>(t.data()), t.size());
  kc_secure_zero(raw.data(), raw.size());
  return out;
}

std::optional<std::string> readText(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return std::nullopt;
  return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// 감싼 키를 디스크에 남기지 않는 IKeyWrap — 검사만 하므로 stage() 가 쓰는 staged.pem 에는 체인만 남는다.
struct DiscardKeyWrap : tls::IKeyWrap {
  std::vector<uint8_t> wrap(std::span<const uint8_t>) override { return {}; }
  kcrypto::SecretBytes unwrap(std::span<const uint8_t>) override {
    throw std::runtime_error("nvrtls: 검사용 저장소에는 감싼 키가 없다");
  }
};

class Checker {
 public:
  explicit Checker(const std::map<std::string, std::string>& v) : v_(v) {
    const std::string scope = trim(get("Scope"));
    if (scope.empty() || scope == "*")
      scope_.insert(std::begin(kAllScopes), std::end(kAllScopes));
    else
      for (auto& k : splitList(scope)) scope_.insert(k);
    upgrade_ = get("Upgrade") == "1";
  }

  std::vector<SetupItem> run();

 private:
  std::string get(std::string_view k) const {
    const auto it = v_.find(std::string(k));
    return it == v_.end() ? std::string() : trim(it->second);
  }
  bool in(std::string_view k) const { return scope_.count(std::string(k)) > 0; }
  std::string label(std::string_view k) const {
    const auto it = labels().find(k);
    return it == labels().end() ? std::string(k) : it->second;
  }
  bool isHa() const {
    const auto t = get("InstallType");
    return t == "ha-first" || t == "ha-join" || t == "witness";
  }

  void touch(const std::string& k) {
    if (std::find(checked_.begin(), checked_.end(), k) == checked_.end()) checked_.push_back(k);
  }
  void add(const char* level, const std::string& k, std::string reason) {
    touch(k);
    items_.push_back({k, level, std::move(reason)});
  }
  void error(const std::string& k, std::string_view pattern, std::vector<std::string> a = {}) {
    a.insert(a.begin(), label(k));
    add("error", k, fill(pattern, a));
  }
  void warn(const std::string& k, std::string_view pattern, std::vector<std::string> a = {}) {
    a.insert(a.begin(), label(k));
    add("warn", k, fill(pattern, a));
  }

  void required(const std::string& k) {
    touch(k);
    if (get(k).empty()) error(k, "%1: 값을 입력하세요.");
  }
  void integer(const std::string& k, long lo, long hi) {
    touch(k);
    const auto n = smallInt(get(k));
    if (!n || *n < lo || *n > hi) error(k, "%1: %2 ~ %3 사이의 정수여야 합니다.", {std::to_string(lo), std::to_string(hi)});
  }
  void choice(const std::string& k, const std::vector<std::string>& allowed) {
    touch(k);
    if (std::find(allowed.begin(), allowed.end(), get(k)) != allowed.end()) return;
    std::string list;
    for (const auto& a : allowed) list += (list.empty() ? "" : ",") + a;
    error(k, "%1: 허용 값은 %2 입니다.", {list});
  }
  void port(const std::string& k, const std::vector<std::string>& others);
  // 디렉터리: 절대 경로 · 쓰기 가능 · (need_ntfs 면) NTFS. 통과한 경로를 돌려준다.
  std::optional<fs::path> dir(const std::string& k, const std::string& value, bool need_ntfs, const std::string& shown);
  bool file(const std::string& k) {
    touch(k);
    std::error_code ec;
    if (!get(k).empty() && fs::is_regular_file(record::fromUtf8(get(k)), ec)) return true;
    error(k, "%1: 파일 '%2' 이(가) 없습니다.", {get(k)});
    return false;
  }
  void cidrList(const std::string& k);
  void ipList(const std::string& k);
  void addrList(const std::string& k) {
    touch(k);
    for (const auto& a : splitList(get(k)))
      if (!isHostPort(a)) error(k, "%1: '%2' 는 '호스트:포트' 형식이 아닙니다.", {a});
  }
  void volumes();
  void certificate(const std::string& k);
  void password();

  const std::map<std::string, std::string>& v_;
  std::set<std::string> scope_;
  bool upgrade_ = false;
  std::vector<std::string> checked_;
  std::vector<SetupItem> items_;
};

void Checker::port(const std::string& k, const std::vector<std::string>& others) {
  integer(k, 1024, 65535);
  const auto n = smallInt(get(k));
  if (!n || *n < 1024 || *n > 65535) return;
  for (const auto& o : others)
    if (get(o) == get(k)) error(k, "%1: 다른 포트(%2)와 같습니다.", {label(o)});
  // 설치판 기준이다 — 이 실행 파일이 개발 판으로 빌드됐어도 설치 관리자가 묻는 것은 설치판 값이다.
  if (auto why = Edition(EditionKind::Installed).rejectPort(static_cast<int>(*n))) warn(k, "%1: %2", {*why});
  // 업그레이드 때는 그 포트를 지금 이 제품 서비스가 쓰고 있을 수 있다(기본 검사는 이전 값과 같으면 뺀다 — 이전
  // 값은 설정 파일에 있어 이 명령이 읽지 않는다). 설치 뒤 --doctor 가 다시 본다.
  if (upgrade_) return;
  // 서버는 모든 주소에서 받으므로 와일드카드와 루프백 둘 다 실제로 bind 해 본다. 재사용 옵션 없이 열어
  // 다른 프로그램이 어느 쪽에서든 듣고 있으면 실패한다.
  asio::io_context io;
  bool busy = false;
  for (const auto& addr : {asio::ip::address_v4::any(), asio::ip::address_v4::loopback()}) {
    asio::ip::tcp::acceptor a(io);
    std::error_code ec;
    a.open(asio::ip::tcp::v4(), ec);
    if (!ec) a.bind({addr, static_cast<unsigned short>(*n)}, ec);
    busy = busy || static_cast<bool>(ec);
  }
  if (busy) error(k, "%1: 포트 %2 를 이미 다른 프로그램이 쓰고 있습니다.", {std::to_string(*n)});
}

std::optional<fs::path> Checker::dir(const std::string& k, const std::string& value, bool need_ntfs,
                                     const std::string& shown) {
  touch(k);
  const fs::path p = record::fromUtf8(value);
  if (value.empty() || !p.is_absolute()) {
    error(k, "%1: 드라이브부터 시작하는 전체 경로(예 D:\\NVR)를 입력하세요.");
    return std::nullopt;
  }
  if (!dirWritable(p)) {
    error(k, "%1: %2 에 쓸 수 없습니다.", {shown});
    return std::nullopt;
  }
  if (need_ntfs)
    if (auto fs_name = requiredFsMismatch(existingAncestor(p)))
      error(k, "%1: %2 의 파일 시스템이 NTFS 가 아닙니다(%3).", {shown, *fs_name});
  return p;
}

void Checker::cidrList(const std::string& k) {
  touch(k);
  for (const auto& c : splitList(get(k))) {
    const size_t slash = c.find('/');
    const std::string addr = slash == std::string::npos ? c : c.substr(0, slash);
    const std::string bits = slash == std::string::npos ? "" : c.substr(slash + 1);
    const auto n = bits.size() <= 3 ? smallInt(bits) : std::nullopt;
    if (n && *n == 0) {
      error(k, "%1: '%2' — /0(모든 주소)은 허용하지 않습니다.", {c});
      continue;
    }
    const bool ok = n && ((isIPv4(addr) && *n <= 32) || (isIPv6(addr) && *n <= 128));
    if (!ok) error(k, "%1: '%2' 는 대역 형식(예 192.168.10.0/24)이 아닙니다.", {c});
  }
}

// 관리 단말 IP 의 단일 호스트 규칙은 서버가 mgmt_terminals 를 받을 때와 같은 함수로 본다(R8.7).
void Checker::ipList(const std::string& k) {
  touch(k);
  for (const auto& ip : splitList(get(k))) {
    std::string why;
    if (auth::normalizeSingleHost(ip, &why)) continue;
    if (why == "single_host_only" && ip.find('/') != std::string::npos)
      error(k, "%1: '%2' — 대역이 아니라 단일 호스트 IP 를 입력하세요.", {ip});
    else
      error(k, "%1: '%2' 는 IP 주소가 아닙니다.", {ip});
  }
}

void Checker::volumes() {
  touch("Volumes");
  // Volume1 · Volume2 … 를 번호 순으로(응답 파일 키 Volume<n>=<경로>;<할당>).
  std::vector<std::pair<long, std::string>> vols;
  for (const auto& [key, value] : v_)
    if (key.starts_with("Volume") && key.size() > 6)
      if (auto n = smallInt(std::string_view(key).substr(6)); n && !trim(value).empty()) vols.emplace_back(*n, trim(value));
  std::sort(vols.begin(), vols.end());

  const auto install_dir = record::fromUtf8(get("InstallDir"));
  const auto sys_root = systemVolumeRoot();
  std::vector<fs::path> seen;
  for (const auto& [n, v] : vols) {
    const size_t semi = v.find(';');
    const std::string path = trim(semi == std::string::npos ? v : v.substr(0, semi));
    std::string alloc = semi == std::string::npos ? "" : trim(v.substr(semi + 1));
    const bool pct = !alloc.empty() && alloc.back() == '%';
    if (pct) alloc.pop_back();
    const fs::path p = record::fromUtf8(path);
    const auto amount = alloc.size() <= 7 ? smallInt(alloc) : std::nullopt;
    if (semi == std::string::npos || path.empty() || !p.is_absolute() || !amount || *amount == 0 || (pct && *amount > 100)) {
      error("Volumes", "%1: '%2' 는 '경로;할당' 형식이 아닙니다(할당은 GB 수 또는 %).", {v});
      continue;
    }
    if (!dirWritable(p))
      error("Volumes", "%1: %2 에 쓸 수 없습니다.", {path});
    else if (auto fs_name = requiredFsMismatch(existingAncestor(p)))
      error("Volumes", "%1: %2 의 파일 시스템이 NTFS 가 아닙니다(%3).", {path, *fs_name});
    if (!pct)
      if (const auto root = existingAncestor(p); !root.empty()) {
        std::error_code ec;
        const auto space = fs::space(root, ec);
        const auto free_gb = static_cast<long long>(space.available / (1024ull * 1024 * 1024));
        if (!ec && free_gb < *amount)
          error("Volumes", "%1: 여유 공간(%2 GB)이 할당(%3 GB)보다 적습니다.", {std::to_string(free_gb), alloc});
      }
    if (sys_root && sameVolume(p, *sys_root))
      warn("Volumes", "%1: 시스템 드라이브에 녹화 볼륨을 두면 녹화가 OS 디스크를 채울 수 있습니다.");
    if (samePathOrInside(p, install_dir)) error("Volumes", "%1: %2 와 겹칩니다.", {get("InstallDir")});
    for (const auto& s : seen)
      if (samePathOrInside(p, s)) error("Volumes", "%1: %2 와 겹칩니다.", {record::utf8Path(s)});
    seen.push_back(p);
  }
  if (seen.empty() && get("InstallType") != "witness") error("Volumes", "%1: 녹화 볼륨을 하나 이상 지정하세요.");
}

// 가져올 인증서(PEM 또는 PFX)를 서버가 실제로 가져올 때와 같은 nvrtls 검사로 본다: 체인 읽기 · 키 쌍 일치 ·
// 유효기간 · 서명 SHA-256 이상 · 키 강도(P-256 · RSA 3072+). 그 위에 R22.13 의 "30일 이상 남음" · "SAN 에 이 호스트".
void Checker::certificate(const std::string& k) {
  const std::string bad = "%1: 인증서를 확인하지 못했습니다 — %2";
  std::error_code ec;
  std::random_device rd;
  const fs::path tmp = fs::temp_directory_path(ec) / ("nvr-validate-setup-" + std::to_string(rd()));
  struct Cleanup {
    fs::path p;
    ~Cleanup() {
      std::error_code e;
      fs::remove_all(p, e);
    }
  } cleanup{tmp};
  try {
    DiscardKeyWrap wrap;
    tls::CertStore store(tmp, wrap);
    tls::CertBundle bundle;
    if (k == "TlsPfx") {
      const auto der = readText(record::fromUtf8(get("TlsPfx")));
      const auto pw = readSecret(record::fromUtf8(get("PfxPasswordFile")));
      if (!der || !pw) throw std::runtime_error("파일을 읽지 못했다");
      bundle = store.importPkcs12(std::span(reinterpret_cast<const uint8_t*>(der->data()), der->size()),
                                  std::string_view(reinterpret_cast<const char*>(pw->data()), pw->size()));
    } else {
      const auto chain = readText(record::fromUtf8(get("TlsCert")));
      const auto key = readSecret(record::fromUtf8(get("TlsKey")));
      if (!chain || !key) throw std::runtime_error("파일을 읽지 못했다");
      bundle = store.importPem(*chain, key->span());
    }
    const tls::CertInfo info = store.stage(bundle);

    using namespace std::chrono;
    const auto now_us = duration_cast<microseconds>(system_clock::now().time_since_epoch()).count();
    if (info.not_after_us - now_us < duration_cast<microseconds>(days(30)).count()) {
      const year_month_day ymd{floor<days>(sys_time<microseconds>(microseconds(info.not_after_us)))};
      char when[16];
      std::snprintf(when, sizeof when, "%04d-%02u-%02u", static_cast<int>(ymd.year()),
                    static_cast<unsigned>(ymd.month()), static_cast<unsigned>(ymd.day()));
      error(k, "%1: 인증서가 30일 안에 만료됩니다(%2 UTC) — 30일 넘게 남은 인증서를 쓰세요.", {when});
    }
    // 이 호스트의 이름: 입력한 인증서 주소(TlsSan)가 있으면 그것 모두, 없으면 이 컴퓨터의 호스트 이름.
    std::vector<std::string> wanted = splitList(get("TlsSan"));
    if (wanted.empty()) wanted.push_back(asio::ip::host_name());
    for (const auto& w : wanted) {
      const std::string lw = lowerAscii(w);
      const bool found = std::any_of(info.san.begin(), info.san.end(), [&](const std::string& s) {
        const std::string ls = lowerAscii(s);
        if (ls.starts_with("ip:")) {
          std::error_code e1, e2;
          const auto a = asio::ip::make_address(ls.substr(3), e1), b = asio::ip::make_address(lw, e2);
          return !e1 && !e2 && a == b;
        }
        // DNS 이름은 그대로, 또는 호스트 이름 뒤에 도메인이 붙은 FQDN 이면 같은 호스트로 본다.
        const std::string name = ls.starts_with("dns:") ? ls.substr(4) : ls;
        return name == lw || (lw.find('.') == std::string::npos && name.starts_with(lw + "."));
      });
      if (!found) error(k, "%1: 인증서 주소(SAN)에 '%2' 가 없습니다.", {w});
    }
  } catch (const std::exception& e) {
    // nvrtls 의 사유("nvrtls: 만료된 인증서" 등)에는 비밀이 들어가지 않는다.
    std::string why = e.what();
    if (why.starts_with("nvrtls: ")) why.erase(0, 8);
    error(k, bad, {why});
  }
}

// R8.5 비밀번호 규칙은 서버가 비밀번호를 받을 때와 같은 auth::passwordPolicy 로 본다. 비밀번호는 파일로만 받고
// 사유에는 어긴 규칙만 적는다.
void Checker::password() {
  const std::string file = get("AdminPasswordFile");
  // 비밀번호 파일이 없으면(조용한 설치) 실행 파일이 일회용 부트스트랩 비밀번호를 만든다(R22.13). 마법사에서
  // 칸을 비운 경우는 설치 관리자가 따로 막는다 — 이 명령은 마법사인지 모른다.
  if (file.empty()) return;
  touch("AdminPassword");
  const auto pw = readSecret(record::fromUtf8(file));
  if (!pw) {
    error("AdminPassword", "%1: 파일 '%2' 이(가) 없습니다.", {file});
    return;
  }
  const auto broken = auth::passwordPolicy(std::string_view(reinterpret_cast<const char*>(pw->data()), pw->size()),
                                           get("AdminUser"));
  auto has = [&](const char* r) { return std::find(broken.begin(), broken.end(), r) != broken.end(); };
  if (has("length")) error("AdminPassword", "%1: 9자 이상 64자 이하여야 합니다.");
  if (has("upper") || has("lower") || has("digit") || has("special"))
    error("AdminPassword", "%1: 영문 대문자 · 소문자 · 숫자 · 특수문자를 각각 하나 이상 넣으세요.");
  if (has("user_id")) error("AdminPassword", "%1: 사용자 ID 를 포함할 수 없습니다.");
  if (has("repeat")) error("AdminPassword", "%1: 같은 문자를 3번 이상 연달아 쓸 수 없습니다.");
  if (has("sequence")) error("AdminPassword", "%1: 연속된 문자 · 숫자 · 키보드 배열(예 abc · 321 · qwe)을 쓸 수 없습니다.");
}

std::vector<SetupItem> Checker::run() {
  const std::string type = get("InstallType");
  if (in("InstallType")) choice("InstallType", {"single", "ha-first", "ha-join", "witness"});
  if (in("Profile")) choice("Profile", {"standard", "certified"});
  if (in("DataDir")) {
    if (dir("DataDir", get("DataDir"), true, get("DataDir"))) {
      if (samePathOrInside(record::fromUtf8(get("DataDir")), record::fromUtf8(get("InstallDir"))))
        error("DataDir", "%1: %2 와 겹칩니다.", {get("InstallDir")});
      // 개발 판 데이터 폴더는 설치판이 쓰지 않는다(R22.14 — 판 정보의 규칙 그대로).
      if (auto why = Edition(EditionKind::Installed).rejectDataDir(record::fromUtf8(get("DataDir"))))
        error("DataDir", "%1: %2", {*why});
    }
  }
  if (in("Volumes")) volumes();
  if (in("RetentionDays") && type != "witness") integer("RetentionDays", 1, 3650);
  if (in("ApiPort")) port("ApiPort", {"MediaPort", "PeerPort"});
  if (in("MediaPort")) port("MediaPort", {"ApiPort", "PeerPort"});
  if (in("PeerPort") && isHa()) port("PeerPort", {"ApiPort", "MediaPort"});
  if (in("Firewall")) choice("Firewall", {"0", "1"});
  if (in("ClientCidrs")) cidrList("ClientCidrs");
  if (in("CameraCidrs")) cidrList("CameraCidrs");
  if (in("TlsMode") && !upgrade_) {
    choice("TlsMode", {"self", "pfx", "pem", "csr"});
    const std::string mode = get("TlsMode");
    if (mode == "pfx") {
      const bool have_file = file("TlsPfx");
      std::error_code ec;
      const auto pw_file = get("PfxPasswordFile");
      const bool have_pw = !pw_file.empty() && fs::is_regular_file(record::fromUtf8(pw_file), ec);
      if (!have_pw) error("PfxPassword", "%1: 값을 입력하세요.");
      if (have_file && have_pw) certificate("TlsPfx");
    }
    if (mode == "pem") {
      const bool cert = file("TlsCert");
      const bool key = file("TlsKey");
      if (cert && key) certificate("TlsCert");
    }
    addrList("TlsSan");
  }
  if (in("AdminUser") && !upgrade_) {
    touch("AdminUser");
    const std::string user = get("AdminUser");
    // 시작 검사(config.cpp — auth::usernameViolation)와 같은 규칙 — 마법사는 통과했는데 설치 뒤 서버가 시작을 거부하지 않게.
    // 영문자로 시작은 마법사만의 추가 규칙(그대로 둔다).
    const std::string why = auth::usernameViolation(user);
    if (why == "reserved_username")
      error("AdminUser", "%1: 쓸 수 없는 이름입니다(admin · root · administrator 등 금지 이름) — 다른 ID 를 정하세요.");
    else if (!why.empty() || user.empty() || !std::isalpha(static_cast<unsigned char>(user[0])))
      error("AdminUser", "%1: 영문자로 시작하는 3~32자(영문 · 숫자 · . _ -)여야 합니다.");
    password();
    choice("AdminMustChange", {"0", "1"});
  }
  if (in("KeyProvider")) choice("KeyProvider", {platformKwkProvider()});
  if (in("EscrowDir") && !get("EscrowDir").empty()) {
    if (auto p = dir("EscrowDir", get("EscrowDir"), false, get("EscrowDir"))) {
      const auto data = existingAncestor(record::fromUtf8(get("DataDir")));
      if (!data.empty() && sameVolume(existingAncestor(*p), data))
        warn("EscrowDir", "%1: 데이터 폴더와 같은 드라이브입니다 — 다른 드라이브나 이동식 매체를 권장합니다.");
    }
  }
  if (isHa()) {
    if (in("NodeName") && type != "witness") {
      required("NodeName");
      if (!get("NodeName").empty() && !isHostName(get("NodeName")))
        error("NodeName", "%1: 영문자로 시작하는 3~32자(영문 · 숫자 · . _ -)여야 합니다.");
    }
    if (in("Priority") && type == "ha-first") integer("Priority", 1, 255);
    if (in("Peers")) {
      if (type != "ha-first") required("Peers");
      addrList("Peers");
    }
    if (in("Witness")) addrList("Witness");
    if (in("AutoFailback")) choice("AutoFailback", {"0", "1"});
    if (in("JoinTokenFile") && (type == "ha-join" || type == "witness")) {
      touch("JoinToken");
      // 토큰 내용(만료 · 지문)은 --probe-peer 몫이다 — 여기서는 파일이 있는지만 본다.
      std::error_code ec;
      const auto f = get("JoinTokenFile");
      if (f.empty() || fs::file_size(record::fromUtf8(f), ec) == 0 || ec) error("JoinToken", "%1: 값을 입력하세요.");
    }
  }
  if (in("NtpServers")) addrList("NtpServers");
  if (in("MgmtIps")) {
    required("MgmtIps");
    ipList("MgmtIps");
  }
  if (in("LogLevel")) {
    choice("LogLevel", {"error", "warn", "info", "debug"});
    if (get("LogLevel") == "debug") warn("LogLevel", "%1: debug 는 로그가 빨리 늘고 자세한 내용이 남습니다.");
  }

  std::vector<SetupItem> out = items_;
  for (const auto& k : checked_)
    if (std::none_of(items_.begin(), items_.end(), [&](const SetupItem& i) { return i.key == k; }))
      out.push_back({k, "ok", ""});
  return out;
}

}  // namespace

std::vector<SetupItem> checkSetup(const std::map<std::string, std::string>& values) {
  return Checker(values).run();
}

}  // namespace nvr::server::app
