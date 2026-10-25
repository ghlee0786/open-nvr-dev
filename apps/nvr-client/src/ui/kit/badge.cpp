#include "ui/kit/badge.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>

#include "ui/icons.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::ui::kit {

namespace {

struct Look {
  const char* fill;    // 아이콘 색(면)
  const char* text;    // 글자 색
  const char* back;    // 바탕
  const char* border;  // 테두리
};

// 디자인 시스템 '의미 색 · 모양 짝' 표 그대로. 녹화 중의 글자는 tx(점만 빨강)다.
Look lookOf(BadgeKind k) {
  switch (k) {
    case BadgeKind::Recording: return {"rec", "tx", "bb", "bl"};
    case BadgeKind::NotRecording: return {"tx3", "tx3", "rs", "ln2"};
    case BadgeKind::Event:
    case BadgeKind::Warning:
    case BadgeKind::Switching: return {"ev", "evt", "wb", "wl"};
    case BadgeKind::Error:
    case BadgeKind::Gap: return {"rec", "rect", "bb", "bl"};
    case BadgeKind::Critical: return {"rec", "rect", "bb", "rec"};
    case BadgeKind::Ok: return {"ok", "okt", "okb", "okb"};
    case BadgeKind::Info: return {"tx2", "tx2", "rs", "ln2"};
    case BadgeKind::Selected: return {"ac", "act", "acb", "ac"};
    case BadgeKind::Bookmark: return {"pu", "pu", "rs", "ln2"};
  }
  return {"tx2", "tx2", "rs", "ln2"};
}

}  // namespace

QString badgeIcon(BadgeKind kind) {
  switch (kind) {
    case BadgeKind::Recording: return QStringLiteral("record-fill");
    case BadgeKind::NotRecording: return QStringLiteral("circle");
    case BadgeKind::Event: return QStringLiteral("flag-fill");
    case BadgeKind::Warning: return QStringLiteral("triangle-fill");
    case BadgeKind::Error: return QStringLiteral("x-circle-fill");
    case BadgeKind::Gap: return QStringLiteral("warning");
    case BadgeKind::Critical: return QStringLiteral("diamond-fill");
    case BadgeKind::Ok: return QStringLiteral("check-circle-fill");
    case BadgeKind::Info: return QStringLiteral("info");
    case BadgeKind::Switching: return QStringLiteral("arrows-clockwise");
    case BadgeKind::Selected: return {};
    case BadgeKind::Bookmark: return QStringLiteral("bookmark-simple-fill");
  }
  return {};
}

Badge::Badge(BadgeKind kind, const QString& text, QWidget* parent)
    : QWidget(parent), kind_(kind), icon_(new QLabel(this)), text_(new QLabel(text, this)) {
  setObjectName(QStringLiteral("badge"));
  setAttribute(Qt::WA_StyledBackground);
  setFixedHeight(metrics::kBadge);
  auto* box = new QHBoxLayout(this);
  box->setContentsMargins(metrics::kBadgePadX, 0, metrics::kBadgePadX, 0);
  box->setSpacing(metrics::kSpaceXs);
  icon_->setFixedSize(metrics::kIconXs, metrics::kIconXs);
  text_->setFont(uiFont(metrics::kTextSm, QFont::Medium));
  box->addWidget(icon_);
  box->addWidget(text_);
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &Badge::restyle);
  restyle();
}

void Badge::setKind(BadgeKind kind) {
  kind_ = kind;
  restyle();
}

void Badge::setText(const QString& text) {
  text_->setText(text);
  setAccessibleName(text);
}

QString Badge::text() const { return text_->text(); }

bool Badge::event(QEvent* e) {
  if (e->type() == QEvent::DevicePixelRatioChange) restyle();
  return QWidget::event(e);
}

void Badge::restyle() {
  const auto& tm = ThemeManager::instance();
  const Look l = lookOf(kind_);
  auto c = [&](const char* token) { return tm.color(QString::fromLatin1(token)).name(); };
  setStyleSheet(QStringLiteral("#badge { background: %1; border: 1px solid %2; border-radius: %3px; } QLabel { color: %4; background: transparent; }")
                    .arg(c(l.back), c(l.border))
                    .arg(metrics::kRadiusMd)
                    .arg(c(l.text)));
  const QString name = badgeIcon(kind_);
  const QPixmap pm = name.isEmpty() ? QPixmap()
                                    : iconPixmap(name, metrics::kIconXs, tm.color(QString::fromLatin1(l.fill)),
                                                 devicePixelRatioF());
  icon_->setPixmap(pm);
  icon_->setVisible(!pm.isNull());  // 아직 리소스에 없는 아이콘이면 글자만
  setAccessibleName(text_->text());
}

}  // namespace nvr::client::ui::kit
