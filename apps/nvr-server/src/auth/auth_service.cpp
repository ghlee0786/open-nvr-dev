#include <kcrypto/kcrypto.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <set>
#include <stdexcept>

#include "auth/auth.h"
#include "auth/grant.h"
#include "db/repos.h"
#include "nvrcore/edition.h"
#include "nvrcore/encoding.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"

namespace nvr::server::auth {

using nlohmann::json;

namespace {

constexpr const char* kHashScheme = "pbkdf2-sha256";
constexpr int64_t kUsPerSec = 1000000;
constexpr size_t kHistoryKeep = 3;  // 재사용을 막는 최근 비밀번호 수(지금 것 포함)
constexpr int64_t kReuseWindowUs = 60 * kUsPerSec;  // auth.token_reuse 묶음 창
constexpr int kUnknownRowsPerIp = 10;               // 모르는 토큰: IP 하나가 묶음 창마다 만드는 감사 행의 상한
constexpr size_t kEndedMax = 10000;                 // 재사용 판정용으로 기억하는 끝난 세션 수 상한

// 기본 금지 계정 이름(34장 3.4.1 ④) — 대소문자 무시. 제품 이름(붙여 쓴 것 · 하이픈으로 이은 것)은 판 정보에서 더한다.
constexpr std::string_view kReservedNames[] = {"root", "admin", "administrator", "sysadmin", "system",
                                               "guest", "user", "test", "operator", "nvr"};

void check(kc_rc rc, const char* what) {
  if (rc != KC_OK) throw std::runtime_error(std::string("kcrypto ") + what + " 실패: " + kc_last_error());
}

std::vector<uint8_t> randomBytes(size_t n) {
  std::vector<uint8_t> b(n);
  check(kc_random(b.data(), n), "kc_random");
  return b;
}

std::vector<std::string> split(const std::string& s, char sep) {
  std::vector<std::string> out;
  size_t start = 0;
  for (size_t i = 0; i <= s.size(); ++i)
    if (i == s.size() || s[i] == sep) {
      out.push_back(s.substr(start, i - start));
      start = i + 1;
    }
  return out;
}

std::string lower(std::string_view s) {
  std::string out(s);
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return std::tolower(c); });
  return out;
}

// ---- IP 주소. 16바이트(IPv4 는 ::ffff:a.b.c.d 대응 주소)로 맞춰 비교한다.

using Ip = std::array<uint8_t, 16>;

std::optional<uint32_t> parseIpv4(std::string_view s) {
  uint32_t out = 0;
  int parts = 0;
  size_t i = 0;
  while (parts < 4) {
    size_t start = i;
    unsigned v = 0;
    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i])) && i - start < 3) v = v * 10 + (s[i++] - '0');
    // 앞의 0(010)은 8진 표기로 읽는 도구가 있어 받지 않는다.
    if (i == start || v > 255 || (i - start > 1 && s[start] == '0')) return std::nullopt;
    out = (out << 8) | v;
    if (++parts < 4) {
      if (i >= s.size() || s[i] != '.') return std::nullopt;
      ++i;
    }
  }
  if (i != s.size()) return std::nullopt;
  return out;
}

int hexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// ':' 로 나뉜 16비트 묶음들. allow_v4 면 마지막 묶음이 점 표기 IPv4 일 수 있다(두 묶음이 된다).
bool parseGroups(std::string_view part, std::vector<uint16_t>& out, bool allow_v4) {
  if (part.empty()) return true;
  size_t start = 0;
  while (true) {
    const size_t colon = part.find(':', start);
    const auto g = part.substr(start, colon == std::string_view::npos ? std::string_view::npos : colon - start);
    if (colon == std::string_view::npos && allow_v4 && g.find('.') != std::string_view::npos) {
      auto v4 = parseIpv4(g);
      if (!v4) return false;
      out.push_back(static_cast<uint16_t>(*v4 >> 16));
      out.push_back(static_cast<uint16_t>(*v4 & 0xffff));
      return true;
    }
    if (g.empty() || g.size() > 4) return false;
    unsigned v = 0;
    for (char c : g) {
      const int d = hexValue(c);
      if (d < 0) return false;
      v = v * 16 + static_cast<unsigned>(d);
    }
    out.push_back(static_cast<uint16_t>(v));
    if (colon == std::string_view::npos) return true;
    start = colon + 1;
  }
}

std::optional<Ip> parseIpv6(std::string_view s) {
  std::vector<uint16_t> head, tail;
  const size_t dc = s.find("::");
  if (dc == std::string_view::npos) {
    if (!parseGroups(s, head, true) || head.size() != 8) return std::nullopt;
  } else {
    if (s.find("::", dc + 1) != std::string_view::npos) return std::nullopt;
    if (!parseGroups(s.substr(0, dc), head, false) || !parseGroups(s.substr(dc + 2), tail, true) ||
        head.size() + tail.size() > 7)
      return std::nullopt;
  }
  Ip ip{};
  for (size_t i = 0; i < head.size(); ++i) {
    ip[2 * i] = static_cast<uint8_t>(head[i] >> 8);
    ip[2 * i + 1] = static_cast<uint8_t>(head[i]);
  }
  for (size_t i = 0; i < tail.size(); ++i) {
    const size_t at = 8 - tail.size() + i;
    ip[2 * at] = static_cast<uint8_t>(tail[i] >> 8);
    ip[2 * at + 1] = static_cast<uint8_t>(tail[i]);
  }
  return ip;
}

bool isV4Mapped(const Ip& ip) {
  for (int i = 0; i < 10; ++i)
    if (ip[i]) return false;
  return ip[10] == 0xff && ip[11] == 0xff;
}

std::optional<Ip> parseIp(std::string_view s) {
  if (auto v4 = parseIpv4(s)) {
    Ip ip{};
    ip[10] = ip[11] = 0xff;
    for (int i = 0; i < 4; ++i) ip[12 + i] = static_cast<uint8_t>(*v4 >> (24 - 8 * i));
    return ip;
  }
  if (s.find(':') != std::string_view::npos) return parseIpv6(s);
  return std::nullopt;
}

// IPv4 는 점 표기, IPv6 는 RFC 5952(소문자 · 가장 긴 0 묶음 2개 이상을 :: 로)
std::string formatIp(const Ip& ip) {
  if (isV4Mapped(ip))
    return std::to_string(ip[12]) + "." + std::to_string(ip[13]) + "." + std::to_string(ip[14]) + "." +
           std::to_string(ip[15]);
  uint16_t g[8];
  for (int i = 0; i < 8; ++i) g[i] = static_cast<uint16_t>((ip[2 * i] << 8) | ip[2 * i + 1]);
  int best = -1, best_len = 0;
  for (int i = 0; i < 8;) {
    if (g[i]) {
      ++i;
      continue;
    }
    int j = i;
    while (j < 8 && !g[j]) ++j;
    if (j - i > best_len && j - i >= 2) best = i, best_len = j - i;
    i = j;
  }
  static const char* kHex = "0123456789abcdef";
  std::string out;
  for (int i = 0; i < 8; ++i) {
    if (i == best) {
      out += "::";
      i += best_len - 1;
      continue;
    }
    if (!out.empty() && out.back() != ':') out += ':';
    std::string h;
    for (uint16_t v = g[i]; v || h.empty(); v >>= 4) h.insert(h.begin(), kHex[v & 15]);
    out += h;
  }
  return out;
}

bool isLoopback(const std::string& ip) {
  auto a = parseIp(ip);
  if (!a) return false;
  if (isV4Mapped(*a)) return (*a)[12] == 127;
  Ip one{};
  one[15] = 1;
  return *a == one;
}

// 항목은 단일 주소 또는 CIDR(IPv4 · IPv6)
bool ipMatches(const std::string& entry, const std::string& ip) {
  auto addr = parseIp(ip);
  if (!addr) return false;
  const auto slash = entry.find('/');
  auto net = parseIp(std::string_view(entry).substr(0, slash));
  if (!net) return false;
  if (slash == std::string::npos) return *net == *addr;
  int bits = 0;
  try {
    bits = std::stoi(entry.substr(slash + 1));
  } catch (...) {
    return false;
  }
  if (isV4Mapped(*net)) bits += 96;
  if (bits < 0 || bits > 128) return false;
  for (int i = 0; i < 16; ++i) {
    const int b = std::clamp(bits - 8 * i, 0, 8);
    const uint8_t mask = b == 0 ? 0 : static_cast<uint8_t>(0xff << (8 - b));
    if (((*net)[i] & mask) != ((*addr)[i] & mask)) return false;
  }
  return true;
}

