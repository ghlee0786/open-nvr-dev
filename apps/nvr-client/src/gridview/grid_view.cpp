#include "gridview/grid_view.h"

#include <algorithm>
#include <utility>

#include <QApplication>
#include <QDrag>
#include <QDragEnterEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "layout/grid_engine.h"
#include "layout/mime.h"
#include "ui/kit/buttons.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::gridview {

Q_LOGGING_CATEGORY(lcKeys, "nvr.keys", QtInfoMsg)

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

  // 빈 탭 안내(캔버스 Main 의 빈 탭 카드). 그리드 위에 떠 있지만 끌어 놓기는 아래 그리드가 받는다(카드는 드롭을 받지 않는다).
  using namespace ui::metrics;
  empty_tab_ = new QWidget(this);
  empty_tab_->setObjectName(QStringLiteral("S1-13"));
  empty_tab_->setAttribute(Qt::WA_StyledBackground);
  empty_tab_->setAttribute(Qt::WA_NoMousePropagation);  // 카드를 눌러도 아래 칸을 고르지 않게
  ui::kit::setThemedStyle(empty_tab_,
                          QStringLiteral("#S1-13 { background: {{pn}}; border: 1px solid {{ln3}}; border-radius: %1px; }"
                                         " #S1-13 QLabel { color: {{tx}}; } #S1-13 QLabel#S1-13-hint { color: {{tx3}}; }")
                              .arg(kRadiusXl));
  auto* box = new QVBoxLayout(empty_tab_);
  box->setContentsMargins(kSpaceXl + kSpaceMd, kSpaceXl + kSpaceXs, kSpaceXl + kSpaceMd, kSpaceXl + kSpaceXs);
  box->setSpacing(kSpaceMd + kSpace2xs);
  auto* title = new QLabel(QStringLiteral("빈 탭"), empty_tab_);
  title->setFont(ui::uiFont(kTextBody + 1, QFont::DemiBold));
  title->setAlignment(Qt::AlignCenter);
  auto* hint = new QLabel(QStringLiteral("카메라를 칸으로 끌어다 놓으세요"), empty_tab_);
  hint->setObjectName(QStringLiteral("S1-13-hint"));
  hint->setAlignment(Qt::AlignCenter);
  auto* buttons = new QHBoxLayout;
  buttons->setSpacing(kSpaceSm);
  auto* edit = ui::kit::secondaryButton(QStringLiteral("분할 편집"), empty_tab_);
  edit->setObjectName(QStringLiteral("S1-13-edit"));
  connect(edit, &QPushButton::clicked, this, [this] { emit gridEditRequested(tab_); });
  auto* close = ui::kit::ghostButton(QStringLiteral("탭 닫기"), empty_tab_);
  close->setObjectName(QStringLiteral("S1-13-close"));
  connect(close, &QPushButton::clicked, this, [this] {
    if (model_->layout().tabs.size() > 1) model_->removeTab(tab_);  // 마지막 탭은 남긴다(탭 닫기 동작과 같다)
  });
  empty_close_ = close;
  buttons->addWidget(edit);
  buttons->addWidget(close);
  box->addWidget(title);
  box->addWidget(hint);
  box->addLayout(buttons);
  empty_tab_->hide();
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
  setRecordingState(camera, recording ? RecordingState::Recording : RecordingState::NotRecording);
}

void GridView::setRecordingState(const QString& camera, RecordingState state, int64_t gap_since_us) {
  auto& rec = recording_[camera];
  // 공백이 이어지면 처음 시각을 지킨다(새로 만든 타일에도 같은 경과 초가 나오게)
  if (state != RecordingState::Gap || rec.first != RecordingState::Gap || gap_since_us > 0)
    rec = {state, state == RecordingState::Gap && gap_since_us <= 0 ? clock_.wall() : gap_since_us};
  for (TileWidget* t : tiles_)
    if (t->camera() == camera) t->setRecordingState(rec.first, rec.second);
}

