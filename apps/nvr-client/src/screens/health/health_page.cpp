#include "screens/health/health_page.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QDateTime>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "screens/health/health_widgets.h"
#include "sysmon/local_resource_sampler.h"
#include "ui/help_button.h"
#include "ui/kit/badge.h"
#include "ui/kit/buttons.h"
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

constexpr qint64 kHourUs = 3'600'000'000LL;
// 접힌 상태에서 보이는 줄 수(문제 카메라는 늘 모두)
constexpr int kFoldedRows = 10;
const QString kHealth = QStringLiteral("/api/v1/system/health");

QColor token(const char* name) { return ui::ThemeManager::instance().color(QString::fromLatin1(name)); }

const ResourceMetric* metricOf(const ResourceSnapshot& s, ResourceKind k) {
  for (const ResourceMetric& mt : s.metrics)
    if (mt.kind == k) return &mt;
  return nullptr;
}

QPushButton* linkButton(const QString& text, const QString& name, QWidget* parent) {
  auto* b = ui::kit::ghostButton(text, parent);
  b->setObjectName(name);
  b->setFixedHeight(m::kControlSmall);
  return b;
}

}  // namespace

// ---------------------------------------------------------------- 녹화 무결성 칸

// 카메라 × 칸. 정상 = lane 칸 · ✕ 공백 = rec 테두리(진행 중이면 굵게) · – 녹화 기록 없음 = 점선. 칸 클릭 = 그 칸 시작 시각.
class IntegrityGrid : public QWidget {
 public:
  using Click = std::function<void(const QString& camera, qint64 at_us)>;

  IntegrityGrid(Click click, QWidget* parent) : QWidget(parent), click_(std::move(click)) {
    setObjectName(QStringLiteral("S18-01"));
    setMouseTracking(true);
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] { update(); });
  }

  void setRows(std::vector<IntegrityRow> rows, QMap<QString, QString> names, qint64 from_us, QTimeZone zone) {
    rows_ = std::move(rows);
    names_ = std::move(names);
    from_us_ = from_us;
    zone_ = std::move(zone);
    relayout();
  }
  void setShowAll(bool all) {
    show_all_ = all;
    relayout();
  }
  int shownRows() const { return shown_; }
  int hiddenRows() const { return static_cast<int>(rows_.size()) - shown_; }
  // 시험용: 보이는 줄 i 의 칸 c 가운데
  QPoint cellCenter(int row, int c) const { return cellRect(row, c).center().toPoint(); }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QFont small = ui::uiFont(m::kTextXs);
    ui::setTabularNumbers(small);
    QFont body = ui::uiFont(m::kTextSm);
    const int cells = rows_.empty() ? 24 : static_cast<int>(rows_.front().cells.size());
    // 시각 머리(3시간마다)
    p.setFont(small);
    p.setPen(token("tx3"));
    for (int c = 0; c < cells; c += 3) {
      const QRectF r = cellRect(0, c);
      const int hour = QDateTime::fromMSecsSinceEpoch((from_us_ + kHourUs * c) / 1000, zone_).time().hour();
      p.drawText(QRectF(r.left(), 0, 40, kAxis), Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("%1").arg(hour, 2, 10, QLatin1Char('0')));
    }
    p.drawText(QRectF(width() - kGapW, 0, kGapW, kAxis), Qt::AlignVCenter | Qt::AlignRight, QStringLiteral("공백 합계"));
    for (int i = 0; i < shown_; ++i) {
      const IntegrityRow& row = rows_[i];
      const int y = kAxis + i * kRowH;
      p.setFont(body);
      p.setPen(token("tx2"));
      const QString name = names_.value(row.camera, row.camera);
      p.drawText(QRectF(0, y, kNameW - 8, kRowH), Qt::AlignVCenter | Qt::AlignLeft,
                 p.fontMetrics().elidedText(name.isEmpty() ? row.camera : name, Qt::ElideRight, kNameW - 8));
      for (int c = 0; c < static_cast<int>(row.cells.size()); ++c) {
        const QRectF r = cellRect(i, c);
        switch (row.cells[c]) {
          case Cell::Ok:
            p.setPen(Qt::NoPen);
            p.setBrush(token("lane"));
            p.drawRoundedRect(r, 2, 2);
            break;
          case Cell::Gap: {
            const bool last = row.ongoing && (c + 1 == static_cast<int>(row.cells.size()) || row.cells[c + 1] == Cell::Future);
            p.setPen(QPen(token("rec"), last ? 2.5 : 1.2));
            p.setBrush(token("bb"));
            p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 2, 2);
            p.setPen(token("rect"));
            p.setFont(small);
            p.drawText(r, Qt::AlignCenter, QStringLiteral("✕"));
            break;
          }
          case Cell::NoRecording:
            p.setPen(QPen(token("ln3"), 1, Qt::DashLine));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 2, 2);
            p.setPen(token("tx4"));
            p.setFont(small);
            p.drawText(r, Qt::AlignCenter, QStringLiteral("–"));
            break;
          case Cell::Future:
            p.setPen(QPen(token("ln"), 1));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 2, 2);
            break;
        }
      }
      p.setFont(small);
      const bool none = std::all_of(row.cells.begin(), row.cells.end(),
                                    [](Cell c) { return c == Cell::NoRecording || c == Cell::Future; });
      p.setPen(token(row.problem() ? "rect" : "tx3"));
      p.drawText(QRectF(width() - kGapW, y, kGapW, kRowH), Qt::AlignVCenter | Qt::AlignRight,
                 none ? QStringLiteral("—") : gapText(row.gap_us, row.ongoing));
    }
  }

  void mouseReleaseEvent(QMouseEvent* e) override {
    for (int i = 0; i < shown_; ++i)
      for (int c = 0; c < static_cast<int>(rows_[i].cells.size()); ++c)
        if (cellRect(i, c).contains(e->position()) && rows_[i].cells[c] != Cell::Future) {
          if (click_) click_(rows_[i].camera, from_us_ + kHourUs * c);
          return;
        }
  }

  void mouseMoveEvent(QMouseEvent* e) override {
    bool over = false;
    for (int i = 0; i < shown_ && !over; ++i)
      for (int c = 0; c < static_cast<int>(rows_[i].cells.size()); ++c)
        if (cellRect(i, c).contains(e->position()) && rows_[i].cells[c] != Cell::Future) {
          over = true;
          break;
        }
    setCursor(over ? Qt::PointingHandCursor : Qt::ArrowCursor);
  }

 private:
  static constexpr int kAxis = 20, kRowH = 22, kNameW = 130, kGapW = 64;

  QRectF cellRect(int row, int c) const {
    const int cells = rows_.empty() ? 24 : static_cast<int>(rows_.front().cells.size());
    const double w = double(width() - kNameW - kGapW - 8) / cells;
    return QRectF(kNameW + c * w + 1, kAxis + row * kRowH + 2, w - 2, kRowH - 4);
  }

  void relayout() {
    int problems = 0;
    for (const auto& r : rows_) problems += r.problem() ? 1 : 0;
    const int total = static_cast<int>(rows_.size());
    shown_ = show_all_ ? total : std::min(total, std::max(problems, kFoldedRows));
    setFixedHeight(kAxis + std::max(1, shown_) * kRowH);
    update();
  }

  Click click_;
  std::vector<IntegrityRow> rows_;
  QMap<QString, QString> names_;
  qint64 from_us_ = 0;
  QTimeZone zone_;
  bool show_all_ = false;
  int shown_ = 0;
};

