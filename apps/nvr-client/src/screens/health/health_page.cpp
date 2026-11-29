#include "screens/health/health_page.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <utility>

#include <QButtonGroup>
#include <QDateTime>
#include <QDialog>
#include <QFile>
#include <QFileDialog>
#include <QGraphicsOpacityEffect>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "screens/health/health_widgets.h"
#include "sysmon/local_resource_sampler.h"
#include "sysmon/server_health.h"
#include "ui/help_button.h"
#include "ui/icons.h"
#include "ui/kit/badge.h"
#include "ui/kit/buttons.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/form_row.h"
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

constexpr qint64 kHourUs = 3'600'000'000LL;
constexpr qint64 kSecUs = 1'000'000LL;
// 접힌 상태에서 보이는 줄 수(문제 카메라는 늘 모두)
constexpr int kFoldedRows = 10;
// S18-04 표의 줄(서버 시계 1 + 카메라 6 + 권한 안내 1)
constexpr int kTimeRows = 8;
constexpr int kTimeCameras = 6;
// 예시(암호 ERROR)의 ERROR 시작 = 고른 때 − 14초. 캔버스 "③ 46초 남음"(60초 자동 강등)과 맞춘다 — 캔버스의 "녹화 중지 2분 14초" 와
// "46초 남음" 은 60초 규칙으로 함께 성립하지 않아 남은 초를 따랐다.
constexpr qint64 kPreviewCryptoAgeUs = 14'000'000LL;
// 예시(서버 끊김)의 마지막 값 = 고른 때 − 18초(캔버스 "서버 응답 없음 18초")
constexpr qint64 kPreviewStaleAgeUs = 18'000'000LL;
// ERROR 가 이만큼 이어지면 이 노드가 임대를 내려놓는다(자동 강등)
constexpr qint64 kDemoteUs = 60 * kSecUs;
// 카메라 시계 차이가 이만큼 이어져야 경고(그 전은 지켜보는 중)
constexpr qint64 kSkewHoldUs = 60 * kSecUs;
const QString kHealth = QStringLiteral("/api/v1/system/health");
const QString kReinit = QStringLiteral("/api/v1/system/crypto/reinit");
const QString kCluster = QStringLiteral("/api/v1/cluster/status");
const QString kSystemConfig = QStringLiteral("system.config");
const QString kCameraManage = QStringLiteral("camera.manage");
const QString kClusterManage = QStringLiteral("cluster.manage");
const QString kStorageManage = QStringLiteral("storage.manage");
const QString kVolumes = QStringLiteral("/api/v1/storage/volumes");
const QString kDiagnostics = QStringLiteral("/api/v1/system/diagnostics");
const QString kSelftest = QStringLiteral("/api/v1/system/selftest");
const QString kAuditView = QStringLiteral("audit.view");

QColor token(const char* name) { return ui::ThemeManager::instance().color(QString::fromLatin1(name)); }

const ResourceMetric* metricOf(const ResourceSnapshot& s, ResourceKind k) {
  for (const ResourceMetric& mt : s.metrics)
    if (mt.kind == k) return &mt;
  return nullptr;
}

QPushButton* linkButton(const QString& text, const QString& name, QWidget* parent) {
  auto* b = ui::kit::ghostButton(text, parent);
  b->setObjectName(name);
  ui::kit::setButtonSmall(b);
  ui::kit::setThemedStyle(b, QStringLiteral("QPushButton { color: {{ac}}; }"));
  return b;
}

QString durationText(qint64 us) {
  const qint64 s = std::max<qint64>(0, us / kSecUs);
  if (s < 60) return QStringLiteral("%1초").arg(s);
  return QStringLiteral("%1분 %2초").arg(s / 60).arg(s % 60);
}

// 범례 한 칸 — 아이콘(또는 색 칸) + 글자
class LegendItem : public QWidget {
 public:
  LegendItem(const QString& icon, const char* tok, const QString& text, QWidget* parent) : QWidget(parent), icon_(icon), tok_(tok) {
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(m::kSpaceXs);
    mark_ = new QLabel(this);
    mark_->setFixedSize(m::kIconXs, m::kIconXs - 2);
    row->addWidget(mark_);
    auto* t = mutedLabel(text, this);
    t->setFont(ui::uiFont(m::kTextXs));
    row->addWidget(t);
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] { paint(); });
    paint();
  }

 private:
  void paint() {
    if (icon_.isEmpty()) {
      ui::kit::setThemedStyle(mark_, QStringLiteral("QLabel { background: {{%1}}; border-radius: 2px; }").arg(QLatin1String(tok_)));
      return;
    }
    if (icon_ == QLatin1String("-")) {
      mark_->setText(QStringLiteral("–"));
      mark_->setAlignment(Qt::AlignCenter);
      setTone(mark_, Tone::Muted);
      return;
    }
    mark_->setPixmap(ui::iconPixmap(icon_, m::kIconXs - 2, token(tok_), devicePixelRatioF()));
  }
  QString icon_;
  const char* tok_;
  QLabel* mark_;
};

}  // namespace

// ---------------------------------------------------------------- 녹화 무결성 칸

// 카메라 × 칸. 정상 = lane 칸 · ✕ 공백 = bb 바탕 + bl 테두리(진행 중이면 rec 굵게) · – 녹화 기록 없음 = 점선
// · ? 시각 신뢰 낮음 = wb 바탕 + wl 테두리. 칸 클릭 = 그 칸 시작 시각.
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
    const QFont axis = ui::monoFont(m::kTextXs - 1);
    QFont body = ui::uiFont(m::kTextXs);
    const QFont mono = ui::monoFont(m::kTextXs);
    const int cells = rows_.empty() ? 24 : static_cast<int>(rows_.front().cells.size());
    const qreal dpr = devicePixelRatioF();
    // 시각 머리(3시간마다)
    p.setFont(axis);
    p.setPen(token("tx3"));
    for (int c = 0; c < cells; ++c) {
      const int hour = QDateTime::fromMSecsSinceEpoch((from_us_ + kHourUs * c) / 1000, zone_).time().hour();
      if (hour % 3 != 0) continue;
      const QRectF r = cellRect(0, c);
      p.drawText(QRectF(r.left(), 0, r.width(), kAxis), Qt::AlignCenter, QStringLiteral("%1").arg(hour, 2, 10, QLatin1Char('0')));
    }
    p.setFont(body);
    p.drawText(QRectF(width() - kGapW, 0, kGapW, kAxis), Qt::AlignVCenter | Qt::AlignRight, QStringLiteral("공백 합계"));
    const int icon = m::kIconXs - 2;
    for (int i = 0; i < shown_; ++i) {
      const IntegrityRow& row = rows_[i];
      const int y = kAxis + i * kRowH;
      p.setFont(body);
      p.setPen(token("tx"));
      const QString name = names_.value(row.camera, row.camera);
      p.drawText(QRectF(0, y, kNameW - 6, kRowH), Qt::AlignVCenter | Qt::AlignLeft,
                 p.fontMetrics().elidedText(name.isEmpty() ? row.camera : name, Qt::ElideRight, kNameW - 6));
      for (int c = 0; c < static_cast<int>(row.cells.size()); ++c) {
        const QRectF r = cellRect(i, c);
        auto mark = [&](const char* name, const char* tok) {
          p.drawPixmap(QPointF(r.center().x() - icon / 2.0, r.center().y() - icon / 2.0),
                       ui::iconPixmap(QString::fromLatin1(name), icon, token(tok), dpr));
        };
        switch (row.cells[c]) {
          case Cell::Ok:
            p.setPen(Qt::NoPen);
            p.setBrush(token("lane"));
            p.drawRoundedRect(r, 2, 2);
            break;
          case Cell::Gap: {
            const bool last = row.ongoing && (c + 1 == static_cast<int>(row.cells.size()) || row.cells[c + 1] == Cell::Future);
            p.setPen(last ? QPen(token("rec"), 2) : QPen(token("bl"), 1));
            p.setBrush(token("bb"));
            p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 2, 2);
            mark("x-circle-fill", "rect");
            break;
          }
          case Cell::Untrusted:
            p.setPen(QPen(token("wl"), 1));
            p.setBrush(token("wb"));
            p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 2, 2);
            mark("question", "evt");
            break;
          case Cell::NoRecording:
            p.setPen(QPen(token("ln3"), 1, Qt::DashLine));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 2, 2);
            p.setPen(token("tx4"));
            p.setFont(body);
            p.drawText(r, Qt::AlignCenter, QStringLiteral("–"));
            break;
          case Cell::Future:
            p.setPen(QPen(token("ln"), 1));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 2, 2);
            break;
        }
      }
      p.setFont(mono);
      const bool none = std::all_of(row.cells.begin(), row.cells.end(),
                                    [](Cell c) { return c == Cell::NoRecording || c == Cell::Future; });
      p.setPen(token(row.problem() ? "evt" : "tx3"));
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
          const QString name = names_.value(rows_[i].camera, rows_[i].camera);
          const int hour = QDateTime::fromMSecsSinceEpoch((from_us_ + kHourUs * c) / 1000, zone_).time().hour();
          static const char* kWhat[] = {"정상", "공백", "녹화 기록 없음", "", "시각 신뢰 낮음(서버 시계 미동기)"};
          setToolTip(QStringLiteral("%1 %2시 · %3 — 누르면 재생").arg(name).arg(hour, 2, 10, QLatin1Char('0'))
                         .arg(QString::fromUtf8(kWhat[static_cast<int>(rows_[i].cells[c])])));
          break;
        }
    if (!over) setToolTip(QString());
    setCursor(over ? Qt::PointingHandCursor : Qt::ArrowCursor);
  }

 private:
  static constexpr int kAxis = 18, kRowH = 22, kNameW = 130, kGapW = 70;

  QRectF cellRect(int row, int c) const {
    const int cells = rows_.empty() ? 24 : static_cast<int>(rows_.front().cells.size());
    const double w = double(width() - kNameW - kGapW - 4) / cells;
    return QRectF(kNameW + c * w + 1, kAxis + row * kRowH + 1, w - 2, kRowH - 2);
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
  col->addWidget(buildOffline());
  col->addWidget(buildCrypto());

  scroll_ = new QScrollArea(this);
  scroll_->setWidgetResizable(true);
  scroll_->setFrameShape(QFrame::NoFrame);
  body_ = new QWidget;
  body_->setObjectName(QStringLiteral("S18-body"));
  auto* bcol = new QVBoxLayout(body_);
  bcol->setContentsMargins(m::kSpaceXl, m::kSpaceLg, m::kSpaceXl, m::kSpaceXl);
  bcol->setSpacing(m::kSpaceLg);
  bcol->addWidget(buildNtpBand(body_));
  bcol->addWidget(buildCards(body_));
  auto* split = new QHBoxLayout;
  split->setSpacing(m::kSpaceLg);
  split->addWidget(buildIntegrity(body_), 3, Qt::AlignTop);
  split->addWidget(buildSide(body_), 1);
  bcol->addLayout(split, 1);
  scroll_->setWidget(body_);
  col->addWidget(scroll_, 1);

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
    // 응답 없음 경과 초 · 자동 강등 남은 초를 1초마다
    if (staleShown()) applyOffline();
    if (cryptoShown()) {
      applyCrypto();
      applyRecordingCard();
    }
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
  row->setSpacing(m::kSpaceMd + 2);
  auto* title = new QLabel(QStringLiteral("시스템 상태"), head);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  row->addWidget(title);
  row->addWidget(new ui::HelpButton(
      QStringLiteral("S18 시스템 상태"),
      QStringLiteral("녹화가 실제로 되고 있는지와 서버 · 카메라 · 이 PC 의 건강을 한 화면에 모읍니다. 5초마다 갱신합니다."),
      QStringLiteral("'연결됨' 은 '녹화됨' 이 아닙니다 — 녹화는 세그먼트가 닫혀 색인에 기록됐는지로 판정합니다. 불러오는 중: 카드 자리가 회색으로 "
                     "보입니다. 서버 응답이 끊기면 마지막 값을 흐리게 두고 위에 경과 시간을 띄웁니다(1 · 2 · 4 · 8초 재시도). 진단 패키지에는 "
                     "로그 · 설정 · 지표가 들어가며 비밀번호 · 키 · 토큰은 빠집니다. 서버: GET %1 · GET /api/v1/recordings/timeline · GET "
                     "/api/v1/cameras/{id}/diagnostics")
          .arg(kHealth),
      head));
  issue_badge_ = new ui::kit::Badge(ui::kit::BadgeKind::Info, QStringLiteral("확인 중"), head);
  issue_badge_->setObjectName(QStringLiteral("S18-issues"));
  row->addWidget(issue_badge_);
  updated_ = mutedLabel(QStringLiteral("갱신 —"), head);
  updated_->setObjectName(QStringLiteral("S18-updated"));
  updated_->setFont(ui::monoFont(m::kTextXs));
  row->addWidget(updated_);
  row->addStretch();
  // 예시 상태(v.pick) — 띠 · 카드가 그 상태에서 어떻게 보이는지 미리 본다. 서버 상태는 바꾸지 않는다.
  preview_note_ = new QLabel(QStringLiteral("예시 — 실제 상태 아님"), head);
  preview_note_->setObjectName(QStringLiteral("S18-preview-note"));
  preview_note_->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  setTone(preview_note_, Tone::Warn);
  preview_note_->hide();
  row->addWidget(preview_note_);
  auto* pv_label = mutedLabel(QStringLiteral("예시 상태"), head);
  pv_label->setFont(ui::uiFont(m::kTextSm));
  row->addWidget(pv_label);
  preview_group_ = new QButtonGroup(this);
  QList<QToolButton*> pv;
  const std::pair<const char*, QString> views[] = {
      {"now", QStringLiteral("현재")}, {"crypto", QStringLiteral("암호 ERROR")}, {"stale", QStringLiteral("서버 끊김")}};
  for (int i = 0; i < 3; ++i) {
    auto* b = segButton(views[i].second, QStringLiteral("S18-view-%1").arg(QLatin1String(views[i].first)), head);
    b->setToolTip(i == 0 ? QStringLiteral("서버가 알려 준 지금 상태")
                         : QStringLiteral("이 상태에서 화면이 어떻게 보이는지 예시로 봅니다 — 서버 상태는 바뀌지 않습니다"));
    preview_group_->addButton(b, i);
    pv << b;
  }
  pv[0]->setChecked(true);
  connect(preview_group_, &QButtonGroup::idClicked, this, [this](int id) { setPreview(static_cast<Preview>(id)); });
  row->addWidget(segGroup(pv, QStringLiteral("S18-view"), head));
  // 진단 패키지(R22.3) — POST /system/diagnostics {reason, password?}(system.config · 사유 · 감사). 비밀번호 · 키 · 토큰 제외.
  auto* exp = ui::kit::secondaryButton(QStringLiteral("진단 패키지 내보내기"), head);
  exp->setObjectName(QStringLiteral("S18-export"));
  const bool can_export = can(kSystemConfig);
  exp->setEnabled(can_export);
  exp->setToolTip(can_export ? QStringLiteral("로그 · 상태 · 설정 · 지표를 묶습니다 — 비밀번호 · 키 · 토큰 제외 · 사유는 감사 기록에")
                             : ui::kit::permissionTooltip(kSystemConfig));
  connect(exp, &QPushButton::clicked, this, [this] { askDiagnostics(); });
  row->addWidget(exp);
  export_ = exp;
  return head;
}

