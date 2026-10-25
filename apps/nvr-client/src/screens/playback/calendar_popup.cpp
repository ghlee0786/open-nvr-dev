#include "screens/playback/calendar_popup.h"

#include <QAbstractButton>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QToolButton>
#include <QVBoxLayout>

#include "ui/help_button.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::playback {

namespace m = ui::metrics;

namespace {

constexpr int kCell = 32;

QColor tc(QStringView token) { return ui::ThemeManager::instance().color(token); }

// 날 단추 — 숫자(녹화 있으면 lane 색 밑줄) 아래 그날 이벤트 수. 고른 날 = acb 바탕 · ac 테두리, 오늘 = ln3 테두리.
class DayButton : public QAbstractButton {
 public:
  DayButton(QDate day, CalendarDay info, bool today, bool picked, QWidget* parent)
      : QAbstractButton(parent), day_(day), info_(info), today_(today), picked_(picked) {
    setObjectName(QStringLiteral("S4-02-day-%1").arg(day.day()));
    setFixedHeight(kCell);
    setMinimumWidth(kCell);
    setCursor(Qt::PointingHandCursor);
    setText(QString::number(day.day()));
    setProperty("rec", info.rec);
    setProperty("events", info.events);
    setProperty("purged", info.purged);
    setProperty("allowed", info.allowed);
    QString aria = day.toString(QStringLiteral("M월 d일"));
    if (info.purged) aria += QStringLiteral(" · 보존기간 지남");
    else if (!info.allowed) aria += QStringLiteral(" · 재생 범위 밖");
    else if (!info.rec) aria += QStringLiteral(" · 녹화 없음");
    if (info.events > 0) aria += QStringLiteral(" · 이벤트 %1").arg(info.events);
    setAccessibleName(aria);
    setToolTip(aria);
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QColor bg = Qt::transparent, border = Qt::transparent;
    if (picked_) bg = tc(u"acb"), border = tc(u"ac");
    else if (info_.rec && isEnabled()) bg = tc(u"rs");
    if (!picked_ && today_) border = tc(u"ln3");
    if (hasFocus()) border = tc(u"ac");
    p.setPen(border == Qt::transparent ? Qt::NoPen : QPen(border, 1));
    p.setBrush(bg);
    p.drawRoundedRect(r, m::kRadiusSm, m::kRadiusSm);

    QFont f = ui::uiFont(m::kTextSm);
    p.setFont(f);
    const QColor fg = !isEnabled() ? tc(u"tx4") : info_.rec ? tc(u"tx") : tc(u"tx4");
    const bool has_ev = info_.events > 0;
    const QRect num = QRect(0, has_ev ? 3 : 0, width(), has_ev ? 16 : height());
    // 보존기간이 지난 날은 취소선(색만으로 말하지 않는다)
    f.setStrikeOut(info_.purged);
    p.setFont(f);
    p.setPen(fg);
    p.drawText(num, Qt::AlignCenter, text());
    if (info_.rec && isEnabled()) {
      const QFontMetrics fm(f);
      const int w = fm.horizontalAdvance(text());
      const int y = num.center().y() + fm.ascent() / 2 + 3;
      p.setPen(QPen(tc(u"lane"), 2));
      p.drawLine(width() / 2 - w / 2, y, width() / 2 + w / 2, y);
    }
    if (has_ev && isEnabled()) {
      // 11px 미만은 쓰지 않는다 — 숫자만이라 칸 아래에 맞는다
      p.setFont(ui::uiFont(m::kTextXs));
      p.setPen(tc(u"evt"));
      p.drawText(QRect(0, height() - 14, width(), 13), Qt::AlignCenter, QString::number(info_.events));
    }
  }

 private:
  QDate day_;
  CalendarDay info_;
  bool today_, picked_;
};

}  // namespace

