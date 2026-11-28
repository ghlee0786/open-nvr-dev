#pragma once
// 로그인 세션 · 이중화 장애 조치(계약 7, PRD R7.4 · R19.5).
//
// 장애 조치: REST 연결 실패 · SSE 끊김 · reportConnectionLost · 503 not_active 이면 Reconnecting 으로 가서
// 노드를 차례로(role active 먼저, 그다음 목록 순, 처음 로그인 후보는 그 뒤) 같은 자격 증명으로 다시 로그인한다.
// 한 바퀴가 다 실패하면 1→2→5초(그 뒤 5초) 쉬고 다시 돈다. 로그인 화면으로 떨어지지 않는다 —
// LoggedOut 으로 가는 것은 logout() · 서버가 자격 증명 자체를 거절했을 때(401 · 403) · 서버 인증서를 믿지 못할 때뿐이다:
//   사용자가 누른 로그인은 적은 주소의 tls_* 에서 바로 멈춘다(다른 주소에 같은 비밀번호로 이어 가지 않는다).
//   장애 조치 · 재로그인 · 기억한 노드(nodes.json)는 믿지 못하는 노드만 건너뛰고 trustFailures() 에 남긴다 — 비밀번호는 믿는
//   노드(고정 지문 일치, 또는 고정이 없고 CA · 이름 검증 통과)에만 간다. 한 바퀴가 모두 신뢰 실패면 failover_untrusted 로
//   멈추고, 끊긴 노드가 섞였으면 계속 다시 시도한다.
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
  std::vector<MediaEndpoint> alternates;  // 같은 구간을 가진 다른 닿는 노드(각자 티켓, 재생 계획에서만)
};

