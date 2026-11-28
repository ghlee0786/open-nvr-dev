#pragma once
// 재생 영상 — 카메라 목록 · 동기 여부 · 위치 · 배속을 받아 Media 연결(주 연결 + 다른 노드 구간 연결)로 OPEN_PLAYBACK · CONTROL 을 보내고,
// 카메라마다 디코딩 파이프라인(재생 모드)에 프레임을 넣는다. 타일 상태와 지금 위치를 신호로 알린다.
//   동기 켬: OPEN_PLAYBACK 하나에 카메라 전부 — 서버의 한 시계로 같은 시각을 보낸다. 제어는 그 스트림 하나로.
//   동기 끔: 카메라마다 OPEN_PLAYBACK — 제어는 고른 타일(target)의 스트림에만 간다.
// 연결은 token HELLO 로 연다 — 티켓 HELLO 는 연결을 카메라 하나에 묶어 동기 재생(여러 카메라 한 스트림)을 막는다.
// 서버가 카메라마다 하위 stream_id 로 STREAM_INFO 를 보내므로 그 camera 로 타일을 찾는다.
// 역재생은 I-frame 만 보인다(서버는 GOP 를 거꾸로 보내지만 GOP 안을 거꾸로 그리는 표시는 아직 없다).
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include "net/rest_client.h"
#include "net/session_manager.h"

namespace nvr::client {
struct EncodedFrame;
struct StreamInfo;
}  // namespace nvr::client
namespace nvr::client::media {
class MediaConnection;
}
namespace nvr::client::video {
class LivePipeline;
}

namespace nvr::client::screens::playback {

struct TileStatus {
  enum class State { Empty, Loading, Playing, Paused, Gap, Ended, Error, NoPermission, ServerPending };
  State state = State::Empty;
  QString camera;
  qint64 position_us = 0;  // 마지막으로 그린 프레임 시각(0 = 아직 없음)
  qint64 next_us = -1;     // Gap: 다음 녹화 시각(-1 = 없음)
  QString codec;           // "H.264 · 1920×1080"
  double speed = 1;        // 이 타일 스트림의 배속(동기 끔이면 타일마다 다를 수 있다)
  QString message;
};
// E2E 드라이버 · 시험용 상태 이름(empty loading playing paused gap ended error no_permission server_pending)
QString tileStateId(TileStatus::State s);

class PlaybackEngine : public QObject {
  Q_OBJECT
 public:
  using EndpointDone = std::function<void(std::optional<net::MediaEndpoint>, net::ApiError)>;
  // 재생 미디어 주소를 구한다(앱은 SessionManager::fetchMediaEndpoint, 시험은 가짜 서버 주소).
  using EndpointFn = std::function<void(const QString& camera, EndpointDone done)>;

  // 노드를 넘는 재생 계획(PRD R7.5 · R19.7) — 카메라의 from_us 부터 구간 목록(앱은 SessionManager::fetchPlaybackPlan).
  using PlanDone = std::function<void(std::vector<net::MediaEndpoint>, net::ApiError)>;
  using PlanFn = std::function<void(const QString& camera, qint64 from_us, PlanDone done)>;

  explicit PlaybackEngine(EndpointFn endpoint, QObject* parent = nullptr);
  ~PlaybackEngine() override;

  // 계획을 주면 카메라마다 지금 구간의 노드에서 재생한다: 주 연결(endpoint)의 노드는 주 연결로, 다른 노드는 그 구간 티켓 HELLO
  // 연결(카메라 하나)로. 경계 5초 전에 다음 구간 노드에 미리 연결하고(계획을 경계부터 다시 받는다 — 티켓 유효 60초), 경계 프레임 ·
  // GAP · EOS 에서 그 노드에 경계부터 이어 연다(미리 연결 전에 GAP · EOS 로 끝나면 그때 계획을 경계부터 다시 받는다). 닿지 않으면 alternates 를 차례로. 계획이 없으면 주 연결 하나(예전 그대로).
  // 역방향 재생은 경계를 넘지 않는다(앞 구간 계획을 받지 않는다).
  void setPlan(PlanFn plan) { plan_ = std::move(plan); }

  // 타일 순서대로의 카메라(같은 카메라는 한 번만). 열려 있으면 지금 위치에서 다시 연다.
  void setCameras(const QStringList& cameras);
  QStringList cameras() const { return cameras_; }
  void setSync(bool sync);
  bool sync() const { return sync_; }
  // 동기 끔일 때 제어를 받는 타일(그 밖에 위치 표시도 이 타일 기준)
  void setTarget(int index);
  int target() const { return target_; }

  // at_us 에서 지금 배속으로 연다(이미 열려 있으면 닫고 다시).
  void open(qint64 at_us);
  void close();
  // 연결 중(주소 · HELLO 대기)도 열린 것으로 본다 — 그동안의 제어는 연 뒤에 맞춘다
  bool isOpen() const { return hasStreams() || pending_open_.has_value(); }
  void play();
  void pause();
  void togglePlay();
  void seek(qint64 at_us);
  void setSpeed(double speed);
  // 일시정지 상태에서 한 프레임(재생 중이면 먼저 멈춘다)
  void step(int dir);
  // Media 연결을 끊는다(로그아웃 — 다음 사용자가 앞 사용자 토큰의 연결을 이어 쓰지 않게)
  void dropConnection();