// ---------------------------------------------------------------- 화면

HealthPage::HealthPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S18"));
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildHead());

  auto* scroll = new QScrollArea(this);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  auto* body = new QWidget;
  auto* bcol = new QVBoxLayout(body);
  bcol->setContentsMargins(m::kSpaceXl, m::kSpaceLg, m::kSpaceXl, m::kSpaceXl);
  bcol->setSpacing(m::kSpaceLg);
  bcol->addWidget(buildBands());
  bcol->addWidget(buildCards());
  auto* split = new QHBoxLayout;
  split->setSpacing(m::kSpaceLg);
  split->addWidget(buildIntegrity(), 3);
  split->addWidget(buildSide(), 1);
  bcol->addLayout(split, 1);
  scroll->setWidget(body);
  col->addWidget(scroll, 1);

  refresh_ = new QTimer(this);
  refresh_->setInterval(deps_.refresh_ms);
  connect(refresh_, &QTimer::timeout, this, &HealthPage::reloadHealth);
  integrity_timer_ = new QTimer(this);
  integrity_timer_->setInterval(deps_.integrity_ms);
  connect(integrity_timer_, &QTimer::timeout, this, &HealthPage::reloadIntegrity);
  retry_ = new QTimer(this);
  retry_->setSingleShot(true);
  connect(retry_, &QTimer::timeout, this, &HealthPage::reloadHealth);
  client_timer_ = new QTimer(this);
  client_timer_->setInterval(1000);
  connect(client_timer_, &QTimer::timeout, this, [this] {
    refreshClient();
    // 응답 없음 경과 초를 1초마다
    if (offline()) wentOffline();
  });
  if (deps_.sample_local) {
    sampler_ = new sysmon::LocalResourceSampler(this);
    connect(sampler_, &sysmon::LocalResourceSampler::updated, this, [this](const ResourceSnapshot& s) {
      local_ = s;
      refreshClient();
    });
  }

  ui::kit::setThemedStyle(this, healthStyle() + QStringLiteral(" #S18-head { background: {{tb}}; border-bottom: 1px solid {{ln}}; }"));
  refreshClient();
}

HealthPage::~HealthPage() {
  if (sampler_) sampler_->stop();
}

qint64 HealthPage::now() const { return deps_.now ? deps_.now() : QDateTime::currentMSecsSinceEpoch() * 1000; }