// 업무 단말 제한은 엄격한 쪽 — 비어 있지 않은 목록을 모두 만족해야 한다(교집합).
bool allowedIpsOk(const std::vector<dto::RoleProfile>& profiles, const std::string& ip) {
  for (const auto& p : profiles) {
    if (p.allowed_ips.empty()) continue;
    if (std::none_of(p.allowed_ips.begin(), p.allowed_ips.end(), [&](const std::string& e) { return ipMatches(e, ip); }))
      return false;
  }
  return true;
}

// 동시 세션 상한(0 = 없음). 프로파일 결합은 가장 작은 값이다.
int sessionLimit(const std::vector<dto::RoleProfile>& profiles, bool mgmt, const SecurityPolicy& pol) {
  int explicit_limit = 0;
  for (const auto& p : profiles)
    if (p.session_limit > 0) explicit_limit = explicit_limit ? std::min(explicit_limit, p.session_limit) : p.session_limit;
  if (!pol.single_session) return explicit_limit;
  if (mgmt) return 1;
  return std::clamp(explicit_limit ? explicit_limit : 1, 1, 4);
}

// ---- 비밀번호 조합

std::u32string codepoints(std::string_view s) {
  std::u32string out;
  for (size_t i = 0; i < s.size();) {
    const auto c = static_cast<unsigned char>(s[i]);
    const int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
    char32_t cp = n == 1 ? c : c & (0x3f >> (n - 1));
    for (int k = 1; k < n && i + k < s.size(); ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3f);
    out.push_back(cp);
    i += static_cast<size_t>(n);
  }
  return out;
}

char32_t lowerAscii(char32_t c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
bool isDigit(char32_t c) { return c >= '0' && c <= '9'; }
bool isAlpha(char32_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

bool sequential3(char32_t a, char32_t b, char32_t c) {
  a = lowerAscii(a), b = lowerAscii(b), c = lowerAscii(c);
  const bool same_kind = (isDigit(a) && isDigit(b) && isDigit(c)) || (isAlpha(a) && isAlpha(b) && isAlpha(c));
  if (same_kind && ((b == a + 1 && c == b + 1) || (b + 1 == a && c + 1 == b))) return true;
  // 키보드 가로 줄(정방향 · 역방향)
  static const std::u32string kRows[] = {U"1234567890", U"qwertyuiop", U"asdfghjkl", U"zxcvbnm"};
  const std::u32string fwd{a, b, c}, back{c, b, a};
  for (const auto& row : kRows)
    if (row.find(fwd) != std::u32string::npos || row.find(back) != std::u32string::npos) return true;
  return false;
}


}  // namespace

bool isReservedUsername(std::string_view name, const std::vector<std::string>& extra_reserved) {
  const std::string n = lower(name);
  if (std::any_of(std::begin(kReservedNames), std::end(kReservedNames), [&](std::string_view r) { return r == n; }))
    return true;
  // 제품 이름("Open NVR")의 공백을 빼거나 하이픈으로 바꾼 것
  std::string joined, dashed;
  for (char c : lower(nvr::Edition::current().productName())) {
    if (c != ' ') joined += c;
    dashed += c == ' ' ? '-' : c;
  }
  if (n == joined || n == dashed) return true;
  return std::any_of(extra_reserved.begin(), extra_reserved.end(), [&](const std::string& r) { return lower(r) == n; });
}

std::string usernameViolation(std::string_view name, const std::vector<std::string>& extra_reserved) {
  if (name.size() < 3 || name.size() > 32) return "bad_request";
  for (char c : name)
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '_' && c != '-') return "bad_request";
  return isReservedUsername(name, extra_reserved) ? "reserved_username" : "";
}

bool isPreAuthFailure(const std::string& error) {
  return !error.empty() && error != "rate_limited" && error != "session_exists";
}

std::string_view BodySecrets::view(const std::string& key) const {
  auto it = secrets.find(key);
  if (it == secrets.end()) return {};
  return {reinterpret_cast<const char*>(it->second.data()), it->second.size()};
}

BodySecrets takeSecrets(std::string& raw, std::initializer_list<std::string_view> keys) {
  struct Wipe {
    std::string& s;
    ~Wipe() { kc_secure_zero(s.data(), s.size()); }
  } wipe{raw};
  BodySecrets out;
  out.rest = raw.empty() ? json::object() : json::parse(raw);
  if (!out.rest.is_object()) return out;
  for (auto key : keys) {
    auto it = out.rest.find(std::string(key));
    if (it == out.rest.end()) continue;
    if (it->is_string()) {
      auto& v = it->get_ref<std::string&>();
      out.secrets.emplace(std::string(key), kcrypto::SecretBytes(reinterpret_cast<const uint8_t*>(v.data()), v.size()));
      kc_secure_zero(v.data(), v.size());
    }
    out.rest.erase(it);
  }
  return out;
}

std::vector<std::string> passwordPolicy(std::string_view pw, std::string_view username) {
  const auto cp = codepoints(pw);
  bool upper = false, lower_ = false, digit = false, special = false;
  for (char32_t c : cp) {
    if (c >= 'A' && c <= 'Z')
      upper = true;
    else if (c >= 'a' && c <= 'z')
      lower_ = true;
    else if (isDigit(c))
      digit = true;
    else if (c > 0x20 && c < 0x7f)  // 공백을 뺀 인쇄 가능 기호
      special = true;
  }
  std::vector<std::string> v;
  if (cp.size() < 9 || cp.size() > 64) v.push_back("length");
  if (!upper) v.push_back("upper");
  if (!lower_) v.push_back("lower");
  if (!digit) v.push_back("digit");
  if (!special) v.push_back("special");
  if (username.size() >= 3 && lower(pw).find(lower(username)) != std::string::npos) v.push_back("user_id");
  bool repeat = false, sequence = false;
  for (size_t i = 0; i + 2 < cp.size(); ++i) {
    repeat = repeat || (cp[i] == cp[i + 1] && cp[i] == cp[i + 2]);
    sequence = sequence || sequential3(cp[i], cp[i + 1], cp[i + 2]);
  }
  if (repeat) v.push_back("repeat");
  if (sequence) v.push_back("sequence");
  return v;
}

std::optional<std::string> normalizeSingleHost(std::string_view in, std::string* error) {
  auto fail = [&](const char* code) -> std::optional<std::string> {
    if (error) *error = code;
    return std::nullopt;
  };
  std::string s = lower(in);
  s.erase(0, s.find_first_not_of(" \t"));
  s.erase(s.find_last_not_of(" \t") + 1);
  if (s == "any" || s.find_first_of("/-*,") != std::string::npos) return fail("single_host_only");
  if (s.find('%') != std::string::npos) return fail("bad_request");  // 영역 id 가 붙은 링크 로컬 주소
  auto ip = parseIp(s);
  if (!ip) return fail("bad_request");
  const Ip zero{};
  Ip v4zero{};
  v4zero[10] = v4zero[11] = 0xff;
  Ip v4bcast = v4zero;
  v4bcast[12] = v4bcast[13] = v4bcast[14] = v4bcast[15] = 0xff;
  if (*ip == zero || *ip == v4zero || *ip == v4bcast) return fail("single_host_only");
  return formatIp(*ip);
}

void to_json(json& j, const SecurityPolicy& p) {
  j = {{"mgmt_idle_s", p.mgmt_idle_s},
       {"work_idle_s", p.work_idle_s},
       {"lock_mode", p.lock_mode},
       {"absolute_s", p.absolute_s},
       {"revalidate_s", p.revalidate_s},
       {"mgmt_one_per_profile", p.mgmt_one_per_profile},
       {"single_session", p.single_session},
       {"admin_password_temporary", p.admin_password_temporary},
       {"password_max_age_days", p.password_max_age_days},
       {"password_force_on_expiry", p.password_force_on_expiry}};
}