// 로그인하려다 서버 인증서를 믿지 못한 노드 하나(R17.4)
struct TrustFailure {
  QString host_port;    // "host:port"
  QString code;         // tls_untrusted · tls_mismatch · tls_failed
  QString fingerprint;  // tls_untrusted 면 처음 본 지문(표시용)
  int64_t at_us = 0;    // 마지막으로 본 시각(벽시계)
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
  // 마지막 login() 의 주소 · 사용자(비밀번호는 없다)와 차례 — 실패를 보이는 쪽이 "지금" 계정을 알게(로그아웃 뒤에도 남는다).
  QStringList lastServers() const { return last_servers_; }
  QString lastUser() const { return last_user_; }
  quint64 loginSerial() const { return login_serial_; }
  // 사용자가 누른 로그인이 신뢰 실패로 멈춘 노드(아니면 없음)
  std::optional<TrustFailure> loginTrustFailure() const { return login_trust_failure_; }
  // 장애 조치 · 재로그인 · 기억한 노드에서 믿지 못해 건너뛴 노드들(노드 · 코드마다 하나). 나중에 성공해도 지우지 않는다.
  const QList<TrustFailure>& trustFailures() const { return trust_failures_; }
  bool hasGlobalPermission(const QString& perm) const;
  // 로그인 응답의 must_rename(인증 구성의 금지 이름 계정 — R8.5). 이름을 바꾸기 전에는 REST 가 403 rename_required
  bool mustRename() const { return must_rename_; }
  // GET /api/v1/cameras/{id}/media-endpoint. 서버가 모르면(404 · 405 · 501) 로그인 노드의 media 주소
  // (ClusterNode.media, 없으면 REST 호스트:7081) + token 으로 대신한다.
  void fetchMediaEndpoint(const QString& camera, const QString& mode, int64_t from_us, int64_t to_us,
                          std::function<void(std::optional<MediaEndpoint>, ApiError)> done);
  // 재생 계획(PRD R7.5) — media-endpoint(playback) 의 endpoints[] 를 모두: 구간마다 노드 · 티켓 · alternates. 서버가 media-endpoint 를
  // 모르면 fetchMediaEndpoint 의 한 endpoint 규칙 그대로(구간 하나).
  void fetchPlaybackPlan(const QString& camera, int64_t from_us, int64_t to_us,
                         std::function<void(std::vector<MediaEndpoint>, ApiError)> done);
  // Media 쪽이 끊김을 알린다 → 장애 조치. reason 은 지금은 쓰지 않는다(화면은 원래 오류로 이유를 보인다).
  void reportConnectionLost(const QString& reason);
  // 잠긴 세션을 풀었다(LockManager 가 POST /auth/unlock 성공 뒤 부른다) → unlocked()
  void notifyUnlocked() { emit unlocked(); }
  // 잠금 덮개가 있는 동안(LockManager 가 알린다)은 저장한 비밀번호로 다시 로그인하지 않는다 — 새 세션은 잠겨 있지 않다(PRD R7.7 ·
  // R8.6 「잠긴 세션은 잠긴 채로 이어진다」). 끊기면 지금 토큰이 살아 있는지만 확인해 같은 세션을 잇는다.
  void setLocked(bool locked);
  bool isLocked() const { return locked_; }
  // 잠긴 동안 세션이 끝난 것을 알았다(서버가 토큰을 401 로 거절) — 풀 때 입력한 비밀번호로 새로 로그인해야 한다
  bool sessionEnded() const { return session_ended_; }
  // 장애 조치 때 같은 세션을 이을 재개 비밀(resume_secret)을 가졌나(S14-08 재개 자격)
  bool hasResumeSecret() const { return !resume_secret_.isEmpty(); }
  // 로그인 · 재개 응답의 세션 절대 만료(session.absolute_until_us, µs) — 재개로 늘지 않는다. 0 = 알리지 않음(옛 서버)
  qint64 absoluteUntilUs() const { return info_.session.absolute_until_us; }
  // 잠긴 동안 세션이 있던 노드에 닿지 못한 채 이만큼 지나면(새 Active 승격) 다른 노드의 401 도 세션 끝의 증거로 센다(시험이 줄인다)
  void setPromotionGraceMs(int ms) { promotion_grace_ms_ = ms; }
  // 잠금 풀기 + 새 로그인. done 의 code 가 비면 성공(Online).
  void unlockWithLogin(const QString& password, std::function<void(ApiError)> done);
  // 서버가 이 세션을 잠근 것 같다(REST 423 · SSE session · Media session_locked) → lockHinted()
  void notifyLockHint() { emit lockHinted(); }

 signals:
  void stateChanged(nvr::client::net::SessionManager::State state);
  void loggedIn();
  void loginFailed(const nvr::client::net::ApiError& error);
  void signedOut();  // logout() 을 불렀을 때만(실패 · 거절로 LoggedOut 이 된 것은 loginFailed)
  void failedOver(const QString& node_id, const QUrl& url, const QString& notice);
  void sessionRestored();
  void unlocked();
  void lockHinted();
  void sessionEndedChanged();
  void trustFailuresChanged();
  void sseEvent(const nvr::client::net::SseEvent& ev);