QWidget* HealthPage::buildHead() {
  auto* head = new QWidget(this);
  head->setObjectName(QStringLiteral("S18-head"));
  head->setAttribute(Qt::WA_StyledBackground);
  head->setFixedHeight(48);
  auto* row = new QHBoxLayout(head);
  row->setContentsMargins(m::kSpaceXl, 0, m::kSpaceXl, 0);
  row->setSpacing(m::kSpaceMd);
  auto* title = new QLabel(QStringLiteral("시스템 상태"), head);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  row->addWidget(title);
  row->addWidget(new ui::HelpButton(
      QStringLiteral("S18 시스템 상태"),
      QStringLiteral("녹화가 실제로 되고 있는지(닫힌 세그먼트 기준) · 저장 · 암호 모듈 · 이중화 · 이 클라이언트 상태를 한 곳에서 봅니다."),
      QStringLiteral("'연결됨' 은 '녹화됨' 이 아닙니다 — 녹화 무결성은 세그먼트가 닫혀 색인에 기록됐는지로 판정합니다. 서버 응답이 "
                     "없으면 마지막 값을 그대로 두고 1 · 2 · 4 · 8초 간격으로 다시 연결합니다(녹화는 서버에서 계속). 서버: GET %1 · "
                     "GET /api/v1/recordings/timeline")
          .arg(kHealth),
      head));
  issue_badge_ = new ui::kit::Badge(ui::kit::BadgeKind::Ok, QStringLiteral("확인 중"), head);
  issue_badge_->setObjectName(QStringLiteral("S18-issues"));
  row->addWidget(issue_badge_);
  updated_ = mutedLabel(QStringLiteral("갱신 —"), head);
  updated_->setObjectName(QStringLiteral("S18-updated"));
  row->addWidget(updated_);
  row->addStretch();
  auto* exp = ui::kit::secondaryButton(QStringLiteral("진단 패키지 내보내기"), head);
  exp->setObjectName(QStringLiteral("S18-export"));
  exp->setEnabled(false);
  exp->setToolTip(QStringLiteral("서버 준비 중 — POST /api/v1/system/diagnostic-package(비밀번호 · 키 · 토큰 제외)"));
  row->addWidget(exp);
  return head;
}

QWidget* HealthPage::buildBands() {
  auto* box = new QWidget(this);
  auto* col = new QVBoxLayout(box);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(m::kSpaceMd);

  auto* off = new QFrame(box);
  off->setObjectName(QStringLiteral("S18-offline"));
  off->setProperty("band", QStringLiteral("warn"));
  auto* orow = new QHBoxLayout(off);
  orow->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  offline_text_ = new QLabel(off);
  offline_text_->setObjectName(QStringLiteral("S18-offline-text"));
  offline_text_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  orow->addWidget(offline_text_, 1);
  auto* retry = ui::kit::secondaryButton(QStringLiteral("지금 다시 연결"), off);
  retry->setObjectName(QStringLiteral("S18-offline-retry"));
  connect(retry, &QPushButton::clicked, this, &HealthPage::reloadHealth);
  orow->addWidget(retry);
  off->hide();
  offline_band_ = off;
  col->addWidget(off);

  // S18-07 암호 모듈 ERROR — 복구 단계(재초기화 · 노드 전환 · 자동 강등)를 부를 서버 기능이 아직 없다
  auto* cb = new QFrame(box);
  cb->setObjectName(QStringLiteral("S18-07"));
  cb->setProperty("band", QStringLiteral("bad"));
  auto* crow = new QHBoxLayout(cb);
  crow->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  crypto_text_ = new QLabel(cb);
  crypto_text_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  crypto_text_->setProperty("tone", QStringLiteral("bad"));
  crow->addWidget(crypto_text_);
  crow->addWidget(mutedLabel(QStringLiteral("복구(① 재초기화 → KAT ② 다른 노드로 전환 ③ 60초 뒤 자동 강등)는 서버 준비 중"), cb), 1);
  crow->addWidget(new ui::HelpButton(QStringLiteral("S18-07 암호 모듈 ERROR 복구"),
                                     QStringLiteral("암호 모듈이 ERROR 면 평문으로 저장하지 않고 녹화를 멈춥니다."),
                                     QStringLiteral("기다리는 서버 기능: POST /api/v1/system/kcrypto/reinit · POST "
                                                    "/api/v1/cluster/failover. 모든 시도는 감사에 남습니다."),
                                     cb));
  cb->hide();
  crypto_band_ = cb;
  col->addWidget(cb);
  return box;
}

