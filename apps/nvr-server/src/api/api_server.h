#pragma once
// REST 서버 틀(계약 5): httplib::Server 를 감싸 Bearer 인증 · 전역 권한 검사 · 오류 형식 · 쓰기 막기(WriteGuard)를 한곳에서 한다.
// 라우트는 start 전에 등록한다.
#include <httplib.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include <nlohmann/json.hpp>

#include "auth/auth.h"

namespace nvr::server::api {

void sendJson(httplib::Response& res, int status, const nlohmann::json& body);
// {"error":{"code","message"}} — code: unauthorized 401 · forbidden 403 · not_found 404 · bad_request 400 ·
// conflict 409 · playback_limit 403 · not_active 503 · internal 500
void sendError(httplib::Response& res, int status, const std::string& code, const std::string& message);

class ApiServer {
 public:
  explicit ApiServer(auth::AuthService& auth);
  ~ApiServer();
  ApiServer(const ApiServer&) = delete;
  ApiServer& operator=(const ApiServer&) = delete;

  using Handler = std::function<void(const httplib::Request&, httplib::Response&, const auth::Principal&)>;
  // method: GET|POST|PUT|DELETE, pattern: "/api/v1/cameras/:id". global_perm 이 "" 이면 로그인만 요구한다.
  void route(const std::string& method, const std::string& pattern, const std::string& global_perm, Handler h);
  void publicRoute(const std::string& method, const std::string& pattern,
                   std::function<void(const httplib::Request&, httplib::Response&)> h);
  // false 를 돌려주는 동안 /api/v1/auth/* · /api/v1/cluster/* 를 뺀 GET 외 요청을 503 not_active 로 거절한다.
  void setWriteGuard(std::function<bool()> is_active);
  // 별도 스레드에서 연다. port 0 이면 OS 가 고른다.
  bool start(const std::string& host, uint16_t port);
  void stop();
  uint16_t port() const { return port_; }

  // 계약 밖 — "Authorization: Bearer <token>" 의 토큰(없으면 "")
  static std::string bearerToken(const httplib::Request& req);

 private:
  void add(const std::string& method, const std::string& pattern, httplib::Server::Handler h);

  auth::AuthService& auth_;
  httplib::Server svr_;
  std::mutex guard_mu_;
  std::function<bool()> guard_;
  std::thread thread_;
  std::atomic<uint16_t> port_{0};
};

}  // namespace nvr::server::api
