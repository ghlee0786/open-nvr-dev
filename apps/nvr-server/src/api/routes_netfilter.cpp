#include <stdexcept>

#include "api/core_routes.h"
#include "net/netfilter.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;

namespace {

void auditChange(const RouteContext& d, const Request& req, const auth::Principal& p, const std::string& result,
                 const std::string& reason, const json& detail) {
  auth::AuditEvent e;
  e.action = "netfilter.change";
  e.user_id = p.user_id;
  e.username = p.username;
  e.ip = req.remote_addr;
  e.target = "netfilter";
  e.result = result;
  e.reason = reason;
  e.detail = detail;
  d.audit->write(e);
}

}  // namespace

// 접속 허용 · 차단 목록(V6). 본문 · 응답은 {mode, entries:[{cidr, label}]}(cidr 는 정규형).
void registerNetfilterRoutes(ApiServer& api, RouteContext& d) {
  api.route("GET", "/api/v1/system/netfilter", "system.config",
            [&d](const Request&, Response& res, const auth::Principal&) {
              if (!d.netfilter) return sendError(res, 404, "not_found", "접속 목록을 쓸 수 없는 구성이다");
              sendJson(res, 200, d.netfilter->config());
            });

  // 목록 전체를 바꾼다. 요청한 단말 자신을 막는 설정은 409 self_lockout(바꾸지 않는다).
  api.route("PUT", "/api/v1/system/netfilter", "system.config",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              if (!d.netfilter) return sendError(res, 404, "not_found", "접속 목록을 쓸 수 없는 구성이다");
              net::NetFilterConfig after;
              try {
                after = net::parseNetFilter(body(req));
              } catch (const std::invalid_argument& e) {
                return sendError(res, 400, "bad_request", e.what());
              }
              const json before = d.netfilter->config();
              if (!net::netfilterAllows(after, req.remote_addr)) {
                if (d.audit) auditChange(d, req, p, "denied", "self_lockout", {{"before", before}, {"after", after}});
                return sendError(res, 409, "self_lockout", "요청한 단말 자신을 막는 목록은 저장하지 않는다");
              }
              d.netfilter->set(after);
              if (d.audit) auditChange(d, req, p, "ok", {}, {{"before", before}, {"after", after}});
              sendJson(res, 200, after);
            });
}

}  // namespace nvr::server::api