SecurityPolicy policyFrom(const json& j, const SecurityPolicy& base) {
  if (!j.is_object()) throw std::invalid_argument("보안 정책은 JSON 객체여야 한다");
  SecurityPolicy p = base;
  auto num = [&](const std::string& key, int& out, int lo, int hi) {
    const auto& v = j.at(key);
    if (!v.is_number_integer() || v.get<int64_t>() < lo || v.get<int64_t>() > hi)
      throw std::invalid_argument(key + " 는 " + std::to_string(lo) + "~" + std::to_string(hi) + " 의 정수다");
    out = v.get<int>();
  };
  auto flag = [&](const std::string& key, bool& out) {
    if (!j.at(key).is_boolean()) throw std::invalid_argument(key + " 는 true · false 다");
    out = j.at(key).get<bool>();
  };
  for (const auto& [key, v] : j.items()) {
    if (key == "mgmt_idle_s")
      num(key, p.mgmt_idle_s, 60, 600);
    else if (key == "work_idle_s")
      num(key, p.work_idle_s, 60, 600);
    else if (key == "absolute_s")
      num(key, p.absolute_s, 3600, 43200);
    else if (key == "revalidate_s")
      num(key, p.revalidate_s, 300, 600);
    else if (key == "password_max_age_days")
      num(key, p.password_max_age_days, 1, 3650);
    else if (key == "lock_mode") {
      if (!v.is_string() || (v != "screen" && v != "operation"))
        throw std::invalid_argument("lock_mode 는 screen · operation 이다");
      p.lock_mode = v.get<std::string>();
    } else if (key == "mgmt_one_per_profile")
      flag(key, p.mgmt_one_per_profile);
    else if (key == "single_session")
      flag(key, p.single_session);
    else if (key == "admin_password_temporary")
      flag(key, p.admin_password_temporary);
    else if (key == "password_force_on_expiry")
      flag(key, p.password_force_on_expiry);
    else
      throw std::invalid_argument("모르는 보안 정책 키: " + key);
  }
  return p;
}

void to_json(json& j, const MgmtTerminal& t) { j = {{"ip", t.ip}, {"label", t.label}, {"kind", t.kind}}; }

void from_json(const json& j, MgmtTerminal& t) {
  t = MgmtTerminal{};
  if (j.is_string()) {
    t.ip = j.get<std::string>();
    return;
  }
  t.ip = j.at("ip").get<std::string>();
  if (j.contains("label") && !j["label"].is_null()) t.label = j["label"].get<std::string>();
  if (j.contains("kind") && !j["kind"].is_null()) t.kind = j["kind"].get<std::string>();
}

// ---------------------------------------------------------------- AuthService

AuthService::AuthService(db::Database& db, AuthOptions opts) : db_(db), opts_(std::move(opts)) {
  const int cores = static_cast<int>(std::thread::hardware_concurrency());
  hash_max_ = opts_.hash_concurrency > 0 ? opts_.hash_concurrency : std::max(2, cores / 4);
  if (opts_.background)
    worker_ = std::thread([this] {
      std::unique_lock lk(stop_mu_);
      while (!stop_cv_.wait_for(lk, std::chrono::seconds(1), [this] { return stop_; })) {
        lk.unlock();
        try {
          sweep();
        } catch (const std::exception&) {
          // DB 가 잠시 바쁘면 다음 주기에 다시 본다.
        }
        lk.lock();
      }
    });
}

AuthService::~AuthService() {
  {
    std::lock_guard lk(stop_mu_);
    stop_ = true;
  }
  stop_cv_.notify_all();
  if (worker_.joinable()) worker_.join();
}

void AuthService::setAudit(AuditLog* audit) { audit_ = audit; }

int64_t AuthService::now() const { return opts_.now_us ? opts_.now_us() : nvr::nowUs(); }

void AuthService::run(After& after) {
  for (auto& f : after) f();
  after.clear();
}

void AuthService::auditSystem(const std::string& action, const std::string& user_id, const std::string& username,
                              const std::string& ip, const std::string& target, const std::string& reason,
                              const json& detail) {
  auto* audit = audit_.load();
  if (!audit) return;
  AuditEvent e;
  e.action = action;
  e.user_id = user_id;
  e.username = username;
  e.ip = ip;
  e.target = target;
  e.reason = reason;
  e.detail = detail;
  audit->write(e);
}

std::string AuthService::tokenHash(const std::string& token) {
  uint8_t h[32];
  check(kc_sha256(reinterpret_cast<const uint8_t*>(token.data()), token.size(), h), "kc_sha256");
  return nvr::hexEncode(h);
}

std::string AuthService::hashPassword(std::string_view pw) {
  auto salt = randomBytes(16);
  uint8_t out[32];
  check(kc_pbkdf2_sha256(reinterpret_cast<const uint8_t*>(pw.data()), pw.size(), salt.data(), salt.size(),
                         opts_.password_iterations, out, sizeof out),
        "kc_pbkdf2_sha256");
  std::string s = std::string(kHashScheme) + "$" + std::to_string(opts_.password_iterations) + "$" +
                  nvr::base64Encode(salt) + "$" + nvr::base64Encode(out);
  kc_secure_zero(out, sizeof out);
  return s;
}

bool AuthService::verifyPassword(std::string_view pw, const std::string& stored) {
  auto parts = split(stored, '$');
  if (parts.size() != 4 || parts[0] != kHashScheme) return false;
  unsigned long iter = 0;
  try {
    iter = std::stoul(parts[1]);
  } catch (...) {
    return false;
  }
  auto salt = nvr::base64Decode(parts[2]);
  auto want = nvr::base64Decode(parts[3]);
  if (!salt || !want || want->empty() || iter == 0 || iter > 100000000) return false;
  std::vector<uint8_t> got(want->size());
  if (kc_pbkdf2_sha256(reinterpret_cast<const uint8_t*>(pw.data()), pw.size(), salt->data(), salt->size(),
                       static_cast<uint32_t>(iter), got.data(), got.size()) != KC_OK)
    return false;
  uint8_t diff = 0;  // 상수 시간 비교
  for (size_t i = 0; i < got.size(); ++i) diff |= static_cast<uint8_t>(got[i] ^ (*want)[i]);
  kc_secure_zero(got.data(), got.size());
  return diff == 0;
}

// 없는 계정도 같은 반복 수의 해시를 한 번 계산하게 하는 고정 저장값
const std::string& AuthService::dummyHash() {
  std::call_once(dummy_once_, [this] { dummy_ = hashPassword(nvr::hexEncode(randomBytes(16))); });
  return dummy_;
}

bool AuthService::tryHash() {
  std::lock_guard lk(hash_mu_);
  if (hashing_ >= hash_max_) return false;
  ++hashing_;
  return true;
}

void AuthService::releaseHash() {
  std::lock_guard lk(hash_mu_);
  --hashing_;
}

bool AuthService::takeRateToken(const std::string& ip, int* retry_after_s) {
  // 서버 PC 자신(루프백)은 네트워크 무차별 대입의 경로가 아니라 세지 않는다.
  if (isLoopback(ip) || opts_.login_rate_per_min <= 0) return true;
  const double rate = opts_.login_rate_per_min;
  const int64_t t = now();
  std::lock_guard lk(rate_mu_);
  if (buckets_.size() > 10000)
    std::erase_if(buckets_, [&](const auto& kv) { return t - kv.second.at_us > 60 * kUsPerSec; });
  auto [it, fresh] = buckets_.try_emplace(ip);
  Bucket& b = it->second;
  b.tokens = fresh ? rate : std::min(rate, b.tokens + static_cast<double>(t - b.at_us) * rate / (60.0 * kUsPerSec));
  b.at_us = t;
  if (b.tokens >= 1) {
    b.tokens -= 1;
    return true;
  }
  if (retry_after_s) *retry_after_s = std::max(1, static_cast<int>((1 - b.tokens) * 60 / rate + 0.999));
  return false;
}

int64_t AuthService::lockedUntil(const std::string& user_id) {
  auto rows = db_.query("SELECT locked_until_us FROM user_lockout WHERE user_id=?", {user_id});
  if (rows.empty() || !rows[0]["locked_until_us"].is_number()) return 0;
  const int64_t until = rows[0]["locked_until_us"].get<int64_t>();
  return until > now() ? until : 0;
}

