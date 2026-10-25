#include "screens/storage_cluster/cluster_page.h"

#include <algorithm>

#include <QCheckBox>
#include <QDateTime>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/camera_settings/settings_widgets.h"
#include "screens/storage_cluster/storage_cluster_widgets.h"
#include "ui/help_button.h"
#include "ui/kit/buttons.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/form_row.h"
#include "ui/kit/format_time.h"
#include "ui/kit/require_permission.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/kit/toolbar.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::storage_cluster {

namespace m = ui::metrics;
using camera_settings::cardHead;
using camera_settings::chipLabel;
using camera_settings::setChip;
using health::Card;
using health::Tone;
using nlohmann::json;

namespace {

const QString kStatus = QStringLiteral("/api/v1/cluster/status");
const QString kSwitchover = QStringLiteral("/api/v1/cluster/switchover");
const QString kManage = QStringLiteral("cluster.manage");
const QString kIndepTip = QStringLiteral("관리 계층 복구 후 가능");
constexpr int kSideWidth = 340;    // 오른쪽 열 — 와이어프레임 flex 1 1 340px
constexpr int kSideMinWidth = 260;  // 좁은 창(설정 목록 · 도크가 넓을 때)에서 가로 스크롤 대신 줄인다
constexpr int kMidWidth = 180;     // 노드 사이 하트비트 · 설정 복제 칸
constexpr int kDialogWidth = 520;  // 수동 전환 대화 상자 max-width
constexpr int kNodeMinWidth = 200;
constexpr int kTimeWidth = 150;  // 이력 시각(고정 폭 YYYY-MM-DD HH:MM:SS)

qint64 nowUs() { return QDateTime::currentMSecsSinceEpoch() * 1000; }

QString nodeName(const NodeView& n) {
  if (!n.name.isEmpty()) return n.name;
  return n.id.isEmpty() ? n.url : n.id;
}

QString secondsText(double s) { return QStringLiteral("%1초").arg(s, 0, 'f', s < 10 ? 1 : 0); }

QString durationText(double s) {
  const int sec = static_cast<int>(s);
  return sec >= 60 ? QStringLiteral("%1분 %2초").arg(sec / 60).arg(sec % 60) : QStringLiteral("%1초").arg(sec);
}

QLabel* sideValue(QGridLayout* g, const QString& key, const QString& name, QWidget* parent) {
  const int row = g->rowCount();
  g->addWidget(new QLabel(key, parent), row, 0);
  auto* v = new QLabel(QStringLiteral("—"), parent);
  v->setObjectName(name);
  v->setFont(monoFont(m::kTextSm));
  g->addWidget(v, row, 1, Qt::AlignRight);
  return v;
}

// 카드 머리줄(.ph) — 제목 · ? 아래 1px 선
QHBoxLayout* panelHead(Card* card, const QString& title, const QString& help_title, const QString& body, const QString& detail) {
  auto* head = new QFrame(card);
  head->setObjectName(card->objectName() + QStringLiteral("-head"));
  head->setProperty("panelHead", true);
  auto* row = new QHBoxLayout(head);
  row->setContentsMargins(m::kSpaceLg, m::kSpaceMd + m::kSpace2xs, m::kSpaceLg, m::kSpaceMd + m::kSpace2xs);
  row->setSpacing(m::kSpaceMd);
  auto* t = new QLabel(title, head);
  t->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  row->addWidget(t);
  row->addStretch(1);
  row->addWidget(new ui::HelpButton(help_title, body, detail, head));
  card->box()->addWidget(head);
  return row;
}

}  // namespace

// ---------------------------------------------------------------- 화면

ClusterPage::ClusterPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)), timer_(new QTimer(this)) {
  setObjectName(QStringLiteral("S14"));
  ui::kit::setThemedStyle(this, camera_settings::settingsStyle() + storageClusterStyle() +
                                    QStringLiteral(" #S14-body { background: {{bg}}; }"
                                                   " QLabel[head=\"true\"] { color: {{tx3}}; }"
                                                   " QLabel[tone=\"act\"] { color: {{act}}; }"
                                                   " QFrame[panelHead=\"true\"] { border: none; border-bottom: 1px solid {{ln}}; background: transparent; }"
                                                   " QFrame[row=\"true\"] { border: none; border-bottom: 1px solid {{ln}}; background: transparent; }"
                                                   " QFrame[node=\"active\"] { border: 2px solid {{ok}}; border-radius: %1px; background: {{okb}}; }"
                                                   " QFrame[node=\"indep\"] { border: 2px solid {{ev}}; border-radius: %1px; background: {{wb}}; }"
                                                   " QFrame[node=\"standby\"] { border: 2px solid {{ac}}; border-radius: %1px; background: {{sel}}; }"
                                                   " QFrame[node=\"other\"] { border: 2px solid {{ln2}}; border-radius: %1px; background: {{pn}}; }"
                                                   " QFrame[node] QLabel { background: transparent; border: none; }"
                                                   " QFrame#S14-07[mode=\"switching\"] { background: {{acb}}; border: none; border-bottom: 1px solid {{ac}}; }"
                                                   " QFrame#S14-07[mode=\"independent\"] { background: {{wb}}; border: none; border-bottom: 1px solid {{wl}}; }"
                                                   " QFrame#S14-07 QLabel { background: transparent; }")
                                        .arg(m::kRadiusLg));
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildToolbar());
  col->addWidget(buildBanner());
  state_ = new ui::kit::ScreenState(buildBody(), this);
  state_->setObjectName(QStringLiteral("S14-state"));
  connect(state_, &ui::kit::ScreenState::retryRequested, this, &ClusterPage::reload);
  col->addWidget(state_, 1);

  timer_->setInterval(kPollMs);
  connect(timer_, &QTimer::timeout, this, &ClusterPage::poll);
  if (deps_.session) {
    connect(deps_.session, &net::SessionManager::stateChanged, this, [this] {
      refreshBanner();
      refreshState();
    });
    connect(deps_.session, &net::SessionManager::loggedIn, this, &ClusterPage::refreshState);
    connect(deps_.session, &net::SessionManager::sessionRestored, this, [this] {
      requested_ = false;  // 다시 붙었다(새 노드일 수 있다) — 다음 상태가 결과를 보인다
      if (loaded_) poll();
    });
  }
  refreshBanner();
  refreshState();
}

