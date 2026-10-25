#include "screens/export/export_widgets.h"

#include <algorithm>

#include <QDateTime>
#include <QDateTimeEdit>
#include <QFrame>
#include <QDesktopServices>
#include <QDir>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QStandardPaths>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include "net/rest_client.h"
#include "screens/export/export_queue.h"
#include "ui/help_button.h"
#include "ui/icons.h"
#include "ui/kit/buttons.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::exporting {

namespace m = ui::metrics;

namespace {

constexpr int kLaneBoxed = 10;  // S5 레인 높이
constexpr int kLaneCard = 14;   // S23 레인 높이
constexpr int kNameBoxed = 120;
constexpr int kNameCard = 150;
constexpr int kBox = 14;        // 체크 상자

QColor token(QStringView name) { return ui::ThemeManager::instance().color(name); }
QString px(int v) { return QString::number(v) + QStringLiteral("px"); }

QColor toneColor(const QString& tone) {
  if (tone == QLatin1String("ok")) return token(u"okt");
  if (tone == QLatin1String("bad")) return token(u"rect");
  if (tone == QLatin1String("warn")) return token(u"evt");
  if (tone == QLatin1String("run")) return token(u"ac");
  if (tone == QLatin1String("muted")) return token(u"tx3");
  if (tone == QLatin1String("act")) return token(u"act");
  return token(u"tx");
}

}  // namespace

QString exportStyle() {
  // 크기는 metrics 상수, 색은 토큰 이름만
  return QStringLiteral(
             "QLabel[muted=\"true\"] { color: {{tx3}}; }"
             " QLabel[tone=\"warn\"] { color: {{evt}}; } QLabel[tone=\"ok\"] { color: {{okt}}; }"
             " QLabel[tone=\"bad\"] { color: {{rect}}; } QLabel[tone=\"run\"] { color: {{ac}}; }"
             " QLabel[tone=\"req\"] { color: {{rect}}; font-size: {{t-sm}}; }"
             " QWidget[segbox=\"true\"] { background: {{bg}}; border: 1px solid {{ln2}}; border-radius: {{r-md}}; }"
             " QToolButton[seg=\"true\"] { background: transparent; color: {{tx3}}; border: none; border-radius: {{r-sm}};"
             "   padding: 0 %1; min-height: {{h-ctl-sm}}; }"
             " QToolButton[seg=\"true\"]:hover { color: {{tx}}; }"
             " QToolButton[seg=\"true\"]:checked { background: {{acb}}; color: {{act}}; font-weight: 600; }"
             " QToolButton[seg=\"true\"]:disabled { color: {{txd}}; }"
             " QToolButton[choice=\"true\"] { text-align: left; color: {{tx}}; background: transparent; border: 1px solid {{ln2}};"
             "   border-radius: {{r-lg}}; padding: 0; min-height: %4; }"
             " QToolButton[choice=\"true\"]:checked { background: {{sel}}; border-color: {{ac}}; color: {{tx}}; }"
             " QToolButton[checkchip=\"true\"] { background: {{pn}}; color: {{tx}}; border: 1px solid {{ln2}}; border-radius: {{r-md}};"
             "   padding: 0 %1; min-height: {{h-ctl}}; }"
             " QToolButton[checkchip=\"true\"]:hover { background: {{rs}}; }"
             " QToolButton[checkchip=\"true\"]:checked { background: {{acb}}; border-color: {{ac}}; color: {{act}}; font-weight: 600; }"
             " QToolButton[checkchip=\"true\"]:disabled { color: {{txd}}; }"
             " QToolButton[checkchip=\"true\"][small=\"true\"] { padding: 0 %2; min-height: {{h-ctl-sm}}; font-size: {{t-sm}}; }"
             " QToolButton[chip=\"true\"] { background: transparent; color: {{tx2}}; border: 1px solid {{ln2}}; border-radius: {{r-lg}};"
             "   padding: 0 %2; min-height: 0; font-size: {{t-xs}}; }"
             " QToolButton[chip=\"true\"]:checked { background: {{acb}}; border-color: {{ac}}; color: {{act}}; }"
             " QLabel[chip=\"true\"] { color: {{tx2}}; border: 1px solid {{ln2}}; border-radius: {{r-lg}}; padding: 1px %2; font-size: {{t-xs}}; }"
             " QFrame[card=\"true\"] { background: {{pn}}; border: 1px solid {{ln}}; border-radius: {{r-lg}}; }"
             " QFrame[card=\"hot\"] { background: {{bg}}; border: 1px solid {{ln3}}; border-radius: {{r-lg}}; }"
             " QFrame[card=\"job\"] { background: {{pn}}; border: 1px solid {{ln}}; border-radius: {{r-md}}; }"
             " QFrame[card=\"jobhot\"] { background: {{pn}}; border: 1px solid {{ln3}}; border-radius: {{r-md}}; }"
             " QFrame[card=\"box\"] { background: {{bg}}; border: 1px solid {{ln}}; border-radius: {{r-md}}; }"
             " QFrame[card] QLabel { border: none; background: transparent; }"
             " QFrame[card] QLabel[kindtag=\"subject\"] { color: {{pu}}; border: 1px solid {{pu}}; border-radius: {{r-sm}}; padding: 0 %3;"
             "   font-size: {{t-xs}}; }"
             " QFrame[card] QLabel[kindtag=\"plain\"] { color: {{tx2}}; border: 1px solid {{ln2}}; border-radius: {{r-sm}}; padding: 0 %3;"
             "   font-size: {{t-xs}}; }"
             " QFrame[card] QLabel[muted=\"true\"] { color: {{tx3}}; } QFrame[card] QLabel[tone=\"warn\"] { color: {{evt}}; }"
             " QFrame[card] QLabel[meta=\"true\"] { color: {{tx2}}; }"
             " QFrame[ask=\"true\"] { border: none; border-top: 1px solid {{ln}}; background: transparent; }")
      .arg(px(m::kButtonPadX), px(m::kButtonPadXSmall), px(m::kSpaceSm), px(m::kRow * 2 + m::kSpaceXs - 2));
}

// ── StatusLabel ──