QWidget* HealthPage::buildOffline() {
  auto* off = new QFrame(this);
  off->setObjectName(QStringLiteral("S18-offline"));
  off->setProperty("band", QStringLiteral("strip"));
  off->setAttribute(Qt::WA_StyledBackground);
  off->setAccessibleName(QStringLiteral("서버 응답 없음"));
  auto* row = new QHBoxLayout(off);
  row->setContentsMargins(m::kSpaceXl, m::kSpaceMd, m::kSpaceXl, m::kSpaceMd);
  row->setSpacing(m::kSpaceMd + 2);
  offline_text_ = new StatusText(off);
  offline_text_->setObjectName(QStringLiteral("S18-offline-text"));
  offline_text_->label()->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  row->addWidget(offline_text_);
  offline_detail_ = mutedLabel(QString(), off);
  offline_detail_->setObjectName(QStringLiteral("S18-offline-detail"));
  row->addWidget(offline_detail_);
  row->addWidget(new ui::HelpButton(
      QStringLiteral("서버 응답이 끊겼을 때"),
      QStringLiteral("녹화는 서버가 하므로 이 화면이 멈춰도 녹화가 멈춘 것은 아닙니다. 다른 노드가 있으면 자동으로 다시 붙습니다."),
      QStringLiteral("재시도 1 · 2 · 4 · 8초. 장애 조치로 노드가 바뀌면 위쪽 배너가 전환 중 → 전환됨 으로 바뀌고 값이 다시 채워집니다."), off));
  row->addStretch();
  auto* retry = ui::kit::secondaryButton(QStringLiteral("다시 시도"), off);
  retry->setObjectName(QStringLiteral("S18-offline-retry"));
  ui::kit::setButtonSmall(retry);
  connect(retry, &QPushButton::clicked, this, &HealthPage::reloadHealth);
  row->addWidget(retry);
  offline_retry_ = retry;
  off->hide();
  offline_band_ = off;
  return off;
}

// S18-07 암호 모듈 ERROR 복구 — ① 재초기화(POST /system/crypto/reinit, system.config + 재인증) ② 이중화 화면(S14)에서 전환
// ③ ERROR 60초 지속 시 자동 강등(남은 초 — 이 PC 가 ERROR 를 처음 본 때부터)
QWidget* HealthPage::buildCrypto() {
  auto* wrap = new QWidget(this);
  wrap->setObjectName(QStringLiteral("S18-07"));
  auto* wcol = new QVBoxLayout(wrap);
  wcol->setContentsMargins(m::kSpaceXl, m::kSpaceLg, m::kSpaceXl, 0);
  auto* band = new QFrame(wrap);
  band->setObjectName(QStringLiteral("S18-07-band"));
  band->setProperty("band", QStringLiteral("crypto"));
  band->setAttribute(Qt::WA_StyledBackground);
  band->setAccessibleName(QStringLiteral("암호 모듈 ERROR"));
  auto* col = new QVBoxLayout(band);
  col->setContentsMargins(m::kSpaceLg + 2, m::kSpaceLg, m::kSpaceLg + 2, m::kSpaceLg);
  col->setSpacing(m::kSpaceMd + 2);
  auto* head = new QHBoxLayout;
  head->setSpacing(m::kSpaceMd + 2);
  auto* title = new StatusText(band);
  title->setObjectName(QStringLiteral("S18-07-title"));
  title->setIconSize(m::kIcon);
  title->set(Mark::Bad, QStringLiteral("암호 모듈 ERROR"));
  title->label()->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  head->addWidget(title);
  crypto_stop_ = new QLabel(band);
  crypto_stop_->setObjectName(QStringLiteral("S18-07-stop"));
  crypto_stop_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  head->addWidget(crypto_stop_);
  crypto_since_ = mutedLabel(QString(), band);
  crypto_since_->setObjectName(QStringLiteral("S18-07-since"));
  crypto_since_->setFont(ui::uiFont(m::kTextSm));
  head->addWidget(crypto_since_);
  head->addWidget(new ui::HelpButton(
      QStringLiteral("S18-07 암호 모듈 ERROR 복구"),
      QStringLiteral("ERROR 상태에서는 모든 암호 연산이 거부되어 이 노드의 녹화가 멈춥니다(평문으로 저장하지 않습니다). 위에서부터 차례로 시도합니다."),
      QStringLiteral("1 재초기화는 모듈을 다시 시작하고 자가시험(KAT)을 돌립니다. 통과하면 녹화가 다시 시작됩니다(system.config + 비밀번호 "
                     "재인증 · 사유). 2 실패하면 이중화 화면에서 다른 노드로 넘깁니다. 3 아무 조치가 없어도 ERROR 가 60초 넘게 이어지면 이 "
                     "노드가 임대를 스스로 내려놓아 다른 노드가 승격합니다(남은 초는 이 PC 가 ERROR 를 처음 본 때부터). 모든 시도는 감사 "
                     "기록에 남습니다."),
      band));
  head->addStretch();
  col->addLayout(head);

  auto* steps = new QHBoxLayout;
  steps->setSpacing(m::kSpaceMd + 2);
  QLabel* last_title = nullptr;
  auto step = [band, &last_title](const QString& n, const QString& t) {
    auto* card = new Card(band);
    card->box()->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
    card->box()->setSpacing(m::kSpaceSm);
    auto* l = new QLabel(QStringLiteral("<b>%1</b>&nbsp; %2").arg(n, t), card);
    card->box()->addWidget(l);
    last_title = l;
    return card;
  };
  auto* s1 = step(QStringLiteral("1"), QStringLiteral("자가시험 재실행"));
  s1->setObjectName(QStringLiteral("S18-07-step1"));
  reinit_hint_ = mutedLabel(QStringLiteral("재초기화 → KAT → 통과 시 녹화 재개"), s1);
  reinit_hint_->setFont(ui::uiFont(m::kTextSm));
  s1->box()->addWidget(reinit_hint_);
  reinit_result_ = new StatusText(s1);
  reinit_result_->setObjectName(QStringLiteral("S18-07-result"));
  s1->box()->addWidget(reinit_result_);
  reinit_time_ = mutedLabel(QString(), s1);
  reinit_time_->setObjectName(QStringLiteral("S18-07-result-time"));
  reinit_time_->setFont(ui::monoFont(m::kTextXs));
  s1->box()->addWidget(reinit_time_);
  reinit_ = ui::kit::primaryButton(QStringLiteral("재초기화 실행"), s1);
  reinit_->setObjectName(QStringLiteral("S18-07-reinit"));
  connect(reinit_, &QPushButton::clicked, this, &HealthPage::runReinit);
  reinit_again_ = ui::kit::secondaryButton(QStringLiteral("다시 실행"), s1);
  reinit_again_->setObjectName(QStringLiteral("S18-07-reinit-again"));
  connect(reinit_again_, &QPushButton::clicked, this, &HealthPage::runReinit);
  auto* brow = new QHBoxLayout;
  brow->addWidget(reinit_);
  brow->addWidget(reinit_again_);
  brow->addStretch();
  s1->box()->addLayout(brow);
  steps->addWidget(s1, 26);

  auto* s2 = step(QStringLiteral("2"), QStringLiteral("다른 노드로 전환"));
  s2->setObjectName(QStringLiteral("S18-07-step2"));
  step2_title_ = last_title;
  step2_title_->setObjectName(QStringLiteral("S18-07-step2-title"));
  // 상대 노드 상태(GET /cluster/status — cluster.manage) · 예상 공백(카메라 빠른 재연결 실측으로 R7.6 식)
  auto* s2row = new QHBoxLayout;
  s2row->setSpacing(m::kSpaceSm);
  switch_state_ = new StatusText(s2);
  switch_state_->setObjectName(QStringLiteral("S18-07-standby"));
  switch_state_->label()->setFont(ui::uiFont(m::kTextSm));
  s2row->addWidget(switch_state_);
  switch_text_ = mutedLabel(QString(), s2);
  switch_text_->setObjectName(QStringLiteral("S18-07-switch-gap"));
  switch_text_->setFont(ui::uiFont(m::kTextSm));
  s2row->addWidget(switch_text_);
  s2row->addStretch();
  s2->box()->addLayout(s2row);
  auto* failover = ui::kit::secondaryButton(QStringLiteral("전환 확인으로"), s2);
  failover->setObjectName(QStringLiteral("S18-07-failover"));
  failover->setToolTip(QStringLiteral("이중화 화면(S14)에서 상대 노드 · 영향을 확인하고 넘깁니다"));
  connect(failover, &QPushButton::clicked, this,
          [this] { emit intentRequested(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("cluster")}}); });
  auto* frow = new QHBoxLayout;
  frow->addWidget(failover);
  frow->addStretch();
  s2->box()->addLayout(frow);
  s2->box()->addStretch();
  steps->addWidget(s2, 26);

  auto* s3 = step(QStringLiteral("3"), QStringLiteral("자동 강등"));
  s3->setObjectName(QStringLiteral("S18-07-step3"));
  auto* s3t = mutedLabel(QStringLiteral("ERROR 60초 지속 시 다른 노드 승격"), s3);
  s3t->setObjectName(QStringLiteral("S18-07-step3-text"));
  s3t->setFont(ui::uiFont(m::kTextSm));
  s3->box()->addWidget(s3t);
  demote_ = new QLabel(s3);
  demote_->setObjectName(QStringLiteral("S18-07-demote"));
  demote_->setFont(ui::monoFont(m::kTextSm, QFont::DemiBold));
  setTone(demote_, Tone::Warn);
  s3->box()->addWidget(demote_);
  s3->box()->addStretch();
  steps->addWidget(s3, 22);
  col->addLayout(steps);
  wcol->addWidget(band);
  crypto_band_ = wrap;
  wrap->hide();
  return wrap;
}