QWidget* ClusterPage::buildToolbar() {
  auto* bar = new ui::kit::Toolbar(this);
  bar->setObjectName(QStringLiteral("S14-head"));
  auto* title = new QLabel(QStringLiteral("이중화"), bar);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  bar->addWidget(title);
  bar->addWidget(new ui::HelpButton(
      QStringLiteral("S14 이중화"), QStringLiteral("두 노드(Active · Standby)와 증인의 상태, 설정 복제, 전환 이력을 봅니다. 1초마다 갱신합니다."),
      QStringLiteral("cluster.manage 권한이 있어야 수동 전환 · 유지보수를 할 수 있고, 없으면 보기 전용입니다. 서버: GET /api/v1/cluster/status · "
                     "POST /api/v1/cluster/switchover. 불러오는 중에는 자리표시가 보입니다. 이 PC 가 다른 노드로 다시 붙는 동안 조작이 잠기고, "
                     "붙으면 새 노드의 상태를 다시 읽습니다."),
      bar));
  epoch_ = new QLabel(bar);
  epoch_->setObjectName(QStringLiteral("S14-epoch"));
  epoch_->setProperty("muted", true);
  epoch_->setFont(monoFont(m::kTextSm));
  epoch_->hide();
  bar->addWidget(epoch_);
  bar->addStretch();
  ro_ = chipLabel(QStringLiteral("S14-ro"), bar);
  setChip(ro_, QStringLiteral("보기 전용 · cluster.manage 필요"), Tone::Muted);
  bar->addWidget(ro_);
  maint_ = ui::kit::secondaryButton(QStringLiteral("유지보수 모드"), bar);
  maint_->setObjectName(QStringLiteral("S14-06-maint"));
  bar->addWidget(maint_);
  switch_ = ui::kit::secondaryButton(QStringLiteral("수동 전환…"), bar);
  switch_->setObjectName(QStringLiteral("S14-06"));
  connect(switch_, &QPushButton::clicked, this, [this] { askSwitchover(); });
  bar->addWidget(switch_);
  return bar;
}

QWidget* ClusterPage::buildBanner() {
  banner_ = new QFrame(this);
  banner_->setObjectName(QStringLiteral("S14-07"));
  banner_->setAttribute(Qt::WA_StyledBackground);
  auto* row = new QHBoxLayout(banner_);
  row->setContentsMargins(m::kSpaceXl, m::kSpaceMd, m::kSpaceXl, m::kSpaceMd);
  row->setSpacing(m::kSpaceMd + m::kSpace2xs);
  banner_text_ = new QLabel(banner_);
  banner_text_->setObjectName(QStringLiteral("S14-07-text"));
  row->addWidget(banner_text_);
  banner_detail_ = new QLabel(banner_);
  banner_detail_->setObjectName(QStringLiteral("S14-07-detail"));
  row->addWidget(banner_detail_);
  banner_chips_ = new QWidget(banner_);
  banner_chips_->setObjectName(QStringLiteral("S14-07-chips"));
  auto* chips = new QHBoxLayout(banner_chips_);
  chips->setContentsMargins(0, 0, 0, 0);
  chips->setSpacing(m::kSpaceMd + m::kSpace2xs);
  const std::pair<const char*, bool> list[] = {{"✓ 녹화 계속", true}, {"✓ 라이브 계속", true}, {"✓ 재생 계속", true}, {"✕ 설정 변경 막힘", false}};
  int i = 0;
  for (const auto& [text, ok] : list) {
    auto* c = chipLabel(QStringLiteral("S14-07-chip-%1").arg(i++), banner_chips_);
    setChip(c, QString::fromUtf8(text), ok ? Tone::Ok : Tone::Bad);
    chips->addWidget(c);
  }
  row->addWidget(banner_chips_);
  row->addStretch(1);
  row->addWidget(new ui::HelpButton(
      QStringLiteral("S14-07 전환 중 · 독립 운영"), QStringLiteral("녹화를 새 노드로 옮기고 클라이언트가 자동 재로그인하는 진행 상황입니다."),
      QStringLiteral("끝나면 epoch 가 1 오르고 이력(S14-05)에 실측 공백이 남습니다. 관리 계층(설정 DB · 인증 · REST)이 응답하지 않으면 독립 "
                     "운영 모드로, 녹화 노드는 마지막 설정으로 녹화 · 라이브 · 재생을 계속합니다. 막히는 것: 설정 · 권한 · 사용자 변경, 카메라 "
                     "추가, 수동 전환 · 유지보수. 막힌 동안의 변경은 저장하지 않습니다. 복구는 서버 콘솔에서 관리 역할을 다시 시작합니다."),
      banner_));
  banner_->hide();
  return banner_;
}

