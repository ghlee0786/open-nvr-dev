#pragma once
// 비디오 위젯(계약 9). OpenGL 컨텍스트를 만들 수 있으면 안쪽 QOpenGLWidget 이 NV12/YUV420P 를 셰이더로 그리고,
// 못 만들면(오프스크린 등) 이 위젯이 QPainter + QImage(swscale 변환)로 그린다.
// frameReady 마다 update() 를 한 번 요청할 뿐 프레임을 쌓지 않는다 — 그릴 때 슬롯의 최신 프레임만 보고 표시 직후 markDisplayed.
#include <memory>

#include <QImage>
#include <QPointer>
#include <QWidget>

#include "video/live_pipeline.h"

class QPainter;

namespace nvr::client::video {

class GlVideoView;

// 지연 오버레이: 끔 · 한 줄 요약(수신→표시 p50/p99 · fps · HW/SW) · 자세히(단계별 표)
enum class OverlayMode { Off, Summary, Detail };
// 단축키 순환 순서: 끔 → 요약 → 자세히 → 끔
OverlayMode nextOverlayMode(OverlayMode mode);

class VideoWidget : public QWidget {
  Q_OBJECT
 public:
  explicit VideoWidget(QWidget* parent = nullptr);
  ~VideoWidget() override;

  // 파이프라인은 소유하지 않는다. nullptr 이면 떼어 낸다.
  void setPipeline(LivePipeline* pipeline);
  LivePipeline* pipeline() const { return pipeline_; }
  // 자세히는 위젯 높이가 이 값 이상일 때만 그린다 — 작은 타일을 덮지 않게 그보다 작으면 요약으로 그린다.
  static constexpr int kDetailMinHeight = 360;
  void setOverlayMode(OverlayMode mode);
  OverlayMode overlayMode() const { return overlay_; }
  // 지금 크기에서 실제로 그리는 모드
  OverlayMode effectiveOverlayMode() const;
  // 위에 덧그리는 것(타일 이름 줄)에 가리지 않게 오버레이를 이만큼 내려 그린다.
  void setOverlayTopInset(int px);
  // T7: 슬롯이 비어도(새 단계 · reset) 새 첫 화면이 올 때까지 이전 화면을 유지한다.
  void setHoldLastFrame(bool hold);
  // T4: 마지막 화면을 흐리게
  void setDimmed(bool dimmed);
  // 디지털 줌(1 · 2 · 4배, 가운데 기준) — 화면만 키운다(스트림 · 단계는 그대로)
  void setZoom(int factor);
  int zoom() const { return zoom_; }
  // 시험용: 마지막으로 표시한 프레임(없으면 빈 QImage)
  QImage lastFrameImage() const;
  // OpenGL 경로를 쓰는지(아니면 QPainter 소프트웨어 경로)
  bool usesOpenGl() const { return gl_ != nullptr; }

 protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 private:
  friend class GlVideoView;
  void requestRepaint();
  // 이번에 그릴 프레임(슬롯 최신 → 없으면 유지 중인 이전 화면). fresh 는 아직 표시하지 않은 새 프레임인지.
  std::shared_ptr<const VideoFrame> takeFrame(bool* fresh);
  void displayed(const std::shared_ptr<const VideoFrame>& frame);
  // 프레임을 종횡비를 지켜 넣을 사각형(위젯 좌표)
  QRect fitRect(const VideoFrame& frame) const;
  // 흐림 · 지연 오버레이를 덧그린다(두 경로 공용).
  void paintDecorations(QPainter& p) const;

  QPointer<LivePipeline> pipeline_;
  GlVideoView* gl_ = nullptr;
  std::shared_ptr<const VideoFrame> shown_;
  QImage image_;  // 소프트웨어 경로: shown_ 을 바꾼 것
  OverlayMode overlay_ = OverlayMode::Off;
  int overlay_top_ = 0;
  bool hold_ = false, dimmed_ = false;
  int zoom_ = 1;
};

}  // namespace nvr::client::video
