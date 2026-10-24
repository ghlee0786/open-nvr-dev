#include "screens/health/diagnostics_page.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QButtonGroup>
#include <QComboBox>
#include <QDateTime>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "screens/health/health_widgets.h"
#include "ui/help_button.h"
#include "ui/kit/buttons.h"
#include "ui/kit/data_table.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/format_time.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/kit/toolbar.h"
#include "ui/metrics.h"
#include "ui/theme.h"
#include "video/live_pipeline.h"

namespace nvr::client::screens::health {

namespace m = ui::metrics;
using nlohmann::json;
using ui::kit::SectionHeader;

namespace {

enum AttemptColumn { ColNo, ColTime, ColPath, ColResult, ColStage, ColCause, ColKeyframe, ColAttemptCount };
enum LatencyColumn { LatName, LatP50, LatP99, LatGoal, LatVerdict, LatCount };

QColor token(const char* name) { return ui::ThemeManager::instance().color(QString::fromLatin1(name)); }

QString toneToken(Tone t) {
  switch (t) {
    case Tone::Ok: return QStringLiteral("okt");
    case Tone::Warn: return QStringLiteral("evt");
    case Tone::Bad: return QStringLiteral("rect");
    case Tone::Muted: return QStringLiteral("tx4");
    case Tone::Normal: break;
  }
  return QStringLiteral("tx");
}

Tone resultTone(AttemptResult r) {
  switch (r) {
    case AttemptResult::Success: return Tone::Ok;
    case AttemptResult::Failed: return Tone::Bad;
    case AttemptResult::Dropped: return Tone::Warn;
    default: return Tone::Muted;
  }
}

Tone verdictTone(Verdict v) {
  switch (v) {
    case Verdict::Ok: return Tone::Ok;
    case Verdict::Over: return Tone::Warn;
    default: return Tone::Muted;
  }
}

QStandardItem* cell(const QString& text, Tone tone = Tone::Normal) {
  auto* it = new QStandardItem(text);
  if (tone != Tone::Normal) it->setForeground(ui::ThemeManager::instance().color(toneToken(tone)));
  return it;
}

const QString kDiagPath = QStringLiteral("GET /api/v1/cameras/{id}/diagnostics");

}  // namespace

// ---------------------------------------------------------------- 단계 워터폴

// 같은 ms 축으로 그린 단계 막대. 생략한 단계는 점선 틀 + "생략", 실패한 단계는 rec.
class WaterfallChart : public QWidget {
 public:
  explicit WaterfallChart(QWidget* parent) : QWidget(parent) {
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] { update(); });
  }
  void setBars(std::vector<WaterfallBar> bars) {
    bars_ = std::move(bars);
    setFixedHeight(kAxis + kRowH * std::max<int>(1, static_cast<int>(bars_.size())));
    update();
  }
  void setScale(qint64 max_ms) {
    max_ms_ = std::max<qint64>(200, ((max_ms + 199) / 200) * 200);
    update();
  }
  qint64 scale() const { return max_ms_; }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QFont small = ui::uiFont(m::kTextXs);
    ui::setTabularNumbers(small);
    p.setFont(small);
    const int x0 = kLabelW, x1 = width() - kRightPad;
    const double per_ms = double(x1 - x0) / double(max_ms_);
    // 눈금 5칸
    for (int i = 0; i <= 4; ++i) {
      const int x = x0 + int((x1 - x0) * i / 4.0);
      p.setPen(token("ln"));
      p.drawLine(x, kAxis - 2, x, height());
      p.setPen(token("tx3"));
      const QString t = QString::number(max_ms_ * i / 4) + (i == 4 ? QStringLiteral(" ms") : QString());
      p.drawText(QRect(x - 40, 0, 80, kAxis - 4), Qt::AlignCenter, t);
    }
    for (size_t i = 0; i < bars_.size(); ++i) {
      const WaterfallBar& b = bars_[i];
      const int y = kAxis + int(i) * kRowH;
      p.setPen(token("ln"));
      p.drawLine(0, y + kRowH - 1, width(), y + kRowH - 1);
      p.setPen(token("tx2"));
      p.drawText(QRect(0, y, kLabelW - 8, kRowH), Qt::AlignVCenter | Qt::AlignLeft, b.stage);
      const double bx = x0 + b.start_ms * per_ms;
      QRectF bar(bx, y + 7, std::max(4.0, b.dur_ms * per_ms), kRowH - 14);
      QString label;
      if (b.skipped) {
        bar.setWidth(28);
        p.setPen(QPen(token("ln3"), 1, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(bar, 3, 3);
        label = QStringLiteral("생략");
      } else {
        p.setPen(Qt::NoPen);
        p.setBrush(token(b.failed ? "rec" : "lane"));
        p.drawRoundedRect(bar, 3, 3);
        label = (b.failed ? QStringLiteral("✕ ") : QString()) + QStringLiteral("%1 ms").arg(b.dur_ms);
      }
      p.setPen(token(b.failed ? "rect" : "tx2"));
      p.drawText(QRectF(bar.right() + 6, y, 120, kRowH), Qt::AlignVCenter | Qt::AlignLeft, label);
    }
  }

 private:
  static constexpr int kAxis = 20, kRowH = 25, kLabelW = 130, kRightPad = 56;
  std::vector<WaterfallBar> bars_;
  qint64 max_ms_ = 800;
};