QWidget* HealthPage::buildNtpBand(QWidget* parent) {
  auto* band = new QFrame(parent);
  band->setObjectName(QStringLiteral("S18-ntp"));
  band->setProperty("band", QStringLiteral("warn"));
  band->setAttribute(Qt::WA_StyledBackground);
  auto* row = new QHBoxLayout(band);
  row->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  row->setSpacing(m::kSpaceMd + 2);
  ntp_title_ = new StatusText(band);
  ntp_title_->setObjectName(QStringLiteral("S18-ntp-title"));
  ntp_title_->label()->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  row->addWidget(ntp_title_);
  ntp_names_ = new QLabel(band);
  ntp_names_->setObjectName(QStringLiteral("S18-ntp-names"));
  row->addWidget(ntp_names_);
  auto* note = mutedLabel(QStringLiteral("녹화 시각은 서버 시계 기준 · 시각 맞춤 권고"), band);
  note->setFont(ui::uiFont(m::kTextSm));
  row->addWidget(note);
  row->addStretch();
  auto* show = ui::kit::secondaryButton(QStringLiteral("시각 오차 보기"), band);
  show->setObjectName(QStringLiteral("S18-ntp-show"));
  ui::kit::setButtonSmall(show);
  connect(show, &QPushButton::clicked, this, [this] { scroll_->ensureWidgetVisible(time_card_); });
  row->addWidget(show);
  ntp_band_ = band;
  band->hide();
  return band;
}

QWidget* HealthPage::buildCards(QWidget* parent) {
  auto* content = new QWidget;
  auto* row = new QHBoxLayout(content);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(m::kSpaceMd + 2);
  rec_card_ = new StatCard(QStringLiteral("녹화 · 닫힌 세그먼트 기준"), QStringLiteral("S18-02-recording"), content);
  conn_card_ = new StatCard(QStringLiteral("카메라 연결"), QStringLiteral("S18-02-connection"), content);
  storage_card_ = new StatCard(QStringLiteral("저장"), QStringLiteral("S18-02-storage"), content);
  crypto_card_ = new StatCard(QStringLiteral("암호 모듈"), QStringLiteral("S18-02-crypto"), content);
  cluster_card_ = new StatCard(QStringLiteral("이중화"), QStringLiteral("S18-02-cluster"), content);
  license_card_ = new StatCard(QStringLiteral("라이선스 · 인증서"), QStringLiteral("S18-02-license"), content);
  auto settings = [this](const QString& page) {
    return [this, page] { emit intentRequested(QStringLiteral("settings.open"), {{QStringLiteral("page"), page}}); };
  };
  auto* l0 = linkButton(QStringLiteral("무결성"), QStringLiteral("S18-02-recording-link"), rec_card_);
  connect(l0, &QPushButton::clicked, this, [this] { scroll_->ensureWidgetVisible(integrity_card_); });
  rec_card_->addHeadWidget(l0);
  auto* lc = linkButton(QStringLiteral("진단"), QStringLiteral("S18-02-connection-link"), conn_card_);
  connect(lc, &QPushButton::clicked, this, [this] {
    QVariantMap args;
    if (!diag_camera_.isEmpty()) args.insert(QStringLiteral("camera"), diag_camera_);
    emit intentRequested(QStringLiteral("camera.diagnose"), args);
  });
  conn_card_->addHeadWidget(lc);
  auto* l1 = linkButton(QStringLiteral("저장소"), QStringLiteral("S18-02-storage-link"), storage_card_);
  connect(l1, &QPushButton::clicked, this, settings(QStringLiteral("storage")));
  storage_card_->addHeadWidget(l1);
  auto* l2 = linkButton(QStringLiteral("저장소 · 키"), QStringLiteral("S18-02-crypto-link"), crypto_card_);
  connect(l2, &QPushButton::clicked, this, settings(QStringLiteral("storage")));
  crypto_card_->addHeadWidget(l2);
  auto* l3 = linkButton(QStringLiteral("이중화"), QStringLiteral("S18-02-cluster-link"), cluster_card_);
  connect(l3, &QPushButton::clicked, this, settings(QStringLiteral("cluster")));
  cluster_card_->addHeadWidget(l3);
  for (StatCard* c : {rec_card_, conn_card_, storage_card_, crypto_card_, cluster_card_, license_card_}) {
    c->setValueFont(ui::uiFont(m::kTextLg, QFont::DemiBold));
    row->addWidget(c, 1);
  }
  conn_card_->set(QStringLiteral("—"), QStringLiteral("확인 중"), Tone::Muted);
  // 서버 응답에 없는 항목 — 값을 만들지 않는다
  license_card_->set(QStringLiteral("—"), QStringLiteral("서버 준비 중 · 채널 · 인증서 만료"), Tone::Muted);
  cards_state_ = new ui::kit::ScreenState(content, parent);
  cards_state_->setObjectName(QStringLiteral("S18-02-state"));
  cards_state_->setMinimumHeight(88);
  connect(cards_state_, &ui::kit::ScreenState::retryRequested, this, &HealthPage::reloadHealth);
  return cards_state_;
}

QWidget* HealthPage::buildIntegrity(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S18-01-card"));
  card->box()->setContentsMargins(0, 0, 0, m::kSpaceMd);
  integrity_card_ = card;
  auto* headw = new QWidget(card);
  auto* head = new QHBoxLayout(headw);
  head->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
  head->setSpacing(m::kSpaceMd);
  auto* title = new QLabel(QStringLiteral("녹화 무결성"), card);
  title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  head->addWidget(title);
  auto* sub = mutedLabel(QStringLiteral("최근 24시간 · 칸 = 1시간"), card);
  sub->setFont(ui::uiFont(m::kTextSm));
  head->addWidget(sub);
  head->addWidget(new ui::HelpButton(
      QStringLiteral("S18-01 녹화 무결성"),
      QStringLiteral("세그먼트가 실제로 닫혀 인덱스에 기록된 구간만 정상입니다. 카메라가 연결돼 있어도 세그먼트가 닫히지 않으면 공백입니다."),
      QStringLiteral("✕ 공백(칸 안에서 녹화 구간이 덮지 못한 시간이 2초 넘음 · 굵은 테두리 = 지금 진행 중) · – 24시간 동안 녹화 기록 없음 · ? 시각 "
                     "신뢰 낮음(서버 시계 미동기 구간 — NTP 오차 1초 초과 또는 30분 넘게 NTP 응답 없음). 아직 닫히지 않은 세그먼트는 색인에 "
                     "없어 마지막 2분은 판정하지 않습니다. 칸을 누르면 그 시각을 재생(S4)합니다. 문제가 있는 카메라를 먼저 보이고 정상 "
                     "카메라는 접습니다. 스케줄 외 구분은 서버 준비 중입니다."),
      card));
  head->addStretch();
  head->addWidget(new LegendItem(QString(), "lane", QStringLiteral("정상"), card));
  head->addWidget(new LegendItem(QStringLiteral("x-circle-fill"), "rect", QStringLiteral("공백"), card));
  head->addWidget(new LegendItem(QStringLiteral("-"), "tx4", QStringLiteral("기록 없음"), card));
  head->addWidget(new LegendItem(QStringLiteral("question"), "evt", QStringLiteral("시각 신뢰 낮음"), card));
  card->box()->addWidget(headw);
  auto* line = new QFrame(card);
  line->setFixedHeight(1);
  ui::kit::setThemedStyle(line, QStringLiteral("QFrame { background: {{ln}}; border: none; }"));
  card->box()->addWidget(line);

  auto* content = new QWidget;
  auto* ccol = new QVBoxLayout(content);
  ccol->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, 0);
  ccol->setSpacing(m::kSpaceMd);
  grid_ = new IntegrityGrid(
      [this](const QString& camera, qint64 at_us) {
        emit intentRequested(QStringLiteral("playback.open"),
                             {{QStringLiteral("cameras"), QStringList{camera}}, {QStringLiteral("at_us"), at_us}});
      },
      content);
  ccol->addWidget(grid_);
  auto* foot = new QHBoxLayout;
  foot->setSpacing(m::kSpaceMd);
  folded_ = mutedLabel(QString(), content);
  folded_->setObjectName(QStringLiteral("S18-01-folded"));
  folded_->setFont(ui::uiFont(m::kTextSm));
  show_all_ = ui::kit::ghostButton(QStringLiteral("모두 보기"), content);
  show_all_->setObjectName(QStringLiteral("S18-01-showAll"));
  ui::kit::setButtonSmall(show_all_);
  connect(show_all_, &QPushButton::clicked, this, [this] { setShowAll(true); });
  diag_link_ = linkButton(QString(), QStringLiteral("S18-01-diagnose"), content);
  connect(diag_link_, &QPushButton::clicked, this, [this] {
    if (!diag_camera_.isEmpty())
      emit intentRequested(QStringLiteral("camera.diagnose"), {{QStringLiteral("camera"), diag_camera_}});
  });
  foot->addWidget(folded_);
  foot->addWidget(show_all_);
  foot->addStretch();
  foot->addWidget(diag_link_);
  ccol->addLayout(foot);
  integrity_state_ = new ui::kit::ScreenState(content, card);
  integrity_state_->setObjectName(QStringLiteral("S18-01-state"));
  connect(integrity_state_, &ui::kit::ScreenState::retryRequested, this, &HealthPage::reloadIntegrity);
  card->box()->addWidget(integrity_state_);
  return card;
}