void AuthService::unlockAccount(const std::string& user_id) {
  // 행이 있을 때만 — 로그인마다 빈 삭제 항목을 oplog 에 남기지 않게
  if (!db_.query("SELECT 1 AS x FROM user_lockout WHERE user_id=?", {user_id}).empty())
    db_.remove("user_lockout", {{"user_id", user_id}});
}

int64_t AuthService::countFailure(const std::string& user_id, const std::string& username, const std::string& ip,
                                  int* remaining, After& after) {
  // 부르는 쪽(login · unlock · changePassword)의 트랜잭션 안이다 — 잠금을 따로 쥐지 않는다(커밋 훅이 잠금 밖에서 돌게)
  auto rows = db_.query("SELECT failed_count FROM user_lockout WHERE user_id=?", {user_id});
  int failed = rows.empty() || !rows[0]["failed_count"].is_number() ? 0 : rows[0]["failed_count"].get<int>();
  int64_t until = 0;
  if (++failed >= opts_.lock_threshold) {
    until = now() + int64_t{opts_.lock_minutes} * 60 * kUsPerSec;
    failed = 0;
  }
  db_.upsert("user_lockout", {{"user_id", user_id},
                              {"failed_count", failed},
                              {"locked_until_us", until},
                              {"locked_at_us", until ? nlohmann::json(now()) : nlohmann::json(nullptr)}});
  db_.exec("INSERT INTO user_login(user_id, last_failed_us, last_failed_ip) VALUES(?,?,?) ON CONFLICT(user_id) DO UPDATE SET "
           "last_failed_us=excluded.last_failed_us, last_failed_ip=excluded.last_failed_ip",
           {user_id, now(), ip});
  if (remaining) *remaining = opts_.lock_threshold - failed;
  if (until) {
    // 잠긴 계정은 세션 · Media 연결을 모두 끊는다.
    for (const auto& r : db_.query("SELECT session_id FROM sessions WHERE user_id=?", {user_id}))
      endLocked(r["session_id"].get<std::string>(), user_id, after);
    bumpPermEpoch();
    // 잠긴 계정이 관리 권한 계정인가(비활성이어도 프로파일로 본다) — 통보의 심각도
    std::vector<std::string> global;
    if (auto u = db::UserRepo(db_).get(user_id)) {
      db::RoleRepo roles(db_);
      for (const auto& rid : u->roles)
        if (auto r = roles.get(rid)) global.insert(global.end(), r->global.begin(), r->global.end());
    }
    const AccountLocked ev{user_id, username, ip, now(), until, hasMgmtPerm(global)};
    after.push_back([this, ev] {
      auditSystem("auth.lockout", "", "", ev.ip, ev.user_id, "failed=" + std::to_string(opts_.lock_threshold),
                  {{"username", ev.username}, {"locked_until_us", ev.locked_until_us}});
      notifyPrincipalChanged({ev.user_id});
      std::vector<std::function<void(const AccountLocked&)>> subs;
      {
        std::lock_guard lk(subs_mu_);
        for (const auto& [id, fn] : locked_subs_) subs.push_back(fn);
      }
      for (const auto& fn : subs) fn(ev);
    });
  }
  return until;
}

std::optional<Principal> AuthService::principalFor(const std::string& user_id) {
  db::UserRepo users(db_);
  db::RoleRepo roles(db_);
  auto u = users.get(user_id);
  if (!u || !u->enabled) return std::nullopt;
  Principal p;
  p.user_id = u->id;
  p.username = u->username;
  for (const auto& rid : u->roles) {
    auto r = roles.get(rid);
    if (!r) continue;
    for (const auto& g : r->global)
      if (std::find(p.global.begin(), p.global.end(), g) == p.global.end()) p.global.push_back(g);
    p.profiles.push_back(std::move(*r));
  }
  return p;
}

// 세션 행을 지운다(잠금을 쥔 채). 알림은 after 로 미룬다 — 구독자가 다른 잠금을 쥐고 AuthService 를 부르는 스레드와
// 서로 기다리지 않게.
void AuthService::endLocked(const std::string& session_id, const std::string& user_id, After& after, const char* why) {
  const auto h = db_.query("SELECT token_hash FROM sessions WHERE session_id=?", {session_id});
  if (!h.empty() && h[0]["token_hash"].is_string()) {
    const int64_t t = now();
    std::lock_guard lk(reuse_mu_);
    if (ended_.size() >= kEndedMax)
      std::erase_if(ended_, [&](const auto& kv) { return t - kv.second.second > 43200 * kUsPerSec; });
    if (ended_.size() >= kEndedMax) ended_.clear();
    ended_[h[0]["token_hash"].get<std::string>()] = {why, t};
  }
  db_.remove("sessions", {{"session_id", session_id}});
  db_.exec("DELETE FROM session_activity WHERE session_id=?", {session_id});
  after.push_back([this, session_id, user_id] { emit(session_id, user_id, SessionState::ended); });
}

namespace {
constexpr const char* kSessionSelect =
    "SELECT s.session_id, s.token_hash, s.user_id, s.kind, s.created_us, s.absolute_until_us, s.ip, s.locked_us, "
    "COALESCE(a.state, CASE WHEN s.locked_us IS NULL THEN 'active' ELSE 'locked' END) AS state, "
    "COALESCE(a.last_activity_us, s.created_us) AS last_activity_us, "
    "a.session_id AS has_activity FROM sessions s LEFT JOIN session_activity a ON a.session_id = s.session_id ";
}

std::optional<Principal> AuthService::evaluate(const json& row, const SecurityPolicy& pol, int64_t t, Touch touch,
                                               bool seen, After& after) {
  const auto sid = row["session_id"].get<std::string>();
  const auto uid = row["user_id"].get<std::string>();
  const auto kind = row["kind"].get<std::string>();
  const auto ip = row["ip"].is_string() ? row["ip"].get<std::string>() : std::string();
  const int64_t idle_us = int64_t{kind == "mgmt" ? pol.mgmt_idle_s : pol.work_idle_s} * kUsPerSec;
  std::string state = row["state"].get<std::string>();
  int64_t last_activity = row["last_activity_us"].get<int64_t>();
  int64_t locked_us = row["locked_us"].is_number() ? row["locked_us"].get<int64_t>() : 0;

  auto timeout = [&](const char* reason) -> std::optional<Principal> {
    endLocked(sid, uid, after, "expired");
    after.push_back([this, sid, uid, ip, reason] { auditSystem("session.timeout", uid, "", ip, sid, reason); });
    return std::nullopt;
  };
  if (t >= row["absolute_until_us"].get<int64_t>()) return timeout("absolute");
  if (state == "active" && t - last_activity > idle_us) {
    // 잠긴 시각은 유휴가 끝난 때다(판정이 늦어도 관리 세션의 종료 시각이 밀리지 않게).
    state = "locked";
    locked_us = last_activity + idle_us;
    db_.upsert("sessions", {{"session_id", sid}, {"locked_us", locked_us}});
    after.push_back([this, sid, uid, ip] {
      auditSystem("session.lock", uid, "", ip, sid, "idle");
      emit(sid, uid, SessionState::locked);
    });
  }
  // 관리 세션은 잠긴 채로 유휴 시간만큼 더 지나면 끝낸다. 업무 세션은 절대 시간까지 둔다.
  if (state == "locked" && kind == "mgmt" && t - locked_us > idle_us) return timeout("idle");
  auto p = principalFor(uid);
  if (!p) {
    endLocked(sid, uid, after);
    return std::nullopt;
  }
  if (touch == Touch::Activity && state == "active") last_activity = t;
  if (seen || state != row["state"].get<std::string>() || row["has_activity"].is_null())
    db_.exec("INSERT INTO session_activity(session_id, state, last_activity_us, last_seen_us) VALUES(?,?,?,?) "
             "ON CONFLICT(session_id) DO UPDATE SET state=excluded.state, last_activity_us=excluded.last_activity_us"
             + std::string(seen ? ", last_seen_us=excluded.last_seen_us" : ""),
             {sid, state, last_activity, t});
  auto u = db_.query("SELECT must_change_password, password_changed_us FROM users WHERE id=?", {uid});
  p->session_id = sid;
  p->session_kind = kind;
  p->token_hash = row["token_hash"].get<std::string>();
  p->locked = state == "locked";
  p->lock_mode = kind == "mgmt" ? "screen" : pol.lock_mode;
  p->absolute_until_us = row["absolute_until_us"].get<int64_t>();
  if (!u.empty()) {
    const bool must = u[0]["must_change_password"].is_number() && u[0]["must_change_password"].get<int64_t>() != 0;
    const int64_t changed = u[0]["password_changed_us"].is_number() ? u[0]["password_changed_us"].get<int64_t>() : 0;
    const bool expired = changed > 0 && t - changed > int64_t{pol.password_max_age_days} * 86400 * kUsPerSec;
    p->must_change_password = must || (pol.password_force_on_expiry && expired);
  }
  p->must_rename = opts_.certified && isReservedUsername(p->username, opts_.reserved_names);
  return p;
}