class WaterfallCard : public Card {
 public:
  WaterfallCard(const QString& object_name, QWidget* parent) : Card(parent) {
    setObjectName(object_name);
    auto* head = new QHBoxLayout;
    head->setSpacing(m::kSpaceMd);
    title_ = new QLabel(this);
    title_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
    sub_ = mutedLabel(QString(), this);
    sub_->setFont(ui::uiFont(m::kTextSm));
    total_ = new QLabel(this);
    total_->setObjectName(object_name + QStringLiteral("-total"));
    QFont f = ui::uiFont(m::kTextMd, QFont::DemiBold);
    ui::setTabularNumbers(f);
    total_->setFont(f);
    head->addWidget(title_);
    head->addWidget(sub_);
    head->addStretch();
    head->addWidget(total_);
    box()->addLayout(head);
    chart_ = new WaterfallChart(this);
    box()->addWidget(chart_);
    empty_ = mutedLabel(QString(), this);
    box()->addWidget(empty_);
    box()->addStretch();
  }

  // a 가 없으면 empty_text 만
  void set(const Attempt* a, const QString& title, const QString& empty_text) {
    if (!a) {
      title_->setText(title);
      sub_->clear();
      total_->clear();
      chart_->hide();
      empty_->setText(empty_text);
      empty_->show();
      bars_.clear();
      return;
    }
    bars_ = waterfall(*a);
    title_->setText(QStringLiteral("#%1 %2").arg(a->number).arg(title));
    sub_->setText(summarizeAttempt(*a, false).path);
    total_->setText(QStringLiteral("%1 ms").arg(waterfallTotalMs(bars_)));
    chart_->setBars(bars_);
    chart_->show();
    empty_->hide();
  }
  qint64 totalMs() const { return waterfallTotalMs(bars_); }
  void setScale(qint64 ms) { chart_->setScale(ms); }

 private:
  QLabel* title_;
  QLabel* sub_;
  QLabel* total_;
  QLabel* empty_;
  WaterfallChart* chart_;
  std::vector<WaterfallBar> bars_;
};

// ---------------------------------------------------------------- 화면

DiagnosticsPage::DiagnosticsPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S7"));
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildHead());

  stack_ = new QStackedWidget;
  conn_page_ = buildConnection();
  lat_page_ = buildLatency();
  closed_page_ = buildLiveClosed();
  stack_->addWidget(conn_page_);
  stack_->addWidget(lat_page_);
  stack_->addWidget(closed_page_);
  state_ = new ui::kit::ScreenState(stack_, this);
  state_->setObjectName(QStringLiteral("S7-state"));
  connect(state_, &ui::kit::ScreenState::retryRequested, this, &DiagnosticsPage::reload);
  col->addWidget(state_, 1);

  refresh_ = new QTimer(this);
  refresh_->setInterval(deps_.refresh_ms);
  connect(refresh_, &QTimer::timeout, this, &DiagnosticsPage::reload);
  lat_timer_ = new QTimer(this);
  lat_timer_->setInterval(deps_.latency_ms);
  connect(lat_timer_, &QTimer::timeout, this, &DiagnosticsPage::refreshLatency);
  // 표 글자색은 항목에 박혀 있으므로 테마가 바뀌면 다시 채운다
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] {
    refreshAttempts();
    refreshLatency();
  });

  ui::kit::setThemedStyle(this, healthStyle() + QStringLiteral(" #S7-head { background: {{tb}}; border-bottom: 1px solid {{ln}}; }"));
  setView(View::Connection);
}

