#include <exception>
#include <memory>
#include <mutex>
#include <stdexcept>

#include "api/admin_helpers.h"
#include "api/core_routes.h"
#include "api/sse_hub.h"
#include "app/config.h"
#include "nvrcore/encoding.h"
#include "nvrcore/time.h"
#include "nvrtls/cert_store.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;

namespace {

constexpr int64_t kDayUs = 86'400'000'000;

// TLS 1.2 스위트(libs/nvrtls/src/openssl_provider.cpp 의 kSuites12 와 같은 차례 — ECDHE 만, ARIA-GCM 먼저).
const char* const kSuites[] = {"ECDHE-ECDSA-ARIA256-GCM-SHA384", "ECDHE-ECDSA-ARIA128-GCM-SHA256",
                               "ECDHE-ARIA256-GCM-SHA384",       "ECDHE-ARIA128-GCM-SHA256",
                               "ECDHE-ECDSA-AES256-GCM-SHA384",  "ECDHE-ECDSA-AES128-GCM-SHA256",
                               "ECDHE-RSA-AES256-GCM-SHA384",    "ECDHE-RSA-AES128-GCM-SHA256"};

json certJson(const nvr::tls::CertInfo& c) {
  return {{"subject", c.subject},     {"san", c.san},
          {"issuer", c.issuer},       {"not_before_us", c.not_before_us},
          {"not_after_us", c.not_after_us}, {"sha256", nvr::hexEncode(c.sha256)},
          {"self_signed", c.self_signed}};
}

// 요청의 Host(포트 뺀 이름)가 인증서 SAN 에 있는가 — 지금 접속한 이름으로 새 인증서를 검증할 수 있어야 한다.
bool sanCoversHost(const nvr::tls::CertInfo& c, const Request& req) {
  std::string host = req.get_header_value("Host");
  if (host.empty()) return true;
  if (host.front() == '[') host = host.substr(1, host.find(']') - 1);  // [IPv6]:port
  else if (const auto colon = host.rfind(':'); colon != std::string::npos && host.find(':') == colon)
    host.resize(colon);
  for (const auto& s : c.san)
    if (s == "DNS:" + host || s == "IP:" + host) return true;
  return false;
}

}  // namespace