LoginResult AuthService::login(const LoginAttempt& a) {
  LoginResult out;
  auto fail = [&](const char* code, json details = nullptr) {
    out.error = code;
    out.details = std::move(details);
    return std::move(out);
  };
  const std::string ip = normalizeSingleHost(a.ip).value_or(a.ip);
  int retry = 0;
  if (!takeRateToken(ip, &retry)) return fail("rate_limited", {{"retry_after_s", retry}});

  db::UserRepo users(db_);
  auto u = users.findByUsername(a.user);
  bool ok = false;
  {
    if (!tryHash()) return fail("rate_limited", {{"retry_after_s", 1}});
    struct Release {
      AuthService* s;
      ~Release() { s->releaseHash(); }
    } release{this};
    // 없는 계정 · 해시 없는 계정도 같은 반복 수로 한 번 계산해 응답 시간이 계정 존재를 드러내지 않게 한다.
    const std::string stored = u ? users.passwordHash(u->id) : std::string();
    ok = verifyPassword(a.password, stored.empty() ? dummyHash() : stored) && !stored.empty();
  }

  After after;
  struct RunAfter {
    AuthService* s;
    After& a;
    ~RunAfter() { s->run(a); }
  } run_after{this, after};
  // 잠금을 쥔 채 쓰지 않고 바깥 트랜잭션 하나로 — 보안 쓰기의 커밋 훅(반동기)이 잠금 밖에서 돈다(카드 A)
  LoginResult result;
  try {
  db_.transaction([&](db::Database&) { result = [&]() -> LoginResult {
  const int64_t t = now();
  if (!u) {
    // 없는 계정도 남은 횟수 · 잠금이 있는 계정과 같게 센다. 감사의 진짜 사유는 unknown_user 다.
    out.reason = "unknown_user";
    std::lock_guard rl(rate_mu_);
    if (unknown_failures_.size() > 4096) unknown_failures_.clear();
    auto& [count, until] = unknown_failures_[lower(a.user)];
    if (until > t) return fail("account_locked", {{"locked_until_us", until}});
    if (++count >= opts_.lock_threshold) {
      count = 0;
      until = t + int64_t{opts_.lock_minutes} * 60 * kUsPerSec;
      return fail("account_locked", {{"locked_until_us", until}});
    }
    return fail("invalid_credentials", {{"remaining", opts_.lock_threshold - count}});
  }
  // 잠긴 동안에는 맞는 비밀번호도 받지 않는다.
  if (int64_t until = lockedUntil(u->id)) return fail("account_locked", {{"locked_until_us", until}});
  if (!ok) {
    int remaining = 0;
    if (int64_t until = countFailure(u->id, u->username, ip, &remaining, after))
      return fail("account_locked", {{"locked_until_us", until}});
    return fail("invalid_credentials", {{"remaining", remaining}});
  }
  if (!u->enabled) return fail("account_disabled");
  unlockAccount(u->id);
  auto p = principalFor(u->id);
  if (!p) return fail("account_disabled");

  // 관리 · 업무 단말 IP(비밀번호를 맞힌 뒤에만 본다 — IP 거부로 계정 종류를 드러내지 않게)
  const bool mgmt = hasMgmtPerm(p->global);
  if (mgmt && !mgmtTerminalAllows(mgmtTerminals(), ip, auditOnly(p->global))) return fail("mgmt_ip_not_registered");
  if (!allowedIpsOk(p->profiles, ip)) return fail("ip_not_allowed");

  // 세션 수. 끝난 세션을 먼저 걸러 낸 뒤 센다.
  const auto pol = policy();
  std::vector<json> live;
  for (const auto& r : db_.query(std::string(kSessionSelect) + "WHERE s.user_id=? ORDER BY s.created_us", {u->id}))
    if (evaluate(r, pol, t, Touch::None, false, after)) live.push_back(r);
  std::vector<json> conflicts;
  if (int limit = sessionLimit(p->profiles, mgmt, pol); limit > 0 && static_cast<int>(live.size()) >= limit)
    conflicts.assign(live.begin(), live.begin() + static_cast<std::ptrdiff_t>(live.size() - limit + 1));
  if (mgmt && pol.mgmt_one_per_profile) {
    // 같은 관리 프로파일을 쓰는 다른 계정의 세션
    for (const auto& prof : p->profiles) {
      if (!hasMgmtPerm(prof.global)) continue;
      for (const auto& r : db_.query(std::string(kSessionSelect) +
                                         "WHERE s.user_id<>? AND s.user_id IN (SELECT user_id FROM user_roles "
                                         "WHERE role_id=?)",
                                     {u->id, prof.id}))
        if (evaluate(r, pol, t, Touch::None, false, after) &&
            std::none_of(conflicts.begin(), conflicts.end(), [&](const json& c) { return c["session_id"] == r["session_id"]; }))
          conflicts.push_back(r);
    }
  }
  if (!conflicts.empty()) {
    if (!a.force) {
      const auto& last = conflicts.back();
      return fail("session_exists", {{"since_us", last["created_us"]}, {"ip", last["ip"]}});
    }
    for (const auto& c : conflicts) {
      out.replaced.push_back(c["session_id"].get<std::string>());
      endLocked(c["session_id"].get<std::string>(), c["user_id"].get<std::string>(), after);
    }
  }

  auto raw = randomBytes(32);
  out.token = nvr::hexEncode(raw);
  kc_secure_zero(raw.data(), raw.size());
  raw = randomBytes(32);
  out.resume_secret = nvr::hexEncode(raw);
  kc_secure_zero(raw.data(), raw.size());
  const std::string sid = nvr::Uuid::generate().str();
  const std::string kind = mgmt ? "mgmt" : "work";
  const int64_t epoch = permEpoch();
  db_.upsert("sessions", {{"session_id", sid},
                          {"token_hash", tokenHash(out.token)},
                          {"resume_hash", tokenHash(out.resume_secret)},
                          {"user_id", u->id},
                          {"kind", kind},
                          {"created_us", t},
                          {"absolute_until_us", t + int64_t{pol.absolute_s} * kUsPerSec},
                          {"epoch_issued", db_.epoch()},
                          {"ip", ip}});
  db_.exec("INSERT INTO session_activity(session_id, state, last_activity_us, last_seen_us, perm_epoch_seen) "
           "VALUES(?, 'active', ?, ?, ?)",
           {sid, t, t, epoch});
  // 마지막 로그인(S12 사용자 목록) — 세션 행은 끝나면 지워지므로 따로 둔다
  db_.exec("INSERT INTO user_login(user_id, last_login_us, last_login_ip) VALUES(?,?,?) ON CONFLICT(user_id) DO UPDATE SET "
           "last_login_us=excluded.last_login_us, last_login_ip=excluded.last_login_ip",
           {u->id, t, ip});
  auto rows = db_.query(std::string(kSessionSelect) + "WHERE s.session_id=?", {sid});
  auto full = evaluate(rows.at(0), pol, t, Touch::None, false, after);
  out.principal = std::move(*full);
  auto changed = db_.query("SELECT password_changed_us FROM users WHERE id=?", {u->id});
  const int64_t changed_us =
      !changed.empty() && changed[0]["password_changed_us"].is_number() ? changed[0]["password_changed_us"].get<int64_t>() : 0;
  out.password_expired = changed_us > 0 && t - changed_us > int64_t{pol.password_max_age_days} * 86400 * kUsPerSec;
  return out;
  }(); });
  } catch (const db::ReplicationPending&) {
    // 로컬엔 이미 커밋됐다. 실패 길(계수 · 잠금)은 원래 결과 그대로 — 504 가 계정 존재를 드러내지 않게(리뷰2 M1).
    if (!result) return result;
    // 성공 길: 토큰을 건네지 못하므로 그 세션을 지운다 — 고아 세션이 session_limit 에 세어지지 않게(리뷰2 MINOR ①)
    try {
      for (const auto& r : db_.query("SELECT session_id FROM sessions WHERE token_hash=?", {tokenHash(result.token)}))
        db_.remove("sessions", {{"session_id", r["session_id"]}});
    } catch (const db::ReplicationPending&) {
    }
    throw;
  }
  return result;
}

