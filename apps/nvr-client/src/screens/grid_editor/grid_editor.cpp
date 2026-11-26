#include "screens/grid_editor/grid_editor.h"

#include <algorithm>
#include <utility>

#include <QAbstractItemModel>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QEnterEvent>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QSvgRenderer>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "layout/layout_model.h"
#include "layout/layout_sync.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/grid_editor/grid_canvas.h"
#include "ui/app_bar.h"
#include "ui/help_button.h"
#include "ui/icons.h"
#include "ui/kit/buttons.h"
#include "ui/kit/format_time.h"
#include "ui/kit/style.h"
#include "ui/kit/toast.h"
#include "ui/kit/toolbar.h"
#include "ui/main_window.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::grid_editor {

namespace m = ui::metrics;
using nlohmann::json;

namespace {

constexpr int kThumbW = 36, kThumbH = 22;
constexpr int kOrderRow = 32;

enum OrderRole { IdRole = Qt::UserRole, DwellRole, ExcludedRole, CurrentRole };

QColor token(const char* name) { return ui::ThemeManager::instance().color(QString::fromLatin1(name)); }

QString dwellText(int s) { return s % 60 == 0 ? QStringLiteral("%1분").arg(s / 60) : QStringLiteral("%1초").arg(s); }

// 프리셋 썸네일 — 칸마다 글자색 50% 사각형(캔버스와 같은 모양)
QPixmap presetThumb(const layout::Grid& grid, const QColor& color, qreal dpr) {
  QPixmap pm(QSize(kThumbW, kThumbH) * dpr);
  pm.setDevicePixelRatio(dpr);
  pm.fill(Qt::transparent);
  QPainter g(&pm);
  QColor fill = color;
  fill.setAlphaF(0.5f);
  const double cw = (kThumbW + 1.0) / grid.cols, ch = (kThumbH + 1.0) / grid.rows;
  for (const layout::Cell& c : grid.cells) g.fillRect(QRectF(c.c * cw, c.r * ch, c.cs * cw - 1, c.rs * ch - 1), fill);
  return pm;
}

// 되돌리기(왼쪽으로 꺾인 화살표). 아이콘 모음에 아직 없는 모양이라 직접 그린다 — 24 격자 좌표.
QIcon undoGlyph() {
  QIcon icon;
  const auto draw = [](const QColor& color) {
    const qreal dpr = qApp ? qApp->devicePixelRatio() : 1.0;
    QPixmap pm(QSize(m::kIcon, m::kIcon) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter g(&pm);
    g.setRenderHint(QPainter::Antialiasing);
    g.scale(m::kIcon / 24.0, m::kIcon / 24.0);
    g.setPen(QPen(color, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    QPainterPath path;
    path.moveTo(9, 14);
    path.lineTo(4, 9);
    path.lineTo(9, 4);
    path.moveTo(4, 9);
    path.lineTo(15, 9);
    path.arcTo(QRectF(10, 9, 10, 10), 90, -180);
    path.lineTo(12, 19);
    g.drawPath(path);
    return pm;
  };
  icon.addPixmap(draw(token("tx2")), QIcon::Normal);
  QColor off = token("tx2");
  off.setAlphaF(static_cast<float>(ui::kDisabledOpacity));
  icon.addPixmap(draw(off), QIcon::Disabled);
  return icon;
}

// 상태 기호 중 아이콘 모음(res/icons)에 아직 없는 두 모양 — 캔버스 글자 ✓(가는 체크) · ⚠(속이 찬 삼각형).
// Phosphor check-bold(12px 에서 획 1px 남짓 — 글자 ✓ 굵기) · warning-fill 의 경로(256 격자)를 토큰 색으로 그린다.
// 그 밖의 이름은 아이콘 모음에서 꺼낸다.
const char* localGlyphPath(const QString& name) {
  if (name == u"check")
    return "M232.49,80.49l-128,128a12,12,0,0,1-17,0l-56-56a12,12,0,1,1,17-17L96,183,215.51,63.51a12,12,0,0,1,17,17Z";
  if (name == u"warning-fill")
    return "M236.8,188.09,149.35,36.22h0a24.76,24.76,0,0,0-42.7,0L19.2,188.09a23.51,23.51,0,0,0,0,23.72A24.35,24.35,0,0,0,40.55,"
           "224h174.9a24.35,24.35,0,0,0,21.33-12.19A23.51,23.51,0,0,0,236.8,188.09ZM120,104a8,8,0,0,1,16,0v40a8,8,0,0,1-16,0Zm8,"
           "88a12,12,0,1,1,12-12A12,12,0,0,1,128,192Z";
  return nullptr;
}

QPixmap glyphPixmap(const QString& name, int px, const QColor& color, qreal dpr) {
  const char* path = localGlyphPath(name);
  if (!path) return ui::iconPixmap(name, px, color, dpr);
  const QByteArray svg = QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 256 256\"><path fill-rule=\"evenodd\" fill=\"") +
                         color.name(QColor::HexRgb).toLatin1() + QByteArrayLiteral("\" fill-opacity=\"") +
                         QByteArray::number(color.alphaF()) + QByteArrayLiteral("\" d=\"") + path + QByteArrayLiteral("\"/></svg>");
  QSvgRenderer renderer(svg);
  QPixmap pm(QSize(px, px) * dpr);
  pm.fill(Qt::transparent);
  QPainter g(&pm);
  g.setRenderHint(QPainter::Antialiasing);
  renderer.render(&g, QRectF(QPointF(0, 0), QSizeF(pm.size())));
  g.end();
  pm.setDevicePixelRatio(dpr);
  return pm;
}

// 머무는 시간 콤보 — 캔버스 select 처럼 오른쪽에 ⌄(caret-down). QSS 로 상자를 칠하면 Fusion 화살표가 사라지므로
// 아이콘 모음의 caret-down 을 토큰 색(tx3 · 꺼지면 txd)으로 직접 그린다.
class DwellCombo : public QComboBox {
 public:
  static constexpr int kArrowBox = 26;  // 오른쪽 화살표 자리(안쪽 여백 9 + 아이콘 16 + 테두리 1)
  using QComboBox::QComboBox;

 protected:
  void paintEvent(QPaintEvent* event) override {
    QComboBox::paintEvent(event);
    QPainter p(this);
    const int px = m::kIcon;
    const QRect box(width() - kArrowBox, (height() - px) / 2, px, px);
    p.drawPixmap(box, ui::iconPixmap(QStringLiteral("caret-down"), px, token(isEnabled() ? "tx3" : "txd"), devicePixelRatioF()));
  }
};

// 순환 순서 한 줄 — 손잡이 점 · 이름 · 머무는 시간. 순환에서 뺀 탭은 점선, 편집 중인 탭은 강조 테두리.
class OrderDelegate : public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::QStyledItemDelegate;

  QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex&) const override {
    return QSize(option.rect.width(), kOrderRow);
  }

  void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
    const bool excluded = index.data(ExcludedRole).toBool(), current = index.data(CurrentRole).toBool();
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    const QRectF box = QRectF(option.rect).adjusted(0.5, 0.5, -0.5, -0.5);
    p->setPen(QPen(token(excluded ? "ln3" : current ? "ac" : "ln"), 1, excluded ? Qt::DashLine : Qt::SolidLine));
    p->setBrush(excluded ? QColor(Qt::transparent) : token("bg"));
    p->drawRoundedRect(box, m::kRadiusMd, m::kRadiusMd);
    if (option.state & QStyle::State_HasFocus) {
      p->setPen(QPen(token("ac"), m::kFocusRing));
      p->setBrush(Qt::NoBrush);
      p->drawRoundedRect(box.adjusted(1, 1, -1, -1), m::kRadiusSm, m::kRadiusSm);
    }
    // 손잡이 — 2열 3행 점
    p->setPen(Qt::NoPen);
    p->setBrush(token("tx4"));
    const QPointF o(option.rect.left() + 12, option.rect.center().y() - 4);
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 2; ++j) p->drawEllipse(o + QPointF(j * 4, i * 4), 1.1, 1.1);
    const QRect text = option.rect.adjusted(28, 0, -10, 0);
    QFont dwell = ui::uiFont(m::kTextSm);
    ui::setTabularNumbers(dwell);
    p->setFont(dwell);
    p->setPen(token(excluded ? "tx4" : "tx3"));
    const QString d = index.data(DwellRole).toString();
    p->drawText(text, Qt::AlignRight | Qt::AlignVCenter, d);
    p->setFont(ui::uiFont(m::kTextBody));
    p->setPen(token(excluded ? "tx4" : "tx"));
    const int name_w = text.width() - p->fontMetrics().horizontalAdvance(d) - m::kSpaceMd;
    p->drawText(text, Qt::AlignLeft | Qt::AlignVCenter,
                p->fontMetrics().elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideRight, name_w));
    p->restore();
  }
};

