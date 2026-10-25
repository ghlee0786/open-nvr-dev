#include "screens/camera_tree/camera_tree.h"

#include <algorithm>
#include <tuple>

#include <QAction>
#include <QApplication>
#include <QButtonGroup>
#include <QDateTime>
#include <QDrag>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "layout/mime.h"
#include "net/session_manager.h"
#include "nvrcore/dto.h"
#include "ui/icons.h"
#include "ui/kit/require_permission.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/kit/toolbar.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::camera_tree {

using nlohmann::json;
namespace m = ui::metrics;
using ui::kit::Probe;

namespace {

constexpr int kIndent = 16;
constexpr int kDot = 7;
constexpr int kChevron = 12;
constexpr int kRowGap = 7;  // 캔버스 행 gap 7px
// 캔버스 글자 · 크기(Main.dc.html): 행 · 세그먼트 12.5px, .chip 11.5px · 위아래 2 · 좌우 9 · 선 1 = 높이 21,
// .seg 선 1 + 안쪽 2 + 단추(위아래 5 + 12.5px 줄) = 31, .in 13px · 위아래 7 · 선 1 = 31
constexpr double kRowText = 12.5, kSegText = 12.5, kChipText = 11.5;
constexpr int kChipHeight = 21, kChipPadX = 9, kChipIconGap = 3;
constexpr int kSegButton = 25, kSegInset = 3, kSearchHeight = 31;
constexpr double kDisabledOpacity = 0.45;  // 디자인 시스템 '비활성 = 불투명도 45%' · 캔버스 dim
const QString kCameraManage = QStringLiteral("camera.manage");

QString statusId(Status s) {
  switch (s) {
    case Status::Online: return QStringLiteral("online");
    case Status::Recording: return QStringLiteral("recording");
    case Status::Offline: return QStringLiteral("offline");
    case Status::Alarm: return QStringLiteral("alarm");
    case Status::NoPermission: return QStringLiteral("no_permission");
    case Status::Unknown: break;
  }
  return QStringLiteral("unknown");
}

QString statusName(Status s) {
  switch (s) {
    case Status::Online: return QStringLiteral("연결됨 · 녹화 안 됨");
    case Status::Recording: return QStringLiteral("녹화 중");
    case Status::Offline: return QStringLiteral("끊김");
    case Status::Alarm: return QStringLiteral("이벤트 · 확인 안 됨");
    case Status::NoPermission: return QStringLiteral("볼 권한 없음");
    case Status::Unknown: break;
  }
  return QStringLiteral("상태 모름");
}

QString jstr(const json& d, const char* key) {
  auto it = d.find(key);
  return it != d.end() && it->is_string() ? qs(it->get<std::string>()) : QString();
}

qint64 nowUs() { return QDateTime::currentMSecsSinceEpoch() * 1000; }

QString pct(const QString& s) { return QString::fromLatin1(QUrl::toPercentEncoding(s)); }

// 칩 줄 — 캔버스의 flex-wrap 처럼 폭이 모자라면 다음 줄로 넘긴다(도크 폭 240~290 에서 칩 4개 = 3 + 1)
class ChipFlow : public QLayout {
 public:
  explicit ChipFlow(QWidget* parent, int spacing) : QLayout(parent), gap_(spacing) {}
  ~ChipFlow() override {
    while (QLayoutItem* it = takeAt(0)) delete it;
  }
  void addItem(QLayoutItem* item) override { items_.append(item); }
  int count() const override { return static_cast<int>(items_.size()); }
  QLayoutItem* itemAt(int i) const override { return items_.value(i); }
  QLayoutItem* takeAt(int i) override { return i >= 0 && i < items_.size() ? items_.takeAt(i) : nullptr; }
  Qt::Orientations expandingDirections() const override { return {}; }
  bool hasHeightForWidth() const override { return true; }
  int heightForWidth(int w) const override { return place(QRect(0, 0, w, 0), false); }
  void setGeometry(const QRect& r) override {
    QLayout::setGeometry(r);
    place(r, true);
  }
  QSize sizeHint() const override { return minimumSize(); }
  QSize minimumSize() const override {
    QSize s;
    for (QLayoutItem* it : items_) s = s.expandedTo(it->minimumSize());
    const QMargins m = contentsMargins();
    return s + QSize(m.left() + m.right(), m.top() + m.bottom());
  }

 private:
  int place(const QRect& rect, bool apply) const {
    const QMargins m = contentsMargins();
    const QRect r = rect.adjusted(m.left(), m.top(), -m.right(), -m.bottom());
    int x = r.x(), y = r.y(), line = 0;
    for (QLayoutItem* it : items_) {
      const QSize s = it->sizeHint();
      if (x > r.x() && x + s.width() > r.right() + 1) {
        x = r.x();
        y += line + gap_;
        line = 0;
      }
      if (apply) it->setGeometry(QRect(QPoint(x, y), s));
      x += s.width() + gap_;
      line = std::max(line, s.height());
    }
    return y + line - rect.y() + m.bottom();
  }
  QList<QLayoutItem*> items_;
  int gap_;
};

// 상태 필터 칩(캔버스 .chip) — 앱 QToolButton 모양(높이 · 여백 · 아이콘 간격)이 캔버스보다 커서 직접 그린다.
// 둥근 선 ln2 · 켜짐 acb/ac/act · 글자 색은 칩마다(끊김 rect · 녹화 안 됨 tx3 · 이벤트 evt). plain = '전체'(켜져도 강조 없음).
class FilterChip : public QToolButton {
 public:
  FilterChip(const QString& icon, const QString& token, bool plain, QWidget* parent)
      : QToolButton(parent), icon_(icon), token_(token), plain_(plain) {
    setCheckable(true);
    setAttribute(Qt::WA_Hover);
    setFont(ui::uiFontF(kChipText));
    setCursor(Qt::PointingHandCursor);
    setProperty("iconName", icon_);
    if (!icon_.isEmpty()) {
      // 그림은 paintEvent 가 그린다 — 아이콘은 접근성 · 시험이 읽는 값
      auto paint = [this] { setIcon(ui::colorIcon(icon_, ui::ThemeManager::instance().color(token_))); };
      paint();
      connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, paint);
      setIconSize(QSize(m::kIconXs, m::kIconXs));
    }
  }
  void setLabel(const QString& text) {
    if (text == this->text()) return;
    setText(text);
    setFixedSize(sizeHint());
  }
  QSize sizeHint() const override {
    const int content = QFontMetrics(font()).horizontalAdvance(text()) + (icon_.isEmpty() ? 0 : m::kIconXs + kChipIconGap);
    return {2 + 2 * kChipPadX + content, kChipHeight};
  }
  QSize minimumSizeHint() const override { return sizeHint(); }
  // 수가 새로 받지 못한 직전 값 — 흐리게 그리되 누를 수는 있다
  void setStale(bool on) {
    if (stale_ == on) return;
    stale_ = on;
    setProperty("stale", on);
    update();
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    auto& tm = ui::ThemeManager::instance();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (!isEnabled() || stale_) p.setOpacity(kDisabledOpacity);
    const bool on = isChecked() && !plain_;
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    p.setPen(QPen(tm.color(on || hasFocus() ? u"ac" : u"ln2"), 1));
    p.setBrush(on ? tm.color(u"acb") : underMouse() && isEnabled() ? tm.color(u"rs") : QColor(Qt::transparent));
    p.drawRoundedRect(r, r.height() / 2, r.height() / 2);
    const QColor fg = on ? tm.color(u"act") : tm.color(token_);
    int x = (width() - (sizeHint().width() - 2 - 2 * kChipPadX)) / 2;
    if (!icon_.isEmpty()) {
      p.drawPixmap(x, (height() - m::kIconXs) / 2, ui::iconPixmap(icon_, m::kIconXs, fg, devicePixelRatioF()));
      x += m::kIconXs + kChipIconGap;
    }
    p.setPen(fg);
    p.setFont(font());
    p.drawText(QRect(x, 0, width() - x, height()), Qt::AlignVCenter | Qt::AlignLeft, text());
  }

 private:
  QString icon_, token_;
  bool plain_;
  bool stale_ = false;
};

// 흐림(불투명도 45%) 효과를 걸거나 걷는다 — 속성 stale 은 시험 · E2E 가 읽는다
void setDimmed(QWidget* w, bool on) {
  w->setProperty("stale", on);
  if (on == (w->graphicsEffect() != nullptr)) return;
  if (!on) return w->setGraphicsEffect(nullptr);
  auto* fx = new QGraphicsOpacityEffect(w);
  fx->setOpacity(kDisabledOpacity);
  w->setGraphicsEffect(fx);
}

