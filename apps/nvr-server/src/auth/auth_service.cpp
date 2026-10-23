#include <kcrypto/kcrypto.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <stdexcept>

#include "auth/auth.h"
#include "db/repos.h"
#include "nvrcore/encoding.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"

namespace nvr::server::auth {

namespace {

constexpr const char* kHashScheme = "pbkdf2-sha256";
constexpr int64_t kUsPerSec = 1000000;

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

std::optional<uint32_t> parseIpv4(std::string_view s) {
  unsigned a, b, c, d;
  char tail;
  std::string str(s);
  if (std::sscanf(str.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) != 4 || a > 255 || b > 255 || c > 255 ||
      d > 255)
    return std::nullopt;
  return (a << 24) | (b << 16) | (c << 8) | d;
}

// 항목은 정확한 주소 또는 IPv4 CIDR("10.0.0.0/8")
bool ipMatches(const std::string& entry, std::string ip) {
  if (ip.rfind("::ffff:", 0) == 0) ip = ip.substr(7);  // IPv4 대응 IPv6 주소
  if (entry == ip) return true;
  auto slash = entry.find('/');
  if (slash == std::string::npos) return false;
  auto net = parseIpv4(std::string_view(entry).substr(0, slash));
  auto addr = parseIpv4(ip);
  int bits = std::atoi(entry.c_str() + slash + 1);
  if (!net || !addr || bits < 0 || bits > 32) return false;
  uint32_t mask = bits == 0 ? 0 : ~uint32_t{0} << (32 - bits);
  return (*net & mask) == (*addr & mask);
}

// 프로파일은 서로 OR 로 더해지므로, 제한 없는 프로파일이 하나라도 있으면 제한하지 않는다.
bool ipAllowed(const std::vector<dto::RoleProfile>& profiles, const std::string& ip) {
  if (profiles.empty()) return true;
  for (const auto& p : profiles)
    if (p.allowed_ips.empty()) return true;
  for (const auto& p : profiles)
    for (const auto& e : p.allowed_ips)
      if (ipMatches(e, ip)) return true;
  return false;
}

int sessionLimit(const std::vector<dto::RoleProfile>& profiles) {
  int limit = 0;
  for (const auto& p : profiles) {
    if (p.session_limit <= 0) return 0;
    limit = std::max(limit, p.session_limit);
  }
  return limit;
}

}  // namespace

bool passwordPolicyOk(std::string_view pw) {
  bool alpha = false, digit = false, special = false;
  for (unsigned char c : pw) {
    if (std::isalpha(c))
      alpha = true;
    else if (std::isdigit(c))
      digit = true;
    else if (c > 0x20)  // 공백 · 제어 문자는 특수 문자로 치지 않는다
      special = true;
  }
  return pw.size() >= 9 && alpha && digit && special;
}

AuthService::AuthService(db::Database& db, AuthOptions opts) : db_(db), opts_(opts) {}

std::string AuthService::tokenHash(const std::string& token) {
  uint8_t h[32];
  check(kc_sha256(reinterpret_cast<const uint8_t*>(token.data()), token.size(), h), "kc_sha256");
  return nvr::hexEncode(h);
}

std::string AuthService::hashPassword(const std::string& pw) {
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

bool AuthService::verifyPassword(const std::string& pw, const std::string& stored) {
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

std::optional<std::pair<std::string, Principal>> AuthService::login(const std::string& user,
                                                                    const std::string& password,
                                                                    const std::string& ip, std::string* error_code) {
  auto fail = [&](const char* code) {
    if (error_code) *error_code = code;
    return std::nullopt;
  };
  db::UserRepo users(db_);
  auto u = users.findByUsername(user);
  if (!u) {
    hashPassword(password);  // 없는 계정도 같은 시간이 걸리게 해 계정 존재를 드러내지 않는다.
    return fail("invalid_credentials");
  }
  auto lockedUntil = [&](int* failed) {
    auto lock = db_.query("SELECT failed_count, locked_until_us FROM user_lockout WHERE user_id=?", {u->id});
    if (lock.empty()) return int64_t{0};
    if (failed) *failed = lock[0]["failed_count"].is_number() ? lock[0]["failed_count"].get<int>() : 0;
    return lock[0]["locked_until_us"].is_number() ? lock[0]["locked_until_us"].get<int64_t>() : int64_t{0};
  };
  // 잠긴 동안에는 비밀번호를 맞춰 보지도 않는다.
  if (lockedUntil(nullptr) > nvr::nowUs()) return fail("locked");
  // PBKDF2 는 오래 걸리므로 DB 잠금 밖에서 한다.
  bool ok = verifyPassword(password, users.passwordHash(u->id));

  // 실패 계수 갱신 · 세션 수 검사가 동시 로그인 사이에 섞이지 않도록 여기부터는 한 잠금 안에서 한다.
  std::lock_guard lk(db_.mutex());
  int64_t now = nvr::nowUs();
  int failed = 0;
  if (lockedUntil(&failed) > now) return fail("locked");
  if (!ok) {
    int64_t until = 0;
    if (++failed >= opts_.lock_threshold) {
      until = now + int64_t{opts_.lock_minutes} * 60 * kUsPerSec;
      failed = 0;
    }
    db_.exec("INSERT INTO user_lockout(user_id, failed_count, locked_until_us) VALUES(?,?,?) "
             "ON CONFLICT(user_id) DO UPDATE SET failed_count=excluded.failed_count, "
             "locked_until_us=excluded.locked_until_us",
             {u->id, failed, until});
    return fail(until ? "locked" : "invalid_credentials");
  }
  if (!u->enabled) return fail("disabled");
  db_.exec("DELETE FROM user_lockout WHERE user_id=?", {u->id});

  auto p = principalFor(u->id);
  if (!p) return fail("disabled");
  if (!ipAllowed(p->profiles, ip)) return fail("ip_not_allowed");
  db_.exec("DELETE FROM sessions WHERE last_seen_us < ? OR created_us < ?",
           {now - int64_t{opts_.idle_timeout_s} * kUsPerSec, now - int64_t{opts_.absolute_timeout_s} * kUsPerSec});
  if (int limit = sessionLimit(p->profiles); limit > 0) {
    auto n = db_.query("SELECT COUNT(*) AS n FROM sessions WHERE user_id=?", {u->id})[0]["n"].get<int64_t>();
    if (n >= limit) return fail("session_limit");
  }

  auto raw = randomBytes(32);
  std::string token = nvr::hexEncode(raw);
  kc_secure_zero(raw.data(), raw.size());
  p->token_hash = tokenHash(token);
  db_.exec("INSERT INTO sessions(token_hash, user_id, created_us, last_seen_us, ip) VALUES(?,?,?,?,?)",
           {p->token_hash, u->id, now, now, ip});
  return std::make_pair(std::move(token), std::move(*p));
}

std::optional<Principal> AuthService::validate(const std::string& token) {
  if (token.empty()) return std::nullopt;
  std::string h = tokenHash(token);
  std::lock_guard lk(db_.mutex());
  auto rows = db_.query("SELECT user_id, created_us, last_seen_us FROM sessions WHERE token_hash=?", {h});
  if (rows.empty()) return std::nullopt;
  int64_t now = nvr::nowUs();
  const auto& r = rows[0];
  bool expired = now - r["last_seen_us"].get<int64_t>() > int64_t{opts_.idle_timeout_s} * kUsPerSec ||
                 now - r["created_us"].get<int64_t>() > int64_t{opts_.absolute_timeout_s} * kUsPerSec;
  auto p = expired ? std::nullopt : principalFor(r["user_id"].get<std::string>());
  if (!p) {
    db_.exec("DELETE FROM sessions WHERE token_hash=?", {h});
    return std::nullopt;
  }
  db_.exec("UPDATE sessions SET last_seen_us=? WHERE token_hash=?", {now, h});
  p->token_hash = h;
  return p;
}

void AuthService::logout(const std::string& token) {
  if (token.empty()) return;
  db_.exec("DELETE FROM sessions WHERE token_hash=?", {tokenHash(token)});
}

void AuthService::dropSessions(const std::string& user_id) {
  db_.exec("DELETE FROM sessions WHERE user_id=?", {user_id});
}

bool AuthService::changePassword(const std::string& user_id, const std::string& old_pw, const std::string& new_pw,
                                 std::string* error_code) {
  auto fail = [&](const char* code) {
    if (error_code) *error_code = code;
    return false;
  };
  db::UserRepo users(db_);
  if (!verifyPassword(old_pw, users.passwordHash(user_id))) return fail("invalid_credentials");
  if (!passwordPolicyOk(new_pw)) return fail("weak_password");
  users.setPassword(user_id, hashPassword(new_pw), false);
  return true;
}

void AuthService::bootstrapAdmin(const std::string& password) {
  db::UserRepo users(db_);
  std::lock_guard lk(db_.mutex());
  if (!users.empty()) return;
  dto::User admin;
  admin.id = nvr::Uuid::generate().str();
  admin.username = "admin";
  admin.display_name = "관리자";
  admin.roles = {"role-sysadmin"};
  users.put(admin, hashPassword(password));
}

}  // namespace nvr::server::auth