QWidget* ClusterPage::buildBody() {
  auto* scroll = new QScrollArea;
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  auto* body = new QWidget;
  body->setObjectName(QStringLiteral("S14-body"));
  auto* split = new QHBoxLayout(body);
  split->setContentsMargins(m::kSpaceXl, m::kSpaceLg + m::kSpace2xs, m::kSpaceXl, m::kSpaceXl);
  split->setSpacing(m::kSpaceLg + m::kSpace2xs);

  auto* left = new QVBoxLayout;
  left->setSpacing(m::kSpaceLg + m::kSpace2xs);
  // ---- 노드 카드
  auto* nodes = new Card(body);
  nodes->setObjectName(QStringLiteral("S14-01"));
  nodes->box()->setContentsMargins(m::kSpaceLg + m::kSpace2xs, m::kSpaceLg + m::kSpace2xs, m::kSpaceLg + m::kSpace2xs, m::kSpaceLg + m::kSpace2xs);
  nodes->box()->setSpacing(m::kSpaceLg);
  {
    auto* head = new QHBoxLayout;
    head->setSpacing(m::kSpaceMd);
    auto* t = new QLabel(QStringLiteral("노드"), nodes);
    t->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
    head->addWidget(t);
    head->addStretch(1);
    head->addWidget(new ui::HelpButton(QStringLiteral("S14-01 노드 · 임대"),
                                       QStringLiteral("Active 가 임대(5초)를 1초마다 갱신합니다. Standby 는 하트비트 3회 실패 + 증인 확인 + 임대 만료 뒤에만 승격합니다."),
                                       QStringLiteral("epoch 는 승격할 때마다 1씩 오릅니다. 낮은 epoch 노드의 쓰기는 거부되어 두 노드가 동시에 Active 가 되지 "
                                                      "않습니다. 각 노드는 관리(설정 · 인증 · REST)와 녹화 역할을 함께 맡습니다."),
                                       nodes));
    nodes->box()->addLayout(head);
  }
  auto* row = new QHBoxLayout;
  row->setSpacing(m::kSpaceMd);
  left_host_ = new QVBoxLayout;
  row->addLayout(left_host_, 1);
  mid_ = new QWidget(nodes);
  mid_->setObjectName(QStringLiteral("S14-03-box"));
  mid_->setFixedWidth(kMidWidth);
  {
    auto* mc = new QVBoxLayout(mid_);
    mc->setContentsMargins(m::kSpaceSm, m::kSpaceSm, m::kSpaceSm, m::kSpaceSm);
    mc->setSpacing(m::kSpaceXs);
    mc->addStretch(1);
    hb_ = new QLabel(QStringLiteral("◀ 하트비트 1초 ▶"), mid_);
    hb_->setObjectName(QStringLiteral("S14-03-hb"));
    hb_->setFont(ui::uiFont(m::kTextSm));
    mc->addWidget(hb_, 0, Qt::AlignHCenter);
    rtt_ = new QLabel(mid_);
    rtt_->setObjectName(QStringLiteral("S14-03-rtt"));
    rtt_->setProperty("muted", true);
    rtt_->setFont(ui::uiFont(m::kTextSm));
    mc->addWidget(rtt_, 0, Qt::AlignHCenter);
    auto* rr = new QHBoxLayout;
    rr->setSpacing(m::kSpaceXs);
    rr->addStretch(1);
    auto* rl = new QLabel(QStringLiteral("설정 복제 ▶"), mid_);
    rl->setFont(ui::uiFont(m::kTextSm));
    rr->addWidget(rl);
    rr->addWidget(new ui::HelpButton(QStringLiteral("S14-03 설정 복제"), QStringLiteral("Standby 가 Active 의 oplog 를 당겨 설정 DB 를 맞춥니다."),
                                     QStringLiteral("seq 가 같으면 지연 0. 지연이 10초를 넘으면 주의. 녹화 인덱스 · 감사 로그는 노드마다 따로 있어 "
                                                    "복제 대상이 아닙니다."),
                                     mid_));
    rr->addStretch(1);
    mc->addSpacing(m::kSpaceSm);
    mc->addLayout(rr);
    repl_ = new QLabel(mid_);
    repl_->setObjectName(QStringLiteral("S14-03"));
    repl_->setFont(monoFont(m::kTextXs));
    repl_->setAlignment(Qt::AlignCenter);
    repl_->setWordWrap(true);
    mc->addWidget(repl_);
    mc->addStretch(1);
  }
  row->addWidget(mid_);
  right_host_ = new QVBoxLayout;
  row->addLayout(right_host_, 1);
  nodes->box()->addLayout(row);

  // 증인(S14-02) — 점선 줄
  auto* witness = new QFrame(nodes);
  witness->setObjectName(QStringLiteral("S14-02"));
  witness->setProperty("box", QStringLiteral("dashed"));
  {
    auto* wl = new QHBoxLayout(witness);
    wl->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 1, m::kSpaceLg, m::kSpaceMd + 1);
    wl->setSpacing(m::kSpaceMd + m::kSpace2xs);
    auto* t = new QLabel(QStringLiteral("증인"), witness);
    t->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
    wl->addWidget(t);
    wl->addWidget(new ui::HelpButton(QStringLiteral("S14-02 증인(witness)"), QStringLiteral("두 노드가 서로를 못 볼 때 누가 살아 있는지 가리는 제3의 주소입니다."),
                                     QStringLiteral("Standby 가 증인에 닿지 못하면 승격하지 않습니다. 이것으로 두 노드가 동시에 Active 가 되는 분할 뇌를 "
                                                    "막습니다. 보통 코어 스위치 관리 IP 를 씁니다."),
                                     witness));
    witness_addr_ = monoLabel(QString(), QStringLiteral("S14-02-addr"), witness);
    witness_addr_->setFont(monoFont(m::kTextBody));
    wl->addWidget(witness_addr_);
    witness_name_ = new QLabel(witness);
    witness_name_->setObjectName(QStringLiteral("S14-02-name"));
    witness_name_->setProperty("muted", true);
    witness_name_->setFont(ui::uiFont(m::kTextSm));
    wl->addWidget(witness_name_);
    wl->addStretch(1);
    witness_pending_ = pendingMark(QStringLiteral("S14-02-pending"), QStringLiteral("서버가 아직 노드별 증인 도달 여부를 주지 않습니다."),
                                   QStringLiteral("GET /api/v1/cluster/status 응답의 witness_reach{<node>: bool}"), witness);
    witness_pending_->hide();
    wl->addWidget(witness_pending_);
    witness_ = new QLabel(witness);
    witness_->setObjectName(QStringLiteral("S14-02-text"));
    wl->addWidget(witness_);
  }
  nodes->box()->addWidget(witness);

  // 보관 노드 줄(있을 때만)
  archive_ = new QFrame(nodes);
  archive_->setObjectName(QStringLiteral("S14-01-archive"));
  archive_->setProperty("box", QStringLiteral("plain"));
  {
    auto* al = new QHBoxLayout(archive_);
    al->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 1, m::kSpaceLg, m::kSpaceMd + 1);
    al->setSpacing(m::kSpaceMd + m::kSpace2xs);
    archive_name_ = new QLabel(archive_);
    archive_name_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
    al->addWidget(archive_name_);
    archive_url_ = monoLabel(QString(), QStringLiteral("S14-01-archive-url"), archive_);
    archive_url_->setProperty("muted", true);
    al->addWidget(archive_url_);
    auto* what = new QLabel(QStringLiteral("이벤트 클립 보관"), archive_);
    what->setProperty("muted", true);
    what->setFont(ui::uiFont(m::kTextSm));
    al->addWidget(what);
    al->addStretch(1);
    archive_state_ = new QLabel(archive_);
    archive_state_->setObjectName(QStringLiteral("S14-01-archive-state"));
    archive_state_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
    al->addWidget(archive_state_);
  }
  archive_->hide();
  nodes->box()->addWidget(archive_);
  left->addWidget(nodes);

  // ---- 전환 이력
  auto* history = new Card(body);
  history->setObjectName(QStringLiteral("S14-05"));
  history->box()->setContentsMargins(0, 0, 0, 0);
  history->box()->setSpacing(0);
  QHBoxLayout* hhead = panelHead(history, QStringLiteral("전환 이력"), QStringLiteral("S14-05 전환 이력"),
                                 QStringLiteral("자동 장애 조치와 수동 전환을 모두 남깁니다. 공백은 녹화 세그먼트가 실제로 끊긴 시간입니다."),
                                 QStringLiteral("자동 장애 조치 공백은 약 8~10초(계산 5.5~10.5초 = 임대 만료 + 획득 + 승격 + 재연결 + 첫 IDR)이고, 이 "
                                                "표에는 서버가 잰 실측을 씁니다. 이중 녹화 카메라는 0초. 겹쳐 넘기기(수동)는 새 노드가 먼저 녹화를 "
                                                "시작하므로 0초."));
  history_pending_ = pendingMark(QStringLiteral("S14-05-pending"), QStringLiteral("서버가 아직 전환 이력을 주지 않습니다."),
                                 QStringLiteral("GET /api/v1/cluster/status 응답의 history[{at_us, kind, mode, from, to, epoch, detect_ms, "
                                                "resume_ms, overlap_ms, gap_cameras, gap_avg_ms, cause}](PRD epoch_history · cluster.failover)"),
                                 history);
  history_pending_->hide();
  hhead->insertWidget(1, history_pending_);
  auto* heads = new QFrame(history);
  heads->setProperty("row", true);
  auto* hl = new QHBoxLayout(heads);
  hl->setContentsMargins(m::kSpaceMd + m::kSpace2xs, m::kSpaceSm, m::kSpaceMd + m::kSpace2xs, m::kSpaceSm);
  for (const auto& [text, width] : {std::pair{QStringLiteral("시각"), kTimeWidth}, {QStringLiteral("종류"), 160}, {QStringLiteral("epoch"), 45},
                                    {QStringLiteral("감지 → 재개"), 100}, {QStringLiteral("녹화 공백"), 140}, {QStringLiteral("원인"), 0}}) {
    auto* l = new QLabel(text, heads);
    l->setProperty("head", true);
    l->setFont(ui::uiFont(m::kTextSm, QFont::Medium));
    if (width) l->setFixedWidth(width);
    hl->addWidget(l, width ? 0 : 1);
  }
  history->box()->addWidget(heads);
  history_rows_ = new QVBoxLayout;
  history_rows_->setSpacing(0);
  history->box()->addLayout(history_rows_);
  history_empty_ = valueLabel(QStringLiteral("S14-05-empty"), history);
  history_empty_->setText(QStringLiteral("전환 이력이 없습니다"));
  history_empty_->setContentsMargins(m::kSpaceMd + m::kSpace2xs, m::kSpaceSm, m::kSpaceMd, m::kSpaceSm);
  setLabelTone(history_empty_, QStringLiteral("muted"));
  history->box()->addWidget(history_empty_);
  left->addWidget(history);
  left->addStretch(1);

  // ---- 오른쪽
  auto* right = new QVBoxLayout;
  right->setSpacing(m::kSpaceLg + m::kSpace2xs);
  auto* placement = new Card(body);
  placement->setObjectName(QStringLiteral("S14-04"));
  placement->setMinimumWidth(kSideMinWidth);
  placement->setMaximumWidth(kSideWidth);
  placement->box()->setContentsMargins(0, 0, 0, m::kSpaceMd);
  placement->box()->setSpacing(0);
  QHBoxLayout* phead = panelHead(placement, QStringLiteral("녹화 배치"), QStringLiteral("S14-04 녹화 배치"),
                                 QStringLiteral("카메라마다 장애 조치(기본) 또는 이중 녹화(항상 두 노드)를 고릅니다."),
                                 QStringLiteral("이중 녹화는 카메라에 세션을 하나 더 엽니다. 카메라 최대 동시 스트림 수를 넘으면 설정이 거부됩니다. 엣지 "
                                                "백필(Profile G)은 공백을 카메라 SD 카드에서 채웁니다(2단계)."));
  placement_pending_ = pendingMark(QStringLiteral("S14-04-pending"), QStringLiteral("서버가 아직 녹화 배치 요약을 주지 않습니다."),
                                   QStringLiteral("GET /api/v1/cluster/status 응답의 placement{failover, dual, dual_names, edge_backfill, "
                                                  "session_over, session_limited, gop_long}"),
                                   placement);
  placement_pending_->hide();
  phead->insertWidget(1, placement_pending_);
  {
    auto* host = new QWidget(placement);
    auto* g = new QGridLayout(host);
    g->setContentsMargins(m::kSpaceLg, m::kSpaceMd + m::kSpace2xs, m::kSpaceLg, 0);
    g->setHorizontalSpacing(m::kSpaceMd + m::kSpace2xs);
    g->setVerticalSpacing(m::kSpaceSm);
    g->setColumnStretch(0, 1);
    pl_failover_ = sideValue(g, QStringLiteral("장애 조치"), QStringLiteral("S14-04-failover"), host);
    pl_dual_ = sideValue(g, QStringLiteral("이중 녹화"), QStringLiteral("S14-04-dual"), host);
    pl_names_ = new QLabel(host);
    pl_names_->setObjectName(QStringLiteral("S14-04-dual-names"));
    pl_names_->setProperty("muted", true);
    pl_names_->setFont(ui::uiFont(m::kTextSm));
    g->addWidget(pl_names_, g->rowCount(), 0, 1, 2);
    pl_edge_ = sideValue(g, QStringLiteral("엣지 백필 가능"), QStringLiteral("S14-04-edge"), host);
    pl_over_ = sideValue(g, QStringLiteral("세션 한도 초과"), QStringLiteral("S14-04-over"), host);
    placement->box()->addWidget(host);
  }
  right->addWidget(placement);

  auto* conn = new Card(body);
  conn->setObjectName(QStringLiteral("S14-08"));
  conn->setMinimumWidth(kSideMinWidth);
  conn->setMaximumWidth(kSideWidth);
  conn->box()->setContentsMargins(0, 0, 0, m::kSpaceMd);
  conn->box()->setSpacing(0);
  panelHead(conn, QStringLiteral("이 PC 연결"), QStringLiteral("S14-08 이 PC 연결"),
            QStringLiteral("연결이 끊기면 노드 목록 순서대로 다시 붙고, 세션 재개 자격으로 자동 재로그인합니다. 로그인 화면으로 떨어지지 않습니다."),
            QStringLiteral("상단 배너: NODE-B 로 전환 중… → 전환됨. 열린 라이브 · 재생은 같은 자리에서 복원됩니다. Standby 에 쓰기 요청을 보내면 409 와 "
                           "Active 주소를 받아 자동으로 다시 보냅니다. 재개 자격은 메모리에만 둡니다."));
  {
    auto* host = new QWidget(conn);
    auto* g = kvGrid();
    host->setLayout(g);
    g->setContentsMargins(m::kSpaceLg, m::kSpaceMd + m::kSpace2xs, m::kSpaceLg, 0);
    g->setVerticalSpacing(m::kSpaceXs);
    conn_node_ = addKv(g, QStringLiteral("연결"), QStringLiteral("S14-08-node"), host);
    conn_resume_ = addKv(g, QStringLiteral("재개 자격"), QStringLiteral("S14-08-resume"), host);
    conn_order_ = addKv(g, QStringLiteral("노드 목록"), QStringLiteral("S14-08-order"), host);
    conn_order_->setFont(monoFont(m::kTextSm));
    conn->box()->addWidget(host);
  }
  right->addWidget(conn);
  msg_ = valueLabel(QStringLiteral("S14-msg"), body);
  msg_->setMaximumWidth(kSideWidth);
  msg_->hide();
  right->addWidget(msg_);
  right->addStretch(1);

  split->addLayout(left, 1);
  split->addLayout(right);
  scroll->setWidget(body);
  return scroll;
}

