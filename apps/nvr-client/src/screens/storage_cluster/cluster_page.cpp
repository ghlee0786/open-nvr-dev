#include "screens/storage_cluster/cluster_page.h"

#include <QDateTime>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/camera_settings/settings_widgets.h"
#include "screens/storage_cluster/storage_cluster_widgets.h"
#include "ui/help_button.h"
#include "ui/kit/buttons.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/feature_probe.h"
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
using camera_settings::fieldLabel;
using camera_settings::setChip;
using health::Card;
using health::Tone;
using nlohmann::json;

namespace {

const QString kStatus = QStringLiteral("/api/v1/cluster/status");
const QString kSwitchover = QStringLiteral("/api/v1/cluster/switchover");
const QString kManage = QStringLiteral("cluster.manage");
constexpr int kNodeWidth = 300;
constexpr int kSideWidth = 360;

qint64 nowUs() { return QDateTime::currentMSecsSinceEpoch() * 1000; }

QString nodeName(const NodeView& n) {
  if (!n.name.isEmpty()) return n.name;
  return n.id.isEmpty() ? n.url : n.id;
}

QString secondsText(double s) { return QStringLiteral("%1초").arg(s, 0, 'f', s < 10 ? 1 : 0); }

}  // namespace

// ---------------------------------------------------------------- 화면

ClusterPage::ClusterPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)), timer_(new QTimer(this)) {
  setObjectName(QStringLiteral("S14"));
  ui::kit::setThemedStyle(this, camera_settings::settingsStyle() +
                                    QStringLiteral(" #S14-body { background: {{bg}}; }"
                                                   " QFrame[row=\"true\"] { border: none; border-bottom: 1px solid {{ln}}; }"
                                                   " QLabel[head=\"true\"] { color: {{tx3}}; }"
                                                   " QFrame[node=\"active\"] { border: 1px solid {{ok}}; border-radius: %1px; background: {{pn}}; }"
                                                   " QFrame[node=\"standby\"], QFrame[node=\"other\"] { border: 1px solid {{ln2}}; border-radius: %1px;"
                                                   "   background: {{pn}}; }")
                                        .arg(m::kRadiusXl));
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
      QStringLiteral("cluster.manage 권한이 있어야 수동 전환을 할 수 있고, 없으면 버튼이 꺼집니다. 서버: GET /api/v1/cluster/status · POST "
                     "/api/v1/cluster/switchover. 서버 전환 중에는 이 PC 가 다른 노드로 다시 붙는 동안 조작이 잠기고, 붙으면 새 노드의 "
                     "상태를 다시 읽습니다."),
      bar));
  epoch_ = chipLabel(QStringLiteral("S14-epoch"), bar);
  epoch_->hide();
  bar->addWidget(epoch_);
  bar->addStretch();
  ro_ = chipLabel(QStringLiteral("S14-ro"), bar);
  setChip(ro_, QStringLiteral("보기 전용 · cluster.manage 필요"), Tone::Muted);
  bar->addWidget(ro_);
  switch_ = ui::kit::secondaryButton(QStringLiteral("수동 전환…"), bar);
  switch_->setObjectName(QStringLiteral("S14-06"));
  connect(switch_, &QPushButton::clicked, this, [this] { askSwitchover(); });
  bar->addWidget(switch_);
  return bar;
}