StatusLabel::StatusLabel(QWidget* parent) : QWidget(parent) {
  auto* row = new QHBoxLayout(this);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(m::kSpaceXs);
  icon_ = new QLabel(this);
  icon_->setFixedSize(m::kIconXs, m::kIconXs);
  icon_->setAccessibleName(QString());
  label_ = new QLabel(this);
  label_->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  row->addWidget(icon_);
  row->addWidget(label_);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, &StatusLabel::repaintIcon);
}

QString StatusLabel::iconFor(const QString& text, QString* tone, QString* rest) {
  static const struct {
    const char* glyph;
    const char* icon;
    const char* tone;
  } kMap[] = {{"✓", "check-circle-fill", "ok"},  {"✕", "x-circle-fill", "bad"},     {"▲", "triangle-fill", "warn"},
              {"◆", "diamond-fill", "bad"},      {"◔", "circle-notch", "run"},      {"▼", "circle-notch", "run"},
              {"…", "circle-notch", "run"},      {"▶", "circle-notch", "run"},
              {"↻", "arrows-clockwise", "warn"}, {"⇄", "arrows-clockwise", "warn"},
              {"❚❚", "circle", "muted"},         {"‖", "circle", "muted"},          {"■", "lock-simple", "muted"},
              {"○", "circle", "muted"},          {"●", "", "run"}};
  for (const auto& e : kMap) {
    const QString g = QString::fromUtf8(e.glyph);
    if (text.startsWith(g)) {
      if (tone) *tone = QString::fromLatin1(e.tone);
      if (rest) *rest = text.mid(g.size()).trimmed();
      return QString::fromLatin1(e.icon);
    }
  }
  if (rest) *rest = text;
  return {};
}

void StatusLabel::setText(const QString& text, const QString& tone) {
  text_ = text;
  QString t, rest;
  iconFor(text, &t, &rest);
  tone_ = tone.isEmpty() ? t : tone;
  label_->setText(rest);
  setAccessibleName(rest);
  repaintIcon();
}

void StatusLabel::repaintIcon() {
  const QColor c = toneColor(tone_);
  const QString name = iconFor(text_);
  icon_->setVisible(!name.isEmpty());
  if (!name.isEmpty()) icon_->setPixmap(ui::iconPixmap(name, m::kIconXs, c, devicePixelRatioF()));
  label_->setStyleSheet(QStringLiteral("color: %1;").arg(c.name()));
}

// ── CheckChip ──

ElidedLabel::ElidedLabel(Qt::TextElideMode mode, QWidget* parent) : QLabel(parent), mode_(mode) {
  setWordWrap(false);
  setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
}

QSize ElidedLabel::minimumSizeHint() const { return {0, QLabel::minimumSizeHint().height()}; }

bool ElidedLabel::elided() const { return fontMetrics().horizontalAdvance(text()) > contentsRect().width(); }

void ElidedLabel::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setFont(font());
  p.setPen(palette().color(isEnabled() ? QPalette::Active : QPalette::Disabled, foregroundRole()));
  const QRect r = contentsRect();
  p.drawText(r, int(alignment()) | Qt::TextSingleLine, fontMetrics().elidedText(text(), mode_, r.width()));
}

CheckChip::CheckChip(const QString& text, QWidget* parent) : QToolButton(parent) {
  setText(text);
  setCheckable(true);
  setProperty("checkchip", true);
  setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  setIconSize(QSize(kBox, kBox));
  connect(this, &QToolButton::toggled, this, &CheckChip::refreshIcon);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, &CheckChip::refreshIcon);
  refreshIcon();
}

void CheckChip::setSmall(bool on) {
  setProperty("small", on);
  ui::kit::repolish(this);
}

