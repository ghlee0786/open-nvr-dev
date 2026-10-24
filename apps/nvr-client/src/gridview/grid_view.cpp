#include "gridview/grid_view.h"

#include <algorithm>
#include <utility>

#include <QApplication>
#include <QDrag>
#include <QDragEnterEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>

#include "common/json_util.h"
#include "layout/grid_engine.h"
#include "layout/mime.h"
#include "ui/theme.h"

namespace nvr::client::gridview {

bool needsRestep(QSize current_req, QSize new_px) {
  if (new_px.isEmpty()) return false;
  if (current_req.isEmpty()) return true;
  if (new_px.height() < current_req.height()) return true;
  return int64_t{new_px.height()} * 5 > int64_t{current_req.height()} * 6;
}

GridView::GridView(layout::LayoutModel* model, const QString& tab, ILiveSource* source, QWidget* parent)
    : QWidget(parent), model_(model), tab_(tab), source_(source) {
  setFocusPolicy(Qt::StrongFocus);
  // 키보드 대상은 선택 타일 테두리로 보인다 — 그리드 전체에 포커스 링을 두르지 않는다.
  setProperty("nvrOwnFocus", true);
  setAcceptDrops(true);
  restep_timer_.setSingleShot(true);
  restep_timer_.setInterval(kRestepDebounceMs);
  connect(&restep_timer_, &QTimer::timeout, this, &GridView::restep);
  connect(model_, &layout::LayoutModel::gridChanged, this, [this](const QString& t) {
    if (t == tab_) sync();
  });
  connect(model_, &layout::LayoutModel::replaced, this, &GridView::sync);
  // 탭이 지워지면 타일을 모두 닫는다(그 밖의 탭 변경에는 sync 가 아무것도 바꾸지 않는다).
  connect(model_, &layout::LayoutModel::tabsChanged, this, &GridView::sync);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, qOverload<>(&GridView::update));
  sync();
}

GridView::~GridView() {
  for (TileWidget* t : tiles_) closeTile(t);
}

void GridView::setCameraInfo(std::function<CameraLabel(QString camera)> info) {
  info_ = std::move(info);
  sync();
}

void GridView::setRecording(const QString& camera, bool recording) {
  recording_[camera] = recording;
  for (TileWidget* t : tiles_)
    if (t->camera() == camera) t->setRecording(recording);
}

void GridView::flashEvent(const QString& camera, const QString& type, int64_t ts_us) {
  for (TileWidget* t : tiles_)
    if (t->camera() == camera) t->flashEvent(type, ts_us);
}

void GridView::setOverlayMode(video::OverlayMode mode) {
  overlay_ = mode;
  for (TileWidget* t : tiles_) t->setOverlayMode(mode);
}

const layout::Grid* GridView::grid() const {
  const layout::Tab* t = model_->tab(tab_);
  return t ? &t->grid : nullptr;
}

TileWidget* GridView::tileAt(int r, int c) const {
  const layout::Grid* g = grid();
  const int i = g ? layout::cellAt(*g, r, c) : -1;
  return i >= 0 && i < static_cast<int>(tiles_.size()) ? tiles_[static_cast<size_t>(i)] : nullptr;
}

QRect GridView::selectionArea() const {
  const layout::Grid* g = grid();
  if (!g || !anchor_ || !current_) return {};
  // 걸친 병합 칸이 다 들어갈 때까지 넓힌다(그래야 병합할 수 있다).
  // normalized() 는 한 칸 차이(너비 0)를 뒤집지 않으므로 직접 min · max 로 만든다.
  QRect area(QPoint(std::min(anchor_->x(), current_->x()), std::min(anchor_->y(), current_->y())),
             QPoint(std::max(anchor_->x(), current_->x()), std::max(anchor_->y(), current_->y())));
  for (bool grown = true; grown;) {
    grown = false;
    for (const layout::Cell& c : g->cells) {
      const QRect cr(c.c, c.r, c.cs, c.rs);
      if (cr.intersects(area) && !area.contains(cr)) {
        area |= cr;
        grown = true;
      }
    }
  }
  return area;
}