QLabel* mutedLabel(const QString& text, QWidget* parent, int px = m::kTextSm) {
  auto* l = new QLabel(text, parent);
  l->setFont(ui::uiFont(px));
  ui::kit::setThemedStyle(l, QStringLiteral("QLabel { color: {{tx3}}; }"));
  return l;
}

QPushButton* stepButton(const QString& text, const QString& name, const QString& id, QWidget* parent) {
  QPushButton* b = ui::kit::secondaryButton(text, parent);
  b->setObjectName(id);
  b->setAccessibleName(name);
  b->setToolTip(name);
  b->setFixedSize(m::kControl, m::kControl);
  return b;
}

// 머리 아래 알림 줄(취소 확인 · 저장 실패 · 서버 전환 중). bg · line 은 토큰 이름.
QWidget* strip(const QString& id, QWidget* parent, const char* bg = "wb", const char* line = "wl") {
  auto* w = new QWidget(parent);
  w->setObjectName(id);
  w->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(
      w, QStringLiteral("#%1 { background: {{%2}}; border-bottom: 1px solid {{%3}}; }").arg(id, QLatin1String(bg), QLatin1String(line)));
  auto* box = new QHBoxLayout(w);
  box->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  box->setSpacing(m::kSpaceMd + 2);
  w->hide();
  return w;
}

// 칩(캔버스 .chip — 둥근 알약 · 11.5 · 안쪽 2 9). 높이를 정해 두고 모서리를 그 반으로 — 줄 높이에 늘어나지 않게.
constexpr int kChipH = 20;

}  // namespace

// ---------------------------------------------------------------- UndoNote

UndoNote::UndoNote(QWidget* parent) : QFrame(parent), text_(new QLabel(this)) {
  setObjectName(QStringLiteral("S2-toast"));
  setAccessibleName(QStringLiteral("작업 알림"));
  setFocusPolicy(Qt::NoFocus);
  ui::kit::setThemedStyle(this, QStringLiteral("#S2-toast { background: {{pn}}; border: 1px solid {{ln3}}; border-radius: %1px; }"
                                               " #S2-toast-text { color: {{tx}}; }"
                                               // ✕ 는 24 정사각 — 앱 QSS 의 도구 버튼 최소 높이(28)를 푼다
                                               " #S2-toast QToolButton { min-height: 0; padding: 0; }")
                                    .arg(m::kRadiusLg));
  auto* shadow = new QGraphicsDropShadowEffect(this);
  shadow->setBlurRadius(20);
  shadow->setOffset(0, 8);
  shadow->setColor(token("sh"));
  setGraphicsEffect(shadow);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, shadow, [shadow] { shadow->setColor(token("sh")); });
  auto* box = new QHBoxLayout(this);
  // 캔버스 padding 6 8 6 12 · gap 10
  box->setContentsMargins(m::kSpaceLg, m::kSpaceSm, m::kSpaceMd, m::kSpaceSm);
  box->setSpacing(m::kSpaceMd + 2);
  text_->setObjectName(QStringLiteral("S2-toast-text"));
  text_->setFont(ui::uiFont(m::kTextBody));
  box->addWidget(text_);
  QPushButton* undo = ui::kit::secondaryButton(QStringLiteral("되돌리기"), this);
  undo->setObjectName(QStringLiteral("S2-toast-undo"));
  ui::kit::setButtonSmall(undo);
  undo->setFocusPolicy(Qt::NoFocus);
  undo->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("되돌리기"), QKeySequence(QStringLiteral("Ctrl+Z"))));
  connect(undo, &QPushButton::clicked, this, &UndoNote::undo);
  box->addWidget(undo);
  QToolButton* x = ui::kit::iconButton(QStringLiteral("x"), QStringLiteral("알림 닫기"), this, ui::kit::IconSize::Small);
  x->setObjectName(QStringLiteral("S2-toast-close"));
  x->setFixedSize(m::kControlSmall, m::kControlSmall);  // 캔버스 24 × 24
  x->setFocusPolicy(Qt::NoFocus);
  connect(x, &QToolButton::clicked, this, &UndoNote::close);
  box->addWidget(x);
  timer_.setSingleShot(true);
  connect(&timer_, &QTimer::timeout, this, &UndoNote::close);
  hide();
}

void UndoNote::post(const QString& text, std::function<void()> undo) {
  text_->setText(text);
  undo_ = std::move(undo);
  remaining_ms_ = duration_ms_;
  timer_.start(remaining_ms_);
  running_.start();
  show();
}

void UndoNote::close() {
  timer_.stop();
  undo_ = {};
  hide();
}

void UndoNote::undo() {
  auto fn = std::move(undo_);
  close();
  if (fn) fn();
}

QString UndoNote::text() const { return text_->text(); }

void UndoNote::enterEvent(QEnterEvent* event) {
  if (timer_.isActive()) {
    remaining_ms_ = std::max(0, remaining_ms_ - static_cast<int>(running_.elapsed()));
    timer_.stop();
  }
  QFrame::enterEvent(event);
}

void UndoNote::leaveEvent(QEvent* event) {
  if (shown() && !timer_.isActive()) {
    timer_.start(std::max(1, remaining_ms_));
    running_.restart();
  }
  QFrame::leaveEvent(event);
}

// ---------------------------------------------------------------- GridEditor

QLabel* GridEditor::stateIcon(QWidget* parent, const QString& icon, const QString& token, int px) {
  auto* l = new QLabel(parent);
  l->setFixedSize(px, px);
  setStateIcon(l, icon, token);
  return l;
}

void GridEditor::setStateIcon(QLabel* label, const QString& icon, const QString& token) {
  label->setProperty("icon", icon);
  label->setPixmap(glyphPixmap(icon, label->width(), ui::ThemeManager::instance().color(token), devicePixelRatioF()));
  for (auto& [l, spec] : strip_icons_)
    if (l == label) return void(spec = icon + QLatin1Char('|') + token);
  strip_icons_.emplace_back(label, icon + QLatin1Char('|') + token);
}

QWidget* GridEditor::panelHead(const QString& id, const QString& title, bool top_line, QWidget* parent, const QString& help_title,
                               const QString& body, const QString& detail, QWidget* extra) {
  auto* head = new QWidget(parent);
  head->setObjectName(id);
  head->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(head, QStringLiteral("#%1 { border-bottom: 1px solid {{ln}};%2 } #%1 > QLabel#%1-title { color: {{tx}}; }")
                                    .arg(id, top_line ? QStringLiteral(" border-top: 1px solid {{ln}};") : QString()));
  auto* box = new QHBoxLayout(head);
  box->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
  box->setSpacing(m::kSpaceMd);
  auto* t = new QLabel(title, head);
  t->setObjectName(id + QStringLiteral("-title"));
  t->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  box->addWidget(t);
  if (extra) {
    extra->setParent(head);
    box->addWidget(extra);
  }
  box->addStretch(1);
  auto* help = new ui::HelpButton(help_title, body, detail, head);
  help->setAccessibleName(help_title + QStringLiteral(" 도움말"));
  box->addWidget(help);
  return head;
}

bool GridEditor::locked() const { return save_state_ == SaveState::Saving || switching_; }

void GridEditor::setSyncStamp(std::shared_ptr<const SyncStamp> stamp) {
  stamp_ = std::move(stamp);
  refreshVersion();
}