  bool playing() const { return playing_; }
  double speed() const { return speed_; }
  qint64 position() const { return position_; }
  int tileCount() const { return static_cast<int>(tiles_.size()); }
  const TileStatus& status(int index) const { return tiles_.at(static_cast<size_t>(index)).status; }
  video::LivePipeline* pipeline(int index) const;

 signals:
  void tileChanged(int index);
  void tilesReset();  // 타일 수 · 파이프라인이 바뀜(타일 위젯이 다시 붙는다)
  void positionChanged(qint64 at_us);
  void playingChanged(bool playing);
  void speedChanged(double speed);
  // 서버가 모르는 명령(op) — 화면은 '서버 준비 중' 으로 알린다
  void commandUnsupported(QString op);

 private:
  // 다른 노드 연결 하나(티켓 HELLO — 카메라 하나). tries = 그 구간 endpoint + alternates, at = 연 시각(-1 = 미리 연결만)
  struct Remote {
    media::MediaConnection* conn = nullptr;
    uint32_t stream = 0;
    std::vector<net::MediaEndpoint> tries;
    size_t index = 0;
    qint64 at = -1;
  };
  struct Tile {
    QString camera;
    std::unique_ptr<video::LivePipeline> pipeline;
    TileStatus status;
    qint64 display_from_us = -1;
    bool playing = false;  // 이 타일 스트림이 재생 중인가(동기 끔이면 타일마다 다르다)
    std::vector<net::MediaEndpoint> plan;  // [0] = 지금 구간, 그 뒤 = 다음 구간들(계획이 없으면 빔)
    Remote remote;                         // 지금 구간을 받는 다른 노드 연결(주 연결이면 conn 없음)
    Remote next;                           // 경계 5초 전에 미리 연결한 다음 노드
    bool next_asked = false;
  };
  struct Stream {
    uint32_t id = 0;
    std::vector<int> tiles;
  };

  void rebuildTiles();
  bool hasStreams() const;
  void connectMedia();
  void openStreams(qint64 at_us);
  // 제어를 받을 스트림들(동기면 전부 하나, 아니면 target 의 것)
  std::vector<const Stream*> controlled() const;
  // 그 스트림들의 타일
  std::vector<int> controlledTiles() const;
  const Stream* streamOf(uint32_t id) const;
  int tileOfCamera(const QString& camera) const;
  // 하위 stream_id(또는 카메라 하나짜리 스트림의 stream_id) → 타일, 모르면 -1(닫은 스트림의 늦은 메시지)
  int tileOfStream(uint32_t id) const;
  void setState(int index, TileStatus::State s, const QString& message = {});
  void setStateAll(const std::vector<int>& tiles, TileStatus::State s, const QString& message = {});
  void onStreamInfo(const StreamInfo& info);
  void onPlaybackInfo(uint32_t id, uint32_t parent, qint64 display_from_us);
  void onFrame(EncodedFrame f);
  void onGap(uint32_t id, qint64 from_us, qint64 next_us);
  void onEos(uint32_t id);
  void onError(const QString& code, const QString& message, uint32_t id);
  void onDisconnected(const QString& reason);
  void onDecoded(int index);
  void control(const QString& op);
  // 계획이 있으면 카메라마다 받은 뒤 연다, 없으면 바로 openStreams
  void startOpen(qint64 at_us);
  bool onPrimary(const Tile& t) const;
  void deliver(int index, EncodedFrame f);
  void applyStreamInfo(int index, const StreamInfo& info);
  void gapTile(int index, qint64 next_us);
  void errorTile(int index, const QString& code, const QString& message);
  // 지금 구간에 다음 구간이 있어 경계에서 넘겼나
  bool crossEdge(int index);
  void preconnect(int index);
  void openSegment(int index, qint64 at_us);
  void detachTile(int index);
  void connectRemote(int index, Remote& r);
  void retryRemote(int index, media::MediaConnection* failed);
  static void dropRemote(Remote& r);
  void dropRemotes();
  // 이 타일이 제어를 받나(동기면 전부, 아니면 target)
  bool controls(int index) const { return sync_ || index == target_; }

  EndpointFn endpoint_;
  PlanFn plan_;
  QString primary_node_;  // 주 연결의 노드
  quint64 plan_gen_ = 0;  // 닫을 때마다 올린다 — 늦게 온 계획을 버린다
  media::MediaConnection* conn_ = nullptr;
  bool connecting_ = false;
  quint64 gen_ = 0;  // 연결을 버릴 때마다 올린다 — 늦게 온 주소 응답을 버린다
  QStringList cameras_;
  std::vector<Tile> tiles_;
  std::vector<Stream> streams_;
  std::map<uint32_t, int> sub_tile_;  // 하위 stream_id → 타일(열 때 서버 규칙으로 미리 계산)
  std::optional<qint64> pending_open_;  // 연결이 되면 열 위치
  QString last_op_;
  bool sync_ = true;
  bool playing_ = false;
  double speed_ = 1;
  int target_ = 0;
  qint64 position_ = 0;
};

}  // namespace nvr::client::screens::playback