QWidget* HealthPage::buildCards() {
  auto* content = new QWidget;
  auto* row = new QHBoxLayout(content);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(m::kSpaceMd);
  rec_card_ = new StatCard(QStringLiteral("녹화 · 녹화 채널 기준"), QStringLiteral("S18-02-recording"), content);
  conn_card_ = new StatCard(QStringLiteral("카메라 연결"), QStringLiteral("S18-02-connection"), content);
  storage_card_ = new StatCard(QStringLiteral("저장"), QStringLiteral("S18-02-storage"), content);
  crypto_card_ = new StatCard(QStringLiteral("암호 모듈"), QStringLiteral("S18-02-crypto"), content);
  cluster_card_ = new StatCard(QStringLiteral("이중화"), QStringLiteral("S18-02-cluster"), content);
  license_card_ = new StatCard(QStringLiteral("라이선스 · 인증서"), QStringLiteral("S18-02-license"), content);
  auto settings = [this](const QString& page) {
    return [this, page] { emit intentRequested(QStringLiteral("settings.open"), {{QStringLiteral("page"), page}}); };
  };
  auto* l1 = linkButton(QStringLiteral("저장소"), QStringLiteral("S18-02-storage-link"), storage_card_);
  connect(l1, &QPushButton::clicked, this, settings(QStringLiteral("storage")));
  storage_card_->addHeadWidget(l1);
  auto* l2 = linkButton(QStringLiteral("저장소 · 키"), QStringLiteral("S18-02-crypto-link"), crypto_card_);
  connect(l2, &QPushButton::clicked, this, settings(QStringLiteral("storage")));
  crypto_card_->addHeadWidget(l2);
  auto* l3 = linkButton(QStringLiteral("이중화"), QStringLiteral("S18-02-cluster-link"), cluster_card_);
  connect(l3, &QPushButton::clicked, this, settings(QStringLiteral("cluster")));
  cluster_card_->addHeadWidget(l3);
  for (StatCard* c : {rec_card_, conn_card_, storage_card_, crypto_card_, cluster_card_, license_card_}) row->addWidget(c, 1);
  // 서버 응답에 없는 항목 — 값을 만들지 않는다
  conn_card_->set(QStringLiteral("—"), QStringLiteral("서버 준비 중 · 카메라별 연결 수"), Tone::Muted);
  license_card_->set(QStringLiteral("—"), QStringLiteral("서버 준비 중 · 채널 수 · 인증서 만료"), Tone::Muted);
  cards_state_ = new ui::kit::ScreenState(content, this);
  cards_state_->setObjectName(QStringLiteral("S18-02-state"));
  cards_state_->setMinimumHeight(96);
  connect(cards_state_, &ui::kit::ScreenState::retryRequested, this, &HealthPage::reloadHealth);
  return cards_state_;
}

QWidget* HealthPage::buildIntegrity() {
  auto* card = new Card(this);
  card->setObjectName(QStringLiteral("S18-01-card"));
  auto* head = new QHBoxLayout;
  head->setSpacing(m::kSpaceMd);
  auto* title = new QLabel(QStringLiteral("녹화 무결성"), card);
  title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  head->addWidget(title);
  head->addWidget(mutedLabel(QStringLiteral("최근 24시간 · 칸 = 1시간"), card));
  head->addWidget(new ui::HelpButton(
      QStringLiteral("S18-01 녹화 무결성"),
      QStringLiteral("카메라마다 최근 24시간을 1시간 칸으로 나눠, 세그먼트가 실제로 닫혀 색인에 기록된 구간으로 칸을 판정합니다. "
                     "칸을 누르면 그 시각부터 재생합니다."),
      QStringLiteral("✕ 공백 = 칸 안에서 녹화 구간이 덮지 못한 시간이 2초를 넘음(굵은 테두리 = 지금도 이어짐). 아직 닫히지 않은 "
                     "세그먼트는 색인에 없어 마지막 2분은 판정하지 않습니다. – = 24시간 동안 녹화 기록이 없는 카메라. 스케줄 외 · "
                     "시각 신뢰 낮음 구분은 서버 준비 중입니다. 문제 카메라가 먼저 오고 정상 카메라는 접힙니다."),
      card));
  head->addStretch();
  head->addWidget(mutedLabel(QStringLiteral("■ 정상   ✕ 공백   – 녹화 기록 없음"), card));
  card->box()->addLayout(head);

  auto* content = new QWidget;
  auto* ccol = new QVBoxLayout(content);
  ccol->setContentsMargins(0, 0, 0, 0);
  ccol->setSpacing(m::kSpaceSm);
  grid_ = new IntegrityGrid(
      [this](const QString& camera, qint64 at_us) {
        emit intentRequested(QStringLiteral("playback.open"),
                             {{QStringLiteral("cameras"), QStringList{camera}}, {QStringLiteral("at_us"), at_us}});
      },
      content);
  ccol->addWidget(grid_);
  auto* foot = new QHBoxLayout;
  folded_ = mutedLabel(QString(), content);
  folded_->setObjectName(QStringLiteral("S18-01-folded"));
  show_all_ = linkButton(QStringLiteral("모두 보기"), QStringLiteral("S18-01-showAll"), content);
  connect(show_all_, &QPushButton::clicked, this, [this] { setShowAll(true); });
  diag_link_ = linkButton(QString(), QStringLiteral("S18-01-diagnose"), content);
  foot->addWidget(folded_);
  foot->addWidget(show_all_);
  foot->addStretch();
  foot->addWidget(diag_link_);
  ccol->addLayout(foot);
  integrity_state_ = new ui::kit::ScreenState(content, card);
  integrity_state_->setObjectName(QStringLiteral("S18-01-state"));
  connect(integrity_state_, &ui::kit::ScreenState::retryRequested, this, &HealthPage::reloadIntegrity);
  card->box()->addWidget(integrity_state_);
  card->box()->addStretch();
  return card;
}

