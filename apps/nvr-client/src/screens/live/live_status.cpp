#include "screens/live/live_status.h"

#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>

#include "common/json_util.h"
#include "ui/help_button.h"
#include "ui/kit/format_time.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::live {

using nlohmann::json;
namespace m = ui::metrics;

namespace {

QString jstr(const json& j, const char* key) {
  auto it = j.find(key);
  return j.is_object() && it != j.end() && it->is_string() ? qs(it->get<std::string>()) : QString();
}

int jint(const json& j, const char* key) {
  auto it = j.find(key);
  return j.is_object() && it != j.end() && it->is_number_integer() ? it->get<int>() : -1;
}

// 색은 rich text 로 칠한다 — 표시줄 글자 하나 안에서 기호만 의미 색
QString colored(const char* token, const QString& text) {
  return QStringLiteral("<span style=\"color:%1\">%2</span>")
      .arg(ui::ThemeManager::instance().color(QString::fromLatin1(token)).name(), text.toHtmlEscaped());
}

QString mono(const QString& text) {
  return QStringLiteral("<span style=\"color:%1\">%2</span>")
      .arg(ui::ThemeManager::instance().color(u"tx").name(), text.toHtmlEscaped());
}

}  // namespace

LiveStatusBar::LiveStatusBar(QWidget* parent)
    : QWidget(parent), node_label_(new QLabel(this)), connected_(new QLabel(this)), recording_(new QLabel(this)),
      decoder_(new QLabel(this)), crypto_(new QLabel(this)), clock_(new QLabel(this)),
      health_btn_(new QPushButton(QStringLiteral("시스템 상태"), this)) {
  setObjectName(QStringLiteral("S1-16"));
  auto* box = new QHBoxLayout(this);
  box->setContentsMargins(m::kSpaceLg, 0, m::kSpaceLg, 0);
  box->setSpacing(m::kSpaceXl);
  const auto put = [&](QLabel* l, const char* id) {
    l->setObjectName(QStringLiteral("S1-16-") + QLatin1StringView(id));
    l->setTextFormat(Qt::RichText);
    l->setFont(ui::uiFont(m::kTextXs));
    box->addWidget(l);
  };
  put(node_label_, "node");
  put(connected_, "connected");
  put(recording_, "recording");
  put(decoder_, "decoder");
  put(crypto_, "crypto");
  box->addWidget(new ui::HelpButton(
      QStringLiteral("상태 표시줄"),
      QStringLiteral("연결은 이 화면 타일 중 영상이 들어오는 수, 녹화는 서버가 지금 녹화 중인 카메라 수입니다. 둘이 다르면 "
                     "연결됐지만 녹화가 안 되는 카메라가 있습니다."),
      QStringLiteral("타일의 ● REC 도 같은 기준입니다(○ 녹화 안 됨 = 연결만 됨). 저장 사용률 · 예상 보존은 서버 값이며, 주의 "
                     "이상이면 ▲ 로 늘 보입니다. 시스템 상태를 누르면 시스템 상태 창으로 갑니다."),
      this));
  health_btn_->setObjectName(QStringLiteral("S1-16-health"));
  health_btn_->setFlat(true);
  health_btn_->setCursor(Qt::PointingHandCursor);
  health_btn_->setFont(ui::uiFont(m::kTextXs));
  connect(health_btn_, &QPushButton::clicked, this, &LiveStatusBar::healthRequested);
  box->addWidget(health_btn_);
  put(clock_, "clock");
  QFont f = clock_->font();
  ui::setTabularNumbers(f);
  clock_->setFont(f);

  ui::kit::setThemedStyle(this, QStringLiteral("#S1-16 QLabel { color: {{tx3}}; }"
                                               " #S1-16-health { color: {{ac}}; border: none; background: transparent;"
                                               "   text-decoration: underline; padding: 0; }"));
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, &LiveStatusBar::refreshTexts);
  timer_.setInterval(1000);
  connect(&timer_, &QTimer::timeout, this, &LiveStatusBar::tickClock);
  timer_.start();
  tickClock();
  refreshTexts();
}

void LiveStatusBar::setNode(const QString& node) {
  node_ = node;
  refreshTexts();
}

void LiveStatusBar::setHealth(const json& health) {
  health_ = health;
  refreshTexts();
}

void LiveStatusBar::setTiles(int placed, int live, int hw, int sw) {
  if (placed == placed_ && live == live_ && hw == hw_ && sw == sw_) return;
  placed_ = placed;
  live_ = live;
  hw_ = hw;
  sw_ = sw;
  refreshTexts();
}

void LiveStatusBar::tickClock() { clock_->setText(mono(ui::kit::formatTime(QDateTime::currentMSecsSinceEpoch() * 1000))); }

void LiveStatusBar::refreshTexts() {
  const QString role = jstr(health_, "role");
  const QString name = node_.isEmpty() ? QStringLiteral("노드") : node_;
  if (role.isEmpty())
    node_label_->setText(colored("tx4", QStringLiteral("● ")) + name.toHtmlEscaped());
  else
    node_label_->setText(colored(role == QLatin1String("active") ? "okt" : "tx3",
                                 QStringLiteral("● %1 %2").arg(name, role == QLatin1String("active") ? QStringLiteral("Active")
                                                                                                     : QStringLiteral("Standby"))));
  connected_->setText(QStringLiteral("연결 ") + mono(QStringLiteral("%1/%2").arg(live_).arg(placed_)));
  connected_->setToolTip(QStringLiteral("이 화면 타일 중 영상이 들어오는 수 / 카메라가 놓인 칸 수"));
  const int cams = jint(health_, "cameras"), rec = jint(health_, "recording");
  recording_->setText(QStringLiteral("녹화 ") + mono(cams < 0 || rec < 0 ? QStringLiteral("—")
                                                                         : QStringLiteral("%1/%2").arg(rec).arg(cams)));
  decoder_->setText(QStringLiteral("디코더 ") + (hw_ + sw_ == 0 ? QStringLiteral("—")
                                                 : hw_ > 0 && sw_ > 0 ? QStringLiteral("HW+SW")
                                                 : hw_ > 0            ? QStringLiteral("HW")
                                                                      : QStringLiteral("SW")));
  const QString kc = jstr(health_, "kcrypto_state");
  if (kc.isEmpty())
    crypto_->setText(colored("tx4", QStringLiteral("● ")) + QStringLiteral("암호 모듈 —"));
  else if (kc == QLatin1String("APPROVED"))
    crypto_->setText(colored("okt", QStringLiteral("● ")) + QStringLiteral("암호 모듈 정상"));
  else
    crypto_->setText(colored("rect", QStringLiteral("◆ 암호 모듈 %1").arg(kc)));
}

}  // namespace nvr::client::screens::live