GridEditor::GridEditor(const ScreenContext& ctx, const QString& tab, QWidget* parent)
    : QWidget(parent), ctx_(ctx), draft_(ctx.model ? ctx.model->layout() : layout::Layout{}, tab) {
  setObjectName(QStringLiteral("S2"));
  setAttribute(Qt::WA_StyledBackground);
  setFocusPolicy(Qt::StrongFocus);
  ui::kit::setThemedStyle(this, QStringLiteral("#S2 { background: {{bg}}; }"));
  hide();

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(0);
  root->addWidget(buildHeader());

  confirm_ = strip(QStringLiteral("S2-08-confirm"), this);
  confirm_->setAccessibleName(QStringLiteral("편집 취소 확인"));
  confirm_text_ = new QLabel(confirm_);
  confirm_text_->setObjectName(QStringLiteral("S2-08-confirm-text"));
  confirm_text_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  ui::kit::setThemedStyle(confirm_text_, QStringLiteral("QLabel { color: {{evt}}; }"));
  auto* cbox = static_cast<QHBoxLayout*>(confirm_->layout());
  // 상태 기호 ⚠(속이 찬 삼각형) + 글자(캔버스 "⚠ 바꾼 내용 n건을 버릴까요?")
  QLabel* cicon = stateIcon(confirm_, QStringLiteral("warning-fill"), QStringLiteral("evt"));
  cicon->setObjectName(QStringLiteral("S2-08-confirm-icon"));
  cbox->addWidget(cicon);
  cbox->addWidget(confirm_text_);
  cbox->addStretch();
  QPushButton* keep = ui::kit::secondaryButton(QStringLiteral("계속 편집"), confirm_);
  keep->setObjectName(QStringLiteral("S2-08-keep"));
  connect(keep, &QPushButton::clicked, this, [this] {
    confirm_->hide();
    setFocus();
  });
  QPushButton* discard = ui::kit::primaryButton(QStringLiteral("버리고 닫기"), confirm_);
  discard->setObjectName(QStringLiteral("S2-08-discard"));
  connect(discard, &QPushButton::clicked, this, [this] { close(false); });
  cbox->addWidget(keep);
  cbox->addWidget(discard);
  root->addWidget(confirm_);

  // 저장 실패(화면 상태 '저장 실패') — ✕ 기호 + 글자, 편집 내용 유지 + [다시 시도] · [버리기]
  error_ = strip(QStringLiteral("S2-08-error"), this, "bb", "bl");
  auto* ebox = static_cast<QHBoxLayout*>(error_->layout());
  QLabel* eicon = stateIcon(error_, QStringLiteral("x-circle-fill"), QStringLiteral("rect"));
  eicon->setObjectName(QStringLiteral("S2-08-error-icon"));
  ebox->addWidget(eicon);
  error_text_ = new QLabel(error_);
  error_text_->setObjectName(QStringLiteral("S2-08-error-text"));
  error_text_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  ui::kit::setThemedStyle(error_text_, QStringLiteral("QLabel { color: {{rect}}; }"));
  ebox->addWidget(error_text_);
  ebox->addStretch();
  QPushButton* drop = ui::kit::secondaryButton(QStringLiteral("버리기"), error_);
  drop->setObjectName(QStringLiteral("S2-08-drop"));
  drop->setToolTip(QStringLiteral("바꾼 내용을 버리고 닫기 — 한 번 더 묻습니다"));
  connect(drop, &QPushButton::clicked, this, &GridEditor::requestCancel);
  ebox->addWidget(drop);
  QPushButton* retry = ui::kit::primaryButton(QStringLiteral("다시 시도"), error_);
  retry->setObjectName(QStringLiteral("S2-08-retry"));
  connect(retry, &QPushButton::clicked, this, &GridEditor::startSave);
  ebox->addWidget(retry);
  root->addWidget(error_);

  // 서버 전환 중(화면 상태 '서버 전환 중' — 공통 규칙 "변경 잠김 · 전환 뒤 다시 보냄") — ⟳ 기호 + 글자.
  // 편집 컨트롤은 잠그고(작업본은 그대로), [적용] 한 내용은 전환이 끝나면 보낸다.
  switching_strip_ = strip(QStringLiteral("S2-08-switching"), this);
  auto* sbox = static_cast<QHBoxLayout*>(switching_strip_->layout());
  QLabel* sicon = stateIcon(switching_strip_, QStringLiteral("arrows-clockwise"), QStringLiteral("evt"));
  sicon->setObjectName(QStringLiteral("S2-08-switching-icon"));
  sbox->addWidget(sicon);
  switching_text_ = new QLabel(switching_strip_);
  switching_text_->setObjectName(QStringLiteral("S2-08-switching-text"));
  switching_text_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  ui::kit::setThemedStyle(switching_text_, QStringLiteral("QLabel { color: {{evt}}; }"));
  sbox->addWidget(switching_text_);
  sbox->addStretch();
  root->addWidget(switching_strip_);

  // 카메라 이름을 받지 못함(화면 상태 '오류' — 원인 + 다시 시도). 편집은 계속되고 칸에는 카메라 id 가 보인다.
  names_error_ = strip(QStringLiteral("S2-03-names-error"), this, "bb", "bl");
  auto* nbox = static_cast<QHBoxLayout*>(names_error_->layout());
  QLabel* nicon = stateIcon(names_error_, QStringLiteral("x-circle-fill"), QStringLiteral("rect"));
  nicon->setObjectName(QStringLiteral("S2-03-names-error-icon"));
  nbox->addWidget(nicon);
  names_error_text_ = new QLabel(names_error_);
  names_error_text_->setObjectName(QStringLiteral("S2-03-names-error-text"));
  names_error_text_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  ui::kit::setThemedStyle(names_error_text_, QStringLiteral("QLabel { color: {{rect}}; }"));
  nbox->addWidget(names_error_text_);
  nbox->addStretch();
  QPushButton* nretry = ui::kit::secondaryButton(QStringLiteral("다시 시도"), names_error_);
  nretry->setObjectName(QStringLiteral("S2-03-names-retry"));
  connect(nretry, &QPushButton::clicked, this, &GridEditor::fetchCameras);
  nbox->addWidget(nretry);
  root->addWidget(names_error_);

  auto* body = new QHBoxLayout;
  body->setContentsMargins(0, 0, 0, 0);
  body->setSpacing(0);
  body->addWidget(buildPresets());
  body->addWidget(buildCenter(), 1);
  body->addWidget(buildSide());
  root->addLayout(body, 1);

  save_timer_.setSingleShot(true);
  save_timer_.setInterval(kSaveTimeoutMs);
  connect(&save_timer_, &QTimer::timeout, this, [this] {
    if (ctx_.sync && !ctx_.sync->dirty())
      finish();
    else
      setSaveState(SaveState::Failed);
  });
  if (ctx_.sync) {
    connect(ctx_.sync, &layout::LayoutSync::saved, this, [this] {
      refreshVersion();
      if (save_state_ != SaveState::Idle && !ctx_.sync->dirty()) finish();
    });
    connect(ctx_.sync, &layout::LayoutSync::conflictMerged, this, [this] { conflict_ = true; });
    connect(ctx_.sync, &layout::LayoutSync::pendingChanged, this, &GridEditor::refreshVersion);
  }
  if (ctx_.session) {
    switching_ = ctx_.session->state() == net::SessionManager::State::Reconnecting;
    connect(ctx_.session, &net::SessionManager::stateChanged, this, [this](net::SessionManager::State s) {
      setServerSwitching(s == net::SessionManager::State::Reconnecting);
    });
  }
  if (ctx_.model) connect(ctx_.model, &layout::LayoutModel::tabsChanged, this, &GridEditor::refreshOrder);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, &GridEditor::restyleIcons);
  if (parent) parent->installEventFilter(this);

  canvas_->setCameraNames([this](const QString& id) { return cameraName(id); });
  restyleIcons();
  refresh();
  fetchCameras();
}

QString GridEditor::tabId() const { return qs(draft_.state().tab.id); }