void GridView::flashEvent(const QString& camera, const QString& type, int64_t ts_us, bool critical) {
  for (TileWidget* t : tiles_)
    if (t->camera() == camera) t->flashEvent(type, ts_us, critical);
}

void GridView::clearEvent(const QString& camera) {
  for (TileWidget* t : tiles_)
    if (t->camera() == camera) t->clearEvent();
}

void GridView::setFailover(bool on) {
  if (failover_ == on) return;
  failover_ = on;
  // 새 노드가 녹화를 확인할 때까지 전에 받은 녹화 상태를 믿지 않는다 — 끝나면 "녹화 상태 모름"에서 다시 시작한다.
  if (on) recording_.clear();
  for (TileWidget* t : tiles_) {
    if (on) t->setRecordingState(RecordingState::Unknown);
    t->setFailover(on);
  }
}

void GridView::setTileLocked(bool locked) {
  if (locked_ == locked) return;
  locked_ = locked;
  if (locked) {
    pressed_ = nullptr;
    clearDropTargets();
  }
  for (TileWidget* t : tiles_) t->setLocked(locked);
  empty_tab_->setEnabled(!locked);
}

void GridView::setOverlayMode(video::OverlayMode mode) {
  overlay_ = mode;
  for (TileWidget* t : tiles_) t->setOverlayMode(mode);
}

void GridView::setClock(TileClock clock) {
  clock_ = std::move(clock);
  for (TileWidget* t : tiles_) t->setClock(clock_);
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
  if (locked_) return;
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
  if (!g || locked_) return;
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
  if (locked_ || !current_ || maximized_ == current_) {
    qCDebug(lcKeys).noquote() << "격자" << tab_ << "maximizeSelected 안 함:"
                              << (locked_ ? "잠김" : !current_ ? "선택 칸 없음" : "이미 최대화");
    return;
  }
  qCDebug(lcKeys).noquote() << "격자" << tab_ << "최대화" << current_->y() << current_->x();
  maximized_ = current_;
  layoutTiles();
}

void GridView::restoreMaximized() {
  if (locked_ || !maximized_) return;
  maximized_.reset();
  layoutTiles();
}

void GridView::mergeSelection() {
  const QRect area = selectionArea();
  if (locked_ || area.isEmpty() || model_->mergeCells(tab_, area) < 0) return;
  selectCell(area.y(), area.x());
}

void GridView::unmergeSelected() {
  if (current_ && !locked_) model_->unmergeCell(tab_, current_->y(), current_->x());
}

void GridView::clearSelected() {
  const layout::Grid* g = grid();
  const QRect area = selectionArea();
  if (!g || locked_ || area.isEmpty()) return;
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
      t->setClock(clock_);
      t->setOverlayMode(overlay_);
      t->setFailover(failover_);
      t->setLocked(locked_);
    }
    // E2E 드라이버가 칸 하나를 집을 수 있게 요소 ID 뒤에 행 · 열을 붙인다.
    t->setObjectName(QStringLiteral("S1-10-%1-%2").arg(cell.r).arg(cell.c));
    t->setCell(cell);
    const QString& cam = t->camera();
    t->setLabel(cam.isEmpty() ? CameraLabel{} : labelFor(cam));
    // 서버가 아직 알려 주지 않은 카메라는 Unknown(녹화 상태 모름)
    if (const auto rec = recording_.find(cam); rec != recording_.end())
      t->setRecordingState(rec->second.first, rec->second.second);
    else
      t->setRecordingState(RecordingState::Unknown);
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
  updateEmptyTab();
}

