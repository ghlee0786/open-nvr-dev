#include "api/core_routes.h"
#include "integrity/integrity_monitor.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;

namespace {

void auditCheck(const RouteContext& d, const auth::Principal& p, const Request& req, const std::string& result,
                const std::string& reason, const nlohmann::json& detail) {
  auth::AuditEvent ev;
  ev.action = "integrity.check";
  ev.user_id = p.user_id;
  ev.username = p.username;
  ev.ip = req.remote_addr;
  ev.target = "product";
  ev.result = result;
  ev.reason = reason;
  ev.detail = detail;
  d.audit->write(ev);
}

}  // namespace

// 제품 무결성 · 설정 MAC(PRD R21.7 · R21.8). 응답 모양은 integrity::toJson.
void registerIntegrityRoutes(ApiServer& api, RouteContext& d) {
  api.route("POST", "/api/v1/integrity/verify", "system.config", [&d](const Request& req, Response& res,
                                                                     const auth::Principal& p) {
    if (!d.integrity_monitor) return sendError(res, 404, "not_found", "무결성 검사를 쓸 수 없는 구성이다");
    // 재인증 — 잠금 해제와 같은 비밀번호 확인이라 실패가 로그인과 같은 계수에 센다(PRD R8.5). 이 요청까지 온 세션은
    // 잠겨 있지 않으므로(라우트 가드) 잠금 해제의 부수 효과는 활동 시각을 새로 세는 것뿐이다.
    const auto check = d.auth->unlock(ApiServer::bearerToken(req), body(req).value("password", ""));
    if (!check) {
      if (d.audit) auditCheck(d, p, req, "denied", check.error, nullptr);
      if (check.error == "account_locked") return sendError(res, 423, "account_locked", "계정이 잠겼다", check.details);
      if (check.error == "rate_limited") return sendError(res, 429, "rate_limited", "잠시 뒤 다시 시도한다", check.details);
      return sendError(res, 401, "reauth_required", "비밀번호가 틀렸다", {{"reason", "password"}});
    }
    const auto s = d.integrity_monitor->verifyNow();
    const auto j = integrity::toJson(s);
    if (d.audit) auditCheck(d, p, req, s.ok ? "ok" : "failed", "", j);
    sendJson(res, 200, j);
  });

  api.route("GET", "/api/v1/integrity/status", "system.config", [&d](const Request&, Response& res,
                                                                    const auth::Principal&) {
    if (!d.integrity_monitor) return sendError(res, 404, "not_found", "무결성 검사를 쓸 수 없는 구성이다");
    sendJson(res, 200, integrity::toJson(d.integrity_monitor->status()));
  });
}

}  // namespace nvr::server::api
