#include "api/core_routes.h"

#include <set>
#include <stdexcept>

#include "auth/grant.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;

namespace {

void record(const RouteContext& d, const Request& req, const auth::Principal& p, const std::string& action,
            const std::string& target, const std::string& result = "ok", const std::string& reason = {},
            const json& detail = nullptr) {
  auth::AuditEvent e;
  e.action = action;
  e.user_id = p.user_id;
  e.username = p.username;
  e.ip = req.remote_addr;
  e.target = target;
  e.result = result;
  e.reason = reason;
  e.detail = detail;
  d.audit->write(e);
}

}  // namespace

// 보안 정책 · 관리 단말(카메라 서브넷 라우트도 여기에 둔다)
void registerSecurityRoutes(ApiServer& api, RouteContext& d) {
  api.route("GET", "/api/v1/system/security-policy", "system.config",
            [&d](const Request&, Response& res, const auth::Principal&) { sendJson(res, 200, d.auth->policy()); });

  // 준 키만 바꾼다. 범위 밖 · 모르는 키는 400. 바뀐 키마다 policy.change 를 남긴다.
  api.route("PUT", "/api/v1/system/security-policy", "system.config",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              const auto before = d.auth->policy();
              auth::SecurityPolicy after;
              try {
                after = auth::policyFrom(body(req), before);
              } catch (const std::invalid_argument& e) {
                return sendError(res, 400, "bad_request", e.what());
              }
              d.auth->setPolicy(after);
              const json b = before, a = after;
              for (const auto& [key, v] : a.items())
                if (b[key] != v) record(d, req, p, "policy.change", key, "ok", {}, {{"before", b[key]}, {"after", v}});
              sendJson(res, 200, a);
            });

  api.route("GET", "/api/v1/system/mgmt-terminals", "system.config",
            [&d](const Request&, Response& res, const auth::Principal&) { sendJson(res, 200, d.auth->mgmtTerminals()); });

  // 본문은 [{ip, label, kind}] 또는 {"terminals":[…]} — 목록 전체를 바꾼다. 요청한 단말 자신의 IP 를 지우면 409.
  api.route("PUT", "/api/v1/system/mgmt-terminals", "system.config",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              const auto j = body(req);
              const auto& items = j.is_array() ? j : j.at("terminals");
              std::vector<auth::MgmtTerminal> list;
              for (const auto& item : items) {
                auto t = item.get<auth::MgmtTerminal>();
                std::string err;
                auto ip = auth::normalizeSingleHost(t.ip, &err);
                if (!ip) {
                  record(d, req, p, "mgmt_ip.add", t.ip, "denied", err);
                  return sendError(res, 400, err, err == "single_host_only" ? "관리 단말은 IP 주소 하나씩만 받는다"
                                                                            : "IP 주소가 아니다: " + t.ip);
                }
                if (t.kind != "admin" && t.kind != "readonly")
                  return sendError(res, 400, "bad_request", "kind 는 admin · readonly 다", {{"field", "kind"}});
                t.ip = *ip;
                list.push_back(t);
              }
              const auto before = d.auth->mgmtTerminals();
              const bool audit_only = auth::auditOnly(p.global);
              if (auth::AuthService::mgmtTerminalAllows(before, req.remote_addr, audit_only) &&
                  !auth::AuthService::mgmtTerminalAllows(list, req.remote_addr, audit_only)) {
                record(d, req, p, "mgmt_ip.remove", req.remote_addr, "denied", "self_lockout");
                return sendError(res, 409, "self_lockout", "요청한 단말 자신의 IP 는 지울 수 없다");
              }
              d.db->transaction([&](db::Database&) {
                d.auth->setMgmtTerminals(list);
                d.auth->bumpPermEpoch();
              });
              d.auth->notifyPrincipalChanged(d.auth->activeUsers());
              const auto after = d.auth->mgmtTerminals();
              std::set<std::string> was, now;
              for (const auto& t : before) was.insert(t.ip);
              for (const auto& t : after) now.insert(t.ip);
              for (const auto& t : after)
                if (!was.count(t.ip)) record(d, req, p, "mgmt_ip.add", t.ip, "ok", {}, t);
              for (const auto& t : before)
                if (!now.count(t.ip)) record(d, req, p, "mgmt_ip.remove", t.ip, "ok", {}, t);
              sendJson(res, 200, after);
            });
}

}  // namespace nvr::server::api
