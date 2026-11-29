#include "api/core_routes.h"

#include <optional>
#include <string>

#include "app/config.h"
#include "cluster/cluster_service.h"
#include "db/repos.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;
namespace dto = nvr::dto;

namespace {

struct Failure {
  int status;
  const char* message;
};

// 인증 실패 코드의 HTTP 상태 · 안내 문구(오류 코드 표)
Failure failureOf(const std::string& code) {
  if (code == "login_failed") return {401, "로그인할 수 없다. 입력을 확인하거나 관리자에게 문의한다"};
  if (code == "invalid_credentials") return {401, "사용자 이름 또는 비밀번호가 틀렸다"};
  if (code == "account_locked") return {423, "인증 실패가 많아 계정이 잠겼다. 잠시 뒤 다시 시도한다"};
  if (code == "account_disabled") return {403, "사용할 수 없는 계정이다"};
  if (code == "mgmt_ip_not_registered") return {403, "등록된 관리 단말에서만 로그인할 수 있다"};
  if (code == "ip_not_allowed") return {403, "이 주소에서는 로그인할 수 없다"};
  if (code == "session_exists") return {409, "이 계정은 이미 로그인돼 있다. 끊고 새로 들어오려면 force 로 다시 보낸다"};
  if (code == "rate_limited") return {429, "시도가 너무 잦다. 잠시 뒤 다시 시도한다"};
  if (code == "weak_password") return {400, "비밀번호가 조합 규칙을 어긴다"};
  return {401, "로그인이 필요하다"};
}

void sendFailure(Response& res, const std::string& code, const json& details) {
  const auto f = failureOf(code);
  if (code == "rate_limited" && details.is_object() && details.contains("retry_after_s"))
    res.set_header("Retry-After", std::to_string(details["retry_after_s"].get<int64_t>()));
  sendError(res, f.status, code, f.message, details);
}

void record(const RouteContext& d, const Request& req, const std::string& action, const std::string& user_id,
            const std::string& username, const std::string& target, const std::string& result = "ok",
            const std::string& reason = {}) {
  if (!d.audit) return;
  auth::AuditEvent e;
  e.action = action;
  e.user_id = user_id;
  e.username = username;
  e.ip = req.remote_addr;
  e.target = target;
  e.result = result;
  e.reason = reason;
  d.audit->write(e);
}

// 비밀번호가 든 요청 본문 — 비밀번호를 잠금 메모리로 옮기고 원본 본문 버퍼를 지운다(34장 2.5.1 ③). httplib 이 가진
// Request 는 const 가 아닌 객체라 본문을 지우는 const_cast 쓰기는 정의된 동작이다.
auth::BodySecrets secretBody(const Request& req, std::initializer_list<std::string_view> keys) {
  return auth::takeSecrets(const_cast<std::string&>(req.body), keys);
}

// 로그인 · 재개 응답(R12.2 — 같은 모양, resume_secret 포함)
json loginJson(const RouteContext& d, const Request& req, const auth::LoginResult& r) {
  const auto& p = r.principal;
  const auto pol = d.auth->policy();
  dto::LoginResponse out;
  out.token = r.token;
  out.user = db::UserRepo(*d.db).get(p.user_id).value_or(dto::User{});
  out.permissions = p.global;
  if (d.cluster) out.cluster.nodes = d.cluster->nodes();
  if (out.cluster.nodes.empty())
    out.cluster.nodes.push_back({"local", "http://" + req.get_header_value("Host"), "", "active"});
  out.must_change_password = p.must_change_password;
  out.session = {p.session_kind, p.session_kind == "mgmt" ? pol.mgmt_idle_s : pol.work_idle_s, p.lock_mode,
                 p.absolute_until_us};
  out.password_expired = r.password_expired;
  if (d.config) out.site.name = d.config->site.name;
  json j = out;
  if (p.must_rename) j["must_rename"] = true;
  j["resume_secret"] = r.resume_secret;
  return j;
}

// 감사 카탈로그의 auth.login 사유 코드
std::string loginReason(const std::string& code) {
  if (code == "account_locked") return "locked";
  if (code == "account_disabled") return "disabled";
  if (code == "mgmt_ip_not_registered") return "mgmt_ip";
  return code;
}

}  // namespace