// ---------------------------------------------------------------- 불러오기

void ClusterPage::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  if (!loaded_) reload();
  timer_->start();
}

void ClusterPage::hideEvent(QHideEvent* event) {
  QWidget::hideEvent(event);
  timer_->stop();
}

void ClusterPage::reload() {
  if (!deps_.rest) return;
  loaded_ = true;
  if (!status_.is_object()) state_->showLoading();
  busy_ = false;
  poll();
}

void ClusterPage::poll() {
  // 전환 중에는 묻지 않는다 — 다시 붙으면 타이머가 새 노드에 묻는다
  if (!deps_.rest || busy_ || switching()) return;
  busy_ = true;
  QPointer<ClusterPage> self(this);
  deps_.rest->get(kStatus, [self](net::ApiResult r) {
    if (!self) return;
    self->busy_ = false;
    if (!r.ok && r.error.http_status == 0 && self->status_.is_object()) {
      // 잠깐 끊김 — 직전 값을 흐리게 두고 다음 주기에 다시 묻는다
      self->state_->showError(QStringLiteral("서버 응답 없음 · 마지막 값 표시"));
      return self->refreshState();
    }
    if (!ui::kit::applyProbe(self->state_, ui::kit::classifyProbe(r), r,
                             {QStringLiteral("GET /api/v1/cluster/status"), QStringLiteral("POST /api/v1/cluster/switchover")}, kManage)) {
      if (r.error.http_status == 403 || r.error.http_status == 404) self->status_ = json();
      return self->refreshState();
    }
    self->status_ = r.body.is_object() ? r.body : json::object();
    self->state_->showReady();
    self->fill();
  });
}

// ---------------------------------------------------------------- 채우기