QWidget* HealthPage::buildTime(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S18-04"));
  card->box()->setContentsMargins(0, m::kSpaceMd, 0, m::kSpaceLg);
  time_card_ = card;
  auto* h = new SectionHeader(QStringLiteral("시각 오차"), SectionHeader::Level::Group, card);
  h->setContentsMargins(m::kSpaceLg, 0, m::kSpaceLg, 0);
  h->setHelp(QStringLiteral("S18-04 시각 동기"),
             QStringLiteral("녹화 시각은 서버 시계로 찍습니다. 카메라 시계(RTCP SR)는 진단에만 씁니다."),
             QStringLiteral("서버 시계: NTP 오차가 1초를 넘거나 30분 넘게 NTP 응답이 없으면 ◆ 시각 미동기(심각) 경보를 내고, 그동안의 구간을 시각 "
                            "신뢰 낮음으로 표시합니다. 카메라 시계: 서버와 2초 넘게 차이 나는 상태가 1분 이어지면 ▲ camera.clock_skew 경고와 "
                            "함께 ONVIF 시각 맞춤을 권고합니다(녹화 시각은 바뀌지 않음). 그 전 1분은 '지켜보는 중'. 일괄 NTP(ONVIF SetNTP)는 "
                            "위험 동작이라 대상 · 사유 · 대상 수 확인 뒤 [적용]이 켜집니다. 카메라 일괄 NTP 는 3단계 서버 기능이라 지금은 "
                            "보내지 않고 알립니다(카메라 시계는 그대로)."));
  card->box()->addWidget(h);
  auto* content = new QWidget;
  auto* ccol = new QVBoxLayout(content);
  ccol->setContentsMargins(m::kSpaceLg, 0, m::kSpaceLg, 0);
  ccol->setSpacing(m::kSpaceMd);
  auto* rows = new QWidget(content);
  rows->setObjectName(QStringLiteral("S18-04-rows"));
  time_grid_ = new QGridLayout(rows);
  time_grid_->setContentsMargins(0, 0, 0, 0);
  time_grid_->setHorizontalSpacing(m::kSpaceLg);
  time_grid_->setVerticalSpacing(m::kSpaceSm);
  time_grid_->setColumnStretch(0, 1);
  // 머리(대상 · 오차 · 처리) + 서버 시계 1 + 카메라 6 + 권한 안내 1 — 칸은 여기서 한 번 만들고 applyTime 은 글 · 보이기만 바꾼다
  int c = 0;
  for (const QString& k : {QStringLiteral("대상"), QStringLiteral("오차"), QStringLiteral("처리")}) {
    auto* l = mutedLabel(k, rows);
    l->setFont(ui::uiFont(m::kTextXs, QFont::Medium));
    time_grid_->addWidget(l, 0, c++);
  }
  for (int r = 0; r < kTimeRows; ++r) {
    TimeRow tr{new QLabel(rows), new QLabel(rows), new StatusText(rows)};
    tr.offset->setFont(ui::monoFont(m::kTextSm));
    time_grid_->addWidget(tr.target, r + 1, 0);
    time_grid_->addWidget(tr.offset, r + 1, 1);
    time_grid_->addWidget(tr.state, r + 1, 2);
    for (QWidget* w : {static_cast<QWidget*>(tr.target), static_cast<QWidget*>(tr.offset), static_cast<QWidget*>(tr.state)}) w->hide();
    time_rows_.push_back(tr);
  }
  ccol->addWidget(rows);
  auto* foot = new QHBoxLayout;
  ntp_ = ui::kit::secondaryButton(QStringLiteral("일괄 NTP 적용…"), content);
  ntp_->setObjectName(QStringLiteral("S18-04-ntp"));
  connect(ntp_, &QPushButton::clicked, this, [this] { setNtpOpen(true); });
  foot->addWidget(ntp_);
  foot->addStretch();
  ccol->addLayout(foot);
  // 확인 줄(openNtp) — 대상 수 · 서버 · 불연속 안내 · [취소] [적용]
  auto* confirm = new QFrame(content);
  confirm->setObjectName(QStringLiteral("S18-04-ntp-confirm"));
  confirm->setProperty("confirm", true);
  confirm->setAttribute(Qt::WA_StyledBackground);
  auto* fcol = new QVBoxLayout(confirm);
  fcol->setContentsMargins(m::kSpaceMd + 2, m::kSpaceMd + 2, m::kSpaceMd + 2, m::kSpaceMd + 2);
  fcol->setSpacing(m::kSpaceMd);
  ntp_confirm_title_ = new QLabel(confirm);
  ntp_confirm_title_->setObjectName(QStringLiteral("S18-04-ntp-title"));
  ntp_confirm_title_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  fcol->addWidget(ntp_confirm_title_);
  auto* fnote = mutedLabel(QStringLiteral("시계가 바뀌는 순간 타임라인에 불연속 표시가 남습니다."), confirm);
  fnote->setFont(ui::uiFont(m::kTextSm));
  fnote->setWordWrap(true);
  fcol->addWidget(fnote);
  // 위험 동작(일괄 적용) — 영향 범위(대상 이름) + 사유 + 2차 확인(대상 수 입력)
  ntp_targets_ = mutedLabel(QString(), confirm);
  ntp_targets_->setObjectName(QStringLiteral("S18-04-ntp-targets"));
  ntp_targets_->setFont(ui::uiFont(m::kTextSm));
  ntp_targets_->setWordWrap(true);
  fcol->addWidget(ntp_targets_);
  ntp_reason_ = new QLineEdit(confirm);
  ntp_reason_->setObjectName(QStringLiteral("S18-04-ntp-reason"));
  ntp_reason_->setPlaceholderText(QStringLiteral("감사 기록에 남깁니다"));
  fcol->addWidget(new ui::kit::FormRow(QStringLiteral("사유"), ntp_reason_, confirm, true));
  ntp_check_ = new QLineEdit(confirm);
  ntp_check_->setObjectName(QStringLiteral("S18-04-ntp-check"));
  auto* check_row = new ui::kit::FormRow(QStringLiteral("확인 — 대상 수 입력"), ntp_check_, confirm, true);
  fcol->addWidget(check_row);
  ntp_check_label_ = mutedLabel(QString(), confirm);
  ntp_check_label_->setObjectName(QStringLiteral("S18-04-ntp-check-hint"));
  ntp_check_label_->setFont(ui::uiFont(m::kTextXs));
  fcol->addWidget(ntp_check_label_);
  connect(ntp_reason_, &QLineEdit::textChanged, this, &HealthPage::refreshNtpRun);
  connect(ntp_check_, &QLineEdit::textChanged, this, &HealthPage::refreshNtpRun);
  auto* frow = new QHBoxLayout;
  frow->addStretch();
  auto* cancel = ui::kit::ghostButton(QStringLiteral("취소"), confirm);
  cancel->setObjectName(QStringLiteral("S18-04-ntp-cancel"));
  connect(cancel, &QPushButton::clicked, this, [this] { setNtpOpen(false); });
  ntp_apply_ = ui::kit::primaryButton(QStringLiteral("적용"), confirm);
  ntp_apply_->setObjectName(QStringLiteral("S18-04-ntp-apply"));
  connect(ntp_apply_, &QPushButton::clicked, this, &HealthPage::runNtp);
  frow->addWidget(cancel);
  frow->addWidget(ntp_apply_);
  fcol->addLayout(frow);
  confirm->hide();
  ntp_confirm_ = confirm;
  ccol->addWidget(confirm);
  // [적용] 결과 — 3단계 서버 기능이라 보내지 않았다는 것을 남긴다
  ntp_note_ = new StatusText(content);
  ntp_note_->setObjectName(QStringLiteral("S18-04-ntp-note"));
  ntp_note_->label()->setFont(ui::uiFont(m::kTextSm));
  ntp_note_->label()->setWordWrap(true);
  ntp_note_->hide();
  ccol->addWidget(ntp_note_);
  time_state_ = new ui::kit::ScreenState(content, card);
  time_state_->setObjectName(QStringLiteral("S18-04-state"));
  card->box()->addWidget(time_state_);
  return card;
}

QWidget* HealthPage::buildSide(QWidget* parent) {
  auto* side = new QWidget(parent);
  side->setMinimumWidth(340);
  side->setMaximumWidth(460);
  auto* col = new QVBoxLayout(side);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(m::kSpaceLg);
  col->addWidget(buildTime(side));

  // S18-05 암호 모듈 · 키 — 서버는 이 노드 상태만 준다
  auto* crypto = new Card(side);
  crypto->setObjectName(QStringLiteral("S18-05"));
  auto* chead = new QHBoxLayout;
  auto* ch = new SectionHeader(QStringLiteral("암호 모듈"), SectionHeader::Level::Group, crypto);
  ch->setHelp(QStringLiteral("S18-05 암호 모듈"),
              QStringLiteral("녹화 암호화(ARIA · LEA-256-GCM)를 하는 검증 모듈의 상태입니다. APPROVED 가 아니면 녹화가 멈춥니다."),
              QStringLiteral("자가시험은 시작 때와 매일 09:00. KEK 는 두 노드가 같아야 합니다. 서버는 지금 연결한 노드의 상태만 알려 줍니다 — 상대 "
                             "노드 · 자가시험 시각 · KEK 일치는 서버 준비 중입니다. 자세한 설정과 수동 자가시험은 저장소 · 키(S13-04)에 있습니다."));
  chead->addWidget(ch, 1);
  auto* clink = linkButton(QStringLiteral("저장소 · 키"), QStringLiteral("S18-05-link"), crypto);
  connect(clink, &QPushButton::clicked, this,
          [this] { emit intentRequested(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("storage")}}); });
  chead->addWidget(clink);
  crypto->box()->addLayout(chead);
  auto* g = new QGridLayout;
  g->setHorizontalSpacing(m::kSpaceLg);
  g->setVerticalSpacing(m::kSpaceXs);
  // 노드 이름은 GET /cluster/status 의 이름(캔버스 NODE-A · NODE-B), 모르면 "이 노드" · "상대 노드"
  node_name_ = mutedLabel(QStringLiteral("이 노드"), crypto);
  node_name_->setObjectName(QStringLiteral("S18-05-node-name"));
  node_state_ = new StatusText(crypto);
  node_state_->setObjectName(QStringLiteral("S18-05-node"));
  node_state_->set(Mark::None, QStringLiteral("—"), Tone::Muted);
  g->addWidget(node_name_, 0, 0);
  g->addWidget(node_state_, 0, 1);
  int r = 1;
  for (const QString& k : {QStringLiteral("상대 노드"), QStringLiteral("자가시험"), QStringLiteral("KEK")}) {
    auto* key = mutedLabel(k, crypto);
    if (r == 1) {
      key->setObjectName(QStringLiteral("S18-05-peer-name"));
      peer_name_ = key;
    }
    g->addWidget(key, r, 0);
    if (r == 2) {
      // 자가시험 — 서버가 시각을 주지 않는다. 이 PC 가 보낸 재초기화가 KAT 에서 실패했으면 그 결과(캔버스 "✕ 14:32:20 재시험 실패")
      selftest_ = new StatusText(crypto);
      selftest_->setObjectName(QStringLiteral("S18-05-selftest"));
      selftest_->set(Mark::None, QStringLiteral("서버 준비 중"), Tone::Muted);
      g->addWidget(selftest_, r++, 1);
      continue;
    }
    auto* v = new QLabel(QStringLiteral("서버 준비 중"), crypto);
    setTone(v, Tone::Muted);
    g->addWidget(v, r++, 1);
  }
  // V8 · R21.7 서버 자체시험(보안기능 전 항목) — system.config 또는 audit.view 일 때만 줄이 보인다(서버 403 에 기대지 않는다)
  server_selftest_name_ = mutedLabel(QStringLiteral("서버 자체시험"), crypto);
  server_selftest_name_->setObjectName(QStringLiteral("S18-05-server-selftest-name"));
  auto* srow = new QHBoxLayout;
  server_selftest_ = new StatusText(crypto);
  server_selftest_->setObjectName(QStringLiteral("S18-05-server-selftest"));
  server_selftest_->label()->setTextFormat(Qt::PlainText);  // 서버 글(오류 문장)을 서식으로 해석하지 않는다
  srow->addWidget(server_selftest_, 1);
  server_selftest_run_ = linkButton(QStringLiteral("지금 실행"), QStringLiteral("S18-05-server-selftest-run"), crypto);
  connect(server_selftest_run_, &QPushButton::clicked, this, &HealthPage::runServerSelftest);
  srow->addWidget(server_selftest_run_);
  g->addWidget(server_selftest_name_, r, 0);
  g->addLayout(srow, r++, 1);
  resetServerSelftest();
  g->setColumnStretch(1, 1);
  crypto->box()->addLayout(g);
  col->addWidget(crypto);

  // S18-03 디스크 — 서버 엔드포인트가 아직 없다
  auto* disk = new Card(side);
  disk->setObjectName(QStringLiteral("S18-03-card"));
  auto* dh = new SectionHeader(QStringLiteral("디스크"), SectionHeader::Level::Group, disk);
  dh->setHelp(QStringLiteral("S18-03 디스크 S.M.A.R.T."),
              QStringLiteral("재할당 섹터가 늘면 고장 전조입니다. 주의가 뜨면 교체를 준비합니다."),
              QStringLiteral("임계: 재할당 10 이상 ▲ 교체 준비, 100 이상 또는 보류 섹터 발생 위험. RAID 재구성 중에는 쓰기 성능이 떨어져 녹화 큐가 "
                             "늘 수 있습니다. 볼륨 · 핫 스페어는 저장소(S13)에서 봅니다."));
  disk->box()->addWidget(dh);
  auto* ds = new ui::kit::ScreenState(nullptr, disk);
  ds->setObjectName(QStringLiteral("S18-03-state"));
  ds->showServerPending({QStringLiteral("디스크 S.M.A.R.T.(장치 · 온도 · 재할당 · 상태) — 서버 계약 없음")});
  disk->box()->addWidget(ds);
  col->addWidget(disk);

  // S18-06 이 클라이언트
  auto* client = new Card(side);
  client->setObjectName(QStringLiteral("S18-06"));
  auto* clh = new SectionHeader(QStringLiteral("이 클라이언트"), SectionHeader::Level::Group, client);
  clh->setHelp(QStringLiteral("S18-06 이 PC 의 디코더"),
               QStringLiteral("이 PC 가 영상을 얼마나 무리 없이 풀고 있는지 봅니다."),
               QStringLiteral("과부하면 타일이 몰래 품질을 낮추지 않고 I-frame 전용(I-ONLY)으로 바꾸며 타일에 표시합니다. 여기의 '자동 조치' 는 그 "
                              "타일 수입니다. 하드웨어 디코더가 모자라면 소프트웨어 디코더로 넘기며 CPU 가 오릅니다. GPU 는 이 PC 측정값입니다."));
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
  gpu_->setFont(ui::monoFont(m::kTextSm));
  render_ = addRow(2, QStringLiteral("렌더"), QStringLiteral("S18-06-render"));
  cg->addWidget(mutedLabel(QStringLiteral("자동 조치"), client), 3, 0);
  auto_action_ = new StatusText(client);
  auto_action_->setObjectName(QStringLiteral("S18-06-auto"));
  cg->addWidget(auto_action_, 3, 1);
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
      // 응답 없음 — 마지막 값을 흐리게 그대로 두고 1 · 2 · 4 · 8초 간격으로 다시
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
      self->applyOffline();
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
    if (!self->staleShown())
      self->updated_->setText(QStringLiteral("갱신 ") +
                              ui::kit::formatTime(self->last_ok_us_, ui::kit::TimeFormat::Time, self->deps_.zone));
    self->cards_state_->showReady();
    self->applyHealth();
    self->reloadCluster();
    self->reloadVolumes();
  });
}

void HealthPage::wentOffline() { applyOffline(); }

