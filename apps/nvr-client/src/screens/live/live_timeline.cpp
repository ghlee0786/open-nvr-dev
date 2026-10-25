#include "screens/live/live_timeline.h"

#include <algorithm>
#include <utility>

#include <QDateTime>
#include <QHBoxLayout>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "layout/layout_model.h"
#include "timeline/recording_index.h"
#include "timeline/timeline_widget.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::live {

namespace {

qint64 nowUs() { return QDateTime::currentMSecsSinceEpoch() * 1000; }

// 이 PC 표준시 오늘 0시(UTC μs)
qint64 todayStartUs() {
  const QDateTime now = QDateTime::currentDateTime();
  return QDateTime(now.date(), QTime(0, 0)).toMSecsSinceEpoch() * 1000;
}

}  // namespace

LiveTimeline::LiveTimeline(net::RestClient* rest, layout::LayoutModel* model, QWidget* parent)
    : QWidget(parent), rest_(rest), model_(model), index_(new timeline::RecordingIndexClient(rest, this)),
      state_(new ui::kit::ScreenState), timeline_(new timeline::TimelineWidget) {
  auto* box = new QVBoxLayout(this);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(0);
  // 머리 줄 — 캔버스 S1 에는 아래 타임라인이 없어 처음에는 이 한 줄만 둔다(그리드가 캔버스 높이를 갖게). 누르면 레인을 편다.
  auto* head = new QWidget;
  head->setObjectName(QStringLiteral("S1-timeline-head"));
  head->setAttribute(Qt::WA_StyledBackground);
  auto* hbox = new QHBoxLayout(head);
  hbox->setContentsMargins(ui::metrics::kSpaceSm, 0, ui::metrics::kSpaceMd, 0);
  hbox->setSpacing(ui::metrics::kSpaceSm);
  toggle_ = new QToolButton(head);
  toggle_->setObjectName(QStringLiteral("S1-timeline-toggle"));
  toggle_->setCheckable(true);
  toggle_->setAutoRaise(true);
  toggle_->setFont(ui::uiFont(ui::metrics::kTextXs));
  toggle_->setFixedHeight(kHeadHeight);
  hbox->addWidget(toggle_);
  hbox->addStretch(1);
  box->addWidget(head);
  ui::kit::setThemedStyle(head, QStringLiteral("#S1-timeline-head { background: {{tb}}; border-top: 1px solid {{ln}}; }"
                                               " #S1-timeline-toggle { color: {{tx3}}; border: none; padding: 0 6px; }"
                                               " #S1-timeline-toggle:hover { color: {{tx}}; }"));
  connect(toggle_, &QToolButton::toggled, this, &LiveTimeline::setExpanded);
  auto* scroll = new QScrollArea;
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll->setWidget(timeline_);
  state_->setObjectName(QStringLiteral("S1-timeline"));
  state_->setContent(scroll);
  box->addWidget(state_);
  // 레인이 많아도 그리드를 덮지 않게 — 눈금 + 배율 줄 + 레인 4개 높이까지
  // 아래로 레인 2개는 늘 보이게(분할기가 그리드 쪽으로 다 주지 않게)
  setExpanded(false);

  timeline_->setScale(timeline::Scale::H1);
  timeline_->setRange(todayStartUs(), todayStartUs() + 24LL * 3600 * 1'000'000);
  timeline_->setPlayhead(nowUs());

  connect(timeline_, &timeline::TimelineWidget::flagActivated, this,
          [this](const timeline::Flag& f) { open({f.camera}, f.at_us); });
  connect(timeline_, &timeline::TimelineWidget::seekRequested, this, [this](qint64 at) { open(shown_, at); });
  connect(state_, &ui::kit::ScreenState::retryRequested, this, &LiveTimeline::refresh);
  connect(model_, &layout::LayoutModel::activeTabChanged, this, &LiveTimeline::refresh);
  connect(model_, &layout::LayoutModel::gridChanged, this, [this](const QString& tab) {
    if (tab == qs(model_->layout().active_tab) && cameras() != shown_) refresh();
  });
  connect(model_, &layout::LayoutModel::replaced, this, &LiveTimeline::refresh);
  refresh_timer_.setInterval(kRefreshMs);
  connect(&refresh_timer_, &QTimer::timeout, this, &LiveTimeline::refresh);
  refresh_timer_.start();
  clock_.setInterval(1000);
  connect(&clock_, &QTimer::timeout, this, &LiveTimeline::tick);
  clock_.start();
}