LoginResult AuthService::resume(const std::string& token, std::string_view resume_secret, const std::string& ip) {
  LoginResult out;
  auto fail = [&](const char* code, json details = nullptr) {
    out.error = code;
    out.details = std::move(details);
    return std::move(out);
  };
  int retry = 0;
  if (!takeRateToken(normalizeSingleHost(ip).value_or(ip), &retry)) return fail("rate_limited", {{"retry_after_s", retry}});
  const std::string old_hash = tokenHash(token);
  After after;
  struct RunAfter {
    AuthService* s;
    After& a;
    ~RunAfter() { s->run(a); }
  } run_after{this, after};
  LoginResult result;
  db_.transaction([&](db::Database&) { result = [&]() -> LoginResult {
    const int64_t t = now();
    auto rows = db_.query("SELECT session_id, resume_hash FROM sessions WHERE token_hash=?", {old_hash});
    if (rows.empty()) return fail(tokenRejectReason(old_hash) == "unknown" ? "session_unknown" : "session_revoked");
    // 틀린 secret 은 모르는 세션과 같게(토큰만 가진 쪽에 세션이 있다고 알리지 않는다)
    if (!rows[0]["resume_hash"].is_string() || rows[0]["resume_hash"].get<std::string>() != tokenHash(std::string(resume_secret)))
      return fail("session_unknown");
    const auto sid = rows[0]["session_id"].get<std::string>();
    const auto pol = policy();
    // 유휴는 재개 시각부터 — 승격한 노드처럼 노드 로컬 활동 기록이 없거나 옛 값이어도(잠긴 세션은 잠긴 채 · locked_us 그대로)
    db_.exec("INSERT INTO session_activity(session_id, state, last_activity_us, last_seen_us, perm_epoch_seen) "
             "SELECT session_id, CASE WHEN locked_us IS NULL THEN 'active' ELSE 'locked' END, ?, ?, ? FROM sessions "
             "WHERE session_id=? ON CONFLICT(session_id) DO UPDATE SET state=excluded.state, "
             "last_activity_us=excluded.last_activity_us, last_seen_us=excluded.last_seen_us",
             {t, t, permEpoch(), sid});
    auto now_rows = db_.query(std::string(kSessionSelect) + "WHERE s.session_id=?", {sid});
    auto p = evaluate(now_rows.at(0), pol, t, Touch::None, false, after);
    if (!p) return fail("session_revoked");  // 절대 만료 · 계정 없음 — evaluate 가 끝냈다
    auto raw = randomBytes(32);
    out.token = nvr::hexEncode(raw);
    raw = randomBytes(32);
    out.resume_secret = nvr::hexEncode(raw);
    kc_secure_zero(raw.data(), raw.size());
    // 같은 세션 — 토큰 · secret 만 바꾼다(복제된다, 옛 토큰은 이로써 못 쓴다). 세션 수는 다시 세지 않는다.
    db_.upsert("sessions", {{"session_id", sid}, {"token_hash", tokenHash(out.token)}, {"resume_hash", tokenHash(out.resume_secret)}});
    p->token_hash = tokenHash(out.token);
    out.principal = std::move(*p);
    return out;
  }(); });
  return result;
}

std::optional<std::pair<std::string, Principal>> AuthService::login(const std::string& user,
                                                                    const std::string& password,
                                                                    const std::string& ip, std::string* error_code) {
  auto r = login(LoginAttempt{user, password, ip, false});
  if (error_code) *error_code = r.error;
  if (!r) return std::nullopt;
  return std::make_pair(std::move(r.token), std::move(r.principal));
}

std::optional<Principal> AuthService::validate(const std::string& token, Touch touch) {
  if (token.empty()) return std::nullopt;
  return validateHash(tokenHash(token), touch);
}

std::optional<Principal> AuthService::validateHash(const std::string& h, Touch touch) {
  After after;
  std::optional<Principal> p;
  db_.transaction([&](db::Database&) {
    auto rows = db_.query(std::string(kSessionSelect) + "WHERE s.token_hash=?", {h});
    if (!rows.empty()) p = evaluate(rows[0], policy(), now(), touch, true, after);
  });
  run(after);
  return p;
}

std::optional<Principal> AuthService::validateSession(const std::string& session_id) {
  After after;
  std::optional<Principal> p;
  db_.transaction([&](db::Database&) {
    auto rows = db_.query(std::string(kSessionSelect) + "WHERE s.session_id=?", {session_id});
    if (!rows.empty()) p = evaluate(rows[0], policy(), now(), Touch::None, true, after);
  });
  run(after);
  return p;
}

void AuthService::sweep() {
  After after;
  db_.transaction([&](db::Database&) {
    const auto pol = policy();
    const int64_t t = now();
    for (const auto& r : db_.query(kSessionSelect)) evaluate(r, pol, t, Touch::None, false, after);
  });
  run(after);
  flushTokenReuse(false);
}

void AuthService::logout(const std::string& token) {
  if (token.empty()) return;
  After after;
  db_.transaction([&](db::Database&) {
    for (const auto& r : db_.query("SELECT session_id, user_id FROM sessions WHERE token_hash=?", {tokenHash(token)}))
      endLocked(r["session_id"].get<std::string>(), r["user_id"].get<std::string>(), after);
  });
  run(after);
}

void AuthService::endSession(const std::string& session_id, const std::string& reason) {
  After after;
  db_.transaction([&](db::Database&) {
    for (const auto& r : db_.query("SELECT user_id, ip FROM sessions WHERE session_id=?", {session_id})) {
      db_.upsert("sessions", {{"session_id", session_id}, {"revoke_reason", reason}});
      endLocked(session_id, r["user_id"].get<std::string>(), after);
    }
  });
  run(after);
}

void AuthService::dropSessions(const std::string& user_id, const std::string& except_session) {
  After after;
  db_.transaction([&](db::Database&) {
    for (const auto& r : db_.query("SELECT session_id FROM sessions WHERE user_id=?", {user_id}))
      if (r["session_id"] != except_session) endLocked(r["session_id"].get<std::string>(), user_id, after);
  });
  run(after);
}

std::vector<std::string> AuthService::activeUsers() {
  std::vector<std::string> out;
  for (const auto& r : db_.query("SELECT DISTINCT user_id FROM sessions")) out.push_back(r["user_id"].get<std::string>());
  return out;
}

bool AuthService::lock(const std::string& token) {
  After after;
  bool found = false;
  db_.transaction([&](db::Database&) {
    for (const auto& r : db_.query(std::string(kSessionSelect) + "WHERE s.token_hash=?", {tokenHash(token)})) {
      found = true;
      if (r["state"] == "locked") continue;
      const auto sid = r["session_id"].get<std::string>(), uid = r["user_id"].get<std::string>();
      db_.upsert("sessions", {{"session_id", sid}, {"locked_us", now()}});
      db_.exec("INSERT INTO session_activity(session_id, state, last_activity_us, last_seen_us) VALUES(?, 'locked', ?, ?) "
               "ON CONFLICT(session_id) DO UPDATE SET state='locked'",
               {sid, now(), now()});
      after.push_back([this, sid, uid] { emit(sid, uid, SessionState::locked); });
    }
  });
  run(after);
  return found;
}

