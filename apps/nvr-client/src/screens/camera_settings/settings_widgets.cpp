#include "screens/camera_settings/settings_widgets.h"

#include <algorithm>
#include <iterator>

#include <QAbstractItemView>
#include <QButtonGroup>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>

#include "ui/help_button.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::camera_settings {

namespace m = ui::metrics;

QString settingsStyle() {
  return health::healthStyle() +
         QStringLiteral(
             " QLabel[chip=\"true\"] { border: 1px solid {{ln2}}; border-radius: %1px; padding: 1px 9px; color: {{tx2}}; }"
             " QLabel[chip=\"true\"][tone=\"ok\"] { color: {{okt}}; border-color: {{ok}}; background: {{okb}}; }"
             " QLabel[chip=\"true\"][tone=\"warn\"] { color: {{evt}}; border-color: {{wl}}; background: {{wb}}; }"
             " QLabel[chip=\"true\"][tone=\"bad\"] { color: {{rect}}; border-color: {{bl}}; background: {{bb}}; }"
             " QLabel[chip=\"true\"][tone=\"muted\"] { color: {{tx3}}; }"
             " QLabel[lb=\"true\"] { color: {{tx2}}; }"
             " QLabel[changed=\"true\"] { color: {{evt}}; }"
             " QFrame[strip=\"bad\"] { background: {{bb}}; border: none; border-bottom: 1px solid {{bl}}; }"
             " QFrame[strip=\"warn\"] { background: {{wb}}; border: none; border-bottom: 1px solid {{wl}}; }"
             " QFrame[strip] QLabel { background: transparent; }"
             " QToolButton[chip=\"true\"] { border: 1px solid {{ln2}}; border-radius: %1px; padding: 1px 9px; color: {{tx2}};"
             "   background: transparent; min-height: 18px; }"
             " QToolButton[chip=\"true\"]:checked { background: {{acb}}; border-color: {{ac}}; color: {{act}}; font-weight: 600; }"
             " QToolButton[chip=\"true\"]:disabled { color: {{tx4}}; }"
             " QFrame[cameraNav=\"true\"] { background: {{pn}}; border: none; border-right: 1px solid {{ln}}; }"
             " QFrame[cameraNav=\"true\"] QLabel { background: transparent; }"
             " QPushButton[nav=\"true\"] { text-align: left; border: none; border-left: 3px solid transparent; border-radius: 0;"
             "   padding: 0 14px 0 11px; background: transparent; color: {{tx2}}; font-weight: 400; min-height: 32px;"
             "   max-height: 32px; }"
             " QPushButton[nav=\"true\"]:hover { background: {{rs}}; }"
             " QPushButton[nav=\"true\"][current=\"true\"] { border-left-color: {{ac}}; background: {{sel}}; color: {{tx}};"
             "   font-weight: 600; }"
             " QPushButton[nav=\"true\"]:disabled { color: {{tx4}}; }"
             " QPushButton[link=\"true\"] { border: none; background: transparent; padding: 0; min-height: 0; text-align: left;"
             "   color: {{ac}}; }"
             " QPushButton[link=\"true\"][tone=\"warn\"] { color: {{evt}}; }"
             " QPushButton[link=\"true\"]:hover { text-decoration: underline; }"
             " QPushButton[link=\"true\"]:disabled { color: {{tx4}}; }"
             " QLabel[chip=\"true\"][glyph=\"true\"] { padding-left: %2px; }"
             // 세그먼트(와이어프레임 .seg): bg 바탕 · ln2 테두리 · 2px 안쪽, 고른 것 = acb · act · 600
             " QFrame[seg=\"true\"] { background: {{bg}}; border: 1px solid {{ln2}}; border-radius: %3px; }"
             " QFrame[seg=\"true\"] QToolButton { border: none; border-radius: %4px; padding: 0 12px; background: transparent;"
             "   color: {{tx3}}; }"
             " QFrame[seg=\"true\"] QToolButton:hover:!checked { color: {{tx}}; }"
             " QFrame[seg=\"true\"] QToolButton:checked { background: {{acb}}; color: {{act}}; font-weight: 600; }"
             " QFrame[seg=\"true\"] QToolButton:disabled { color: {{tx4}}; }"
             " QFrame#divider { border: none; background: {{ln}}; min-height: 1px; max-height: 1px; }"
             // 경로의 카메라 칸 — 와이어프레임은 굵은 글자(<b>). 테두리 · 화살표 없이 글자처럼 보이고 누르면 목록이 열린다.
             " QComboBox[flat=\"true\"] { border: none; background: transparent; padding: 0 2px; color: {{tx}}; font-weight: 600;"
             "   min-height: 0; }"
             " QComboBox[flat=\"true\"][muted=\"true\"] { color: {{tx3}}; font-weight: 400; }"
             " QComboBox[flat=\"true\"]:hover { color: {{ac}}; }"
             " QComboBox[flat=\"true\"]:disabled { color: {{tx}}; }"
             " QComboBox[flat=\"true\"][muted=\"true\"]:disabled { color: {{tx3}}; }"
             " QComboBox[flat=\"true\"]::drop-down { width: 0; border: none; }"
             " QComboBox[flat=\"true\"]::down-arrow { image: none; width: 0; height: 0; }"
             // 각도 칸(팬 · 틸트) — 와이어프레임은 화살표 없는 글자 칸 64px, ° 는 칸 밖
             " QSpinBox[degree=\"true\"] { min-width: 0; }")
             .arg(m::kBadge / 2)
             .arg(9 + m::kIconXs + m::kSpaceXs)
             .arg(m::kRadiusMd + 1)
             .arg(m::kRadiusMd - 1);
}