void ClusterPage::fill() {
  nodes_ = nodesFromStatus(status_);
  // 보낸 수동 전환은 이 노드가 더는 active 가 아니면 끝난 것이다
  if (requested_ && jstr(status_, "role") != QLatin1String("active")) requested_ = false;
  fillNodes();

  const json indep = field(status_, "independent");
  const double lag = replicationLagSeconds(status_, nowUs());
  const qint64 lag_seq = replicationLagSeq(status_);
  const QString err = jstr(field(status_, "replication"), "error");
  QString repl;
  qint64 lo = -1, hi = -1;
  for (const NodeView& n : nodes_) {
    lo = lo < 0 ? n.oplog_seq : std::min(lo, n.oplog_seq);
    hi = std::max(hi, n.oplog_seq);
  }
  if (nodes_.size() < 2)
    repl = QStringLiteral("대기 노드 없음");
  else if (indep.is_object())
    repl = QStringLiteral("▲ seq %1 · 복제 멈춤").arg(groupedNumber(hi));
  else {
    repl = QStringLiteral("seq %1 / %2").arg(groupedNumber(lo), groupedNumber(hi));
    if (lag >= 0) repl += QStringLiteral(" · %1").arg(secondsText(lag));
    else if (lag_seq > 0) repl += QStringLiteral(" · 지연 %1건").arg(lag_seq);
  }
  if (!err.isEmpty()) repl += QStringLiteral(" · ✕ %1").arg(err);
  const bool warn = lag > kLagWarnSeconds || !err.isEmpty() || indep.is_object();
  if (warn && !repl.startsWith(QStringLiteral("▲"))) repl = QStringLiteral("▲ ") + repl;
  repl_->setText(repl);
  repl_->setProperty("lagState", nodes_.size() < 2 ? QStringLiteral("single") : warn ? QStringLiteral("warn") : QStringLiteral("ok"));
  setLabelTone(repl_, warn ? QStringLiteral("warn") : QStringLiteral("idle"));
  // 하트비트(첫 피어)
  if (nodes_.size() > 1) {
    const NodeView& peer = nodes_[1];
    QStringList parts;
    if (peer.raw.contains("heartbeat_rtt_ms")) parts << QStringLiteral("왕복 %1 ms").arg(jnum(peer.raw, "heartbeat_rtt_ms"), 0, 'f', 1);
    if (peer.raw.contains("heartbeat_failures")) parts << QStringLiteral("실패 %1").arg(jint(peer.raw, "heartbeat_failures"));
    if (peer.last_ok_us > 0) {
      const double age = std::max<double>(0, (nowUs() - peer.last_ok_us) / 1e6);
      if (age > 3) parts << QStringLiteral("▲ 마지막 응답 %1 전").arg(secondsText(age));
    }
    rtt_->setText(parts.isEmpty() ? QStringLiteral("—") : parts.join(QStringLiteral(" · ")));
  }

  // 증인
  const QString witness = jstr(status_, "witness");
  const json reach = field(status_, "witness_reach");
  witness_addr_->setText(witness.isEmpty() ? QStringLiteral("증인 없음 · 단일 노드 또는 증인 미설정") : witness);
  witness_name_->setText(jstr(status_, "witness_name"));
  QStringList parts;
  if (reach.is_object())
    for (auto it = reach.begin(); it != reach.end(); ++it)
      parts << QStringLiteral("%1 %2 도달").arg(it.value().is_boolean() && it.value().get<bool>() ? QStringLiteral("✓") : QStringLiteral("✕"), qs(it.key()));
  witness_->setText(parts.join(QStringLiteral(" · ")));
  const bool all_reach = std::all_of(reach.begin(), reach.end(), [](const json& v) { return v.is_boolean() && v.get<bool>(); });
  setLabelTone(witness_, reach.is_object() && !all_reach ? QStringLiteral("bad") : QStringLiteral("ok"));
  witness_pending_->setVisible(!witness.isEmpty() && !reach.is_object());

  // 보관 노드
  const json arc = field(status_, "archive");
  archive_->setVisible(arc.is_object());
  if (arc.is_object()) {
    archive_name_->setText(jstr(arc, "name"));
    archive_url_->setText(jstr(arc, "url"));
    const qint64 q = jint(arc, "queued");
    archive_state_->setText(q > 0 ? QStringLiteral("▲ 업로드 대기 %1").arg(q) : QStringLiteral("✓ 대기 0"));
    setLabelTone(archive_state_, q > 0 ? QStringLiteral("warn") : QStringLiteral("ok"));
  }

  // 녹화 배치
  const json pl = field(status_, "placement");
  placement_pending_->setVisible(!pl.is_object());
  auto count = [&](const char* key) { return pl.is_object() && pl.contains(key) ? QStringLiteral("%1대").arg(jint(pl, key)) : QStringLiteral("—"); };
  pl_failover_->setText(count("failover"));
  pl_dual_->setText(count("dual"));
  pl_names_->setText(jstr(pl, "dual_names"));
  pl_names_->setVisible(!jstr(pl, "dual_names").isEmpty());
  pl_edge_->setText(count("edge_backfill"));
  const qint64 over = jint(pl, "session_over", -1);
  pl_over_->setText(over < 0 ? QStringLiteral("—") : over > 0 ? QStringLiteral("▲ %1").arg(over) : QStringLiteral("✓ 0"));
  setLabelTone(pl_over_, over > 0 ? QStringLiteral("warn") : over == 0 ? QStringLiteral("ok") : QStringLiteral("normal"));
  fillHistory();

  // 이 PC 연결
  if (deps_.session) {
    const QUrl url = deps_.session->activeUrl();
    QString node = deps_.session->activeNodeId();
    // 노드 id(A) → 상태가 알려 준 이름(NODE-A) — 와이어프레임 "NODE-A · TLS"
    for (const NodeView& n : nodes_)
      if (!node.isEmpty() && n.id == node && !n.name.isEmpty()) node = n.name;
    conn_node_->setText(QStringLiteral("%1 · %2").arg(node.isEmpty() ? url.host() : node,
                                                     url.scheme() == QLatin1String("https") ? QStringLiteral("TLS") : QStringLiteral("평문(개발)")));
    const bool online = deps_.session->state() == net::SessionManager::State::Online;
    conn_resume_->setText(online ? QStringLiteral("✓ 유효 · 메모리에만") : QStringLiteral("↻ 다시 붙는 중"));
    setLabelTone(conn_resume_, online ? QStringLiteral("ok") : QStringLiteral("warn"));
    QStringList order;
    for (const auto& n : deps_.session->nodes()) order << (n.id.empty() ? qs(n.url) : qs(n.id));
    conn_order_->setText(order.isEmpty() ? QStringLiteral("—") : order.join(QStringLiteral(" → ")));
  } else {
    conn_node_->setText(QStringLiteral("—"));
    conn_resume_->setText(QStringLiteral("—"));
    conn_order_->setText(QStringLiteral("—"));
  }
  refreshBanner();
  refreshState();
}