// TLS 인증서 조회 · CSR · 올리기(staged) · activate · 자체 서명(PRD R12.5 · R17.4). 이 노드의 인증서만 다룬다(node_id 가
// 다른 노드면 404). CertStore 는 스레드 안전하지 않아 잠금 하나로 줄 세운다. 개인 키는 서버 안에서 만들고 KEK 로 감싼다.
void registerTlsRoutes(ApiServer& api, RouteContext& d) {
  auto mu = std::make_shared<std::mutex>();
  // 본문의 node_id 가 비었거나 이 노드면 true. 아니면 404 를 보낸다.
  auto selfNode = [&d](const json& b, Response& res) {
    const std::string id = b.value("node_id", "");
    if (id.empty() || id == d.node_id) return true;
    sendError(res, 404, "not_found", "이 노드의 인증서만 다룬다");
    return false;
  };

  api.route("GET", "/api/v1/system/tls", "system.config", [&d, mu](const Request&, Response& res,
                                                                  const auth::Principal&) {
    if (!d.certs) return sendError(res, 404, "not_found", "인증서 저장소가 없는 구성이다");
    std::lock_guard lk(*mu);
    json node{{"node_id", d.node_id}, {"listeners", json::array()}};
    if (d.config) {
      node["listeners"].push_back({{"port", d.config->api_port}, {"purpose", "rest"}});
      node["listeners"].push_back({{"port", d.config->media_port}, {"purpose", "media"}});
    }
    const auto active = d.certs->active();
    node["cert"] = active ? certJson(*active) : json(nullptr);
    if (const auto staged = d.certs->staged()) node["staged"] = certJson(*staged);
    const auto ca = d.certs->clusterCa();
    sendJson(res, 200,
             {{"min_version", "TLSv1.2"},
              {"suites", kSuites},
              {"nodes", json::array({node})},
              {"cluster_ca", ca ? json{{"sha256", nvr::hexEncode(ca->sha256)}, {"not_after_us", ca->not_after_us}}
                                : json(nullptr)}});
  });

  // {node_id?, subject, san:[…], key, password} → {csr_pem}. 새 대기 키(P-256)를 만든다 — rsa-3072 는 아직 없다.
  api.route("POST", "/api/v1/system/tls/csr", "system.config", [&d, mu, selfNode](const Request& req, Response& res,
                                                                                const auth::Principal& p) {
    if (!d.certs) return sendError(res, 404, "not_found", "인증서 저장소가 없는 구성이다");
    const json b = body(req);
    if (!selfNode(b, res)) return;
    if (!reauthenticate(d, req, res, p, b.value("password", ""), "tls.csr", d.node_id)) return;
    std::string subject = b.value("subject", "");
    if (subject.rfind("CN=", 0) == 0) subject.erase(0, 3);
    if (subject.empty()) return sendError(res, 400, "bad_request", "subject 가 필요하다", {{"field", "subject"}});
    const std::string key = b.value("key", "ecdsa-p256");
    if (key == "rsa-3072") return sendError(res, 400, "unsupported", "rsa-3072 키는 아직 만들지 않는다", {{"what", "key"}});
    if (key != "ecdsa-p256") return sendError(res, 400, "bad_request", "key 는 ecdsa-p256 · rsa-3072 다", {{"field", "key"}});
    if (!cryptoApproved(res)) return;
    nvr::tls::CertRequest cr{subject, b.value("san", std::vector<std::string>{})};
    std::string csr;
    try {
      std::lock_guard lk(*mu);
      d.certs->generateKey();
      csr = d.certs->makeCsr(cr);
    } catch (const std::exception& e) {
      auditAdmin(d, req, p, "tls.csr", d.node_id, "failed", "", {{"error", e.what()}});
      return sendError(res, 400, "bad_request", e.what(), {{"field", "san"}});
    }
    auditAdmin(d, req, p, "tls.csr", d.node_id, "ok", "", {{"subject", subject}, {"san", cr.san}});
    sendJson(res, 200, {{"csr_pem", csr}});
  });

  // {node_id?, chain_pem, password} 또는 {node_id?, pkcs12_base64, pkcs12_password, password} → {staged:{…}}.
  // chain_pem 은 CSR 의 대기 키와 짝을 맞춘다. 키 쌍 · 유효기간 · 서명 해시 · 키 종류는 CertStore::stage, SAN 에 지금
  // 접속한 이름이 있는지는 여기서 본다.
  api.route("PUT", "/api/v1/system/tls/certificate", "system.config",
            [&d, mu, selfNode](const Request& req, Response& res, const auth::Principal& p) {
              if (!d.certs) return sendError(res, 404, "not_found", "인증서 저장소가 없는 구성이다");
              const json b = body(req);
              if (!selfNode(b, res)) return;
              if (!reauthenticate(d, req, res, p, b.value("password", ""), "tls.import", d.node_id)) return;
              const bool p12 = b.contains("pkcs12_base64");
              const char* field = p12 ? "pkcs12_base64" : "chain_pem";
              if (!b.contains(field)) return sendError(res, 400, "bad_request", "chain_pem 이 필요하다", {{"field", "chain_pem"}});
              if (!cryptoApproved(res)) return;
              nvr::tls::CertInfo info;
              try {
                std::lock_guard lk(*mu);
                nvr::tls::CertBundle bundle;
                if (p12) {
                  const auto der = nvr::base64Decode(b.value("pkcs12_base64", ""));
                  if (!der) return sendError(res, 400, "bad_request", "pkcs12_base64 가 틀렸다", {{"field", field}});
                  bundle = d.certs->importPkcs12(*der, b.value("pkcs12_password", ""));
                } else {
                  bundle = d.certs->importPem(b.value("chain_pem", ""));
                }
                // stage 전에 SAN 을 본다 — 접속 이름이 없는 인증서는 대기로 두지 않는다.
                if (!sanCoversHost(nvr::tls::CertStore::describe(bundle.chain_pem), req))
                  throw std::runtime_error("인증서 SAN 에 접속 이름이 없다: " + req.get_header_value("Host"));
                info = d.certs->stage(bundle);
              } catch (const std::exception& e) {
                auditAdmin(d, req, p, "tls.import", d.node_id, "failed", "", {{"error", e.what()}});
                return sendError(res, 400, "bad_request", e.what(), {{"field", field}});
              }
              auditAdmin(d, req, p, "tls.import", d.node_id, "ok", "",
                         {{"subject", info.subject}, {"sha256", nvr::hexEncode(info.sha256)}});
              sendJson(res, 200, {{"staged", certJson(info)}});
            });

  // {node_id?, password} → {active:{…}}. 대기 인증서를 active 로 바꾼다. 대기가 없으면 409 conflict.
  // 지금 열린 REST · Media 리스너의 TLS 문맥은 시동 때 만든 것이라, 새 인증서는 다음 시동의 연결부터 쓴다.
  api.route("POST", "/api/v1/system/tls/activate", "system.config",
            [&d, mu, selfNode](const Request& req, Response& res, const auth::Principal& p) {
              if (!d.certs) return sendError(res, 404, "not_found", "인증서 저장소가 없는 구성이다");
              const json b = body(req);
              if (!selfNode(b, res)) return;
              if (!reauthenticate(d, req, res, p, b.value("password", ""), "tls.activate", d.node_id)) return;
              nvr::tls::CertInfo info;
              {
                std::lock_guard lk(*mu);
                if (!d.certs->staged())
                  return sendError(res, 409, "conflict", "대기(staged) 인증서가 없다", {{"current", "none"}});
                try {
                  info = d.certs->activate();
                } catch (const std::exception& e) {
                  auditAdmin(d, req, p, "tls.activate", d.node_id, "failed", "", {{"error", e.what()}});
                  return sendError(res, 500, "internal", "인증서를 바꾸지 못했다");
                }
              }
              auditAdmin(d, req, p, "tls.activate", d.node_id, "ok", "",
                         {{"subject", info.subject}, {"sha256", nvr::hexEncode(info.sha256)}, {"not_after_us", info.not_after_us}});
              if (d.sse)
                d.sse->publish("tls", {{"node_id", d.node_id},
                                       {"not_after_us", info.not_after_us},
                                       {"days_left", (info.not_after_us - nvr::nowUs()) / kDayUs}});
              sendJson(res, 200, {{"active", certJson(info)}});
            });

  // {node_id?, san:[…], days ≤ 825, password} → {staged:{…}}. 설치 · 시험용(상태의 self_signed 가 true).
  api.route("POST", "/api/v1/system/tls/self-signed", "system.config",
            [&d, mu, selfNode](const Request& req, Response& res, const auth::Principal& p) {
              if (!d.certs) return sendError(res, 404, "not_found", "인증서 저장소가 없는 구성이다");
              const json b = body(req);
              if (!selfNode(b, res)) return;
              if (!reauthenticate(d, req, res, p, b.value("password", ""), "tls.self_signed", d.node_id)) return;
              const auto san = b.value("san", std::vector<std::string>{});
              if (san.empty()) return sendError(res, 400, "bad_request", "san 이 필요하다", {{"field", "san"}});
              const int days = b.value("days", 825);
              if (days < 1 || days > 825)
                return sendError(res, 400, "bad_request", "days 는 1~825 다", {{"field", "days"}});
              if (!cryptoApproved(res)) return;
              nvr::tls::CertInfo info;
              try {
                std::lock_guard lk(*mu);
                info = d.certs->stage(d.certs->selfSign({d.node_id, san}, days));
              } catch (const std::exception& e) {
                auditAdmin(d, req, p, "tls.self_signed", d.node_id, "failed", "", {{"error", e.what()}});
                return sendError(res, 400, "bad_request", e.what(), {{"field", "san"}});
              }
              auditAdmin(d, req, p, "tls.self_signed", d.node_id, "ok", "",
                         {{"san", san}, {"days", days}, {"sha256", nvr::hexEncode(info.sha256)}});
              sendJson(res, 200, {{"staged", certJson(info)}});
            });
}

}  // namespace nvr::server::api
