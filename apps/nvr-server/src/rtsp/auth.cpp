#include "rtsp/auth.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <random>

#include "nvrcore/encoding.h"
#include "nvrcore/legacy_hash.h"
#include "rtsp/rtsp_message.h"

namespace nvr::server::rtsp {

namespace {

std::string lower(std::string_view s) {
  std::string out(s);
  for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

std::string upper(std::string_view s) {
  std::string out(s);
  for (auto& c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return out;
}

// `key=value, key="quoted, value"` 목록
std::vector<std::pair<std::string, std::string>> parseParams(std::string_view s) {
  std::vector<std::pair<std::string, std::string>> out;
  size_t i = 0;
  auto skipSpace = [&] {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == ',')) ++i;
  };
  while (true) {
    skipSpace();
    if (i >= s.size()) break;
    size_t k = i;
    while (i < s.size() && s[i] != '=' && s[i] != ',') ++i;
    std::string key = lower(s.substr(k, i - k));
    while (!key.empty() && key.back() == ' ') key.pop_back();
    std::string value;
    if (i < s.size() && s[i] == '=') {
      ++i;
      while (i < s.size() && s[i] == ' ') ++i;
      if (i < s.size() && s[i] == '"') {
        ++i;
        while (i < s.size() && s[i] != '"') {
          if (s[i] == '\\' && i + 1 < s.size()) ++i;
          value += s[i++];
        }
        ++i;
      } else {
        size_t v = i;
        while (i < s.size() && s[i] != ',') ++i;
        value = std::string(s.substr(v, i - v));
        while (!value.empty() && value.back() == ' ') value.pop_back();
      }
    }
    out.emplace_back(std::move(key), std::move(value));
  }
  return out;
}

bool qopHasAuth(std::string_view qop) {
  std::string q = lower(qop);
  size_t pos = 0;
  while (pos <= q.size()) {
    size_t comma = q.find(',', pos);
    std::string_view tok = std::string_view(q).substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
    while (!tok.empty() && tok.front() == ' ') tok.remove_prefix(1);
    while (!tok.empty() && tok.back() == ' ') tok.remove_suffix(1);
    if (tok == "auth") return true;
    if (comma == std::string::npos) break;
    pos = comma + 1;
  }
  return false;
}

std::string randomHex16() {
  std::random_device rd;
  char buf[17];
  std::snprintf(buf, sizeof buf, "%08x%08x", rd(), rd());
  return buf;
}

}  // namespace

std::vector<Challenge> parseChallenges(const std::vector<std::string>& values) {
  std::vector<Challenge> out;
  for (const auto& v : values) {
    std::string_view s = v;
    size_t sp = s.find(' ');
    Challenge c;
    c.scheme = lower(s.substr(0, sp));
    if (c.scheme != "basic" && c.scheme != "digest") continue;
    if (sp != std::string_view::npos) {
      for (auto& [k, val] : parseParams(s.substr(sp + 1))) {
        if (k == "realm") c.realm = val;
        else if (k == "nonce") c.nonce = val;
        else if (k == "opaque") c.opaque = val;
        else if (k == "algorithm") c.algorithm = upper(val);
        else if (k == "qop") c.qop = val;
        else if (k == "stale") c.stale = iequals(val, "true");
      }
    }
    if (c.scheme == "digest" && c.algorithm.empty()) c.algorithm = "MD5";
    out.push_back(std::move(c));
  }
  return out;
}

bool allowedChallenge(const Challenge& c, const AuthPolicy& policy) {
  if (c.scheme == "basic") return policy.basic;
  return c.algorithm == "SHA-256" || (c.algorithm == "MD5" && policy.md5);
}

bool basicOnly(const std::vector<Challenge>& offered, const AuthPolicy& policy) {
  return !policy.basic && !offered.empty() &&
         std::all_of(offered.begin(), offered.end(), [](const Challenge& c) { return c.scheme == "basic"; });
}

std::optional<Challenge> chooseChallenge(const std::vector<Challenge>& offered, bool sha256_available,
                                         const AuthPolicy& policy) {
  const Challenge* best = nullptr;
  int best_rank = 0;
  for (const auto& c : offered) {
    if (!allowedChallenge(c, policy)) continue;
    int rank = 0;
    if (c.scheme == "basic") rank = 1;
    else if (c.algorithm == "SHA-256" && sha256_available) rank = 3;
    else if (c.algorithm == "MD5") rank = 2;
    if (rank > best_rank) {
      best_rank = rank;
      best = &c;
    }
  }
  if (!best) return std::nullopt;
  return *best;
}

std::string digestResponse(const HashHex& h, std::string_view user, std::string_view realm, std::string_view password,
                           std::string_view method, std::string_view uri, std::string_view nonce, std::string_view qop,
                           std::string_view nc, std::string_view cnonce) {
  std::string ha1 = h(std::string(user) + ":" + std::string(realm) + ":" + std::string(password));
  std::string ha2 = h(std::string(method) + ":" + std::string(uri));
  std::string s = ha1 + ":" + std::string(nonce) + ":";
  if (!qop.empty()) s += std::string(nc) + ":" + std::string(cnonce) + ":" + std::string(qop) + ":";
  return h(s + ha2);
}

Authenticator::Authenticator(std::string user, std::string password, HashHex sha256_hex)
    : user_(std::move(user)), password_(std::move(password)), sha256_(std::move(sha256_hex)) {}

bool Authenticator::setChallenge(Challenge c) {
  if (c.scheme == "digest" && !(c.algorithm == "MD5" || (c.algorithm == "SHA-256" && sha256_))) return false;
  if (c.scheme != "basic" && c.scheme != "digest") return false;
  challenge_ = std::move(c);
  nc_ = 0;
  if (cnonce_.empty()) cnonce_ = randomHex16();
  return true;
}

std::string Authenticator::header(std::string_view method, std::string_view uri) {
  const Challenge& c = *challenge_;
  if (c.scheme == "basic") return "Basic " + nvr::base64Encode(user_ + ":" + password_);

  HashHex h = c.algorithm == "SHA-256" ? sha256_ : HashHex([](std::string_view s) { return nvr::md5Hex(s); });
  const bool use_qop = qopHasAuth(c.qop);
  char nc[9] = {};
  if (use_qop) std::snprintf(nc, sizeof nc, "%08x", ++nc_);
  std::string resp =
      digestResponse(h, user_, c.realm, password_, method, uri, c.nonce, use_qop ? "auth" : "", nc, cnonce_);
  std::string out = "Digest username=\"" + user_ + "\", realm=\"" + c.realm + "\", nonce=\"" + c.nonce + "\", uri=\"" +
                    std::string(uri) + "\", response=\"" + resp + "\"";
  if (c.algorithm != "MD5") out += ", algorithm=" + c.algorithm;
  if (!c.opaque.empty()) out += ", opaque=\"" + c.opaque + "\"";
  if (use_qop) out += ", qop=auth, nc=" + std::string(nc) + ", cnonce=\"" + cnonce_ + "\"";
  return out;
}

}  // namespace nvr::server::rtsp
