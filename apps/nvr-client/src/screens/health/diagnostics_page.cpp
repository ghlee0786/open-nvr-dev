#include "screens/health/diagnostics_page.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QButtonGroup>
#include <QComboBox>
#include <QDateTime>
#include <QFile>
#include <QFileDialog>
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
#include "ui/icons.h"
#include "ui/kit/buttons.h"
#include "ui/kit/data_table.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/format_time.h"
#include "ui/kit/require_permission.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/kit/toast.h"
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
enum LatencyColumn { LatName, LatP50, LatP95, LatP99, LatGoal, LatVerdict, LatCount };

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

Mark resultMark(AttemptResult r) {
  switch (r) {
    case AttemptResult::Success: return Mark::Ok;
    case AttemptResult::Failed: return Mark::Bad;
    case AttemptResult::Dropped: return Mark::Warn;
    default: return Mark::Idle;
  }
}

Tone resultTone(AttemptResult r) {
  switch (r) {
    case AttemptResult::Success: return Tone::Ok;
    case AttemptResult::Failed: return Tone::Bad;
    case AttemptResult::Dropped: return Tone::Warn;
    default: return Tone::Muted;
  }
}

Mark verdictMark(Verdict v) {
  switch (v) {
    case Verdict::Ok: return Mark::Ok;
    case Verdict::Over: return Mark::Warn;
    case Verdict::Unknown: return Mark::Idle;
    default: return Mark::None;
  }
}

Tone verdictTone(Verdict v) {
  switch (v) {
    case Verdict::Ok: return Tone::Ok;
    case Verdict::Over: return Tone::Warn;
    default: return Tone::Muted;
  }
}

// 표 칸 — 상태 칸은 기호 아이콘 + 글자, 코드성 값(시각 · 단계 · ms)은 고정폭
QStandardItem* cell(const QString& text, Tone tone = Tone::Normal, Mark mark = Mark::None, bool mono = false) {
  auto* it = new QStandardItem(text);
  if (tone != Tone::Normal) it->setForeground(ui::ThemeManager::instance().color(toneToken(tone)));
  if (mark != Mark::None) it->setIcon(ui::colorIcon(markIcon(mark), ui::ThemeManager::instance().color(markToken(mark))));
  if (mono) it->setFont(ui::monoFont(m::kTextSm));
  if (tone != Tone::Normal && mark != Mark::None) {
    QFont f = ui::uiFont(m::kTextSm, QFont::DemiBold);
    it->setFont(f);
  }
  it->setData(markIcon(mark), Qt::UserRole + 1);
  return it;
}

QString secondsText(qint64 us) { return QStringLiteral("%1초").arg(us / 1e6, 0, 'f', 1); }

const QString kDiagPath = QStringLiteral("GET /api/v1/cameras/{id}/diagnostics");
const QString kCameraManage = QStringLiteral("camera.manage");

}  // namespace

// ---------------------------------------------------------------- 단계 워터폴