// 서버 응답 없음 띠 — 경과 = 마지막으로 값을 받은 때부터(받은 적이 없으면 처음 실패한 때부터). 예시(서버 끊김)는 고른 때 값을 마지막 값으로 본다.
void HealthPage::applyOffline() {
  const bool shown = staleShown();
  const bool real = offline();
  offline_band_->setVisible(shown);
  if (!shown) {
    body_->setGraphicsEffect(nullptr);
    updated_->setText(last_ok_us_ > 0 ? QStringLiteral("갱신 ") + ui::kit::formatTime(last_ok_us_, ui::kit::TimeFormat::Time, deps_.zone)
                                      : QStringLiteral("갱신 —"));
    refreshIssues();
    return;
  }
  // 예시(서버 끊김)는 고르기 18초 전 값을 마지막 값으로 본다(캔버스 "서버 응답 없음 18초")
  const qint64 last = real ? last_ok_us_ : preview_since_us_ - kPreviewStaleAgeUs;
  const qint64 base = last > 0 ? last : offline_since_us_;
  offline_text_->set(Mark::Warn, QStringLiteral("서버 응답 없음 %1").arg(durationText(now() - base)));
  offline_detail_->setText(last > 0 ? QStringLiteral("아래는 %1 값 · 다시 연결 중")
                                          .arg(ui::kit::formatTime(last, ui::kit::TimeFormat::Time, deps_.zone))
                                    : QStringLiteral("받은 값 없음 · 다시 연결 중"));
  if (last > 0) updated_->setText(QStringLiteral("마지막 ") + ui::kit::formatTime(last, ui::kit::TimeFormat::Time, deps_.zone));
  offline_retry_->setEnabled(real);
  offline_retry_->setToolTip(real ? QStringLiteral("지금 다시 묻습니다") : QStringLiteral("예시 화면 — 실제로 끊긴 것이 아닙니다"));
  // 직전 값을 흐리게 유지(공통 규칙 — 오류)
  if (!body_->graphicsEffect()) {
    auto* dim = new QGraphicsOpacityEffect(body_);
    dim->setOpacity(0.55);
    body_->setGraphicsEffect(dim);
  }
  refreshIssues();
}

bool HealthPage::cryptoShown() const { return preview_ == Preview::Crypto || (has_info_ && cryptoError(info_.kcrypto_state)); }

qint64 HealthPage::cryptoSince() const {
  if (crypto_since_us_ > 0) return crypto_since_us_;
  return preview_since_us_ > 0 ? preview_since_us_ - kPreviewCryptoAgeUs : now();
}

QString HealthPage::selfNode() const {
  return cluster_.valid && !cluster_.self_node.isEmpty() ? cluster_.self_node : QStringLiteral("이 노드");
}

QString HealthPage::peerNode() const {
  return cluster_.valid && !cluster_.peer_node.isEmpty() ? cluster_.peer_node : QStringLiteral("다른 노드");
}

void HealthPage::setPreview(Preview p) {
  preview_ = p;
  preview_since_us_ = p == Preview::Now ? 0 : now();
  if (QAbstractButton* b = preview_group_->button(static_cast<int>(p))) b->setChecked(true);
  preview_note_->setVisible(p != Preview::Now);
  // 캔버스: 보기를 바꾸면 재초기화 단계는 처음으로
  if (reinit_state_ != QLatin1String("busy")) reinit_state_ = QStringLiteral("idle");
  if (has_info_) applyHealth();
  else applyCrypto();
  refreshGrid();
  applyLinks();
  applyCluster();
  applyOffline();
}

void HealthPage::applyHealth() {
  const HealthInfo& h = info_;
  if (cryptoError(h.kcrypto_state) && crypto_since_us_ == 0) crypto_since_us_ = now();
  if (!cryptoError(h.kcrypto_state)) crypto_since_us_ = 0;
  refreshGrid();

  const ResourceMetric* disk = metricOf(h.server, ResourceKind::Disk);
  if (!(disk && disk->percent >= 0) && storage_volumes_.percent >= 0) disk = &storage_volumes_;  // health 에 volumes 가 없을 때
  if (disk && disk->percent >= 0) {
    const ResourceLevel lv = levelOf(disk->percent);
    storage_card_->set(lv == ResourceLevel::Danger ? Mark::Critical : markFor(lv == ResourceLevel::Warn ? Tone::Warn : Tone::Normal),
                       QStringLiteral("%1%").arg(std::lround(disk->percent)),
                       disk->detail.isEmpty() ? QStringLiteral("가장 찬 볼륨") : disk->detail,
                       lv == ResourceLevel::Danger ? Tone::Bad : lv == ResourceLevel::Warn ? Tone::Warn : Tone::Normal);
  } else {
    storage_card_->set(QStringLiteral("—"), QStringLiteral("서버 준비 중 · 볼륨 사용량"), Tone::Muted);
  }

  applyCrypto();
  applyCluster();
  applyTime();
  refreshIssues();
}

void HealthPage::reloadVolumes() {
  const ResourceMetric* disk = metricOf(info_.server, ResourceKind::Disk);
  const quint64 gen = ++vgen_;
  if (!deps_.rest || (disk && disk->percent >= 0) || !can(kStorageManage)) {
    storage_volumes_ = {};
    return;
  }
  QPointer<HealthPage> self(this);
  deps_.rest->get(kVolumes, [self, gen](net::ApiResult r) {
    if (!self || gen != self->vgen_) return;
    if (!r.ok) return;  // 응답 없음 · 거절 — 직전 값 그대로
    const json items = r.body.is_object() ? r.body.value("items", json::array()) : json::array();
    const ResourceSnapshot snap = sysmon::fromHealthJson({{"volumes", items}});
    const ResourceMetric* m = metricOf(snap, ResourceKind::Disk);
    self->storage_volumes_ = m ? *m : ResourceMetric{};
    self->applyHealth();
  });
}

// GET /cluster/status — cluster.manage 가 있을 때만 묻는다(없으면 이 노드 역할만). S18-02 이중화 카드 · S18-07 ② 에 쓴다.
void HealthPage::reloadCluster() {
  if (!deps_.rest) return;
  // 앞서 보낸 요청의 응답은 버린다(권한이 빠진 뒤에 도착해 값을 되살리지 않게)
  const quint64 gen = ++cgen_;
  if (!can(kClusterManage)) {
    cluster_ = {};
    cluster_status_ = 403;
    applyCluster();
    return;
  }
  QPointer<HealthPage> self(this);
  deps_.rest->get(kCluster, [self, gen](net::ApiResult r) {
    if (!self || gen != self->cgen_) return;
    // 응답 없음 — 직전 값을 그대로 둔다(공통 규칙). 서버 끊김 띠는 /system/health 가 띄운다.
    if (!r.ok && r.error.http_status == 0 && self->cluster_.valid) return;
    self->cluster_status_ = r.ok ? 200 : r.error.http_status;
    self->cluster_ = r.ok ? clusterBrief(r.body, self->now()) : ClusterBrief{};
    self->applyCluster();
  });
}

void HealthPage::applyCluster() {
  const bool crypto = cryptoShown();
  if (cluster_.valid) {
    QString detail = cluster_.detail;
    if (crypto) {
      // 캔버스(암호 ERROR): "B 승격 가능 · 증인 정상" — 복제 지연 대신 승격할 수 있는지
      QStringList parts{cluster_.standby_ready ? QStringLiteral("%1 승격 가능").arg(cluster_.standby_name)
                                               : QStringLiteral("승격할 Standby 없음")};
      for (const QString& p : cluster_.detail.split(QStringLiteral(" · "), Qt::SkipEmptyParts))
        if (!p.startsWith(QStringLiteral("복제 지연"))) parts << p;
      detail = parts.join(QStringLiteral(" · "));
    }
    const bool bad = crypto && !cluster_.standby_ready;
    cluster_card_->set(bad ? Mark::Bad : cluster_.warn ? Mark::Warn : Mark::Ok, cluster_.value, detail,
                       bad ? Tone::Bad : cluster_.warn ? Tone::Warn : Tone::Ok);
  } else if (has_info_ && !info_.role.isEmpty()) {
    const bool active = info_.role == QLatin1String("active");
    const QString why = cluster_status_ == 403 ? QStringLiteral(" · 상대 노드는 cluster.manage 필요")
                        : cluster_status_ == 404 || cluster_status_ == 501 ? QStringLiteral(" · 상대 노드는 서버 준비 중")
                                                                           : QString();
    cluster_card_->set(active ? Mark::Ok : Mark::Idle, active ? QStringLiteral("Active") : QStringLiteral("Standby"),
                       QStringLiteral("이 노드%1%2").arg(info_.epoch >= 0 ? QStringLiteral(" · epoch %1").arg(info_.epoch) : QString(), why),
                       active ? Tone::Ok : Tone::Normal);
  } else {
    cluster_card_->set(QStringLiteral("—"), QStringLiteral("서버 응답에 없음"), Tone::Muted);
  }

  // S18-07 ② — 상대 노드 · 예상 공백
  if (cluster_.valid && cluster_.standby_ready) {
    switch_state_->set(Mark::Ok, QStringLiteral("%1 Standby 정상").arg(cluster_.standby_name), Tone::Normal);
  } else if (cluster_.valid) {
    switch_state_->set(Mark::Bad, QStringLiteral("승격할 Standby 없음"), Tone::Bad);
  } else if (cluster_status_ == 403) {
    switch_state_->set(Mark::None, QStringLiteral("상대 노드 상태는 cluster.manage 필요"), Tone::Muted);
  } else {
    switch_state_->set(Mark::None, cluster_status_ == 0 ? QStringLiteral("상대 노드 확인 중") : QStringLiteral("상대 노드 상태 못 받음"),
                       Tone::Muted);
  }
  const QString gap = expectedSwitchGap(link_summary_);
  switch_text_->setText(gap.isEmpty() ? QStringLiteral("· 예상 공백은 이중화 화면에서") : QStringLiteral("· ") + gap);
  switch_text_->setToolTip(QStringLiteral("예상 공백 = 승격 0.3~1초 + 카메라 빠른 재연결(오늘 실측 평균 ~ 최대)"));
  applyCryptoCard();
}

// 노드 이름(이중화 상태를 받은 뒤 바뀐다) · S18-02 암호 모듈 카드 · S18-05 이 노드 줄 · S18-07 ② ③ 글
void HealthPage::applyCryptoCard() {
  const QString self = selfNode();
  const QString peer = peerNode();
  if (cluster_.valid && !cluster_.self_node.isEmpty()) {
    node_name_->setText(self);
  } else if (has_info_ && !info_.role.isEmpty()) {
    node_name_->setText(info_.role == QLatin1String("active") ? QStringLiteral("이 노드 · Active") : QStringLiteral("이 노드 · Standby"));
  }
  peer_name_->setText(cluster_.valid && !cluster_.peer_node.isEmpty() ? peer : QStringLiteral("상대 노드"));
  step2_title_->setText(QStringLiteral("<b>2</b>&nbsp; %1 로 전환").arg(peer));
  if (auto* s3 = findChild<QLabel*>(QStringLiteral("S18-07-step3-text")))
    s3->setText(QStringLiteral("ERROR 60초 지속 시 %1 승격").arg(peer));
  if (!has_info_ && !cryptoShown()) return;

  // 그리는 상태 — 예시(암호 ERROR)면 ERROR
  const QString state = has_info_ ? info_.kcrypto_state : QString();
  const QString shown = cryptoShown() && !cryptoError(state) ? QStringLiteral("ERROR") : state;
  if (shown.isEmpty()) {
    crypto_card_->set(QStringLiteral("—"), QStringLiteral("서버 응답에 없음"), Tone::Muted);
    node_state_->set(Mark::None, QStringLiteral("—"), Tone::Muted);
    return;
  }
  const Tone t = cryptoOk(shown) ? Tone::Ok : cryptoError(shown) ? Tone::Bad : Tone::Warn;
  const QString at = ui::kit::formatTime(cryptoSince(), ui::kit::TimeFormat::Time, deps_.zone);
  const QString since = cryptoError(shown) ? QStringLiteral("%1 · %2 부터").arg(self, at)
                                           : QStringLiteral("%1 · 자가시험 시각은 서버 준비 중").arg(self);
  crypto_card_->set(shown, since, t);
  node_state_->set(markFor(t), cryptoError(shown) ? QStringLiteral("%1 · %2").arg(shown, at) : shown, t);
}

