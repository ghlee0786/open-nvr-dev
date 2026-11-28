#pragma once
// 저장소 · 이중화 화면 시험이 함께 쓰는 로그인 도우미 — 가짜 서버에 로그인해 전역 권한을 정하고,
// 서버를 닫고 끊김을 알려 "서버 전환 중"(SessionManager Reconnecting)을 만든다.
#include <QStringList>

#include "common/json_util.h"
#include "net/session_manager.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"

namespace nvr::client::test {

// 로그인 · SSE 경로를 더하고 로그인이 끝날 때까지 기다린다(조건 대기). permissions 가 로그인 응답의 전역 권한이다.
inline bool loginSession(FakeHttpServer& http, net::SessionManager& session, const QStringList& permissions) {
  nlohmann::json perms = nlohmann::json::array();
  for (const QString& p : permissions) perms.push_back(ss(p));
  // 로그인 · 세션 재개(PRD R7.7 — 장애 조치는 재개, U-046 카드 2a)가 같은 모양으로 답한다
  const auto answer = [perms, &http](const FakeHttpServer::Request&) {
    return FakeHttpServer::Response::json(
        200, {{"token", "tok"},
              {"resume_secret", "sec"},
              {"user", {{"id", "u1"}, {"username", "admin"}}},
              {"permissions", perms},
              {"cluster", {{"nodes", nlohmann::json::array({{{"id", "A"}, {"url", ss(http.url().toString())}, {"role", "active"}}})}}}});
  };
  http.route("POST", QStringLiteral("/api/v1/auth/login"), answer);
  http.route("POST", QStringLiteral("/api/v1/auth/resume"), answer);
  http.route("GET", QStringLiteral("/api/v1/events/stream"), [](const auto&) { return FakeHttpServer::Response::sseStream(); });
  session.login({http.url().toString()}, QStringLiteral("admin"), QStringLiteral("pw"));
  return waitUntil([&] { return session.state() == net::SessionManager::State::Online; }, 15000);
}

// 서버를 닫고 끊김을 알린다 → Reconnecting(다시 붙을 곳이 없으므로 restart 전까지 머문다)
inline bool startSwitching(FakeHttpServer& http, net::SessionManager& session) {
  http.close();
  session.reportConnectionLost(QStringLiteral("시험"));
  return waitUntil([&] { return session.state() == net::SessionManager::State::Reconnecting; }, 15000);
}

inline bool finishSwitching(FakeHttpServer& http, net::SessionManager& session) {
  if (!http.restart()) return false;
  return waitUntil([&] { return session.state() == net::SessionManager::State::Online; }, 20000);
}

}  // namespace nvr::client::test