FilterChip* chipOf(QToolButton* b) { return static_cast<FilterChip*>(b); }

// 일시 오류의 원인(applyProbe 와 같은 글)
QString causeOf(const net::ApiResult& r) {
  if (r.error.http_status == 0) return QStringLiteral("서버에 연결하지 못했습니다");
  return r.error.message.isEmpty() ? QStringLiteral("서버 오류 %1").arg(r.error.http_status) : r.error.message;
}

bool lockBlocks(QEvent::Type t) {
  switch (t) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::MouseButtonDblClick:
    case QEvent::MouseMove:
    case QEvent::Wheel:
    case QEvent::KeyPress:
    case QEvent::KeyRelease:
    case QEvent::ShortcutOverride:
    case QEvent::ContextMenu:
    case QEvent::DragEnter:
    case QEvent::DragMove:
    case QEvent::Drop:
    case QEvent::Enter:
    case QEvent::HoverEnter:
    case QEvent::HoverMove:
    case QEvent::ToolTip:
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TouchEnd:
      return true;
    default: return false;
  }
}

}  // namespace

// 행 하나 — 들여쓰기 · (폴더) 펼침 삼각형 · 상태 아이콘 · 이름 · 배지(폴더 = 카메라 수, 카메라 = 상태 글자)를 직접 그린다.
class TreeRow : public QWidget {
 public:
  TreeRow(CameraTree* tree, int index, const Row& row, QWidget* parent) : QWidget(parent), tree_(tree), index_(index), row_(row) {
    setObjectName(QStringLiteral("S1-08-row-%1").arg(index));
    setProperty("kind", row.folder ? QStringLiteral("folder") : QStringLiteral("camera"));
    setProperty("key", row.key);
    setProperty("label", row.label);
    setProperty("tag", row.tag);
    setProperty("status", statusId(row.status));
    setProperty("count", row.count);
    if (row.folder) setProperty("expanded", row.expanded);
    setProperty("selected", false);
    setFixedHeight(m::kRow);
    // 오른쪽 단추를 늘 mousePress/Release 로 받는다(E2E 드라이버의 합성 오른쪽 클릭에도 메뉴가 뜨게)
    setContextMenuPolicy(Qt::PreventContextMenu);
    const QString where = row.path.isEmpty() || row.folder ? QString() : QStringLiteral("\n") + row.path;
    // 폴더에는 점이 없다(캔버스) — 그 아래 가장 급한 상태는 툴팁으로
    const bool urgent = row.status == Status::Alarm || row.status == Status::Offline || row.status == Status::Online;
    setToolTip(row.folder ? QStringLiteral("%1 · 카메라 %2대%3")
                                .arg(row.label)
                                .arg(row.count)
                                .arg(urgent ? QStringLiteral(" · ") + statusName(row.status) + QStringLiteral(" 있음") : QString())
                          : QStringLiteral("%1 · %2%3").arg(row.label, statusName(row.status), where));
    setAccessibleName(row.folder ? QStringLiteral("%1 · %2대").arg(row.label).arg(row.count)
                                 : QStringLiteral("%1 · %2").arg(row.label, statusName(row.status)));
  }

  void setSelected(bool on) {
    if (selected_ == on) return;
    selected_ = on;
    setProperty("selected", on);
    update();
  }
  // 이 행이 보이는 값 가운데 새로 받지 못한 직전 값이 있다(속성 stale — 그리기는 paintEvent 가 트리에서 읽는다)
  void markStale() {
    setProperty("stale", tree_->listsStale() || (tree_->eventsStale() && row_.status == Status::Alarm));
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    auto& tm = ui::ThemeManager::instance();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    // 새로 받지 못한 직전 값은 흐리게 — 목록이면 행 전체, 이벤트 상태만이면 이 행의 이벤트 표시(점 · ⚑)만.
    // 흐려도 고르기 · 끌기 · 메뉴는 그대로 된다.
    const bool row_dim = !isEnabled() || tree_->listsStale();
    const bool event_dim = !row_dim && tree_->eventsStale() && row_.status == Status::Alarm;
    if (row_dim) p.setOpacity(kDisabledOpacity);
    if (selected_) p.fillRect(rect(), tm.color(u"sel"));
    else if (underMouse() && isEnabled()) p.fillRect(rect(), tm.color(u"rs"));
    // 키보드 초점 행 = 1px 강조 안쪽 테두리(디자인 시스템: 선택 바탕과 포커스를 따로 보인다)
    if (tree_->hasFocus() && tree_->current_ == row_.key) {
      p.setPen(QPen(tm.color(u"ac"), 1));
      p.setBrush(Qt::NoBrush);
      p.drawRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5));
    }

    int x = m::kSpaceLg + row_.depth * kIndent;
    const int cy = height() / 2;
    // 캔버스: 폴더 = 삼각형 + 이름 + 개수(상태 점 없음), 카메라 = 상태 점 + 이름 + 태그
    if (row_.folder) {
      // 펼침 표시는 글리프 대신 직접 그린다(대체 글꼴 · 이모지로 바뀌지 않게). 크기는 캔버스 12.5px 의 작은
      // 삼각형 ▾(5×3) · ▸(4×5)와 같게, 12px 칸 왼쪽에서 3 들어가서
      QPainterPath tri;
      if (row_.expanded) {
        tri.moveTo(x + 3, cy - 2);
        tri.lineTo(x + 8, cy - 2);
        tri.lineTo(x + 5.5, cy + 1);
      } else {
        tri.moveTo(x + 3, cy - 3);
        tri.lineTo(x + 7, cy - 0.5);
        tri.lineTo(x + 3, cy + 2);
      }
      tri.closeSubpath();
      p.fillPath(tri, tm.color(u"tx4"));
      x += kChevron + kRowGap;
    } else {
      // 상태 아이콘: 채운 점 = 녹화 중(ok) · 끊김(rec) · 이벤트(ev) · 모름(tx4), 속이 빈 점 = 연결됐지만 녹화 안 됨,
      // 빗금 친 빈 점 = 볼 권한 없음
      const QRectF dot(x, cy - kDot / 2.0, kDot, kDot);
      if (row_.status == Status::Online || row_.status == Status::NoPermission) {
        p.setPen(QPen(tm.color(u"tx4"), 1.5));
        p.setBrush(Qt::NoBrush);
        const QRectF ring = dot.adjusted(0.75, 0.75, -0.75, -0.75);
        p.drawEllipse(ring);
        if (row_.status == Status::NoPermission) p.drawLine(ring.bottomLeft(), ring.topRight());
      } else {
        const char16_t* tok = row_.status == Status::Offline     ? u"rec"
                              : row_.status == Status::Alarm     ? u"ev"
                              : row_.status == Status::Recording ? u"ok"
                                                                 : u"tx4";
        p.setPen(Qt::NoPen);
        p.setBrush(tm.color(tok));
        if (event_dim) p.setOpacity(kDisabledOpacity);
        p.drawEllipse(dot);
        if (event_dim) p.setOpacity(1);
      }
      x += kDot + kRowGap;
    }

    const int right = width() - m::kSpaceLg;
    int text_right = right;
    const QString badge = row_.folder ? QString::number(row_.count) : row_.tag;
    if (!row_.folder && row_.status == Status::Alarm) {
      // 이벤트 = ⚑ 아이콘(글꼴 글리프는 이모지로 바뀔 수 있어 SVG). 글자는 툴팁 · 접근 이름 · 칩 '⚑ 이벤트 n' 에.
      const QPixmap flag = ui::iconPixmap(QStringLiteral("flag-fill"), m::kIconXs, tm.color(u"evt"), devicePixelRatioF());
      if (event_dim) p.setOpacity(kDisabledOpacity);
      p.drawPixmap(right - m::kIconXs, cy - m::kIconXs / 2, flag);
      if (event_dim) p.setOpacity(1);
      text_right = right - m::kIconXs - kRowGap;
    } else if (!badge.isEmpty()) {
      QFont f = ui::uiFont(m::kTextXs);
      p.setFont(f);
      const int w = QFontMetrics(f).horizontalAdvance(badge);
      const char16_t* tok = row_.folder                         ? u"tx4"
                            : row_.status == Status::Offline    ? u"rect"
                            : row_.status == Status::Alarm      ? u"evt"
                                                                : u"tx4";
      p.setPen(tm.color(tok));
      p.drawText(QRect(right - w, 0, w, height()), Qt::AlignVCenter | Qt::AlignRight, badge);
      text_right = right - w - kRowGap;
    }
    const QFont f = ui::uiFontF(kRowText);
    p.setFont(f);
    const bool dim = !row_.folder && (row_.status == Status::Offline || row_.status == Status::NoPermission);
    p.setPen(tm.color(dim ? u"tx3" : u"tx"));
    const QRect tr(x, 0, std::max(0, text_right - x), height());
    p.drawText(tr, Qt::AlignVCenter | Qt::AlignLeft, QFontMetrics(f).elidedText(row_.label, Qt::ElideRight, tr.width()));
  }

  void enterEvent(QEnterEvent*) override { update(); }
  void leaveEvent(QEvent*) override { update(); }

  void mousePressEvent(QMouseEvent* e) override {
    tree_->setFocus(Qt::MouseFocusReason);
    single_on_release_ = false;
    const Qt::KeyboardModifiers mods = e->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier);
    if (e->button() == Qt::RightButton) {
      if (!selected_) tree_->selectRow(index_);
      return;
    }
    if (e->button() != Qt::LeftButton) return;
    press_ = e->position().toPoint();
    // 여러 개를 고른 채 그중 하나를 누르면 끌기일 수 있어 하나만 고르기는 놓을 때로 미룬다
    if (!mods && selected_ && tree_->selected_.size() > 1) single_on_release_ = true;
    else tree_->selectRow(index_, mods);
    // 폴더의 삼각형을 누르면 바로 접고 편다
    const int x = m::kSpaceLg + row_.depth * kIndent;
    if (row_.folder && !mods && press_.x() >= x - m::kSpaceXs && press_.x() < x + kChevron + m::kSpaceXs) {
      press_ = {-1, -1};
      tree_->setExpanded(row_.key, !row_.expanded);  // 이 행이 지워질 수 있어 뒤에서 this 를 쓰지 않는다
    }
  }
  void mouseReleaseEvent(QMouseEvent* e) override {
    if (e->button() == Qt::RightButton) return tree_->popupMenu(index_, e->globalPosition().toPoint());
    if (e->button() == Qt::LeftButton && single_on_release_) {
      single_on_release_ = false;
      tree_->selectRow(index_);
    }
  }
  void mouseMoveEvent(QMouseEvent* e) override {
    if (!(e->buttons() & Qt::LeftButton) || press_.x() < 0) return;
    if ((e->position().toPoint() - press_).manhattanLength() < QApplication::startDragDistance()) return;
    press_ = {-1, -1};
    single_on_release_ = false;
    tree_->startDrag(index_);  // 이 안에서 이 행이 지워질 수 있어 뒤에서 this 를 쓰지 않는다
  }
  void mouseDoubleClickEvent(QMouseEvent* e) override {
    if (e->button() == Qt::LeftButton) tree_->activateRow(index_);
  }
  // 행에 초점이 와도(E2E 드라이버의 key 는 그 위젯에 보낸다) 키는 트리가 받는다 — 위로 올리면 스크롤 영역이 화살표를 먹는다
  void keyPressEvent(QKeyEvent* e) override { tree_->keyPressEvent(e); }

 private:
  CameraTree* tree_;
  int index_;
  Row row_;
  bool selected_ = false;
  bool single_on_release_ = false;
  QPoint press_{-1, -1};
};