// 녹화 카드 — 닫힌 세그먼트 기준(녹화 무결성)을 먼저, 아직이면 서버의 녹화 채널 STREAMING 수
void HealthPage::applyRecordingCard() {
  const bool crypto = cryptoShown();
  if (has_integrity_ && !shown_rows_.empty()) {
    int total = 0, none = 0, ongoing = 0, gaps = 0;
    for (const auto& row : shown_rows_) {
      ++total;
      const bool no_rec = std::all_of(row.cells.begin(), row.cells.end(),
                                      [](Cell c) { return c == Cell::NoRecording || c == Cell::Future; });
      if (no_rec) ++none;
      else if (row.ongoing) ++ongoing;
      if (row.problem()) ++gaps;
    }
    const int closed = total - none - ongoing;
    const Tone t = ongoing > 0 ? Tone::Bad : gaps > 0 ? Tone::Warn : Tone::Ok;
    QStringList d{QStringLiteral("공백 %1").arg(gaps)};
    if (none > 0) d << QStringLiteral("기록 없음 %1").arg(none);
    // 캔버스(암호 ERROR): "암호 모듈 ERROR · 2분 14초"
    if (crypto) d = QStringList{QStringLiteral("암호 모듈 ERROR"), durationText(now() - cryptoSince())};
    rec_card_->set(QStringLiteral("%1 / %2").arg(closed).arg(total), d.join(QStringLiteral(" · ")), t);
    return;
  }
  if (crypto && has_info_ && info_.cameras >= 0) {
    rec_card_->set(QStringLiteral("0 / %1").arg(info_.cameras),
                   QStringLiteral("암호 모듈 ERROR · %1").arg(durationText(now() - cryptoSince())), Tone::Bad);
    return;
  }
  if (has_info_ && info_.cameras >= 0 && info_.recording >= 0) {
    const bool all = info_.recording >= info_.cameras;
    rec_card_->set(QStringLiteral("%1 / %2").arg(info_.recording).arg(info_.cameras),
                   QStringLiteral("녹화 채널 STREAMING 기준 · 무결성 확인 중"), all ? Tone::Ok : Tone::Bad);
  } else {
    rec_card_->set(QStringLiteral("—"), QStringLiteral("서버 응답에 없음"), Tone::Muted);
  }
}

void HealthPage::applyCrypto() {
  const bool real = has_info_ && cryptoError(info_.kcrypto_state);
  const bool error = cryptoShown();
  crypto_band_->setVisible(error);
  crypto_band_->setProperty("preview", error && !real);
  if (!error) {
    reinit_state_ = QStringLiteral("idle");
  } else {
    const qint64 since = cryptoSince();
    const qint64 elapsed = now() - since;
    // 멈춘 카메라 수 = 녹화하던 카메라(무결성 24시간 기록이 있는 줄), 아직 모르면 서버의 카메라 수
    const int cams = has_integrity_ && !integrity_.empty() ? recordingRows(integrity_) : has_info_ ? info_.cameras : -1;
    crypto_stop_->setText(QStringLiteral("%1 녹화 중지 %2%3")
                              .arg(info_.role == QLatin1String("standby") ? selfNode() + QStringLiteral("(Standby)") : selfNode())
                              .arg(durationText(elapsed))
                              .arg(cams >= 0 ? QStringLiteral(" · %1대").arg(cams) : QString()));
    crypto_since_->setText(QStringLiteral("%1 부터 · 감사 · 경보 보고")
                               .arg(ui::kit::formatTime(since, ui::kit::TimeFormat::Time, deps_.zone)));
    const qint64 left = kDemoteUs - elapsed;
    demote_->setText(left > 0 ? QStringLiteral("%1초 남음").arg((left + kSecUs - 1) / kSecUs)
                              : QStringLiteral("강등 시각 지남 · 승격 대기"));
  }
  const bool fail = reinit_state_ == QLatin1String("fail");
  const bool ok = reinit_state_ == QLatin1String("ok");
  reinit_hint_->setVisible(!fail && !ok);
  reinit_result_->setVisible(fail || ok);
  reinit_time_->setVisible(fail || ok);
  if (fail) reinit_result_->set(Mark::Bad, QStringLiteral("실패 · %1").arg(reinit_message_));
  if (ok) reinit_result_->set(Mark::Ok, QStringLiteral("재초기화 끝 · 상태 다시 확인 중"));
  if (fail || ok)
    reinit_time_->setText(QStringLiteral("%1 · 감사 기록됨").arg(ui::kit::formatTime(reinit_at_us_, ui::kit::TimeFormat::Time, deps_.zone)));
  reinit_->setVisible(!fail);
  reinit_again_->setVisible(fail);
  // 예시(암호 ERROR)에서도 단추는 켠다 — 누르면 서버에 보내지 않고 캔버스와 같은 실패 결과 모양을 예시로 보인다(runReinit)
  const bool allowed = can(kSystemConfig);
  for (QPushButton* b : {reinit_, reinit_again_}) {
    b->setEnabled(allowed && error && reinit_state_ != QLatin1String("busy"));
    b->setToolTip(!allowed ? ui::kit::permissionTooltip(kSystemConfig)
                  : !real  ? QStringLiteral("예시 — 서버에 보내지 않고 재초기화가 KAT 에서 실패했을 때의 모양을 봅니다")
                           : QStringLiteral("자가시험부터 다시 합니다 — 비밀번호 재인증 · 사유"));
  }
  ui::kit::setButtonBusy(reinit_, reinit_state_ == QLatin1String("busy"));
  // S18-05 자가시험 — 재초기화가 자가시험(KAT)에서 실패했으면 그 시각, ERROR 면 "이후 ERROR", 그 밖은 서버 준비 중
  if (error && fail && reinit_kat_) {
    selftest_->set(Mark::Bad,
                   QStringLiteral("%1 재시험 실패").arg(ui::kit::formatTime(reinit_at_us_, ui::kit::TimeFormat::Time, deps_.zone)),
                   Tone::Bad);
  } else if (error) {
    selftest_->set(Mark::None, QStringLiteral("이후 ERROR · 시각은 서버 준비 중"), Tone::Muted);
  } else {
    selftest_->set(Mark::None, QStringLiteral("서버 준비 중"), Tone::Muted);
  }
}

void HealthPage::runReinit() {
  if (!cryptoShown() || !can(kSystemConfig) || reinit_state_ == QLatin1String("busy")) return;
  if (has_info_ && cryptoError(info_.kcrypto_state)) {
    askReinit();
    return;
  }
  // 예시 — 캔버스 runReinit(idle → fail). 서버에 아무것도 보내지 않는다.
  reinit_state_ = QStringLiteral("fail");
  reinit_message_ = QStringLiteral("KAT ARIA-256-GCM 불일치(예시)");
  reinit_kat_ = true;
  reinit_at_us_ = now();
  applyCrypto();
}

QDialog* HealthPage::askReinit() {
  if (!deps_.rest || !can(kSystemConfig) || reinit_state_ == QLatin1String("busy")) return nullptr;
  if (!has_info_ || !cryptoError(info_.kcrypto_state)) return nullptr;
  const QString name = QStringLiteral("S18-07-reinit-dialog");
  auto* dlg = new QDialog(this);
  dlg->setObjectName(name);
  dlg->setWindowTitle(QStringLiteral("암호 모듈 재초기화"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  dlg->setMinimumWidth(m::kDialogSmall);
  auto* col = new QVBoxLayout(dlg);
  col->setContentsMargins(m::kDialogPad, m::kDialogPad, m::kDialogPad, m::kSpaceLg);
  col->setSpacing(m::kSpaceMd);
  auto* head = new QLabel(QStringLiteral("암호 모듈 재초기화"), dlg);
  head->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  col->addWidget(head);
  auto* text = new QLabel(QStringLiteral("자가시험(KAT)부터 다시 합니다. 통과하면 멈춘 녹화를 다시 엽니다. 사유와 함께 감사 로그에 남습니다."), dlg);
  text->setWordWrap(true);
  col->addWidget(text);
  auto* reason = new QLineEdit(dlg);
  reason->setObjectName(name + QStringLiteral("-reason"));
  col->addWidget(new ui::kit::FormRow(QStringLiteral("사유"), reason, dlg, true));
  auto* password = new QLineEdit(dlg);
  password->setObjectName(name + QStringLiteral("-password"));
  password->setEchoMode(QLineEdit::Password);
  col->addWidget(new ui::kit::FormRow(QStringLiteral("내 비밀번호(재인증)"), password, dlg, true));
  auto* buttons = new QHBoxLayout;
  buttons->addStretch(1);
  auto* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), dlg);
  cancel->setObjectName(name + QStringLiteral("-cancel"));
  cancel->setDefault(true);
  connect(cancel, &QPushButton::clicked, dlg, &QDialog::reject);
  buttons->addWidget(cancel);
  auto* ok = ui::kit::primaryButton(QStringLiteral("재초기화"), dlg);
  ok->setObjectName(name + QStringLiteral("-ok"));
  ok->setAutoDefault(false);
  auto check = [ok, password, reason] { ok->setEnabled(!password->text().isEmpty() && !reason->text().trimmed().isEmpty()); };
  connect(password, &QLineEdit::textChanged, dlg, check);
  connect(reason, &QLineEdit::textChanged, dlg, check);
  check();
  connect(ok, &QPushButton::clicked, dlg, &QDialog::accept);
  buttons->addWidget(ok);
  col->addLayout(buttons);
  QPointer<HealthPage> self(this);
  connect(dlg, &QDialog::accepted, this, [self, password, reason] {
    if (!self) return;
    const json body = {{"password", ss(password->text())}, {"reason", ss(reason->text().trimmed())}};
    password->clear();  // 창이 지워지기 전이라도 비밀번호를 남기지 않는다
    self->reinit_state_ = QStringLiteral("busy");
    self->applyCrypto();
    self->deps_.rest->post(kReinit, body, [self](net::ApiResult r) {
      if (!self) return;
      self->reinit_at_us_ = self->now();
      if (r.ok) {
        self->reinit_state_ = QStringLiteral("ok");
      } else {
        self->reinit_state_ = QStringLiteral("fail");
        const int st = r.error.http_status;
        // 서버가 재초기화를 해 보고 실패를 돌려준 것(자가시험 결과) — 인증 · 권한 · 응답 없음 · 서버 준비 중이 아니다
        self->reinit_kat_ = st != 0 && st != 401 && st != 403 && st != 404 && st != 405 && st != 501;
        self->reinit_message_ = st == 0     ? QStringLiteral("서버 응답 없음")
                                : st == 401 ? QStringLiteral("비밀번호가 맞지 않습니다")
                                : st == 403 ? QStringLiteral("권한 없음 · system.config 필요")
                                : (st == 404 || st == 405 || st == 501) ? QStringLiteral("서버 준비 중")
                                : r.error.message.isEmpty() ? QStringLiteral("HTTP %1").arg(st)
                                                            : r.error.message;
      }
      self->applyCrypto();
      self->reloadHealth();
    });
  });
  dlg->open();
  return dlg;
}

void HealthPage::resetServerSelftest() {
  ++selftest_gen_;  // 앞 세션에서 보낸 요청의 응답은 버린다
  const bool allowed = can(kSystemConfig) || can(kAuditView);
  for (QWidget* w : {static_cast<QWidget*>(server_selftest_name_), static_cast<QWidget*>(server_selftest_),
                     static_cast<QWidget*>(server_selftest_run_)})
    w->setVisible(allowed);
  server_selftest_->set(Mark::None, QStringLiteral("지금 실행해 결과를 봅니다"), Tone::Muted);
  server_selftest_->setToolTip({});
  ui::kit::setButtonBusy(server_selftest_run_, false);
  server_selftest_run_->setEnabled(true);
  if (!allowed || !deps_.rest) return;
  // spare 11 · R21.7: 마지막 결과(시동 · 매일 · 지금 실행 중 가장 나중) — GET 은 돌리지 않으므로 감사 없음.
  // 읽지 못하면(옛 서버 · 권한) 안내 그대로 둔다
  QPointer<HealthPage> self(this);
  const quint64 gen = selftest_gen_;
  deps_.rest->get(kSelftest, [self, gen](net::ApiResult r) {
    if (!self || gen != self->selftest_gen_ || !r.ok || !r.body.is_object()) return;
    const json last = r.body.value("last", json());
    if (last.is_object()) self->showServerSelftest(last);
  });
}