void GridView::updateEmptyTab() {
  const layout::Grid* g = grid();
  const bool empty =
      g && std::none_of(g->cells.begin(), g->cells.end(), [](const layout::Cell& c) { return c.camera.has_value(); });
  empty_close_->setEnabled(model_->layout().tabs.size() > 1);
  empty_tab_->setVisible(empty);
  if (!empty) return;
  QRect r(QPoint(), empty_tab_->sizeHint());
  r.moveCenter(rect().center());
  empty_tab_->setGeometry(r);
  empty_tab_->raise();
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
  if (!empty_tab_->isHidden()) updateEmptyTab();  // 크기가 바뀌면 다시 가운데로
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
  if (locked_) return QWidget::keyPressEvent(event);
  switch (event->key()) {
    case Qt::Key_Left: moveSelection(0, -1); break;
    case Qt::Key_Right: moveSelection(0, 1); break;
    case Qt::Key_Up: moveSelection(-1, 0); break;
    case Qt::Key_Down: moveSelection(1, 0); break;
    case Qt::Key_Return:
    case Qt::Key_Enter:
      qCDebug(lcKeys).noquote() << "격자" << tab_ << "키 Return(단축키 아닌 격자 키 입력)";
      maximizeSelected();
      break;
    case Qt::Key_Escape:
      if (!maximized_) return QWidget::keyPressEvent(event);
      restoreMaximized();
      break;
    default: return QWidget::keyPressEvent(event);
  }
  event->accept();
}

void GridView::mousePressEvent(QMouseEvent* event) {
  // 누름이 격자에 닿았는지부터(잠김 · 타일 밖 · 왼쪽 아님이면 아래 「클릭 선택」 이 안 찍힌다 — t183 MINOR)
  qCDebug(lcKeys).noquote() << "격자" << tab_ << "누름" << event->position().toPoint().x() << event->position().toPoint().y() << (event->button() == Qt::LeftButton ? "왼쪽" : "왼쪽 아님")
                            << (locked_ ? "잠김" : "") << (tileAtPos(event->position().toPoint()) ? "타일 위" : "타일 밖");
  setFocus(Qt::MouseFocusReason);
  pressed_ = nullptr;
  if (event->button() != Qt::LeftButton || locked_) return QWidget::mousePressEvent(event);
  TileWidget* t = tileAtPos(event->position().toPoint());
  if (!t) return;
  selectCell(t->cell().r, t->cell().c, event->modifiers().testFlag(Qt::ShiftModifier));
  qCDebug(lcKeys).noquote() << "격자" << tab_ << "클릭 선택" << t->cell().r << t->cell().c
                            << (current_ ? "골라짐" : "안 골라짐");
  pressed_ = t;
  press_pos_ = event->position().toPoint();
}

void GridView::mouseDoubleClickEvent(QMouseEvent* event) {
  if (event->button() != Qt::LeftButton || locked_) return QWidget::mouseDoubleClickEvent(event);
  TileWidget* t = tileAtPos(event->position().toPoint());
  if (!t) return;
  pressed_ = nullptr;  // 끌기로 보지 않는다
  if (maximized_) return restoreMaximized();
  selectCell(t->cell().r, t->cell().c);
  maximizeSelected();
}

void GridView::wheelEvent(QWheelEvent* event) {
  TileWidget* t = tileAtPos(event->position().toPoint());
  const int dy = event->angleDelta().y();
  if (!t || dy == 0) return QWidget::wheelEvent(event);
  if (t != wheel_tile_ || (wheel_acc_ > 0) != (dy > 0)) wheel_acc_ = 0;  // 다른 타일 · 반대 방향은 새로 모은다
  wheel_tile_ = t;
  wheel_acc_ += dy;
  for (; wheel_acc_ >= 120; wheel_acc_ -= 120) t->stepZoom(1);
  for (; wheel_acc_ <= -120; wheel_acc_ += 120) t->stepZoom(-1);
  event->accept();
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
  if (!locked_ && acceptsDrag(event->mimeData())) event->acceptProposedAction();
  else event->ignore();
}

void GridView::dragMoveEvent(QDragMoveEvent* event) {
  TileWidget* target = tileAtPos(event->position().toPoint());
  const auto tile = layout::parseTileMime(event->mimeData());
  const bool self = target && tile && tile->r == target->cell().r && tile->c == target->cell().c;
  for (TileWidget* t : tiles_)
    if (t != target || self) t->setDropTarget(false);
  if (!target || self || locked_ || !acceptsDrag(event->mimeData())) {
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
  if (!target || locked_) return event->ignore();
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