CameraTree::CameraTree(Deps deps, QWidget* parent) : QWidget(parent), deps_(deps) {
  setObjectName(QStringLiteral("cameraTree"));
  setFocusPolicy(Qt::ClickFocus);
  setAttribute(Qt::WA_StyledBackground);
  // 앱 QSS 에 없는 세그먼트 모양(캔버스의 .seg — 선 1 · 안쪽 2 · 모서리 7/5). 칩(.chip)은 FilterChip 이 그린다.
  // 목록 바탕은 스크롤 영역 · 그 viewport · 행 묶음 모두 pn(앱 QSS 의 viewport 바탕 bg 가 비치지 않게).
  ui::kit::setThemedStyle(this, QStringLiteral(
      "#cameraTree { background: {{pn}}; }"
      "#S1-08-modes { background: {{bg}}; border: 1px solid {{ln2}}; border-radius: %1px; }"
      // 높이는 QSS 로 — 앱 QSS 의 min-height 가 polish 때 setFixedHeight 를 덮는다(QSS 높이 = 내용 높이, 선 · 여백 0)
      "#S1-08-modes QPushButton { border: 0; border-radius: %2px; padding: 0 %3px; min-height: %4px; max-height: %4px;"
      " background: transparent; color: {{tx3}}; }"
      "#S1-08-modes QPushButton:checked { background: {{acb}}; color: {{act}}; font-weight: 600; }"
      // 검색 칸 = 31: 앱 QLineEdit 선 1(초점 2) · 위아래 여백 0 이라 내용 29(초점 27)
      "#S1-08-search { min-height: %5px; max-height: %5px; }"
      "#S1-08-search:focus { min-height: %6px; max-height: %6px; }"
      "QToolButton[chip=\"true\"] { border: 0; padding: 0; min-height: %7px; max-height: %7px; }"
      "#S1-08-head { border-bottom: 1px solid {{ln}}; } #S1-08-count { color: {{tx3}}; }"
      "#S1-08-screenlock { background: {{bg}}; } #S1-08-screenlock QLabel { color: {{tx3}}; }"
      "#S1-08-list { background: {{pn}}; border: 0; border-top: 1px solid {{ln}}; }"
      "#S1-08-viewport, #S1-08-rows { background: {{pn}}; }")
      .arg(m::kRadiusMd + 1).arg(m::kRadiusMd - 1).arg(m::kButtonPadX).arg(kSegButton)
      .arg(kSearchHeight - 2).arg(kSearchHeight - 4).arg(kChipHeight));

  auto* box = new QVBoxLayout(this);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(0);

  // 조작 잠금 띠(S1-18-bar)가 트리 위를 겹쳐 덮는 동안 그 높이만큼 머리 위를 비운다(updateLockGap)
  lock_gap_ = new QWidget(this);
  lock_gap_->setObjectName(QStringLiteral("S1-08-lockgap"));
  lock_gap_->setFixedHeight(0);
  lock_gap_->hide();
  box->addWidget(lock_gap_);

  // 머리(캔버스 .ph): 안쪽 여백 10 · 12, 아래 선 ln — "카메라"(13px 600) · 연결/전체(12px tx3) · ?(오른쪽 끝).
  // 도크 제목 줄은 없다(캔버스) — 머리를 두 번 누르면 떼어 내고 붙인다(detachRequested).
  auto* head_wrap = new QWidget(this);
  head_ = head_wrap;
  head_wrap->setObjectName(QStringLiteral("S1-08-head"));
  head_wrap->setAttribute(Qt::WA_StyledBackground);
  head_wrap->installEventFilter(this);
  auto* head_box = new QHBoxLayout(head_wrap);
  head_box->setContentsMargins(m::kSpaceLg, m::kSpaceMd + m::kSpace2xs, m::kSpaceLg, m::kSpaceMd + m::kSpace2xs);
  auto* head = new ui::kit::SectionHeader(QStringLiteral("카메라"), ui::kit::SectionHeader::Level::Panel, head_wrap);
  head->setObjectName(QStringLiteral("S1-08-header"));
  // 캔버스 .ph = 본문 13px · 600(패널 제목 t-md 15px 보다 작다) — 이 패널만 머리 글자를 캔버스에 맞춘다
  if (auto* title = head->findChild<QLabel*>(QStringLiteral("sectionTitle")))
    title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  count_ = new QLabel(head);
  count_->setObjectName(QStringLiteral("S1-08-count"));
  QFont count_font = ui::uiFont(m::kTextSm);
  ui::setTabularNumbers(count_font);
  count_->setFont(count_font);
  // 캔버스 .ph: 제목 바로 뒤(간격 8)에 개수, 빈 자리, 오른쪽 끝 ? — SectionHeader::addWidget 은 ? 바로 앞(빈 자리 뒤)에
  // 넣으므로 제목 다음 자리에 직접 끼운다
  if (auto* head_row = qobject_cast<QHBoxLayout*>(head->layout())) head_row->insertWidget(1, count_);
  else head->addWidget(count_);
  // 안내 · 자세히는 캔버스 Help 글 그대로 + 이 구현이 더한 것(여러 대 고르기 · 검색 범위 · 오른쪽 클릭 · 상태 갱신)
  head->setHelp(QStringLiteral("카메라 트리"),
                QStringLiteral("카메라나 폴더를 그리드 칸으로 끌어다 놓으면 배치되고, 서버에 자동 저장되어 다른 PC 에서도 같은 "
                               "화면이 열립니다."),
                QStringLiteral("폴더를 놓으면 빈 칸부터 차례로 채웁니다. 이미 카메라가 있는 칸에 놓으면 바꾸고, Shift 를 누른 채 "
                               "놓으면 자리를 바꿉니다. 지역 · 그룹 · 전체 보기는 같은 카메라를 다른 기준으로 묶은 것입니다. "
                               "속이 빈 점 = 연결됐지만 녹화 안 됨. ⚑ = 확인 안 된 이벤트, 빗금 친 점 = 볼 권한 없음. "
                               "Ctrl · Shift 를 누른 채 눌러 여러 대를 고르고 함께 끌 수 있고, 검색은 이름 · IP · 모델 · 지역 "
                               "경로 · 그룹 이름으로 찾습니다. 더블클릭 = 크게 보기, 오른쪽 클릭 = 재생 · 녹화 다운로드 · 설정 · "
                               "진단 · 지도(권한이 없으면 꺼져 있습니다). 상태는 서버에서 10초마다 다시 받고, 새로 받지 못한 "
                               "값은 흐리게 남습니다. 머리를 두 번 누르면 트리를 떼어 따로 띄우고, 떠 있는 창의 제목 줄을 두 번 "
                               "누르면 다시 붙습니다."));
  head_box->addWidget(head);
  box->addWidget(head_wrap);

  auto* seg_wrap = new QWidget(this);
  auto* seg_box = new QHBoxLayout(seg_wrap);
  seg_box->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, 0);
  auto* seg = new QWidget(seg_wrap);
  seg->setObjectName(QStringLiteral("S1-08-modes"));
  seg->setAttribute(Qt::WA_StyledBackground);
  auto* seg_in = new QHBoxLayout(seg);
  seg_in->setContentsMargins(kSegInset, kSegInset, kSegInset, kSegInset);  // 선 1 + 안쪽 2
  seg_in->setSpacing(m::kSpace2xs);
  modes_ = new QButtonGroup(this);
  const std::tuple<Mode, const char*, QString> modes[] = {{Mode::Region, "region", QStringLiteral("지역")},
                                                          {Mode::Group, "group", QStringLiteral("그룹")},
                                                          {Mode::All, "all", QStringLiteral("전체")}};
  for (const auto& [mode, id, name] : modes) {
    auto* b = new QPushButton(name, seg);
    b->setObjectName(QStringLiteral("S1-08-mode-") + QLatin1String(id));
    b->setCheckable(true);
    b->setFont(ui::uiFontF(kSegText));
    b->setFixedHeight(kSegButton);
    b->setChecked(mode == mode_);
    modes_->addButton(b, static_cast<int>(mode));
    seg_in->addWidget(b);
  }
  connect(modes_, &QButtonGroup::idClicked, this, [this](int id) { setMode(static_cast<Mode>(id)); });
  seg_box->addWidget(seg);
  box->addWidget(seg_wrap);

  auto* search_wrap = new QWidget(this);
  auto* search_box = new QHBoxLayout(search_wrap);
  search_box->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  search_ = new QLineEdit(search_wrap);
  search_->setObjectName(QStringLiteral("S1-08-search"));
  search_->setPlaceholderText(QStringLiteral("이름 · IP 검색"));
  search_->setAccessibleName(QStringLiteral("카메라 검색"));
  search_->setToolTip(QStringLiteral("이름 · 주소(IP) · 모델 · 지역 경로 · 그룹 이름 (Ctrl+Shift+F)"));
  search_->setClearButtonEnabled(true);
  search_->setFixedHeight(kSearchHeight);
  connect(search_, &QLineEdit::textChanged, this, &CameraTree::setQuery);
  search_box->addWidget(search_);
  box->addWidget(search_wrap);

  // 상태 필터 칩(캔버스): 전체 · ✕ 끊김 n · ○ 녹화 안 됨 n · ⚑ 이벤트 n. 폭이 모자라면 다음 줄로(flex-wrap).
  auto* chips_wrap = new QWidget(this);
  chips_wrap->setObjectName(QStringLiteral("S1-08-filters"));
  auto* chips_box = new ChipFlow(chips_wrap, m::kSpaceSm);
  chips_box->setContentsMargins(m::kSpaceLg, 0, m::kSpaceLg, m::kSpaceMd);
  const std::tuple<Filter, const char*, const char*, const char16_t*, QString> chips[] = {
      {Filter::All, "all", "", u"tx2", QStringLiteral("모든 카메라")},
      // 기호는 캔버스 글리프(✕ ○ ⚑)와 같은 모양의 SVG — ✕ = 원 없는 x
      {Filter::Offline, "offline", "x", u"rect", QStringLiteral("영상이 끊긴 카메라")},
      {Filter::NotRecording, "not_recording", "circle", u"tx3", QStringLiteral("연결됐지만 최근 세그먼트가 닫히지 않은 카메라")},
      {Filter::Alarm, "event", "flag-fill", u"evt", QStringLiteral("확인 안 된 이벤트가 있는 카메라(24시간)")},
  };
  for (const auto& [f, id, icon, tok, tip] : chips) {
    auto* b = new FilterChip(QLatin1String(icon), QString::fromUtf16(tok), f == Filter::All, chips_wrap);
    b->setObjectName(QStringLiteral("S1-08-filter-") + QLatin1String(id));
    b->setProperty("chip", true);
    b->setProperty("tip", tip + QStringLiteral(" · 다시 누르면 전체"));
    b->setToolTip(b->property("tip").toString());
    b->setChecked(f == filter_);
    // 켜진 칩을 다시 누르면 전체로 돌아간다
    connect(b, &QToolButton::clicked, this, [this, f = f] { setFilter(filter_ == f ? Filter::All : f); });
    chips_[f] = b;
    chips_box->addWidget(b);
  }
  box->addWidget(chips_wrap);

  list_ = new QWidget;
  list_->setObjectName(QStringLiteral("S1-08-rows"));
  list_->setAttribute(Qt::WA_StyledBackground);
  list_box_ = new QVBoxLayout(list_);
  list_box_->setContentsMargins(0, 0, 0, 0);
  list_box_->setSpacing(0);
  list_box_->addStretch();
  scroll_ = new QScrollArea;
  scroll_->setObjectName(QStringLiteral("S1-08-list"));
  scroll_->setWidgetResizable(true);
  scroll_->setFrameShape(QFrame::NoFrame);
  scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll_->setWidget(list_);
  scroll_->viewport()->setObjectName(QStringLiteral("S1-08-viewport"));
  body_ = new ui::kit::ScreenState(scroll_, this);
  body_->setObjectName(QStringLiteral("S1-08-body"));
  connect(body_, &ui::kit::ScreenState::retryRequested, this, &CameraTree::reload);
  connect(body_, &ui::kit::ScreenState::actionRequested, this, [this] {
    if (hasGlobal(kCameraManage)) invoke(QStringLiteral("camera.add"), {});
  });
  connect(body_, &ui::kit::ScreenState::stateChanged, this, &CameraTree::updateTreeState);
  box->addWidget(body_, 1);

  refresh_timer_ = new QTimer(this);
  // 앞 갱신이 아직 돌면 건너뛴다 — 늦은 서버에서 매번 새 갱신이 앞의 것을 버려 아무것도 반영되지 않는 일이 없게
  connect(refresh_timer_, &QTimer::timeout, this, [this] {
    if (pending_ == 0) reload();
  });

  // 화면 잠금 덮개(불투명) — 레이아웃 밖에서 트리 전체를 덮는다(resizeEvent). 떼어 낸 창에서 카메라 이름 · 상태를 가린다.
  screen_cover_ = new QWidget(this);
  screen_cover_->setObjectName(QStringLiteral("S1-08-screenlock"));
  screen_cover_->setAttribute(Qt::WA_StyledBackground);
  auto* cover_box = new QVBoxLayout(screen_cover_);
  cover_box->setSpacing(m::kSpaceSm);
  cover_box->addStretch(1);
  auto* cover_icon = new QLabel(screen_cover_);
  cover_icon->setAlignment(Qt::AlignCenter);
  auto paint_cover = [cover_icon] {
    cover_icon->setPixmap(ui::iconPixmap(QStringLiteral("lock-simple"), m::kIcon, ui::ThemeManager::instance().color(u"tx3"),
                                         cover_icon->devicePixelRatioF()));
  };
  paint_cover();
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, cover_icon, paint_cover);
  cover_box->addWidget(cover_icon);
  auto* cover_text = new QLabel(QStringLiteral("화면 잠김 · 주 창에서 잠금을 풉니다"), screen_cover_);
  cover_text->setObjectName(QStringLiteral("S1-08-screenlock-text"));
  cover_text->setFont(ui::uiFont(m::kTextSm));
  cover_text->setAlignment(Qt::AlignCenter);
  cover_text->setWordWrap(true);
  cover_box->addWidget(cover_text);
  cover_box->addStretch(2);
  screen_cover_->hide();

  setMinimumWidth(240);
  updateCounts();
  updateTreeState();
}