QWidget* ClusterPage::buildBanner() {
  banner_ = new QFrame(this);
  banner_->setObjectName(QStringLiteral("S14-07"));
  banner_->setProperty("strip", QStringLiteral("warn"));
  banner_->setAttribute(Qt::WA_StyledBackground);
  auto* row = new QHBoxLayout(banner_);
  row->setContentsMargins(m::kSpaceXl, m::kSpaceSm, m::kSpaceXl, m::kSpaceSm);
  row->setSpacing(m::kSpaceMd);
  banner_text_ = new QLabel(banner_);
  banner_text_->setObjectName(QStringLiteral("S14-07-text"));
  banner_text_->setWordWrap(true);
  health::setTone(banner_text_, Tone::Warn);
  row->addWidget(banner_text_, 1);
  row->addWidget(new ui::HelpButton(
      QStringLiteral("S14-07 전환 중 · 독립 운영"), QStringLiteral("녹화를 새 노드로 옮기고 클라이언트가 자동 재로그인하는 진행 상황입니다."),
      QStringLiteral("끝나면 epoch 가 1 오르고 이력(S14-05)에 실측 공백이 남습니다. 관리 계층(설정 DB · 인증 · REST)이 응답하지 않으면 독립 "
                     "운영 모드로, 녹화 · 라이브 · 재생은 계속되지만 설정 변경 · 수동 전환은 막힙니다."),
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
  split->setContentsMargins(m::kSpaceXl, m::kSpaceXl, m::kSpaceXl, m::kSpaceXl);
  split->setSpacing(m::kSpaceXl);

  auto* left = new QVBoxLayout;
  left->setSpacing(m::kSpaceXl);
  auto* nodes = new Card(body);
  nodes->setObjectName(QStringLiteral("S14-01"));
  cardHead(nodes, QStringLiteral("노드"), nullptr, QStringLiteral("S14-01 노드 · 임대"),
           QStringLiteral("Active 가 임대(5초)를 1초마다 갱신합니다. Standby 는 하트비트 3회 실패 + 증인 확인 + 임대 만료 뒤에만 승격합니다."),
           QStringLiteral("epoch 는 승격할 때마다 1씩 오릅니다. 낮은 epoch 노드의 쓰기는 거부되어 두 노드가 동시에 Active 가 되지 않습니다. 각 "
                          "노드는 관리(설정 · 인증 · REST)와 녹화 역할을 함께 맡습니다."));
  nodes_box_ = new QHBoxLayout;
  nodes_box_->setSpacing(m::kSpaceLg);
  nodes->box()->addLayout(nodes_box_);
  // 설정 복제(S14-03)는 노드 사이에 그리는 화살표 자리 — 노드 카드 아래 한 줄로 둔다
  auto* repl_row = new QHBoxLayout;
  repl_row->addWidget(fieldLabel(QStringLiteral("설정 복제"), nodes));
  repl_ = valueLabel(QStringLiteral("S14-03"), nodes);
  repl_row->addWidget(repl_, 1);
  repl_row->addWidget(new ui::HelpButton(QStringLiteral("S14-03 설정 복제"), QStringLiteral("Standby 가 Active 의 oplog 를 당겨 설정 DB 를 맞춥니다."),
                                         QStringLiteral("seq 가 같으면 지연 0. 지연이 10초를 넘으면 주의. 녹화 인덱스 · 감사 로그는 노드마다 따로 "
                                                        "있어 복제 대상이 아닙니다."),
                                         nodes));
  nodes->box()->addLayout(repl_row);
  left->addWidget(nodes);

  auto* history = new Card(body);
  history->setObjectName(QStringLiteral("S14-05"));
  auto* hhead = cardHead(history, QStringLiteral("전환 이력"), nullptr, QStringLiteral("S14-05 전환 이력"),
                         QStringLiteral("자동 장애 조치와 수동 전환을 모두 남깁니다. 공백은 녹화 세그먼트가 실제로 끊긴 시간입니다."),
                         QStringLiteral("자동 장애 조치 공백은 약 8~10초이고, 이 표에는 서버가 잰 실측을 씁니다. 이중 녹화 카메라는 0초. 겹쳐 "
                                        "넘기기(수동)는 새 노드가 먼저 녹화를 시작하므로 0초."));
  history_pending_ = pendingMark(QStringLiteral("S14-05-pending"), QStringLiteral("서버가 아직 전환 이력을 주지 않습니다."),
                                 QStringLiteral("GET /api/v1/cluster/status 응답의 history[{at_us, kind, mode, from, to, epoch, detect_ms, "
                                                "resume_ms, gap_cameras, gap_avg_ms, cause}](PRD epoch_history · cluster.failover)"),
                                 history);
  history_pending_->hide();
  hhead->insertWidget(1, history_pending_);
  auto* heads = new QFrame(history);
  heads->setProperty("row", true);
  auto* hl = new QHBoxLayout(heads);
  hl->setContentsMargins(0, m::kSpaceXs, 0, m::kSpaceXs);
  for (const auto& [text, width] : {std::pair{QStringLiteral("시각"), 130}, {QStringLiteral("종류"), 190}, {QStringLiteral("epoch"), 50},
                                    {QStringLiteral("감지 → 재개"), 110}, {QStringLiteral("녹화 공백"), 140}, {QStringLiteral("원인"), 0}}) {
    auto* l = new QLabel(text, heads);
    l->setProperty("head", true);
    l->setFont(ui::uiFont(m::kTextSm));
    if (width) l->setFixedWidth(width);
    hl->addWidget(l, width ? 0 : 1);
  }
  history->box()->addWidget(heads);
  history_rows_ = new QVBoxLayout;
  history_rows_->setSpacing(0);
  history->box()->addLayout(history_rows_);
  history_empty_ = valueLabel(QStringLiteral("S14-05-empty"), history);
  history_empty_->setText(QStringLiteral("전환 이력이 없습니다"));
  health::setTone(history_empty_, Tone::Muted);
  history->box()->addWidget(history_empty_);
  left->addWidget(history);
  left->addStretch(1);

  auto* right = new QVBoxLayout;
  right->setSpacing(m::kSpaceXl);
  auto* witness = new Card(body);
  witness->setObjectName(QStringLiteral("S14-02"));
  witness->setFixedWidth(kSideWidth);
  auto* whead = cardHead(witness, QStringLiteral("증인"), nullptr, QStringLiteral("S14-02 증인(witness)"),
                         QStringLiteral("두 노드가 서로를 못 볼 때 누가 살아 있는지 가리는 제3의 주소입니다."),
                         QStringLiteral("Standby 가 증인에 닿지 못하면 승격하지 않습니다. 이것으로 두 노드가 동시에 Active 가 되는 분할 뇌를 막습니다."));
  witness_pending_ = pendingMark(QStringLiteral("S14-02-pending"), QStringLiteral("서버가 아직 노드별 증인 도달 여부를 주지 않습니다."),
                                 QStringLiteral("GET /api/v1/cluster/status 응답의 witness_reach{<node>: bool}"), witness);
  witness_pending_->hide();
  whead->insertWidget(1, witness_pending_);
  witness_ = valueLabel(QStringLiteral("S14-02-text"), witness);
  witness->box()->addWidget(witness_);
  right->addWidget(witness);

  auto* placement = new Card(body);
  placement->setObjectName(QStringLiteral("S14-04"));
  placement->setFixedWidth(kSideWidth);
  auto* phead = cardHead(placement, QStringLiteral("녹화 배치"), nullptr, QStringLiteral("S14-04 녹화 배치"),
                         QStringLiteral("카메라마다 장애 조치(기본) 또는 이중 녹화(항상 두 노드)를 고릅니다(카메라 설정 S10)."),
                         QStringLiteral("이중 녹화는 카메라에 세션을 하나 더 엽니다. 카메라 최대 동시 스트림 수를 넘으면 설정이 거부됩니다. 엣지 "
                                        "백필(Profile G)은 공백을 카메라 SD 카드에서 채웁니다(2단계)."));
  placement_pending_ = pendingMark(QStringLiteral("S14-04-pending"), QStringLiteral("서버가 아직 녹화 배치 요약을 주지 않습니다."),
                                   QStringLiteral("GET /api/v1/cluster/status 응답의 placement{failover, dual, edge_backfill, session_over}"),
                                   placement);
  placement_pending_->hide();
  phead->insertWidget(1, placement_pending_);
  placement_ = valueLabel(QStringLiteral("S14-04-text"), placement);
  placement->box()->addWidget(placement_);
  right->addWidget(placement);

  auto* conn = new Card(body);
  conn->setObjectName(QStringLiteral("S14-08"));
  conn->setFixedWidth(kSideWidth);
  cardHead(conn, QStringLiteral("이 PC 연결"), nullptr, QStringLiteral("S14-08 이 PC 연결"),
           QStringLiteral("연결이 끊기면 노드 목록 순서대로 다시 붙고, 세션 재개로 자동 재로그인합니다. 로그인 화면으로 떨어지지 않습니다."),
           QStringLiteral("열린 라이브 · 재생은 같은 자리에서 복원됩니다. Standby 에 쓰기 요청을 보내면 409 와 Active 주소를 받아 다시 보냅니다."));
  conn_ = valueLabel(QStringLiteral("S14-08-text"), conn);
  conn->box()->addWidget(conn_);
  right->addWidget(conn);
  msg_ = valueLabel(QStringLiteral("S14-msg"), body);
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
  const qint64 epoch = jint(status_, "epoch");
  setChip(epoch_, QStringLiteral("epoch %1").arg(epoch), Tone::Normal);
  epoch_->show();
  // 보낸 수동 전환은 이 노드가 더는 active 가 아니면 끝난 것이다
  if (requested_ && jstr(status_, "role") != QLatin1String("active")) requested_ = false;
  fillNodes();

  const double lag = replicationLagSeconds(status_, nowUs());
  const qint64 lag_seq = replicationLagSeq(status_);
  QStringList seqs;
  for (const NodeView& n : nodes_) seqs << QStringLiteral("%1 %2").arg(nodeName(n)).arg(n.oplog_seq);
  QString repl = QStringLiteral("oplog seq ") + seqs.join(QStringLiteral(" · "));
  if (nodes_.size() < 2) repl += QStringLiteral(" · 대기 노드 없음");
  else if (lag_seq >= 0) repl += QStringLiteral(" · 지연 %1건").arg(lag_seq);
  if (lag >= 0) repl += QStringLiteral(" · %1").arg(secondsText(lag));
  const QString err = jstr(field(status_, "replication"), "error");
  if (!err.isEmpty()) repl += QStringLiteral(" · ✕ %1").arg(err);
  const bool warn = lag > kLagWarnSeconds || !err.isEmpty();
  if (warn) repl = QStringLiteral("▲ ") + repl;
  repl_->setText(repl);
  repl_->setProperty("lagState", nodes_.size() < 2 ? QStringLiteral("single") : warn ? QStringLiteral("warn") : QStringLiteral("ok"));
  health::setTone(repl_, warn ? Tone::Warn : Tone::Normal);

  const QString witness = jstr(status_, "witness");
  QString wtext = witness.isEmpty() ? QStringLiteral("증인 없음 · 단일 노드 또는 증인 미설정") : witness;
  const json reach = field(status_, "witness_reach");
  if (reach.is_object()) {
    QStringList parts;
    for (auto it = reach.begin(); it != reach.end(); ++it)
      parts << QStringLiteral("%1 %2 도달").arg(it.value().is_boolean() && it.value().get<bool>() ? QStringLiteral("✓") : QStringLiteral("✕"), qs(it.key()));
    wtext += QStringLiteral("\n") + parts.join(QStringLiteral(" · "));
  }
  witness_->setText(wtext);
  witness_pending_->setVisible(!witness.isEmpty() && !reach.is_object());

  const json pl = field(status_, "placement");
  placement_pending_->setVisible(!pl.is_object());
  placement_->setText(pl.is_object() ? QStringLiteral("장애 조치 %1대\n이중 녹화 %2대\n엣지 백필 가능 %3대\n세션 한도 초과 %4")
                                           .arg(jint(pl, "failover"))
                                           .arg(jint(pl, "dual"))
                                           .arg(jint(pl, "edge_backfill"))
                                           .arg(jint(pl, "session_over") > 0 ? QStringLiteral("▲ %1").arg(jint(pl, "session_over")) : QStringLiteral("✓ 0"))
                                     : QStringLiteral("—"));
  fillHistory();

  QStringList conn;
  if (deps_.session) {
    const QUrl url = deps_.session->activeUrl();
    const QString node = deps_.session->activeNodeId();
    conn << QStringLiteral("연결 %1 · %2").arg(node.isEmpty() ? url.host() : node,
                                              url.scheme() == QLatin1String("https") ? QStringLiteral("TLS") : QStringLiteral("평문(개발)"));
    conn << QStringLiteral("재개 자격 %1").arg(deps_.session->state() == net::SessionManager::State::Online ? QStringLiteral("✓ 메모리에 있음")
                                                                                                          : QStringLiteral("↻ 다시 붙는 중"));
    QStringList order;
    for (const auto& n : deps_.session->nodes()) order << (n.id.empty() ? qs(n.url) : qs(n.id));
    conn << QStringLiteral("노드 목록 %1").arg(order.isEmpty() ? QStringLiteral("—") : order.join(QStringLiteral(" → ")));
  } else {
    conn << QStringLiteral("—");
  }
  conn_->setText(conn.join(QLatin1Char('\n')));
  refreshBanner();
  refreshState();
}

void ClusterPage::fillNodes() {
  clearLayout(nodes_box_);
  auto* host = nodes_box_->parentWidget();
  int i = 0;
  for (const NodeView& n : nodes_) {
    auto* card = new QFrame(host);
    card->setObjectName(QStringLiteral("S14-01-node-%1").arg(i));
    card->setProperty("node", n.role == QLatin1String("active") ? QStringLiteral("active")
                              : n.role == QLatin1String("standby") ? QStringLiteral("standby")
                                                                   : QStringLiteral("other"));
    card->setFixedWidth(kNodeWidth);
    auto* col = new QVBoxLayout(card);
    col->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
    col->setSpacing(m::kSpaceXs);
    auto* head = new QHBoxLayout;
    auto* name = new QLabel(nodeName(n) + (n.self ? QStringLiteral(" · 이 노드") : QString()), card);
    name->setObjectName(QStringLiteral("S14-01-name-%1").arg(i));
    name->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
    head->addWidget(name);
    head->addStretch(1);
    auto* role = new QLabel(nodeRoleText(n.role), card);
    role->setObjectName(QStringLiteral("S14-01-role-%1").arg(i));
    role->setProperty("role", n.role);
    role->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
    health::setTone(role, n.role == QLatin1String("active") ? Tone::Ok : n.role == QLatin1String("fenced") ? Tone::Bad : Tone::Muted);
    head->addWidget(role);
    col->addLayout(head);
    col->addWidget(monoLabel(n.url.isEmpty() ? QStringLiteral("—") : n.url, QStringLiteral("S14-01-url-%1").arg(i), card));
    QStringList lines;
    lines << QStringLiteral("epoch %1 · oplog seq %2").arg(n.epoch).arg(n.oplog_seq);
    lines << (n.role == QLatin1String("active") ? QStringLiteral("관리 ✓ 설정 · 인증 · REST") : QStringLiteral("관리 대기 · 읽기 전용"));
    if (n.raw.contains("cameras"))
      lines << QStringLiteral("녹화 %1대 · 라이브 중계 %2").arg(jint(n.raw, "cameras")).arg(jint(n.raw, "live_relay"));
    if (n.raw.contains("cpu_pct")) lines << QStringLiteral("부하 CPU %1%").arg(jnum(n.raw, "cpu_pct"), 0, 'f', 0);
    if (n.raw.contains("lease_remaining_ms"))
      lines << QStringLiteral("임대 %1 남음").arg(secondsText(jint(n.raw, "lease_remaining_ms") / 1000.0));
    if (!n.self) {
      if (n.raw.contains("heartbeat_rtt_ms"))
        lines << QStringLiteral("하트비트 왕복 %1 ms").arg(jnum(n.raw, "heartbeat_rtt_ms"), 0, 'f', 1);
      if (n.last_ok_us > 0) {
        const double age = std::max<double>(0, (nowUs() - n.last_ok_us) / 1e6);
        lines << QStringLiteral("%1마지막 응답 %2 전").arg(age > 3 ? QStringLiteral("▲ ") : QString(), secondsText(age));
      }
    }
    if (n.raw.contains("can_promote"))
      lines << QStringLiteral("승격 %1").arg(n.raw.value("can_promote", false) ? QStringLiteral("✓ 가능") : QStringLiteral("✕ 불가"));
    auto* detail = valueLabel(QStringLiteral("S14-01-detail-%1").arg(i), card);
    detail->setText(lines.join(QLatin1Char('\n')));
    col->addWidget(detail);
    col->addStretch(1);
    nodes_box_->addWidget(card);
    ++i;
  }
  if (nodes_.size() < 2) {
    auto* single = valueLabel(QStringLiteral("S14-01-single"), host);
    single->setText(QStringLiteral("대기 노드 없음 · 단일 노드로 운영 중\n장애 조치를 하려면 두 번째 노드와 증인을 설정합니다(서버 콘솔)."));
    health::setTone(single, Tone::Muted);
    nodes_box_->addWidget(single, 1);
  } else {
    nodes_box_->addStretch(1);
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
    hl->setContentsMargins(0, m::kSpaceXs, 0, m::kSpaceXs);
    auto add = [&](const QString& text, int width, const QString& name = {}) {
      auto* l = new QLabel(text, row);
      if (!name.isEmpty()) l->setObjectName(name);
      if (width) l->setFixedWidth(width);
      hl->addWidget(l, width ? 0 : 1);
      return l;
    };
    add(ui::kit::formatTime(r.at_us), 130)->setFont(monoFont(m::kTextSm));
    add(historyKindText(r), 190, QStringLiteral("S14-05-kind-%1").arg(i));
    add(QString::number(r.epoch), 50);
    add(r.detect_ms || r.resume_ms ? QStringLiteral("%1 + %2").arg(secondsText(r.detect_ms / 1000.0), secondsText(r.resume_ms / 1000.0))
                                   : QStringLiteral("—"),
        110);
    auto* gap = add(historyGapText(r), 140, QStringLiteral("S14-05-gap-%1").arg(i));
    health::setTone(gap, r.gap_cameras > 0 ? Tone::Warn : Tone::Ok);
    add(r.cause.isEmpty() ? QStringLiteral("—") : r.cause, 0);
    history_rows_->addWidget(row);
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
  QString mode, text;
  const json sw = field(status_, "switching");
  const json indep = field(status_, "independent");
  if (switching()) {
    mode = QStringLiteral("switching");
    text = QStringLiteral("↻ 다른 노드로 전환 중… · 자동 재로그인 중 · 조작 잠김");
  } else if (sw.is_object()) {
    mode = QStringLiteral("switching");
    text = QStringLiteral("↻ %1 로 전환 중… 녹화 이전 %2 / %3 · 클라이언트 재로그인 %4 / %5")
               .arg(jstr(sw, "to"))
               .arg(jint(sw, "rec_done"))
               .arg(jint(sw, "rec_total"))
               .arg(jint(sw, "relogin_done"))
               .arg(jint(sw, "relogin_total"));
  } else if (requested_) {
    mode = QStringLiteral("switching");
    text = QStringLiteral("↻ %1 로 전환 요청됨… · 새 Active 에 다시 붙습니다").arg(requested_to_);
  } else if (indep.is_object()) {
    mode = QStringLiteral("independent");
    text = QStringLiteral("▲ 독립 운영 모드 · 관리 계층 응답 없음 %1 · ✓ 녹화 · 라이브 · 재생 계속 · ✕ 설정 변경 막힘")
               .arg(secondsText((nowUs() - jint(indep, "since_us")) / 1e6));
  }
  banner_->setProperty("mode", mode.isEmpty() ? QStringLiteral("none") : mode);
  banner_text_->setText(text);
  banner_->setVisible(!mode.isEmpty());
}

void ClusterPage::refreshState() {
  const bool manage = canManage();
  ro_->setVisible(!manage);
  const bool locked = switching() || requested_ || field(status_, "switching").is_object() || field(status_, "independent").is_object();
  const bool active = jstr(status_, "role") == QLatin1String("active");
  const QString target = switchTarget();
  const bool ready = state_->state() == ui::kit::ScreenState::State::Ready;
  switch_->setEnabled(manage && !locked && ready && active && !target.isEmpty());
  switch_->setToolTip(!manage   ? ui::kit::permissionTooltip(kManage)
                      : locked  ? QStringLiteral("전환 중 · 조작 잠김")
                      : !ready  ? QStringLiteral("이중화 상태를 아직 모릅니다")
                      : !active ? QStringLiteral("이 노드가 Active 가 아닙니다")
                      : target.isEmpty() ? QStringLiteral("넘겨받을 Standby 노드가 없습니다")
                                         : QStringLiteral("Active 를 %1 로 넘깁니다 — 위험 동작 · 사유 · 확인").arg(target));
  setProperty("switching", locked);
}

// ---------------------------------------------------------------- 수동 전환

QDialog* ClusterPage::askSwitchover() {
  const QString target = switchTarget();
  if (!deps_.rest || !switch_->isEnabled() || target.isEmpty()) return nullptr;
  const QString from = nodes_.isEmpty() ? QString() : nodeName(nodes_.front());
  const json pl = field(status_, "placement");
  const QString cams = pl.is_object() ? QStringLiteral("%1대").arg(jint(pl, "failover") + jint(pl, "dual")) : QStringLiteral("모든 녹화 카메라");
  auto* dlg = new ui::kit::DangerConfirm(
      QStringLiteral("수동 전환 · %1 → %2").arg(from, target),
      QStringLiteral("▲ Active 를 %1 로 넘깁니다. 넘기는 동안 클라이언트는 자동으로 다시 붙고 epoch 가 1 오릅니다. 참고로 자동 장애 조치 공백은 약 "
                     "8~10초(실측은 이력)입니다. 사유와 사용자는 감사 로그에 남습니다.")
          .arg(target),
      target, QStringLiteral("전환 시작"), this);
  dlg->setObjectName(QStringLiteral("S14-06-dialog"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  auto* modes = new QWidget(dlg);
  auto* mcol = new QVBoxLayout(modes);
  mcol->setContentsMargins(0, 0, 0, 0);
  mcol->setSpacing(m::kSpaceXs);
  mcol->addWidget(fieldLabel(QStringLiteral("방식"), modes));
  auto* overlap = new QRadioButton(QStringLiteral("겹쳐 넘기기 · 공백 0 · 약 40초"), modes);
  overlap->setObjectName(QStringLiteral("S14-06-overlap"));
  overlap->setChecked(true);
  auto* immediate = new QRadioButton(QStringLiteral("즉시 넘기기 · 공백 = 카메라 연결 + 첫 I-frame"), modes);
  immediate->setObjectName(QStringLiteral("S14-06-immediate"));
  mcol->addWidget(overlap);
  mcol->addWidget(immediate);
  auto* estimate = valueLabel(QStringLiteral("S14-06-estimate"), modes);
  auto refresh = [estimate, overlap, cams] {
    // 예상 표 — 겹쳐 넘기기는 새 노드가 먼저 녹화를 시작한다(세션 한도로 겹칠 수 없는 카메라는 즉시)
    estimate->setText(overlap->isChecked() ? QStringLiteral("예상 · 녹화 %1 · 공백 0초 · 이중 녹화 카메라 0초 · 소요 약 40초").arg(cams)
                                           : QStringLiteral("예상 · 녹화 %1 · 공백 카메라마다 연결 + 첫 I-frame(약 1~3초) · 이중 녹화 카메라 0초").arg(cams));
  };
  refresh();
  connect(overlap, &QRadioButton::toggled, estimate, refresh);
  mcol->addWidget(estimate);
  if (auto* box = qobject_cast<QVBoxLayout*>(dlg->layout())) box->insertWidget(2, modes);
  QPointer<ClusterPage> self(this);
  connect(dlg, &QDialog::accepted, this, [self, dlg, immediate, target] {
    if (!self || self->switching()) return;
    const json body = {{"mode", immediate->isChecked() ? "immediate" : "overlap"}, {"reason", ss(dlg->reason())}, {"to", ss(target)}};
    self->requested_ = true;
    self->requested_to_ = target;
    self->refreshBanner();
    self->refreshState();
    self->deps_.rest->post(kSwitchover, body, [self, target](net::ApiResult r) {
      if (!self) return;
      if (!r.ok) {
        self->requested_ = false;
        self->msg_->setText(QStringLiteral("✕ 전환 실패 · %1").arg(failReason(r, kManage)));
        health::setTone(self->msg_, Tone::Bad);
      } else {
        self->msg_->setText(QStringLiteral("✓ 전환 요청됨 · %1 · 감사 기록").arg(target));
        health::setTone(self->msg_, Tone::Ok);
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