QWidget* GridEditor::buildHeader() {
  auto* head = new QWidget(this);
  head->setObjectName(QStringLiteral("S2-08"));
  head->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(head, QStringLiteral("#S2-08 { background: {{tb}}; border-bottom: 1px solid {{ln}}; }"));
  auto* box = new QHBoxLayout(head);
  box->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  box->setSpacing(m::kSpaceMd + 2);

  auto* title = new QLabel(QStringLiteral("그리드 편집"), head);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  box->addWidget(title);
  // 탭 칩(캔버스 .chip) — 알약 모양: 높이 20 · 모서리 10 · 안쪽 0 9
  tab_chip_ = new QLabel(head);
  tab_chip_->setObjectName(QStringLiteral("S2-08-tab"));
  tab_chip_->setFont(ui::uiFont(m::kTextXs));
  tab_chip_->setFixedHeight(kChipH);
  tab_chip_->setAlignment(Qt::AlignCenter);
  ui::kit::setThemedStyle(tab_chip_, QStringLiteral("QLabel { color: {{tx2}}; border: 1px solid {{ln2}}; border-radius: %1px; "
                                                    "padding: 0 9px; }")
                                         .arg(kChipH / 2));
  box->addWidget(tab_chip_, 0, Qt::AlignVCenter);
  summary_ = mutedLabel({}, head);
  summary_->setObjectName(QStringLiteral("S2-08-summary"));
  QFont sf = summary_->font();
  ui::setTabularNumbers(sf);
  summary_->setFont(sf);
  box->addWidget(summary_);
  // 숨김 칩(캔버스 "⚠ 숨김 n대" — wb 바탕 · wl 테두리 · evt 글자). ⚠ 는 글리프 대신 속이 찬 warning-fill 기호(컬러 이모지로 바뀌지 않게).
  hidden_ = new QWidget(head);
  hidden_->setObjectName(QStringLiteral("S2-08-hidden"));
  hidden_->setAttribute(Qt::WA_StyledBackground);
  hidden_->setFixedHeight(kChipH);
  hidden_->setToolTip(QStringLiteral("칸이 모자라 탭에 숨겨 둔 카메라 — 빈 칸이 생기면 차례로 다시 들어간다"));
  ui::kit::setThemedStyle(hidden_, QStringLiteral("#S2-08-hidden { background: {{wb}}; border: 1px solid {{wl}}; border-radius: %1px; }"
                                                  " #S2-08-hidden QLabel { color: {{evt}}; background: transparent; }")
                                       .arg(kChipH / 2));
  auto* hbox = new QHBoxLayout(hidden_);
  hbox->setContentsMargins(9, 0, 9, 0);
  hbox->setSpacing(m::kSpaceXs);
  QLabel* hicon = stateIcon(hidden_, QStringLiteral("warning-fill"), QStringLiteral("evt"), m::kIconXs);
  hicon->setObjectName(QStringLiteral("S2-08-hidden-icon"));
  hbox->addWidget(hicon);
  hidden_text_ = new QLabel(hidden_);
  hidden_text_->setObjectName(QStringLiteral("S2-08-hidden-text"));
  hidden_text_->setFont(ui::uiFont(m::kTextXs));
  hbox->addWidget(hidden_text_);
  box->addWidget(hidden_, 0, Qt::AlignVCenter);
  box->addWidget(new ui::HelpButton(
      QStringLiteral("S2 그리드 편집 · S2-08 머리 · 저장"),
      QStringLiteral("프리셋을 고르거나 행 · 열을 바꾼 뒤, 칸을 골라 합칩니다. 적용하면 이 탭의 배치가 서버에 저장되어 다른 PC 에서도 "
                     "같게 열립니다."),
      QStringLiteral("카메라는 칸 순서대로 다시 채웁니다. 칸보다 카메라가 많으면 남는 카메라는 탭에 숨김으로 남고 숨김 n대로 "
                     "표시됩니다. 적용 = PUT /api/v1/me/layout (If-Match 버전). 다른 PC 에서 먼저 바꿨으면 탭 단위로 합치고 알림을 "
                     "띄웁니다. 저장 실패 시 편집 내용은 이 창에 남고 다시 시도 버튼이 나옵니다. Esc 는 열린 팝업을 먼저 닫고, "
                     "그다음 편집 취소입니다."),
      head));
  box->addStretch();
  dirty_ = mutedLabel({}, head);
  dirty_->setObjectName(QStringLiteral("S2-08-dirty"));
  box->addWidget(dirty_);
  undo_ = new QToolButton(head);
  undo_->setObjectName(QStringLiteral("S2-08-undo"));
  undo_->setAutoRaise(true);
  undo_->setFixedSize(m::kControl, m::kControl);
  undo_->setIconSize(QSize(m::kIcon, m::kIcon));
  undo_->setAccessibleName(QStringLiteral("되돌리기"));
  undo_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("되돌리기"), QKeySequence(QStringLiteral("Ctrl+Z"))));
  connect(undo_, &QToolButton::clicked, this, &GridEditor::undo);
  box->addWidget(undo_);
  cancel_ = ui::kit::secondaryButton(QStringLiteral("취소"), head);
  cancel_->setObjectName(QStringLiteral("S2-08-cancel"));
  cancel_->setToolTip(QStringLiteral("취소 (Esc)"));
  connect(cancel_, &QPushButton::clicked, this, &GridEditor::requestCancel);
  box->addWidget(cancel_);
  apply_ = ui::kit::primaryButton(QStringLiteral("적용"), head);
  apply_->setObjectName(QStringLiteral("S2-08-apply"));
  apply_->setToolTip(QStringLiteral("적용 (Ctrl+Enter)"));
  connect(apply_, &QPushButton::clicked, this, &GridEditor::apply);
  box->addWidget(apply_);
  return head;
}

QWidget* GridEditor::buildPresets() {
  auto* panel = new QWidget(this);
  panel->setObjectName(QStringLiteral("S2-01"));
  panel->setAttribute(Qt::WA_StyledBackground);
  panel->setFixedWidth(200);
  // 프리셋 버튼 높이 = 썸네일 22 + 위아래 6 + 테두리(캔버스 36). QSS min-height 는 내용 높이라 테두리 2 를 뺀다.
  ui::kit::setThemedStyle(panel, QStringLiteral("#S2-01 { background: {{pn}}; border-right: 1px solid {{ln}}; }"
                                                "#S2-01 QPushButton { text-align: left; padding: 0 8px; min-height: %1px; max-height: %1px; }"
                                                "#S2-01 QPushButton:checked { background: {{acb}}; border-color: {{ac}}; "
                                                "color: {{act}}; font-weight: 600; }")
                                     .arg(kThumbH + 2 * m::kSpaceSm));
  auto* box = new QVBoxLayout(panel);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(0);
  presets_panel_ = panel;
  box->addWidget(panelHead(QStringLiteral("S2-01-head"), QStringLiteral("프리셋"), false, panel, QStringLiteral("S2-01 프리셋"),
                           QStringLiteral("누르면 행 · 열과 병합이 그 모양으로 바뀝니다."),
                           QStringLiteral("9종: 1 · 2×2 · 3×3 · 4×4 · 5×5 · 1+5 · 1+7 · 1+12 · 2+8. 라이브 도구줄의 분할 버튼(Ctrl+1~8)은 "
                                          "이 중 자주 쓰는 것을 고른 목록입니다. 프리셋을 바꿔도 되돌리기로 돌아올 수 있습니다.")));
  auto* list = new QVBoxLayout;
  list->setContentsMargins(m::kSpaceMd + 2, m::kSpaceMd + 2, m::kSpaceMd + 2, m::kSpaceMd + 2);
  list->setSpacing(m::kSpaceSm);
  for (const EditorPreset& p : editorPresets()) {
    QPushButton* b = ui::kit::secondaryButton(p.label, panel);
    b->setObjectName(QStringLiteral("S2-01-") + p.id);
    b->setCheckable(true);
    b->setAccessibleName(QStringLiteral("프리셋 ") + p.label);
    b->setIconSize(QSize(kThumbW, kThumbH));
    b->setFixedHeight(kThumbH + 2 * m::kSpaceSm + 2);
    connect(b, &QPushButton::clicked, this, [this, id = p.id] { applyPreset(id); });
    list->addWidget(b);
    presets_[p.id] = b;
  }
  box->addLayout(list);
  box->addStretch();
  return panel;
}

