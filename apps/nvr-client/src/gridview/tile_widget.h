#pragma once
// 카메라 타일(S1-10 ~ S1-13 · T0–T13, 계약 13). VideoWidget 위에 상단 띠(이름 · 잠김 · 상태 배지) /
// 하단 칩(왼쪽 OSD 시각 · 오른쪽 스트림) / 가운데 안내 띠 · 테두리를 덧그린다. 모양은 Tile 캔버스를 따른다.
// 마우스 · 드롭은 GridView 가 받는다(타일 전체가 마우스에 투명하다).
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <vector>

#include <QColor>
#include <QPointer>
#include <QSize>
#include <QString>
#include <QTimer>
#include <QWidget>

#include "gridview/live_source.h"
#include "layout/layout.h"
#include "video/video_widget.h"

namespace nvr::client::gridview {

// 연결 상태 밖에서 타일이 아는 것
struct TileFlags {
  bool has_camera = false, can_view = true, recording = false, selected = false, event = false,
       drop_target = false, decoder_overload = false;
  bool not_recording = false, recording_gap = false;  // 서버 recording_state(T10 · T11)
  bool critical = false;           // event 가 심각 알람(T3s)
  bool awaiting_frame = false;     // Live 인데 첫 화면이 아직 없다(T0 의 "첫 I-frame 대기")
  bool connect_timed_out = false;  // T0 이 kConnectTimeoutMs 를 넘었다 → T4
  bool stalled = false;            // Live 인데 kStallMs 넘게 새 화면이 없다(무수신 = 끊김) → T4
  bool failover = false, locked = false;
};

// 시간 기반 상태(T0 경과 ms · 10초 초과, T3 깜박임, T11 경과 초, T4 · T5 재시도 초)가 읽는 시계.
// 비어 있으면 common/clock.h 의 monoUs · wallUs. 시험은 가짜 시계를 넣어 실제 시간을 기다리지 않는다.
// mono 는 LiveStatus::next_retry_us 와 같은 기준이어야 한다.
struct TileClock {
  std::function<int64_t()> mono_us, wall_us;
  int64_t mono() const;
  int64_t wall() const;
};

// 상단 배지 하나 — 아이콘(없으면 빈 이름) + 글자. 색은 영상 고정색(두 테마 공통).
struct TileBadge {
  QString icon, text;
  QColor icon_color, text_color;
};

// 표시 상태 집합. 빈 칸은 T2 · T9 · T13 만, 권한 없음(T6)이면 영상 · 녹화 상태는 없다.
std::set<TileState> tileStates(const LiveStatus& status, const TileFlags& flags);
// property("tileState") 에 쓸 대표 상태 하나(겹치면 더 급한 것). 없으면 nullopt.
std::optional<TileState> primaryTileState(const std::set<TileState>& states);
// 이벤트 테두리를 지금 그리는가 — 처음 kEventBlinkMs 동안 1초 주기로 깜박이고 그 뒤로는 늘 켠다.
bool eventBorderVisible(int64_t elapsed_us);

class TileWidget : public QWidget {
  Q_OBJECT
 public:
  // 이벤트(T3 · T3s) 테두리를 깜박이는 시간. 그 뒤로는 clearEvent 까지 유지한다.
  static constexpr int kEventBlinkMs = 10000;
  // 연결 중(T0)이 이보다 길면 끊김(T4)으로 본다
  static constexpr int kConnectTimeoutMs = 10000;
  // 화면이 오다가 이보다 오래 끊기면 끊김(T4)으로 본다(설계 T4 "무수신 5초 = 끊김"). 서버는 카메라가 멈춰도
  // 미디어 연결을 닫지 않으므로 타일이 직접 잰다.
  static constexpr int kStallMs = 5000;
  // 이보다 좁으면 이름만 남기고(지역 경로 뺌) 배지는 기호만 그린다
  static constexpr int kCompactWidth = 260;

  explicit TileWidget(QWidget* parent = nullptr);

  const layout::Cell& cell() const { return cell_; }
  // 칸의 카메라 id(빈 칸이면 빈 문자열)
  const QString& camera() const { return camera_; }
  void setCell(const layout::Cell& cell);
  const CameraLabel& label() const { return label_; }
  void setLabel(const CameraLabel& label);
  // 소유하지 않는다. nullptr 이면 뗀다.
  void setHandle(LiveHandle* handle);
  LiveHandle* handle() const { return handle_; }
  // 마지막으로 open · resize 에 보낸 tile_px
  QSize requestedPx() const { return requested_px_; }
  void setRequestedPx(QSize px) { requested_px_ = px; }