void CameraTree::setRefreshInterval(int ms) {
  refresh_ms_ = ms;
  if (ms <= 0) return refresh_timer_->stop();
  refresh_timer_->setInterval(ms);
  if (loaded_ && !switching_) refresh_timer_->start();
}

void CameraTree::reload() {
  if (!deps_.rest) return;
  if (refresh_ms_ > 0 && !refresh_timer_->isActive() && !switching_) refresh_timer_->start(refresh_ms_);
  const quint64 gen = ++gen_;
  pending_ = 3;
  if (!loaded_) body_->showLoading();
  // 응답은 셋이 다 올 때까지 따로 두었다가 onLoaded 에서 한꺼번에 바꾼다 — 그사이 상태 응답으로 다시 그려도
  // 반쯤 바뀐 판정(예: 카메라만 일시 오류)으로 트리가 깜박이지 않게
  const char* paths[] = {"/api/v1/cameras", "/api/v1/regions", "/api/v1/groups"};
  for (int i = 0; i < 3; ++i)
    ui::kit::featureProbe(deps_.rest, QLatin1String(paths[i]), this, [this, gen, i](Probe p, const net::ApiResult& r) {
      if (gen != gen_) return;
      fetched_[i] = {p, r};
      if (--pending_ == 0) onLoaded();
    });
}