void LiveTimeline::setExpanded(bool on) {
  expanded_ = on;
  {
    const QSignalBlocker block(toggle_);
    toggle_->setChecked(on);
  }
  toggle_->setText(on ? QStringLiteral("▾ 타임라인") : QStringLiteral("▸ 타임라인"));
  toggle_->setToolTip(on ? QStringLiteral("타임라인 접기") : QStringLiteral("오늘 녹화 · 이벤트 타임라인 펴기"));
  state_->setVisible(on);
  if (on) {
    const int base = kHeadHeight + timeline::TimelineWidget::kRulerHeight + timeline::TimelineWidget::kBottomPad + 8;
    setMinimumHeight(base + timeline::TimelineWidget::kLaneHeight * 3);
    setMaximumHeight(base + timeline::TimelineWidget::kLaneHeight * (kMaxVisibleLanes + 1));
  } else {
    setMinimumHeight(kHeadHeight + 1);
    setMaximumHeight(kHeadHeight + 1);
  }
}

void LiveTimeline::setCameraNames(std::function<QString(const QString&)> name) {
  name_ = std::move(name);
  QList<timeline::Lane> lanes = timeline_->lanes();
  for (timeline::Lane& l : lanes) l.label = name_ ? name_(l.camera) : QString();
  timeline_->setLanes(lanes);
}

QStringList LiveTimeline::cameras() const {
  QStringList out;
  if (const layout::Tab* t = model_->tab(qs(model_->layout().active_tab)))
    for (const layout::Cell& c : t->grid.cells)
      if (c.camera && !out.contains(qs(*c.camera))) out << qs(*c.camera);
  return out;
}

void LiveTimeline::refresh() {
  const quint64 gen = ++gen_;
  shown_ = cameras();
  if (shown_.isEmpty()) {
    timeline_->setLanes({});
    timeline_->setFlags({});
    state_->showEmpty(QStringLiteral("이 탭에 카메라가 없다"), QStringLiteral("카메라를 칸에 놓으면 녹화 구간이 보인다"));
    return;
  }
  if (!rest_) return;
  const qint64 from = timeline_->rangeFrom(), to = timeline_->rangeTo();
  // 화면 폭 1px 보다 짧은 틈은 서버가 이어 붙인다
  const qint64 res_ms = std::max<qint64>(1000, (to - from) / 1000 / std::max(200, timeline_->width()));
  index_->fetch(shown_, from, to, res_ms, [this, gen](const timeline::RecordingIndexClient::Result& r) {
    if (gen != gen_) return;
    if (!ui::kit::applyProbe(state_, r.probe, r.api, {timeline::RecordingIndexClient::endpoint()},
                             QStringLiteral("PLAYBACK")))
      return;
    QList<timeline::Lane> lanes = r.lanes;
    for (timeline::Lane& l : lanes) l.label = name_ ? name_(l.camera) : QString();
    timeline_->setLanes(lanes);
    timeline_->setFlags(r.flags);
    state_->showReady();
  });
}

void LiveTimeline::tick() {
  // 자정을 넘기면 새 날로
  if (nowUs() >= timeline_->rangeTo()) {
    timeline_->setRange(todayStartUs(), todayStartUs() + 24LL * 3600 * 1'000'000);
    refresh();
  }
  timeline_->setPlayhead(nowUs());
}

void LiveTimeline::open(const QStringList& cameras, qint64 at_us) {
  if (cameras.isEmpty() || at_us <= 0) return;
  state_->setProperty("openedAt", at_us);
  emit openRequested(cameras, at_us);
}

}  // namespace nvr::client::screens::live