  // 서버가 녹화 상태를 아직 알려 주지 않았으면 nullopt — "녹화 안 됨" 대신 "녹화 상태 모름"(중립)으로 보인다.
  void setRecording(std::optional<bool> recording);
  // gap_since_us = 공백이 시작된 UTC μs(0 이면 지금). Gap 일 때만 쓴다.
  void setRecordingState(RecordingState state, int64_t gap_since_us = 0);
  RecordingState recordingState() const { return rec_; }
  void setSelected(bool selected);
  // T9. swap_hint 면 'Shift 교환' 도 안내한다(타일 끌기).
  void setDropTarget(bool on, bool swap_hint = false);
  // T3(critical 이면 T3s). clearEvent 까지 유지한다.
  void flashEvent(const QString& type, int64_t ts_us, bool critical = false);
  void clearEvent();
  // T12 — 마지막 화면을 멈춰 두고 REC 자리는 "확인 중"
  void setFailover(bool on);
  // T13 — 표시는 그대로, 자물쇠만 더한다(조작을 막는 것은 GridView)
  void setLocked(bool on);
  void setOverlayMode(video::OverlayMode mode);
  void setClock(TileClock clock);
  const TileClock& clock() const { return clock_; }

  video::VideoWidget* video() const { return video_; }
  // 디지털 줌(S15-04 휠 · 라이브 Z) — 1 · 2 · 4배. property("zoom") 으로도 보인다(E2E).
  int zoom() const;
  void setZoom(int factor);
  void cycleZoom();          // Z: 1 → 2 → 4 → 1
  void stepZoom(int dir);    // 휠: 위(+1)는 키우고 아래(−1)는 줄인다(1 · 4 에서 멈춤)
  std::set<TileState> states() const;
  // 덧그리는 글(시험에서도 본다)
  QString titleText() const;    // 이름 · 지역 경로
  QString badgeText() const;    // 상단 오른쪽 상태 배지
  QString osdText() const;      // 하단 왼쪽 OSD 시각(마지막 화면)
  QString streamText() const;   // 하단 오른쪽 SUB/MAIN · 해상도 · fps
  QString messageText() const;  // 가운데 안내(빈 칸 '+' · T0 · T4 · T5 · T6 · T8 · T9 · T12)
  QString messageIcon() const;  // 가운데 안내 앞 아이콘(없으면 빈 이름)
  std::vector<TileBadge> badges() const;  // 상단 오른쪽 배지, 왼쪽부터 그리는 순서
  // 이벤트 테두리를 지금 그리는가(깜박임의 켜진 쪽 · 유지 중). 움직임 줄이기면 깜박이지 않고 늘 그린다.
  bool eventBorderShown() const;
  // 이벤트 테두리 두께 — 보통 2px, 움직임 줄이기면 처음 kEventBlinkMs 동안 3px(깜박임 대신 정적 강조) 뒤 2px
  int eventBorderWidth() const;
  static constexpr int kEventBorder = 2;

 protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 private:
  friend class TileOverlay;
  LiveStatus status() const { return handle_ ? handle_->status() : LiveStatus{}; }
  bool awaitingFrame() const;
  bool stalled() const;
  // 상단 띠 높이(이름 한 줄 + 위아래 5px)
  int barHeight() const;
  void refresh();

  layout::Cell cell_;
  QString camera_;
  CameraLabel label_;
  QPointer<LiveHandle> handle_;
  QSize requested_px_;
  RecordingState rec_ = RecordingState::Unknown;
  int64_t gap_since_us_ = 0;
  bool selected_ = false, drop_target_ = false, swap_hint_ = false, i_only_ = false, got_frame_ = false,
       failover_ = false, locked_ = false;
  QString event_type_;
  bool event_critical_ = false;
  bool reduce_motion_ = false;  // 이벤트가 있는 동안 refresh 마다 ui::motion::reducedMotion() 을 읽어 둔다
  int64_t event_ts_us_ = 0, event_start_us_ = 0;  // event_start_us_ = clock_.mono(), 0 이면 이벤트 없음
  int64_t connect_since_us_ = 0;                  // T0 에 들어간 clock_.mono(), 0 이면 연결 중 아님
  int64_t last_frame_us_ = 0;                     // 마지막 화면이 온 clock_.mono(), 0 이면 아직 없음
  TileClock clock_;
  video::VideoWidget* video_;
  QWidget* overlay_;
  QTimer tick_;  // OSD 시각 · 경과(ms · 초) · 깜박임을 다시 그린다
};

}  // namespace nvr::client::gridview