QWidget* GridEditor::buildCenter() {
  auto* center = new QWidget(this);
  auto* box = new QVBoxLayout(center);
  box->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  box->setSpacing(m::kSpaceMd + 2);

  auto* row = new QHBoxLayout;
  row->setSpacing(m::kSpaceMd);
  auto* dims = new QWidget(center);
  dims_ = dims;
  dims->setObjectName(QStringLiteral("S2-02"));
  // − · + 는 28 정사각 — 보조 버튼의 좌우 12 안쪽 여백을 빼야 글자가 잘리지 않는다
  ui::kit::setThemedStyle(dims, QStringLiteral("#S2-02 QPushButton { padding: 0; }"));
  auto* dbox = new QHBoxLayout(dims);
  dbox->setContentsMargins(0, 0, 0, 0);
  dbox->setSpacing(m::kSpaceMd);
  const auto value = [dims] {
    auto* l = new QLabel(dims);
    l->setFixedWidth(18);
    l->setAlignment(Qt::AlignCenter);
    QFont f = ui::uiFont(m::kTextBody);
    ui::setTabularNumbers(f);
    l->setFont(f);
    return l;
  };
  dbox->addWidget(mutedLabel(QStringLiteral("행"), dims, m::kTextBody));
  rows_down_ = stepButton(QStringLiteral("−"), QStringLiteral("행 줄이기"), QStringLiteral("S2-02-rows-down"), dims);
  rows_ = value();
  rows_->setObjectName(QStringLiteral("S2-02-rows"));
  rows_up_ = stepButton(QStringLiteral("+"), QStringLiteral("행 늘리기"), QStringLiteral("S2-02-rows-up"), dims);
  dbox->addWidget(rows_down_);
  dbox->addWidget(rows_);
  dbox->addWidget(rows_up_);
  dbox->addSpacing(m::kSpaceSm);
  dbox->addWidget(mutedLabel(QStringLiteral("열"), dims, m::kTextBody));
  cols_down_ = stepButton(QStringLiteral("−"), QStringLiteral("열 줄이기"), QStringLiteral("S2-02-cols-down"), dims);
  cols_ = value();
  cols_->setObjectName(QStringLiteral("S2-02-cols"));
  cols_up_ = stepButton(QStringLiteral("+"), QStringLiteral("열 늘리기"), QStringLiteral("S2-02-cols-up"), dims);
  dbox->addWidget(cols_down_);
  dbox->addWidget(cols_);
  dbox->addWidget(cols_up_);
  connect(rows_down_, &QPushButton::clicked, this, [this] { resizeGrid(draft_.grid().rows - 1, draft_.grid().cols); });
  connect(rows_up_, &QPushButton::clicked, this, [this] { resizeGrid(draft_.grid().rows + 1, draft_.grid().cols); });
  connect(cols_down_, &QPushButton::clicked, this, [this] { resizeGrid(draft_.grid().rows, draft_.grid().cols - 1); });
  connect(cols_up_, &QPushButton::clicked, this, [this] { resizeGrid(draft_.grid().rows, draft_.grid().cols + 1); });
  dbox->addWidget(new ui::HelpButton(QStringLiteral("S2-02 행 · 열"), QStringLiteral("각각 1~8 칸입니다."),
                                     QStringLiteral("줄여서 범위 밖으로 나간 병합은 풀립니다. 실수했으면 되돌리기(Ctrl+Z)로 "
                                                    "돌아옵니다."),
                                     dims));
  row->addWidget(dims);

  auto* sep = new QWidget(center);
  sep->setFixedSize(1, 22);
  sep->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(sep, QStringLiteral("QWidget { background: {{ln2}}; }"));
  row->addSpacing(m::kSpaceXs);
  row->addWidget(sep);
  row->addSpacing(m::kSpaceXs);

  merge_ = ui::kit::secondaryButton(QStringLiteral("병합"), center);
  merge_->setObjectName(QStringLiteral("S2-03-merge"));
  merge_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("선택 병합"), QKeySequence(QStringLiteral("Ctrl+M"))));
  connect(merge_, &QPushButton::clicked, this, &GridEditor::mergeSelection);
  unmerge_ = ui::kit::secondaryButton(QStringLiteral("병합 해제"), center);
  unmerge_->setObjectName(QStringLiteral("S2-04"));
  unmerge_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("병합 해제"), QKeySequence(QStringLiteral("Ctrl+Shift+M"))));
  connect(unmerge_, &QPushButton::clicked, this, &GridEditor::unmergeSelection);
  clear_ = ui::kit::ghostButton(QStringLiteral("선택 해제"), center);
  clear_->setObjectName(QStringLiteral("S2-04-clear"));
  // 캔버스 clearSel 은 늘 누를 수 있다(고른 칸이 없으면 아무 일도 없음). 잠긴 동안만 끈다 — 앱 QSS 의 고스트 색(tx2)이
  // :disabled 글자색을 덮어 꺼진 것이 보이지 않으므로 이 버튼에서 비활성 글자(txd)를 다시 준다.
  ui::kit::setThemedStyle(clear_, QStringLiteral("QPushButton:disabled { color: {{txd}}; }"));
  row->addWidget(merge_);
  row->addWidget(unmerge_);
  row->addWidget(clear_);
  row->addWidget(new ui::HelpButton(
      QStringLiteral("S2-03 칸 선택 · 병합"), QStringLiteral("칸을 누르거나 끌어서 2칸 이상 고른 뒤 병합합니다."),
      QStringLiteral("고른 칸을 감싸는 가장 작은 직사각형으로 합치고, 그 안의 병합 칸은 흡수합니다. 합친 칸은 왼쪽 위 칸의 카메라를 "
                     "유지하고, 나머지 카메라는 빈 칸으로 옮깁니다. 빈 칸이 없으면 탭에 숨김으로 남기고 알림을 띄웁니다. 병합 해제(S2-04)는 "
                     "선택이 걸친 병합 칸을 풉니다. 단축키: 병합 Ctrl+M · 해제 Ctrl+Shift+M · 되돌리기 Ctrl+Z."),
      center));
  row->addStretch();
  sel_count_ = mutedLabel({}, center);
  sel_count_->setObjectName(QStringLiteral("S2-03-count"));
  row->addWidget(sel_count_);
  box->addLayout(row);

  canvas_ = new GridCanvas(center);
  box->addWidget(canvas_, 1);
  // 되돌리기 알림 — 캔버스처럼 그리드 아래 가운데(보일 때만 자리를 차지한다)
  toast_ = new UndoNote(center);
  box->addWidget(toast_, 0, Qt::AlignHCenter);
  connect(clear_, &QPushButton::clicked, canvas_, &GridCanvas::clearSelection);
  connect(canvas_, &GridCanvas::selectionChanged, this, &GridEditor::refreshSelection);
  return center;
}