QFrame* segFrame(QButtonGroup* group, QWidget* parent, const QString& accessible_name) {
  auto* box = new QFrame(parent);
  box->setProperty("seg", true);
  box->setAttribute(Qt::WA_StyledBackground);
  box->setAccessibleName(accessible_name);
  auto* row = new QHBoxLayout(box);
  row->setContentsMargins(m::kSpace2xs, m::kSpace2xs, m::kSpace2xs, m::kSpace2xs);
  row->setSpacing(m::kSpace2xs);
  for (QAbstractButton* b : group->buttons()) {
    b->setParent(box);
    b->setFixedHeight(m::kControlSmall);
    row->addWidget(b);
  }
  box->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  return box;
}

void fitFlatCombo(QComboBox* combo) {
  combo->ensurePolished();
  const QFontMetrics fm = combo->fontMetrics();
  // QSS: padding 0 2px · 테두리 · 화살표 없음 — 글자 폭 + 좌우 여백
  combo->setFixedWidth(std::max(24, fm.horizontalAdvance(combo->currentText()) + 8));
  int widest = 0;
  for (int i = 0; i < combo->count(); ++i) widest = std::max(widest, fm.horizontalAdvance(combo->itemText(i)));
  combo->view()->setMinimumWidth(widest + 32);
}

// ---------------------------------------------------------------- 아이콘 칩 · 각도 칸

namespace {
class GlyphChip : public QLabel {
 public:
  GlyphChip(Glyph g, QWidget* parent) : QLabel(parent), glyph_(g) {}

 protected:
  void paintEvent(QPaintEvent* e) override {
    QLabel::paintEvent(e);
    // 글자색(칩 색조)과 같은 색으로 왼쪽에 아이콘 — glyph=false 이면 글자만(왼쪽 여백도 QSS 가 되돌린다)
    if (!property("glyph").toBool()) return;
    const QColor c = palette().color(foregroundRole());
    QPainter p(this);
    const int y = (height() - m::kIconXs) / 2;
    glyphIcon(glyph_, c, m::kIconXs).paint(&p, QRect(9, y, m::kIconXs, m::kIconXs));
  }

 private:
  Glyph glyph_;
};

class DegreeBox : public QSpinBox {
 public:
  using QSpinBox::QSpinBox;

 protected:
  // 양수는 + 를 붙인다(와이어프레임 "+75")
  QString textFromValue(int v) const override { return v > 0 ? QStringLiteral("+%1").arg(v) : QString::number(v); }
  int valueFromText(const QString& text) const override {
    QString t = text.trimmed();
    if (t.startsWith(QLatin1Char('+'))) t.remove(0, 1);
    return t.toInt();
  }
  QValidator::State validate(QString& text, int&) const override {
    static const QRegularExpression re(QStringLiteral("^[+-]?\\d{0,3}$"));
    return re.match(text.trimmed()).hasMatch() ? QValidator::Acceptable : QValidator::Invalid;
  }
};
}  // namespace

