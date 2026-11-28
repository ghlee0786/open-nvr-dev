#include "cluster/join_token.h"

#include <kcrypto/kcrypto.h>

#include <filesystem>
#include <fstream>
#include <mutex>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "api/api_server.h"
#include "auth/audit_log.h"
#include "nvrcore/encoding.h"
#include "nvrcore/log.h"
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

JoinToken JoinTokenStore::issue(const std::string& url, const std::string& ca_fp, std::chrono::seconds ttl) {
  uint8_t r[32];
  if (kc_random(r, sizeof r) != KC_OK) throw std::runtime_error("조인 토큰 난수 실패");
  JoinToken t{url, ca_fp, nvr::base64Encode(std::span<const uint8_t>(r, sizeof r)),
              now() + std::chrono::duration_cast<std::chrono::microseconds>(ttl).count()};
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

void registerJoinRoute(api::ApiServer& peer_api, JoinRouteDeps d) {
  peer_api.publicRoute("POST", "/api/v1/cluster/join", [d](const httplib::Request& req, httplib::Response& res) {
    const json b = json::parse(req.body, nullptr, false);
    const std::string node_id = b.is_object() ? b.value("node_id", "") : "";
    auto audit = [&](const char* result, const std::string& reason, json detail) {
      nvr::log::json({{"level", *result == 'o' ? "info" : "warn"}, {"event", "cluster.join"}, {"node", node_id},
                      {"result", result}, {"reason", reason}});
      if (!d.audit) return;
      auth::AuditEvent ev;
      ev.action = "cluster.join";
      ev.category = "security";
      ev.ip = req.remote_addr;
      ev.target = node_id;
      ev.result = result;
      ev.reason = reason;
      ev.detail = std::move(detail);
      d.audit(ev);
    };
    if (!b.is_object() || node_id.empty() || node_id.size() > 128 || !b.contains("csr") || !b["csr"].is_string() ||
        !b.contains("secret") || !b["secret"].is_string()) {
      nvr::log::json({{"level", "warn"}, {"event", "cluster.join_bad_request"}});  // 형식 오류는 감사하지 않는다(토큰 판정 전)
      return api::sendError(res, 400, "bad_request", "node_id · secret · csr 이 필요하다");
    }
    const std::string url = b.value("url", ""), role = b.value("role", "member");
    if (role != "member" && role != "witness") {
      nvr::log::json({{"level", "warn"}, {"event", "cluster.join_bad_request"}, {"role", role}});
      return api::sendError(res, 400, "bad_request", "role 은 member · witness 다", {{"field", "role"}});
    }
    const JoinCheck c = d.store->consume(b["secret"].get<std::string>());
    if (c != JoinCheck::Ok) {
      audit("failed", joinCheckName(c), {{"url", url}, {"role", role}});
      return api::sendError(res, 403, "join_refused", "조인 토큰을 받을 수 없다", {{"reason", joinCheckName(c)}});
    }
    std::string chain;
    try {
      chain = d.certs->issueNodeCert(b["csr"].get<std::string>(), node_id);
    } catch (const std::exception& e) {
      audit("failed", "csr_rejected", {{"url", url}, {"role", role}});
      return api::sendError(res, 400, "bad_request", std::string("CSR 을 서명하지 못했다: ") + e.what(), {{"field", "csr"}});
    }
    if (d.on_joined) d.on_joined(node_id, url, role);
    audit("ok", "", {{"url", url}, {"role", role}});
    api::sendJson(res, 200,
                  {{"chain_pem", chain}, {"ca_pem", d.certs->clusterCaPem()},
                   {"cluster", d.cluster_info ? d.cluster_info() : json::object()}});
  });
}

bool rememberJoinedPeer(const std::filesystem::path& config_file, const std::string& node_id, const std::string& url,
                        const std::string& role) {
  std::ifstream in(config_file, std::ios::binary);
  auto c = nlohmann::ordered_json::parse(std::string(std::istreambuf_iterator<char>(in), {}), nullptr, false);
  in.close();
  if (!c.is_object()) return false;
  auto& cl = c["cluster"];
  if (!cl.is_object()) cl = nlohmann::ordered_json::object();
  const nlohmann::ordered_json entry = {{"node_id", node_id}, {"url", url}};
  if (role == "witness") {
    cl["witness"] = entry;
  } else {
    auto& peers = cl["peers"];
    if (!peers.is_array()) peers = nlohmann::ordered_json::array();
    bool placed = false;
    for (auto& p : peers)
      if (p.is_object() && (p.value("node_id", "") == node_id || (!url.empty() && p.value("url", "") == url))) {
        p = entry;  // 설치 때 주소만 적어 둔 자리에 node_id 를 채운다
        placed = true;
        break;
      }
    if (!placed) peers.push_back(entry);
  }
  const std::filesystem::path tmp = config_file.string() + ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << c.dump(2) << "\n";
    if (!out.good()) return false;
  }
  std::error_code ec;
  std::filesystem::rename(tmp, config_file, ec);
  return !ec;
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