void CameraTree::onLoaded() {
  loaded_ = true;
  std::tie(cameras_probe_, cameras_result_) = fetched_[0];
  std::tie(regions_probe_, regions_result_) = fetched_[1];
  std::tie(groups_probe_, groups_result_) = fetched_[2];
  // 주기 갱신 한 번의 일시 오류(연결 실패 · 5xx)로 트리가 무너지지 않게, 앞서 받은 목록이 있으면 그것을 남기되
  // 원인을 적어 두어 rebuild 가 직전 값을 흐리게 + 띠(원인 · [다시 시도])로 보인다(공통 규칙 '오류'). 서버 준비 중 ·
  // 권한 없음은 그대로 보인다.
  auto take = [](Probe& probe, bool& seen, QString& err, const net::ApiResult& r, auto& list, auto parse) {
    err.clear();
    if (probe == Probe::Available) {
      list = parse(r.body);
      seen = true;
    } else if (probe == Probe::Error && seen) {
      probe = Probe::Available;
      err = causeOf(r);
    } else {
      list.clear();
    }
  };
  take(cameras_probe_, cameras_seen_, cameras_err_, cameras_result_, cameras_, camerasFromJson);
  take(regions_probe_, regions_seen_, regions_err_, regions_result_, regions_, regionsFromJson);
  take(groups_probe_, groups_seen_, groups_err_, groups_result_, groups_, groupsFromJson);
  // 없어진 카메라의 상태는 버린다
  std::set<QString> ids;
  for (const Camera& c : cameras_) ids.insert(c.id);
  for (auto it = states_.begin(); it != states_.end();) it = ids.count(it->first) ? std::next(it) : states_.erase(it);
  rebuild();
  refreshStates();
}

void CameraTree::refreshStates() {
  if (!deps_.rest || switching_ || cameras_probe_ != Probe::Available || state_pending_ > 0) return;
  const quint64 gen = ++state_gen_;
  QPointer<CameraTree> self(this);
  // 응답마다 하나씩 줄인다(같은 세대일 때만 — 전환으로 세대가 바뀌면 0 에서 다시 센다)
  auto done = [](CameraTree* t, quint64 g) {
    if (g != t->state_gen_) return false;
    --t->state_pending_;
    return true;
  };
  // 연결 · 녹화: 진단 API 는 camera.manage 가 있어야 답한다 — 없으면 SSE 로만 안다
  if (hasGlobal(kCameraManage))
    for (const Camera& c : cameras_) {
      if (!(c.perms & nvr::perm::LIVE)) continue;
      ++state_pending_;
      deps_.rest->get(QStringLiteral("/api/v1/cameras/%1/diagnostics").arg(pct(c.id)), [self, gen, done, id = c.id](net::ApiResult r) {
        if (!self || !done(self, gen)) return;
        // 받지 못하면 옛 연결 · 녹화 값을 사실처럼 두지 않고 '모름'(회색 점)으로 — 알람(이벤트)은 따로 받는다
        const LiveState d = r.ok ? liveStateFromDiagnostics(r.body) : LiveState{};
        LiveState& s = self->states_[id];
        s.connection = d.connection;
        s.recording = d.recording;
        self->scheduleRebuild();
      });
    }
  // ⚑: 확인 안 된 이벤트가 있는 카메라 — 등급과 상관없이(캔버스 '모션 감지'(▲ 주의)도 ⚑, 칩 '⚑ 이벤트 n' = 확인 안 된
  // 것 모두). 서버가 EVENT 권한 있는 카메라만 돌려준다.
  const QString path = QStringLiteral("/api/v1/events?from=%1&acked=false&limit=1000").arg(nowUs() - kAlarmWindowUs);
  ++state_pending_;
  deps_.rest->get(path, [self, gen, done](net::ApiResult r) {
    if (!self || !done(self, gen)) return;
    if (!r.ok || !r.body.is_object()) {
      // 이벤트 상태를 새로 받지 못했다 — ⚑ · 이벤트 칩은 직전 값이라 흐리게(나머지 · 조작은 그대로), 띠에 원인 + [다시 시도]
      self->events_err_ = r.ok ? QStringLiteral("응답 형식이 맞지 않습니다") : causeOf(r);
      return self->scheduleRebuild();
    }
    self->events_err_.clear();
    std::set<QString> alarmed;
    if (auto ev = r.body.find("events"); ev != r.body.end() && ev->is_array())
      for (const json& e : *ev)
        if (e.is_object()) alarmed.insert(jstr(e, "camera_id"));
    for (const Camera& c : self->cameras_) self->states_[c.id].alarm = alarmed.count(c.id) > 0;
    self->scheduleRebuild();
  });
}

void CameraTree::handleSse(const net::SseEvent& ev) {
  const json& d = ev.data;
  if (ev.event == QLatin1String("reset") || ev.event == QLatin1String("perm_changed")) return reload();
  if (!d.is_object()) return;
  if (ev.event == QLatin1String("config_changed")) {
    const QString table = jstr(d, "table");
    if (table.startsWith(QLatin1String("camera")) || table.startsWith(QLatin1String("region")) ||
        table.startsWith(QLatin1String("group")))
      reload();
    return;
  }
  if (ev.event == QLatin1String("camera_state") || ev.event == QLatin1String("recording_state")) {
    const QString camera = jstr(d, "camera");
    if (camera.isEmpty()) return;
    LiveState& s = states_[camera];
    (ev.event == QLatin1String("camera_state") ? s.connection : s.recording) = jstr(d, "state");
    scheduleRebuild();
  } else if (ev.event == QLatin1String("event")) {
    // 새 이벤트는 아직 확인 전이다(등급 상관없이 ⚑ — 주기 갱신과 같은 판정)
    const QString camera = jstr(d, "camera_id");
    if (camera.isEmpty()) return;
    if (auto acked = d.find("acked"); acked != d.end() && acked->is_boolean() && acked->get<bool>()) return;
    states_[camera].alarm = true;  // 확인되면 다음 주기 갱신에서 풀린다
    scheduleRebuild();
  }
}