void HealthPage::runServerSelftest() {
  if (!deps_.rest || !(can(kSystemConfig) || can(kAuditView))) return;
  server_selftest_run_->setEnabled(false);
  ui::kit::setButtonBusy(server_selftest_run_, true);
  QPointer<HealthPage> self(this);
  const quint64 gen = ++selftest_gen_;  // 아직 오지 않은 지난 결과(GET)가 이 실행 결과를 덮지 않게
  deps_.rest->post(kSelftest, json::object(), [self, gen](net::ApiResult r) {
    if (!self || gen != self->selftest_gen_) return;
    ui::kit::setButtonBusy(self->server_selftest_run_, false);
    self->server_selftest_run_->setEnabled(true);
    StatusText* st = self->server_selftest_;
    if (!r.ok) {
      const int code = r.error.http_status;
      st->setToolTip({});
      st->set(Mark::None,
              code == 404   ? QStringLiteral("이 구성에서는 서버 자체시험을 쓸 수 없습니다")
              : code == 403 ? ui::kit::permissionTooltip(kSystemConfig)
              : code == 0   ? QStringLiteral("서버 응답 없음")
                            : QStringLiteral("실행하지 못했습니다 · %1")
                                .arg(r.error.message.isEmpty() ? QStringLiteral("HTTP %1").arg(code) : r.error.message),
              Tone::Muted);
      return;
    }
    self->showServerSelftest(r.body);
  });
}

void HealthPage::showServerSelftest(const json& report) {
  StatusText* st = server_selftest_;
  {
    // 항목마다 통과 · 실패와 사유(서버 SelfTestRegistry 의 {name, ok, detail})
    int total = 0, failed = 0;
    QStringList lines;
    if (report.is_object() && report.contains("items") && report["items"].is_array())
      for (const json& i : report["items"]) {
        if (!i.is_object()) continue;
        ++total;
        const bool ok = i.value("ok", false);
        failed += !ok;
        const QString detail = qs(i.value("detail", std::string()));
        lines << QStringLiteral("%1 %2%3").arg(ok ? QStringLiteral("✓") : QStringLiteral("✕"), qs(i.value("name", std::string())),
                                              detail.isEmpty() ? QString() : QStringLiteral(" — ") + detail);
      }
    const bool all = report.is_object() && report.value("ok", false) && failed == 0;
    const qint64 ts = report.is_object() ? report.value("ts_us", qint64{0}) : 0;
    const std::string trigger = report.is_object() ? report.value("trigger", std::string()) : std::string();
    const QString when = trigger == "startup" ? QStringLiteral(" · 시동 검사") : trigger == "daily" ? QStringLiteral(" · 매일 검사") : QString();
    st->set(all ? Mark::Ok : Mark::Bad,
            QStringLiteral("%1 %2/%3 · %4%5")
                .arg(all ? QStringLiteral("통과") : QStringLiteral("실패"))
                .arg(all ? total : failed)
                .arg(total)
                .arg(ui::kit::formatTime(ts, ui::kit::TimeFormat::Time, deps_.zone), when),
            all ? Tone::Ok : Tone::Bad);
    // 사유는 서버 글 — 서식으로 해석하지 않게 이스케이프한다
    st->setToolTip(QStringLiteral("<qt>") + lines.join(QLatin1Char('\n')).toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")) +
                   QStringLiteral("</qt>"));
  }
}

QDialog* HealthPage::askDiagnostics() {
  if (!deps_.rest || !can(kSystemConfig) || !export_->isEnabled()) return nullptr;
  const QString name = QStringLiteral("S18-export-dialog");
  auto* dlg = new QDialog(this);
  dlg->setObjectName(name);
  dlg->setWindowTitle(QStringLiteral("진단 패키지 내보내기"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  dlg->setMinimumWidth(m::kDialogSmall);
  auto* col = new QVBoxLayout(dlg);
  col->setContentsMargins(m::kDialogPad, m::kDialogPad, m::kDialogPad, m::kSpaceLg);
  col->setSpacing(m::kSpaceMd);
  auto* head = new QLabel(QStringLiteral("진단 패키지 내보내기"), dlg);
  head->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  col->addWidget(head);
  auto* text = new QLabel(QStringLiteral("마스킹된 로그 최근 7일 · 상태 · 비밀 필드를 지운 설정 · 지표 · 자가시험 결과를 묶습니다. 비밀번호 · 키 · "
                                         "토큰 · 사용자 목록은 넣지 않습니다. 사유와 함께 감사 기록에 남습니다."),
                          dlg);
  text->setWordWrap(true);
  col->addWidget(text);
  auto* reason = new QLineEdit(dlg);
  reason->setObjectName(name + QStringLiteral("-reason"));
  reason->setPlaceholderText(QStringLiteral("예: 녹화 공백 원인 분석 — 공급사 전달"));
  col->addWidget(new ui::kit::FormRow(QStringLiteral("사유"), reason, dlg, true));
  auto* password = new QLineEdit(dlg);
  password->setObjectName(name + QStringLiteral("-password"));
  password->setEchoMode(QLineEdit::Password);
  password->setPlaceholderText(QStringLiteral("비우면 걸지 않습니다"));
  col->addWidget(new ui::kit::FormRow(QStringLiteral("패키지 비밀번호(선택)"), password, dlg));
  auto* buttons = new QHBoxLayout;
  buttons->addStretch(1);
  auto* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), dlg);
  cancel->setObjectName(name + QStringLiteral("-cancel"));
  cancel->setDefault(true);
  connect(cancel, &QPushButton::clicked, dlg, &QDialog::reject);
  buttons->addWidget(cancel);
  auto* ok = ui::kit::primaryButton(QStringLiteral("내보내기"), dlg);
  ok->setObjectName(name + QStringLiteral("-ok"));
  ok->setAutoDefault(false);
  auto check = [ok, reason] { ok->setEnabled(!reason->text().trimmed().isEmpty()); };
  connect(reason, &QLineEdit::textChanged, dlg, check);
  check();
  connect(ok, &QPushButton::clicked, dlg, &QDialog::accept);
  buttons->addWidget(ok);
  col->addLayout(buttons);
  QPointer<HealthPage> self(this);
  connect(dlg, &QDialog::accepted, this, [self, password, reason] {
    if (!self) return;
    json body = {{"reason", ss(reason->text().trimmed())}};
    if (!password->text().isEmpty()) body["password"] = ss(password->text());
    password->clear();
    self->export_->setEnabled(false);
    ui::kit::setButtonBusy(self->export_, true);
    self->deps_.rest->post(kDiagnostics, body, [self](net::ApiResult r) {
      if (!self) return;
      ui::kit::setButtonBusy(self->export_, false);
      self->export_->setEnabled(self->can(kSystemConfig));
      if (r.ok) {
        self->saveDiagnostics(r.body, r.bytes, r.filename);
        return;
      }
      const int st = r.error.http_status;
      const QString why = st == 0     ? QStringLiteral("서버 응답 없음")
                          : st == 403 ? ui::kit::permissionTooltip(kSystemConfig)
                          : (st == 404 || st == 405 || st == 501)
                              ? QStringLiteral("서버 준비 중 — POST %1").arg(kDiagnostics)
                          : r.error.message.isEmpty() ? QStringLiteral("HTTP %1").arg(st)
                                                      : r.error.message;
      self->export_->setProperty("result", QStringLiteral("fail"));
      ui::kit::Toast::post(self->window(), QStringLiteral("진단 패키지를 만들지 못했습니다 · %1").arg(why));
    });
  });
  dlg->open();
  return dlg;
}

// 받은 패키지를 파일로 — 서버(app/diagnostics.cpp)는 zip 바이트를 그대로 준다(Content-Disposition 의 파일 이름 ·
// 비밀번호를 걸면 application/octet-stream 의 .zip.nvrdiag). 파일 응답이면 그 바이트 그대로 받은 이름으로,
// {name, content_b64} 면 그 바이트를, 그 밖의 JSON 이면 받은 그대로 .json 으로 저장한다.
void HealthPage::saveDiagnostics(const json& body, const QByteArray& raw, const QString& filename) {
  const QString stamp = QDateTime::fromMSecsSinceEpoch(now() / 1000, deps_.zone).toString(QStringLiteral("yyyyMMdd-HHmmss"));
  QByteArray bytes;
  QString suggested;
  if (!raw.isEmpty()) {
    bytes = raw;
    suggested = !filename.isEmpty() ? filename : QStringLiteral("nvr-diagnostics-%1.zip").arg(stamp);
  } else if (body.is_object() && body.contains("content_b64") && body["content_b64"].is_string()) {
    bytes = QByteArray::fromBase64(QByteArray::fromStdString(body["content_b64"].get<std::string>()));
    suggested = body.contains("name") && body["name"].is_string() ? qs(body["name"].get<std::string>())
                                                                  : QStringLiteral("nvr-diagnostics-%1.zip").arg(stamp);
  } else {
    bytes = QByteArray::fromStdString(body.dump(2));
    suggested = QStringLiteral("nvr-diagnostics-%1.json").arg(stamp);
  }
  const QString path = deps_.save_path ? deps_.save_path(suggested)
                                       : QFileDialog::getSaveFileName(this, QStringLiteral("진단 패키지 저장"), suggested);
  if (path.isEmpty()) return;
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    export_->setProperty("result", QStringLiteral("fail"));
    ui::kit::Toast::post(window(), QStringLiteral("저장하지 못했습니다 · %1").arg(f.errorString()));
    return;
  }
  f.write(bytes);
  f.close();
  export_->setProperty("result", QStringLiteral("saved"));
  export_->setProperty("path", path);
  ui::kit::Toast::post(window(), QStringLiteral("진단 패키지를 저장했습니다 · %1").arg(path));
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
    self->reloadLinks(ids);
    if (ids.isEmpty()) {
      self->integrity_.clear();
      self->has_integrity_ = true;
      self->integrity_state_->showEmpty(QStringLiteral("등록된 카메라가 없습니다"),
                                        QStringLiteral("카메라 검색에서 카메라를 등록하면 녹화 무결성을 봅니다."));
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
      self->integrity_opt_ = opt;
      self->integrity_ = integrityFromTimeline(tr.body, opt);
      self->has_integrity_ = true;
      self->integrity_state_->showReady();
      self->refreshGrid();
      self->applyCrypto();
    });
  });
}

// 무결성 칸 다시 그리기 — 암호 ERROR(실제 · 예시)면 녹화하던 카메라의 지금 칸을 진행 중 공백으로(색인은 세그먼트가 닫혀야 안다)
void HealthPage::refreshGrid() {
  shown_rows_ = integrity_;
  if (has_integrity_ && cryptoShown()) applyCryptoStop(shown_rows_, integrity_opt_, cryptoSince());
  grid_->setRows(shown_rows_, names_, integrity_opt_.from_us, deps_.zone);
  applyIntegrity();
  applyRecordingCard();
}

// 카메라별 진단 — 연결 상태 · 오늘 끊김 · 빠른 재연결 시간 · 카메라 시계 차이(camera.manage). 무결성과 같은 주기.
void HealthPage::reloadLinks(const QStringList& ids) {
  const quint64 gen = ++lgen_;
  if (ids.isEmpty()) {
    links_.clear();
    links_ready_ = true;
    applyLinks();
    return;
  }
  auto pending = std::make_shared<int>(static_cast<int>(ids.size()));
  auto got = std::make_shared<std::map<QString, CameraLink>>();
  auto denied = std::make_shared<bool>(false);
  QDateTime day = QDateTime::fromMSecsSinceEpoch(now() / 1000, deps_.zone);
  day.setTime(QTime(0, 0));
  const qint64 day_start = day.toMSecsSinceEpoch() * 1000;
  QPointer<HealthPage> self(this);
  for (const QString& id : ids) {
    const QString path = QStringLiteral("/api/v1/cameras/%1/diagnostics").arg(QString::fromLatin1(QUrl::toPercentEncoding(id)));
    deps_.rest->get(path, [self, gen, id, pending, got, denied, day_start](net::ApiResult r) {
      if (!self || gen != self->lgen_) return;
      if (r.ok) (*got)[id] = cameraLink(id, diagnosticsFromJson(r.body), day_start);
      else if (r.error.http_status == 403) *denied = true;
      if (--*pending > 0) return;
      self->links_ = std::move(*got);
      self->links_denied_ = *denied && self->links_.empty();
      self->links_ready_ = true;
      // 시계 차이가 2초를 넘은 때를 기억한다(1분 이어지면 경고)
      const qint64 t = self->now();
      QMap<QString, qint64> since;
      for (const auto& [cam, l] : self->links_)
        if (l.skew_ms && skewAlert(*l.skew_ms)) since[cam] = self->skew_since_.value(cam, t);
      self->skew_since_ = since;
      self->applyLinks();
    });
  }
}

std::vector<std::pair<QString, qint64>> HealthPage::skewedCameras(bool confirmed) const {
  std::vector<std::pair<QString, qint64>> out;
  const qint64 t = now();
  for (const auto& [cam, l] : links_) {
    if (!l.skew_ms || !skewAlert(*l.skew_ms)) continue;
    const bool held = t - skew_since_.value(cam, t) >= kSkewHoldUs;
    if (held == confirmed) out.emplace_back(cam, *l.skew_ms);
  }
  std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return std::llabs(a.second) > std::llabs(b.second); });
  return out;
}