void GridView::selectCell(int r, int c, bool extend) {
  const layout::Grid* g = grid();
  const int i = g ? layout::cellAt(*g, r, c) : -1;
  if (i < 0) return;
  const layout::Cell& cell = g->cells[static_cast<size_t>(i)];
  const QPoint p(cell.c, cell.r);
  current_ = p;
  if (!extend || !anchor_) anchor_ = p;
  // 최대화 중이면 선택한 칸을 크게 보여 준다.
  if (maximized_ && !extend && maximized_ != p) {
    maximized_ = p;
    layoutTiles();
  }
  applySelection();
}

void GridView::moveSelection(int dr, int dc) {
  const layout::Grid* g = grid();
  if (!g) return;
  if (!current_) {
    selectCell(0, 0);
    return;
  }
  const layout::Cell& cell = g->cells[static_cast<size_t>(layout::cellAt(*g, current_->y(), current_->x()))];
  int r = current_->y(), c = current_->x();
  if (dr > 0) r = cell.r + cell.rs;
  else if (dr < 0) r = cell.r - 1;
  if (dc > 0) c = cell.c + cell.cs;
  else if (dc < 0) c = cell.c - 1;
  if (r < 0 || c < 0 || r >= g->rows || c >= g->cols) return;
  selectCell(r, c);
}

void GridView::maximizeSelected() {
  if (!current_ || maximized_ == current_) return;
  maximized_ = current_;
  layoutTiles();
}

void GridView::restoreMaximized() {
  if (!maximized_) return;
  maximized_.reset();
  layoutTiles();
}

void GridView::mergeSelection() {
  const QRect area = selectionArea();
  if (area.isEmpty() || model_->mergeCells(tab_, area) < 0) return;
  selectCell(area.y(), area.x());
}

void GridView::unmergeSelected() {
  if (current_) model_->unmergeCell(tab_, current_->y(), current_->x());
}

void GridView::clearSelected() {
  const layout::Grid* g = grid();
  const QRect area = selectionArea();
  if (!g || area.isEmpty()) return;
  // 지울 때마다 모델이 신호를 내므로 위치를 먼저 모은다.
  std::vector<QPoint> targets;
  for (const layout::Cell& c : g->cells)
    if (c.camera && area.intersects(QRect(c.c, c.r, c.cs, c.rs))) targets.emplace_back(c.c, c.r);
  for (const QPoint& p : targets) model_->clearCell(tab_, p.y(), p.x());
}

CameraLabel GridView::labelFor(const QString& camera) const {
  CameraLabel l = info_ ? info_(camera) : CameraLabel{};
  if (l.name.isEmpty()) l.name = camera;
  return l;
}

void GridView::sync() {
  const layout::Grid* g = grid();
  const std::vector<layout::Cell> cells = g ? g->cells : std::vector<layout::Cell>{};
  std::map<std::pair<int, int>, TileWidget*> old;
  for (TileWidget* t : tiles_) old[{t->cell().r, t->cell().c}] = t;
  std::vector<TileWidget*> next;
  next.reserve(cells.size());
  for (const layout::Cell& cell : cells) {
    TileWidget* t = nullptr;
    if (auto it = old.find({cell.r, cell.c}); it != old.end()) {
      t = it->second;
      old.erase(it);
      if (t->cell().camera != cell.camera) closeTile(t);
    } else {
      t = new TileWidget(this);
      t->setOverlayMode(overlay_);
    }
    t->setCell(cell);
    const QString& cam = t->camera();
    t->setLabel(cam.isEmpty() ? CameraLabel{} : labelFor(cam));
    const auto rec = recording_.find(cam);
    // 서버가 아직 알려 주지 않은 카메라는 nullopt(녹화 상태 모름)
    t->setRecording(rec != recording_.end() ? std::optional<bool>(rec->second) : std::nullopt);
    if (!t->label().can_view) closeTile(t);  // T6: 영상을 요청하지 않는다
    next.push_back(t);
  }
  for (auto& [pos, t] : old) {
    closeTile(t);
    delete t;
  }
  tiles_ = std::move(next);

  // 선택 · 최대화 위치를 새 그리드의 칸(왼쪽 위)으로 맞춘다. 그리드 밖이 되면 푼다.
  auto fit = [g](std::optional<QPoint>& p) {
    const int i = p && g ? layout::cellAt(*g, p->y(), p->x()) : -1;
    if (i < 0) p.reset();
    else p = QPoint(g->cells[static_cast<size_t>(i)].c, g->cells[static_cast<size_t>(i)].r);
  };
  fit(anchor_);
  fit(current_);
  fit(maximized_);
  if (!current_) anchor_.reset();
  else if (!anchor_) anchor_ = current_;
  layoutTiles();
  applySelection();
}