QLabel* glyphChipLabel(const QString& object_name, Glyph g, QWidget* parent) {
  auto* l = new GlyphChip(g, parent);
  l->setObjectName(object_name);
  l->setProperty("chip", true);
  l->setProperty("glyph", true);
  l->setFont(ui::uiFont(m::kTextSm, QFont::Medium));
  l->setFixedHeight(m::kBadge);
  return l;
}

QSpinBox* degreeBox(const QString& object_name, int limit, QWidget* parent) {
  auto* s = new DegreeBox(parent);
  s->setObjectName(object_name);
  s->setProperty("degree", true);
  s->setRange(-limit, limit);
  s->setButtonSymbols(QAbstractSpinBox::NoButtons);
  s->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
  QFont f = ui::uiFont(m::kTextBody);
  ui::setTabularNumbers(f);
  s->setFont(f);
  s->setFixedWidth(64);
  return s;
}

// ---------------------------------------------------------------- 스위치

SwitchButton::SwitchButton(const QString& object_name, const QString& accessible_name, QWidget* parent)
    : QAbstractButton(parent) {
  setObjectName(object_name);
  setAccessibleName(accessible_name);
  setToolTip(accessible_name);
  setCheckable(true);
  setCursor(Qt::PointingHandCursor);
  setFocusPolicy(Qt::StrongFocus);
  setFixedSize(sizeHint());
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] { update(); });
}

void SwitchButton::paintEvent(QPaintEvent*) {
  const auto& tm = ui::ThemeManager::instance();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  if (!isEnabled()) p.setOpacity(0.45);
  const bool on = isChecked();
  const QRectF track = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  p.setPen(QPen(tm.color(on ? u"ac" : u"ln3"), 1));
  p.setBrush(tm.color(on ? u"ac" : u"rs"));
  p.drawRoundedRect(track, track.height() / 2, track.height() / 2);
  p.setPen(Qt::NoPen);
  p.setBrush(tm.color(on ? u"inv" : u"tx3"));
  p.drawEllipse(QRectF(on ? 16 : 2, 3, 14, 14));
  if (hasFocus()) {
    p.setOpacity(1);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(tm.color(u"ac"), 1));
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
  }
}

// ---------------------------------------------------------------- 아이콘 · 칩

