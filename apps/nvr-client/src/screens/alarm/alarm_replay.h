#pragma once
// 알람 영상 왼쪽 칸(S16-02) — "이벤트 재생 · −5초 반복". 이벤트 5초 전부터 구간 끝까지 재생하고 끝나면 처음으로 돌아간다.
//   엔드포인트: GET /cameras/{id}/media-endpoint?mode=alarm_replay&event=<id>(EVENT · 그 알람 구간만 담은 티켓, PRD R8.9).
//               서버가 alarm_replay 를 모르면 mode=playback(PLAYBACK 권한)으로, media-endpoint 자체가 없으면 로그인 노드의
//               Media 주소 + token(SessionManager::fetchMediaEndpoint 의 대체)으로 붙는다.
//   Media: 티켓(없으면 token) HELLO → OPEN_PLAYBACK {cameras:[알람 카메라], start_us: 이벤트 −5초, speed 1}
//          → STREAM_INFO · FRAME 을 Playback 파이프라인에 넣는다(VideoWidget 이 그린다).
//   반복: 구간 끝을 넘은 프레임이 오면 seek(시작), EOS · 끝 GAP(next null)이면 같은 연결에서 다시 OPEN_PLAYBACK.
//   상태: 연결 중 · 재생 중 · 녹화 없음 · 권한 없음 · 서버 준비 중 · 오류(칸 가운데 글로 보인다).
#include <functional>
#include <memory>
#include <optional>

#include <QObject>
#include <QPointer>
#include <QString>

#include "common/media_types.h"
#include "net/session_manager.h"

namespace nvr::client::media {
class MediaConnection;
}
namespace nvr::client::video {
class LivePipeline;
}

namespace nvr::client::screens::alarm {

class AlarmReplay : public QObject {
  Q_OBJECT
 public:
  enum class State { Idle, Connecting, Playing, NoRecording, NoPermission, ServerPending, Error };
  using EndpointDone = std::function<void(std::optional<net::MediaEndpoint>, net::ApiError)>;
  // camera · event_id · [from_us, to_us) 의 재생 엔드포인트를 구한다
  using EndpointFn = std::function<void(const QString& camera, const QString& event_id, qint64 from_us, qint64 to_us, EndpointDone done)>;

  explicit AlarmReplay(EndpointFn endpoint, QObject* parent = nullptr);
  ~AlarmReplay() override;

  // 같은 알람이면 다시 열지 않는다
  void start(const QString& camera, const QString& event_id, qint64 opened_us);
  void stop();

  State state() const { return state_; }
  // 칸 가운데 보일 글(재생 중이면 빈 문자열)
  QString message() const;
  video::LivePipeline* pipeline() const { return pipeline_.get(); }
  qint64 fromUs() const { return from_us_; }
  qint64 toUs() const { return to_us_; }
  // 처음으로 돌아간 횟수(시험용)
  int loops() const { return loops_; }
  QString camera() const { return camera_; }

  // SessionManager 로 엔드포인트를 구하는 기본 길(alarm_replay → playback → 노드 Media + token)
  static EndpointFn sessionEndpoint(net::SessionManager* session);

 signals:
  void stateChanged();

 private:
  void setState(State s, const QString& message = {});
  void open();
  void loop(bool reopen);

  EndpointFn endpoint_;
  std::unique_ptr<video::LivePipeline> pipeline_;
  QPointer<media::MediaConnection> conn_;
  QString camera_, event_;
  qint64 opened_us_ = 0, from_us_ = 0, to_us_ = 0;
  uint32_t stream_ = 0;
  quint64 gen_ = 0;
  int loops_ = 0;
  int frames_ = 0;       // 이번 반복에 받은 프레임
  bool seeking_ = false; // seek 뒤 구간 밖 프레임은 버린다
  State state_ = State::Idle;
  QString message_;
};

}  // namespace nvr::client::screens::alarm