QWidget* DiagnosticsPage::buildHead() {
  auto* head = new QWidget(this);
  head->setObjectName(QStringLiteral("S7-head"));
  head->setAttribute(Qt::WA_StyledBackground);
  head->setFixedHeight(48);
  auto* row = new QHBoxLayout(head);
  row->setContentsMargins(m::kSpaceXl, 0, m::kSpaceXl, 0);
  row->setSpacing(m::kSpaceMd);
  auto* title = new QLabel(QStringLiteral("스트림 진단"), head);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  row->addWidget(title);
  row->addWidget(new ui::HelpButton(
      QStringLiteral("S7 스트림 진단 · 지연 측정"),
      QStringLiteral("카메라 한 대의 서버 연결 상태 · 연결 단계별 시간 · 최근 연결 시도와, 이 PC 에서 보고 있는 라이브 영상의 "
                     "프레임 지연을 봅니다."),
      QStringLiteral("필요 권한: camera.manage. 연결 보기는 서버가 5초마다 새로 알려 줍니다. 라이브 타일을 오른쪽 클릭해 "
                     "[스트림 진단]으로도 열 수 있습니다. 서버: %1")
          .arg(kDiagPath),
      head));
  auto* cam_label = mutedLabel(QStringLiteral("카메라"), head);
  row->addSpacing(m::kSpaceMd);
  row->addWidget(cam_label);
  camera_box_ = new QComboBox(head);
  camera_box_->setObjectName(QStringLiteral("S7-01-camera"));
  camera_box_->setMinimumWidth(260);
  cam_label->setBuddy(camera_box_);
  connect(camera_box_, &QComboBox::currentIndexChanged, this, [this](int i) {
    if (i < 0) return;
    const QString id = camera_box_->itemData(i).toString();
    if (id == camera_) return;
    camera_ = id;
    has_diag_ = false;
    reload();
    refreshLatency();
  });
  row->addWidget(camera_box_);

  channel_group_ = new QButtonGroup(this);
  auto* rec = segButton(QStringLiteral("녹화 · 메인"), QStringLiteral("S7-01-record"), head);
  auto* live = segButton(QStringLiteral("라이브 · 서브"), QStringLiteral("S7-01-live"), head);
  channel_group_->addButton(rec, static_cast<int>(Channel::Record));
  channel_group_->addButton(live, static_cast<int>(Channel::Live));
  rec->setChecked(true);
  connect(channel_group_, &QButtonGroup::idClicked, this, [this](int id) { setChannel(static_cast<Channel>(id)); });
  row->addWidget(rec);
  row->addWidget(live);
  row->addStretch();

  view_group_ = new QButtonGroup(this);
  auto* conn = segButton(QStringLiteral("연결"), QStringLiteral("S7-tab-conn"), head);
  auto* lat = segButton(QStringLiteral("지연"), QStringLiteral("S7-tab-lat"), head);
  view_group_->addButton(conn, static_cast<int>(View::Connection));
  view_group_->addButton(lat, static_cast<int>(View::Latency));
  conn->setChecked(true);
  connect(view_group_, &QButtonGroup::idClicked, this, [this](int id) { setView(static_cast<View>(id)); });
  row->addWidget(conn);
  row->addWidget(lat);
  updated_ = mutedLabel(QStringLiteral("갱신 —"), head);
  updated_->setObjectName(QStringLiteral("S7-updated"));
  row->addWidget(updated_);
  auto* exp = ui::kit::secondaryButton(QStringLiteral("로그 내보내기"), head);
  exp->setObjectName(QStringLiteral("S7-export"));
  exp->setEnabled(false);
  exp->setToolTip(QStringLiteral("서버 준비 중 — GET /api/v1/cameras/{id}/diagnostics/log"));
  row->addWidget(exp);
  return head;
}

