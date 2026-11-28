#include "cluster/join_token.h"

#include <kcrypto/kcrypto.h>

#include <mutex>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "nvrcore/encoding.h"
#include "nvrcore/time.h"
#include "nvrtls/cert_store.h"

namespace nvr::server::cluster {

using nlohmann::json;

namespace {

constexpr char kPrefix[] = "nvrj1.";
constexpr int64_t kDayUs = 86'400LL * 1'000'000;

std::string sha256Hex(std::string_view s) {
  uint8_t h[32];
  if (kc_sha256(reinterpret_cast<const uint8_t*>(s.data()), s.size(), h) != KC_OK)
    throw std::runtime_error("SHA-256 실패");
  return nvr::hexEncode(h);
}

// 같은 프로세스 안의 동시 consume(등록 요청 둘)이 같은 토큰을 둘 다 받지 않게
std::mutex& storeMutex() {
  static std::mutex m;
  return m;
}

}  // namespace

std::string encodeJoinToken(const JoinToken& t) {
  return kPrefix + nvr::base64Encode(json{{"url", t.url}, {"ca_fp", t.ca_fp}, {"secret", t.secret}, {"exp_us", t.exp_us}}.dump());
}

std::optional<JoinToken> decodeJoinToken(std::string_view s) {
  if (s.substr(0, sizeof kPrefix - 1) != kPrefix || s.size() == sizeof kPrefix - 1) return std::nullopt;
  const auto raw = nvr::base64Decode(s.substr(sizeof kPrefix - 1));
  if (!raw) return std::nullopt;
  const json j = json::parse(std::string(raw->begin(), raw->end()), nullptr, false);
  if (!j.is_object() || !j.contains("url") || !j.contains("ca_fp") || !j.contains("secret") || !j.contains("exp_us") ||
      !j["url"].is_string() || !j["ca_fp"].is_string() || !j["secret"].is_string() || !j["exp_us"].is_number_integer())
    return std::nullopt;
  return JoinToken{j["url"], j["ca_fp"], j["secret"], j["exp_us"]};
}

const char* joinCheckName(JoinCheck c) {
  switch (c) {
    case JoinCheck::Ok: return "ok";
    case JoinCheck::Missing: return "token_missing";
    case JoinCheck::Unknown: return "token_unknown";
    case JoinCheck::Used: return "token_used";
    case JoinCheck::Expired: return "token_expired";
  }
  return "unknown";
}

JoinTokenStore::JoinTokenStore(db::Database& db, std::function<int64_t()> now_us) : db_(db), now_(std::move(now_us)) {}

int64_t JoinTokenStore::now() const { return now_ ? now_() : nvr::nowUs(); }

JoinToken JoinTokenStore::issue(const std::string& url, const std::string& ca_fp) {
  uint8_t r[32];
  if (kc_random(r, sizeof r) != KC_OK) throw std::runtime_error("조인 토큰 난수 실패");
  JoinToken t{url, ca_fp, nvr::base64Encode(std::span<const uint8_t>(r, sizeof r)),
              now() + std::chrono::duration_cast<std::chrono::microseconds>(kJoinTokenTtl).count()};
  std::lock_guard lk(storeMutex());
  json list = json::parse(db_.localGet(kJoinTokensKey), nullptr, false);
  json kept = json::array();
  if (list.is_array())
    for (const auto& e : list)
      if (e.value("exp_us", int64_t{0}) + kDayUs > now()) kept.push_back(e);
  kept.push_back({{"h", sha256Hex(t.secret)}, {"exp_us", t.exp_us}, {"used", false}});
  db_.localSet(kJoinTokensKey, kept.dump());
  return t;
}

JoinCheck JoinTokenStore::consume(std::string_view secret) {
  if (secret.empty()) return JoinCheck::Missing;
  const std::string h = sha256Hex(secret);
  std::lock_guard lk(storeMutex());
  json list = json::parse(db_.localGet(kJoinTokensKey), nullptr, false);
  if (!list.is_array()) return JoinCheck::Unknown;
  for (auto& e : list) {
    if (e.value("h", "") != h) continue;
    if (e.value("used", false)) return JoinCheck::Used;
    if (e.value("exp_us", int64_t{0}) <= now()) return JoinCheck::Expired;
    e["used"] = true;
    db_.localSet(kJoinTokensKey, list.dump());
    return JoinCheck::Ok;
  }
  return JoinCheck::Unknown;
}

bool JoinTokenStore::anyLive() {
  const json list = json::parse(db_.localGet(kJoinTokensKey), nullptr, false);
  if (!list.is_array()) return false;
  for (const auto& e : list)
    if (!e.value("used", false) && e.value("exp_us", int64_t{0}) > now()) return true;
  return false;
}

std::string caFingerprint(std::string_view ca_pem) {
  try {
    return nvr::hexEncode(nvr::tls::CertStore::describe(ca_pem).sha256);
  } catch (const std::exception&) {
    return {};
  }
}

bool caFingerprintMatches(std::string_view ca_pem, std::string_view ca_fp) {
  const std::string fp = caFingerprint(ca_pem);
  return !fp.empty() && fp == ca_fp;
}

}  // namespace nvr::server::cluster