QWidget* HealthPage::buildSide() {
  auto* side = new QWidget(this);
  auto* col = new QVBoxLayout(side);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(m::kSpaceLg);
  auto pendingCard = [side](const QString& object_name, const QString& title, const QString& help_title,
                            const QString& help_body, const QStringList& endpoints) {
    auto* card = new Card(side);
    card->setObjectName(object_name + QStringLiteral("-card"));
    auto* h = new SectionHeader(title, SectionHeader::Level::Group, card);
    h->setHelp(help_title, help_body);
    card->box()->addWidget(h);
    auto* st = new ui::kit::ScreenState(nullptr, card);
    st->setObjectName(object_name + QStringLiteral("-state"));
    st->showServerPending(endpoints);
    card->box()->addWidget(st);
    return card;
  };
  col->addWidget(pendingCard(
      QStringLiteral("S18-04"), QStringLiteral("시각 오차"), QStringLiteral("S18-04 시각 동기"),
      QStringLiteral("서버 시계(NTP 오차 1초 초과 · 30분 무응답 = ◆ 시각 미동기)와 카메라 시계(2초 넘게 1분 = ▲ 시각 맞춤 권고). "
                     "녹화 시각은 서버 시계 기준이고 카메라 시계는 진단에만 씁니다. 카메라 한 대의 시계 차이는 스트림 진단에서 봅니다."),
      {QStringLiteral("GET /api/v1/system/time (NTP 오차 · 카메라 시계 차이)"),
       QStringLiteral("POST /api/v1/cameras/ntp (일괄 NTP 적용)")}));

  // S18-05 암호 모듈 · 키 — 서버는 이 노드 상태만 준다
  auto* crypto = new Card(side);
  crypto->setObjectName(QStringLiteral("S18-05"));
  auto* ch = new SectionHeader(QStringLiteral("암호 모듈"), SectionHeader::Level::Group, crypto);
  ch->setHelp(QStringLiteral("S18-05 암호 모듈 · 키"),
              QStringLiteral("노드별 암호 모듈 상태(APPROVED = 승인 모드 정상)입니다."),
              QStringLiteral("서버는 지금 연결한 노드의 상태만 알려 줍니다. 상대 노드 · 자가시험(시작 때 · 매일 09:00) · KEK 두 노드 "
                             "일치는 서버 준비 중입니다(GET /api/v1/system/kcrypto)."));
  crypto->box()->addWidget(ch);
  auto* g = new QGridLayout;
  g->setHorizontalSpacing(m::kSpaceLg);
  g->setVerticalSpacing(m::kSpaceXs);
  node_name_ = mutedLabel(QStringLiteral("이 노드"), crypto);
  node_state_ = new QLabel(QStringLiteral("—"), crypto);
  node_state_->setObjectName(QStringLiteral("S18-05-node"));
  g->addWidget(node_name_, 0, 0);
  g->addWidget(node_state_, 0, 1);
  const QString pending = QStringLiteral("서버 준비 중");
  int r = 1;
  for (const QString& k : {QStringLiteral("상대 노드"), QStringLiteral("자가시험"), QStringLiteral("KEK")}) {
    g->addWidget(mutedLabel(k, crypto), r, 0);
    auto* v = new QLabel(pending, crypto);
    v->setProperty("tone", QStringLiteral("muted"));
    g->addWidget(v, r++, 1);
  }
  g->setColumnStretch(1, 1);
  crypto->box()->addLayout(g);
  col->addWidget(crypto);

  col->addWidget(pendingCard(QStringLiteral("S18-03"), QStringLiteral("디스크"), QStringLiteral("S18-03 디스크 S.M.A.R.T."),
                             QStringLiteral("장치 · 온도 · 재할당 섹터 · 상태. 재할당 10 이상 ▲ 교체 준비, 100 이상 위험."),
                             {QStringLiteral("GET /api/v1/system/disks (S.M.A.R.T.)")}));

  // S18-06 이 클라이언트
  auto* client = new Card(side);
  client->setObjectName(QStringLiteral("S18-06"));
  auto* clh = new SectionHeader(QStringLiteral("이 클라이언트"), SectionHeader::Level::Group, client);
  clh->setHelp(QStringLiteral("S18-06 이 클라이언트"),
               QStringLiteral("이 PC 에서 열린 라이브 타일의 디코더(하드웨어 · 소프트웨어) · 렌더 fps · 자동 조치입니다."),
               QStringLiteral("디코더가 실시간을 못 따라가면 타일이 몰래 품질을 낮추지 않고 I-frame 전용(I-ONLY)으로 바꾸며 타일에 "
                              "표시합니다. 여기의 '자동 조치' 는 그 타일 수입니다. GPU 는 이 PC 측정값입니다."));
  client->box()->addWidget(clh);
  auto* cg = new QGridLayout;
  cg->setHorizontalSpacing(m::kSpaceLg);
  cg->setVerticalSpacing(m::kSpaceXs);
  auto addRow = [&](int row, const QString& k, const QString& name) {
    cg->addWidget(mutedLabel(k, client), row, 0);
    auto* v = new QLabel(QStringLiteral("—"), client);
    v->setObjectName(name);
    cg->addWidget(v, row, 1);
    return v;
  };
  decoder_ = addRow(0, QStringLiteral("디코더"), QStringLiteral("S18-06-decoder"));
  gpu_ = addRow(1, QStringLiteral("GPU"), QStringLiteral("S18-06-gpu"));
  render_ = addRow(2, QStringLiteral("렌더"), QStringLiteral("S18-06-render"));
  auto_action_ = addRow(3, QStringLiteral("자동 조치"), QStringLiteral("S18-06-auto"));
  cg->setColumnStretch(1, 1);
  client->box()->addLayout(cg);
  col->addWidget(client);
  col->addStretch();
  return side;
}