QWidget* DiagnosticsPage::buildConnection() {
  auto* scroll = new QScrollArea;
  scroll->setObjectName(QStringLiteral("S7-conn"));
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  auto* body = new QWidget;
  auto* col = new QVBoxLayout(body);
  col->setContentsMargins(m::kSpaceXl, m::kSpaceLg, m::kSpaceXl, m::kSpaceXl);
  col->setSpacing(m::kSpaceLg);

  // S7-02 현재 상태 6지표
  auto* now_head = new SectionHeader(QStringLiteral("현재 상태"), SectionHeader::Level::Group, body);
  now_head->setHelp(QStringLiteral("S7-02 현재 상태"),
                    QStringLiteral("고른 채널의 서버 쪽 연결 상태 · 최근 1초 남짓의 비트레이트와 fps · 누적 RTP 손실 · 카메라 시계 "
                                   "차이입니다."),
                    QStringLiteral("카메라 시계 차이(RTCP SR)는 진단에만 씁니다 — 녹화 시각은 서버 시계 기준입니다. 2초를 넘으면 "
                                   "시스템 상태에 경보가 뜹니다. 녹화 큐 · GOP 은 서버 준비 중입니다."));
  col->addWidget(now_head);
  auto* grid = new QHBoxLayout;
  grid->setSpacing(m::kSpaceMd);
  const std::pair<const char*, QString> keys[] = {
      {"state", QStringLiteral("상태")},      {"bitrate", QStringLiteral("비트레이트")},
      {"fps", QStringLiteral("fps · GOP")},  {"loss", QStringLiteral("패킷 손실")},
      {"skew", QStringLiteral("시각 동기")}, {"queue", QStringLiteral("녹화 큐")}};
  for (const auto& [id, name] : keys) {
    auto* c = new StatCard(name, QStringLiteral("S7-02-%1").arg(QLatin1String(id)), body);
    stats_.push_back(c);
    grid->addWidget(c, 1);
  }
  col->addLayout(grid);

  // S7-03 연결 단계
  auto* wf_head = new SectionHeader(QStringLiteral("연결 단계"), SectionHeader::Level::Group, body);
  wf_head->setHelp(QStringLiteral("S7-03 연결 단계"),
                   QStringLiteral("마지막 일반 연결과 마지막 빠른 재연결을 같은 ms 축으로 나란히 놓습니다."),
                   QStringLiteral("빠른 재연결은 지난 연결의 캐시(SDP · 인증)로 OPTIONS · DESCRIBE 를 건너뜁니다. 건너뛴 단계는 "
                                  "점선 '생략'. 막대는 앞 단계가 끝난 때부터 그 단계가 끝난 때까지입니다."));
  col->addWidget(wf_head);
  auto* wf = new QHBoxLayout;
  wf->setSpacing(m::kSpaceLg);
  full_ = new WaterfallCard(QStringLiteral("S7-03-full"), body);
  fast_ = new WaterfallCard(QStringLiteral("S7-03-fast"), body);
  wf->addWidget(full_, 1);
  wf->addWidget(fast_, 1);
  col->addLayout(wf);

  // S7-04 권고 — GOP 측정 · 카메라 설정 쓰기가 서버에 없다
  auto* advice = new ui::kit::ScreenState(nullptr, body);
  advice->setObjectName(QStringLiteral("S7-04-state"));
  advice->showServerPending({QStringLiteral("GET /api/v1/cameras/{id}/diagnostics 의 gop · advice"),
                             QStringLiteral("PUT /api/v1/cameras/{id}/encoder (ONVIF SetVideoEncoderConfiguration)")});
  advice->setMaximumHeight(110);
  auto* advice_box = new QHBoxLayout;
  auto* advice_title = new QLabel(QStringLiteral("▲ 권고"), body);
  advice_title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  advice_box->addWidget(advice_title, 0, Qt::AlignTop);
  advice_box->addWidget(advice, 1);
  auto* advice_frame = new QFrame(body);
  advice_frame->setObjectName(QStringLiteral("S7-04"));
  advice_frame->setProperty("band", QStringLiteral("warn"));
  advice_frame->setLayout(advice_box);
  advice_box->setContentsMargins(m::kSpaceLg, m::kSpaceSm, m::kSpaceLg, m::kSpaceSm);
  col->addWidget(advice_frame);

  // S7-05 시도 기록
  auto* att = new Card(body);
  att->setObjectName(QStringLiteral("S7-05-card"));
  att->box()->setContentsMargins(0, m::kSpaceMd, 0, m::kSpaceSm);
  auto* att_head = new QHBoxLayout;
  att_head->setContentsMargins(m::kSpaceLg, 0, m::kSpaceLg, 0);
  att_head->setSpacing(m::kSpaceMd);
  auto* att_title = new QLabel(QStringLiteral("시도 기록"), att);
  att_title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  att_head->addWidget(att_title);
  attempts_count_ = mutedLabel(QStringLiteral("최근 0회"), att);
  attempts_count_->setObjectName(QStringLiteral("S7-05-count"));
  att_head->addWidget(attempts_count_);
  att_head->addWidget(new ui::HelpButton(
      QStringLiteral("S7-05 시도 기록"),
      QStringLiteral("서버가 이 채널에 연결을 시도한 최근 기록(최대 50회)입니다. 새 시도가 위에 옵니다."),
      QStringLiteral("결과: ✓ 성공 · ✕ 실패(STREAMING 전에 멈춤) · ▲ 끊김(STREAMING 뒤 끊김) · ○ 진행 중. 멈춘 단계 · 원인은 서버가 "
                     "남긴 그대로입니다. 끊김 뒤 녹화 공백은 시스템 상태의 녹화 무결성에서 봅니다."),
      att));
  att_head->addStretch();
  filter_group_ = new QButtonGroup(this);
  auto* all = segButton(QStringLiteral("전체"), QStringLiteral("S7-05-all"), att);
  auto* bad = segButton(QStringLiteral("실패 · 끊김"), QStringLiteral("S7-05-bad"), att);
  filter_group_->addButton(all, 0);
  filter_group_->addButton(bad, 1);
  all->setChecked(true);
  connect(filter_group_, &QButtonGroup::idClicked, this, [this](int id) { setBadOnly(id == 1); });
  att_head->addWidget(all);
  att_head->addWidget(bad);
  att->box()->addLayout(att_head);

  attempts_model_ = new QStandardItemModel(0, ColAttemptCount, this);
  attempts_model_->setHorizontalHeaderLabels({QStringLiteral("#"), QStringLiteral("시각"), QStringLiteral("경로"),
                                              QStringLiteral("결과"), QStringLiteral("멈춘 단계"), QStringLiteral("원인"),
                                              QStringLiteral("첫 I-frame")});
  attempts_ = new ui::kit::DataTable(att);
  attempts_->setObjectName(QStringLiteral("S7-05"));
  attempts_->setModel(attempts_model_);
  attempts_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  attempts_->setNumericColumn(ColNo);
  attempts_->setNumericColumn(ColKeyframe);
  attempts_->horizontalHeader()->resizeSection(ColNo, 50);
  attempts_->horizontalHeader()->resizeSection(ColTime, 130);
  attempts_->horizontalHeader()->resizeSection(ColPath, 110);
  attempts_->horizontalHeader()->resizeSection(ColStage, 130);
  attempts_->horizontalHeader()->resizeSection(ColCause, 320);
  attempts_->horizontalHeader()->setStretchLastSection(true);
  attempts_->setMinimumHeight(220);
  att->box()->addWidget(attempts_, 1);
  auto* foot = new QHBoxLayout;
  foot->setContentsMargins(m::kSpaceLg, 0, m::kSpaceLg, 0);
  drop_note_ = mutedLabel(QString(), att);
  drop_note_->setObjectName(QStringLiteral("S7-05-drop"));
  integrity_link_ = ui::kit::ghostButton(QStringLiteral("녹화 무결성 보기"), att);
  integrity_link_->setObjectName(QStringLiteral("S7-05-integrity"));
  connect(integrity_link_, &QPushButton::clicked, this,
          [this] { emit intentRequested(QStringLiteral("system.health"), {}); });
  foot->addWidget(drop_note_);
  foot->addWidget(integrity_link_);
  foot->addStretch();
  att->box()->addLayout(foot);
  col->addWidget(att, 1);

  scroll->setWidget(body);
  return scroll;
}