void CheckChip::refreshIcon() {
  const qreal dpr = devicePixelRatioF();
  auto draw = [&](bool on) {
    QPixmap pm(QSize(kBox, kBox) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r(0.5, 0.5, kBox - 1, kBox - 1);
    p.setPen(QPen(on ? token(u"ac") : token(u"ln3"), 1));
    p.setBrush(on ? token(u"ac") : QColor(Qt::transparent));
    p.drawRoundedRect(r, m::kRadiusXs, m::kRadiusXs);
    if (on) {
      QPainterPath tick;
      tick.moveTo(kBox * 0.25, kBox * 0.52);
      tick.lineTo(kBox * 0.43, kBox * 0.70);
      tick.lineTo(kBox * 0.76, kBox * 0.32);
      p.setPen(QPen(token(u"inv"), 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      p.setBrush(Qt::NoBrush);
      p.drawPath(tick);
    }
    return pm;
  };
  QIcon icon;
  icon.addPixmap(draw(false), QIcon::Normal, QIcon::Off);
  icon.addPixmap(draw(true), QIcon::Normal, QIcon::On);
  setIcon(icon);
  setAccessibleDescription(isChecked() ? QStringLiteral("켜짐") : QStringLiteral("꺼짐"));
}

// ── NoticeBox ──

NoticeBox::NoticeBox(QWidget* parent) : QWidget(parent) {
  setAttribute(Qt::WA_StyledBackground);
  auto* row = new QHBoxLayout(this);
  row->setContentsMargins(m::kSpaceMd + m::kSpace2xs, m::kSpaceSm, m::kSpaceMd + m::kSpace2xs, m::kSpaceSm);
  row->setSpacing(m::kSpaceMd);
  icon_ = new QLabel(this);
  icon_->setFixedSize(m::kIconXs, m::kIconXs);
  head_label_ = new QLabel(this);
  head_label_->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  sub_label_ = new QLabel(this);
  sub_label_->setFont(ui::uiFont(m::kTextSm));
  sub_label_->setWordWrap(true);
  row->addWidget(icon_);
  row->addWidget(head_label_);
  row->addWidget(sub_label_, 1);
  setProperty("noticeRoot", true);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] { setNotice(tone_, head_, sub_); });
}

void NoticeBox::setNotice(const QString& tone, const QString& head, const QString& sub) {
  tone_ = tone;
  head_ = head;
  sub_ = sub;
  QString icon_tone, rest;
  const QString icon = StatusLabel::iconFor(head, &icon_tone, &rest);
  const bool warn = tone == QLatin1String("warn");
  const QColor fg = warn ? token(u"evt") : tone == QLatin1String("ok") ? token(u"okt") : token(u"tx2");
  setStyleSheet(QStringLiteral("QWidget[noticeRoot=\"true\"] { background: %1; border: 1px solid %2; border-radius: %3; }"
                               " QLabel { color: %4; background: transparent; border: none; }")
                    .arg((warn ? token(u"wb") : token(u"bg")).name(), (warn ? token(u"wl") : token(u"ln")).name(), px(m::kRadiusMd),
                         fg.name()));
  icon_->setVisible(!icon.isEmpty());
  if (!icon.isEmpty()) icon_->setPixmap(ui::iconPixmap(icon, m::kIconXs, fg, devicePixelRatioF()));
  head_label_->setText(rest);
  head_label_->setVisible(!rest.isEmpty());
  sub_label_->setText(sub);
  sub_label_->setVisible(!sub.isEmpty());
  setAccessibleName(text());
}

QString NoticeBox::text() const {
  if (sub_.isEmpty()) return head_;
  if (head_.isEmpty()) return sub_;
  QString rest;
  StatusLabel::iconFor(head_, nullptr, &rest);
  return head_ + (rest.isEmpty() ? QStringLiteral(" ") : QStringLiteral(" · ")) + sub_;
}

// ── StepRow ──

StepRow::StepRow(QWidget* parent) : QWidget(parent), box_(new QHBoxLayout(this)) {
  box_->setContentsMargins(0, 0, 0, 0);
  box_->setSpacing(m::kSpaceXs);
}

void StepRow::setSteps(const QStringList& names, int current) {
  while (QLayoutItem* it = box_->takeAt(0)) {
    delete it->widget();
    delete it;
  }
  QStringList parts;
  for (int i = 0; i < names.size(); ++i) {
    if (i > 0) {
      auto* sep = new QLabel(QStringLiteral("›"), this);
      sep->setStyleSheet(QStringLiteral("color: %1;").arg(token(u"tx4").name()));
      box_->addWidget(sep);
    }
    const bool done = current >= 0 && i < current, cur = i == current;
    const QString text = (done ? QStringLiteral("✓ ") : cur ? QStringLiteral("● ") : QString()) + names[i];
    parts << text;
    auto* pill = new QLabel(done ? text : names[i], this);
    pill->setFont(ui::uiFont(m::kTextXs, cur ? QFont::DemiBold : QFont::Normal));
    pill->setStyleSheet(QStringLiteral("border-radius: %1; padding: 1px %2; border: 1px solid %3; color: %4; background: %5;")
                            .arg(px(m::kRadiusLg), px(m::kButtonPadXSmall), (cur ? token(u"ac") : token(u"ln2")).name(),
                                 (done ? token(u"okt") : cur ? token(u"act") : token(u"tx3")).name(),
                                 cur ? token(u"acb").name() : QStringLiteral("transparent")));
    box_->addWidget(pill);
  }
  box_->addStretch(1);
  text_ = parts.join(QStringLiteral(" › "));
  setAccessibleName(text_);
}

// ── LaneView ──

LaneView::LaneView(QWidget* parent) : QWidget(parent) {
  setMinimumWidth(m::kIcon);
  setFixedHeight(kLaneCard);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, qOverload<>(&QWidget::update));
}

void LaneView::setData(const CameraEstimate& e, qint64 from_us, qint64 to_us) {
  e_ = e;
  from_ = from_us;
  to_ = to_us;
  update();
}

QSize LaneView::sizeHint() const { return {320, height()}; }

void LaneView::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  p.setPen(Qt::NoPen);
  p.setBrush(token(u"rs"));
  p.drawRoundedRect(r, m::kRadiusXs - 1, m::kRadiusXs - 1);
  if (to_ <= from_) return;
  auto x = [&](qint64 t) { return r.left() + r.width() * std::clamp<double>(double(t - from_) / double(to_ - from_), 0, 1); };
  auto span = [&](const Range& s) { return QRectF(QPointF(x(s.first), r.top()), QPointF(x(s.second), r.bottom())); };
  // 미리보기는 녹화 길이와 빠진 구간만 준다 — 바탕을 녹화로 칠하고 빠진 구간을 덮는다
  if (e_.recorded_us > 0 || !e_.gaps.isEmpty()) {
    p.setBrush(token(u"lane"));
    p.drawRoundedRect(r, m::kRadiusXs - 1, m::kRadiusXs - 1);
  }
  for (const Range& s : e_.gaps) {
    p.fillRect(span(s), token(u"bb"));
    p.fillRect(span(s), QBrush(token(u"rec"), Qt::BDiagPattern));
  }
  for (const Range& s : e_.forbidden) p.fillRect(span(s), token(u"ln3"));
  for (const Range& s : e_.other_node) {
    p.fillRect(span(s), token(u"rs"));
    p.setPen(QPen(token(u"ln3"), 1, Qt::DashLine));
    p.setBrush(Qt::NoBrush);
    p.drawRect(span(s));
    p.setPen(Qt::NoPen);
  }
}