void CameraTree::setSwitching(bool on) {
  if (switching_ == on) return;
  switching_ = on;
  if (on) {
    // 캔버스(fo:'switching'): 트리는 그대로 — 서버 전환 중이라는 알림은 전역 배너(S1-17)가 맡는다. 다만 옛 노드로 보낸
    // 갱신은 늦게 와도 버리고, 전환이 끝날 때까지 주기 갱신을 멈춘다(끝나면 호출자가 reload).
    refresh_timer_->stop();
    ++gen_;
    ++state_gen_;
    pending_ = 0;
    state_pending_ = 0;
  }
  updateCounts();
  updateTreeState();
}

void CameraTree::focusSearch() {
  search_->setFocus(Qt::ShortcutFocusReason);
  search_->selectAll();
}

bool CameraTree::locate(const QString& camera) {
  auto cam = std::find_if(cameras_.begin(), cameras_.end(), [&](const Camera& c) { return c.id == camera; });
  if (cam == cameras_.end()) return false;
  // 지역 · 그룹 목록을 못 받은 모드(서버 준비 중 · 권한 없음)에서는 전체 모드에서 찾는다
  if (mode_ != Mode::All && (mode_ == Mode::Region ? regions_probe_ : groups_probe_) != Probe::Available) setMode(Mode::All);
  BuildInput in;
  in.mode = mode_;
  in.cameras = &cameras_;
  in.regions = &regions_;
  in.groups = &groups_;
  in.states = &states_;
  std::optional<QStringList> folders = folderPathOf(in, camera);
  if (!folders) {
    setMode(Mode::All);
    folders = QStringList();
  }
  // 검색 · 필터가 그 카메라를 가리면 푼다
  const LiveState st = states_.count(camera) ? states_.at(camera) : LiveState{};
  if (!passes(*cam, st, filter_)) setFilter(Filter::All);
  BuildInput by_query = in;
  by_query.mode = Mode::All;
  by_query.query = query_;
  const std::vector<Row> hits = buildRows(by_query);
  if (std::none_of(hits.begin(), hits.end(), [&](const Row& r) { return r.key == camera; })) setQuery(QString());
  for (const QString& key : *folders) collapsed_.erase(key);
  rebuild();
  const int index = rowOf(camera);
  if (index < 0) return false;
  selectRow(index);
  return true;
}

void CameraTree::setMode(Mode mode) {
  if (QAbstractButton* b = modes_->button(static_cast<int>(mode))) b->setChecked(true);
  if (mode_ == mode) return;
  mode_ = mode;
  rebuild();
}

void CameraTree::setQuery(const QString& query) {
  if (search_->text() != query) search_->setText(query);  // textChanged 가 다시 부른다
  if (query_ == query) return;
  query_ = query;
  rebuild();
}

void CameraTree::setFilter(Filter filter) {
  for (auto& [f, b] : chips_) b->setChecked(f == filter);
  if (filter_ == filter) return;
  filter_ = filter;
  rebuild();
}

void CameraTree::setExpanded(const QString& folder_key, bool expanded) {
  if (expanded == !collapsed_.count(folder_key)) return;
  if (expanded) collapsed_.erase(folder_key);
  else collapsed_.insert(folder_key);
  rebuild();
}

QWidget* CameraTree::rowWidget(int index) const {
  return index >= 0 && index < static_cast<int>(row_widgets_.size()) ? row_widgets_[index] : nullptr;
}

int CameraTree::rowOf(const QString& key) const {
  for (size_t i = 0; i < rows_.size(); ++i)
    if (rows_[i].key == key) return static_cast<int>(i);
  return -1;
}

int CameraTree::currentRow() const { return current_.isEmpty() ? -1 : rowOf(current_); }

void CameraTree::selectRow(int index, Qt::KeyboardModifiers mods) {
  if (index < 0 || index >= static_cast<int>(rows_.size())) return;
  const QString key = rows_[index].key;
  const int anchor = rowOf(anchor_);
  if (mods & Qt::ShiftModifier && anchor >= 0) {
    if (!(mods & Qt::ControlModifier)) selected_.clear();
    for (int i = std::min(anchor, index); i <= std::max(anchor, index); ++i) selected_.insert(rows_[i].key);
  } else if (mods & Qt::ControlModifier) {
    if (!selected_.erase(key)) selected_.insert(key);
    anchor_ = key;
  } else {
    selected_ = {key};
    anchor_ = key;
  }
  current_ = key;
  paintSelection();
  scroll_->ensureWidgetVisible(row_widgets_[index], 0, 0);
}

void CameraTree::selectAll() {
  for (const Row& r : rows_) selected_.insert(r.key);
  paintSelection();
}

QStringList CameraTree::selectedKeys() const {
  QStringList out;
  for (const Row& r : rows_)
    if (selected_.count(r.key)) out << r.key;
  return out;
}

QStringList CameraTree::camerasOf(const std::vector<int>& indexes) const {
  QStringList out;
  for (int i : indexes) out << rows_[i].cameras;
  out.removeDuplicates();
  return out;
}

QStringList CameraTree::selectedCameras() const {
  std::vector<int> picked;
  for (size_t i = 0; i < rows_.size(); ++i)
    if (selected_.count(rows_[i].key)) picked.push_back(static_cast<int>(i));
  return camerasOf(picked);
}

void CameraTree::paintSelection() {
  // 선택과 함께 초점 행(1px 테두리)도 옮겨 가므로 모두 다시 그린다(update 는 합쳐진다)
  for (size_t i = 0; i < row_widgets_.size(); ++i) {
    row_widgets_[i]->setSelected(selected_.count(rows_[i].key) > 0);
    row_widgets_[i]->markStale();  // 흐림(직전 값)이 바뀌었을 수 있다
    row_widgets_[i]->update();
  }
}

Counts CameraTree::counts() const { return countStates(cameras_, states_); }

void CameraTree::scheduleRebuild() {
  if (rebuild_queued_) return;
  rebuild_queued_ = true;
  // SSE · 상태 응답이 몰려 와도 한 번만 다시 그린다
  QTimer::singleShot(0, this, [this] {
    rebuild_queued_ = false;
    rebuild();
  });
}

void CameraTree::rebuild() {
  updateCounts();
  if (!loaded_) return;
  // 끌기가 도는 동안(중첩 이벤트 루프) 행을 지우면 그 행의 이벤트 처리기가 지워진 객체로 돌아가므로 끝난 뒤로 미룬다
  if (hold_) {
    rebuild_after_drag_ = true;
    return;
  }
  // 상태 틀: 카메라 목록이 먼저, 그다음 이 모드가 기다리는 목록
  if (!ui::kit::applyProbe(body_, cameras_probe_, cameras_result_, {QStringLiteral("GET /api/v1/cameras")},
                           QStringLiteral("카메라 보기"))) {
    rows_.clear();
  } else if (mode_ == Mode::Region &&
             !ui::kit::applyProbe(body_, regions_probe_, regions_result_, {QStringLiteral("GET /api/v1/regions")})) {
    rows_.clear();
  } else if (mode_ == Mode::Group &&
             !ui::kit::applyProbe(body_, groups_probe_, groups_result_, {QStringLiteral("GET /api/v1/groups")})) {
    rows_.clear();
  } else {
    BuildInput in;
    in.mode = mode_;
    in.cameras = &cameras_;
    in.regions = &regions_;
    in.groups = &groups_;
    in.states = &states_;
    in.query = query_;
    in.filter = filter_;
    in.collapsed = &collapsed_;
    // 카메라가 한 대도 없으면 빈 지역 폴더만 보이지 않고 빈 상태로(다음 행동: 카메라 추가)
    rows_ = cameras_.empty() ? std::vector<Row>{} : buildRows(in);
    const QString stale = staleReason();
    if (!rows_.empty() && stale.isEmpty()) {
      body_->showReady();
    } else if (!rows_.empty()) {
      // 직전 값은 흐리게 남기고 위 띠에 원인 + [다시 시도] — ScreenState 의 '내용 위 오류'. ScreenState 는 내용을 끄지만
      // 규칙은 '흐리게 유지'이지 조작 차단이 아니다 — 목록을 다시 켜고 흐림은 행 · 개수 · 칩이 스스로 그린다.
      if (body_->state() != ui::kit::ScreenState::State::Ready && body_->state() != ui::kit::ScreenState::State::Error)
        body_->showReady();
      body_->showError(stale);
      scroll_->setEnabled(true);
    } else if (cameras_.empty())
      body_->showEmpty(QStringLiteral("등록된 카메라가 없습니다"), QStringLiteral("카메라 추가 마법사에서 카메라를 찾아 등록합니다"),
                       QStringLiteral("카메라 추가"));
    else if (!query_.trimmed().isEmpty() || filter_ != Filter::All)
      body_->showEmpty(QStringLiteral("맞는 카메라가 없습니다"), QStringLiteral("검색어나 상태 필터를 바꿔 보세요"));
    else
      body_->showEmpty(QStringLiteral("보일 카메라가 없습니다"));
  }
  gateEmptyAction();
  // 없어진 행의 선택은 버린다
  std::set<QString> keys;
  for (const Row& r : rows_) keys.insert(r.key);
  for (auto it = selected_.begin(); it != selected_.end();) it = keys.count(*it) ? std::next(it) : selected_.erase(it);

  // 주기 갱신은 대개 아무것도 바꾸지 않는다 — 같으면 행 위젯을 그대로 둔다(깜박임 · 끄는 중인 행이 바뀌는 일 없게)
  const auto same = [](const Row& a, const Row& b) {
    return a.folder == b.folder && a.depth == b.depth && a.key == b.key && a.label == b.label && a.tag == b.tag &&
           a.count == b.count && a.path == b.path && a.status == b.status && a.expanded == b.expanded && a.cameras == b.cameras;
  };
  if (shown_.size() == rows_.size() && std::equal(rows_.begin(), rows_.end(), shown_.begin(), same)) {
    paintSelection();
    return updateTreeState();
  }
  shown_ = rows_;
  // 행 자신의 클릭 · 더블클릭 처리 안에서도 불리므로 바로 지우지 않는다
  for (TreeRow* w : row_widgets_) {
    w->hide();
    list_box_->removeWidget(w);
    w->deleteLater();
  }
  row_widgets_.clear();
  for (size_t i = 0; i < rows_.size(); ++i) {
    auto* w = new TreeRow(this, static_cast<int>(i), rows_[i], list_);
    w->setSelected(selected_.count(rows_[i].key) > 0);
    w->markStale();
    list_box_->insertWidget(static_cast<int>(i), w);
    w->show();  // 레이아웃은 다음 이벤트 루프에서야 보이게 한다 — 그 틈에 옛 행은 숨고 새 행은 안 보이는 일이 없게
    row_widgets_.push_back(w);
  }
  updateTreeState();
}