void HealthPage::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  if (!offline()) refresh_->start();
  integrity_timer_->start();
  client_timer_->start();
  if (sampler_) sampler_->start();
  reload();
}

void HealthPage::hideEvent(QHideEvent* event) {
  QWidget::hideEvent(event);
  refresh_->stop();
  integrity_timer_->stop();
  client_timer_->stop();
  retry_->stop();
  if (sampler_) sampler_->stop();
}

void HealthPage::reload() {
  reloadHealth();
  reloadIntegrity();
  refreshClient();
}

void HealthPage::reloadHealth() {
  if (!deps_.rest) return;
  if (!has_info_ && !offline()) cards_state_->showLoading();
  const quint64 gen = ++gen_;
  QPointer<HealthPage> self(this);
  deps_.rest->get(kHealth, [self, gen](net::ApiResult r) {
    if (!self || gen != self->gen_) return;
    if (!r.ok && r.error.http_status == 0) {
      // 응답 없음 — 마지막 값을 그대로 두고 1 · 2 · 4 · 8초 간격으로 다시
      if (!self->offline()) self->offline_since_us_ = self->now();
      self->refresh_->stop();
      self->retry_->start(1000 << std::min(self->retry_step_++, 3));
      if (!self->has_info_) self->cards_state_->showError(QStringLiteral("서버가 응답하지 않습니다"));
      self->wentOffline();
      return;
    }
    if (self->offline()) {
      self->offline_since_us_ = 0;
      self->retry_step_ = 0;
      self->offline_band_->hide();
      if (self->isVisible()) self->refresh_->start();
    }
    const ui::kit::Probe probe = ui::kit::classifyProbe(r);
    if (!ui::kit::applyProbe(self->cards_state_, probe, r, {QStringLiteral("GET %1").arg(kHealth)})) {
      self->has_info_ = false;
      self->refreshIssues();
      return;
    }
    self->info_ = healthFromJson(r.body);
    self->has_info_ = true;
    self->last_ok_us_ = self->now();
    self->updated_->setText(QStringLiteral("갱신 ") +
                            ui::kit::formatTime(self->last_ok_us_, ui::kit::TimeFormat::Time, self->deps_.zone));
    self->cards_state_->showReady();
    self->applyHealth();
  });
}

void HealthPage::wentOffline() {
  const qint64 secs = std::max<qint64>(0, (now() - offline_since_us_) / 1'000'000);
  offline_text_->setText(
      QStringLiteral("▲ 서버 응답 없음 %1초 · %2 · 다시 연결 중")
          .arg(secs)
          .arg(last_ok_us_ > 0 ? QStringLiteral("아래는 %1 값").arg(ui::kit::formatTime(last_ok_us_, ui::kit::TimeFormat::Time, deps_.zone))
                               : QStringLiteral("받은 값 없음")));
  offline_band_->show();
  refreshIssues();
}