QDateTimeEdit* timeEdit(const QString& id, QWidget* parent) {
  auto* e = new QDateTimeEdit(parent);
  e->setObjectName(id);
  e->setDisplayFormat(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
  e->setCalendarPopup(true);
  e->setFont(ui::monoFont(m::kTextBody));
  return e;
}

void setEditUs(QDateTimeEdit* edit, qint64 utc_us, const QTimeZone& zone) {
  const QDateTime t = QDateTime::fromMSecsSinceEpoch(utc_us / 1000, zone);
  edit->setDateTime(QDateTime(t.date(), t.time()));
}

qint64 editUs(const QDateTimeEdit* edit, const QTimeZone& zone) {
  return QDateTime(edit->date(), edit->time(), zone).toMSecsSinceEpoch() * 1000;
}

QString defaultFolder() {
  QString base = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
  if (base.isEmpty()) base = QDir::homePath();
  return QDir(base).filePath(QStringLiteral("NVRExport"));
}

QToolButton* choiceButton(const QString& id, const QString& title, const QString& sub, QWidget* parent) {
  auto* b = new QToolButton(parent);
  b->setObjectName(id);
  b->setCheckable(true);
  b->setProperty("choice", true);
  b->setAccessibleName(title);
  b->setAccessibleDescription(sub);
  b->setToolButtonStyle(Qt::ToolButtonTextOnly);
  b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
  // 캔버스: 왼쪽 정렬 굵은 이름 + 흐린 설명(두 줄) — 단추 안 라벨은 누름을 단추로 넘긴다
  auto* lay = new QVBoxLayout(b);
  lay->setContentsMargins(m::kSpaceLg, m::kSpaceMd + m::kSpace2xs, m::kSpaceLg, m::kSpaceMd + m::kSpace2xs);
  lay->setSpacing(m::kSpace2xs);
  auto* t = new QLabel(title, b);
  t->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  auto* s = mutedLabel(sub, b, m::kTextSm);
  for (QLabel* l : {t, s}) l->setAttribute(Qt::WA_TransparentForMouseEvents);
  lay->addWidget(t);
  lay->addWidget(s);
  // 위아래 10 + 13 · 12 두 줄 ≈ 58(캔버스) — 단추 sizeHint 는 안의 레이아웃을 모르고, 앱 QSS 의 min-height 가 최소 높이를
  // 덮으므로 높이는 exportStyle 의 QToolButton[choice] min-height 로 준다
  return b;
}

QWidget* segmentBox(const QList<QToolButton*>& buttons, QWidget* parent) {
  auto* box = new QWidget(parent);
  box->setProperty("segbox", true);
  box->setAttribute(Qt::WA_StyledBackground);
  auto* row = new QHBoxLayout(box);
  row->setContentsMargins(m::kSpace2xs, m::kSpace2xs, m::kSpace2xs, m::kSpace2xs);
  row->setSpacing(m::kSpace2xs);
  for (QToolButton* b : buttons) {
    b->setParent(box);
    b->setProperty("seg", true);
    b->setCheckable(true);
    row->addWidget(b);
  }
  box->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  return box;
}

QLabel* chipLabel(const QString& id, QWidget* parent) {
  auto* l = new QLabel(parent);
  l->setObjectName(id);
  l->setProperty("chip", true);
  return l;
}

QLabel* mutedLabel(const QString& text, QWidget* parent, int size) {
  auto* l = new QLabel(text, parent);
  l->setProperty("muted", true);
  if (size > 0) l->setFont(ui::uiFont(size));
  return l;
}

QHBoxLayout* headRow(const QString& title, const QString& help_title, const QString& body, const QString& detail, QWidget* parent,
                     int size) {
  auto* row = new QHBoxLayout;
  row->setSpacing(m::kSpaceSm);
  auto* t = new QLabel(title, parent);
  t->setFont(ui::uiFont(size, QFont::DemiBold));
  t->setProperty("head", true);
  row->addWidget(t);
  row->addStretch(1);
  auto* help = new ui::HelpButton(help_title, body, detail, parent);
  help->setAccessibleName(help_title + QStringLiteral(" 도움말"));
  row->addSpacing(m::kSpace2xs);
  row->addWidget(help);
  return row;
}

// [제목 · 덧붙임… · 늘임 · 오른쪽… · 간격 · ?] — 늘임의 자리를 찾아 넣는다
static int stretchIndex(QHBoxLayout* row) {
  for (int i = 0; i < row->count(); ++i)
    if (row->itemAt(i)->spacerItem() && row->itemAt(i)->spacerItem()->expandingDirections() & Qt::Horizontal) return i;
  return row->count();
}

void headAdd(QHBoxLayout* row, QWidget* w) { row->insertWidget(stretchIndex(row), w); }

void headAddRight(QHBoxLayout* row, QWidget* w) { row->insertWidget(row->count() - 2, w); }

QWidget* laneLegend(QWidget* parent) {
  auto* w = new QWidget(parent);
  w->setObjectName(QStringLiteral("laneLegend"));
  auto* row = new QHBoxLayout(w);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(m::kSpaceSm);
  const std::pair<QString, CameraEstimate> items[] = {
      {QStringLiteral("녹화"), [] { CameraEstimate e; e.recorded_us = 1; return e; }()},
      {QStringLiteral("공백 ✕"), [] { CameraEstimate e; e.gaps = {{0, 10}}; return e; }()},
      {QStringLiteral("권한 밖"), [] { CameraEstimate e; e.forbidden = {{0, 10}}; return e; }()},
      {QStringLiteral("다른 노드"), [] { CameraEstimate e; e.other_node = {{0, 10}}; return e; }()},
  };
  for (const auto& [text, e] : items) {
    auto* sw = new LaneView(w);
    sw->setFixedSize(m::kIconXs, m::kSpaceMd);
    sw->setData(e, 0, 10);
    auto* l = mutedLabel(text, w, m::kTextXs);
    row->addWidget(sw);
    row->addWidget(l);
    row->addSpacing(m::kSpaceXs);
  }
  return w;
}

// ── EstimateView ──

EstimateView::EstimateView(net::RestClient* rest, const QString& id, int debounce_ms, QWidget* parent, Layout layout)
    : QWidget(parent), rest_(rest), id_(id), layout_(layout) {
  setObjectName(id);
  debounce_ = new QTimer(this);
  debounce_->setSingleShot(true);
  debounce_->setInterval(debounce_ms);
  connect(debounce_, &QTimer::timeout, this, &EstimateView::send);

  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(m::kSpaceMd);
  QVBoxLayout* inner = col;
  if (layout_ == Layout::Boxed) {
    // 캔버스: bg 상자(테두리 ln · 모서리 6 · 안쪽 8 10) 안에 레인 · 빈 안내 · 범례
    auto* box = new QFrame(this);
    box->setObjectName(id + QStringLiteral("-box"));
    box->setProperty("card", QStringLiteral("box"));
    inner = new QVBoxLayout(box);
    inner->setContentsMargins(m::kSpaceMd + m::kSpace2xs, m::kSpaceMd, m::kSpaceMd + m::kSpace2xs, m::kSpaceMd);
    inner->setSpacing(m::kSpaceXs);
    col->addWidget(box);
  } else {
    ticks_ = new QWidget(this);
    ticks_->setObjectName(id + QStringLiteral("-ticks"));
    auto* t = new QHBoxLayout(ticks_);
    t->setContentsMargins(kNameCard, 0, 0, 0);
    t->setSpacing(0);
    col->addWidget(ticks_);
  }
  lanes_ = new QWidget(this);
  lanes_->setObjectName(id + QStringLiteral("-lanes"));
  auto* grid = new QGridLayout(lanes_);
  grid->setContentsMargins(0, 0, 0, 0);
  grid->setHorizontalSpacing(m::kSpaceMd);
  grid->setVerticalSpacing(layout_ == Layout::Boxed ? m::kSpaceXs : m::kSpaceMd);
  grid->setColumnStretch(1, 1);
  inner->addWidget(lanes_);
  auto* foot = new QHBoxLayout;
  foot->setSpacing(m::kSpaceMd);
  if (layout_ == Layout::Boxed) foot->addWidget(laneLegend(this));
  status_label_ = mutedLabel(QString(), this, m::kTextSm);
  status_label_->setObjectName(id + QStringLiteral("-status"));
  foot->addWidget(status_label_);
  recalc_ = ui::kit::ghostButton(QStringLiteral("다시 계산"), this);
  ui::kit::setButtonSmall(recalc_);
  recalc_->setObjectName(id + QStringLiteral("-recalc"));
  recalc_->hide();
  connect(recalc_, &QPushButton::clicked, this, &EstimateView::recalc);
  foot->addWidget(recalc_);
  foot->addStretch(1);
  inner->addLayout(foot);
  warn_ = new NoticeBox(this);
  warn_->setObjectName(id + QStringLiteral("-warn"));
  warn_->hide();
  col->addWidget(warn_);
}

void EstimateView::setQuery(const QStringList& cameras, const QMap<QString, QString>& names, qint64 from_us, qint64 to_us,
                            const QString& stream) {
  // 같은 조건이면 다시 묻지 않는다(changed → 화면 갱신 → setQuery 로 다시 들어와도 돌지 않게). 레인도 이름이 바뀔 때만
  // 다시 만든다 — 대기열 작업이 바뀔 때마다(poll 주기) 다시 만들면 새 부품이 보이기 전(지연 show)에 찍혀 레인 · 눈금이 빈다
  if (cameras == cameras_ && from_us == from_ && to_us == to_ && stream == stream_) {
    if (names != names_) {
      names_ = names;
      rebuildLanes();
    }
    return;
  }
  names_ = names;
  cameras_ = cameras;
  from_ = from_us;
  to_ = to_us;
  stream_ = stream;
  ++gen_;  // 늦게 온 앞 답은 버린다
  estimate_ = {};
  rebuildLanes();
  if (cameras_.isEmpty() || to_ <= from_) {
    setStatus(Status::Idle, cameras_.isEmpty() ? QStringLiteral("카메라를 하나 이상 고르세요") : QString());
    return;
  }
  setStatus(Status::Busy, QStringLiteral("계산 중…"));
  debounce_->start();
}

void EstimateView::recalc() {
  if (cameras_.isEmpty() || to_ <= from_) return;
  setStatus(Status::Busy, QStringLiteral("계산 중…"));
  send();
}

void EstimateView::send() {
  debounce_->stop();
  if (!rest_) return;
  const quint64 gen = ++gen_;
  QPointer<EstimateView> self(this);
  rest_->post(kExports + QStringLiteral("/estimate"), estimateBody(cameras_, from_, to_, stream_), [self, gen](net::ApiResult r) {
    if (!self || gen != self->gen_) return;
    if (!r.ok) {
      self->setStatus(Status::Failed, ui::kit::classifyProbe(r) == ui::kit::Probe::ServerPending
                                          ? QStringLiteral("예상 불가 · 서버 준비 중")
                                          : QStringLiteral("예상 불가"));
      return;
    }
    self->estimate_ = estimateFromJson(r.body);
    self->setStatus(Status::Ready, QString());
  });
}

void EstimateView::rebuildLanes() {
  auto* grid = static_cast<QGridLayout*>(lanes_->layout());
  while (QLayoutItem* it = grid->takeAt(0)) {
    delete it->widget();
    delete it;
  }
  if (ticks_) {
    auto* t = static_cast<QHBoxLayout*>(ticks_->layout());
    while (QLayoutItem* it = t->takeAt(0)) {
      delete it->widget();
      delete it;
    }
    if (to_ > from_)
      for (int i = 0; i < 5; ++i) {
        const qint64 at = from_ + (to_ - from_) * i / 4;
        auto* l = new QLabel(QDateTime::fromMSecsSinceEpoch(at / 1000, zone_).toString(QStringLiteral("HH:mm")), ticks_);
        l->setFont(ui::monoFont(m::kTextXs));
        l->setProperty("muted", true);
        t->addWidget(l, 1);
      }
  }
  int row = 0;
  for (const QString& cam : cameras_) {
    CameraEstimate e;
    e.camera = cam;
    for (const CameraEstimate& c : estimate_.cameras)
      if (c.camera == cam) e = c;
    auto* name = new QLabel(names_.value(cam, cam), lanes_);
    name->setFont(ui::uiFont(m::kTextSm));
    auto* lane = new LaneView(lanes_);
    lane->setObjectName(QStringLiteral("%1-lane-%2").arg(id_).arg(row));
    lane->setFixedHeight(layout_ == Layout::Boxed ? kLaneBoxed : kLaneCard);
    lane->setData(e, from_, to_);
    auto* sum = mutedLabel(status_ == Status::Ready ? laneSummary(e) : QStringLiteral("—"), lanes_, m::kTextXs);
    sum->setObjectName(QStringLiteral("%1-sum-%2").arg(id_).arg(row));
    if (layout_ == Layout::Boxed) {
      name->setFixedWidth(kNameBoxed);
      sum->setFixedWidth(kNameBoxed);
      sum->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
      grid->addWidget(name, row, 0);
      grid->addWidget(lane, row, 1);
      grid->addWidget(sum, row, 2);
    } else {
      auto* left = new QWidget(lanes_);
      left->setFixedWidth(kNameCard - m::kSpaceMd);
      auto* lc = new QVBoxLayout(left);
      lc->setContentsMargins(0, 0, 0, 0);
      lc->setSpacing(0);
      name->setParent(left);
      sum->setParent(left);
      lc->addWidget(name);
      lc->addWidget(sum);
      grid->addWidget(left, row, 0);
      grid->addWidget(lane, row, 1, Qt::AlignVCenter);
    }
    ++row;
  }
}

void EstimateView::setStatus(Status s, const QString& text) {
  status_ = s;
  status_label_->setText(text);
  status_label_->setVisible(!text.isEmpty());
  recalc_->setVisible(s == Status::Failed);
  if (s == Status::Ready) rebuildLanes();
  const QString w = s == Status::Ready ? estimateWarning(estimate_) : QString();
  warn_->setNotice(QStringLiteral("warn"), QStringLiteral("▲"), w);
  warn_->setVisible(!w.isEmpty());
  emit changed();
}

// ── DualProgress ──

DualProgress::DualProgress(QWidget* parent) : QWidget(parent) {
  setFixedHeight(m::kSpaceSm);
  setMinimumWidth(80);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, qOverload<>(&QWidget::update));
}