void CameraTree::updateCounts() {
  const Counts n = counts();
  const bool known = loaded_ && cameras_probe_ == Probe::Available;
  // 새로 받지 못한 직전 값은 행처럼 흐리게: 목록이면 머리 개수 · 상태 칩 수 모두, 이벤트 상태만이면 이벤트 칩
  const bool lists = listsStale(), events = eventsStale();
  const QString old = QStringLiteral(" · 직전 값(새로 받지 못했습니다)");
  const QString moving = switching_ ? QStringLiteral(" · 서버 전환 중 — 전환 뒤 다시 받습니다") : QString();
  count_->setText(!known ? QString() : QStringLiteral("%1/%2").arg(n.online).arg(n.total));
  count_->setToolTip(QStringLiteral("연결 %1 · 전체 %2").arg(n.online).arg(n.total) + (lists ? old : QString()) + moving);
  setDimmed(count_, lists);
  chipOf(chips_[Filter::All])->setLabel(QStringLiteral("전체"));
  chipOf(chips_[Filter::Offline])->setLabel(QStringLiteral("끊김 %1").arg(n.offline));
  chipOf(chips_[Filter::NotRecording])->setLabel(QStringLiteral("녹화 안 됨 %1").arg(n.not_recording));
  chipOf(chips_[Filter::Alarm])->setLabel(QStringLiteral("이벤트 %1").arg(n.alarm));
  for (Filter f : {Filter::Offline, Filter::NotRecording, Filter::Alarm}) {
    const bool stale = lists || (f == Filter::Alarm && events);
    chipOf(chips_[f])->setStale(stale);
    chips_[f]->setToolTip(chips_[f]->property("tip").toString() + (stale ? old : QString()) + moving);
  }
}

bool CameraTree::listsStale() const {
  return !cameras_err_.isEmpty() || (mode_ == Mode::Region && !regions_err_.isEmpty()) ||
         (mode_ == Mode::Group && !groups_err_.isEmpty());
}

QString CameraTree::staleReason() const {
  auto line = [](const QString& what, const QString& cause) {
    return QStringLiteral("%1 새로 받지 못했습니다 — %2. 흐린 값은 이전 값입니다.").arg(what, cause);
  };
  if (!cameras_err_.isEmpty()) return line(QStringLiteral("카메라 목록을"), cameras_err_);
  if (mode_ == Mode::Region && !regions_err_.isEmpty()) return line(QStringLiteral("지역 목록을"), regions_err_);
  if (mode_ == Mode::Group && !groups_err_.isEmpty()) return line(QStringLiteral("그룹 목록을"), groups_err_);
  if (!events_err_.isEmpty()) return line(QStringLiteral("이벤트 상태를"), events_err_);
  return {};
}

void CameraTree::gateEmptyAction() {
  auto* action = body_->findChild<QPushButton*>(QStringLiteral("stateAction"));
  if (!action) return;
  // 이 화면이 띄우는 빈 상태 중 단추가 있는 것은 '등록된 카메라가 없습니다' 의 [카메라 추가] 하나
  const bool add = body_->state() == ui::kit::ScreenState::State::Empty && cameras_.empty();
  const bool allowed = !add || hasGlobal(kCameraManage);
  action->setEnabled(allowed);
  action->setToolTip(allowed ? QString() : ui::kit::permissionTooltip(kCameraManage));
}

QSize CameraTree::sizeHint() const { return {260, QWidget::sizeHint().height()}; }

void CameraTree::setControlLocked(bool on, QWidget* bar) {
  QWidget* want = on ? bar : nullptr;
  if (lock_bar_ != want) {
    if (lock_bar_) lock_bar_->removeEventFilter(this);
    lock_bar_ = want;
    if (want) want->installEventFilter(this);  // 띠가 자리 · 크기를 바꾸면 빈 줄을 다시 맞춘다
  }
  if (control_locked_ != on) {
    control_locked_ = on;
    setProperty("controlLocked", on);
    if (on) {
      auto* fx = new QGraphicsOpacityEffect(this);
      fx->setOpacity(kDisabledOpacity);  // 캔버스 dim(opacity 0.45)
      setGraphicsEffect(fx);             // 이전 효과는 Qt 가 지운다
    } else {
      setGraphicsEffect(nullptr);
    }
    applyInputBlock();
  }
  updateLockGap();
  // 잠금 모듈은 덮개를 띄운 뒤에 띠 자리를 잡는다 — 그 뒤에 한 번 더
  if (on) QTimer::singleShot(0, this, &CameraTree::updateLockGap);
}

void CameraTree::updateLockGap() {
  int gap = 0;
  QWidget* bar = lock_bar_;
  if (control_locked_ && bar && bar->isVisible() && bar->window() == window()) {
    const QRect b(bar->mapToGlobal(QPoint(0, 0)), bar->size());
    const QRect me(mapToGlobal(QPoint(0, 0)), size());
    // 띠가 트리 맨 위를 덮으면 덮은 높이만큼(트리 안에서 시작하는 띠는 상관없다)
    if (b.intersects(me) && b.top() <= me.top()) gap = std::min(b.bottom() + 1 - me.top(), height() / 2);
  }
  gap = std::max(gap, 0);
  lock_gap_->setProperty("gap", gap);
  if (lock_gap_->height() == gap && lock_gap_->isVisible() == (gap > 0)) return;
  lock_gap_->setFixedHeight(gap);
  lock_gap_->setVisible(gap > 0);
}

void CameraTree::setScreenLocked(bool on) {
  if (screen_locked_ == on) return;
  screen_locked_ = on;
  setProperty("screenLocked", on);
  screen_cover_->setGeometry(rect());
  screen_cover_->setVisible(on);
  if (on) screen_cover_->raise();
  applyInputBlock();
}

void CameraTree::applyInputBlock() {
  const bool block = control_locked_ || screen_locked_;
  if (block == input_blocked_) return;
  input_blocked_ = block;
  if (block) {
    // 캔버스 pointer-events:none — 잠금 덮개는 주 창에만 있어 떼어 낸 도크 창까지 덮지 못하므로 트리 스스로도 막는다
    qApp->installEventFilter(this);
    if (QWidget* f = QApplication::focusWidget(); f && (f == this || isAncestorOf(f))) f->clearFocus();
  } else {
    qApp->removeEventFilter(this);
  }
}