void HealthPage::applyHealth() {
  const HealthInfo& h = info_;
  if (h.cameras >= 0 && h.recording >= 0) {
    const bool all = h.recording >= h.cameras;
    int gaps = 0;
    for (const auto& row : integrity_) gaps += row.problem() ? 1 : 0;
    rec_card_->set(QStringLiteral("%1 %2 / %3").arg(all ? QStringLiteral("✓") : QStringLiteral("✕")).arg(h.recording).arg(h.cameras),
                   has_integrity_ ? QStringLiteral("24시간 공백 %1대").arg(gaps) : QStringLiteral("녹화 채널이 STREAMING 인 카메라"),
                   all ? Tone::Ok : Tone::Bad);
  } else {
    rec_card_->set(QStringLiteral("—"), QStringLiteral("서버 응답에 없음"), Tone::Muted);
  }

  const ResourceMetric* disk = metricOf(h.server, ResourceKind::Disk);
  if (disk && disk->percent >= 0) {
    const ResourceLevel lv = levelOf(disk->percent);
    const QString mark = lv == ResourceLevel::Danger ? QStringLiteral("● ") : lv == ResourceLevel::Warn ? QStringLiteral("▲ ") : QString();
    storage_card_->set(mark + QStringLiteral("%1%").arg(std::lround(disk->percent)),
                       disk->detail.isEmpty() ? QStringLiteral("가장 찬 볼륨") : disk->detail,
                       lv == ResourceLevel::Danger ? Tone::Bad : lv == ResourceLevel::Warn ? Tone::Warn : Tone::Normal);
  } else {
    storage_card_->set(QStringLiteral("—"), QStringLiteral("서버 준비 중 · 볼륨 사용량"), Tone::Muted);
  }

  if (h.kcrypto_state.isEmpty()) {
    crypto_card_->set(QStringLiteral("—"), QStringLiteral("서버 응답에 없음"), Tone::Muted);
    node_state_->setText(QStringLiteral("—"));
    setTone(node_state_, Tone::Muted);
  } else {
    const Tone t = cryptoOk(h.kcrypto_state) ? Tone::Ok : cryptoError(h.kcrypto_state) ? Tone::Bad : Tone::Warn;
    const QString mark = t == Tone::Ok ? QStringLiteral("✓ ") : t == Tone::Bad ? QStringLiteral("✕ ") : QStringLiteral("▲ ");
    crypto_card_->set(mark + h.kcrypto_state, QStringLiteral("이 노드 · 자가시험은 서버 준비 중"), t);
    node_state_->setText(mark + h.kcrypto_state);
    setTone(node_state_, t);
  }
  crypto_text_->setText(QStringLiteral("✕ 암호 모듈 ERROR · 녹화 중지"));
  crypto_band_->setVisible(cryptoError(h.kcrypto_state));

  if (!h.role.isEmpty()) {
    const bool active = h.role == QLatin1String("active");
    node_name_->setText(active ? QStringLiteral("이 노드 · Active") : QStringLiteral("이 노드 · Standby"));
    cluster_card_->set(active ? QStringLiteral("✓ Active") : QStringLiteral("○ Standby"),
                       QStringLiteral("이 노드%1 · 상대 노드는 서버 준비 중")
                           .arg(h.epoch >= 0 ? QStringLiteral(" · epoch %1").arg(h.epoch) : QString()),
                       active ? Tone::Ok : Tone::Normal);
  } else {
    cluster_card_->set(QStringLiteral("—"), QStringLiteral("서버 응답에 없음"), Tone::Muted);
  }
  refreshIssues();
}

void HealthPage::reloadIntegrity() {
  if (!deps_.rest) return;
  if (!has_integrity_) integrity_state_->showLoading();
  const quint64 gen = ++igen_;
  QPointer<HealthPage> self(this);
  deps_.rest->get(QStringLiteral("/api/v1/cameras"), [self, gen](net::ApiResult r) {
    if (!self || gen != self->igen_) return;
    const ui::kit::Probe probe = ui::kit::classifyProbe(r);
    if (!ui::kit::applyProbe(self->integrity_state_, probe, r, {QStringLiteral("GET /api/v1/cameras")})) return;
    self->names_.clear();
    QStringList ids;
    if (r.body.is_array())
      for (const json& c : r.body) {
        if (!c.is_object() || !c.contains("id") || !c["id"].is_string()) continue;
        const QString id = qs(c["id"].get<std::string>());
        ids << id;
        self->names_[id] = c.contains("name") && c["name"].is_string() ? qs(c["name"].get<std::string>()) : QString();
      }
    if (ids.isEmpty()) {
      self->integrity_.clear();
      self->has_integrity_ = true;
      self->integrity_state_->showEmpty(QStringLiteral("등록된 카메라가 없습니다"));
      self->refreshIssues();
      return;
    }
    // 이 PC 표준시의 정시에 맞춘 24칸 — 마지막 칸이 지금 시각을 품는다
    const qint64 now = self->now();
    QDateTime hour = QDateTime::fromMSecsSinceEpoch(now / 1000, self->deps_.zone);
    hour.setTime(QTime(hour.time().hour(), 0));
    const qint64 from = hour.toMSecsSinceEpoch() * 1000 - 23 * kHourUs;
    const qint64 to = from + 24 * kHourUs;
    QStringList enc;
    for (const QString& id : ids) enc << QString::fromLatin1(QUrl::toPercentEncoding(id));
    const QString path = QStringLiteral("/api/v1/recordings/timeline?cameras=%1&from=%2&to=%3&res_ms=1000")
                             .arg(enc.join(QLatin1Char(',')))
                             .arg(from)
                             .arg(to);
    self->deps_.rest->get(path, [self, gen, from, now](net::ApiResult tr) {
      if (!self || gen != self->igen_) return;
      const ui::kit::Probe tp = ui::kit::classifyProbe(tr);
      if (!ui::kit::applyProbe(self->integrity_state_, tp, tr, {QStringLiteral("GET /api/v1/recordings/timeline")},
                               QStringLiteral("PLAYBACK")))
        return;
      IntegrityOptions opt;
      opt.from_us = from;
      opt.now_us = now;
      self->integrity_ = integrityFromTimeline(tr.body, opt);
      self->has_integrity_ = true;
      self->grid_->setRows(self->integrity_, self->names_, from, self->deps_.zone);
      self->integrity_state_->showReady();
      self->applyIntegrity();
      if (self->has_info_) self->applyHealth();
    });
  });
}