QWidget* GridEditor::buildSide() {
  auto* side = new QWidget(this);
  side->setObjectName(QStringLiteral("S2-side"));
  side->setAttribute(Qt::WA_StyledBackground);
  side->setFixedWidth(300);
  ui::kit::setThemedStyle(side, QStringLiteral("#S2-side { background: {{pn}}; border-left: 1px solid {{ln}}; }"));
  auto* box = new QVBoxLayout(side);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(0);
  const auto section = [this, side, box](const QString& id, const QString& title, bool top_line, const QString& help_title,
                                         const QString& body, const QString& detail, QWidget* extra = nullptr) {
    box->addWidget(panelHead(id, title, top_line, side, help_title, body, detail, extra));
    auto* inner = new QVBoxLayout;
    inner->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
    inner->setSpacing(m::kSpaceMd);
    box->addLayout(inner);
    return inner;
  };

  QVBoxLayout* tab_box = section(QStringLiteral("S2-05"), QStringLiteral("탭"), false, QStringLiteral("S2-05 탭 설정"),
                                 QStringLiteral("탭 이름과, 이 탭이 순환에 들어가는지 · 얼마나 머무는지를 정합니다."),
                                 QStringLiteral("이름 바꾸기는 탭 바에서 F2 로도 됩니다. 순환에서 뺀 탭은 순서 목록에 점선으로 "
                                                "남습니다."));
  tab_box->addWidget(mutedLabel(QStringLiteral("이름"), side));
  name_ = new QLineEdit(side);
  name_->setObjectName(QStringLiteral("S2-05-name"));
  name_->setAccessibleName(QStringLiteral("탭 이름"));
  // 캔버스 .in — 앱 QSS 입력(bg · ln3 · 모서리 6 · 높이 28)에 글자 들여쓰기만 9. QLineEdit 은 글자 앞에 2px 를 더 두므로
  // 안쪽 여백은 7(포커스 2px 테두리면 6) — 머무는 시간 콤보(안쪽 9)와 글자 시작이 같다.
  ui::kit::setThemedStyle(name_, QStringLiteral("QLineEdit { padding: 0 7px; } QLineEdit:focus { padding: 0 6px; }"));
  connect(name_, &QLineEdit::editingFinished, this, [this] {
    if (draft_.setName(name_->text())) changed();
    else name_->setText(qs(draft_.state().tab.name));  // 빈 이름은 받지 않는다
  });
  tab_box->addWidget(name_);
  in_rotation_ = new QCheckBox(QStringLiteral("순환에 포함"), side);
  in_rotation_->setObjectName(QStringLiteral("S2-05-rotation"));
  connect(in_rotation_, &QCheckBox::toggled, this, [this](bool on) {
    if (draft_.setInRotation(on)) changed();
  });
  tab_box->addWidget(in_rotation_);
  tab_box->addWidget(mutedLabel(QStringLiteral("머무는 시간"), side));
  dwell_ = new DwellCombo(side);
  dwell_->setObjectName(QStringLiteral("S2-05-dwell"));
  dwell_->setAccessibleName(QStringLiteral("머무는 시간"));
  // 캔버스 .in(select) — 입력과 같은 모양: bg 바탕 · ln3 테두리 · 모서리 6 · 높이 28 · 안쪽 9. 앱 QSS 에 콤보 모양이 없어
  // Fusion 기본(흐려지는 바탕 · 토큰 아닌 테두리)으로 그려지던 것을 이 화면에서 칠한다. 펼친 목록은 pn 바탕 · sel 선택.
  dwell_->setFixedHeight(m::kControl);
  ui::kit::setThemedStyle(dwell_, QStringLiteral("QComboBox { background: {{bg}}; color: {{tx}}; border: 1px solid {{ln3}}; "
                                                 "border-radius: %1px; padding: 0 9px; }"
                                                 " QComboBox:focus { border: 2px solid {{ac}}; padding: 0 8px; }"
                                                 " QComboBox:disabled { background: {{rs}}; color: {{txd}}; }"
                                                 " QComboBox::drop-down { border: none; width: %2px; }"
                                                 " QComboBox::down-arrow { image: none; width: 0; height: 0; }"
                                                 " QComboBox QAbstractItemView { background: {{pn}}; color: {{tx}}; border: 1px solid {{ln3}};"
                                                 " selection-background-color: {{sel}}; selection-color: {{tx}}; outline: none; }")
                                      .arg(m::kRadiusMd)
                                      .arg(DwellCombo::kArrowBox));
  connect(dwell_, &QComboBox::activated, this, [this](int i) {
    if (draft_.setDwell(dwell_->itemData(i).toInt())) changed();
  });
  tab_box->addWidget(dwell_);

  QLabel* scope = mutedLabel(QStringLiteral("이 사용자 전체"), side);
  scope->setObjectName(QStringLiteral("S2-06-scope"));
  QVBoxLayout* rot_box = section(
      QStringLiteral("S2-06"), QStringLiteral("순환"), true, QStringLiteral("S2-06 순환 규칙"),
      QStringLiteral("순환은 탭을 정해진 시간마다 넘깁니다. 이벤트나 사람 입력이 있으면 멈춥니다."),
      QStringLiteral("이벤트가 오면 순환을 멈추고 그 탭 · 타일을 강조합니다. 처리하지 않은 심각 알람이 남아 있으면 30초가 지나도 다시 "
                     "돌지 않습니다(알람 탭이 가려지지 않게). 알람 화면 전환은 창 배치에서 지정한 알람 모니터에 임시로 띄우며, 그 "
                     "모니터의 순환 창보다 알람이 우선합니다. 처리 후 원래 창으로 돌아갑니다."),
      scope);
  rule_event_ = new QCheckBox(QStringLiteral("이벤트가 오면 멈춤"), side);
  rule_event_->setObjectName(QStringLiteral("S2-06-event"));
  rule_input_ = new QCheckBox(QStringLiteral("입력 30초 동안 멈춤"), side);
  rule_input_->setObjectName(QStringLiteral("S2-06-input"));
  rule_windows_ = new QCheckBox(QStringLiteral("분리 창도 각자 순환"), side);
  rule_windows_->setObjectName(QStringLiteral("S2-06-windows"));
  auto* rule_alarm = new QCheckBox(QStringLiteral("미처리 심각 알람 중엔 재개 안 함"), side);
  rule_alarm->setObjectName(QStringLiteral("S2-06-alarm"));
  rule_alarm->setChecked(true);
  rule_alarm->setEnabled(false);  // 늘 지키는 규칙 — 끌 수 없다
  for (QCheckBox* c : {rule_event_, rule_input_, rule_windows_}) {
    connect(c, &QCheckBox::toggled, this, [this] {
      if (draft_.setRotationRules(rule_event_->isChecked(), rule_input_->isChecked(), rule_windows_->isChecked())) changed();
    });
  }
  for (QCheckBox* c : {rule_event_, rule_input_, rule_windows_, rule_alarm}) rot_box->addWidget(c);

  QVBoxLayout* order_box =
      section(QStringLiteral("S2-07-head"), QStringLiteral("순서"), true, QStringLiteral("S2-07 순환 순서"),
              QStringLiteral("끌어서 순서를 바꿉니다."), QStringLiteral("점선 = 순환에서 뺀 탭. 오른쪽 숫자는 그 탭에 머무는 시간입니다."));
  order_ = new QListWidget(side);
  order_->setObjectName(QStringLiteral("S2-07"));
  order_->setAccessibleName(QStringLiteral("순환 순서"));
  order_->setItemDelegate(new OrderDelegate(order_));
  order_->setDragDropMode(QAbstractItemView::InternalMove);
  order_->setDefaultDropAction(Qt::MoveAction);
  order_->setSpacing(3);
  order_->setFrameShape(QFrame::NoFrame);
  ui::kit::setThemedStyle(order_, QStringLiteral("QListWidget { background: transparent; border: none; }"));
  connect(order_->model(), &QAbstractItemModel::rowsMoved, this,
          [this](const QModelIndex&, int start, int, const QModelIndex&, int row) {
            const QModelIndex moved = order_->model()->index(row > start ? row - 1 : row, 0);
            // 목록을 다시 만드는 것은 끌어 놓기 처리가 끝난 뒤로 미룬다
            if (draft_.moveTab(moved.data(IdRole).toString(), moved.row())) QTimer::singleShot(0, this, [this] { changed(); });
          });
  order_box->addWidget(order_, 1);
  box->setStretch(box->count() - 1, 1);

  // 맨 아래 "✓ 서버 버전 n · 시각 저장" — 상태 기호(저장됨 ✓ · 저장 대기 ⟳ · 저장 실패 ✕) + 글자
  auto* foot = new QWidget(side);
  foot->setObjectName(QStringLiteral("S2-08-foot"));
  foot->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(foot, QStringLiteral("#S2-08-foot { border-top: 1px solid {{ln}}; }"));
  auto* fbox = new QHBoxLayout(foot);
  fbox->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
  fbox->setSpacing(m::kSpaceSm);
  version_icon_ = stateIcon(foot, QStringLiteral("check"), QStringLiteral("okt"), m::kIconXs);  // 캔버스 가는 ✓
  version_icon_->setObjectName(QStringLiteral("S2-08-version-icon"));
  fbox->addWidget(version_icon_);
  version_ = new QLabel(foot);
  version_->setObjectName(QStringLiteral("S2-08-version"));
  version_->setFont(ui::uiFont(m::kTextXs));
  ui::kit::setThemedStyle(version_, QStringLiteral("QLabel { color: {{tx3}}; }"));
  fbox->addWidget(version_, 1);
  box->addWidget(foot);
  return side;
}

void GridEditor::restyleIcons() {
  const qreal dpr = devicePixelRatioF();
  for (auto& [id, b] : presets_)
    if (auto g = editorPresetGrid(id)) b->setIcon(QIcon(presetThumb(*g, token("tx2"), dpr)));
  undo_->setIcon(undoGlyph());
  for (const auto& [label, spec] : std::vector(strip_icons_)) setStateIcon(label, spec.section(QLatin1Char('|'), 0, 0), spec.section(QLatin1Char('|'), 1));
}

QKeySequence GridEditor::keyOf(const char* id, const char* fallback) const {
  const QKeySequence k = ctx_.actions ? ctx_.actions->key(QLatin1StringView(id)) : QKeySequence();
  return ctx_.actions && ctx_.actions->action(QLatin1StringView(id)) ? k : QKeySequence(QString::fromLatin1(fallback));
}

void GridEditor::open() {
  // 그리드 편집 범위(결정 G) — 열려 있는 동안 병합 · 해제 동작을 켜고 메뉴 · 팔레트에서 부르면 이 화면이 한다
  if (ctx_.actions && action_links_.isEmpty()) {
    scopes_before_ = ctx_.actions->activeScopes();
    QSet<actions::Scope> s = scopes_before_;
    s.insert(actions::Scope::GridEdit);
    ctx_.actions->setActiveScopes(s);
    if (QAction* a = ctx_.actions->action(QStringLiteral("grid.merge")))
      action_links_ << connect(a, &QAction::triggered, this, &GridEditor::mergeSelection);
    if (QAction* a = ctx_.actions->action(QStringLiteral("grid.unmerge")))
      action_links_ << connect(a, &QAction::triggered, this, &GridEditor::unmergeSelection);
  }
  fit();
  show();
  raise();
  setFocus();
  // AppBar 위치(crumb) "관제센터 A › 그리드 편집" — 열기 전 글은 닫을 때 되돌린다
  if (!crumb_before_ && ctx_.window && ctx_.window->appBar()) {
    auto* crumb = ctx_.window->appBar()->findChild<QLabel*>(QStringLiteral("appCrumb"));
    const QString before = crumb ? crumb->text() : QString();
    crumb_before_ = before;
    ctx_.window->appBar()->setCrumb(before.isEmpty() ? QStringLiteral("그리드 편집") : before + QStringLiteral(" › 그리드 편집"));
  }
}