void CameraTree::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  screen_cover_->setGeometry(rect());
  if (control_locked_) updateLockGap();
}

bool CameraTree::eventFilter(QObject* watched, QEvent* event) {
  const QEvent::Type t = event->type();
  if (input_blocked_ && watched->isWidgetType() && lockBlocks(t)) {
    auto* w = static_cast<QWidget*>(watched);
    if (w == this || isAncestorOf(w)) {
      if (t == QEvent::ShortcutOverride) event->accept();  // 트리 안 키가 주 창 단축키로 새지 않게
      return true;
    }
  }
  if (watched == lock_bar_ && (t == QEvent::Move || t == QEvent::Resize || t == QEvent::Show || t == QEvent::Hide))
    updateLockGap();
  if (watched == head_ && t == QEvent::MouseButtonDblClick && static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) {
    emit detachRequested();
    return true;
  }
  return QWidget::eventFilter(watched, event);
}

void CameraTree::focusInEvent(QFocusEvent* event) {
  QWidget::focusInEvent(event);
  if (QWidget* w = rowWidget(currentRow())) w->update();
}

void CameraTree::focusOutEvent(QFocusEvent* event) {
  QWidget::focusOutEvent(event);
  if (QWidget* w = rowWidget(currentRow())) w->update();
}

void CameraTree::updateTreeState() {
  setProperty("treeState", switching_ ? QStringLiteral("switching") : ui::kit::ScreenState::stateId(body_->state()));
}

uint32_t CameraTree::permsOf(const QString& camera) const {
  for (const Camera& c : cameras_)
    if (c.id == camera) return c.perms;
  return 0;
}

QStringList CameraTree::withPerm(const QStringList& cameras, uint32_t bit) const {
  QStringList out;
  for (const QString& c : cameras)
    if (permsOf(c) & bit) out << c;
  return out;
}

bool CameraTree::hasGlobal(const QString& perm) const { return !deps_.session || deps_.session->hasGlobalPermission(perm); }

QMimeData* CameraTree::dragMime(int index) const {
  if (index < 0 || index >= static_cast<int>(rows_.size())) return nullptr;
  const QStringList cams =
      withPerm(selected_.count(rows_[index].key) ? selectedCameras() : rows_[index].cameras, nvr::perm::LIVE);
  return cams.isEmpty() ? nullptr : layout::makeCameraMime(cams);
}

void CameraTree::startDrag(int index) {
  QMimeData* mime = dragMime(index);
  if (!mime) return;
  auto* drag = new QDrag(row_widgets_[index]);
  drag->setMimeData(mime);
  ++hold_;
  drag->exec(Qt::CopyAction | Qt::MoveAction, Qt::CopyAction);
  release();
}

void CameraTree::popupMenu(int index, const QPoint& global_pos) {
  // exec 대신 popup — 메뉴가 떠 있어도 이벤트 루프 · 트리 갱신이 그대로 돈다(동작은 값으로 잡아 둔다)
  QMenu* menu = contextMenu(index, this);
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->popup(global_pos);
}

void CameraTree::release() {
  if (--hold_ == 0 && rebuild_after_drag_) {
    rebuild_after_drag_ = false;
    scheduleRebuild();
  }
}

void CameraTree::invoke(const QString& id, const QVariantMap& args) {
  if (intent_) intent_(id, args);
}

void CameraTree::activateRow(int index) {
  if (index < 0 || index >= static_cast<int>(rows_.size())) return;
  const Row& r = rows_[index];
  if (r.folder) return setExpanded(r.key, !r.expanded);
  invoke(QStringLiteral("live.focusCamera"), {{QStringLiteral("camera"), r.key}});
}

QMenu* CameraTree::contextMenu(int index, QWidget* parent) {
  auto* menu = new QMenu(parent);
  menu->setObjectName(QStringLiteral("S1-08-menu"));
  menu->setToolTipsVisible(true);  // 꺼진 항목의 까닭(권한)을 보인다
  if (index < 0 || index >= static_cast<int>(rows_.size())) return menu;
  const QStringList cams = selected_.count(rows_[index].key) ? selectedCameras() : rows_[index].cameras;
  const QString one = cams.size() == 1 ? cams.first() : QString();
  const QString need_one = QStringLiteral("카메라 하나를 고르면 됩니다");
  auto gate = [](QAction* a, bool ok, const QString& why) {
    a->setEnabled(ok);
    a->setToolTip(ok ? QString() : why);
  };

  const QStringList playable = withPerm(cams, nvr::perm::PLAYBACK);
  const QStringList exportable = withPerm(cams, nvr::perm::EXPORT);
  // 재생은 조금 전부터, 다운로드 구간은 최근 1시간을 처음 값으로 연다(받는 화면에서 바꾼다)
  QAction* play = menu->addAction(QStringLiteral("재생"), this, [this, playable] {
    invoke(QStringLiteral("playback.open"),
           {{QStringLiteral("cameras"), playable}, {QStringLiteral("at_us"), nowUs() - 30LL * 1000 * 1000}});
  });
  play->setObjectName(QStringLiteral("S1-08-menu-playback"));
  gate(play, !playable.isEmpty(), ui::kit::permissionTooltip(QStringLiteral("PLAYBACK")));
  QAction* down = menu->addAction(QStringLiteral("녹화 다운로드…"), this, [this, exportable] {
    const qint64 end = nowUs();
    invoke(QStringLiteral("download.open"), {{QStringLiteral("cameras"), exportable},
                                             {QStringLiteral("from_us"), end - 3600LL * 1000 * 1000},
                                             {QStringLiteral("to_us"), end}});
  });
  down->setObjectName(QStringLiteral("S1-08-menu-download"));
  gate(down, !exportable.isEmpty(), ui::kit::permissionTooltip(QStringLiteral("EXPORT")));
  menu->addSeparator();

  const bool manage = hasGlobal(kCameraManage);
  QAction* settings = menu->addAction(QStringLiteral("설정"), this, [this, one] {
    invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("camera")}, {QStringLiteral("camera"), one}});
  });
  settings->setObjectName(QStringLiteral("S1-08-menu-settings"));
  gate(settings, !one.isEmpty() && manage, one.isEmpty() ? need_one : ui::kit::permissionTooltip(kCameraManage));
  QAction* diag = menu->addAction(QStringLiteral("진단"), this, [this, one] {
    invoke(QStringLiteral("camera.diagnose"), {{QStringLiteral("camera"), one}});
  });
  diag->setObjectName(QStringLiteral("S1-08-menu-diagnose"));
  gate(diag, !one.isEmpty() && manage, one.isEmpty() ? need_one : ui::kit::permissionTooltip(kCameraManage));
  QAction* map = menu->addAction(QStringLiteral("지도에서 보기"), this, [this, one] {
    invoke(QStringLiteral("emap.open"), {{QStringLiteral("camera"), one}});
  });
  map->setObjectName(QStringLiteral("S1-08-menu-emap"));
  const bool live = !one.isEmpty() && (permsOf(one) & nvr::perm::LIVE);
  gate(map, live, one.isEmpty() ? need_one : ui::kit::permissionTooltip(QStringLiteral("LIVE")));
  return menu;
}

void CameraTree::keyPressEvent(QKeyEvent* event) {
  const int cur = currentRow();
  const int n = static_cast<int>(rows_.size());
  const Qt::KeyboardModifiers extend = event->modifiers() & Qt::ShiftModifier;
  switch (event->key()) {
    case Qt::Key_Down:
      if (n) selectRow(cur < 0 ? 0 : std::min(cur + 1, n - 1), extend);
      return;
    case Qt::Key_Up:
      if (n) selectRow(cur < 0 ? 0 : std::max(cur - 1, 0), extend);
      return;
    case Qt::Key_Left:
    case Qt::Key_Right:
      if (cur >= 0 && rows_[cur].folder) setExpanded(rows_[cur].key, event->key() == Qt::Key_Right);
      return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
      if (cur >= 0) activateRow(cur);
      return;
    case Qt::Key_A:
      if (event->modifiers() & Qt::ControlModifier) return selectAll();
      break;
    case Qt::Key_F10:
      if (!extend) break;
      [[fallthrough]];
    case Qt::Key_Menu:
      if (QWidget* w = rowWidget(cur)) popupMenu(cur, w->mapToGlobal(QPoint(w->width() / 2, w->height())));
      return;
    default: break;
  }
  QWidget::keyPressEvent(event);
}

}  // namespace nvr::client::screens::camera_tree