QWidget* DiagnosticsPage::buildLatency() {
  auto* scroll = new QScrollArea;
  scroll->setObjectName(QStringLiteral("S7-lat"));
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  auto* body = new QWidget;
  auto* col = new QVBoxLayout(body);
  col->setContentsMargins(m::kSpaceXl, m::kSpaceLg, m::kSpaceXl, m::kSpaceXl);
  col->setSpacing(m::kSpaceLg);

  auto* head = new QHBoxLayout;
  head->setSpacing(m::kSpaceMd);
  auto* title = new QLabel(QStringLiteral("프레임 지연"), body);
  title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  head->addWidget(title);
  head->addWidget(new ui::HelpButton(
      QStringLiteral("S7-06 프레임 지연"),
      QStringLiteral("프레임마다 서버 수신 rx_us · 서버 송신 tx_us 시각 도장을 받고, 이 PC 가 수신 · 디코딩 · 표시 시각을 더해 "
                     "구간별 분포를 냅니다."),
      QStringLiteral("대상: 이 PC 에서 지금 보고 있는 이 카메라의 라이브 타일(최근 300 프레임). 같은 카메라를 여러 타일에 띄웠으면 "
                     "표본이 가장 많은 타일입니다. 라이브 타일 위에 같은 값을 띄우려면 Ctrl+Shift+I. 서버와 PC 는 시계가 "
                     "달라 네트워크 · 시스템 추가 지연은 오프셋 보정이 생기면 채웁니다."),
      body));
  samples_ = new QLabel(QStringLiteral("측정 프레임 0"), body);
  samples_->setObjectName(QStringLiteral("S7-06-samples"));
  ui::kit::setThemedStyle(samples_, QStringLiteral("QLabel { color: {{tx2}}; border: 1px solid {{ln2}}; border-radius: 10px; "
                                                   "padding: 1px 9px; }"));
  head->addWidget(samples_);
  head->addStretch();
  auto* reset = ui::kit::ghostButton(QStringLiteral("측정 초기화"), body);
  reset->setObjectName(QStringLiteral("S7-06-reset"));
  reset->setEnabled(false);
  reset->setToolTip(QStringLiteral("준비 중 — 지금은 파이프라인 통계를 읽기만 합니다(최근 300 프레임 창)"));
  head->addWidget(reset);
  col->addLayout(head);

  auto* content = new QWidget;
  auto* ccol = new QVBoxLayout(content);
  ccol->setContentsMargins(0, 0, 0, 0);
  ccol->setSpacing(m::kSpaceLg);
  auto* cards = new QHBoxLayout;
  cards->setSpacing(m::kSpaceMd);
  const std::pair<const char*, QString> keys[] = {{"server", QStringLiteral("서버 내부 · p99")},
                                                  {"pc", QStringLiteral("PC 수신 → 표시 · p99")},
                                                  {"system", QStringLiteral("시스템 추가 지연")},
                                                  {"render", QStringLiteral("표시 · 디코더")}};
  for (const auto& [id, name] : keys) {
    auto* c = new StatCard(name, QStringLiteral("S7-06-%1").arg(QLatin1String(id)), content);
    lat_cards_.push_back(c);
    cards->addWidget(c, 1);
  }
  ccol->addLayout(cards);

  auto* row = new QHBoxLayout;
  row->setSpacing(m::kSpaceLg);
  auto* table_card = new Card(content);
  table_card->box()->setContentsMargins(0, m::kSpaceMd, 0, 0);
  auto* th = new SectionHeader(QStringLiteral("구간별 분포 · ms"), SectionHeader::Level::Group, table_card);
  th->setContentsMargins(m::kSpaceLg, 0, m::kSpaceLg, 0);
  th->setHelp(QStringLiteral("구간 나누기"),
              QStringLiteral("서버 내부 = rx_us → tx_us. 네트워크 = tx_us → PC 수신. 나머지는 이 PC 안의 구간입니다."),
              QStringLiteral("목표(LAN · 1080p30 · H.264 · HW 디코딩): 서버 내부 p99 15 ms 미만, PC 수신 → 표시 p95 40 ms 미만, "
                             "시스템 추가 지연 p95 60 ms 미만. 통계는 p50 · p99 만 있어 p95 목표는 p99 가 목표 안이면 ✓, p50 이 "
                             "넘으면 ▲, 그 사이는 ○ 판정 보류입니다. 합계 줄은 프레임마다 더한 값의 분위수라 위 줄들의 합과 다릅니다."));
  table_card->box()->addWidget(th);
  lat_model_ = new QStandardItemModel(0, LatCount, this);
  lat_model_->setHorizontalHeaderLabels({QStringLiteral("구간"), QStringLiteral("p50"), QStringLiteral("p99"),
                                         QStringLiteral("목표"), QStringLiteral("판정")});
  auto* table = new ui::kit::DataTable(table_card);
  table->setObjectName(QStringLiteral("S7-06"));
  table->setModel(lat_model_);
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table->setNumericColumn(LatP50);
  table->setNumericColumn(LatP99);
  table->horizontalHeader()->resizeSection(LatName, 260);
  table->horizontalHeader()->setStretchLastSection(true);
  table->setMinimumHeight(7 * m::kRow + m::kRow + 4);
  table_card->box()->addWidget(table, 1);
  row->addWidget(table_card, 3);

  auto* hist = new Card(content);
  hist->setObjectName(QStringLiteral("S7-06-hist"));
  auto* hh = new SectionHeader(QStringLiteral("시스템 추가 지연 분포"), SectionHeader::Level::Group, hist);
  hist->box()->addWidget(hh);
  auto* hist_state = new ui::kit::ScreenState(nullptr, hist);
  hist_state->setObjectName(QStringLiteral("S7-06-hist-state"));
  hist_state->showEmpty(QStringLiteral("프레임별 분포는 아직 읽을 수 없습니다"),
                        QStringLiteral("지금은 파이프라인이 구간별 p50 · p99 만 공개합니다."));
  hist->box()->addWidget(hist_state, 1);
  row->addWidget(hist, 2);
  ccol->addLayout(row);
  ccol->addStretch();

  lat_state_ = new ui::kit::ScreenState(content, body);
  lat_state_->setObjectName(QStringLiteral("S7-06-state"));
  col->addWidget(lat_state_, 1);
  scroll->setWidget(body);
  return scroll;
}