void ClusterPage::fillNodes() {
  clearLayout(left_host_);
  clearLayout(right_host_);
  const bool indep = field(status_, "independent").is_object();
  auto* host = mid_->parentWidget();
  int i = 0;
  for (const NodeView& n : nodes_) {
    auto* card = new QFrame(host);
    card->setObjectName(QStringLiteral("S14-01-node-%1").arg(i));
    const bool active = n.role == QLatin1String("active");
    const bool standby = n.role == QLatin1String("standby");
    card->setProperty("node", active ? (indep && n.self ? QStringLiteral("indep") : QStringLiteral("active"))
                              : standby ? QStringLiteral("standby")
                                        : QStringLiteral("other"));
    card->setProperty("self", n.self);
    card->setAttribute(Qt::WA_StyledBackground);
    card->setMinimumWidth(kNodeMinWidth);
    auto* col = new QVBoxLayout(card);
    col->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
    col->setSpacing(m::kSpaceXs);
    auto* head = new QHBoxLayout;
    head->setSpacing(m::kSpaceMd);
    auto* name = new QLabel(nodeName(n), card);
    name->setObjectName(QStringLiteral("S14-01-name-%1").arg(i));
    name->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
    head->addWidget(name);
    auto* role = new QLabel(nodeRoleText(n.role), card);
    role->setObjectName(QStringLiteral("S14-01-role-%1").arg(i));
    role->setProperty("role", n.role);
    role->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
    setLabelTone(role, active ? QStringLiteral("ok") : standby ? QStringLiteral("act") : n.role == QLatin1String("fenced") ? QStringLiteral("bad")
                                                                                                                          : QStringLiteral("idle"));
    head->addWidget(role);
    head->addStretch(1);
    col->addLayout(head);
    auto* url = monoLabel(n.url.isEmpty() ? QStringLiteral("—") : n.url, QStringLiteral("S14-01-url-%1").arg(i), card);
    url->setProperty("muted", true);
    col->addWidget(url);
    col->addSpacing(m::kSpaceXs);
    auto* g = new QGridLayout;
    g->setHorizontalSpacing(m::kSpaceMd + m::kSpace2xs);
    g->setVerticalSpacing(m::kSpace2xs + 1);
    g->setColumnStretch(1, 1);
    auto put = [&](const QString& key, const QString& value, const QString& id, const QString& tone = {}) {
      const int r = g->rowCount();
      auto* k = new QLabel(key, card);
      k->setProperty("muted", true);
      g->addWidget(k, r, 0);
      auto* v = valueLabel(QStringLiteral("S14-01-%1-%2").arg(id).arg(i), card);
      v->setText(value);
      if (!tone.isEmpty()) setLabelTone(v, tone);
      g->addWidget(v, r, 1);
    };
    const json& raw = n.raw;
    if (active) {
      if (indep && n.self)
        put(QStringLiteral("관리"), QStringLiteral("✕ 응답 없음 · %1").arg(durationText((nowUs() - jint(field(status_, "independent"), "since_us")) / 1e6)),
            QStringLiteral("mgmt"), QStringLiteral("bad"));
      else
        put(QStringLiteral("관리"), QStringLiteral("✓ 정상"), QStringLiteral("mgmt"), QStringLiteral("ok"));
    } else {
      put(QStringLiteral("관리"), QStringLiteral("대기 · 읽기 전용"), QStringLiteral("mgmt"));
    }
    if (raw.contains("cameras_dual") || raw.contains("cameras_standby"))
      put(QStringLiteral("녹화"), QStringLiteral("✓ 이중 녹화 %1 · 대기 %2").arg(jint(raw, "cameras_dual")).arg(jint(raw, "cameras_standby")), QStringLiteral("rec"));
    else if (raw.contains("cameras"))
      put(QStringLiteral("녹화"), QStringLiteral("✓ %1대 · 라이브 중계 %2").arg(jint(raw, "cameras")).arg(jint(raw, "live_relay")), QStringLiteral("rec"));
    QStringList load;
    if (raw.contains("cpu_pct")) load << QStringLiteral("CPU %1%").arg(jnum(raw, "cpu_pct"), 0, 'f', 0);
    if (raw.contains("rx_mbps")) load << QStringLiteral("수신 %1 Mbps").arg(jnum(raw, "rx_mbps"), 0, 'f', 0);
    if (raw.contains("write_mbs")) load << QStringLiteral("쓰기 %1 MB/s").arg(jnum(raw, "write_mbs"), 0, 'f', 0);
    if (!load.isEmpty()) put(QStringLiteral("부하"), load.join(QStringLiteral(" · ")), QStringLiteral("load"));
    if (active && raw.contains("lease_remaining_ms"))
      put(QStringLiteral("임대"), QStringLiteral("%1 남음 · 갱신 중").arg(secondsText(jint(raw, "lease_remaining_ms") / 1000.0)), QStringLiteral("lease"));
    if (!active && raw.contains("can_promote")) {
      const bool can = raw.value("can_promote", false);
      put(QStringLiteral("승격"), can ? QStringLiteral("✓ 가능") : QStringLiteral("✕ 불가"), QStringLiteral("promote"), can ? QStringLiteral("ok") : QStringLiteral("bad"));
    }
    col->addLayout(g);
    col->addStretch(1);
    (i == 0 ? left_host_ : right_host_)->addWidget(card);
    card->show();  // 1초마다 다시 만든다 — 다음 이벤트 루프까지 비어 보이지 않게 바로 보인다
    ++i;
  }
  mid_->setVisible(nodes_.size() > 1);
  if (nodes_.size() < 2) {
    auto* single = valueLabel(QStringLiteral("S14-01-single"), host);
    single->setText(QStringLiteral("대기 노드 없음 · 단일 노드로 운영 중\n장애 조치를 하려면 두 번째 노드와 증인을 설정합니다(서버 콘솔)."));
    setLabelTone(single, QStringLiteral("muted"));
    right_host_->addWidget(single);
    single->show();
  }
}

void ClusterPage::fillHistory() {
  clearLayout(history_rows_);
  const json arr = field(status_, "history");
  history_pending_->setVisible(!arr.is_array());
  const QList<HistoryRow> rows = historyFromJson(arr);
  history_empty_->setVisible(arr.is_array() && rows.isEmpty());
  auto* host = history_rows_->parentWidget();
  int i = 0;
  for (const HistoryRow& r : rows) {
    auto* row = new QFrame(host);
    row->setObjectName(QStringLiteral("S14-05-row-%1").arg(i));
    row->setProperty("row", true);
    auto* hl = new QHBoxLayout(row);
    hl->setContentsMargins(m::kSpaceMd + m::kSpace2xs, m::kSpaceSm, m::kSpaceMd + m::kSpace2xs, m::kSpaceSm);
    auto add = [&](const QString& text, int width, const QString& name = {}) {
      auto* l = new QLabel(text, row);
      if (!name.isEmpty()) l->setObjectName(name);
      if (width) l->setFixedWidth(width);
      hl->addWidget(l, width ? 0 : 1);
      return l;
    };
    add(ui::kit::formatTime(r.at_us), kTimeWidth)->setFont(monoFont(m::kTextSm));
    add(historyKindText(r), 160, QStringLiteral("S14-05-kind-%1").arg(i));
    add(QString::number(r.epoch), 45)->setFont(monoFont(m::kTextSm));
    // 겹쳐 넘기기의 겹침 시간(overlap_ms)은 HistoryRow 에 없다 — 원본 행에서 찾는다
    qint64 overlap = 0;
    for (const json& h : field(status_, "history"))
      if (jint(h, "at_us") == r.at_us) overlap = jint(h, "overlap_ms");
    QString detect = QStringLiteral("—");
    if (overlap > 0) detect = QStringLiteral("겹침 %1").arg(secondsText(overlap / 1000.0));
    else if (r.detect_ms || r.resume_ms) detect = QStringLiteral("%1 + %2").arg(secondsText(r.detect_ms / 1000.0), secondsText(r.resume_ms / 1000.0));
    add(detect, 100, QStringLiteral("S14-05-detect-%1").arg(i));
    auto* gap = add(historyGapText(r), 140, QStringLiteral("S14-05-gap-%1").arg(i));
    gap->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
    setLabelTone(gap, r.gap_cameras > 0 ? QStringLiteral("warn") : QStringLiteral("ok"));
    add(r.cause.isEmpty() ? QStringLiteral("—") : r.cause, 0);
    history_rows_->addWidget(row);
    row->show();
    ++i;
  }
}

