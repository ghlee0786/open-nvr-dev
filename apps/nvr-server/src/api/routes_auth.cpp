#include "api/core_routes.h"

#include <optional>
#include <string>

#include "cluster/cluster_service.h"
#include "db/repos.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;
namespace dto = nvr::dto;

namespace {

const char* loginFailMessage(const std::string& code) {
  if (code == "locked") return "로그인 실패가 많아 계정이 잠겼다. 잠시 뒤 다시 시도한다";
  if (code == "disabled") return "사용할 수 없는 계정이다";
  if (code == "ip_not_allowed") return "이 주소에서는 로그인할 수 없다";
  if (code == "session_limit") return "동시 로그인 수를 넘었다";
  return "로그인할 수 없다";
}

}  // namespace

void registerAuthRoutes(ApiServer& api, RouteContext& d) {
  api.publicRoute("POST", "/api/v1/auth/login", [&d](const Request& req, Response& res) {
    auto in = body(req).get<dto::LoginRequest>();
    std::string err;
    auto r = d.auth->login(in.user, in.password, req.remote_addr, &err);
    if (!r) {
      d.audit->write("", in.user, "auth.login_failed", in.user, err, req.remote_addr);
      if (err == "invalid_credentials")
        return sendError(res, 401, "unauthorized", "사용자 이름 또는 비밀번호가 틀렸다");
      return sendError(res, 403, "forbidden", loginFailMessage(err));
    }
    auto& [token, p] = *r;
    dto::LoginResponse out;
    out.token = token;
    out.user = db::UserRepo(*d.db).get(p.user_id).value_or(dto::User{});
    out.permissions = p.global;
    if (d.cluster) out.cluster.nodes = d.cluster->nodes();
    if (out.cluster.nodes.empty())
      out.cluster.nodes.push_back({"local", "http://" + req.get_header_value("Host"), "", "active"});
    out.must_change_password = out.user.must_change_password;
    d.audit->write(p.user_id, p.username, "auth.login", p.user_id, "", req.remote_addr);
    sendJson(res, 200, out);
  });

  api.route("POST", "/api/v1/auth/logout", "", [&d](const Request& req, Response& res, const auth::Principal& p) {
    d.auth->logout(ApiServer::bearerToken(req));
    auditWrite(d, p, req, "auth.logout", p.user_id);
    ok(res);
  });

  api.route("POST", "/api/v1/auth/password", "", [&d](const Request& req, Response& res, const auth::Principal& p) {
    auto j = body(req);
    std::string err;
    if (!d.auth->changePassword(p.user_id, j.value("old_password", ""), j.value("new_password", ""), &err)) {
      auditWrite(d, p, req, "auth.password_failed", p.user_id, err);
      if (err == "weak_password")
        return sendError(res, 400, "bad_request", "비밀번호는 9자 이상이고 영문 · 숫자 · 특수 문자를 모두 담아야 한다");
      return sendError(res, 403, "forbidden", "현재 비밀번호가 틀렸다");
    }
    auditWrite(d, p, req, "auth.password", p.user_id);
    ok(res);
  });

  api.route("GET", "/api/v1/me", "", [&d](const Request&, Response& res, const auth::Principal& p) {
    auto u = db::UserRepo(*d.db).get(p.user_id).value_or(dto::User{});
    sendJson(res, 200, {{"user", u}, {"permissions", p.global}, {"roles", p.profiles}});
  });

  api.route("GET", "/api/v1/me/layout", "", [&d](const Request&, Response& res, const auth::Principal& p) {
    auto l = db::LayoutRepo(*d.db).get(p.user_id);
    sendJson(res, 200, l ? l->json : json{{"version", 0}});
  });

  // PRD R11 — If-Match 판이 서버 판과 다르면 409 와 함께 서버 판을 "layout" 으로 돌려준다(클라이언트가 합친다).
  api.route("PUT", "/api/v1/me/layout", "", [&d](const Request& req, Response& res, const auth::Principal& p) {
    auto layout = body(req);
    if (!layout.is_object()) return sendError(res, 400, "bad_request", "화면 구성은 JSON 객체여야 한다");
    std::optional<int64_t> expected;
    if (req.has_header("If-Match")) {
      auto v = req.get_header_value("If-Match");
      if (v.rfind("W/", 0) == 0) v = v.substr(2);
      std::erase(v, '"');
      expected = std::stoll(v);
    }
    db::LayoutRepo repo(*d.db);
    if (auto saved = repo.put(p.user_id, layout, expected)) return sendJson(res, 200, saved->json);
    auto cur = repo.get(p.user_id);
    json out = dto::errorJson("conflict", "다른 곳에서 먼저 바뀌었다");
    out["layout"] = cur ? cur->json : json{{"version", 0}};
    sendJson(res, 409, out);
  });
}

}  // namespace nvr::server::api
