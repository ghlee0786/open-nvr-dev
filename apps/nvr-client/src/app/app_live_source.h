#pragma once
// 그리드 타일의 라이브 영상 공급(ILiveSource 구현, 조립 c11).
//   카메라마다: fetchMediaEndpoint(live) → MediaConnection(티켓 HELLO) → OPEN_LIVE(auto, tile_px)
//   → STREAM_INFO 를 LivePipeline::setStreamInfo, FRAME 을 pushFrame.
// 티켓 하나가 카메라 하나에 묶이므로 라이브마다 연결 하나다. 연결은 모두 미디어 스레드 하나에서 돈다 —
// 프레임은 그 스레드에서 바로 파이프라인에 넣고(GUI 스레드를 거치지 않는다), 상태 신호만 GUI 스레드로 넘긴다.
//
// 상태(LiveStatus): Connecting → Live. 실패는
//   session_locked(세션 잠금, PRD R8.6) → 열린 연결의 알림이면 그대로 둔다(서버가 조작 잠금이면 계속, 화면 잠금이면 해제 뒤 이어 보낸다).
//   잠긴 동안의 HELLO · OPEN · media-endpoint 거절이면 Reconnecting + 이유 — SessionManager::unlocked 에 바로 다시 연다.
//   unauthorized → AuthFailed · forbidden → Forbidden(둘 다 재시도 멈춤) · 그 밖 → Error/Reconnecting + 백오프 1→2→5초.
// Media 끊김 → SessionManager::reportConnectionLost(장애 조치) 뒤 sessionRestored 에 열려 있던 라이브를 모두 다시 연다.
// 새 연결은 늘 새 엔드포인트(새 티켓)를 받아 연다 — 티켓 만료를 따로 따지지 않는다.
// prefetch(순환의 다음 탭) → OPEN_LIVE{prefetch:true} 로 서버 채널 · GOP 캐시만 준비해 두고, 같은 카메라의 open 이 이어받아 CONTROL{play}.
// resize → 같은 연결에서 CLOSE + OPEN_LIVE(새 tile_px). 새 단계 첫 화면까지 이전 화면을 유지한다(switching).
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <vector>

#include <QObject>
#include <QPointer>
#include <QSize>
#include <QString>

#include "gridview/live_source.h"

class QThread;
class QTimer;

namespace nvr::client::net {
class SessionManager;
}
namespace nvr::client::media {
class MediaConnection;
}

namespace nvr::client::app {

class AppLiveSource : public QObject, public gridview::ILiveSource {
  Q_OBJECT
 public:
  // session 은 이 객체보다 오래 살아야 한다.
  explicit AppLiveSource(net::SessionManager* session, QObject* parent = nullptr);
  ~AppLiveSource() override;

  gridview::LiveHandle* open(const QString& camera, QSize tile_px, QObject* owner) override;
  void resize(gridview::LiveHandle* handle, QSize tile_px) override;
  void close(gridview::LiveHandle* handle) override;

  struct PrefetchTile {
    QString camera;
    QSize tile_px;
  };
  // 곧 열 타일들을 미리 연결한다(앞서 미리 연결해 두고 쓰지 않은 것은 버린다).
  void prefetch(const std::vector<PrefetchTile>& tiles);
  // 아직 open 이 이어받지 않은 것을 버린다.
  void cancelPrefetch();

  // 열려 있는 라이브 수(시험용 — 미리 연결한 것 포함)
  int liveCount() const { return static_cast<int>(lives_.size()); }

 private:
  struct Sink;
  struct Live;

  gridview::LiveHandle* start(const QString& camera, QSize tile_px, QObject* owner, bool prefetch);

  Live* find(gridview::LiveHandle* handle) const;
  Live* find(quint64 id, quint64 gen) const;
  // 엔드포인트부터 다시 연다(세션이 Online 이 아니면 sessionRestored · loggedIn 을 기다린다).
  void attempt(Live& l);
  void connectMedia(Live& l, const QString& host, quint16 port, const QString& ticket, const QString& token);
  // 연결을 버린다(늦게 온 신호는 gen 으로 버린다).
  void dropConnection(Live& l);
  void retryLater(Live& l, gridview::LiveStatus::Conn conn, const QString& reason);
  // 장애 조치 중 — sessionRestored 가 다시 연다
  void waitSession(Live& l, const QString& reason);
  // 세션이 잠겨 열지 못했다 — unlocked 에 바로, 그 신호가 없으면 백오프로 다시 연다
  void waitUnlock(Live& l, const QString& reason);
  void fail(Live& l, gridview::LiveStatus::Conn conn, const QString& reason);
  void resumeAll();
  void remove(quint64 id);
  // 카메라의 record_profile(GET /cameras/{id}) 을 한 번 묻는다 — STREAM_INFO profile 토큰이 녹화(MAIN) 인지 가린다
  void askRecordProfile(const QString& camera);
  bool isMain(const QString& camera, const QString& profile) const;

  net::SessionManager* session_;
  QThread* thread_;  // 미디어 연결들이 도는 스레드
  std::map<quint64, std::unique_ptr<Live>> lives_;
  quint64 next_id_ = 1;
  std::map<QString, QString> record_profile_;  // 카메라 → record_profile 토큰(받은 것만)
  std::set<QString> record_asked_;
};

}  // namespace nvr::client::app
