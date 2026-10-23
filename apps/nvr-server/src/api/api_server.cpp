#include "api/api_server.h"

#include <algorithm>
#include <cctype>
#include <stdexcept>

#include "nvrcore/dto.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using HandlerResponse = httplib::Server::HandlerResponse;

namespace {

bool startsWith(const std::string& s, std::string_view prefix) { return s.rfind(prefix, 0) == 0; }

const char* codeForStatus(int status) {
  switch (status) {
    case 400:
      return "bad_request";
    case 401:
      return "unauthorized";
    case 403:
      return "forbidden";
    case 404:
      return "not_found";
    case 409:
      return "conflict";
    case 503:
      return "not_active";
    default:
      return status >= 500 ? "internal" : "bad_request";
  }
}

}  // namespace

void sendJson(Response& res, int status, const nlohmann::json& body) {
  res.status = status;
  res.set_content(body.dump(), "application/json; charset=utf-8");
}

void sendError(Response& res, int status, const std::string& code, const std::string& message) {
  sendJson(res, status, nvr::dto::errorJson(code, message));
}

ApiServer::ApiServer(auth::AuthService& auth) : auth_(auth) {
  svr_.set_pre_routing_handler([this](const Request& req, Response& res) {
    if (req.method == "GET" || req.method == "HEAD" || req.method == "OPTIONS") return HandlerResponse::Unhandled;
    // 인증과 이중화 라우트는 대기 노드에서도 받아야 한다(로그인 · 하트비트 · 수동 전환).
    if (startsWith(req.path, "/api/v1/auth/") || startsWith(req.path, "/api/v1/cluster/"))
      return HandlerResponse::Unhandled;
    std::function<bool()> guard;
    {
      std::lock_guard lk(guard_mu_);
      guard = guard_;
    }
    if (!guard || guard()) return HandlerResponse::Unhandled;
    sendError(res, 503, "not_active", "이 노드는 활성(active)이 아니라 쓰기를 받지 않는다");
    return HandlerResponse::Handled;
  });
  svr_.set_exception_handler([](const Request&, Response& res, std::exception_ptr ep) {
    try {
      std::rethrow_exception(ep);
    } catch (const nlohmann::json::exception& e) {
      // 본문 JSON 이 깨졌거나 필드 형식이 틀렸다.
      sendError(res, 400, "bad_request", e.what());
    } catch (const std::logic_error& e) {
      // std::stoll 의 invalid_argument · out_of_range, DB 의 모르는 열 등 — 요청 값이 틀렸다.
      sendError(res, 400, "bad_request", e.what());
    } catch (const std::exception& e) {
      sendError(res, 500, "internal", e.what());
    } catch (...) {
      sendError(res, 500, "internal", "알 수 없는 오류");
    }
  });
  // 라우트가 없거나 httplib 가 스스로 만든 오류에도 같은 오류 형식을 쓴다. 핸들러가 채운 본문은 그대로 둔다.
  svr_.set_error_handler([](const Request&, Response& res) {
    if (!res.body.empty()) return HandlerResponse::Unhandled;
    sendError(res, res.status, codeForStatus(res.status), httplib::status_message(res.status));
    return HandlerResponse::Handled;
  });
}

ApiServer::~ApiServer() { stop(); }

std::string ApiServer::bearerToken(const Request& req) {
  auto h = req.get_header_value("Authorization");
  if (h.size() < 7) return {};
  std::string scheme = h.substr(0, 7);
  std::transform(scheme.begin(), scheme.end(), scheme.begin(), [](unsigned char c) { return std::tolower(c); });
  if (scheme != "bearer ") return {};
  auto token = h.substr(7);
  token.erase(0, token.find_first_not_of(' '));
  return token;
}

void ApiServer::add(const std::string& method, const std::string& pattern, httplib::Server::Handler h) {
  if (method == "GET")
    svr_.Get(pattern, std::move(h));
  else if (method == "POST")
    svr_.Post(pattern, std::move(h));
  else if (method == "PUT")
    svr_.Put(pattern, std::move(h));
  else if (method == "DELETE")
    svr_.Delete(pattern, std::move(h));
  else
    throw std::invalid_argument("ApiServer: 지원하지 않는 메서드 " + method);
}

void ApiServer::route(const std::string& method, const std::string& pattern, const std::string& global_perm,
                      Handler h) {
  add(method, pattern, [this, global_perm, h = std::move(h)](const Request& req, Response& res) {
    auto p = auth_.validate(bearerToken(req));
    if (!p) return sendError(res, 401, "unauthorized", "로그인이 필요하다(토큰이 없거나 만료됐다)");
    if (!global_perm.empty() && std::find(p->global.begin(), p->global.end(), global_perm) == p->global.end())
      return sendError(res, 403, "forbidden", "권한이 없다: " + global_perm);
    h(req, res, *p);
  });
}

void ApiServer::publicRoute(const std::string& method, const std::string& pattern,
                            std::function<void(const Request&, Response&)> h) {
  add(method, pattern, std::move(h));
}

void ApiServer::setWriteGuard(std::function<bool()> is_active) {
  std::lock_guard lk(guard_mu_);
  guard_ = std::move(is_active);
}

bool ApiServer::start(const std::string& host, uint16_t port) {
  if (thread_.joinable()) return false;
  int bound = port == 0 ? svr_.bind_to_any_port(host) : (svr_.bind_to_port(host, port) ? port : -1);
  if (bound <= 0) return false;
  port_ = static_cast<uint16_t>(bound);
  thread_ = std::thread([this] { svr_.listen_after_bind(); });
  svr_.wait_until_ready();
  return true;
}

void ApiServer::stop() {
  if (!thread_.joinable()) return;
  svr_.stop();
  thread_.join();
}

}  // namespace nvr::server::api