void HealthPage::applyLinks() {
  if (links_denied_) {
    conn_card_->set(QStringLiteral("—"), ui::kit::permissionTooltip(kCameraManage), Tone::Muted);
  } else if (links_ready_) {
    const LinkSummary s = summarizeLinks([this] {
      std::vector<CameraLink> v;
      for (const auto& [cam, l] : links_) v.push_back(l);
      return v;
    }());
    link_summary_ = s;
    QStringList d;
    if (cryptoShown()) {
      // 캔버스(암호 ERROR): 카메라는 붙어 있어도 저장되지 않는다 — "연결됨" ≠ "녹화됨"
      d << QStringLiteral("연결은 유지 · 저장 안 됨");
    } else {
      if (s.fast_avg_ms >= 0) d << QStringLiteral("재연결 평균 %1초").arg(s.fast_avg_ms / 1000.0, 0, 'f', 2);
      d << QStringLiteral("오늘 끊김 %1").arg(s.drops_today);
    }
    conn_card_->set(QStringLiteral("%1 / %2").arg(s.connected).arg(s.total), d.join(QStringLiteral(" · ")),
                    s.connected < s.total || cryptoShown() ? Tone::Warn : Tone::Ok);
    // [진단] = 붙지 않은 첫 카메라(없으면 무결성 첫 문제 카메라)
    for (const auto& [cam, l] : links_)
      if (l.state != QLatin1String("streaming")) {
        diag_camera_ = cam;
        break;
      }
  }
  applyCluster();
  applyTime();
  refreshIssues();
}

void HealthPage::applyTime() {
  if (!has_info_ && !links_ready_) {
    time_state_->showLoading();
    return;
  }
  // 미리 만든 줄에 글만 채운다(applyTime 은 흐림 효과가 걸린 동안에도 불린다)
  size_t row = 0;
  auto add = [&](const QString& target, const QString& offset, Mark mark, const QString& what, Tone tone, const QString& name) {
    if (row >= time_rows_.size()) return;
    const TimeRow& tr = time_rows_[row++];
    tr.target->setObjectName(name);
    tr.target->setText(target);
    tr.offset->setObjectName(name + QStringLiteral("-offset"));
    tr.offset->setText(offset);
    tr.state->setObjectName(name + QStringLiteral("-state"));
    tr.state->set(mark, what, tone);
    tr.state->label()->setFont(ui::uiFont(m::kTextSm, mark == Mark::Idle || mark == Mark::None ? QFont::Normal : QFont::DemiBold));
    for (QWidget* w : {static_cast<QWidget*>(tr.target), static_cast<QWidget*>(tr.offset), static_cast<QWidget*>(tr.state)}) w->show();
  };
  // 서버 시계
  if (has_info_ && info_.has_clock) {
    const QString src = info_.clock_source.isEmpty() ? QString() : QStringLiteral(" · NTP %1").arg(info_.clock_source);
    add(QStringLiteral("서버 시계") + src, QStringLiteral("%1%2초").arg(info_.clock_offset_ms < 0 ? QStringLiteral("−") : QStringLiteral("+"))
                                               .arg(std::llabs(info_.clock_offset_ms) / 1000.0, 0, 'f', 3),
        info_.clock_synced ? Mark::Ok : Mark::Critical, info_.clock_synced ? QStringLiteral("동기") : QStringLiteral("시각 미동기"),
        info_.clock_synced ? Tone::Ok : Tone::Bad, QStringLiteral("S18-04-server"));
  } else {
    add(QStringLiteral("서버 시계"), QStringLiteral("—"), Mark::None, has_info_ ? QStringLiteral("서버 응답에 없음") : QStringLiteral("확인 중"),
        Tone::Muted, QStringLiteral("S18-04-server"));
  }
  // 카메라 시계 — 경고(1분 이어짐) 먼저, 그다음 지켜보는 중
  const auto warn = skewedCameras(true);
  const auto watch = skewedCameras(false);
  int i = 0;
  const qint64 t = now();
  for (const auto& [cam, skew] : warn) {
    if (i >= kTimeCameras) break;
    add(names_.value(cam, cam).isEmpty() ? cam : names_.value(cam, cam), skewText(skew), Mark::Warn, QStringLiteral("시각 맞춤 권고"), Tone::Warn,
        QStringLiteral("S18-04-row-%1").arg(i++));
  }
  for (const auto& [cam, skew] : watch) {
    if (i >= kTimeCameras) break;
    add(names_.value(cam, cam).isEmpty() ? cam : names_.value(cam, cam), skewText(skew), Mark::Idle,
        QStringLiteral("지켜보는 중 %1초").arg((t - skew_since_.value(cam, t)) / kSecUs), Tone::Muted, QStringLiteral("S18-04-row-%1").arg(i++));
  }
  // 캔버스처럼 2초 넘게 어긋난 카메라만 줄로 보인다 — 나머지 수는 표의 툴팁
  auto* rows_box = time_grid_->parentWidget();
  if (links_ready_ && !links_denied_) {
    const int rest = static_cast<int>(links_.size()) - static_cast<int>(warn.size() + watch.size());
    rows_box->setToolTip(rest > 0 ? QStringLiteral("나머지 카메라 %1대는 서버 시계와 2초 안").arg(rest) : QString());
  } else if (links_denied_) {
    rows_box->setToolTip(QString());
    add(QStringLiteral("카메라 시계"), QStringLiteral("—"), Mark::None, ui::kit::permissionTooltip(kCameraManage), Tone::Muted,
        QStringLiteral("S18-04-cameras"));
  }
  for (size_t k = row; k < time_rows_.size(); ++k) {
    const TimeRow& tr = time_rows_[k];
    for (QWidget* w : {static_cast<QWidget*>(tr.target), static_cast<QWidget*>(tr.offset), static_cast<QWidget*>(tr.state)}) {
      w->hide();
      w->setObjectName(QString());
    }
  }
  rows_box->setProperty("rows", static_cast<int>(row));
  time_state_->showReady();

  // 경고 띠 · 일괄 NTP
  const int n = static_cast<int>(warn.size());
  ntp_band_->setVisible(n > 0 && !cryptoShown());
  if (n > 0) {
    ntp_title_->set(Mark::Warn, QStringLiteral("카메라 시계 어긋남 %1대").arg(n));
    QStringList names;
    for (const auto& [cam, skew] : warn) {
      if (names.size() >= 3) break;
      names << QStringLiteral("%1 %2").arg(names_.value(cam, cam), skewText(skew));
    }
    ntp_names_->setText(names.join(QStringLiteral(" · ")) + (n > 3 ? QStringLiteral(" 외 %1대").arg(n - 3) : QString()));
  }
  const bool allowed = can(kCameraManage);
  ntp_->setEnabled(n > 0 && allowed);
  ntp_->setToolTip(!allowed ? ui::kit::permissionTooltip(kCameraManage)
                   : n == 0 ? QStringLiteral("시각 맞춤 권고 카메라가 없습니다")
                            : QStringLiteral("권고 카메라 %1대에 서버 NTP 를 설정합니다 — 확인 뒤 적용").arg(n));
  const QString server = has_info_ && !info_.clock_source.isEmpty() ? info_.clock_source : QStringLiteral("서버 NTP");
  ntp_confirm_title_->setText(QStringLiteral("%1대에 NTP %2 설정").arg(n).arg(server));
  // 영향 범위 — 대상 이름
  QStringList targets;
  for (const auto& [cam, skew] : warn) targets << (names_.value(cam).isEmpty() ? cam : names_.value(cam));
  ntp_targets_->setText(QStringLiteral("대상: %1").arg(targets.join(QStringLiteral(", "))));
  ntp_check_label_->setText(QStringLiteral("확인하려면 대상 수 %1 을 입력합니다").arg(n));
  if (n == 0 || !allowed) setNtpOpen(false);
  else refreshNtpRun();
}

void HealthPage::setNtpOpen(bool open) {
  ntp_open_ = open && ntp_->isEnabled();
  ntp_confirm_->setVisible(ntp_open_);
  ntp_->setVisible(!ntp_open_);
  if (ntp_open_) {
    // 열 때마다 새로 — 사유 · 확인은 이전 것을 남기지 않는다
    ntp_reason_->clear();
    ntp_check_->clear();
    ntp_note_->hide();
  }
  refreshNtpRun();
}

void HealthPage::refreshNtpRun() {
  const int n = static_cast<int>(skewedCameras(true).size());
  const bool allowed = can(kCameraManage);
  const bool reason = !ntp_reason_->text().trimmed().isEmpty();
  const bool checked = n > 0 && ntp_check_->text().trimmed() == QString::number(n);
  ntp_apply_->setEnabled(ntp_open_ && allowed && reason && checked);
  ntp_apply_->setToolTip(!allowed  ? ui::kit::permissionTooltip(kCameraManage)
                         : !reason  ? QStringLiteral("사유를 적어야 합니다(감사 기록)")
                         : !checked ? QStringLiteral("대상 수 %1 을 입력해야 합니다").arg(n)
                                    : QStringLiteral("카메라 %1대에 NTP 를 설정합니다 — 카메라 일괄 NTP(ONVIF SetNTP)는 3단계 서버 "
                                                     "기능이라 지금은 보내지 않고 알립니다")
                                          .arg(n));
}

void HealthPage::runNtp() {
  if (!ntp_open_ || !ntp_apply_->isEnabled()) return;
  const int n = static_cast<int>(skewedCameras(true).size());
  setNtpOpen(false);  // closeNtp
  ntp_note_->set(Mark::Info,
                 QStringLiteral("보내지 않음 · 카메라 일괄 NTP(ONVIF SetNTP)는 서버 준비 중(3단계) — %1대 시계는 그대로").arg(n),
                 Tone::Muted);
  ntp_note_->show();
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
  const IntegrityRow* first = !shown_rows_.empty() && shown_rows_.front().problem() ? &shown_rows_.front() : nullptr;
  diag_link_->setVisible(first);
  if (first) {
    const QString cam = first->camera;
    const QString name = names_.value(cam);
    diag_link_->setText(QStringLiteral("%1 스트림 진단").arg(name.isEmpty() ? cam : name));
    diag_camera_ = cam;
  }
  refreshIssues();
}

void HealthPage::refreshIssues() {
  int n = 0;
  if (offline()) ++n;
  const bool crypto = cryptoShown();
  if (has_info_) {
    if (info_.cameras >= 0 && info_.recording >= 0 && info_.recording < info_.cameras && !has_integrity_) ++n;
    if (crypto || (!info_.kcrypto_state.isEmpty() && !cryptoOk(info_.kcrypto_state))) ++n;
    if (const ResourceMetric* d = metricOf(info_.server, ResourceKind::Disk); d && levelOf(d->percent) != ResourceLevel::Normal) ++n;
    if (info_.has_clock && !info_.clock_synced) ++n;
  } else if (crypto) {
    ++n;
  }
  // 암호 ERROR 가 만든 녹화 중지(진행 중 공백)는 암호 문제 하나로 센다 — 카메라마다 따로 세지 않는다(캔버스 4건 → 5건)
  for (const auto& row : integrity_) n += row.problem() ? 1 : 0;
  n += static_cast<int>(skewedCameras(true).size());
  issues_ = n;
  issue_badge_->setProperty("issues", n);
  if (!has_info_ && !offline() && !crypto) {
    issue_badge_->setKind(ui::kit::BadgeKind::Info);
    issue_badge_->setText(QStringLiteral("확인 중"));
  } else if (n > 0) {
    issue_badge_->setKind(crypto ? ui::kit::BadgeKind::Error : ui::kit::BadgeKind::Warning);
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
                                 : QStringLiteral("HW %1 %2 · SW %3").arg(names.join(QStringLiteral(", "))).arg(hw).arg(sw));
  render_->setText(with_fps == 0 ? QStringLiteral("—")
                                 : QStringLiteral("%1 fps · 타일 %2개 평균").arg(fps / with_fps, 0, 'f', 0).arg(with_fps));
  if (i_only == 0) auto_action_->set(Mark::Ok, QStringLiteral("없음"), Tone::Normal);
  else auto_action_->set(Mark::Warn, QStringLiteral("I-frame 전용 %1개").arg(i_only), Tone::Warn);
  const ResourceMetric* gpu = metricOf(local_, ResourceKind::Gpu);
  gpu_->setText(gpu && gpu->percent >= 0 ? QStringLiteral("%1%").arg(std::lround(gpu->percent)) : QStringLiteral("측정 불가"));
}

}  // namespace nvr::client::screens::health