void GridEditor::fit() {
  QWidget* host = parentWidget();
  if (!host) return;
  // AppBar(menuWidget)는 덮지 않는다 — 캔버스처럼 그 아래 전체
  int top = 0;
  if (auto* mw = qobject_cast<QMainWindow*>(host); mw && mw->menuWidget()) top = mw->menuWidget()->geometry().bottom() + 1;
  setGeometry(0, top, host->width(), host->height() - top);
}

bool GridEditor::eventFilter(QObject* watched, QEvent* event) {
  if (watched == parentWidget() && event->type() == QEvent::Resize) fit();
  return QWidget::eventFilter(watched, event);
}

bool GridEditor::event(QEvent* event) {
  // 주 창의 같은 키 동작(라이브 되돌리기 Ctrl+Z 등)보다 이 화면의 키가 먼저다
  if (event->type() == QEvent::ShortcutOverride) {
    auto* k = static_cast<QKeyEvent*>(event);
    const Qt::KeyboardModifiers mods = k->modifiers() & ~Qt::KeypadModifier;
    const QKeySequence pressed(QKeyCombination(mods, Qt::Key(k->key())));
    const bool ours = (k->key() == Qt::Key_Escape && mods == Qt::NoModifier) ||
                      (mods == Qt::ControlModifier && (k->key() == Qt::Key_Z || k->key() == Qt::Key_Return || k->key() == Qt::Key_Enter)) ||
                      pressed == keyOf("grid.merge", "Ctrl+M") || pressed == keyOf("grid.unmerge", "Ctrl+Shift+M");
    if (ours) {
      event->accept();
      return true;
    }
  }
  return QWidget::event(event);
}

void GridEditor::keyPressEvent(QKeyEvent* event) {
  const Qt::KeyboardModifiers mods = event->modifiers() & ~Qt::KeypadModifier;
  const int key = event->key();
  if (key == Qt::Key_Escape && mods == Qt::NoModifier) {
    if (confirm_->isVisible()) {
      confirm_->hide();
      setFocus();
    } else {
      requestCancel();
    }
  } else if (mods == Qt::ControlModifier && key == Qt::Key_Z) {
    undo();
  } else if (QKeySequence(QKeyCombination(mods, Qt::Key(key))) == keyOf("grid.merge", "Ctrl+M")) {
    mergeSelection();  // 사용자가 바꾼 키(단축키 화면)를 따른다
  } else if (QKeySequence(QKeyCombination(mods, Qt::Key(key))) == keyOf("grid.unmerge", "Ctrl+Shift+M")) {
    unmergeSelection();
  } else if (mods == Qt::ControlModifier && (key == Qt::Key_Return || key == Qt::Key_Enter)) {
    apply();
  } else {
    QWidget::keyPressEvent(event);
    return;
  }
  event->accept();
}

void GridEditor::changed(const QString& text) {
  confirm_->hide();
  if (!text.isEmpty()) canvas_->clearSelection();  // 캔버스 commit: sel = [] · confirm = false
  refresh();
  if (text.isEmpty()) return;
  // 되돌리기는 마지막 작업만 — 같은 자리의 글을 바꾸고 다시 10초(캔버스 toastSeq)
  QPointer<GridEditor> self(this);
  toast_->post(text, [self] {
    if (self) self->undo();
  });
}

UndoNote* GridEditor::lastToast() const { return toast_ && toast_->shown() ? toast_ : nullptr; }

void GridEditor::undo() {
  if (locked() || !draft_.undo()) return;
  toast_->close();
  canvas_->clearSelection();  // 캔버스 undo: sel = [] · toast = '' — confirm 은 건드리지 않는다
  // 취소 확인 줄이 떠 있으면 그대로 두고 건수만 줄인다. 되돌려 바꾼 게 없어지면 물을 것이 없으니 닫는다.
  if (draft_.changes() == 0) confirm_->hide();
  refresh();
}

void GridEditor::applyPreset(const QString& id) {
  if (locked()) return refresh();
  const QString text = draft_.applyPreset(id);
  // 같은 모양이면(캔버스 if (!active)) 아무것도 바뀌지 않는다 — 확인 줄도 그대로, checked 만 되돌린다
  if (text.isEmpty()) return refresh();
  changed(text);
}

void GridEditor::resizeGrid(int rows, int cols) {
  if (locked()) return;
  const QString text = draft_.resize(rows, cols);
  if (!text.isEmpty()) changed(text);  // 캔버스 resize: 같은 크기(1 · 8 끝)면 return
}

void GridEditor::mergeSelection() {
  if (locked()) return;
  const QString text = draft_.merge(canvas_->selectionBounds());
  if (!text.isEmpty()) changed(text);
}

void GridEditor::unmergeSelection() {
  if (locked()) return;
  const QString text = draft_.unmerge(canvas_->selection());
  if (!text.isEmpty()) changed(text);
}

void GridEditor::refresh() {
  const GridDraft::State& s = draft_.state();
  const layout::Grid& g = draft_.grid();
  if (!(canvas_->grid() == g)) canvas_->setGrid(g);
  const QString preset = editorPresetOf(g);
  for (auto& [id, b] : presets_) b->setChecked(id == preset);
  rows_->setText(QString::number(g.rows));
  cols_->setText(QString::number(g.cols));
  rows_down_->setEnabled(g.rows > 1);
  rows_up_->setEnabled(g.rows < kMaxEditDim);
  cols_down_->setEnabled(g.cols > 1);
  cols_up_->setEnabled(g.cols < kMaxEditDim);

  tab_chip_->setText(QStringLiteral("탭 · ") + qs(s.tab.name));
  summary_->setText(draft_.summary());
  hidden_text_->setText(QStringLiteral("숨김 %1대").arg(s.hidden.size()));
  hidden_->setAccessibleName(hidden_text_->text());
  hidden_->setVisible(!s.hidden.empty());
  const int n = draft_.changes();
  const bool saving = save_state_ == SaveState::Saving;
  dirty_->setText(saving && switching_ ? QStringLiteral("전환 뒤 보냄")
                  : saving             ? QStringLiteral("저장 중…")
                  : switching_         ? QStringLiteral("편집 잠김 · 바꾼 내용 %1건").arg(n)
                  : n > 0              ? QStringLiteral("바꾼 내용 %1건 · 적용 전").arg(n)
                                       : QStringLiteral("바뀐 내용 없음"));
  confirm_text_->setText(QStringLiteral("바꾼 내용 %1건을 버릴까요?").arg(n));
  // 저장 중 · 서버 전환 중에는 편집을 잠근다(작업본은 그대로). 전환 중에도 [적용](전환 뒤 보냄) · [취소] 는 된다.
  const bool edit = !locked();
  for (QWidget* w : std::initializer_list<QWidget*>{presets_panel_, dims_, canvas_, name_, in_rotation_, dwell_, rule_event_,
                                                    rule_input_, rule_windows_, order_})
    w->setEnabled(edit);
  undo_->setEnabled(n > 0 && edit);
  cancel_->setEnabled(!saving);
  apply_->setEnabled(!saving);
  error_text_->setText(QStringLiteral("저장 실패 · 바꾼 내용 %1건 유지 · 연결되면 다시 올립니다").arg(n));
  error_->setVisible(save_state_ == SaveState::Failed);
  switching_text_->setText(saving ? QStringLiteral("서버 전환 중 · 적용한 내용은 전환이 끝나면 보냅니다")
                                  : QStringLiteral("서버 전환 중 · 편집 잠김 · 전환이 끝나면 다시 고칠 수 있습니다"));
  switching_strip_->setVisible(switching_);
  if (!edit) toast_->close();  // 잠긴 동안 되돌리기 알림은 닫는다

  if (!name_->hasFocus()) name_->setText(qs(s.tab.name));
  QSignalBlocker b1(in_rotation_), b2(rule_event_), b3(rule_input_), b4(rule_windows_);
  in_rotation_->setChecked(s.tab.in_rotation);
  dwell_->clear();
  for (int d : kDwellChoices) dwell_->addItem(dwellText(d), d);
  if (dwell_->findData(s.tab.dwell_s) < 0) dwell_->addItem(dwellText(s.tab.dwell_s), s.tab.dwell_s);
  dwell_->setCurrentIndex(dwell_->findData(s.tab.dwell_s));
  rule_event_->setChecked(s.pause_on_event);
  rule_input_->setChecked(s.pause_on_input);
  rule_windows_->setChecked(s.rotate_windows);
  refreshOrder();
  refreshSelection();
  refreshVersion();
}