void DualProgress::setValues(double server, double received, bool failed, bool done) {
  server_ = std::clamp(server, 0.0, 1.0);
  received_ = std::clamp(received, 0.0, 1.0);
  failed_ = failed;
  done_ = done;
  update();
}

QSize DualProgress::sizeHint() const { return {200, height()}; }

void DualProgress::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  const QRectF r = rect();
  const qreal rad = r.height() / 2;
  QPainterPath clip;
  clip.addRoundedRect(r, rad, rad);
  p.setClipPath(clip);
  p.fillRect(r, token(u"rs"));
  p.fillRect(QRectF(r.left(), r.top(), r.width() * server_, r.height()), token(u"acb"));
  p.fillRect(QRectF(r.left(), r.top(), r.width() * received_, r.height()),
             failed_ ? token(u"rec") : done_ ? token(u"ok") : token(u"ac"));
}

// ── TaskRow ──

QPushButton* TaskRow::button(const QString& text, const QString& suffix, const char* kind) {
  QPushButton* b = kind && qstrcmp(kind, "primary") == 0  ? ui::kit::primaryButton(text, this)
                   : kind && qstrcmp(kind, "ghost") == 0  ? ui::kit::ghostButton(text, this)
                   : kind && qstrcmp(kind, "danger") == 0 ? ui::kit::dangerButton(text, this)
                                                          : ui::kit::secondaryButton(text, this);
  ui::kit::setButtonSmall(b);
  b->setObjectName(id_ + suffix);
  return b;
}