void HealthPage::setShowAll(bool all) {
  grid_->setShowAll(all);
  applyIntegrity();
}

void HealthPage::applyIntegrity() {
  const int hidden = grid_->hiddenRows();
  folded_->setText(QStringLiteral("정상 %1대 접힘").arg(hidden));
  folded_->setVisible(hidden > 0);
  show_all_->setVisible(hidden > 0);
  const IntegrityRow* first = !integrity_.empty() && integrity_.front().problem() ? &integrity_.front() : nullptr;
  diag_link_->setVisible(first);
  if (first) {
    const QString cam = first->camera;
    const QString name = names_.value(cam);
    diag_link_->setText(QStringLiteral("%1 스트림 진단").arg(name.isEmpty() ? cam : name));
    diag_link_->disconnect(this);
    connect(diag_link_, &QPushButton::clicked, this,
            [this, cam] { emit intentRequested(QStringLiteral("camera.diagnose"), {{QStringLiteral("camera"), cam}}); });
  }
  refreshIssues();
}

void HealthPage::refreshIssues() {
  int n = 0;
  if (offline()) ++n;
  if (has_info_) {
    if (info_.cameras >= 0 && info_.recording >= 0 && info_.recording < info_.cameras) ++n;
    if (!info_.kcrypto_state.isEmpty() && !cryptoOk(info_.kcrypto_state)) ++n;
    if (const ResourceMetric* d = metricOf(info_.server, ResourceKind::Disk); d && levelOf(d->percent) != ResourceLevel::Normal) ++n;
  }
  for (const auto& row : integrity_) n += row.problem() ? 1 : 0;
  issues_ = n;
  issue_badge_->setProperty("issues", n);
  if (!has_info_ && !offline()) {
    issue_badge_->setKind(ui::kit::BadgeKind::Info);
    issue_badge_->setText(QStringLiteral("확인 중"));
  } else if (n > 0) {
    issue_badge_->setKind(cryptoError(info_.kcrypto_state) ? ui::kit::BadgeKind::Critical : ui::kit::BadgeKind::Warning);
    issue_badge_->setText(QStringLiteral("문제 %1건").arg(n));
  } else {
    issue_badge_->setKind(ui::kit::BadgeKind::Ok);
    issue_badge_->setText(QStringLiteral("문제 없음"));
  }
}

void HealthPage::refreshClient() {
  const std::vector<LiveTap> taps = deps_.lives ? deps_.lives(QString()) : std::vector<LiveTap>{};
  int hw = 0, sw = 0, i_only = 0, with_fps = 0;
  double fps = 0;
  QStringList names;
  for (const LiveTap& t : taps) {
    if (!t.pipeline) continue;
    const QString name = t.pipeline->decoderName();
    if (name.isEmpty()) continue;  // 아직 첫 키 프레임 전
    (t.pipeline->hardwareActive() ? hw : sw)++;
    if (!names.contains(name)) names << name;
    if (t.pipeline->iOnly()) ++i_only;
    const double f = t.pipeline->latency().fps;
    if (f > 0) {
      fps += f;
      ++with_fps;
    }
  }
  decoder_->setText(hw + sw == 0 ? QStringLiteral("열린 라이브 없음")
                                 : QStringLiteral("HW %1 · SW %2 · %3").arg(hw).arg(sw).arg(names.join(QStringLiteral(", "))));
  render_->setText(with_fps == 0 ? QStringLiteral("—")
                                 : QStringLiteral("타일 평균 %1 fps · %2개").arg(fps / with_fps, 0, 'f', 1).arg(with_fps));
  auto_action_->setText(i_only == 0 ? QStringLiteral("✓ 없음") : QStringLiteral("▲ I-frame 전용 %1개").arg(i_only));
  setTone(auto_action_, i_only == 0 ? Tone::Ok : Tone::Warn);
  const ResourceMetric* gpu = metricOf(local_, ResourceKind::Gpu);
  gpu_->setText(gpu && gpu->percent >= 0 ? QStringLiteral("%1%").arg(std::lround(gpu->percent)) : QStringLiteral("측정 불가"));
}

}  // namespace nvr::client::screens::health