QWidget* DiagnosticsPage::buildLiveClosed() {
  auto* page = new QWidget;
  page->setObjectName(QStringLiteral("S7-01-closed"));
  auto* col = new QVBoxLayout(page);
  col->setAlignment(Qt::AlignCenter);
  col->setSpacing(m::kSpaceMd);
  auto* title = new QLabel(QStringLiteral("○ 라이브 채널 닫힘"), page);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  title->setAlignment(Qt::AlignCenter);
  col->addWidget(title);
  closed_detail_ = mutedLabel(QString(), page);
  closed_detail_->setObjectName(QStringLiteral("S7-01-closed-detail"));
  closed_detail_->setAlignment(Qt::AlignCenter);
  col->addWidget(closed_detail_);
  auto* test = ui::kit::secondaryButton(QStringLiteral("시험 연결 열기"), page);
  test->setObjectName(QStringLiteral("S7-01-test"));
  test->setEnabled(false);
  test->setToolTip(QStringLiteral("서버 준비 중 — POST /api/v1/cameras/{id}/diagnostics/live-test(30초)"));
  col->addWidget(test, 0, Qt::AlignCenter);
  return page;
}

void DiagnosticsPage::refreshCameras() {
  if (!deps_.rest) return;
  QPointer<DiagnosticsPage> self(this);
  deps_.rest->get(QStringLiteral("/api/v1/cameras"), [self](net::ApiResult r) {
    if (!self || !r.ok || !r.body.is_array()) return;
    const QString keep = self->wanted_.isEmpty() ? self->camera_ : self->wanted_;
    {
      const QSignalBlocker block(self->camera_box_);
      self->camera_box_->clear();
      self->names_.clear();
      for (const json& c : r.body) {
        if (!c.is_object() || !c.contains("id") || !c["id"].is_string()) continue;
        const QString id = qs(c["id"].get<std::string>());
        const QString name = c.contains("name") && c["name"].is_string() ? qs(c["name"].get<std::string>()) : QString();
        self->names_[id] = name;
        self->camera_box_->addItem(name.isEmpty() ? id : name, id);
      }
    }
    self->wanted_.clear();
    const int i = self->camera_box_->findData(keep);
    if (self->camera_box_->count() == 0) {
      self->camera_.clear();
      self->state_->showEmpty(QStringLiteral("등록된 카메라가 없습니다"),
                              QStringLiteral("카메라 검색에서 카메라를 등록하면 여기서 연결을 진단합니다."));
      return;
    }
    self->camera_box_->setCurrentIndex(i >= 0 ? i : 0);
    const QString id = self->camera_box_->currentData().toString();
    if (id != self->camera_ || !self->has_diag_) {
      self->camera_ = id;
      self->has_diag_ = false;
      self->reload();
      self->refreshLatency();
    }
  });
}

void DiagnosticsPage::setCamera(const QString& camera) {
  const int i = camera_box_->findData(camera);
  if (i < 0) {
    // 목록이 아직 없거나 새 카메라 — 목록을 받은 뒤 고른다
    wanted_ = camera;
    refreshCameras();
    return;
  }
  if (camera_box_->currentIndex() == i && camera_ == camera) {
    reload();
    return;
  }
  camera_box_->setCurrentIndex(i);
}

void DiagnosticsPage::setChannel(Channel ch) {
  channel_ = ch;
  if (QAbstractButton* b = channel_group_->button(static_cast<int>(ch))) b->setChecked(true);
  applyDiag();
}

void DiagnosticsPage::setView(View v) {
  view_ = v;
  if (QAbstractButton* b = view_group_->button(static_cast<int>(v))) b->setChecked(true);
  if (v == View::Latency) refreshLatency();
  applyDiag();
  if (isVisible() && v == View::Latency) lat_timer_->start();
  else lat_timer_->stop();
}

void DiagnosticsPage::setBadOnly(bool bad) {
  bad_only_ = bad;
  if (QAbstractButton* b = filter_group_->button(bad ? 1 : 0)) b->setChecked(true);
  refreshAttempts();
}

void DiagnosticsPage::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  refresh_->start();
  if (view_ == View::Latency) lat_timer_->start();
}

void DiagnosticsPage::hideEvent(QHideEvent* event) {
  QWidget::hideEvent(event);
  refresh_->stop();
  lat_timer_->stop();
}