// ---------------------------------------------------------------- 상태

bool ClusterPage::canManage() const { return !deps_.session || deps_.session->hasGlobalPermission(kManage); }

bool ClusterPage::switching() const { return deps_.session && deps_.session->state() == net::SessionManager::State::Reconnecting; }

QString ClusterPage::switchTarget() const {
  for (const NodeView& n : nodes_)
    if (!n.self && n.role == QLatin1String("standby")) return nodeName(n);
  return {};
}

void ClusterPage::refreshBanner() {
  // 우선순위: 이 PC 가 옮기는 중 > 서버가 알린 전환 진행 > 수동 전환 요청 뒤 > 독립 운영
  QString mode, text, detail;
  const json sw = field(status_, "switching");
  const json indep = field(status_, "independent");
  if (switching()) {
    mode = QStringLiteral("switching");
    text = QStringLiteral("↻ 다른 노드로 전환 중…");
    detail = QStringLiteral("자동 재로그인 중 · 조작 잠김");
  } else if (sw.is_object()) {
    mode = QStringLiteral("switching");
    text = QStringLiteral("↻ %1 로 전환 중…").arg(jstr(sw, "to"));
    detail = QStringLiteral("녹화 이전 %1 / %2 · 클라이언트 재로그인 %3 / %4")
                 .arg(jint(sw, "rec_done"))
                 .arg(jint(sw, "rec_total"))
                 .arg(jint(sw, "relogin_done"))
                 .arg(jint(sw, "relogin_total"));
  } else if (requested_) {
    mode = QStringLiteral("switching");
    text = QStringLiteral("↻ %1 로 전환 중…").arg(requested_to_);
    detail = QStringLiteral("요청 보냄 · 새 Active 에 다시 붙습니다");
  } else if (indep.is_object()) {
    mode = QStringLiteral("independent");
    text = QStringLiteral("▲ 독립 운영 모드");
    detail = QStringLiteral("관리 계층 응답 없음 %1").arg(durationText((nowUs() - jint(indep, "since_us")) / 1e6));
  }
  banner_->setProperty("mode", mode.isEmpty() ? QStringLiteral("none") : mode);
  ui::kit::repolish(banner_);
  const bool indep_mode = mode == QLatin1String("independent");
  banner_text_->setText(text);
  banner_text_->setFont(ui::uiFont(indep_mode ? m::kTextMd : m::kTextBody, QFont::DemiBold));
  setLabelTone(banner_text_, indep_mode ? QStringLiteral("warn") : QStringLiteral("act"));
  banner_detail_->setText(detail);
  setLabelTone(banner_detail_, indep_mode ? QStringLiteral("normal") : QStringLiteral("act"));
  banner_chips_->setVisible(indep_mode);
  banner_->setVisible(!mode.isEmpty());

  // epoch 글 — 전환 중이면 "epoch 7 → 8"
  if (status_.is_object()) {
    const qint64 epoch = jint(status_, "epoch");
    const bool moving = requested_ || sw.is_object();
    QString e = moving ? QStringLiteral("epoch %1 → %2").arg(epoch).arg(epoch + 1) : QStringLiteral("epoch %1").arg(epoch);
    if (!moving && status_.contains("lease_ms")) e += QStringLiteral(" · 임대 %1초 · 갱신 1초").arg(jint(status_, "lease_ms") / 1000);
    epoch_->setText(e);
    epoch_->show();
  }
}

void ClusterPage::refreshState() {
  const bool manage = canManage();
  ro_->setVisible(!manage);
  const bool indep = field(status_, "independent").is_object();
  const bool locked = switching() || requested_ || field(status_, "switching").is_object() || indep;
  const bool active = jstr(status_, "role") == QLatin1String("active");
  const QString target = switchTarget();
  const bool ready = state_->state() == ui::kit::ScreenState::State::Ready;
  switch_->setEnabled(manage && !locked && ready && active && !target.isEmpty());
  switch_->setToolTip(!manage   ? ui::kit::permissionTooltip(kManage)
                      : indep   ? kIndepTip
                      : locked  ? QStringLiteral("전환 중 · 조작 잠김")
                      : !ready  ? QStringLiteral("이중화 상태를 아직 모릅니다")
                      : !active ? QStringLiteral("이 노드가 Active 가 아닙니다")
                      : target.isEmpty() ? QStringLiteral("넘겨받을 Standby 노드가 없습니다")
                                         : QStringLiteral("Active 를 %1 로 넘깁니다 — 위험 동작 · 사유 · 공백 확인").arg(target));
  // 유지보수 모드 — 서버 계약에 아직 없다(남김): 늘 비활성 + 이유
  maint_->setEnabled(false);
  maint_->setToolTip(!manage ? ui::kit::permissionTooltip(kManage)
                     : indep ? kIndepTip
                             : QStringLiteral("서버 준비 중 · 유지보수 모드 API(Standby 를 점검용으로 빼고 자동 장애 조치를 멈춤)가 아직 없습니다"));
  setProperty("switching", locked);
}

// ---------------------------------------------------------------- 수동 전환