void registerAuthRoutes(ApiServer& api, RouteContext& d) {
  // 계정 잠금 · 유휴 잠금 · 시간 만료처럼 요청 밖에서 생기는 감사도 같은 감사 로그로 쓴다.
  if (d.auth && d.audit) d.auth->setAudit(d.audit);

  api.publicRoute("POST", "/api/v1/auth/login", [&d](const Request& req, Response& res) {
    auto secret = secretBody(req, {"password"});
    auto in = secret.rest.get<dto::LoginRequest>();
    auto r = d.auth->login(auth::LoginAttempt{in.user, secret.view("password"), req.remote_addr, in.force});
    if (!r) {
      record(d, req, "auth.login", "", in.user, in.user, r.error == "invalid_credentials" ? "failed" : "denied",
             r.reason.empty() ? loginReason(r.error) : r.reason);
      // 로그인 전 단계의 실패는 사유와 상관없이 같은 응답 하나(34장 2.5.2) — 진짜 사유는 감사에만 남는다.
      if (auth::isPreAuthFailure(r.error)) return sendFailure(res, "login_failed", nullptr);
      return sendFailure(res, r.error, r.details);
    }
    const auto& p = r.principal;
    for (const auto& sid : r.replaced) record(d, req, "session.replace", p.user_id, p.username, sid, "ok", "force");
    record(d, req, "auth.login", p.user_id, p.username, in.user);
    sendJson(res, 200, loginJson(d, req, r));
  });

  // 세션 재개(R7.7) — 장애 조치 · 재연결 뒤 같은 세션을 이 노드(Active)에서 잇는다. 인증 없이 받는다(토큰 + resume_secret).
  api.publicRoute("POST", "/api/v1/auth/resume", [&api, &d](const Request& req, Response& res) {
    if (!api.writesAllowed()) {
      record(d, req, "auth.resume", "", "", "", "denied", "not_active");
      return sendError(res, 503, "not_active", "이 노드는 활성(active)이 아니라 세션을 이을 수 없다");
    }
    auto secret = secretBody(req, {"token", "resume_secret"});
    auto r = d.auth->resume(std::string(secret.view("token")), secret.view("resume_secret"), req.remote_addr);
    if (!r) {
      record(d, req, "auth.resume", "", "", "", "denied", r.error);
      if (r.error == "rate_limited") return sendFailure(res, r.error, r.details);
      return sendError(res, 401, "reauth_required", "세션을 이을 수 없다 — 다시 로그인한다", {{"reason", r.error}});
    }
    record(d, req, "auth.resume", r.principal.user_id, r.principal.username, r.principal.session_id);
    sendJson(res, 200, loginJson(d, req, r));
  });

  api.route("POST", "/api/v1/auth/logout", "", [&d](const Request& req, Response& res, const auth::Principal& p) {
    d.auth->logout(ApiServer::bearerToken(req));
    record(d, req, "auth.logout", p.user_id, p.username, p.session_id);
    ok(res);
  });

  // 사람 입력 신호 — 유휴 시간은 라우트 가드의 validate(Activity)가 이미 다시 셌다.
  api.route("POST", "/api/v1/auth/activity", "", [](const Request&, Response& res, const auth::Principal&) { ok(res); });

  api.route("POST", "/api/v1/auth/lock", "", [&d](const Request& req, Response& res, const auth::Principal& p) {
    d.auth->lock(ApiServer::bearerToken(req));
    record(d, req, "session.lock", p.user_id, p.username, p.session_id, "ok", "manual");
    ok(res);
  });

  api.route("POST", "/api/v1/auth/unlock", "", [&d](const Request& req, Response& res, const auth::Principal& p) {
    auto secret = secretBody(req, {"password"});
    auto r = d.auth->unlock(ApiServer::bearerToken(req), secret.view("password"));
    if (!r) {
      record(d, req, "session.unlock", p.user_id, p.username, p.session_id, "failed", r.error);
      return sendFailure(res, r.error, r.details);
    }
    record(d, req, "session.unlock", p.user_id, p.username, p.session_id);
    ok(res);
  });

  api.route("POST", "/api/v1/auth/password", "", [&d](const Request& req, Response& res, const auth::Principal& p) {
    auto secret = secretBody(req, {"old_password", "new_password"});
    auto r = d.auth->changePassword(p.user_id, secret.view("old_password"), secret.view("new_password"), p.session_id);
    if (!r) {
      record(d, req, "auth.password", p.user_id, p.username, p.user_id, "failed", r.error);
      return sendFailure(res, r.error, r.details);
    }
    record(d, req, "auth.password", p.user_id, p.username, p.user_id);
    ok(res);
  });

  api.route("GET", "/api/v1/me", "", [&d](const Request&, Response& res, const auth::Principal& p) {
    auto u = db::UserRepo(*d.db).get(p.user_id).value_or(dto::User{});
    // 마지막 비밀번호 변경 시각(µs, 없으면 null) — 비밀번호 화면의 「마지막 변경」(U-054 K3 ⑯)
    const auto changed = d.db->query("SELECT password_changed_us FROM users WHERE id=?", {p.user_id});
    const json changed_us = !changed.empty() && changed[0]["password_changed_us"].is_number() ? changed[0]["password_changed_us"] : json(nullptr);
    sendJson(res, 200,
             {{"user", u},
              {"password_changed_us", changed_us},
              {"permissions", p.global},
              {"roles", p.profiles},
              {"session", {{"id", p.session_id}, {"kind", p.session_kind}, {"locked", p.locked}, {"lock_mode", p.lock_mode}}},
              {"must_change_password", p.must_change_password},
              {"must_rename", p.must_rename}});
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