void DiagnosticsPage::reload() {
  if (!deps_.rest || camera_.isEmpty()) return;
  if (!has_diag_) state_->showLoading();
  const quint64 gen = ++gen_;
  const QString cam = camera_;
  QPointer<DiagnosticsPage> self(this);
  const QString path =
      QStringLiteral("/api/v1/cameras/%1/diagnostics").arg(QString::fromLatin1(QUrl::toPercentEncoding(cam)));
  deps_.rest->get(path, [self, gen, cam](net::ApiResult r) {
    if (!self || gen != self->gen_ || cam != self->camera_) return;
    const ui::kit::Probe probe = ui::kit::classifyProbe(r);
    if (!ui::kit::applyProbe(self->state_, probe, r, {kDiagPath}, QStringLiteral("camera.manage"))) return;
    self->diag_ = diagnosticsFromJson(r.body);
    self->has_diag_ = true;
    self->updated_->setText(QStringLiteral("갱신 ") + ui::kit::formatTime(QDateTime::currentMSecsSinceEpoch() * 1000,
                                                                          ui::kit::TimeFormat::Time, self->deps_.zone));
    self->state_->showReady();
    self->applyDiag();
  });
}

const ChannelDiag& DiagnosticsPage::current() const { return channel_ == Channel::Record ? diag_.record : diag_.live; }

void DiagnosticsPage::applyDiag() {
  const ChannelDiag& ch = current();
  const bool closed = has_diag_ && channel_ == Channel::Live && ch.state == QLatin1String("idle");
  stack_->setCurrentWidget(closed ? closed_page_ : view_ == View::Latency ? lat_page_ : conn_page_);
  if (closed) {
    const qint64 last = ch.attempts.empty() ? 0 : ch.attempts.back().started_us;
    closed_detail_->setText(QStringLiteral("이 채널을 보는 라이브가 없습니다 · 마지막 연결 %1")
                                .arg(last > 0 ? ui::kit::formatTime(last, ui::kit::TimeFormat::Time, deps_.zone)
                                              : QStringLiteral("없음")));
  }
  if (!has_diag_) return;

  // S7-02
  const std::vector<AttemptRow> rows = [&] {
    std::vector<AttemptRow> out;
    for (size_t i = 0; i < ch.attempts.size(); ++i) out.push_back(summarizeAttempt(ch.attempts[i], i + 1 == ch.attempts.size()));
    return out;
  }();
  const QString state = ch.state;
  if (state == QLatin1String("streaming")) {
    qint64 since = 0;
    for (auto it = rows.rbegin(); it != rows.rend(); ++it)
      if (it->result == AttemptResult::Success) {
        since = it->started_us;
        break;
      }
    stats_[0]->set(QStringLiteral("✓ STREAMING"),
                   since > 0 ? ui::kit::formatTime(since, ui::kit::TimeFormat::Time, deps_.zone) + QStringLiteral(" 부터")
                             : QString(),
                   Tone::Ok);
  } else if (state == QLatin1String("backoff")) {
    stats_[0]->set(QStringLiteral("✕ 재시도 대기"), rows.empty() ? QString() : rows.back().cause, Tone::Bad);
  } else if (state == QLatin1String("connecting")) {
    stats_[0]->set(QStringLiteral("○ 연결 중"), rows.empty() ? QString() : rows.back().stopped_stage, Tone::Normal);
  } else {
    stats_[0]->set(QStringLiteral("○ 닫힘"), QStringLiteral("이 채널을 열지 않았습니다"), Tone::Muted);
  }
  stats_[1]->set(bitrateText(ch.bitrate_kbps), QStringLiteral("최근 1초 남짓"));
  stats_[2]->set(QStringLiteral("%1 · —").arg(ch.fps, 0, 'f', 1), QStringLiteral("GOP 은 서버 준비 중"));
  stats_[3]->set(QStringLiteral("%1개").arg(ch.lost), QStringLiteral("누적 RTP 손실 · 지터 %1 ms").arg(ch.jitter_ms, 0, 'f', 1),
                 ch.lost > 0 ? Tone::Warn : Tone::Normal);
  if (ch.clock_skew_ms) {
    const bool warn = std::llabs(*ch.clock_skew_ms) > kSkewWarnMs;
    stats_[4]->set((warn ? QStringLiteral("▲ ") : QString()) + skewText(*ch.clock_skew_ms),
                   QStringLiteral("카메라 시계 · 진단용"), warn ? Tone::Warn : Tone::Normal);
  } else {
    stats_[4]->set(QStringLiteral("—"), QStringLiteral("카메라가 RTCP SR 을 보내지 않음"), Tone::Muted);
  }
  stats_[5]->set(QStringLiteral("—"), QStringLiteral("서버 준비 중"), Tone::Muted);

  // S7-03 — 같은 축
  full_->set(latestAttempt(ch, false), QStringLiteral("일반 연결"), QStringLiteral("아직 일반 경로 연결 기록이 없습니다"));
  fast_->set(latestAttempt(ch, true), QStringLiteral("빠른 재연결"),
             QStringLiteral("빠른 재연결 기록이 없습니다 — 캐시가 생긴 뒤 다시 붙을 때 생깁니다"));
  const qint64 scale = std::max(full_->totalMs(), fast_->totalMs());
  full_->setScale(scale);
  fast_->setScale(scale);

  refreshAttempts();
}

