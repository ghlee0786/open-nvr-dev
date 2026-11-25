#pragma once
// 로그인 세션 · 이중화 장애 조치(계약 7, PRD R7.4 · R19.5).
//
// 장애 조치: REST 연결 실패 · SSE 끊김 · reportConnectionLost · 503 not_active 이면 Reconnecting 으로 가서
// 노드를 차례로(role active 먼저, 그다음 목록 순, 처음 로그인 후보는 그 뒤) 같은 자격 증명으로 다시 로그인한다.
// 한 바퀴가 다 실패하면 1→2→5초(그 뒤 5초) 쉬고 다시 돈다. 로그인 화면으로 떨어지지 않는다 —
// LoggedOut 으로 가는 것은 logout() · 서버가 자격 증명 자체를 거절했을 때(401 · 403) · 서버 인증서를 믿지 못할 때
// (tls_* — 다른 노드에 같은 비밀번호로 이어 가지 않고 loginFailed 로 알린다)뿐이다.
// 비밀번호는 https 주소로만 보낸다: scheme 없는 입력은 https, 적은 주소에 평문이 있으면 plain_address 로 거절,
// 서버가 알렸거나 nodes.json 에 남은 평문 노드는 건너뛴다. 평문 Media 주소는 media_plain 으로 거절한다(PRD 140 · R17.4).
//
// 진행 중이던 요청: 연결 실패 · 503 으로 끝난 요청은 그 오류 그대로 바로 끝난다(재시도하지 않는다 —
// 호출자는 Offline 으로 보고 sessionRestored/onlineChanged 뒤 다시 한다). 401 을 받은 요청은 조용히 다시
// 로그인한 뒤 한 번 다시 보내고, 그사이 Reconnecting · LoggedOut 이 되면 code "offline" 오류로 끝난다.
//
// 자격 증명은 메모리에만 두고 logout 때 지운다. 디스크(appDataDir()/nodes.json)에는 노드 목록만 쓴다.
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>

#include "net/rest_client.h"
#include "net/sse_client.h"
#include "nvrcore/dto.h"

class QTimer;

namespace nvr::client::net {

struct MediaEndpoint {
  QString host;
  quint16 port = 7081;
  QString node_id;
  int64_t from_us = 0, to_us = 0;
  QString ticket;  // 비면 token HELLO
  QString token;
};

class SessionManager : public QObject {
  Q_OBJECT
 public:
  enum class State { LoggedOut, LoggingIn, Online, Reconnecting };
  Q_ENUM(State)

  explicit SessionManager(QObject* parent = nullptr);
  ~SessionManager() override;

  RestClient* rest() { return rest_; }
  // 후보 = server_urls(순서대로) + 지난번에 기억한 노드(nodes.json). 첫 성공에서 멈춘다.
  void login(const QStringList& server_urls, const QString& user, const QString& password);
  void logout();
  State state() const { return state_; }
  const nvr::dto::LoginResponse& loginInfo() const { return info_; }
  QList<nvr::dto::ClusterNode> nodes() const;
  QString activeNodeId() const;
  QUrl activeUrl() const { return url_; }
  bool hasGlobalPermission(const QString& perm) const;
  // GET /api/v1/cameras/{id}/media-endpoint. 서버가 모르면(404 · 405 · 501) 로그인 노드의 media 주소
  // (ClusterNode.media, 없으면 REST 호스트:7081) + token 으로 대신한다.
  void fetchMediaEndpoint(const QString& camera, const QString& mode, int64_t from_us, int64_t to_us,
                          std::function<void(std::optional<MediaEndpoint>, ApiError)> done);
  // Media 쪽이 끊김을 알린다 → 장애 조치. reason 은 지금은 쓰지 않는다(화면은 원래 오류로 이유를 보인다).
  void reportConnectionLost(const QString& reason);
  // 잠긴 세션을 풀었다(LockManager 가 POST /auth/unlock 성공 뒤 부른다) → unlocked()
  void notifyUnlocked() { emit unlocked(); }

 signals:
  void stateChanged(nvr::client::net::SessionManager::State state);
  void loggedIn();
  void loginFailed(const nvr::client::net::ApiError& error);
  void failedOver(const QString& node_id, const QUrl& url, const QString& notice);
  void sessionRestored();
  void unlocked();
  void sseEvent(const nvr::client::net::SseEvent& ev);

 private:
  enum class Purpose { Login, Failover, Refresh };
  void setState(State s);
  void failLogin(const ApiError& error);
  void attempt(Purpose purpose, std::vector<QUrl> candidates, size_t index, ApiError last);
  void onLoginOk(Purpose purpose, const QUrl& url, const nvr::dto::LoginResponse& r);
  void startFailover();
  std::vector<QUrl> failoverCandidates() const;
  void releaseHeld(std::optional<ApiError> err);
  void clearSession();
  void saveNodes() const;
  static std::vector<QUrl> loadNodes();

  RestClient* rest_;
  RestClient* auth_;  // 로그인 시도 전용 — 401 이 rest_ 의 재로그인 흐름을 다시 건드리지 않도록 따로 둔다
  SseClient* sse_;
  QTimer* backoff_;
  State state_ = State::LoggedOut;
  QString user_, password_;
  std::vector<QUrl> login_urls_;
  nvr::dto::LoginResponse info_;
  QUrl url_;
  quint64 gen_ = 0;  // login · logout 마다 올려 늦게 도착한 응답을 버린다
  int rounds_ = 0;
  bool refreshing_ = false;
  std::vector<RestClient::Resume> held_;
};

}  // namespace nvr::client::net

Q_DECLARE_METATYPE(nvr::client::net::MediaEndpoint)