void GridView::layoutTiles() {
  const layout::Grid* g = grid();
  if (!g) return;
  const std::vector<QRect> rects = layout::cellRects(*g, size(), kGapPx);
  for (size_t i = 0; i < tiles_.size() && i < rects.size(); ++i) {
    TileWidget* t = tiles_[i];
    const bool big = maximized_ && *maximized_ == QPoint(t->cell().c, t->cell().r);
    t->setGeometry(big ? rect() : rects[i]);
    t->setVisible(!maximized_ || big);
  }
  for (TileWidget* t : tiles_) openTile(t);
  restep_timer_.start();
}

void GridView::restep() {
  if (!source_) return;
  for (TileWidget* t : tiles_) {
    if (!t->handle() || t->isHidden()) continue;
    const QSize px = tilePx(t);
    if (!needsRestep(t->requestedPx(), px)) continue;
    source_->resize(t->handle(), px);
    t->setRequestedPx(px);
  }
}

void GridView::openTile(TileWidget* tile) {
  // 보이기 전에는 열지 않는다 — 아직 정해지지 않은 크기로 단계를 받았다가 곧 다시 요청하지 않게(showEvent 가 연다).
  if (!source_ || !isVisible() || tile->handle() || !tile->cell().camera || !tile->label().can_view) return;
  const QSize px = tilePx(tile);
  if (px.isEmpty()) return;
  if (LiveHandle* h = source_->open(tile->camera(), px, tile)) {
    tile->setHandle(h);
    tile->setRequestedPx(px);
  }
}

void GridView::closeTile(TileWidget* tile) {
  QPointer<LiveHandle> h = tile->handle();
  if (!h) return;
  tile->setHandle(nullptr);
  if (source_) source_->close(h);
  if (h) h->deleteLater();  // 소스가 이미 지웠으면 null
}

QSize GridView::tilePx(const TileWidget* tile) const {
  const qreal dpr = devicePixelRatioF();
  return QSize(qRound(tile->width() * dpr), qRound(tile->height() * dpr));
}

TileWidget* GridView::tileAtPos(const QPoint& pos) const {
  for (TileWidget* t : tiles_)
    if (!t->isHidden() && t->geometry().contains(pos)) return t;
  return nullptr;
}

void GridView::applySelection() {
  const QRect area = selectionArea();
  for (TileWidget* t : tiles_) {
    const layout::Cell& c = t->cell();
    t->setSelected(!area.isEmpty() && area.intersects(QRect(c.c, c.r, c.cs, c.rs)));
  }
  emit selectionChanged();
}

void GridView::clearDropTargets() {
  for (TileWidget* t : tiles_) t->setDropTarget(false);
}

bool GridView::acceptsDrag(const QMimeData* mime) const {
  if (layout::parseCameraMime(mime)) return true;
  const auto tile = layout::parseTileMime(mime);
  return tile && tile->tab == tab_;  // 타일 이동은 같은 탭 안에서만
}

void GridView::dropCameras(const layout::Cell& target, const QStringList& cameras) {
  const layout::Grid* g = grid();
  if (!g || cameras.isEmpty()) return;
  // 놓은 칸이 첫 카메라(바꾸기), 나머지는 그 뒤 빈 칸부터 행 우선으로(끝에 닿으면 앞으로 돈다). 남는 카메라는 버린다.
  const int start = layout::cellAt(*g, target.r, target.c);
  const int n = static_cast<int>(g->cells.size());
  std::vector<QPoint> spots{QPoint(target.c, target.r)};
  for (int k = 1; k < n && spots.size() < static_cast<size_t>(cameras.size()); ++k) {
    const layout::Cell& c = g->cells[static_cast<size_t>((start + k) % n)];
    if (!c.camera) spots.emplace_back(c.c, c.r);
  }
  for (size_t i = 0; i < spots.size(); ++i)
    model_->setCellCamera(tab_, spots[i].y(), spots[i].x(), cameras[static_cast<qsizetype>(i)]);
}