QIcon glyphIcon(Glyph g, const QColor& color, int px) {
  QIcon icon;
  for (qreal dpr : {1.0, 2.0}) {
    QPixmap pm(QSize(px, px) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(px / 24.0, px / 24.0);
    p.setPen(QPen(color, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    QPainterPath path;
    switch (g) {
      case Glyph::Trash:  // M4 7h16 M9 7V4h6v3 M6 7l1 13h10l1-13
        path.moveTo(4, 7), path.lineTo(20, 7);
        path.moveTo(9, 7), path.lineTo(9, 4), path.lineTo(15, 4), path.lineTo(15, 7);
        path.moveTo(6, 7), path.lineTo(7, 20), path.lineTo(17, 20), path.lineTo(18, 7);
        break;
      case Glyph::Lock:  // rect 5,11 14×10 · M8 11V7a4 4 0 0 1 8 0v4
        path.addRoundedRect(QRectF(5, 11, 14, 10), 2, 2);
        path.moveTo(8, 11), path.lineTo(8, 7);
        path.arcTo(QRectF(8, 3, 8, 8), 180, -180);
        path.lineTo(16, 11);
        break;
      case Glyph::Swap:  // M4 7h13l-3-3 M20 17H7l3 3
        path.moveTo(4, 7), path.lineTo(17, 7), path.lineTo(14, 4);
        path.moveTo(20, 17), path.lineTo(7, 17), path.lineTo(10, 20);
        break;
    }
    p.drawPath(path);
    p.end();
    icon.addPixmap(pm);
  }
  return icon;
}

QToolButton* chipButton(const QString& text, const QString& object_name, QWidget* parent) {
  auto* b = new QToolButton(parent);
  b->setObjectName(object_name);
  b->setText(text);
  b->setProperty("chip", true);
  b->setCheckable(true);
  b->setFont(ui::uiFont(m::kTextSm));
  b->setCursor(Qt::PointingHandCursor);
  b->setFixedHeight(m::kBadge);  // 와이어프레임 .chip 높이(글자 칩과 같음) — 공용 단추 높이로 커지지 않게
  return b;
}

// ---------------------------------------------------------------- 설정 메뉴

namespace {
struct NavDef {
  const char* id;
  const char* label;
};
const NavDef kNav[] = {{"general", "일반 · 장치"}, {"stream", "스트림 · 녹화"}, {"event", "이벤트"},     {"privacy", "PTZ · 마스킹"},
                       {"video", "영상"},          {"sec", "보안 · 계정"},     {"diag", "진단"},         {"storage", "저장소 · 키"},
                       {"cluster", "이중화"},      {"roles", "역할 · 권한"},   {"shortcuts", "단축키"}};
constexpr int kNavCamera = 7;
}  // namespace

const QStringList& CameraNav::cameraIds() {
  static const QStringList ids = [] {
    QStringList out;
    for (int i = 0; i < kNavCamera; ++i) out << QString::fromLatin1(kNav[i].id);
    return out;
  }();
  return ids;
}

const QStringList& CameraNav::systemIds() {
  static const QStringList ids = [] {
    QStringList out;
    for (int i = kNavCamera; i < int(std::size(kNav)); ++i) out << QString::fromLatin1(kNav[i].id);
    return out;
  }();
  return ids;
}

CameraNav::CameraNav(const QString& prefix, QWidget* parent) : QFrame(parent), prefix_(prefix) {
  setObjectName(prefix + QStringLiteral("-nav"));
  setProperty("cameraNav", true);
  setAttribute(Qt::WA_StyledBackground);
  setAccessibleName(QStringLiteral("설정 메뉴"));
  setFixedWidth(200);
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, m::kSpaceMd, 0, m::kSpaceMd);
  col->setSpacing(0);
  auto group = [&](const QString& text, bool help, int top) {
    auto* row = new QHBoxLayout;
    row->setContentsMargins(14, top, 14, m::kSpaceSm);
    row->setSpacing(m::kSpaceSm);
    auto* l = new QLabel(text, this);
    l->setFont(ui::uiFont(m::kTextSm));
    l->setProperty("muted", true);
    row->addWidget(l, 1);
    if (help)
      row->addWidget(new ui::HelpButton(
          QStringLiteral("S10-01 설정 탐색"), QStringLiteral("카메라 한 대의 설정 묶음입니다. 장치 교체는 일반에 있습니다."),
          QStringLiteral("보안 · 계정에 RTSP Basic 허용(기본 끔)이 있습니다. 카메라는 위 경로의 카메라 칸에서 고릅니다. 바꾼 것이 있으면 "
                         "저장하거나 되돌린 뒤 다른 카메라를 고를 수 있습니다."),
          this));
    col->addLayout(row);
  };
  for (int i = 0; i < int(std::size(kNav)); ++i) {
    if (i == 0) group(QStringLiteral("카메라"), true, m::kSpaceXs);
    if (i == kNavCamera) group(QStringLiteral("시스템"), false, m::kSpaceLg + 2);
    const QString id = QString::fromLatin1(kNav[i].id);
    auto* b = new QPushButton(QString::fromUtf8(kNav[i].label), this);
    b->setObjectName(prefix_ + QStringLiteral("-nav-") + id);
    b->setProperty("nav", true);
    b->setProperty("current", false);
    b->setFont(ui::uiFont(m::kTextBody));
    b->setFixedHeight(32);
    b->setCursor(Qt::PointingHandCursor);
    b->setAccessibleName(b->text());
    connect(b, &QPushButton::clicked, this, [this, id] { emit picked(id); });
    col->addWidget(b);
  }
  col->addStretch(1);
}

std::pair<QString, QVariantMap> CameraNav::link(const QString& id, const QString& camera) {
  if (id == QLatin1String("diag")) return {QStringLiteral("camera.diagnose"), {{QStringLiteral("camera"), camera}}};
  static const std::pair<const char*, const char*> pages[] = {
      {"event", "event_rules"}, {"storage", "storage"}, {"cluster", "cluster"}, {"roles", "roles"}, {"shortcuts", "shortcuts"}};
  for (const auto& [nav, page] : pages)
    if (id == QLatin1String(nav)) return {QStringLiteral("settings.open"), {{QStringLiteral("page"), QString::fromLatin1(page)}}};
  return {};
}

QString CameraNav::unavailableTip(const QString& intent, const QVariantMap& args) {
  const QString page = args.value(QStringLiteral("page")).toString();
  return page.isEmpty() ? QStringLiteral("화면 준비 중 — '%1' 화면이 아직 없습니다").arg(intent)
                        : QStringLiteral("화면 준비 중 — 설정 페이지 '%1' 이 아직 없습니다").arg(page);
}

void CameraNav::refreshLinks(const LinkCheck& can_open) {
  for (const QString& id : cameraIds() + systemIds()) {
    const auto [intent, args] = link(id, {});
    if (intent.isEmpty()) continue;
    setLinkAvailable(id, !can_open || can_open(intent, args), unavailableTip(intent, args));
  }
}

QAbstractButton* CameraNav::item(const QString& id) const {
  return findChild<QAbstractButton*>(prefix_ + QStringLiteral("-nav-") + id);
}

void CameraNav::setCurrent(const QString& id) {
  current_ = id;
  for (const NavDef& d : kNav) {
    QAbstractButton* b = item(QString::fromLatin1(d.id));
    const bool on = id == QLatin1String(d.id);
    if (b->property("current").toBool() == on) continue;
    b->setProperty("current", on);
    b->setAccessibleDescription(on ? QStringLiteral("현재 페이지") : QString());
    b->style()->unpolish(b);
    b->style()->polish(b);
  }
}

void CameraNav::setPending(const QString& id, const QString& tooltip) {
  if (QAbstractButton* b = item(id)) {
    b->setEnabled(false);
    b->setToolTip(tooltip);
    b->setProperty("pending", true);
  }
}

void CameraNav::setLinkAvailable(const QString& id, bool available, const QString& tooltip) {
  QAbstractButton* b = item(id);
  if (!b || b->property("pending").toBool()) return;
  b->setEnabled(available);
  b->setToolTip(available ? QString() : tooltip);
}

QLabel* chipLabel(const QString& object_name, QWidget* parent) {
  auto* l = new QLabel(parent);
  l->setObjectName(object_name);
  l->setProperty("chip", true);
  l->setFont(ui::uiFont(m::kTextSm, QFont::Medium));
  l->setFixedHeight(m::kBadge);
  return l;
}

void setChip(QLabel* chip, const QString& text, Tone tone) {
  chip->setText(text);
  health::setTone(chip, tone);
}

QLabel* fieldLabel(const QString& text, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setProperty("lb", true);
  return l;
}

QLabel* changedLabel(const QString& object_name, QWidget* parent) {
  auto* l = new QLabel(QStringLiteral("● 변경됨"), parent);
  l->setObjectName(object_name);
  l->setProperty("changed", true);
  l->setFont(ui::uiFont(m::kTextSm, QFont::Medium));
  l->hide();
  return l;
}

QHBoxLayout* cardHead(Card* card, const QString& title, QLabel* changed, const QString& help_title,
                      const QString& help_body, const QString& help_detail) {
  auto* row = new QHBoxLayout;
  row->setSpacing(m::kSpaceMd);
  auto* t = new QLabel(title, card);
  t->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  row->addWidget(t);
  if (changed) row->addWidget(changed);
  // ? 는 와이어프레임처럼 제목(· ● 변경됨) 바로 뒤 — 더하는 것은 ? 뒤(index 3 = 늘림 앞) 또는 줄 끝에 붙인다
  row->addWidget(new ui::HelpButton(help_title, help_body, help_detail, card));
  row->addStretch(1);
  card->box()->addLayout(row);
  return row;
}

}  // namespace nvr::client::screens::camera_settings