CalendarPopup::CalendarPopup(QWidget* parent) : QFrame(parent, Qt::Popup), title_(new QLabel(this)) {
  setObjectName(QStringLiteral("S4-02-calendar"));
  setFixedWidth(300);
  ui::kit::setThemedStyle(this, QStringLiteral("#S4-02-calendar{background:{{pn}};border:1px solid {{ln3}};border-radius:%1px;}")
                                    .arg(m::kRadiusXl));
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  col->setSpacing(m::kSpaceSm);

  auto* head = new QHBoxLayout;
  auto* prev = new QToolButton(this);
  prev->setObjectName(QStringLiteral("S4-02-prev"));
  prev->setText(QStringLiteral("‹"));
  prev->setToolTip(QStringLiteral("이전 달"));
  prev->setAccessibleName(QStringLiteral("이전 달"));
  auto* next = new QToolButton(this);
  next->setObjectName(QStringLiteral("S4-02-next"));
  next->setText(QStringLiteral("›"));
  next->setToolTip(QStringLiteral("다음 달"));
  next->setAccessibleName(QStringLiteral("다음 달"));
  for (QToolButton* b : {prev, next}) {
    b->setAutoRaise(true);
    b->setFixedSize(m::kControl, m::kControl);
  }
  title_->setAlignment(Qt::AlignCenter);
  title_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  head->addWidget(prev);
  head->addWidget(title_, 1);
  head->addWidget(next);
  col->addLayout(head);
  connect(prev, &QToolButton::clicked, this, [this] { setMonth(month_.addMonths(-1)); });
  connect(next, &QToolButton::clicked, this, [this] { setMonth(month_.addMonths(1)); });

  auto* dows = new QHBoxLayout;
  dows->setSpacing(2);
  for (const char* d : {"일", "월", "화", "수", "목", "금", "토"}) {
    auto* l = new QLabel(QString::fromUtf8(d), this);
    l->setAlignment(Qt::AlignCenter);
    l->setFont(ui::uiFont(m::kTextXs));
    ui::kit::setThemedStyle(l, QStringLiteral("color:{{tx4}};"));
    dows->addWidget(l, 1);
  }
  col->addLayout(dows);

  grid_ = new QGridLayout;
  grid_->setSpacing(2);
  for (int c = 0; c < 7; ++c) grid_->setColumnStretch(c, 1);
  col->addLayout(grid_);

  auto* legend = new QHBoxLayout;
  auto* rec = new QLabel(this);
  rec->setTextFormat(Qt::RichText);
  rec->setFont(ui::uiFont(m::kTextXs));
  ui::kit::setThemedStyle(rec, QStringLiteral("color:{{tx3}};"));
  rec->setText(QStringLiteral("<u>12</u> 녹화"));
  legend->addWidget(rec);
  legend->addSpacing(m::kSpaceMd);
  auto* purged = new QLabel(this);
  purged->setTextFormat(Qt::RichText);
  purged->setFont(ui::uiFont(m::kTextXs));
  ui::kit::setThemedStyle(purged, QStringLiteral("color:{{tx3}};"));
  purged->setText(QStringLiteral("<s>1</s> 보존 지남"));
  legend->addWidget(purged);
  legend->addStretch(1);
  legend->addWidget(new ui::HelpButton(
      QStringLiteral("S4-02 달력"), QStringLiteral("밑줄은 녹화가 있는 날, 숫자 아래는 그날의 이벤트 수입니다."),
      QStringLiteral("보존기간이 지난 날과 내 역할의 재생 범위(예: 최근 72시간) 밖 날짜는 고를 수 없습니다. 밑줄 없는 날은 "
                     "녹화가 없는 날입니다. Ctrl+D 로 엽니다."),
      this));
  // 열려 있을 때 날짜 단추를 다시 누르면 닫히기만 한다(캔버스 toggleCal) — 바깥 누르기를 다시 보내지 않는다
  setAttribute(Qt::WA_NoMouseReplay);
  col->addLayout(legend);

  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] { update(); });
  setMonth(QDate::currentDate());
}

void CalendarPopup::setMonth(QDate month) {
  const QDate first(month.year(), month.month(), 1);
  if (first == month_) return;
  month_ = first;
  days_.clear();
  rebuild();
  emit monthChanged(month_);
}

void CalendarPopup::setToday(QDate today) {
  today_ = today;
  rebuild();
}

void CalendarPopup::setSelected(QDate day) {
  selected_ = day;
  rebuild();
}

void CalendarPopup::setDays(const QMap<QDate, CalendarDay>& days) {
  days_ = days;
  rebuild();
}

QAbstractButton* CalendarPopup::dayButton(int day) const {
  return day >= 1 && day <= buttons_.size() ? buttons_[day - 1] : nullptr;
}

void CalendarPopup::rebuild() {
  title_->setText(QStringLiteral("%1년 %2월").arg(month_.year()).arg(month_.month()));
  qDeleteAll(buttons_);
  buttons_.clear();
  const int lead = month_.dayOfWeek() % 7;  // 일요일 = 0번 칸
  const QDate today = today_.isValid() ? today_ : QDate::currentDate();
  for (int d = 1; d <= month_.daysInMonth(); ++d) {
    const QDate day(month_.year(), month_.month(), d);
    const CalendarDay info = days_.value(day);
    auto* b = new DayButton(day, info, day == today, day == selected_, this);
    // 오지 않은 날 · 보존기간 지난 날 · 역할 재생 범위 밖은 고를 수 없다(캔버스 calDays.pick 은 noop)
    b->setEnabled(day <= today && info.pickable());
    const int cell = lead + d - 1;
    grid_->addWidget(b, cell / 7, cell % 7);
    connect(b, &QAbstractButton::clicked, this, [this, day] { emit dayPicked(day); });
    buttons_.push_back(b);
  }
}

}  // namespace nvr::client::screens::playback