// 같은 ms 축으로 그린 단계 막대. 생략한 단계는 점선 틀 + "생략", 실패한 단계는 rec + ✕ 아이콘.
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

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QFont axis = ui::monoFont(m::kTextXs - 1);
    const QFont label = ui::monoFont(m::kTextXs);
    QFont small = ui::uiFont(m::kTextXs);
    ui::setTabularNumbers(small);
    const int x0 = kLabelW, x1 = width() - kRightPad;
    const double per_ms = double(x1 - x0) / double(max_ms_);
    // 눈금 4칸(0 · ¼ · ½ · ¾ · 끝)
    for (int i = 0; i <= 4; ++i) {
      const int x = x0 + int((x1 - x0) * i / 4.0);
      p.setPen(token("ln"));
      p.drawLine(x, kAxis, x, height());
      p.setPen(token("tx3"));
      p.setFont(axis);
      const QString t = QString::number(max_ms_ * i / 4) + (i == 4 ? QStringLiteral(" ms") : QString());
      p.drawText(QRect(i == 4 ? x - 60 : x, 0, 60, kAxis - 4), (i == 4 ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter, t);
    }
    for (size_t i = 0; i < bars_.size(); ++i) {
      const WaterfallBar& b = bars_[i];
      const int y = kAxis + int(i) * kRowH;
      p.setPen(token("ln"));
      p.drawLine(0, y + kRowH - 1, width(), y + kRowH - 1);
      p.setPen(token("tx2"));
      p.setFont(label);
      p.drawText(QRect(0, y, kLabelW - 8, kRowH), Qt::AlignVCenter | Qt::AlignLeft,
                 p.fontMetrics().elidedText(b.label.isEmpty() ? b.stage : b.label, Qt::ElideRight, kLabelW - 8));
      const double bx = x0 + b.start_ms * per_ms;
      QRectF bar(bx, y + (kRowH - kBarH) / 2.0, std::max(4.0, b.dur_ms * per_ms), kBarH);
      QString text;
      if (b.skipped) {
        bar.setWidth((x1 - x0) * 0.06);
        p.setPen(QPen(token("ln3"), 1, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(bar, m::kRadiusSm, m::kRadiusSm);
        text = QStringLiteral("생략");
      } else {
        p.setPen(Qt::NoPen);
        p.setBrush(token(b.failed ? "rec" : "lane"));
        p.drawRoundedRect(bar, m::kRadiusSm, m::kRadiusSm);
        text = QStringLiteral("%1 ms").arg(b.dur_ms);
      }
      double tx = bar.right() + 6;
      if (b.failed && !b.skipped) {
        const int px = m::kIconXs - 2;
        p.drawPixmap(QPointF(tx, y + (kRowH - px) / 2.0), ui::iconPixmap(QStringLiteral("x-circle-fill"), px, token("rect"), devicePixelRatioF()));
        tx += px + 4;
      }
      p.setFont(small);
      p.setPen(token(b.failed ? "rect" : "tx2"));
      p.drawText(QRectF(tx, y, 120, kRowH), Qt::AlignVCenter | Qt::AlignLeft, text);
    }
  }

 private:
  static constexpr int kAxis = 18, kRowH = 24, kBarH = 12, kLabelW = 140, kRightPad = 48;
  std::vector<WaterfallBar> bars_;
  qint64 max_ms_ = 800;
};

class WaterfallCard : public Card {
 public:
  WaterfallCard(const QString& object_name, QWidget* parent) : Card(parent) {
    setObjectName(object_name);
    box()->setContentsMargins(m::kSpaceLg + 2, m::kSpaceLg, m::kSpaceLg + 2, m::kSpaceLg);
    auto* head = new QHBoxLayout;
    head->setSpacing(m::kSpaceMd);
    title_ = new QLabel(this);
    title_->setObjectName(object_name + QStringLiteral("-title"));
    title_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
    sub_ = mutedLabel(QString(), this);
    sub_->setFont(ui::uiFont(m::kTextSm));
    total_ = new QLabel(this);
    total_->setObjectName(object_name + QStringLiteral("-total"));
    total_->setFont(ui::monoFont(m::kTextMd, QFont::Medium));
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
  void set(const Attempt* a, const QString& empty_title, const QString& empty_text) {
    if (!a) {
      title_->setText(empty_title);
      sub_->clear();
      total_->clear();
      chart_->hide();
      empty_->setText(empty_text);
      empty_->show();
      bars_.clear();
      return;
    }
    bars_ = waterfall(*a);
    const bool fast = isFastPath(*a);
    const QString path = a->number == 1 ? QStringLiteral("최초 연결") : fast ? QStringLiteral("빠른 재연결") : QStringLiteral("재연결");
    title_->setText(QStringLiteral("#%1 %2").arg(a->number).arg(path));
    sub_->setText(fast ? QStringLiteral("캐시 사용") : a->number == 1 ? QStringLiteral("서버 시작 · 캐시 없음") : QStringLiteral("캐시 없음"));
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
  // 표 글자색 · 아이콘은 항목에 박혀 있으므로 테마가 바뀌면 다시 채운다
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] {
    refreshAttempts();
    applyLatency();
  });

  ui::kit::setThemedStyle(this, healthStyle() + QStringLiteral(" #S7-head { background: {{tb}}; border-bottom: 1px solid {{ln}}; }"));
  setView(View::Connection);
}

qint64 DiagnosticsPage::now() const { return deps_.now ? deps_.now() : QDateTime::currentMSecsSinceEpoch() * 1000; }

QWidget* DiagnosticsPage::buildHead() {
  auto* head = new QWidget(this);
  head->setObjectName(QStringLiteral("S7-head"));
  head->setAttribute(Qt::WA_StyledBackground);
  head->setFixedHeight(48);
  auto* row = new QHBoxLayout(head);
  row->setContentsMargins(m::kSpaceXl, 0, m::kSpaceXl, 0);
  row->setSpacing(m::kSpaceMd + 2);
  auto* title = new QLabel(QStringLiteral("스트림 진단"), head);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  row->addWidget(title);
  row->addWidget(new ui::HelpButton(
      QStringLiteral("S7 스트림 진단"),
      QStringLiteral("카메라 하나의 연결 과정 · 현재 상태 · 지연을 봅니다. 서버가 잰 값이며 50회까지 보관합니다."),
      QStringLiteral("불러오는 중: 지표 자리가 회색으로 보입니다. 카메라 응답 없음: 맨 위 시도의 원인이 먼저 나옵니다. camera.manage 권한이 "
                     "없으면 이 화면 대신 권한 안내가 나옵니다. 라이브 타일을 오른쪽 클릭해 [스트림 진단]으로도 엽니다. 서버: %1")
          .arg(kDiagPath),
      head));
  auto* cam_label = mutedLabel(QStringLiteral("카메라"), head);
  cam_label->setFont(ui::uiFont(m::kTextSm));
  row->addSpacing(m::kSpaceSm);
  row->addWidget(cam_label);
  camera_box_ = new QComboBox(head);
  camera_box_->setObjectName(QStringLiteral("S7-01-camera"));
  camera_box_->setMinimumWidth(260);
  camera_box_->setMaximumWidth(340);
  cam_label->setBuddy(camera_box_);
  connect(camera_box_, &QComboBox::currentIndexChanged, this, [this](int i) {
    if (i < 0) return;
    const QString id = camera_box_->itemData(i).toString();
    if (id == camera_) return;
    camera_ = id;
    has_diag_ = false;
    history_.clear();
    setApplyOpen(false);
    advice_note_->hide();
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
  row->addWidget(segGroup({rec, live}, QStringLiteral("S7-01-channel"), head));
  row->addStretch();

  view_group_ = new QButtonGroup(this);
  auto* conn = segButton(QStringLiteral("연결"), QStringLiteral("S7-tab-conn"), head);
  auto* lat = segButton(QStringLiteral("지연"), QStringLiteral("S7-tab-lat"), head);
  view_group_->addButton(conn, static_cast<int>(View::Connection));
  view_group_->addButton(lat, static_cast<int>(View::Latency));
  conn->setChecked(true);
  connect(view_group_, &QButtonGroup::idClicked, this, [this](int id) { setView(static_cast<View>(id)); });
  row->addWidget(segGroup({conn, lat}, QStringLiteral("S7-tabs"), head));
  updated_ = mutedLabel(QStringLiteral("갱신 —"), head);
  updated_->setObjectName(QStringLiteral("S7-updated"));
  updated_->setFont(ui::monoFont(m::kTextXs));
  row->addWidget(updated_);
  export_ = ui::kit::secondaryButton(QStringLiteral("로그 내보내기"), head);
  export_->setObjectName(QStringLiteral("S7-export"));
  export_->setEnabled(false);
  export_->setToolTip(QStringLiteral("최근 50회 시도 · 단계 시각을 JSON 으로 저장"));
  connect(export_, &QPushButton::clicked, this, [this] { exportLog(); });
  row->addWidget(export_);
  return head;
}

QWidget* DiagnosticsPage::buildConnection() {
  auto* scroll = new QScrollArea;
  scroll->setObjectName(QStringLiteral("S7-conn"));
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  auto* body = new QWidget;
  auto* col = new QVBoxLayout(body);
  col->setContentsMargins(m::kSpaceXl, m::kSpaceLg + 2, m::kSpaceXl, m::kSpaceXl);
  col->setSpacing(m::kSpaceLg);

  // S7-02 현재 상태 6지표
  auto* now_head = new SectionHeader(QStringLiteral("현재 상태"), SectionHeader::Level::Group, body);
  now_head->setHelp(QStringLiteral("S7-02 현재 상태"),
                    QStringLiteral("고른 채널의 지금 값입니다. 5초마다 갱신합니다."),
                    QStringLiteral("시각 동기 = 카메라 시계(RTCP SR)와 서버 시계의 차이 — 진단용이며 녹화 시각은 서버 시계 기준입니다. 2초 넘는 "
                                   "차이가 1분 이어지면 시스템 상태(S18)에 camera.clock_skew 경고가 뜹니다. 녹화 큐(디스크에 아직 쓰지 못한 "
                                   "양) · GOP 측정은 서버 준비 중입니다."));
  col->addWidget(now_head);
  auto* grid = new QHBoxLayout;
  grid->setSpacing(m::kSpaceMd + 2);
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
  wf_head->setHelp(QStringLiteral("S7-03 단계 워터폴"),
                   QStringLiteral("최초 연결과 빠른 재연결을 같은 ms 축으로 비교합니다. 점선은 캐시 덕분에 생략된 단계입니다."),
                   QStringLiteral("최초 연결: 왕복 6회 + 첫 I-frame 대기. 인증 방식 · realm · nonce · SDP · control URL 을 rtsp_cache 에 저장합니다. "
                                  "빠른 재연결: 캐시로 왕복 3회. 남은 지연은 대부분 카메라 GOP 길이만큼의 I-frame 대기입니다. 막대는 앞 단계가 "
                                  "끝난 때부터 그 단계가 끝난 때까지이고, 첫 I-frame 까지 간 마지막 시도를 고릅니다."));
  col->addWidget(wf_head);
  auto* wf = new QHBoxLayout;
  wf->setSpacing(m::kSpaceLg);
  full_ = new WaterfallCard(QStringLiteral("S7-03-full"), body);
  fast_ = new WaterfallCard(QStringLiteral("S7-03-fast"), body);
  wf->addWidget(full_, 1);
  wf->addWidget(fast_, 1);
  col->addLayout(wf);

  col->addWidget(buildAdvice(body));

  // S7-05 시도 기록
  auto* att = new Card(body);
  att->setObjectName(QStringLiteral("S7-05-card"));
  att->box()->setContentsMargins(0, m::kSpaceMd, 0, m::kSpaceSm);
  auto* att_head = new QHBoxLayout;
  att_head->setContentsMargins(m::kSpaceLg, 0, m::kSpaceLg, m::kSpaceSm);
  att_head->setSpacing(m::kSpaceMd);
  auto* att_title = new QLabel(QStringLiteral("시도 기록"), att);
  att_title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  att_head->addWidget(att_title);
  attempts_count_ = mutedLabel(QStringLiteral("최근 %1회").arg(kAttemptKeep), att);
  attempts_count_->setObjectName(QStringLiteral("S7-05-count"));
  attempts_count_->setFont(ui::uiFont(m::kTextSm));
  att_head->addWidget(attempts_count_);
  att_head->addWidget(new ui::HelpButton(
      QStringLiteral("S7-05 시도 기록"),
      QStringLiteral("연결 시도마다 결과 · 멈춘 단계 · 원인 · 첫 I-frame 까지 걸린 시간을 남깁니다(최근 50회, 새 시도가 위)."),
      QStringLiteral("결과: 성공(✓) · 실패(✕ STREAMING 전에 멈춤) · 끊김(▲ STREAMING 뒤 끊김) · 진행 중(○). RTP 를 5초 동안 못 받으면 세션을 "
                     "닫고 녹화 공백이 시작됩니다. 공백 구간은 시스템 상태(S18) 녹화 무결성에 같이 보입니다. 재시도 간격: 0.5 · 1 · 2 · "
                     "4초, 최대 10초."),
      att));
  att_head->addStretch();
  filter_group_ = new QButtonGroup(this);
  auto* all = segButton(QStringLiteral("전체"), QStringLiteral("S7-05-all"), att);
  auto* bad = segButton(QStringLiteral("실패 · 끊김"), QStringLiteral("S7-05-bad"), att);
  filter_group_->addButton(all, 0);
  filter_group_->addButton(bad, 1);
  all->setChecked(true);
  connect(filter_group_, &QButtonGroup::idClicked, this, [this](int id) { setBadOnly(id == 1); });
  att_head->addWidget(segGroup({all, bad}, QStringLiteral("S7-05-filter"), att));
  att->box()->addLayout(att_head);

  attempts_model_ = new QStandardItemModel(0, ColAttemptCount, this);
  attempts_model_->setHorizontalHeaderLabels({QStringLiteral("#"), QStringLiteral("시각"), QStringLiteral("경로"),
                                              QStringLiteral("결과"), QStringLiteral("멈춘 단계"), QStringLiteral("원인"),
                                              QStringLiteral("첫 I-frame")});
  attempts_ = new ui::kit::DataTable(att);
  attempts_->setObjectName(QStringLiteral("S7-05"));
  attempts_->setModel(attempts_model_);
  attempts_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  // 새 시도가 위 — 서버 순서를 그대로 두고 정렬 표시를 붙이지 않는다(캔버스)
  attempts_->setSortingEnabled(false);
  attempts_->horizontalHeader()->setSortIndicatorShown(false);
  attempts_->setIconSize(QSize(m::kIconXs, m::kIconXs));
  attempts_->horizontalHeader()->resizeSection(ColNo, 56);
  attempts_->horizontalHeader()->resizeSection(ColTime, 170);
  attempts_->horizontalHeader()->resizeSection(ColPath, 170);
  attempts_->horizontalHeader()->resizeSection(ColResult, 120);
  attempts_->horizontalHeader()->resizeSection(ColStage, 230);
  attempts_->horizontalHeader()->resizeSection(ColCause, 360);
  attempts_->horizontalHeader()->setStretchLastSection(true);
  attempts_->setMinimumHeight(220);
  att->box()->addWidget(attempts_, 1);
  auto* foot = new QHBoxLayout;
  foot->setContentsMargins(m::kSpaceLg, 0, m::kSpaceLg, 0);
  foot->setSpacing(m::kSpaceMd);
  drop_note_ = new StatusText(att);
  drop_note_->setObjectName(QStringLiteral("S7-05-drop"));
  drop_note_->label()->setFont(ui::uiFont(m::kTextSm));
  integrity_link_ = ui::kit::ghostButton(QStringLiteral("녹화 무결성 보기"), att);
  integrity_link_->setObjectName(QStringLiteral("S7-05-integrity"));
  ui::kit::setButtonSmall(integrity_link_);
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

// S7-04 권고 — GOP 측정(diagnostics stats.gop_ms · gov_length)이 오면 "GOP 2.0초 → 1.0초" + [카메라에 적용] → 확인 줄.
// 카메라 인코더 쓰기(ONVIF SetVideoEncoderConfiguration)는 2단계 REST 라 확인 줄의 [적용]은 서버 준비 중으로 꺼 둔다.
QWidget* DiagnosticsPage::buildAdvice(QWidget* parent) {
  advice_ = new QFrame(parent);
  advice_->setObjectName(QStringLiteral("S7-04"));
  advice_->setProperty("band", QStringLiteral("warn"));
  advice_->setAttribute(Qt::WA_StyledBackground);
  auto* row = new QHBoxLayout(advice_);
  row->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
  row->setSpacing(m::kSpaceMd + 2);
  auto* title = new StatusText(advice_);
  title->setObjectName(QStringLiteral("S7-04-title"));
  title->set(Mark::Warn, QStringLiteral("권고"));
  title->label()->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  row->addWidget(title);
  advice_text_ = new QLabel(advice_);
  advice_text_->setObjectName(QStringLiteral("S7-04-text"));
  advice_text_->setTextFormat(Qt::RichText);
  row->addWidget(advice_text_);
  advice_gov_ = mutedLabel(QString(), advice_);
  advice_gov_->setObjectName(QStringLiteral("S7-04-gov"));
  advice_gov_->setFont(ui::monoFont(m::kTextSm));
  row->addWidget(advice_gov_);
  row->addWidget(new ui::HelpButton(
      QStringLiteral("S7-04 권고"),
      QStringLiteral("재연결 지연의 대부분이 첫 I-frame 대기입니다. GOP 를 1초로 줄이면 재연결이 그만큼 빨라집니다."),
      QStringLiteral("ONVIF SetVideoEncoderConfiguration 으로 카메라에 씁니다(2단계 REST — 지금은 서버 준비 중). 비트레이트가 5~10% 늘 수 "
                     "있습니다. 적용하면 카메라가 스트림을 다시 시작해 약 1초 녹화 공백이 생깁니다. 필요 권한: camera.manage. GOP 측정은 "
                     "diagnostics 의 stats.gop_ms · gov_length 가 오면 보입니다."),
      advice_));
  row->addStretch();
  // [적용] 결과 — 보낼 곳(2단계 REST)이 없어 보내지 않았다는 것을 남긴다
  advice_note_ = new StatusText(advice_);
  advice_note_->setObjectName(QStringLiteral("S7-04-note"));
  advice_note_->label()->setFont(ui::uiFont(m::kTextSm));
  advice_note_->hide();
  row->addWidget(advice_note_);
  advice_apply_ = ui::kit::secondaryButton(QStringLiteral("카메라에 적용"), advice_);
  advice_apply_->setObjectName(QStringLiteral("S7-04-apply"));
  connect(advice_apply_, &QPushButton::clicked, this, [this] { setApplyOpen(true); });
  row->addWidget(advice_apply_);
  advice_confirm_ = new QWidget(advice_);
  advice_confirm_->setObjectName(QStringLiteral("S7-04-confirm"));
  auto* crow = new QHBoxLayout(advice_confirm_);
  crow->setContentsMargins(0, 0, 0, 0);
  crow->setSpacing(m::kSpaceMd);
  auto* impact = new QLabel(QStringLiteral("스트림 재시작 · 녹화 공백 약 1초"), advice_confirm_);
  impact->setObjectName(QStringLiteral("S7-04-impact"));
  setTone(impact, Tone::Warn);
  auto* cancel = ui::kit::ghostButton(QStringLiteral("취소"), advice_confirm_);
  cancel->setObjectName(QStringLiteral("S7-04-cancel"));
  connect(cancel, &QPushButton::clicked, this, [this] { setApplyOpen(false); });
  advice_run_ = ui::kit::primaryButton(QStringLiteral("적용"), advice_confirm_);
  advice_run_->setObjectName(QStringLiteral("S7-04-run"));
  advice_run_->setToolTip(QStringLiteral("카메라 GOP 를 권고 값으로 바꿉니다 — 카메라 인코더 쓰기(ONVIF SetVideoEncoderConfiguration)는 "
                                         "2단계 REST 라 지금은 보내지 않고 알립니다"));
  connect(advice_run_, &QPushButton::clicked, this, &DiagnosticsPage::runApply);
  crow->addWidget(impact);
  crow->addWidget(cancel);
  crow->addWidget(advice_run_);
  advice_confirm_->hide();
  row->addWidget(advice_confirm_);
  return advice_;
}

QWidget* DiagnosticsPage::buildLatency() {
  auto* scroll = new QScrollArea;
  scroll->setObjectName(QStringLiteral("S7-lat"));
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  auto* body = new QWidget;
  auto* col = new QVBoxLayout(body);
  col->setContentsMargins(m::kSpaceXl, m::kSpaceLg + 2, m::kSpaceXl, m::kSpaceXl);
  col->setSpacing(m::kSpaceLg);

  auto* head = new QHBoxLayout;
  head->setSpacing(m::kSpaceMd + 2);
  auto* title = new QLabel(QStringLiteral("프레임 지연"), body);
  title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  head->addWidget(title);
  head->addWidget(new ui::HelpButton(
      QStringLiteral("S7-06 프레임 지연 (PRD R18)"),
      QStringLiteral("프레임마다 서버 수신 rx_us · 서버 송신 tx_us 시각 도장을 받고, 이 PC 가 수신 · 디코딩 완료 · 표시 시각을 더해 구간별 "
                     "분포를 냅니다."),
      QStringLiteral("대상: 이 PC 에서 지금 보고 있는 이 카메라의 라이브 타일(같은 카메라를 여러 타일에 띄웠으면 표본이 가장 많은 타일). 1초마다 "
                     "파이프라인 통계(최근 300 프레임)를 읽어 고른 창(1분 · 10분 · 1시간) 안에서 p50 은 중앙값, p99 는 최댓값으로 모읍니다. "
                     "[측정 초기화]는 모은 표본을 버립니다. 라이브 타일 위에 같은 값을 띄우려면 Ctrl+Shift+I. 서버와 PC 는 시계가 달라 "
                     "네트워크 · 시스템 추가 지연은 빼지 않습니다(R18)."),
      body));
  samples_ = new QLabel(QStringLiteral("측정 프레임 0"), body);
  samples_->setObjectName(QStringLiteral("S7-06-samples"));
  samples_->setProperty("chip", true);
  samples_->setFont(ui::uiFont(m::kTextXs));
  head->addWidget(samples_);
  head->addStretch();
  window_group_ = new QButtonGroup(this);
  const std::pair<const char*, QString> wins[] = {{"1m", QStringLiteral("1분")}, {"10m", QStringLiteral("10분")}, {"1h", QStringLiteral("1시간")}};
  QList<QToolButton*> wb;
  for (int i = 0; i < 3; ++i) {
    auto* b = segButton(wins[i].second, QStringLiteral("S7-06-win-%1").arg(QLatin1String(wins[i].first)), body);
    window_group_->addButton(b, i);
    wb << b;
  }
  wb[static_cast<int>(window_)]->setChecked(true);
  connect(window_group_, &QButtonGroup::idClicked, this, [this](int id) { setWindow(static_cast<Window>(id)); });
  head->addWidget(segGroup(wb, QStringLiteral("S7-06-window"), body));
  auto* reset = ui::kit::ghostButton(QStringLiteral("측정 초기화"), body);
  reset->setObjectName(QStringLiteral("S7-06-reset"));
  connect(reset, &QPushButton::clicked, this, &DiagnosticsPage::resetLatency);
  head->addWidget(reset);
  col->addLayout(head);

  auto* content = new QWidget;
  auto* ccol = new QVBoxLayout(content);
  ccol->setContentsMargins(0, 0, 0, 0);
  ccol->setSpacing(m::kSpaceLg);
  auto* cards = new QHBoxLayout;
  cards->setSpacing(m::kSpaceMd + 2);
  const std::pair<const char*, QString> keys[] = {{"server", QStringLiteral("서버 내부")},
                                                  {"pc", QStringLiteral("PC 수신 → 표시")},
                                                  {"system", QStringLiteral("시스템 추가 지연")},
                                                  {"start", QStringLiteral("라이브 시작")}};
  for (const auto& [id, name] : keys) {
    auto* c = new StatCard(name, QStringLiteral("S7-06-%1").arg(QLatin1String(id)), content);
    c->setValueFont(ui::monoFont(m::kTextXl, QFont::Medium));
    auto* suffix = mutedLabel(QStringLiteral("p99"), c);
    suffix->setObjectName(QStringLiteral("S7-06-%1-stat").arg(QLatin1String(id)));
    suffix->setFont(ui::uiFont(m::kTextXs));
    c->addValueSuffix(suffix);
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
              QStringLiteral("목표(LAN · 1080p30 · H.264 · HW 디코딩): 서버 내부 p99 15 ms 미만, PC 수신 → 표시 p95 40 ms 미만, 시스템 추가 지연 "
                             "p95 60 ms 미만. 파이프라인이 p50 · p99 만 공개해 p95 칸은 비어 있고, p95 목표는 p99 가 목표 안이면 목표 안, p50 이 "
                             "넘으면 목표 넘음, 그 사이는 판정 보류입니다. 합계 줄은 프레임마다 더한 값의 분위수라 위 줄들의 합과 다릅니다. "
                             "지연이 200 ms 를 넘으면 디코딩만 하고 표시를 건너뛰어 따라잡습니다."));
  table_card->box()->addWidget(th);
  lat_model_ = new QStandardItemModel(0, LatCount, this);
  lat_model_->setHorizontalHeaderLabels({QStringLiteral("구간"), QStringLiteral("p50"), QStringLiteral("p95"), QStringLiteral("p99"),
                                         QStringLiteral("목표"), QStringLiteral("판정")});
  auto* table = new ui::kit::DataTable(table_card);
  table->setObjectName(QStringLiteral("S7-06"));
  table->setModel(lat_model_);
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table->setIconSize(QSize(m::kIconXs, m::kIconXs));
  table->setNumericColumn(LatP50);
  table->setNumericColumn(LatP95);
  table->setNumericColumn(LatP99);
  table->horizontalHeader()->resizeSection(LatName, 260);
  table->horizontalHeader()->resizeSection(LatGoal, 110);
  table->horizontalHeader()->setStretchLastSection(true);
  table->setMinimumHeight(7 * m::kRow + m::kRow + 4);
  table_card->box()->addWidget(table, 1);
  row->addWidget(table_card, 3);

  auto* hist = new Card(content);
  hist->setObjectName(QStringLiteral("S7-06-hist"));
  auto* hh = new SectionHeader(QStringLiteral("시스템 추가 지연 분포"), SectionHeader::Level::Group, hist);
  hh->setHelp(QStringLiteral("분포 읽는 법"),
              QStringLiteral("막대 = 4 ms 칸마다의 프레임 수. 세로선 = p50 · p95 · p99, 점선 = 목표 60 ms."),
              QStringLiteral("목표를 넘는 칸은 주황으로 칠하고 ▲ 를 붙입니다. 프레임별 시각은 파이프라인이 아직 공개하지 않아 비어 있습니다."));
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
  auto* outer = new QVBoxLayout(page);
  outer->setAlignment(Qt::AlignCenter);
  auto* card = new Card(page);
  card->setObjectName(QStringLiteral("S7-01-closed-card"));
  card->setMaximumWidth(420);
  card->box()->setContentsMargins(m::kSpace2xl, m::kSpace2xl, m::kSpace2xl, m::kSpace2xl);
  card->box()->setSpacing(m::kSpaceMd + 2);
  auto* head = new QHBoxLayout;
  head->setSpacing(m::kSpaceMd);
  auto* title = new StatusText(card);
  title->setObjectName(QStringLiteral("S7-01-closed-title"));
  title->setIconSize(m::kIcon);
  title->set(Mark::Idle, QStringLiteral("라이브 채널 닫힘"), Tone::Normal);
  setTone(title->label(), Tone::Normal);
  title->label()->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  head->addWidget(title);
  head->addWidget(new ui::HelpButton(
      QStringLiteral("라이브 채널이 닫혀 있을 때"),
      QStringLiteral("서브 스트림은 시청자가 있을 때만 엽니다. 지금은 시청자 0명이라 잴 값이 없습니다."),
      QStringLiteral("시험 연결은 30초 동안 채널을 열어 연결 단계 · 지연을 한 번 잽니다. 끝나면 자동으로 닫습니다. 카메라 동시 세션 한도를 "
                     "넘으면 열리지 않습니다. 시험 연결은 서버 준비 중입니다."),
      card));
  head->addStretch();
  card->box()->addLayout(head);
  closed_detail_ = mutedLabel(QString(), card);
  closed_detail_->setObjectName(QStringLiteral("S7-01-closed-detail"));
  card->box()->addWidget(closed_detail_);
  auto* test = ui::kit::secondaryButton(QStringLiteral("시험 연결 열기"), card);
  test->setObjectName(QStringLiteral("S7-01-test"));
  test->setEnabled(false);
  test->setToolTip(QStringLiteral("서버 준비 중 — 라이브 채널 시험 연결(30초)"));
  card->box()->addWidget(test, 0, Qt::AlignLeft);
  outer->addWidget(card);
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
      self->limits_.clear();
      for (const json& c : r.body) {
        if (!c.is_object() || !c.contains("id") || !c["id"].is_string()) continue;
        const QString id = qs(c["id"].get<std::string>());
        auto field = [&c](const char* k) { return c.contains(k) && c[k].is_string() ? qs(c[k].get<std::string>()) : QString(); };
        const QString name = field("name");
        self->names_[id] = name;
        // 캔버스: "정문 PTZ-01 · 10.0.10.5 · Hanwha XNP-9300RW"(있는 것만)
        QStringList parts{name.isEmpty() ? id : name};
        if (const QString host = field("host"); !host.isEmpty()) parts << host;
        // 제조사 = 카메라 DTO 의 vendor(libs/nvrcore dto.cpp)
        const QString model = (field("vendor") + QLatin1Char(' ') + field("model")).trimmed();
        if (!model.isEmpty()) parts << model;
        // 녹화 프로파일(record_profile 토큰 — 첫 프로파일이 아닐 수 있다)의 비트레이트 설정 = 상한(S7-02 비트레이트 설명).
        // record_profile 이 비었으면(프로브 전) 첫 프로파일.
        if (c.contains("media_profiles") && c["media_profiles"].is_array() && !c["media_profiles"].empty()) {
          const QString rec = field("record_profile");
          const json* p = rec.isEmpty() ? &c["media_profiles"][0] : nullptr;
          for (const json& mp : c["media_profiles"])
            if (!p && mp.is_object() && mp.contains("token") && mp["token"].is_string() && qs(mp["token"].get<std::string>()) == rec)
              p = &mp;
          if (p && p->is_object() && p->contains("bitrate_kbps") && (*p)["bitrate_kbps"].is_number())
            self->limits_[id] = (*p)["bitrate_kbps"].get<double>();
        }
        self->camera_box_->addItem(parts.join(QStringLiteral(" · ")), id);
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
      self->history_.clear();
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
  setApplyOpen(false);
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

void DiagnosticsPage::setApplyOpen(bool open) {
  // 권고가 있고 [카메라에 적용]이 켜져 있을 때만(권한 · 서버 준비 중이면 열지 않는다)
  apply_open_ = open && advice_->property("advice").toString() == QLatin1String("advise") && advice_apply_->isEnabled();
  advice_confirm_->setVisible(apply_open_);
  advice_apply_->setVisible(!apply_open_);
  if (apply_open_) advice_note_->hide();
  advice_->setProperty("applyOpen", apply_open_);
}

void DiagnosticsPage::runApply() {
  if (!apply_open_ || !can(kCameraManage)) return;
  setApplyOpen(false);  // closeApply
  advice_note_->set(Mark::Info, QStringLiteral("보내지 않음 · 카메라 설정 쓰기는 서버 준비 중(2단계) — GOP 는 그대로"), Tone::Muted);
  advice_note_->show();
  advice_->setProperty("applied", QStringLiteral("pending"));
}

void DiagnosticsPage::setWindow(Window w) {
  window_ = w;
  if (QAbstractButton* b = window_group_->button(static_cast<int>(w))) b->setChecked(true);
  applyLatency();
}

void DiagnosticsPage::resetLatency() {
  history_.clear();
  applyLatency();
}

QString DiagnosticsPage::exportLog() {
  if (!has_diag_) return {};
  const QString stamp = QDateTime::fromMSecsSinceEpoch(now() / 1000, deps_.zone).toString(QStringLiteral("yyyyMMdd-HHmmss"));
  const QString name = names_.value(camera_).isEmpty() ? camera_ : names_.value(camera_);
  const QString suggested = QStringLiteral("diagnostics-%1-%2.json").arg(camera_, stamp);
  const QString path = deps_.save_path ? deps_.save_path(suggested)
                                       : QFileDialog::getSaveFileName(this, QStringLiteral("진단 로그 저장"), suggested,
                                                                      QStringLiteral("JSON (*.json)"));
  if (path.isEmpty()) return {};
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    ui::kit::Toast::post(window(), QStringLiteral("저장하지 못했습니다 · %1").arg(f.errorString()));
    return {};
  }
  const json out = {{"camera", ss(camera_)}, {"name", ss(name)}, {"exported_us", now()}, {"diagnostics", raw_}};
  f.write(QByteArray::fromStdString(out.dump(2)));
  f.close();
  ui::kit::Toast::post(window(), QStringLiteral("진단 로그를 저장했습니다 · %1").arg(path));
  return path;
}

void DiagnosticsPage::signedOut() {
  ++gen_;  // 진행 중 진단 응답은 버린다
  refresh_->stop();
  lat_timer_->stop();
  {
    const QSignalBlocker block(camera_box_);
    camera_box_->clear();
  }
  camera_.clear();
  wanted_.clear();
  names_.clear();
  limits_.clear();
  diag_ = {};
  raw_ = json();
  has_diag_ = false;
  apply_open_ = false;
  advice_->setProperty("applied", QVariant());
  advice_note_->hide();
  export_->setEnabled(false);
  updated_->setText(QStringLiteral("갱신 —"));
  closed_detail_->clear();
  for (StatCard* c : stats_) c->set(Mark::None, QString(), QString());
  for (StatCard* c : lat_cards_) c->set(Mark::None, QString(), QString());
  full_->set(nullptr, QStringLiteral("최초 연결"), QStringLiteral("아직 일반 경로 연결 기록이 없습니다"));
  fast_->set(nullptr, QStringLiteral("빠른 재연결"), QString());
  full_->setScale(0);
  fast_->setScale(0);
  applyAdvice();
  refreshAttempts();
  applyDiag();
  resetLatency();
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
    if (!ui::kit::applyProbe(self->state_, probe, r, {kDiagPath}, kCameraManage)) {
      self->export_->setEnabled(false);
      return;
    }
    self->diag_ = diagnosticsFromJson(r.body);
    self->raw_ = r.body;
    self->has_diag_ = true;
    self->export_->setEnabled(true);
    self->updated_->setText(QStringLiteral("갱신 ") + ui::kit::formatTime(self->now(), ui::kit::TimeFormat::Time, self->deps_.zone));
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
    closed_detail_->setText(QStringLiteral("시청자 0명 · 마지막 연결 %1")
                                .arg(last > 0 ? ui::kit::formatTime(last, ui::kit::TimeFormat::Time, deps_.zone)
                                              : QStringLiteral("없음")));
  }
  if (!has_diag_) return;

  // S7-02
  std::vector<AttemptRow> rows;
  for (size_t i = 0; i < ch.attempts.size(); ++i) rows.push_back(summarizeAttempt(ch.attempts[i], i + 1 == ch.attempts.size()));
  const QString state = ch.state;
  if (state == QLatin1String("streaming")) {
    qint64 since = 0;
    for (auto it = rows.rbegin(); it != rows.rend(); ++it)
      if (it->result == AttemptResult::Success) {
        // STREAMING 은 첫 I-frame 부터(캔버스 #12 14:31:57.812 + 491 ms → "14:31:58 부터")
        since = it->started_us + std::max<qint64>(0, it->first_keyframe_ms) * 1000;
        break;
      }
    stats_[0]->set(Mark::Ok, QStringLiteral("STREAMING"),
                   since > 0 ? ui::kit::formatTime(since, ui::kit::TimeFormat::Time, deps_.zone) + QStringLiteral(" 부터") : QString(),
                   Tone::Ok);
  } else if (state == QLatin1String("backoff")) {
    stats_[0]->set(Mark::Bad, QStringLiteral("재시도 대기"), rows.empty() ? QString() : rows.back().cause, Tone::Bad);
  } else if (state == QLatin1String("connecting")) {
    stats_[0]->set(Mark::Idle, QStringLiteral("연결 중"), rows.empty() ? QString() : rows.back().stopped_stage, Tone::Normal);
  } else {
    stats_[0]->set(Mark::Idle, QStringLiteral("닫힘"), QStringLiteral("이 채널을 열지 않았습니다"), Tone::Muted);
  }
  {
    // 상한 = 서버가 준 값(stats.bitrate_limit_kbps), 없으면 녹화 채널은 카메라 메인 프로파일 설정
    const double limit = ch.bitrate_limit_kbps > 0 ? ch.bitrate_limit_kbps
                         : channel_ == Channel::Record ? limits_.value(camera_, 0)
                                                       : 0;
    const QString d = bitrateLimitText(limit, ch.rate_control);
    stats_[1]->set(bitrateText(ch.bitrate_kbps), d.isEmpty() ? QStringLiteral("상한 · 방식은 서버 준비 중") : d);
  }
  if (ch.gop_ms) {
    QStringList d;
    if (!ch.codec.isEmpty()) d << ch.codec;
    if (ch.gov_length) d << QStringLiteral("GOP %1").arg(*ch.gov_length);
    stats_[2]->set(QStringLiteral("%1 · %2초").arg(ch.fps, 0, 'f', 1).arg(*ch.gop_ms / 1000.0, 0, 'f', 1), d.join(QStringLiteral(" · ")));
  } else {
    stats_[2]->set(QStringLiteral("%1 · —").arg(ch.fps, 0, 'f', 1), QStringLiteral("GOP 측정은 서버 준비 중"));
  }
  stats_[3]->set(QStringLiteral("%1개").arg(ch.lost), QStringLiteral("누적 RTP 손실 · 지터 %1 ms").arg(ch.jitter_ms, 0, 'f', 1),
                 ch.lost > 0 ? Tone::Warn : Tone::Normal);
  if (ch.clock_skew_ms) {
    const bool warn = skewAlert(*ch.clock_skew_ms);
    stats_[4]->set(skewText(*ch.clock_skew_ms), QStringLiteral("카메라 시계 · 진단용"), warn ? Tone::Warn : Tone::Normal);
  } else {
    stats_[4]->set(QStringLiteral("—"), QStringLiteral("카메라가 RTCP SR 을 보내지 않음"), Tone::Muted);
  }
  stats_[5]->set(QStringLiteral("—"), QStringLiteral("서버 준비 중"), Tone::Muted);

  // S7-03 — 같은 축
  full_->set(latestAttempt(ch, false), QStringLiteral("최초 연결"), QStringLiteral("아직 일반 경로 연결 기록이 없습니다"));
  fast_->set(latestAttempt(ch, true), QStringLiteral("빠른 재연결"),
             QStringLiteral("빠른 재연결 기록이 없습니다 — 캐시가 생긴 뒤 다시 붙을 때 생깁니다"));
  const qint64 scale = std::max(full_->totalMs(), fast_->totalMs());
  full_->setScale(scale);
  fast_->setScale(scale);

  applyAdvice();
  refreshAttempts();
}

void DiagnosticsPage::applyAdvice() {
  const ChannelDiag& ch = current();
  const std::optional<int> gov = adviceGovLength(ch);
  QString mode;
  if (!ch.gop_ms) {
    mode = QStringLiteral("pending");
    advice_text_->setText(QStringLiteral("GOP 측정은 서버 준비 중"));
    advice_gov_->clear();
    advice_apply_->setEnabled(false);
    advice_apply_->setToolTip(QStringLiteral("서버 준비 중 — diagnostics stats.gop_ms · gov_length"));
  } else if (!gov) {
    mode = QStringLiteral("none");
  } else {
    mode = QStringLiteral("advise");
    advice_text_->setText(QStringLiteral("GOP %1초 → <b>%2초</b>").arg(*ch.gop_ms / 1000.0, 0, 'f', 1).arg(kAdviceGopMs / 1000.0, 0, 'f', 1));
    advice_gov_->setText(QStringLiteral("GovLength %1 → %2").arg(*ch.gov_length).arg(*gov));
    const bool ok = can(kCameraManage);
    advice_apply_->setEnabled(ok);
    advice_apply_->setToolTip(ok ? QStringLiteral("카메라 인코더 GOP 를 바꿉니다 — 확인 뒤 적용")
                                 : ui::kit::permissionTooltip(kCameraManage));
  }
  advice_->setProperty("advice", mode);
  advice_->setVisible(mode != QLatin1String("none"));
  advice_gov_->setVisible(!advice_gov_->text().isEmpty());
  if (mode != QLatin1String("advise")) {
    apply_open_ = false;
    advice_note_->hide();
  }
  setApplyOpen(apply_open_);
}

void DiagnosticsPage::refreshAttempts() {
  attempts_model_->removeRows(0, attempts_model_->rowCount());
  const ChannelDiag& ch = current();
  int shown = 0;
  int last_drop = -1;
  const std::vector<AttemptRow> rows = attemptRows(ch);
  for (int i = static_cast<int>(rows.size()) - 1; i >= 0; --i) {
    const AttemptRow& r = rows[i];
    if (r.result == AttemptResult::Dropped && last_drop < 0) last_drop = i;
    if (bad_only_ && !isBad(r.result)) continue;
    attempts_model_->appendRow(
        {cell(QString::number(r.number), Tone::Normal, Mark::None, true),
         cell(ui::kit::formatTime(r.at_us, ui::kit::TimeFormat::TimeMillis, deps_.zone), Tone::Normal, Mark::None, true),
         cell(r.path), cell(resultText(r.result), resultTone(r.result), resultMark(r.result)),
         cell(r.stopped_stage, Tone::Normal, Mark::None, true), cell(r.cause.isEmpty() ? QStringLiteral("—") : r.cause),
         cell(r.first_keyframe_ms >= 0 ? QStringLiteral("%1 ms").arg(r.first_keyframe_ms) : QStringLiteral("—"), Tone::Normal,
              Mark::None, true)});
    ++shown;
  }
  // 머리는 보관 범위(서버가 50회까지 남긴다), 지금 받은 수는 툴팁
  attempts_count_->setText(QStringLiteral("최근 %1회").arg(kAttemptKeep));
  attempts_count_->setToolTip(QStringLiteral("받은 시도 %1회").arg(rows.size()));
  attempts_count_->setProperty("rows", static_cast<int>(rows.size()));
  attempts_->setProperty("rows", shown);
  if (last_drop >= 0) {
    const qint64 gap = dropGapUs(ch, static_cast<size_t>(last_drop));
    drop_note_->set(Mark::Gap,
                    QStringLiteral("#%1 끊김 → 녹화 공백 %2")
                        .arg(rows[last_drop].number)
                        .arg(gap >= 0 ? secondsText(gap) : QStringLiteral("이어지는 중")),
                    Tone::Muted);
  }
  drop_note_->setVisible(last_drop >= 0);
  integrity_link_->setVisible(last_drop >= 0);
}

void DiagnosticsPage::refreshLatency() {
  if (view_ != View::Latency) return;
  const std::vector<LiveTap> taps = camera_.isEmpty() ? std::vector<LiveTap>{} : deps_.lives(camera_);
  // 같은 카메라를 여러 타일에 띄웠으면 표본이 가장 많은 것
  const LiveTap* best = nullptr;
  video::LatencyStats s;
  for (const LiveTap& t : taps) {
    if (!t.pipeline && !deps_.latency) continue;
    const video::LatencyStats ls = deps_.latency ? deps_.latency(t) : t.pipeline->latency();
    if (!best || ls.samples > s.samples) {
      best = &t;
      s = ls;
    }
  }
  if (!best) {
    history_.clear();
  } else if (s.samples > 0) {  // 아직 표시한 프레임이 없으면 표본이 아니다
    const qint64 t = now();
    history_.push_back({t, s});
    // 1시간 넘은 표본은 버린다
    const qint64 keep = t - 3'600'000'000LL;
    history_.erase(history_.begin(), std::find_if(history_.begin(), history_.end(), [keep](const LatencySnapshot& x) { return x.t_us >= keep; }));
  }
  applyLatency();
}

void DiagnosticsPage::applyLatency() {
  if (history_.empty()) {
    samples_->setText(QStringLiteral("측정 프레임 0"));
    lat_model_->removeRows(0, lat_model_->rowCount());
    const bool watching = !camera_.isEmpty() && !deps_.lives(camera_).empty();
    if (watching) {
      lat_state_->showReady();
      for (StatCard* c : lat_cards_) c->set(QStringLiteral("—"), QStringLiteral("측정 초기화 · 표본을 모으는 중"), Tone::Muted);
    } else {
      lat_state_->showEmpty(QStringLiteral("이 PC 에서 이 카메라를 보고 있지 않습니다"),
                            QStringLiteral("라이브 그리드에 이 카메라를 놓으면 그 타일의 프레임 지연을 잽니다."));
    }
    return;
  }
  static constexpr qint64 kWin[] = {60'000'000LL, 600'000'000LL, 3'600'000'000LL};
  const qint64 from = history_.back().t_us - kWin[static_cast<int>(window_)];
  const video::LatencyStats s = windowStats(history_, from);
  samples_->setText(QStringLiteral("측정 프레임 %L1").arg(s.samples));
  lat_state_->showReady();
  const std::vector<LatencyRow> rows = latencyRows(s);
  lat_model_->removeRows(0, lat_model_->rowCount());
  for (const LatencyRow& r : rows) {
    auto* name = cell(r.name + QStringLiteral("  ") + r.key);
    if (r.total) name->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
    QList<QStandardItem*> items{name, cell(msText(r.p50), Tone::Normal, Mark::None, true), cell(msText(r.p95), Tone::Normal, Mark::None, true),
                                cell(msText(r.p99), Tone::Normal, Mark::None, true), cell(r.goal, Tone::Muted, Mark::None, true),
                                cell(verdictText(r.verdict), verdictTone(r.verdict), verdictMark(r.verdict))};
    if (r.total)
      for (QStandardItem* it : items) it->setBackground(token("rs"));
    lat_model_->appendRow(items);
  }
  const LatencyRow& server = rows[0];
  const LatencyRow& pc = rows[5];
  auto ms = [](double v) { return v < 0 ? QStringLiteral("—") : msText(v) + QStringLiteral(" ms"); };
  auto tone = [](Verdict v) { return v == Verdict::Over ? Tone::Warn : v == Verdict::Ok ? Tone::Ok : Tone::Muted; };
  lat_cards_[0]->set(ms(server.p99), s.server_samples > 0 ? QStringLiteral("목표 p99 < 15 ms") : QStringLiteral("서버 시각 도장 없음"),
                     tone(server.verdict));
  lat_cards_[1]->set(ms(pc.p99), QStringLiteral("p50 %1 · 목표 p95 < 40 ms").arg(ms(pc.p50)), tone(pc.verdict));
  lat_cards_[2]->set(QStringLiteral("—"), QStringLiteral("목표 < 60 ms · 카메라 직접 연결 대비는 수동 측정(R18)"), Tone::Muted);
  lat_cards_[3]->set(QStringLiteral("—"), QStringLiteral("목표 < 300 ms · 측정 준비 중"), Tone::Muted);
}

}  // namespace nvr::client::screens::health