AuthCheck AuthService::unlock(const std::string& token, std::string_view password) {
  auto rows = db_.query("SELECT session_id, user_id, ip, locked_us FROM sessions WHERE token_hash=?", {tokenHash(token)});
  if (rows.empty()) return {"unauthorized", nullptr};
  const auto sid = rows[0]["session_id"].get<std::string>(), uid = rows[0]["user_id"].get<std::string>();
  const bool session_locked = !rows[0]["locked_us"].is_null();
  const auto ip = rows[0]["ip"].is_string() ? rows[0]["ip"].get<std::string>() : std::string();
  auto u = db::UserRepo(db_).get(uid);
  if (!u) return {"unauthorized", nullptr};
  if (!tryHash()) return {"rate_limited", {{"retry_after_s", 1}}};
  const bool ok = verifyPassword(password, db::UserRepo(db_).passwordHash(uid));
  releaseHash();
  After after;
  AuthCheck out;
  db_.transaction([&](db::Database&) {
    if (int64_t until = lockedUntil(uid)) {
      out = {"account_locked", {{"locked_until_us", until}}};
    } else if (!ok) {
      int remaining = 0;
      if (int64_t locked = countFailure(uid, u->username, ip, &remaining, after))
        out = {"account_locked", {{"locked_until_us", locked}}};
      else
        out = {"invalid_credentials", {{"remaining", remaining}}};
    } else {
      unlockAccount(uid);
      // 잠긴 세션일 때만 — 재인증(설정 복원 등)마다 빈 바뀜 항목을 oplog 에 남기지 않게(카드 A 뒤 sessions 가 복제된다)
      if (session_locked) db_.upsert("sessions", {{"session_id", sid}, {"locked_us", nullptr}});
      db_.exec("UPDATE session_activity SET state='active', last_activity_us=? WHERE session_id=?", {now(), sid});
      after.push_back([this, sid, uid] { emit(sid, uid, SessionState::active); });
    }
  });
  run(after);
  return out;
}

std::vector<std::string> AuthService::passwordViolations(const std::string& user_id, const std::string& username,
                                                         std::string_view pw) {
  auto v = passwordPolicy(pw, username);
  std::vector<std::string> recent;
  for (const auto& r : db_.query("SELECT hash FROM password_history WHERE user_id=? ORDER BY created_us DESC LIMIT ?",
                                 {user_id, static_cast<int64_t>(kHistoryKeep)}))
    recent.push_back(r["hash"].get<std::string>());
  // 이력이 생기기 전에 만든 계정은 지금 해시만 본다.
  if (recent.empty() && !user_id.empty()) recent.push_back(db::UserRepo(db_).passwordHash(user_id));
  for (const auto& h : recent)
    if (!h.empty() && verifyPassword(pw, h)) {
      v.push_back("reuse");
      break;
    }
  return v;
}

void AuthService::setPassword(const std::string& user_id, std::string_view pw, bool must_change) {
  const std::string h = hashPassword(pw);
  db_.transaction([&](db::Database& d) {
    db::UserRepo(d).setPassword(user_id, h, must_change);
    d.upsert("password_history", {{"user_id", user_id}, {"hash", h}, {"created_us", now()}});
    // 남길 수 밖의 오래된 이력 — 복제 키(user_id, created_us)로 지운다(oplog 에 남게)
    for (const auto& r : d.query("SELECT created_us FROM password_history WHERE user_id=? ORDER BY created_us DESC, rowid DESC "
                                 "LIMIT -1 OFFSET ?",
                                 {user_id, static_cast<int64_t>(kHistoryKeep)}))
      d.remove("password_history", {{"user_id", user_id}, {"created_us", r["created_us"]}});
  });
}

AuthCheck AuthService::changePassword(const std::string& user_id, std::string_view old_pw, std::string_view new_pw,
                                      const std::string& except_session) {
  auto u = db::UserRepo(db_).get(user_id);
  if (!u) return {"invalid_credentials", {{"remaining", 0}}};
  if (!tryHash()) return {"rate_limited", {{"retry_after_s", 1}}};
  const bool ok = verifyPassword(old_pw, db::UserRepo(db_).passwordHash(user_id));
  releaseHash();
  After after;
  AuthCheck out;
  db_.transaction([&](db::Database&) {
    if (int64_t until = lockedUntil(user_id)) {
      out = {"account_locked", {{"locked_until_us", until}}};
    } else if (!ok) {
      int remaining = 0;
      if (int64_t locked = countFailure(user_id, u->username, "", &remaining, after))
        out = {"account_locked", {{"locked_until_us", locked}}};
      else
        out = {"invalid_credentials", {{"remaining", remaining}}};
    } else {
      unlockAccount(user_id);
    }
  });
  run(after);
  if (!out) return out;
  if (auto v = passwordViolations(user_id, u->username, new_pw); !v.empty()) return {"weak_password", {{"violations", v}}};
  setPassword(user_id, new_pw, false);
  dropSessions(user_id, except_session);
  return out;
}

bool AuthService::changePassword(const std::string& user_id, std::string_view old_pw, std::string_view new_pw,
                                 std::string* error_code) {
  auto r = changePassword(user_id, old_pw, new_pw, std::string());
  if (error_code) *error_code = r.error;
  return static_cast<bool>(r);
}

namespace {

void createAdmin(AuthService& auth, db::Database& db, const std::string& username, std::string_view password,
                 bool must_change) {
  db::UserRepo users(db);
  db.transaction([&](db::Database&) {
    if (!users.empty()) return;
    if (auto v = passwordPolicy(password, username); !v.empty())
      throw std::invalid_argument("초기 관리자 비밀번호가 조합 규칙을 어긴다: " + json(v).dump());
    dto::User admin;
    admin.id = nvr::Uuid::generate().str();
    admin.username = username;
    admin.display_name = "관리자";
    admin.roles = {kSysadminRole};
    users.put(admin, std::nullopt);
    auth.setPassword(admin.id, password, must_change);
  });
}

}  // namespace

void AuthService::bootstrapAdmin(const std::string& username, std::string_view password, bool must_change) {
  if (auto why = usernameViolation(username); !why.empty())
    throw std::invalid_argument("bootstrap.admin_username 이 계정 이름 규칙을 어긴다(" + why + "): " + username);
  createAdmin(*this, db_, username, password, must_change);
}

void AuthService::bootstrapAdmin(std::string_view password) { createAdmin(*this, db_, "admin", password, false); }

std::string AuthService::usernameViolation(std::string_view name) const {
  return auth::usernameViolation(name, opts_.reserved_names);
}

std::vector<std::string> AuthService::reportReservedNames() {
  std::vector<std::string> out;
  for (const auto& u : db::UserRepo(db_).list()) {
    if (!isReservedUsername(u.username, opts_.reserved_names)) continue;
    out.push_back(u.username);
    nvr::log::json({{"level", "warn"},
                    {"event", "account.reserved_name_in_use"},
                    {"user", u.username},
                    {"must_rename", opts_.certified}});
    auditSystem("account.reserved_name_in_use", "", "", "", u.id, opts_.certified ? "must_rename" : "warn",
                {{"username", u.username}});
  }
  return out;
}

SecurityPolicy AuthService::policy() {
  auto j = db::SettingsRepo(db_).get("security_policy");
  if (!j) return {};
  try {
    return policyFrom(*j, SecurityPolicy{});
  } catch (const std::exception&) {
    return {};  // 손으로 고쳐 깨진 값은 기본값으로 둔다(PUT 은 검사한 값만 쓴다)
  }
}

void AuthService::setPolicy(const SecurityPolicy& p) { db::SettingsRepo(db_).put("security_policy", p); }

std::vector<MgmtTerminal> AuthService::mgmtTerminals() {
  std::vector<MgmtTerminal> out;
  auto j = db::SettingsRepo(db_).get("mgmt_terminals");
  if (!j || !j->is_array()) return out;
  for (const auto& e : *j) {
    try {
      out.push_back(e.get<MgmtTerminal>());
    } catch (const json::exception&) {
    }
  }
  return out;
}