void DiagnosticsPage::refreshAttempts() {
  attempts_model_->removeRows(0, attempts_model_->rowCount());
  const ChannelDiag& ch = current();
  int shown = 0;
  const AttemptRow* last_drop = nullptr;
  std::vector<AttemptRow> rows;
  for (size_t i = 0; i < ch.attempts.size(); ++i) rows.push_back(summarizeAttempt(ch.attempts[i], i + 1 == ch.attempts.size()));
  for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
    if (it->result == AttemptResult::Dropped && !last_drop) last_drop = &*it;
    if (bad_only_ && !isBad(it->result)) continue;
    attempts_model_->appendRow(
        {cell(QString::number(it->number)),
         cell(ui::kit::formatTime(it->started_us, ui::kit::TimeFormat::TimeMillis, deps_.zone)), cell(it->path),
         cell(resultText(it->result), resultTone(it->result)), cell(it->stopped_stage),
         cell(it->cause.isEmpty() ? QStringLiteral("—") : it->cause),
         cell(it->first_keyframe_ms >= 0 ? QStringLiteral("%1 ms").arg(it->first_keyframe_ms) : QStringLiteral("—"))});
    ++shown;
  }
  attempts_count_->setText(QStringLiteral("최근 %1회").arg(rows.size()));
  attempts_->setProperty("rows", shown);
  drop_note_->setText(last_drop ? QStringLiteral("#%1 끊김 · 그 뒤 녹화 공백은 녹화 무결성에서").arg(last_drop->number) : QString());
  drop_note_->setVisible(last_drop);
  integrity_link_->setVisible(last_drop);
}

void DiagnosticsPage::refreshLatency() {
  if (view_ != View::Latency) return;
  const std::vector<LiveTap> taps = camera_.isEmpty() ? std::vector<LiveTap>{} : deps_.lives(camera_);
  // 같은 카메라를 여러 타일에 띄웠으면 표본이 가장 많은 것
  const LiveTap* best = nullptr;
  video::LatencyStats s;
  for (const LiveTap& t : taps) {
    if (!t.pipeline) continue;
    const video::LatencyStats ls = t.pipeline->latency();
    if (!best || ls.samples > s.samples) {
      best = &t;
      s = ls;
    }
  }
  samples_->setText(QStringLiteral("측정 프레임 %1").arg(best ? s.samples : 0));
  if (!best) {
    lat_state_->showEmpty(QStringLiteral("이 PC 에서 이 카메라를 보고 있지 않습니다"),
                          QStringLiteral("라이브 그리드에 이 카메라를 놓으면 그 타일의 프레임 지연을 잽니다."));
    return;
  }
  lat_state_->showReady();
  const std::vector<LatencyRow> rows = latencyRows(s);
  lat_model_->removeRows(0, lat_model_->rowCount());
  for (const LatencyRow& r : rows) {
    auto* name = cell(r.name + QStringLiteral("  ") + r.key);
    if (r.total) name->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
    lat_model_->appendRow({name, cell(msText(r.p50)), cell(msText(r.p99)), cell(r.goal, Tone::Muted),
                           cell(verdictText(r.verdict), verdictTone(r.verdict))});
  }
  const LatencyRow& server = rows[0];
  const LatencyRow& pc = rows[5];
  auto ms = [](double v) { return v < 0 ? QStringLiteral("—") : msText(v) + QStringLiteral(" ms"); };
  auto mark = [](Verdict v) {
    return v == Verdict::Ok ? QStringLiteral("✓ ") : v == Verdict::Over ? QStringLiteral("▲ ") : QString();
  };
  lat_cards_[0]->set(mark(server.verdict) + ms(server.p99),
                     s.server_samples > 0 ? QStringLiteral("목표 p99 < 15 ms") : QStringLiteral("서버 시각 도장 없음"),
                     server.verdict == Verdict::Over ? Tone::Warn : server.verdict == Verdict::Ok ? Tone::Ok : Tone::Muted);
  lat_cards_[1]->set(mark(pc.verdict) + ms(pc.p99), QStringLiteral("p50 %1 · 목표 p95 < 40 ms").arg(ms(pc.p50)),
                     pc.verdict == Verdict::Over ? Tone::Warn : pc.verdict == Verdict::Ok ? Tone::Ok : Tone::Normal);
  lat_cards_[2]->set(QStringLiteral("—"), QStringLiteral("서버 · PC 시계 오프셋 보정 준비 중"), Tone::Muted);
  QStringList dec{s.decoder.isEmpty() ? QStringLiteral("디코더 —") : s.decoder, s.hardware ? QStringLiteral("HW") : QStringLiteral("SW")};
  if (s.width > 0) dec << QStringLiteral("%1×%2").arg(s.width).arg(s.height);
  if (s.i_only) dec << QStringLiteral("I-ONLY");
  lat_cards_[3]->set((s.i_only ? QStringLiteral("▲ ") : QString()) + QStringLiteral("%1 fps").arg(s.fps, 0, 'f', 1),
                     dec.join(QStringLiteral(" · ")), s.i_only ? Tone::Warn : Tone::Normal);
}

}  // namespace nvr::client::screens::health
