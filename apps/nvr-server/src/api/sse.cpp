#include "api/sse.h"

#include <charconv>
#include <optional>

#include "api/core_routes.h"
#include "api/sse_hub.h"

namespace nvr::server::api {

namespace {

std::optional<uint64_t> lastEventId(const httplib::Request& req) {
  const auto v = req.get_header_value("Last-Event-ID");
  uint64_t id = 0;
  if (v.empty() || std::from_chars(v.data(), v.data() + v.size(), id).ptr != v.data() + v.size()) return std::nullopt;
  return id;
}

}  // namespace

void registerSseRoutes(ApiServer& api, RouteContext& d) {
  // ApiServer::route 의 세션 가드는 잠긴 세션의 GET 을 423 으로 막는다 — 잠긴 세션도 알람 요약 · 잠금 해제 알림을
  // 받아야 하므로(R8.6) 인증은 여기서 직접 한다. 긴 연결이라 유휴 시간은 다시 세지 않는다(Touch::None).
  api.publicRoute("GET", "/api/v1/events/stream", [&d](const httplib::Request& req, httplib::Response& res) {
    auto* hub = d.sse;
    if (!hub) return sendError(res, 404, "not_found", "이 서버에는 이벤트 스트림이 없다");
    const auto token = ApiServer::bearerToken(req);
    auto p = d.auth->validate(token, auth::Touch::None);
    if (!p) {
      if (!token.empty()) d.auth->auditTokenReuse(auth::AuthService::tokenHash(token), req.remote_addr);
      return sendError(res, 401, "unauthorized", "로그인이 필요하다(토큰이 없거나 만료됐다)");
    }
    if (p->must_change_password) return sendError(res, 403, "password_change_required", "비밀번호를 먼저 바꿔야 한다");
    auto s = hub->open(*p, lastEventId(req));
    if (!s) {
      // 끊긴 연결은 다음 keepalive 쓰기(2초)에서야 빠지므로 그만큼 뒤에 다시 시도하게 한다.
      constexpr int retry = 2;
      res.set_header("Retry-After", std::to_string(retry));
      return sendError(res, 429, "rate_limited", "사용자당 동시 이벤트 스트림은 4개까지다", {{"retry_after_s", retry}});
    }
    res.set_header("Cache-Control", "no-cache");
    res.set_chunked_content_provider(
        "text/event-stream", [hub, s](size_t, httplib::DataSink& sink) { return hub->pump(*s, sink); },
        [hub, s](bool) { hub->close(*s); });
  });
}

}  // namespace nvr::server::api