void GridEditor::refreshSelection() {
  const int n = canvas_->selectedCount();
  sel_count_->setText(QStringLiteral("선택 %1칸").arg(n));
  const bool can = !locked() && draft_.canMerge(canvas_->selectionBounds());
  merge_->setEnabled(can);
  // 병합할 수 있으면 이 줄의 주 동작이다
  merge_->setProperty("kind", can ? QStringLiteral("primary") : QString());
  ui::kit::repolish(merge_);
  unmerge_->setEnabled(!locked() && draft_.mergedTouched(canvas_->selection()) > 0);
  clear_->setEnabled(!locked());  // 캔버스 clearSel — 0칸이어도 누를 수 있다(no-op)
}

QString GridEditor::tabName(const std::string& id) const {
  if (id == draft_.state().tab.id) return qs(draft_.state().tab.name);
  const layout::Tab* t = ctx_.model ? ctx_.model->tab(qs(id)) : nullptr;
  return t ? qs(t->name) : qs(id);
}

int GridEditor::tabDwell(const std::string& id) const {
  if (id == draft_.state().tab.id) return draft_.state().tab.dwell_s;
  const layout::Tab* t = ctx_.model ? ctx_.model->tab(qs(id)) : nullptr;
  return t ? t->dwell_s : 15;
}

bool GridEditor::tabInRotation(const std::string& id) const {
  if (id == draft_.state().tab.id) return draft_.state().tab.in_rotation;
  const layout::Tab* t = ctx_.model ? ctx_.model->tab(qs(id)) : nullptr;
  return t && t->in_rotation;
}

void GridEditor::refreshOrder() {
  const int current = order_->currentRow();
  order_->clear();
  for (const std::string& id : draft_.state().order) {
    if (ctx_.model && !ctx_.model->tab(qs(id))) continue;  // 그 사이 지워진 탭
    const bool in = tabInRotation(id);
    auto* item = new QListWidgetItem(tabName(id), order_);
    item->setData(IdRole, qs(id));
    item->setData(DwellRole, in ? dwellText(tabDwell(id)) : QStringLiteral("제외"));
    item->setData(ExcludedRole, !in);
    item->setData(CurrentRole, id == draft_.state().tab.id);
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
  }
  if (current >= 0) order_->setCurrentRow(std::min(current, order_->count() - 1));
}

void GridEditor::refreshVersion() {
  const qint64 version = ctx_.model ? ctx_.model->layout().version : 0;
  // 캔버스 "✓ 서버 버전 7 · 14:31 저장" — 이 PC 가 올린 시각. 올린 적 없이 서버에서 받은 판이면 받은 시각.
  QString text = QStringLiteral("서버 버전 %1").arg(version);
  const bool pending = ctx_.sync && ctx_.sync->dirty();
  if (pending)
    text += QStringLiteral(" · 저장 대기");
  else if (stamp_ && stamp_->version == version && !stamp_->time.isEmpty())
    text += QStringLiteral(" · %1 %2").arg(stamp_->time, stamp_->saved ? QStringLiteral("저장") : QStringLiteral("받음"));
  version_->setText(text);
  if (save_state_ == SaveState::Failed)
    setStateIcon(version_icon_, QStringLiteral("x-circle-fill"), QStringLiteral("rect"));
  else if (pending)
    setStateIcon(version_icon_, QStringLiteral("arrows-clockwise"), QStringLiteral("tx3"));
  else
    setStateIcon(version_icon_, QStringLiteral("check"), QStringLiteral("okt"));
}

void GridEditor::requestCancel() {
  if (save_state_ == SaveState::Saving) return;
  if (draft_.changes() == 0) return close(false);
  refresh();
  confirm_->show();
}

void GridEditor::apply() {
  if (save_state_ == SaveState::Saving || !ctx_.model) return;
  if (draft_.changes() == 0 && save_state_ == SaveState::Idle) return close(false);
  if (!before_apply_) before_apply_ = ctx_.model->layout();
  ctx_.model->replace(draft_.applyTo(ctx_.model->layout()));
  if (!ctx_.sync) return finish();
  conflict_ = false;
  startSave();
}

void GridEditor::startSave() {
  setSaveState(SaveState::Saving);
  if (switching_) return;  // 전환이 끝나면 setServerSwitching(false) 가 보낸다
  ctx_.sync->flush();
  save_timer_.start();
}

void GridEditor::setServerSwitching(bool on) {
  if (switching_ == on) return;
  switching_ = on;
  if (save_state_ == SaveState::Saving) {
    if (on) {
      save_timer_.stop();  // 전환 동안은 실패로 치지 않는다
    } else if (ctx_.sync) {
      ctx_.sync->flush();
      save_timer_.start();
    }
  }
  refresh();
}

void GridEditor::setSaveState(SaveState s) {
  save_state_ = s;
  if (s != SaveState::Saving) save_timer_.stop();
  refresh();
}

void GridEditor::finish() {
  if (closing_) return;
  const qint64 version = ctx_.model ? ctx_.model->layout().version : 0;
  QWidget* host = parentWidget();
  const QString text = conflict_ ? QStringLiteral("다른 PC 에서 먼저 바꿔 탭 단위로 합쳤다 · 서버 버전 %1").arg(version)
                                 : QStringLiteral("그리드 편집 적용함 · 서버 버전 %1").arg(version);
  if (host) ui::kit::Toast::post(host, text);
  close(true);
}

void GridEditor::close(bool applied) {
  if (closing_) return;
  closing_ = true;
  for (const auto& c : std::exchange(action_links_, {})) disconnect(c);
  if (ctx_.actions) {
    QSet<actions::Scope> s = ctx_.actions->activeScopes();
    if (!scopes_before_.contains(actions::Scope::GridEdit)) s.remove(actions::Scope::GridEdit);
    ctx_.actions->setActiveScopes(s);
  }
  save_timer_.stop();
  toast_->close();
  if (crumb_before_ && ctx_.window && ctx_.window->appBar()) ctx_.window->appBar()->setCrumb(*crumb_before_);
  // 저장에 실패한 채 [버리기] — 적용 전 판으로 되돌린다(LayoutSync 는 되돌린 판을 올린다)
  if (!applied && before_apply_ && ctx_.model) ctx_.model->replace(*before_apply_);
  hide();
  emit closed(applied);
  deleteLater();
}

void GridEditor::fetchCameras() {
  if (!ctx_.rest) return;
  // 불러오는 중 — 칸의 이름 자리에 회색 자리 표시
  names_error_->hide();
  canvas_->setNamesPending(true);
  QPointer<GridEditor> self(this);
  ctx_.rest->get(QStringLiteral("/api/v1/cameras"), [self](net::ApiResult r) {
    if (!self) return;
    self->canvas_->setNamesPending(false);
    if (!r.ok || !r.body.is_array()) {
      // 오류 — 원인 + [다시 시도]. 칸에는 카메라 id 를 보이고 편집은 계속된다.
      QString cause = !r.ok ? r.error.message : QStringLiteral("목록 형식이 아님");
      if (cause.isEmpty()) cause = r.error.http_status == 0 ? QStringLiteral("서버에 연결하지 못함") : QStringLiteral("HTTP %1").arg(r.error.http_status);
      self->names_error_text_->setText(QStringLiteral("카메라 이름을 받지 못함 · %1 · 칸에는 카메라 id 를 보입니다").arg(cause));
      self->names_error_->show();
      return;
    }
    for (const json& c : r.body) {
      if (!c.is_object() || !c.contains("id") || !c["id"].is_string()) continue;
      if (c.contains("name") && c["name"].is_string())
        self->names_[qs(c["id"].get<std::string>())] = qs(c["name"].get<std::string>());
    }
    self->canvas_->setCameraNames([s = self.data()](const QString& id) { return s->cameraName(id); });
  });
}

QString GridEditor::cameraName(const QString& id) const {
  auto it = names_.find(id);
  return it != names_.end() && !it->second.isEmpty() ? it->second : id;
}

}  // namespace nvr::client::screens::grid_editor