QDialog* ClusterPage::askSwitchover() {
  const QString target = switchTarget();
  if (!deps_.rest || !switch_->isEnabled() || target.isEmpty()) return nullptr;
  const QString from = nodes_.isEmpty() ? QString() : nodeName(nodes_.front());
  const json pl = field(status_, "placement");
  auto* dlg = new PanelDialog(QStringLiteral("수동 전환 %1 → %2").arg(from, target), QStringLiteral("S14-06-dialog"), kDialogWidth, this);
  dlg->titleLabel()->setFont(ui::uiFont(m::kTextBody + 1, QFont::DemiBold));
  QVBoxLayout* col = dlg->body();
  // 방식(.seg)
  QFrame* seg = segFrame(QStringLiteral("S14-06-mode"), dlg);
  seg->setAccessibleName(QStringLiteral("전환 방식"));
  QToolButton* overlap = segItem(seg, QStringLiteral("겹쳐 넘기기"), QStringLiteral("S14-06-overlap"));
  QToolButton* immediate = segItem(seg, QStringLiteral("즉시 넘기기"), QStringLiteral("S14-06-immediate"));
  overlap->setChecked(true);
  col->addWidget(seg);
  // 예상 표
  auto* table = new QFrame(dlg);
  table->setObjectName(QStringLiteral("S14-06-table"));
  table->setProperty("box", QStringLiteral("plain"));
  auto* tg = new QGridLayout(table);
  tg->setContentsMargins(m::kSpaceMd + m::kSpace2xs, m::kSpaceSm, m::kSpaceMd + m::kSpace2xs, m::kSpaceSm);
  tg->setHorizontalSpacing(m::kSpaceLg);
  tg->setVerticalSpacing(m::kSpaceSm);
  tg->setColumnStretch(0, 2);
  tg->setColumnStretch(1, 1);
  const QStringList heads = {QStringLiteral("예상"), QStringLiteral("대상"), QStringLiteral("녹화 공백")};
  for (int c = 0; c < heads.size(); ++c) {
    auto* h = new QLabel(heads[c], table);
    h->setProperty("head", true);
    h->setFont(ui::uiFont(m::kTextSm, QFont::Medium));
    tg->addWidget(h, 0, c, c == 2 ? Qt::AlignRight : Qt::AlignLeft);
  }
  QList<QLabel*> kinds, counts, gaps;
  for (int r = 0; r < 3; ++r) {
    auto* k = new QLabel(table);
    k->setObjectName(QStringLiteral("S14-06-row-%1-kind").arg(r));
    auto* n = new QLabel(table);
    n->setObjectName(QStringLiteral("S14-06-row-%1-count").arg(r));
    n->setFont(monoFont(m::kTextSm));
    auto* g = new QLabel(table);
    g->setObjectName(QStringLiteral("S14-06-row-%1-gap").arg(r));
    g->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
    tg->addWidget(k, r + 1, 0);
    tg->addWidget(n, r + 1, 1);
    tg->addWidget(g, r + 1, 2, Qt::AlignRight);
    kinds << k, counts << n, gaps << g;
  }
  col->addWidget(table);
  auto* note = new QLabel(dlg);
  note->setObjectName(QStringLiteral("S14-06-note"));
  note->setProperty("muted", true);
  note->setFont(ui::uiFont(m::kTextSm));
  note->setWordWrap(true);
  col->addWidget(note);
  auto* reason = new QLineEdit(dlg);
  reason->setObjectName(QStringLiteral("S14-06-reason"));
  reason->setPlaceholderText(QStringLiteral("예: NODE-A 디스크 3 교체 작업"));
  col->addWidget(new ui::kit::FormRow(QStringLiteral("사유 (필수)"), reason, dlg, true));
  auto* ack = new QCheckBox(dlg);
  ack->setObjectName(QStringLiteral("S14-06-ack"));
  col->addWidget(ack);
  auto* buttons = new QHBoxLayout;
  buttons->setSpacing(m::kSpaceMd);
  buttons->addWidget(new ui::HelpButton(
      QStringLiteral("S14-06 수동 전환"), QStringLiteral("Active 를 Standby 로 넘깁니다. 넘기는 동안 클라이언트는 자동으로 다시 붙습니다."),
      QStringLiteral("겹쳐 넘기기: 새 노드가 먼저 녹화를 시작하고 30초 겹친 뒤 옛 노드가 멈춥니다(공백 0, 약 40초 소요). 카메라 세션 한도 때문에 "
                     "겹칠 수 없는 카메라는 즉시 넘깁니다. 즉시 넘기기: 임대를 바로 반납하므로 공백 = 카메라 연결 + 첫 I-frame. 참고로 자동 장애 "
                     "조치 공백은 약 8~10초(실측은 이력에)입니다. 방식을 바꾸면 공백 확인을 다시 받습니다. 사유는 감사 기록에 남습니다."),
      dlg));
  buttons->addStretch(1);
  auto* cancel = ui::kit::ghostButton(QStringLiteral("취소"), dlg);
  cancel->setObjectName(QStringLiteral("S14-06-cancel"));
  cancel->setDefault(true);
  connect(cancel, &QPushButton::clicked, dlg, &QDialog::reject);
  buttons->addWidget(cancel);
  auto* start = ui::kit::primaryButton(QStringLiteral("전환 시작"), dlg);
  start->setObjectName(QStringLiteral("S14-06-start"));
  start->setAutoDefault(false);
  connect(start, &QPushButton::clicked, dlg, &QDialog::accept);
  buttons->addWidget(start);
  col->addLayout(buttons);

  const qint64 clients = jint(status_, "clients", -1);
  const QString relogin = clients >= 0 ? QStringLiteral("클라이언트 %1대 자동 재로그인").arg(clients) : QStringLiteral("클라이언트 자동 재로그인");
  auto check = [start, ack, reason] {
    const bool ok = ack->isChecked() && !reason->text().trimmed().isEmpty();
    start->setEnabled(ok);
    start->setToolTip(ok ? QString() : !ack->isChecked() ? QStringLiteral("공백 확인에 체크해야 합니다") : QStringLiteral("사유를 입력해야 합니다"));
  };
  // modeOverlap · modeNow — 표 · 안내 · 확인 글이 바뀌고, 확인 체크는 새 방식에 대해 다시 받는다
  auto setMode = [dlg, pl, kinds, counts, gaps, note, ack, relogin, check](bool ov) {
    dlg->setProperty("mode", ov ? QStringLiteral("overlap") : QStringLiteral("immediate"));
    const QList<GapRow> rows = switchoverGapRows(pl, ov);
    for (int r = 0; r < rows.size() && r < kinds.size(); ++r) {
      kinds[r]->setText(rows[r].kind);
      counts[r]->setText(rows[r].cameras >= 0 ? QStringLiteral("%1대").arg(rows[r].cameras) : QStringLiteral("—"));
      gaps[r]->setText(rows[r].gap);
      setLabelTone(gaps[r], rows[r].warn ? QStringLiteral("warn") : QStringLiteral("ok"));
    }
    note->setText(QStringLiteral("소요 약 %1 · %2 · 라이브 끊김 약 1초").arg(ov ? QStringLiteral("40초") : QStringLiteral("3초"), relogin));
    ack->setText(switchoverAckText(pl, ov));
    ack->setChecked(false);
    check();
  };
  connect(overlap, &QToolButton::clicked, dlg, [setMode] { setMode(true); });
  connect(immediate, &QToolButton::clicked, dlg, [setMode] { setMode(false); });
  connect(ack, &QCheckBox::toggled, dlg, check);
  connect(reason, &QLineEdit::textChanged, dlg, check);
  setMode(true);

  QPointer<ClusterPage> self(this);
  // startRun — 띠(전환 중) · epoch 7 → 8
  connect(dlg, &QDialog::accepted, this, [self, immediate, reason, target] {
    if (!self || self->switching()) return;
    const json body = {{"mode", immediate->isChecked() ? "immediate" : "overlap"}, {"reason", ss(reason->text().trimmed())}, {"to", ss(target)}};
    self->requested_ = true;
    self->requested_to_ = target;
    self->refreshBanner();
    self->refreshState();
    self->deps_.rest->post(kSwitchover, body, [self, target](net::ApiResult r) {
      if (!self) return;
      if (!r.ok) {
        self->requested_ = false;
        self->msg_->setText(QStringLiteral("✕ 전환 실패 · %1").arg(failReason(r, kManage)));
        setLabelTone(self->msg_, QStringLiteral("bad"));
      } else {
        self->msg_->setText(QStringLiteral("✓ 전환 요청됨 · %1 · 감사 기록").arg(target));
        setLabelTone(self->msg_, QStringLiteral("ok"));
        emit self->notice(QStringLiteral("수동 전환 요청됨 · %1").arg(target));
        // 응답이 새 상태다(이 노드는 이제 standby) — 바로 반영한다
        if (r.body.is_object()) self->status_ = r.body, self->fill();
      }
      self->msg_->show();
      self->refreshBanner();
      self->refreshState();
    });
  });
  dlg->open();
  return dlg;
}

}  // namespace nvr::client::screens::storage_cluster
