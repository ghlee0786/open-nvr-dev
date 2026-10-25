#include "screens/live/failover_banner.h"

#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QToolButton>

#include "ui/help_button.h"
#include "ui/icons.h"
#include "ui/kit/buttons.h"
#include "ui/kit/format_time.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::live {

namespace m = ui::metrics;

namespace {
qint64 nowUs() { return QDateTime::currentMSecsSinceEpoch() * 1000; }
}  // namespace

FailoverBanner::FailoverBanner(QWidget* parent)
    : QWidget(parent), icon_(new QLabel(this)), text_(new QLabel(this)), elapsed_(new QLabel(this)),
      note_(new QLabel(QStringLiteral("영상 정지 · 조작 보류"), this)),
      gap_(ui::kit::ghostButton(QStringLiteral("공백 구간 보기"), this)), close_(new QToolButton(this)) {
  setObjectName(QStringLiteral("S1-17"));
  setAttribute(Qt::WA_StyledBackground);
  auto* box = new QHBoxLayout(this);
  box->setContentsMargins(m::kSpaceLg, 7, m::kSpaceLg, 7);
  box->setSpacing(10);
  text_->setObjectName(QStringLiteral("S1-17-text"));
  text_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  elapsed_->setObjectName(QStringLiteral("S1-17-elapsed"));
  QFont mono = ui::uiFont(m::kTextBody);
  ui::setTabularNumbers(mono);
  elapsed_->setFont(mono);
  note_->setObjectName(QStringLiteral("S1-17-note"));
  note_->setFont(ui::uiFont(m::kTextSm));
  gap_->setObjectName(QStringLiteral("S1-17-gap"));
  close_->setObjectName(QStringLiteral("S1-17-close"));
  close_->setText(QStringLiteral("✕"));
  close_->setAutoRaise(true);
  close_->setFixedSize(m::kControlSmall, m::kControlSmall);
  close_->setAccessibleName(QStringLiteral("알림 닫기"));
  close_->setToolTip(QStringLiteral("알림 닫기"));
  box->addWidget(icon_);
  box->addWidget(text_);
  box->addWidget(elapsed_);
  box->addWidget(note_);
  box->addWidget(new ui::HelpButton(
      QStringLiteral("서버 전환"),
      QStringLiteral("Active 노드가 응답하지 않아 다른 노드로 넘어가는 중입니다. 같은 자격으로 자동 재로그인하므로 로그인 화면으로 "
                     "가지 않습니다."),
      QStringLiteral("전환 중에는 영상이 마지막 프레임에서 멈추고, PTZ · 레이아웃 저장은 보류했다가 전환 뒤 다시 보냅니다. 전환 "
                     "공백은 재생 레인에 장애 공백으로 표시됩니다."),
      this));
  box->addWidget(gap_);
  box->addStretch(1);
  box->addWidget(close_);
  connect(close_, &QToolButton::clicked, this, &FailoverBanner::dismiss);
  connect(gap_, &QPushButton::clicked, this, [this] { emit gapRequested(started_us_, finished_us_); });
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this,
          [this] { setMode(property("bannerState").toString()); });
  timer_.setInterval(1000);
  connect(&timer_, &QTimer::timeout, this, &FailoverBanner::tick);
  setMode({});
}

void FailoverBanner::startSwitching() {
  if (switching_) return;
  switching_ = true;
  started_us_ = nowUs();
  since_.start();
  timer_.start();
  text_->setText(QStringLiteral("다른 노드로 전환 중…"));
  tick();
  setMode(QStringLiteral("switching"));
}

void FailoverBanner::finish(const QString& node) {
  if (!switching_) return;
  switching_ = false;
  timer_.stop();
  finished_us_ = nowUs();
  text_->setText(node.isEmpty() ? QStringLiteral("✓ 다시 연결됨") : QStringLiteral("✓ %1 로 전환됨").arg(node));
  elapsed_->setText(ui::kit::formatTime(finished_us_, ui::kit::TimeFormat::Time));
  setMode(QStringLiteral("done"));
}

void FailoverBanner::dismiss() {
  if (switching_) return;  // 전환 중에는 닫지 않는다
  setMode({});
}

void FailoverBanner::tick() { elapsed_->setText(QStringLiteral("%1초").arg(since_.elapsed() / 1000)); }

void FailoverBanner::setMode(const QString& mode) {
  setProperty("bannerState", mode);
  const bool sw = mode == QLatin1String("switching");
  setVisible(!mode.isEmpty());
  note_->setVisible(sw);
  gap_->setVisible(!sw);
  close_->setVisible(!sw);
  icon_->setVisible(sw);
  const auto& t = ui::ThemeManager::instance();
  if (sw) icon_->setPixmap(ui::iconPixmap(QStringLiteral("arrows-clockwise"), 15, t.color(u"evt"), devicePixelRatioF()));
  ui::kit::setThemedStyle(this, sw ? QStringLiteral("#S1-17 { background: {{wb}}; border-bottom: 1px solid {{wl}}; }"
                                                    " #S1-17-text, #S1-17-elapsed { color: {{evt}}; }"
                                                    " #S1-17-note { color: {{tx3}}; }")
                                   : QStringLiteral("#S1-17 { background: {{okb}}; border-bottom: 1px solid {{ln2}}; }"
                                                    " #S1-17-text, #S1-17-elapsed { color: {{okt}}; }"));
  emit stateChanged(mode);
}

}  // namespace nvr::client::screens::live
