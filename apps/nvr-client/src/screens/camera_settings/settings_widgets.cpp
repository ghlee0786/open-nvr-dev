#include "screens/camera_settings/settings_widgets.h"

#include <iterator>

#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPushButton>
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
             " QPushButton[link=\"true\"]:hover { text-decoration: underline; }")
             .arg(m::kBadge / 2);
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
  }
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
  row->addStretch(1);
  // ? 는 늘 줄 오른쪽 끝 — 더하는 버튼은 늘림과 ? 사이에 들어간다
  row->addWidget(new ui::HelpButton(help_title, help_body, help_detail, card));
  card->box()->addLayout(row);
  return row;
}

}  // namespace nvr::client::screens::camera_settings