void GridView::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.fillRect(rect(), ui::ThemeManager::instance().color(u"bg"));
}

void GridView::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  layoutTiles();
}

void GridView::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  layoutTiles();
}

void GridView::keyPressEvent(QKeyEvent* event) {
  switch (event->key()) {
    case Qt::Key_Left: moveSelection(0, -1); break;
    case Qt::Key_Right: moveSelection(0, 1); break;
    case Qt::Key_Up: moveSelection(-1, 0); break;
    case Qt::Key_Down: moveSelection(1, 0); break;
    case Qt::Key_Return:
    case Qt::Key_Enter: maximizeSelected(); break;
    case Qt::Key_Escape:
      if (!maximized_) return QWidget::keyPressEvent(event);
      restoreMaximized();
      break;
    default: return QWidget::keyPressEvent(event);
  }
  event->accept();
}

void GridView::mousePressEvent(QMouseEvent* event) {
  setFocus(Qt::MouseFocusReason);
  pressed_ = nullptr;
  if (event->button() != Qt::LeftButton) return QWidget::mousePressEvent(event);
  TileWidget* t = tileAtPos(event->position().toPoint());
  if (!t) return;
  selectCell(t->cell().r, t->cell().c, event->modifiers().testFlag(Qt::ShiftModifier));
  pressed_ = t;
  press_pos_ = event->position().toPoint();
}

void GridView::mouseMoveEvent(QMouseEvent* event) {
  if (!(event->buttons() & Qt::LeftButton) || !pressed_ || !pressed_->cell().camera) return;
  if ((event->position().toPoint() - press_pos_).manhattanLength() < QApplication::startDragDistance()) return;
  const layout::Cell cell = pressed_->cell();
  const QString camera = pressed_->camera();
  pressed_ = nullptr;
  auto* drag = new QDrag(this);  // 끝나면 Qt 가 지운다
  drag->setMimeData(layout::makeTileMime({tab_, cell.r, cell.c, camera}));
  drag->exec(Qt::MoveAction);
}

void GridView::dragEnterEvent(QDragEnterEvent* event) {
  if (acceptsDrag(event->mimeData())) event->acceptProposedAction();
  else event->ignore();
}

void GridView::dragMoveEvent(QDragMoveEvent* event) {
  TileWidget* target = tileAtPos(event->position().toPoint());
  const auto tile = layout::parseTileMime(event->mimeData());
  const bool self = target && tile && tile->r == target->cell().r && tile->c == target->cell().c;
  for (TileWidget* t : tiles_)
    if (t != target || self) t->setDropTarget(false);
  if (!target || self || !acceptsDrag(event->mimeData())) {
    event->ignore();
    return;
  }
  target->setDropTarget(true, tile && target->cell().camera.has_value());
  event->acceptProposedAction();
}

void GridView::dragLeaveEvent(QDragLeaveEvent* event) {
  clearDropTargets();
  QWidget::dragLeaveEvent(event);
}

void GridView::dropEvent(QDropEvent* event) {
  clearDropTargets();
  const TileWidget* target = tileAtPos(event->position().toPoint());
  if (!target) return event->ignore();
  const layout::Cell to = target->cell();  // 모델을 바꾸면 타일이 바뀔 수 있어 먼저 복사한다
  if (const auto cameras = layout::parseCameraMime(event->mimeData())) {
    dropCameras(to, *cameras);
  } else if (const auto tile = layout::parseTileMime(event->mimeData()); tile && tile->tab == tab_) {
    if (tile->r == to.r && tile->c == to.c) return event->ignore();
    model_->dropTile(tab_, tile->r, tile->c, to.r, to.c, event->modifiers().testFlag(Qt::ShiftModifier));
  } else {
    return event->ignore();
  }
  event->acceptProposedAction();
}

}  // namespace nvr::client::gridview