TaskRow::TaskRow(ExportTask* task, const QString& id, const QTimeZone& zone, QWidget* parent, Style style)
    : QWidget(parent), task_(task), id_(id), zone_(zone), style_(style) {
  setObjectName(id);
  auto* outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  auto* frame = new QFrame(this);
  frame->setObjectName(id + QStringLiteral("-card"));
  if (style_ == Style::Card) frame->setProperty("card", QStringLiteral("job"));
  outer->addWidget(frame);
  auto* col = new QVBoxLayout(frame);
  const int pad = style_ == Style::Card ? m::kSpaceMd + m::kSpace2xs : 0;
  col->setContentsMargins(pad, pad, pad, pad);
  col->setSpacing(m::kSpaceXs + (style_ == Style::Card ? m::kSpace2xs : 0));

  auto* head = new QHBoxLayout;
  head->setSpacing(m::kSpaceSm);
  title_ = new ElidedLabel(Qt::ElideRight, frame);  // 칸보다 길면 "…"(원문은 툴팁)
  title_->setObjectName(id + QStringLiteral("-title"));
  title_->setFont(ui::uiFont(m::kTextSm, style_ == Style::Card ? QFont::DemiBold : QFont::Normal));
  state_ = new StatusLabel(frame);
  state_->setObjectName(id + QStringLiteral("-state"));
  head->addWidget(title_, 1);
  head->addWidget(state_);
  col->addLayout(head);
  range_ = new QLabel(frame);
  range_->setFont(ui::monoFont(m::kTextXs));
  range_->setProperty("muted", true);
  range_->setVisible(style_ == Style::Card);
  col->addWidget(range_);
  bar_ = new DualProgress(frame);
  bar_->setObjectName(id + QStringLiteral("-bar"));
  bar_->setFixedHeight(style_ == Style::Card ? m::kSpaceSm : m::kSpaceXs + 1);
  col->addWidget(bar_);
  detail_ = new QLabel(frame);
  detail_->setObjectName(id + QStringLiteral("-detail"));
  detail_->setFont(ui::uiFont(m::kTextXs));
  detail_->setProperty(style_ == Style::Card ? "meta" : "muted", true);
  detail_->setWordWrap(true);
  detail_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  col->addWidget(detail_);

  // 노드 전환 — 남은 구간을 노드별로 다시 계산한 결과
  recalc_box_ = new QFrame(frame);
  recalc_box_->setObjectName(id + QStringLiteral("-recalc"));
  recalc_box_->setProperty("card", QStringLiteral("box"));
  auto* rb = new QVBoxLayout(recalc_box_);
  rb->setContentsMargins(m::kSpaceMd, m::kSpaceSm, m::kSpaceMd, m::kSpaceSm);
  recalc_text_ = new QLabel(recalc_box_);
  recalc_text_->setFont(ui::uiFont(m::kTextXs));
  recalc_text_->setTextFormat(Qt::RichText);
  rb->addWidget(recalc_text_);
  col->addWidget(recalc_box_);

  // 확인 줄(취소 · 지우기)
  ask_row_ = new QWidget(frame);
  ask_row_->setObjectName(id + QStringLiteral("-ask"));
  auto* ar = new QHBoxLayout(ask_row_);
  ar->setContentsMargins(0, 0, 0, 0);
  ar->setSpacing(m::kSpaceSm);
  ask_text_ = new StatusLabel(ask_row_);
  ask_text_->setObjectName(id + QStringLiteral("-ask-text"));
  ar->addWidget(ask_text_);
  ask_ok_ = button(QString(), QStringLiteral("-ask-ok"), "danger");
  ask_no_ = button(QStringLiteral("그만두기"), QStringLiteral("-ask-no"), "ghost");
  ask_ok_->setParent(ask_row_);
  ask_no_->setParent(ask_row_);
  ar->addWidget(ask_ok_);
  ar->addWidget(ask_no_);
  ar->addStretch(1);
  col->addWidget(ask_row_);
  connect(ask_no_, &QPushButton::clicked, this, &TaskRow::clearAsk);
  connect(ask_ok_, &QPushButton::clicked, this, [this] {
    const QString what = ask_;
    ask_.clear();
    if (what == QLatin1String("remove")) return emit removeRequested();
    if (task_) task_->cancel();
    refresh();
  });

  btn_row_ = new QWidget(frame);
  auto* btns = new QHBoxLayout(btn_row_);
  btns->setContentsMargins(0, 0, 0, 0);
  btns->setSpacing(m::kSpaceSm);
  auto put = [&](QPushButton* b) {
    b->setParent(btn_row_);
    btns->addWidget(b);
    return b;
  };
  confirm_ = put(button(QStringLiteral("확인 · 이어받기"), QStringLiteral("-confirm"), "primary"));
  pause_ = put(button(QStringLiteral("일시정지"), QStringLiteral("-pause")));
  resume_ = put(button(QStringLiteral("지금 이어받기"), QStringLiteral("-resume")));
  retry_ = put(button(QStringLiteral("다시 시도"), QStringLiteral("-retry")));
  folder_ = put(button(QStringLiteral("폴더 열기"), QStringLiteral("-folder")));
  cancel_ = put(button(QStringLiteral("취소"), QStringLiteral("-cancel")));
  remove_ = put(button(QStringLiteral("지우기"), QStringLiteral("-remove")));
  ledger_ = put(button(QStringLiteral("반출 기록"), QStringLiteral("-ledger"), "ghost"));
  btns->addStretch(1);
  col->addWidget(btn_row_);

  connect(pause_, &QPushButton::clicked, this, [this] {
    if (!task_) return;
    task_->phase() == ExportTask::Phase::Paused ? task_->resume() : task_->pause();
  });
  connect(resume_, &QPushButton::clicked, this, [this] {
    if (task_) task_->resumeNow();
  });
  connect(confirm_, &QPushButton::clicked, this, [this] {
    if (task_) task_->confirmNodeSwitch();
  });
  connect(retry_, &QPushButton::clicked, this, [this] {
    if (task_) task_->retry();
  });
  connect(cancel_, &QPushButton::clicked, this, &TaskRow::askCancel);
  connect(remove_, &QPushButton::clicked, this, &TaskRow::askRemove);
  connect(folder_, &QPushButton::clicked, this, [this] {
    if (task_) QDesktopServices::openUrl(QUrl::fromLocalFile(task_->folder()));
  });
  connect(ledger_, &QPushButton::clicked, this, &TaskRow::ledgerRequested);
  if (task_) connect(task_, &ExportTask::changed, this, &TaskRow::refresh);
  ui::kit::setThemedStyle(this, exportStyle());
  refresh();
}

