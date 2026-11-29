#pragma once
// 그리드 뷰(계약 13) — LayoutModel 탭 하나의 그리드를 타일로 배치하고, 칸마다 ILiveSource 로 라이브를 연다.
// 같은 칸(왼쪽 위 위치)에 같은 카메라가 남으면 타일과 연결을 그대로 쓴다. 그리드 위치 QPoint 는 grid_engine 과 같이
// x = 열, y = 행이다.
#include <functional>
#include <map>
#include <optional>
#include <vector>

#include <QLoggingCategory>
#include <QPoint>
#include <QPointer>
#include <QRect>
#include <QSize>
#include <QString>
#include <QTimer>
#include <QWidget>

class QMimeData;

#include "gridview/live_source.h"
#include "gridview/tile_widget.h"
#include "layout/layout_model.h"

namespace nvr::client::gridview {

// 그리드 키 진단(KEY-07 — 분리 창 실제 Return): 클릭 선택 · 격자 Return · maximizeSelected 돌아간 까닭 · 그리드 동작 · activeGrid.
// 기본 꺼짐 — QT_LOGGING_RULES="nvr.keys.debug=true" 로 켠다(탭 id · 칸 좌표만, 계정 · 이름 없음).
Q_DECLARE_LOGGING_CATEGORY(lcKeys)

// 크기 변경(디바운스 뒤)을 소스에 다시 알릴지(R20.1). 서버는 높이로 단계를 고르므로 높이만 본다:
// 줄어들면 바로, 커질 때는 지금 요청보다 20% 넘게 커져야 한다(경계에서 단계가 오르내리지 않게). 빈 크기는 무시.
bool needsRestep(QSize current_req, QSize new_px);

class GridView : public QWidget {
  Q_OBJECT
 public:
  static constexpr int kGapPx = 2;
  static constexpr int kRestepDebounceMs = 500;

  // model · source 는 소유하지 않고 이 뷰보다 오래 살아야 한다. source 가 nullptr 이면 영상을 열지 않는다.
  GridView(layout::LayoutModel* model, const QString& tab, ILiveSource* source, QWidget* parent = nullptr);
  ~GridView() override;

  QString tabId() const { return tab_; }
  // 크기가 바뀐 뒤 사다리 재요청(kRestepDebounceMs 디바운스)을 아직 기다리는 중인가 — 시험이 고정 시간 대신 이것을 기다린다
  bool restepPending() const { return restep_timer_.isActive(); }
  // 이름 · 지역 경로 · 볼 권한. 넣지 않으면 이름 = 카메라 id, 권한 있음.
  void setCameraInfo(std::function<CameraLabel(QString camera)> info);
  void setRecording(const QString& camera, bool recording);
  // 서버 recording_state 그대로(gap 이면 공백 시작 UTC μs, 0 = 지금). setRecording 은 이것의 줄임이다.
  void setRecordingState(const QString& camera, RecordingState state, int64_t gap_since_us = 0);
  // T3(critical 이면 T3s). 확인(clearEvent)할 때까지 유지한다.
  void flashEvent(const QString& camera, const QString& type, int64_t ts_us, bool critical = false);
  void clearEvent(const QString& camera);
  // T12 — 모든 타일이 마지막 화면을 멈추고 녹화 표시는 다시 받을 때까지 "확인 중"
  void setFailover(bool on);
  bool failover() const { return failover_; }
  // T13 — 영상 · 녹화 · 이벤트 표시는 그대로, 선택 · 끌어 놓기 · 키 · 칸 편집만 막는다
  void setTileLocked(bool locked);
  bool tileLocked() const { return locked_; }
  void setOverlayMode(video::OverlayMode mode);
  video::OverlayMode overlayMode() const { return overlay_; }
  // 모든 타일(뒤에 생기는 타일 포함)의 시계. 시험이 가짜 시계를 넣는다.
  void setClock(TileClock clock);

  // cells 순서와 같은 순서
  const std::vector<TileWidget*>& tiles() const { return tiles_; }
  // (r,c) 를 덮는 타일. 없으면 nullptr.
  TileWidget* tileAt(int r, int c) const;
  // 선택한 칸(왼쪽 위 위치). 선택이 없으면 nullopt.
  std::optional<QPoint> currentCell() const { return current_; }
  // Shift+클릭 범위를 병합 칸까지 넓힌 영역(행열). 선택이 없으면 빈 QRect.
  QRect selectionArea() const;
  // 최대화한 칸(왼쪽 위 위치)
  std::optional<QPoint> maximizedCell() const { return maximized_; }

 public slots:
  // extend 면 기준 칸부터 (r,c) 까지 직사각형 범위를 고른다(Shift+클릭).
  void selectCell(int r, int c, bool extend = false);
  // 지금 칸에서 이웃 칸으로(dr, dc 는 −1 · 0 · 1). 선택이 없으면 왼쪽 위 칸을 고른다.
  void moveSelection(int dr, int dc);
  void maximizeSelected();
  void restoreMaximized();
  void mergeSelection();
  void unmergeSelected();
  void clearSelected();

 signals:
  void selectionChanged();
  // 빈 탭 안내의 [분할 편집]. 조립이 'grid.edit {tab}' 의도로 잇는다.
  void gridEditRequested(const QString& tab);

 protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void showEvent(QShowEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  // S15-04: 더블클릭 = 그 타일 최대화 · 최대화 중이면 복귀. 휠 = 그 타일 디지털 줌.
  void mouseDoubleClickEvent(QMouseEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void dragEnterEvent(QDragEnterEvent* event) override;
  void dragMoveEvent(QDragMoveEvent* event) override;
  void dragLeaveEvent(QDragLeaveEvent* event) override;
  void dropEvent(QDropEvent* event) override;

 private:
  const layout::Grid* grid() const;
  // 모델 → 타일(재사용 · 연결 열고 닫기) → 배치
  void sync();
  // 타일 위치를 정하고, 아직 못 연 칸은 열고, 크기 변경은 디바운스한다.
  void layoutTiles();
  void restep();
  CameraLabel labelFor(const QString& camera) const;
  void openTile(TileWidget* tile);
  void closeTile(TileWidget* tile);
  QSize tilePx(const TileWidget* tile) const;
  // 그 위치(뷰 좌표)에 보이는 타일
  TileWidget* tileAtPos(const QPoint& pos) const;
  void applySelection();
  void clearDropTargets();
  bool acceptsDrag(const QMimeData* mime) const;
  void dropCameras(const layout::Cell& target, const QStringList& cameras);
  // 칸이 모두 비면 빈 탭 안내(S1-13)를 그리드 가운데에 띄운다
  void updateEmptyTab();

  layout::LayoutModel* model_;
  QString tab_;
  ILiveSource* source_;
  std::function<CameraLabel(QString)> info_;
  std::map<QString, std::pair<RecordingState, int64_t>> recording_;
  std::vector<TileWidget*> tiles_;
  std::optional<QPoint> anchor_, current_, maximized_;
  video::OverlayMode overlay_ = video::OverlayMode::Off;
  QTimer restep_timer_;
  QPoint press_pos_;
  QPointer<TileWidget> pressed_;
  // 고해상도 휠은 120 보다 작은 angleDelta 로 여러 번 온다 — 같은 타일 · 같은 방향으로 모아 120 마다 줌 한 단계
  QPointer<TileWidget> wheel_tile_;
  int wheel_acc_ = 0;
  bool failover_ = false, locked_ = false;
  TileClock clock_;
  QWidget* empty_tab_;
  QWidget* empty_close_;
};

}  // namespace nvr::client::gridview