void AuthService::setMgmtTerminals(const std::vector<MgmtTerminal>& list) {
  std::vector<MgmtTerminal> clean;
  for (auto t : list) {
    std::string err;
    auto ip = normalizeSingleHost(t.ip, &err);
    if (!ip) throw std::invalid_argument(err);
    if (t.kind != "admin" && t.kind != "readonly") throw std::invalid_argument("bad_request");
    t.ip = *ip;
    auto same = std::find_if(clean.begin(), clean.end(), [&](const MgmtTerminal& c) { return c.ip == t.ip; });
    if (same != clean.end())
      *same = t;
    else
      clean.push_back(t);
  }
  db::SettingsRepo(db_).put("mgmt_terminals", clean);
}

std::string AuthService::addMgmtTerminal(const std::string& ip, const std::string& label, const std::string& kind) {
  auto list = mgmtTerminals();
  list.push_back({ip, label, kind});
  try {
    db_.transaction([&](db::Database&) {
      setMgmtTerminals(list);
      bumpPermEpoch();
    });
  } catch (const std::invalid_argument& e) {
    return e.what();
  }
  return {};
}

std::string AuthService::removeMgmtTerminal(const std::string& ip) {
  std::string err;
  auto norm = normalizeSingleHost(ip, &err);
  if (!norm) return err;
  auto list = mgmtTerminals();
  if (!std::erase_if(list, [&](const MgmtTerminal& t) { return t.ip == *norm; })) return "not_found";
  db_.transaction([&](db::Database&) {
    setMgmtTerminals(list);
    bumpPermEpoch();
  });
  return {};
}

bool AuthService::mgmtTerminalAllows(const std::vector<MgmtTerminal>& list, const std::string& ip, bool audit_only) {
  const auto norm = normalizeSingleHost(ip).value_or(ip);
  return std::any_of(list.begin(), list.end(), [&](const MgmtTerminal& t) {
    return t.ip == norm && (t.kind == "admin" || (audit_only && t.kind == "readonly"));
  });
}

int64_t AuthService::permEpoch() {
  auto j = db::SettingsRepo(db_).get("perm_epoch");
  return j && j->is_number_integer() ? j->get<int64_t>() : 0;
}

int64_t AuthService::bumpPermEpoch() {
  int64_t v = 0;
  db_.transaction([&](db::Database& d) {
    v = permEpoch() + 1;
    db::SettingsRepo(d).put("perm_epoch", v);
  });
  return v;
}

int AuthService::subscribePrincipalChanged(std::function<void(const std::vector<std::string>&)> fn) {
  std::lock_guard lk(subs_mu_);
  principal_subs_[next_sub_] = std::move(fn);
  return next_sub_++;
}

int AuthService::subscribeSessionState(
    std::function<void(const std::string&, const std::string&, SessionState)> fn) {
  std::lock_guard lk(subs_mu_);
  session_subs_[next_sub_] = std::move(fn);
  return next_sub_++;
}

int AuthService::subscribeAccountLocked(std::function<void(const AccountLocked&)> fn) {
  std::lock_guard lk(subs_mu_);
  locked_subs_[next_sub_] = std::move(fn);
  return next_sub_++;
}

void AuthService::unsubscribe(int id) {
  std::lock_guard lk(subs_mu_);
  principal_subs_.erase(id);
  session_subs_.erase(id);
  locked_subs_.erase(id);
}

std::string AuthService::tokenRejectReason(const std::string& token_hash) {
  std::lock_guard lk(reuse_mu_);
  auto it = ended_.find(token_hash);
  return it == ended_.end() ? "unknown" : it->second.first;
}

namespace {

AuditEvent reuseEvent(const std::string& ip, const std::string& token_hash, const std::string& reason, json detail) {
  AuditEvent e;
  e.action = "auth.token_reuse";
  e.ip = ip;
  e.target = token_hash.substr(0, 8);
  e.result = "denied";
  e.reason = reason;
  detail["token_hash"] = e.target;
  e.detail = std::move(detail);
  return e;
}

// 상한을 넘겨 행을 만들지 않은 모르는 토큰 요청의 묶음(토큰 해시 없음 — 여러 토큰이다).
AuditEvent unknownSummary(const std::string& ip, int count, int64_t from_us) {
  return reuseEvent(ip, "", "unknown", {{"count", count}, {"from_us", from_us}, {"to_us", from_us + kReuseWindowUs}});
}

}  // namespace

void AuthService::auditTokenReuse(const std::string& token_hash, const std::string& ip) {
  const std::string reason = tokenRejectReason(token_hash);
  const int64_t t = now();
  const std::string key = ip + '\x1f' + token_hash;
  std::vector<AuditEvent> out;
  {
    std::lock_guard lk(reuse_mu_);
    auto it = reuse_.find(key);
    if (it != reuse_.end() && t - it->second.start_us < kReuseWindowUs) {
      ++it->second.suppressed;
      return;
    }
    if (it != reuse_.end() && it->second.suppressed > 0)
      out.push_back(reuseEvent(ip, token_hash, it->second.reason,
                               {{"count", it->second.suppressed},
                                {"from_us", it->second.start_us},
                                {"to_us", it->second.start_us + kReuseWindowUs}}));
    // 끝난 세션의 토큰(revoked · expired)은 실제 재사용 시도라 상한을 두지 않는다 — 모르는 토큰만 IP 당 센다.
    if (reason == "unknown") {
      if (unknown_ips_.size() > 4096) unknown_ips_.clear();
      auto& w = unknown_ips_[ip];
      if (t - w.start_us >= kReuseWindowUs) {
        if (w.suppressed > 0) out.push_back(unknownSummary(ip, w.suppressed, w.start_us));
        w = UnknownWindow{t, 0, 0};
      }
      if (w.rows >= kUnknownRowsPerIp) {
        ++w.suppressed;
        return;
      }
      ++w.rows;
    }
    if (reuse_.size() > 4096) reuse_.clear();  // 흩뿌린 토큰으로 표를 키우지 못하게(묶음 횟수만 잃는다)
    reuse_[key] = ReuseBundle{t, 0, reason};
  }
  out.push_back(reuseEvent(ip, token_hash, reason, {{"count", 1}}));
  if (auto* audit = audit_.load())
    for (const auto& e : out) audit->write(e);
}

void AuthService::flushTokenReuse(bool all) {
  const int64_t t = now();
  std::vector<AuditEvent> out;
  {
    std::lock_guard lk(reuse_mu_);
    for (auto it = reuse_.begin(); it != reuse_.end();) {
      if (!all && t - it->second.start_us < kReuseWindowUs) {
        ++it;
        continue;
      }
      if (it->second.suppressed > 0) {
        const auto sep = it->first.find('\x1f');
        out.push_back(reuseEvent(it->first.substr(0, sep), it->first.substr(sep + 1), it->second.reason,
                                 {{"count", it->second.suppressed},
                                  {"from_us", it->second.start_us},
                                  {"to_us", it->second.start_us + kReuseWindowUs}}));
      }
      it = reuse_.erase(it);
    }
    for (auto it = unknown_ips_.begin(); it != unknown_ips_.end();) {
      if (!all && t - it->second.start_us < kReuseWindowUs) {
        ++it;
        continue;
      }
      if (it->second.suppressed > 0) out.push_back(unknownSummary(it->first, it->second.suppressed, it->second.start_us));
      it = unknown_ips_.erase(it);
    }
  }
  if (auto* audit = audit_.load())
    for (const auto& e : out) audit->write(e);
}

void AuthService::notifyPrincipalChanged(const std::vector<std::string>& user_ids) {
  std::vector<std::function<void(const std::vector<std::string>&)>> subs;
  {
    std::lock_guard lk(subs_mu_);
    for (const auto& [id, fn] : principal_subs_) subs.push_back(fn);
  }
  for (const auto& fn : subs) fn(user_ids);
}

void AuthService::emit(const std::string& session_id, const std::string& user_id, SessionState s) {
  std::vector<std::function<void(const std::string&, const std::string&, SessionState)>> subs;
  {
    std::lock_guard lk(subs_mu_);
    for (const auto& [id, fn] : session_subs_) subs.push_back(fn);
  }
  for (const auto& fn : subs) fn(session_id, user_id, s);
}

}  // namespace nvr::server::auth
