#pragma once
// 카메라 타일(S1-10 · T1–T9, 계약 13). VideoWidget 위에 상단(이름 · 지역 경로 · 상태 배지) /
// 하단(OSD 시각 · SUB/MAIN · 해상도 · fps) / 가운데 안내 · 테두리를 덧그린다.
// 마우스 · 드롭은 GridView 가 받는다(타일 전체가 마우스에 투명하다).
#include <cstdint>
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
};

// 상단 배지 하나 — 아이콘(없으면 빈 이름) + 글자. 색은 영상 고정색(두 테마 공통).
struct TileBadge {
  QString icon, text;
  QColor icon_color, text_color;
};

// 표시 상태 집합. 빈 칸은 T2 · T9 만, 권한 없음(T6)이면 영상 상태(T1 · T4 · T5 · T7 · T8)는 없다.
std::set<TileState> tileStates(const LiveStatus& status, const TileFlags& flags);

class TileWidget : public QWidget {
  Q_OBJECT
 public:
  // 이벤트 표시(T3)를 유지하는 시간
  static constexpr int kEventShowMs = 10000;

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
  void setSelected(bool selected);
  // T9. swap_hint 면 'Shift 교환' 도 안내한다(타일 끌기).
  void setDropTarget(bool on, bool swap_hint = false);
  void flashEvent(const QString& type, int64_t ts_us);
  void setOverlayMode(video::OverlayMode mode);

  video::VideoWidget* video() const { return video_; }
  std::set<TileState> states() const;
  // 덧그리는 글(시험에서도 본다)
  QString titleText() const;    // 이름 · 지역 경로
  QString badgeText() const;    // 상단 오른쪽 상태 배지
  QString streamText() const;   // 하단 OSD 시각 · SUB/MAIN · 해상도 · fps
  QString messageText() const;  // 가운데 안내(빈 칸 · 연결 중 · T4 · T5 · T6 · T9)
  QString messageIcon() const;  // 가운데 안내 앞 아이콘(오류면 x-circle-fill, 없으면 빈 이름)
  std::vector<TileBadge> badges() const;  // 상단 오른쪽 배지, 왼쪽부터 그리는 순서

 protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 private:
  friend class TileOverlay;
  LiveStatus status() const { return handle_ ? handle_->status() : LiveStatus{}; }
  bool eventActive() const;
  // 상단 · 하단 띠 높이(이름 · OSD 한 줄)
  int barHeight() const;
  void refresh();

  layout::Cell cell_;
  QString camera_;
  CameraLabel label_;
  QPointer<LiveHandle> handle_;
  QSize requested_px_;
  std::optional<bool> recording_;
  bool selected_ = false, drop_target_ = false, swap_hint_ = false, i_only_ = false;
  QString event_type_;
  int64_t event_ts_us_ = 0, event_until_us_ = 0;
  video::VideoWidget* video_;
  QWidget* overlay_;
  QTimer tick_;  // OSD 시각 · 재시도 초 · 이벤트 만료를 1초마다 다시 그린다
};

}  // namespace nvr::client::gridview