 private:
  enum class Purpose { Login, Failover, Refresh };
  void setState(State s);
  void failLogin(const ApiError& error);
  void addTrustFailure(const TrustFailure& failure);
  void recordTrustFailure(const QUrl& url, const QString& code);
  void attempt(Purpose purpose, std::vector<QUrl> candidates, size_t index, ApiError last);
  void onLoginOk(Purpose purpose, const QUrl& url, const nvr::dto::LoginResponse& r);
  void startFailover();
  // 장애 조치 한 바퀴 — 잠긴 동안이면 probe, 아니면 세션 재개(resumeAttempt)
  void runFailover();
  // POST /auth/resume {token, resume_secret}(PRD R7.7) — 같은 세션을 이 노드에서 잇는다. 401 이면 세션 끝(재인증 카드)
  void resumeAttempt(std::vector<QUrl> candidates, size_t index);
  // 노드 발견(PRD R7.7) — 후보마다 GET /cluster/whois. state=active 이면서 아는 가장 큰 epoch 이상인 노드 중 epoch 가 가장 큰
  // 곳에만 재개한다 · 잠긴 동안은 그곳만 probe(고립된 옛 Active · 내려간 옛 노드에 붙지 않게). whois 로 답한 노드가 없으면(단일 서버 · 옛 판 · 모두 닿지 않음 · 믿지 못함)
  // 후보 순서대로 재개하고, 답했는데 받을 Active 가 없으면 1초 뒤 다시 묻는다.
  void discover(std::vector<QUrl> candidates, size_t index, std::optional<QUrl> best, qint64 best_epoch, int answered);
  // 지금 토큰으로 GET /me — 살아 있는 노드(200 · 423 · 403)면 같은 세션을 잇는다
  void probe(std::vector<QUrl> candidates, size_t index);
  void resumeOn(const QUrl& url);
  void setSessionEnded(bool ended);
  bool knownActive(const QUrl& url) const;
  void unlockAttempt(std::vector<QUrl> candidates, size_t index, const QString& password, std::function<void(ApiError)> done, ApiError last);
  std::vector<QUrl> failoverCandidates() const;
  void releaseHeld(std::optional<ApiError> err);
  void clearSession();
  void saveNodes() const;
  // 기억한 노드 — 적은 주소(site) 하나라도 그 목록의 노드일 때만(같은 사이트), 판 표시(version 2) 없는 옛 파일은 버린다(S0 · N5)
  static std::vector<QUrl> loadNodes(const std::vector<QUrl>& site);

  RestClient* rest_;
  RestClient* auth_;  // 로그인 시도 전용 — 401 이 rest_ 의 재로그인 흐름을 다시 건드리지 않도록 따로 둔다
  SseClient* sse_;
  QTimer* backoff_;
  State state_ = State::LoggedOut;
  QString user_, password_;
  qint64 max_epoch_ = -1;  // whois 로 본 가장 큰 epoch — 이보다 작은 epoch 의 active 는 옛 Active 다(R7.7)
  QString resume_secret_;  // 로그인 · 재개 응답의 resume_secret — 메모리에만(PRD R7.7), 재개 때마다 새 값
  bool must_rename_ = false;
  std::vector<QUrl> login_urls_;
  nvr::dto::LoginResponse info_;
  QUrl url_;
  quint64 gen_ = 0;  // login · logout 마다 올려 늦게 도착한 응답을 버린다
  int rounds_ = 0;
  QStringList last_servers_;
  QString last_user_;
  quint64 login_serial_ = 0;
  int promotion_grace_ms_ = 15000;
  bool ended_by_home_ = false;  // 세션이 끝난 근거가 세션 노드의 401 이다(내 토큰을 서버가 거절함)
  qint64 home_lost_ms_ = 0;  // 잠긴 동안 세션이 있던 노드(url_)에 처음 닿지 못한 때(steady), 0 = 닿음
  int probe_401_ = 0, probe_reached_ = 0;  // 잠긴 동안 확인 한 바퀴에서 401 · 닿은(답한) 노드 수
  int round_trust_ = 0, round_other_ = 0;  // 장애 조치 한 바퀴의 신뢰 실패 · 그 밖의 실패 수
  // 노드 발견 한 바퀴에서 연결되지 않은 노드(network · timeout)는 같은 바퀴의 probe · 재개에서 건너뛴다 — 죽은 노드에 한 바퀴에
  // 두 번(Windows 는 연결 거부까지 수 초) 묻지 않게. 건너뛴 수는 재개의 「그 밖의 실패」로 센다.
  std::vector<QUrl> round_reached_;
  int round_unreachable_ = 0;
  std::optional<TrustFailure> login_trust_failure_;
  QList<TrustFailure> trust_failures_;
  bool refreshing_ = false;
  bool locked_ = false, session_ended_ = false;
  std::vector<RestClient::Resume> held_;
};

}  // namespace nvr::client::net

Q_DECLARE_METATYPE(nvr::client::net::MediaEndpoint)
