#pragma once
// 타일 · 그리드 뷰가 라이브 영상을 받는 접점(계약 13). 그리드는 Media 연결을 모른다 — 조립(c11)이 ILiveSource 를 구현한다.
#include <cstdint>

#include <QObject>
#include <QSize>
#include <QString>

#include "video/live_pipeline.h"

namespace nvr::client::gridview {

// 디자인 문서 '카메라 타일 상태' 표 그대로. 여러 개가 겹칠 수 있다.
enum class TileState {
  T0Connecting,
  T1Recording,
  T2Selected,
  T3Event,
  T3sCritical,
  T4Reconnecting,
  T5AuthFailed,
  T6Forbidden,
  T7MainSwitch,
  T8DecoderOverload,
  T9DropTarget,
  T10NotRecording,
  T11RecordingGap,
  T12Failover,
  T13Locked
};

// "T0" … "T13" · "T3s"(E2E 의 property("tileState") 값)
QString tileStateId(TileState state);

// 서버 recording_state(recording · not_recording · gap). 아직 받지 못했으면 Unknown.
enum class RecordingState { Unknown, Recording, NotRecording, Gap };

struct LiveStatus {
  enum class Conn { Idle, Connecting, Live, Reconnecting, AuthFailed, Forbidden, Error } conn = Conn::Idle;
  int attempt = 0;
  int64_t next_retry_us = 0;  // 다음 시도 시각(monoUs), 0 = 없음
  QString reason;
  bool main_stream = false, switching = false, i_only = false;
  QString profile;
  QSize video_size;
  double fps = 0;
  friend bool operator==(const LiveStatus&, const LiveStatus&) = default;
};

// 카메라 하나의 라이브 연결. 파이프라인은 이 객체가 소유한다(자식).
class LiveHandle : public QObject {
  Q_OBJECT
 public:
  explicit LiveHandle(QObject* parent = nullptr);

  video::LivePipeline* pipeline() const { return pipeline_; }
  LiveStatus status() const { return status_; }
  // 값이 바뀔 때만 statusChanged
  void setStatus(LiveStatus status);

 signals:
  void statusChanged();

 private:
  video::LivePipeline* pipeline_;
  LiveStatus status_;
};

// open 은 owner 를 부모로 하는 LiveHandle 을 돌려준다(못 열면 nullptr). tile_px 는 장치 픽셀(R20.1).
// close 뒤에는 부르는 쪽이 handle 을 더 쓰지 않고 deleteLater 한다 — 소스는 close 안에서 수신만 멈추면 된다
// (소스가 직접 지워도 된다). 소스는 자기를 쓰는 GridView 보다 오래 살아야 한다.
class ILiveSource {
 public:
  virtual ~ILiveSource() = default;
  virtual LiveHandle* open(const QString& camera, QSize tile_px, QObject* owner) = 0;
  virtual void resize(LiveHandle*, QSize tile_px) = 0;
  virtual void close(LiveHandle*) = 0;
};

// 타일 머리글 정보(setCameraInfo). can_view 가 거짓이면 T6 — 영상을 요청하지 않는다.
struct CameraLabel {
  QString name, area_path;
  bool can_view = true;
};

}  // namespace nvr::client::gridview