ExportTask* TaskRow::task() const { return task_.data(); }

void TaskRow::setCameraNames(std::function<QString(const QString&)> names) {
  names_ = std::move(names);
  refresh();
}

void TaskRow::askCancel() {
  if (!task_ || task_->finished()) return;
  ask_ = QStringLiteral("cancel");
  refresh();
}

void TaskRow::askRemove() {
  ask_ = QStringLiteral("remove");
  refresh();
}

void TaskRow::clearAsk() {
  ask_.clear();
  refresh();
}

void TaskRow::refresh() {
  if (!task_) return;
  using P = ExportTask::Phase;
  const P ph = task_->phase();
  const ExportJob& j = task_->job();
  const bool awaiting = j.state == QLatin1String("awaiting_approval") && !task_->finished();
  {
    // 최근 작업 · 대기열 제목: 첫 카메라 이름 · 시작 시각 · 형식
    const ExportRequest& rq = task_->request();
    ExportJob view;
    view.cameras = rq.cameras;
    view.from_us = rq.from_us;
    view.format = formatId(rq.format);
    view.mask = rq.mask;
    const QString first = rq.cameras.isEmpty() ? QString() : names_ ? names_(rq.cameras.first()) : rq.cameras.first();
    title_->setText(jobTitle(view, first, zone_));
    title_->setToolTip(title_->text());
  }
  state_->setText(task_->label(), ph == P::Waiting && awaiting ? QStringLiteral("warn") : QString());
  range_->setText(rangeLabel(task_->request().from_us, task_->request().to_us, zone_));
  const qint64 total = task_->totalBytes();
  const bool server_done = j.state == QLatin1String("ready") || j.state == QLatin1String("partial");
  bar_->setValues(server_done ? 1.0 : j.progress, total > 0 ? double(task_->receivedBytes()) / double(total) : 0, ph == P::Failed,
                  ph == P::Done);
  // 바쁜(받는 중 · 확인을 기다리는) 작업은 테두리를 진하게
  if (style_ == Style::Card) {
    QFrame* frame = findChild<QFrame*>(id_ + QStringLiteral("-card"));
    const bool hot = ph == P::Downloading || ph == P::NodeSwitch || ph == P::Paused || awaiting;
    const QString want = hot ? QStringLiteral("jobhot") : QStringLiteral("job");
    if (frame && frame->property("card").toString() != want) {
      frame->setProperty("card", want);
      ui::kit::repolish(frame);
    }
  }

  QString detail;
  detail_->setToolTip(QString());
  switch (ph) {
    case P::Failed: detail = task_->error(); break;
    case P::Cancelled: detail = QStringLiteral("서버 작업을 지웠습니다 · 받은 파일은 남습니다"); break;
    case P::NodeSwitch:
      detail = QStringLiteral("%1 에서 다시 계산함 · 확인 후 재요청").arg(task_->node().isEmpty() ? QStringLiteral("새 노드") : task_->node());
      break;
    case P::Interrupted:
      detail = QStringLiteral("연결 끊김 · %1초 뒤 %2 부터 이어받기")
                   .arg(qMax(1, task_->resumeDelayMs() / 1000))
                   .arg(sizeLabel(task_->receivedBytes()));
      break;
    case P::Done: {
      // 캔버스: "파일 2개 · 412 MB · SHA-256 일치" — 파일별 해시는 툴팁(길어서 칸을 넘친다)
      QStringList hashes;
      for (const ExportFile& f : j.files)
        if (task_->isVerified(f.n) || task_->folder().isEmpty())
          hashes << QStringLiteral("%1  SHA-256 %2").arg(f.name, f.sha256.isEmpty() ? QStringLiteral("—") : f.sha256);
      detail = QStringLiteral("파일 %1개 · %2 · SHA-256 일치").arg(j.files.size()).arg(sizeLabel(total));
      detail_->setToolTip(hashes.join(QLatin1Char('\n')));
      break;
    }
    default: {
      QStringList parts;
      if (task_->requeued()) {
        // 캔버스 node = 'requeued': "NODE-B 에 재요청함 · 12:41 이후는 A 복구 뒤 따로"
        auto hm = [this](qint64 us) { return QDateTime::fromMSecsSinceEpoch(us / 1000, zone_).toString(QStringLiteral("HH:mm")); };
        const QList<Range>& left = task_->leftOut();
        QString rest;
        if (left.size() == 1 && left.first().first >= task_->request().to_us) {
          rest = QStringLiteral("%1 이후는").arg(hm(left.first().first));
        } else {
          QStringList spans;
          for (const Range& g : left) spans << QStringLiteral("%1–%2").arg(hm(g.first), hm(g.second));
          rest = spans.join(QStringLiteral(", ")) + QStringLiteral(" 은");
        }
        parts << QStringLiteral("%1 에 재요청함").arg(task_->node().isEmpty() ? QStringLiteral("새 노드") : task_->node());
        if (!left.isEmpty()) parts << QStringLiteral("%1 이전 노드 복구 뒤 따로").arg(rest);
      }
      if (awaiting) parts << QStringLiteral("결재를 기다립니다 · 승인되면 준비 시작");
      else if (!server_done && !j.id.isEmpty() && !task_->requeued())
        parts << QStringLiteral("준비 %1% · 준비되는 파일부터 받음").arg(qRound(j.progress * 100));
      if (total > 0) parts << QStringLiteral("받음 %1 / %2").arg(sizeLabel(task_->receivedBytes()), sizeLabel(total));
      if (ph == P::Paused) parts << QStringLiteral("일시정지됨");
      if (ph == P::Downloading) {
        parts << speedLabel(task_->bytesPerSecond());
        const int eta = task_->etaSeconds();
        if (eta >= 0) parts << QStringLiteral("약 %1").arg(durationLabel(qint64(eta) * 1'000'000));
      }
      detail = parts.join(QStringLiteral(" · "));
    }
  }
  detail_->setText(detail);
  detail_->setProperty("tone", ph == P::Failed ? QStringLiteral("bad") : QString());
  ui::kit::repolish(detail_);

  // 노드 전환 다시 계산 결과
  const auto& rc = task_->recalc();
  bool away = false;
  QStringList lines;
  for (const auto& r : rc) {
    away |= !r.on_node;
    const QString span = QStringLiteral("%1–%2").arg(QDateTime::fromMSecsSinceEpoch(r.range.first / 1000, zone_).toString(QStringLiteral("HH:mm")),
                                                     QDateTime::fromMSecsSinceEpoch(r.range.second / 1000, zone_).toString(QStringLiteral("HH:mm")));
    lines << QStringLiteral("<span style=\"color:%1\">%2</span> <span style=\"font-family:monospace\">%3</span> %4")
                 .arg((r.on_node ? ui::ThemeManager::instance().color(u"okt") : ui::ThemeManager::instance().color(u"rect")).name(),
                      r.on_node ? QStringLiteral("✓") : QStringLiteral("✕"), span,
                      r.on_node ? QStringLiteral("%1 에 있음").arg(task_->node()) : QStringLiteral("다른 노드에만 있음"));
  }
  recalc_text_->setText(task_->recalcBusy() ? QStringLiteral("남은 구간 다시 계산 중…") : lines.join(QStringLiteral("<br>")));
  recalc_box_->setVisible(ph == P::NodeSwitch && (task_->recalcBusy() || !lines.isEmpty()));
  confirm_->setText(away ? QStringLiteral("%1 에 있는 구간만 요청").arg(task_->node()) : QStringLiteral("확인 · 이어받기"));

  // 확인 줄
  const bool asking = !ask_.isEmpty();
  if (asking) {
    const bool remove = ask_ == QLatin1String("remove");
    ask_text_->setText(remove ? QStringLiteral("▲ 이 작업 기록을 지울까요?")
                       : awaiting ? QStringLiteral("▲ 결재 요청을 거둘까요?")
                                  : QStringLiteral("▲ 작업을 취소할까요? 받은 파일은 남습니다."));
    ask_ok_->setText(remove ? QStringLiteral("지우기") : awaiting ? QStringLiteral("요청 취소") : QStringLiteral("작업 취소"));
  }
  ask_row_->setVisible(asking);
  btn_row_->setVisible(!asking);

  const bool card = style_ == Style::Card;
  confirm_->setVisible(ph == P::NodeSwitch);
  pause_->setVisible((ph == P::Downloading || ph == P::Paused) || (card && ph == P::Waiting && server_done));
  pause_->setText(ph == P::Paused ? QStringLiteral("계속") : QStringLiteral("일시정지"));
  resume_->setVisible(ph == P::Interrupted);
  retry_->setVisible(ph == P::Failed);
  cancel_->setVisible(card && !task_->finished());
  cancel_->setText(awaiting ? QStringLiteral("요청 취소") : QStringLiteral("취소"));
  remove_->setVisible(card && (ph == P::Failed || ph == P::Cancelled));
  folder_->setVisible(!task_->folder().isEmpty() && task_->verifiedFiles() > 0 && ph == P::Done);
  ledger_->setVisible(task_->finished() && ph == P::Done && !j.id.isEmpty());
  bool any = false;
  for (QPushButton* b : {confirm_, pause_, resume_, retry_, cancel_, remove_, folder_, ledger_}) any |= !b->isHidden();
  btn_row_->setVisible(!asking && any);
}

}  // namespace nvr::client::screens::exporting
