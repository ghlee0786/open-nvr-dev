#include "screens/storage_cluster/storage_page.h"

#include <algorithm>
#include <optional>
#include <utility>

#include <QComboBox>
#include <QDateTime>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSet>
#include <QSpinBox>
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
using camera_settings::fieldLabel;
using camera_settings::setChip;
using health::Card;
using health::Tone;
using nlohmann::json;

namespace {

const QString kVolumes = QStringLiteral("/api/v1/storage/volumes");
const QString kTargets = QStringLiteral("/api/v1/storage/event-targets");
const QString kCameras = QStringLiteral("/api/v1/cameras");
const QString kClusterStatus = QStringLiteral("/api/v1/cluster/status");
const QString kStorageManage = QStringLiteral("storage.manage");
const QString kSystemConfig = QStringLiteral("system.config");
const QString kLockedTip = QStringLiteral("서버 전환 중 · 변경 잠김");
constexpr int kRightWidth = 360;   // 오른쪽 열(암호 모듈 · 키 · 파기 기록) — 와이어프레임 flex 1 1 360px
constexpr int kPathWidth = 150;    // 볼륨 경로 칸
constexpr int kStateWidth = 190;   // 볼륨 상태 칸
constexpr int kDialogWidth = 480;  // 와이어프레임 .dlg max-width
constexpr qint64 kPeerStaleUs = 5'000'000;  // 피어 하트비트가 5초 넘게 없으면 연결 안 됨

qint64 nowUs() { return QDateTime::currentMSecsSinceEpoch() * 1000; }

QSpinBox* spin(int lo, int hi, const QString& name, QWidget* parent) {
  auto* s = new QSpinBox(parent);
  s->setObjectName(name);
  s->setRange(lo, hi);
  s->setFixedWidth(64);
  s->setAlignment(Qt::AlignRight);
  return s;
}

QLabel* cell(const QString& text, QWidget* parent, bool mono = false) {
  auto* l = new QLabel(text, parent);
  l->setContentsMargins(0, m::kSpaceSm, 0, m::kSpaceSm);
  if (mono) l->setFont(monoFont(m::kTextSm));
  return l;
}

QFrame* rule(QWidget* parent) {
  auto* f = new QFrame(parent);
  f->setProperty("sep", QStringLiteral("top"));
  f->setFixedHeight(1);
  return f;
}

// 노드 이름 · id 가 이중화 상태의 자기 노드 · 피어 중 무엇인지
json clusterNode(const json& status, const QString& name) {
  if (!status.is_object()) return {};
  auto same = [&](const json& n) { return jstr(n, "name") == name || jstr(n, "node") == name; };
  if (same(status)) return status;
  for (const json& p : field(status, "peers"))
    if (same(p)) return p;
  return {};
}

}  // namespace

// ---------------------------------------------------------------- 화면

StoragePage::StoragePage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S13"));
  ui::kit::setThemedStyle(this, camera_settings::settingsStyle() + storageClusterStyle() +
                                    QStringLiteral(" #S13-body { background: {{bg}}; }"
                                                   " QLabel[head=\"true\"] { color: {{tx3}}; }"
                                                   // 파기 기록 줄 — 보존 파기는 tx2, 용량 선삭제(▲)는 줄 전체 evt(와이어프레임).
                                                   // 이 페이지 규칙이 카드 안쪽 tone 규칙보다 가까우므로 선삭제 색도 여기서 정한다.
                                                   " QLabel[shred=\"retention\"] { color: {{tx2}}; }"
                                                   " QLabel[shred=\"early\"] { color: {{evt}}; }"));
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildToolbar());
  col->addWidget(buildBands());

  auto* scroll = new QScrollArea(this);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  body_ = new QWidget;
  body_->setObjectName(QStringLiteral("S13-body"));
  auto* split = new QHBoxLayout(body_);
  split->setContentsMargins(m::kSpaceXl, m::kSpaceLg + m::kSpace2xs, m::kSpaceXl, m::kSpaceXl);
  split->setSpacing(m::kSpaceLg + m::kSpace2xs);
  auto* left = new QVBoxLayout;
  left->setSpacing(m::kSpaceLg + m::kSpace2xs);
  left->addWidget(buildVolumes(body_));
  auto* pair = new QHBoxLayout;
  pair->setSpacing(m::kSpaceLg + m::kSpace2xs);
  pair->addWidget(buildRetention(body_), 1, Qt::AlignTop);
  pair->addWidget(buildTargets(body_), 1, Qt::AlignTop);
  left->addLayout(pair);
  left->addStretch(1);
  auto* right = new QVBoxLayout;
  right->setSpacing(m::kSpaceLg + m::kSpace2xs);
  for (QWidget* w : {buildCrypto(body_), buildKeys(body_), buildShred(body_)}) {
    w->setFixedWidth(kRightWidth);
    right->addWidget(w);
  }
  right->addStretch(1);
  split->addLayout(left, 1);
  split->addLayout(right);
  scroll->setWidget(body_);
  col->addWidget(scroll, 1);

  if (deps_.session) {
    connect(deps_.session, &net::SessionManager::stateChanged, this, [this] { refreshState(); });
    connect(deps_.session, &net::SessionManager::loggedIn, this, [this] { refreshState(); });
    // 전환이 끝나면 새 노드의 값으로 다시 읽는다
    connect(deps_.session, &net::SessionManager::sessionRestored, this, [this] {
      if (loaded_) reload();
    });
  }
  refreshState();
}

QWidget* StoragePage::buildToolbar() {
  auto* bar = new ui::kit::Toolbar(this);
  bar->setObjectName(QStringLiteral("S13-head"));
  auto* crumb = new QLabel(QStringLiteral("설정 ›"), bar);
  crumb->setProperty("muted", true);
  crumb->setFont(ui::uiFont(m::kTextSm));
  bar->addWidget(crumb);
  auto* title = new QLabel(QStringLiteral("저장소 · 키"), bar);
  title->setObjectName(QStringLiteral("S13-title"));
  title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  bar->addWidget(title);
  bar->addWidget(new ui::HelpButton(
      QStringLiteral("S13 저장소 · 키"), QStringLiteral("노드별 볼륨 · 보존 예측 · 이벤트 저장 대상과 암호 모듈 · 키 상태를 봅니다."),
      QStringLiteral("볼륨 · 이벤트 저장 대상 · 파기 기록은 storage.manage, 암호 모듈 · 키는 system.config 권한이 필요합니다. 권한이 없으면 "
                     "버튼이 꺼지고 툴팁에 필요한 권한이 나옵니다. 불러오는 동안 카드는 자리표시로 보입니다. 노드에 연결할 수 없으면 마지막으로 "
                     "받은 값을 흐리게 보여 주고 시각을 표시합니다. 서버 전환 중에는 변경 동작이 잠깁니다. 서버에 아직 없는 기능은 그 구역만 "
                     "'서버 준비 중'으로 보입니다. 보존 일수 · 이벤트 저장 대상은 카메라 설정(S10)에서 정합니다."),
      bar));
  bar->addStretch();
  node_label_ = new QLabel(QStringLiteral("노드"), bar);
  node_label_->setProperty("lb", true);
  bar->addWidget(node_label_);
  node_seg_ = segFrame(QStringLiteral("S13-node"), bar);
  node_seg_->setAccessibleName(QStringLiteral("노드 고르기"));
  bar->addWidget(node_seg_);
  node_label_->hide();
  node_seg_->hide();
  return bar;
}

QWidget* StoragePage::buildBands() {
  auto* w = new QWidget(this);
  auto* col = new QVBoxLayout(w);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);

  // 노드 연결 안 됨 — 마지막 값 표시(와이어프레임 nodeDown)
  node_band_ = new QFrame(w);
  node_band_->setObjectName(QStringLiteral("S13-nodeband"));
  node_band_->setProperty("strip", QStringLiteral("bad"));
  node_band_->setAttribute(Qt::WA_StyledBackground);
  node_band_->setAccessibleName(QStringLiteral("노드 연결 상태"));
  auto* row = new QHBoxLayout(node_band_);
  row->setContentsMargins(m::kSpaceLg + m::kSpace2xs, m::kSpaceMd, m::kSpaceLg + m::kSpace2xs, m::kSpaceMd);
  row->setSpacing(m::kSpaceMd + m::kSpace2xs);
  node_band_text_ = new QLabel(node_band_);
  node_band_text_->setObjectName(QStringLiteral("S13-nodeband-text"));
  node_band_text_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  setLabelTone(node_band_text_, QStringLiteral("bad"));
  row->addWidget(node_band_text_);
  node_band_detail_ = new QLabel(node_band_);
  node_band_detail_->setObjectName(QStringLiteral("S13-nodeband-detail"));
  node_band_detail_->setFont(ui::uiFont(m::kTextSm));
  row->addWidget(node_band_detail_, 1);
  auto* cluster = ui::kit::ghostButton(QStringLiteral("이중화 보기"), node_band_);
  cluster->setObjectName(QStringLiteral("S13-nodeband-cluster"));
  ui::kit::setButtonSmall(cluster);
  connect(cluster, &QPushButton::clicked, this, &StoragePage::openCluster);
  row->addWidget(cluster);
  node_band_->hide();
  col->addWidget(node_band_);

  switch_band_ = new QFrame(w);
  switch_band_->setObjectName(QStringLiteral("S13-switching"));
  switch_band_->setProperty("strip", QStringLiteral("warn"));
  switch_band_->setAttribute(Qt::WA_StyledBackground);
  auto* srow = new QHBoxLayout(switch_band_);
  srow->setContentsMargins(m::kSpaceLg + m::kSpace2xs, m::kSpaceMd, m::kSpaceLg + m::kSpace2xs, m::kSpaceMd);
  auto* stext = new QLabel(QStringLiteral("↻ 서버 전환 중… · 변경 잠김 · 전환이 끝나면 새 노드의 값으로 다시 불러옵니다"), switch_band_);
  setLabelTone(stext, QStringLiteral("warn"));
  srow->addWidget(stext, 1);
  switch_band_->hide();
  col->addWidget(switch_band_);
  return w;
}

QWidget* StoragePage::buildVolumes(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S13-01"));
  auto* head = cardHead(card, QStringLiteral("볼륨"), nullptr, QStringLiteral("S13-01 볼륨"),
                        QStringLiteral("녹화 · 이벤트 · 핫 스페어 볼륨의 사용률과 상태입니다. 흰 선은 쓰기 상한(기본 95%)입니다."),
                        QStringLiteral("상한에 닿거나 여유가 reserve_gb 아래로 내려가면 오래된 녹화부터 먼저 지우고 파기 기록에 남깁니다. 볼륨이 고장 "
                                       "나면 핫 스페어로 자동 전환합니다. 디스크 교체 순서: 쓰기 멈춤 → 핫 스페어 전환 → 교체 → 다시 구성 → 핫 스페어 "
                                       "복귀. 제거는 '쓰기만 멈춤'(기존 녹화는 읽기 전용) 또는 '목록에서 빼기'(그 볼륨 녹화는 다시 붙일 때까지 재생 "
                                       "불가)이며 사유 · 경로 확인을 거쳐 감사 로그에 남습니다. 마지막 녹화 볼륨은 제거할 수 없습니다."));
  vol_node_ = new QLabel(card);
  vol_node_->setObjectName(QStringLiteral("S13-01-node"));
  vol_node_->setProperty("muted", true);
  vol_node_->setFont(ui::uiFont(m::kTextSm));
  head->insertWidget(1, vol_node_);
  vol_add_ = ui::kit::secondaryButton(QStringLiteral("＋ 볼륨 추가"), card);
  vol_add_->setObjectName(QStringLiteral("S13-01-add"));
  ui::kit::setButtonSmall(vol_add_);
  connect(vol_add_, &QPushButton::clicked, this, [this] { askAddVolume(); });
  head->insertWidget(head->count() - 1, vol_add_);
  auto* content = new QWidget;
  auto* box = new QVBoxLayout(content);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(0);
  vol_rows_ = new QVBoxLayout;
  vol_rows_->setSpacing(0);
  box->addLayout(vol_rows_);
  vol_msg_ = valueLabel(QStringLiteral("S13-01-msg"), content);
  vol_msg_->hide();
  box->addWidget(vol_msg_);
  vol_state_ = new ui::kit::ScreenState(content, card);
  vol_state_->setObjectName(QStringLiteral("S13-01-state"));
  connect(vol_state_, &ui::kit::ScreenState::retryRequested, this, &StoragePage::loadVolumes);
  connect(vol_state_, &ui::kit::ScreenState::actionRequested, this, [this] { askAddVolume(); });
  card->box()->addWidget(vol_state_);
  return card;
}

QWidget* StoragePage::buildRetention(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S13-02"));
  cardHead(card, QStringLiteral("보존 예측"), nullptr, QStringLiteral("S13-02 보존 예측"),
           QStringLiteral("카메라별 실측 비트레이트로 설정한 보존 일수를 채울 수 있는지 계산합니다."),
           QStringLiteral("부족한 카메라는 ▲ 로 표시합니다. 해결: 보존 일수 · 비트레이트 조정(카메라 설정 S10-06), 볼륨 추가. 예상은 녹화 볼륨(쓰기 "
                          "상한까지 · 이중화면 Active 노드의 것)마다 그 볼륨에 배정된 카메라가 나눠 쓴다고 보고 계산합니다 — 꽉 찬 볼륨의 카메라만 부족해집니다. 볼륨이 실측 "
                          "쓰기 속도를 알려 주면 그것으로 채움 속도를 잽니다. 배정을 모르면 녹화 볼륨 전체를 함께 쓴다고 봅니다. 실측 전에는 녹화 "
                          "프로파일의 설정 비트레이트를 씁니다. 이중 녹화 카메라는 두 노드에서 각각 계산합니다."));
  auto* content = new QWidget;
  auto* box = new QVBoxLayout(content);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(m::kSpaceMd);
  ret_grid_host_ = new QWidget(content);
  ret_grid_host_->setObjectName(QStringLiteral("S13-02-table"));
  ret_grid_host_->setAccessibleName(QStringLiteral("카메라별 보존 예측"));
  ret_grid_ = new QGridLayout(ret_grid_host_);
  ret_grid_->setContentsMargins(0, 0, 0, 0);
  ret_grid_->setHorizontalSpacing(m::kSpaceLg);
  ret_grid_->setVerticalSpacing(0);
  box->addWidget(ret_grid_host_);
  ret_total_ = valueLabel(QStringLiteral("S13-02-total"), content);
  ret_total_->setFont(ui::uiFont(m::kTextSm));
  box->addWidget(ret_total_);
  ret_state_ = new ui::kit::ScreenState(content, card);
  ret_state_->setObjectName(QStringLiteral("S13-02-state"));
  connect(ret_state_, &ui::kit::ScreenState::retryRequested, this, &StoragePage::loadRetention);
  card->box()->addWidget(ret_state_);
  return card;
}

QWidget* StoragePage::buildTargets(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S13-03"));
  cardHead(card, QStringLiteral("이벤트 저장 대상"), nullptr, QStringLiteral("S13-03 이벤트 저장 대상"),
           QStringLiteral("이벤트 클립을 보낼 로컬 · 원격 대상입니다. 카메라마다 대상을 고릅니다(S10-08)."),
           QStringLiteral("원격 대상이 끊기면 클립을 로컬 디스크 버퍼(최대 20 GB)에 쌓고 다시 시도합니다. 버퍼가 넘치면 경보를 냅니다. 대상이 "
                          "하나도 없으면 녹화본에 표시만 남습니다. [다시 시도]는 storage.manage 권한이 필요합니다."));
  auto* content = new QWidget;
  auto* box = new QVBoxLayout(content);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(m::kSpaceMd);
  tgt_rows_ = new QVBoxLayout;
  tgt_rows_->setSpacing(m::kSpaceMd);
  box->addLayout(tgt_rows_);
  tgt_msg_ = valueLabel(QStringLiteral("S13-03-msg"), content);
  tgt_msg_->hide();
  box->addWidget(tgt_msg_);
  tgt_state_ = new ui::kit::ScreenState(content, card);
  tgt_state_->setObjectName(QStringLiteral("S13-03-state"));
  connect(tgt_state_, &ui::kit::ScreenState::retryRequested, this, &StoragePage::loadTargets);
  card->box()->addWidget(tgt_state_);
  return card;
}

// ---------------------------------------------------------------- 불러오기

void StoragePage::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  if (!loaded_) reload();
}

void StoragePage::reload() {
  if (!deps_.rest) return;
  loaded_ = true;
  ++generation_;
  loadCluster();
  loadVolumes();
  loadRetention();
  loadTargets();
  loadCrypto();
  loadKeys();
  loadShred();
}

void StoragePage::loadCluster() {
  // 노드 역할 · 연결 여부 · KEK 두 노드 확인에만 쓴다. 단일 구성(404)이나 권한 없음이면 없는 채로 둔다.
  const int gen = generation_;
  QPointer<StoragePage> self(this);
  deps_.rest->get(kClusterStatus, [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    self->cluster_ = r.ok && r.body.is_object() ? r.body : json();
    self->fillNodes();
    self->fillKeys();
    self->fillRetention();  // 녹화하는 노드(Active)의 볼륨으로 다시 센다
    self->refreshState();
  });
}

void StoragePage::loadVolumes() {
  if (!deps_.rest) return;
  // 이미 값이 있으면 자리표시로 지우지 않는다 — 오류면 직전 값을 흐리게 둔다(ScreenState::showError)
  if (!volumes_known_) vol_state_->showLoading();
  const int gen = generation_;
  QPointer<StoragePage> self(this);
  deps_.rest->get(kVolumes, [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    if (!ui::kit::applyProbe(self->vol_state_, ui::kit::classifyProbe(r), r,
                             {QStringLiteral("GET /api/v1/storage/volumes"), QStringLiteral("POST /api/v1/storage/volumes"),
                              QStringLiteral("POST /api/v1/storage/volumes/{id}/drain"), QStringLiteral("DELETE /api/v1/storage/volumes/{id}")},
                             kStorageManage)) {
      // 연결 실패 · 서버 오류면 직전 값을 흐리게 남기고(예측도 그대로), 권한 없음 · 서버 준비 중이면 값을 버린다
      if (r.error.http_status != 0 && r.error.http_status < 500) {
        self->volumes_known_ = false;
        self->volumes_.clear();
      }
      self->fillRetention();
      return self->refreshState();
    }
    self->volumes_ = volumesFromJson(r.body.is_array() ? r.body : field(r.body, "items"));  // 서버는 {items:[…]}
    self->volumes_known_ = true;
    self->fillNodes();
    self->fillVolumes();
    self->fillRetention();
    self->refreshState();
  });
}

void StoragePage::loadRetention() {
  if (!deps_.rest) return;
  if (order_.isEmpty()) ret_state_->showLoading();
  const int gen = generation_;
  QPointer<StoragePage> self(this);
  deps_.rest->get(kCameras, [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    if (!ui::kit::applyProbe(self->ret_state_, ui::kit::classifyProbe(r), r, {QStringLiteral("GET /api/v1/cameras")})) return self->refreshState();
    self->order_.clear();
    self->names_.clear();
    self->days_.clear();
    const json cams = r.body.is_array() ? r.body : json::array();
    for (const json& c : cams) {
      const QString id = jstr(c, "id");
      if (id.isEmpty()) continue;
      self->order_ << id;
      self->names_[id] = jstr(c, "name").isEmpty() ? id : jstr(c, "name");
      self->days_[id] = static_cast<int>(jint(field(c, "recording"), "retention_days", 30));
      // 실측 전에는 녹화 프로파일의 설정 비트레이트로 계산한다
      if (!self->kbps_.contains(id))
        for (const json& mp : field(c, "media_profiles"))
          if (jstr(mp, "token") == jstr(c, "record_profile") && jnum(mp, "bitrate_kbps") > 0) self->kbps_[id] = jnum(mp, "bitrate_kbps");
    }
    if (self->order_.isEmpty()) {
      self->ret_state_->showEmpty(QStringLiteral("카메라가 없습니다"), QStringLiteral("카메라를 추가하면 보존 예측을 볼 수 있습니다"));
      return self->refreshState();
    }
    self->ret_state_->showReady();
    self->fillRetention();
    self->refreshState();
    // 실측 평균 비트레이트(녹화 채널) — 받는 대로 예측을 고친다
    for (const QString& id : self->order_)
      self->deps_.rest->get(kCameras + QLatin1Char('/') + id + QStringLiteral("/diagnostics"), [self, gen, id](net::ApiResult d) {
        if (!self || gen != self->generation_ || !d.ok) return;
        const double kbps = jnum(field(field(field(d.body, "channels"), "record"), "stats"), "bitrate_kbps");
        if (kbps <= 0) return;
        self->kbps_[id] = kbps;
        self->fillRetention();
      });
  });
}

void StoragePage::loadTargets() {
  if (!deps_.rest) return;
  if (targets_.empty()) tgt_state_->showLoading();
  const int gen = generation_;
  QPointer<StoragePage> self(this);
  deps_.rest->get(kTargets, [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    if (!ui::kit::applyProbe(self->tgt_state_, ui::kit::classifyProbe(r), r,
                             {QStringLiteral("GET /api/v1/storage/event-targets"), QStringLiteral("POST /api/v1/storage/event-targets/{id}/retry")},
                             kStorageManage))
      return self->refreshState();
    // 서버는 {items:[{id, kind, config}]}(routes_storage.cpp) — 배열 · {targets} 는 앞선 모양
    self->targets_ = r.body.is_array()                       ? r.body
                     : field(r.body, "items").is_array()   ? field(r.body, "items")
                     : field(r.body, "targets").is_array() ? field(r.body, "targets")
                                                           : json::array();
    self->fillTargets();
    self->refreshState();
  });
}

// ---------------------------------------------------------------- 채우기

void StoragePage::fillNodes() {
  nodes_ = volumeNodes(volumes_);
  if (!nodes_.contains(node_)) {
    const QString self_name = jstr(cluster_, "name").isEmpty() ? jstr(cluster_, "node") : jstr(cluster_, "name");
    node_ = nodes_.contains(self_name) ? self_name : nodes_.value(0);
  }
  qDeleteAll(node_buttons_);
  node_buttons_.clear();
  int i = 0;
  for (const QString& n : nodes_) {
    const json cn = clusterNode(cluster_, n);
    const QString role = jstr(cn, "role");
    const bool stale = cn.is_object() && jint(cn, "last_ok_us") > 0 && nowUs() - jint(cn, "last_ok_us") > kPeerStaleUs;
    QString label = n;
    if (nodeOffline(volumes_, n) || stale) label += QStringLiteral(" ○ 꺼짐");
    else if (role == QLatin1String("active")) label += QStringLiteral(" ● Active");
    else if (role == QLatin1String("standby")) label += QStringLiteral(" ● Standby");
    auto* b = segItem(node_seg_, label, QStringLiteral("S13-node-%1").arg(i++));
    b->setProperty("node", n);
    b->setChecked(n == node_);
    connect(b, &QToolButton::clicked, this, [this, n] { setNode(n); });
    node_buttons_ << b;
  }
  const bool many = nodes_.size() > 1;
  node_label_->setVisible(many);
  node_seg_->setVisible(many);
}

void StoragePage::setNode(const QString& node) {
  if (!nodes_.contains(node)) return;
  node_ = node;
  for (QToolButton* b : node_buttons_) b->setChecked(b->property("node").toString() == node_);
  fillVolumes();
  refreshState();
}

bool StoragePage::nodeDown() const { return !node_.isEmpty() && nodeOffline(volumes_, node_); }

QString StoragePage::peerDownName() const {
  for (const json& p : field(cluster_, "peers")) {
    const QString name = jstr(p, "name").isEmpty() ? jstr(p, "node") : jstr(p, "name");
    const bool stale = jint(p, "last_ok_us") > 0 && nowUs() - jint(p, "last_ok_us") > kPeerStaleUs;
    if (stale || nodeOffline(volumes_, name)) return name;
  }
  // 이중화 상태가 없어도 볼륨으로 안다(다른 노드의 볼륨이 모두 offline)
  for (const QString& n : nodes_)
    if (nodeOffline(volumes_, n)) return n;
  return {};
}

void StoragePage::fillVolumes() {
  clearLayout(vol_rows_);
  vol_remove_.clear();
  vol_node_->setText(node_);
  vol_node_->setVisible(!node_.isEmpty());
  QList<Volume> shown;
  for (const Volume& v : volumes_)
    if (node_.isEmpty() || v.node == node_) shown << v;
  if (shown.isEmpty()) {
    vol_state_->showEmpty(QStringLiteral("볼륨이 없습니다"), QStringLiteral("녹화할 볼륨이 없으면 녹화가 시작되지 않습니다"), QStringLiteral("볼륨 추가"));
    return;
  }
  vol_state_->showReady();
  auto* host = vol_rows_->parentWidget();
  for (const Volume& v : shown) {
    auto* row = new QFrame(host);
    row->setObjectName(QStringLiteral("S13-01-vol-%1").arg(v.id));
    row->setProperty("sep", QStringLiteral("top"));
    row->setProperty("volumeState", v.state);
    const bool offline = v.state == QLatin1String("offline");
    auto* rl = new QHBoxLayout(row);
    rl->setContentsMargins(0, m::kSpaceMd, 0, m::kSpaceXs);
    rl->setSpacing(m::kSpaceLg);
    // 경로(mono 500) + 역할 · 용량
    auto* name = new QWidget(row);
    name->setFixedWidth(kPathWidth);
    auto* nl = new QVBoxLayout(name);
    nl->setContentsMargins(0, 0, 0, 0);
    nl->setSpacing(0);
    auto* path = new QLabel(v.path, name);
    path->setObjectName(QStringLiteral("S13-01-path-%1").arg(v.id));
    path->setFont(ui::monoFont(m::kTextBody, QFont::Medium));
    path->setToolTip(v.node.isEmpty() ? v.path : QStringLiteral("%1 · %2").arg(v.node, v.path));
    nl->addWidget(path);
    auto* role = new QLabel(volumeRoleLine(v), name);
    role->setObjectName(QStringLiteral("S13-01-role-%1").arg(v.id));
    role->setProperty("muted", true);
    role->setFont(ui::uiFont(m::kTextXs));
    nl->addWidget(role);
    rl->addWidget(name);
    // 막대 + 사용 글
    auto* use = new QWidget(row);
    auto* ul = new QVBoxLayout(use);
    ul->setContentsMargins(0, 0, 0, 0);
    ul->setSpacing(m::kSpaceXs);
    auto* bar = new UsageBar(use);
    bar->setObjectName(QStringLiteral("S13-01-bar-%1").arg(v.id));
    bar->setValue(usedPct(v), v.max_use_pct);
    bar->setToolTip(QStringLiteral("쓰기 상한 %1%").arg(v.max_use_pct));
    ul->addWidget(bar);
    QString used_text = volumeUsageText(v);
    if (offline && v.state_us > 0) used_text += QStringLiteral(" · %1 값").arg(ui::kit::formatTime(v.state_us, ui::kit::TimeFormat::Time).left(5));
    auto* used = new QLabel(used_text, use);
    used->setObjectName(QStringLiteral("S13-01-used-%1").arg(v.id));
    used->setProperty("muted", true);
    used->setFont(monoFont(m::kTextXs));
    ul->addWidget(used);
    rl->addWidget(use, 1);
    const VolumeStatus st = volumeStatus(v);
    auto* state = new QLabel(st.text, row);
    state->setObjectName(QStringLiteral("S13-01-state-%1").arg(v.id));
    state->setFixedWidth(kStateWidth);
    state->setFont(ui::uiFont(m::kTextSm));
    state->setProperty("statusTone", st.tone);
    setLabelTone(state, st.tone);
    rl->addWidget(state);
    auto* remove = ui::kit::iconButton(QStringLiteral("x"), QStringLiteral("%1 볼륨 제거").arg(v.path), row);
    remove->setObjectName(QStringLiteral("S13-01-remove-%1").arg(v.id));
    remove->setProperty("volume", v.id);
    connect(remove, &QToolButton::clicked, this, [this, id = v.id] { askRemoveVolume(id); });
    vol_remove_ << remove;
    rl->addWidget(remove);
    vol_rows_->addWidget(row);
    row->show();  // 다시 채운 줄이 다음 이벤트 루프까지 비어 보이지 않게
  }
}

void StoragePage::fillRetention() {
  if (!ret_grid_) return;
  clearLayout(ret_grid_);
  if (order_.isEmpty()) return;
  const QStringList heads = {QStringLiteral("카메라"), QStringLiteral("평균"), QStringLiteral("설정"), QStringLiteral("예상")};
  for (int c = 0; c < heads.size(); ++c) {
    auto* l = new QLabel(heads[c], ret_grid_host_);
    l->setProperty("head", true);
    l->setContentsMargins(0, m::kSpaceXs, 0, m::kSpaceXs);
    ret_grid_->addWidget(l, 0, c);
  }
  QList<RetentionInput> in;
  for (const QString& id : order_) in << RetentionInput{id, kbps_.value(id), days_.value(id)};
  // 카메라는 녹화 볼륨 하나에 고정된다 — 볼륨별로 계산해 꽉 찬 볼륨의 카메라만 ▲ 부족(PRD R2.6)
  // 녹화는 Active 노드가 한다 — 이중화면 Active 노드의 볼륨만 센다(Standby · 보관 노드 볼륨을 더하지 않는다)
  QString rec_node;
  if (jstr(cluster_, "role") == QLatin1String("active")) rec_node = jstr(cluster_, "name").isEmpty() ? jstr(cluster_, "node") : jstr(cluster_, "name");
  for (const json& peer : field(cluster_, "peers"))
    if (rec_node.isEmpty() && jstr(peer, "role") == QLatin1String("active")) rec_node = jstr(peer, "name").isEmpty() ? jstr(peer, "node") : jstr(peer, "name");
  QList<Volume> rec_volumes;
  for (const Volume& v : volumes_)
    if (rec_node.isEmpty() || v.node.isEmpty() || v.node == rec_node) rec_volumes << v;
  const RetentionEstimate e = volumes_known_ ? estimateRetention(in, rec_volumes) : estimateRetention(in, 0.0);
  const double usable = e.usable;
  int r = 1;
  for (int i = 0; i < order_.size(); ++i) {
    const QString& id = order_[i];
    ret_grid_->addWidget(rule(ret_grid_host_), r++, 0, 1, 4);
    auto* name = cell(names_.value(id), ret_grid_host_);
    name->setObjectName(QStringLiteral("S13-02-name-%1").arg(id));
    ret_grid_->addWidget(name, r, 0);
    auto* avg = cell(kbps_.value(id) > 0 ? QStringLiteral("%1 Mbps").arg(kbps_.value(id) / 1000.0, 0, 'f', 1) : QStringLiteral("—"), ret_grid_host_, true);
    avg->setObjectName(QStringLiteral("S13-02-avg-%1").arg(id));
    ret_grid_->addWidget(avg, r, 1);
    const int set = days_.value(id);
    auto* days = cell(QStringLiteral("%1일").arg(set), ret_grid_host_);
    days->setObjectName(QStringLiteral("S13-02-days-%1").arg(id));
    ret_grid_->addWidget(days, r, 2);
    const double d = e.est_days.value(i, -1);
    auto* est = cell({}, ret_grid_host_);
    est->setObjectName(QStringLiteral("S13-02-est-%1").arg(id));
    if (d < 0 || usable <= 0) {
      est->setText(QStringLiteral("—"));
      est->setToolTip(d < 0 ? QStringLiteral("비트레이트를 아직 모릅니다") : QStringLiteral("녹화 볼륨 용량을 모릅니다"));
      setLabelTone(est, QStringLiteral("muted"));
      est->setProperty("estimate", QStringLiteral("unknown"));
    } else if (d + 0.5 < set) {
      est->setText(QStringLiteral("▲ %1일 · 부족").arg(static_cast<int>(d)));
      est->setToolTip(QStringLiteral("설정 %1일을 채우지 못합니다").arg(set));
      setLabelTone(est, QStringLiteral("warn"));
      est->setProperty("estimate", QStringLiteral("short"));
    } else {
      est->setText(QStringLiteral("✓ %1일").arg(static_cast<int>(d + 0.5)));
      setLabelTone(est, QStringLiteral("ok"));
      est->setProperty("estimate", QStringLiteral("ok"));
    }
    ret_grid_->addWidget(est, r++, 3);
  }
  ret_grid_->setColumnStretch(0, 14);
  ret_grid_->setColumnStretch(3, 10);
  // 합계 — "48대 · 하루 1.42 TB · 30일 42.6 TB / 보유 48 TB"
  QSet<int> all_days;
  for (const QString& id : order_) all_days.insert(days_.value(id));
  const QString days_text = all_days.size() == 1 ? QStringLiteral("%1일").arg(*all_days.begin()) : QStringLiteral("설정 일수");
  QString text = QStringLiteral("%1대 · 하루 %2 · %3 %4 / 보유 %5")
                     .arg(order_.size())
                     .arg(formatBytes(e.per_day), days_text, formatBytes(e.need), usable > 0 ? formatBytes(usable) : QStringLiteral("—"));
  if (e.shortfall) text = QStringLiteral("▲ ") + text + QStringLiteral(" · 용량 부족");
  ret_total_->setText(text);
  ret_total_->setProperty("shortfall", e.shortfall);
  setLabelTone(ret_total_, e.shortfall ? QStringLiteral("warn") : QStringLiteral("idle"));
}

void StoragePage::fillTargets() {
  clearLayout(tgt_rows_);
  tgt_retry_.clear();
  if (targets_.empty()) {
    tgt_state_->showEmpty(QStringLiteral("이벤트 저장 대상이 없습니다"), QStringLiteral("이벤트는 녹화본에 표시만 남습니다"));
    return;
  }
  tgt_state_->showReady();
  auto* host = tgt_rows_->parentWidget();
  for (const json& t : targets_) {
    const QString id = jstr(t, "id");
    const QString kind = jstr(t, "kind");
    const QString state = jstr(t, "state").isEmpty() ? QStringLiteral("ok") : jstr(t, "state");
    const bool ok = state == QLatin1String("ok");
    // inactive = 서버에 전송기가 없어 보내지 않는다(이 판 — 전송기 E3, PRD REST 표) — 실패가 아니다
    const bool inactive = state == QLatin1String("inactive");
    auto* box = new QFrame(host);
    box->setObjectName(QStringLiteral("S13-03-target-%1").arg(id));
    box->setProperty("box", ok || inactive ? QStringLiteral("plain") : QStringLiteral("warn"));
    box->setProperty("targetState", state);
    auto* col = new QVBoxLayout(box);
    col->setContentsMargins(m::kSpaceMd + m::kSpace2xs, m::kSpaceMd, m::kSpaceMd + m::kSpace2xs, m::kSpaceMd);
    col->setSpacing(m::kSpace2xs);
    auto* top = new QHBoxLayout;
    top->setSpacing(m::kSpaceSm);
    // 이름 · 경로 · 주소는 서버가 config 안에 둔다(없으면 대상 자체의 같은 키)
    const auto conf = [&](const char* key) { return jstr(t, key).isEmpty() ? jstr(field(t, "config"), key) : jstr(t, key); };
    auto* name = new QLabel(conf("name").isEmpty() ? id : conf("name"), box);
    name->setObjectName(QStringLiteral("S13-03-name-%1").arg(id));
    name->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
    top->addWidget(name);
    auto* where = monoLabel(conf(kind == QLatin1String("remote") ? "url" : "path"), QStringLiteral("S13-03-where-%1").arg(id), box);
    where->setProperty("muted", true);
    top->addWidget(where, 1);
    if (kind == QLatin1String("remote") && !ok && !inactive) {
      auto* retry = ui::kit::ghostButton(QStringLiteral("다시 시도"), box);
      retry->setObjectName(QStringLiteral("S13-03-retry-%1").arg(id));
      ui::kit::setButtonSmall(retry);
      connect(retry, &QPushButton::clicked, this, [this, id] { retryTarget(id); });
      tgt_retry_ << retry;
      top->addWidget(retry);
    }
    col->addLayout(top);
    QString text;
    QString tone = QStringLiteral("ok");
    if (ok) {
      text = QStringLiteral("✓ 정상");
      if (t.contains("cameras")) text += QStringLiteral(" · %1대").arg(jint(t, "cameras"));
      if (t.contains("today_clips")) text += QStringLiteral(" · 오늘 %1개 · %2").arg(jint(t, "today_clips")).arg(formatBytes(jnum(t, "today_bytes")));
    } else if (inactive) {
      text = QStringLiteral("전송 준비 중 · 서버에 전송기 없음");
      tone = QStringLiteral("idle");
    } else {
      tone = state == QLatin1String("retrying") ? QStringLiteral("warn") : QStringLiteral("bad");
      text = state == QLatin1String("retrying") ? QStringLiteral("▲ 재시도 중") : QStringLiteral("✕ 연결 안 됨");
      text += QStringLiteral(" · 대기 %1개 %2").arg(jint(t, "queued")).arg(formatBytes(jnum(t, "queued_bytes")));
    }
    auto* st = new QLabel(text, box);
    st->setObjectName(QStringLiteral("S13-03-state-%1").arg(id));
    st->setWordWrap(true);
    st->setFont(ui::uiFont(m::kTextSm));
    setLabelTone(st, tone);
    col->addWidget(st);
    QStringList more;
    if (!ok && jint(t, "last_ok_us") > 0) more << QStringLiteral("마지막 성공 %1").arg(ui::kit::formatTime(jint(t, "last_ok_us"), ui::kit::TimeFormat::Time));
    if (t.contains("buffer_max_bytes"))
      more << QStringLiteral("버퍼 %1 / %2").arg(formatBytes(jnum(t, "buffer_bytes")), formatBytes(jnum(t, "buffer_max_bytes")));
    if (!more.isEmpty()) {
      auto* detail = new QLabel(more.join(QStringLiteral(" · ")), box);
      detail->setObjectName(QStringLiteral("S13-03-detail-%1").arg(id));
      detail->setProperty("muted", true);
      detail->setFont(ui::uiFont(m::kTextSm));
      col->addWidget(detail);
    }
    tgt_rows_->addWidget(box);
    box->show();
  }
}

// ---------------------------------------------------------------- 상태

bool StoragePage::can(const QString& perm) const { return !deps_.session || deps_.session->hasGlobalPermission(perm); }

bool StoragePage::switching() const { return deps_.session && deps_.session->state() == net::SessionManager::State::Reconnecting; }

void StoragePage::refreshState() {
  const bool locked = switching();
  switch_band_->setVisible(locked);
  setProperty("switching", locked);

  // 고른 노드에 연결할 수 없으면 띠 + 본문 흐리게(마지막 값)
  const bool down = nodeDown();
  if (down) {
    qint64 last = 0;
    for (const Volume& v : volumes_)
      if (v.node == node_) last = std::max(last, v.state_us);
    node_band_text_->setText(QStringLiteral("○ %1 연결 안 됨").arg(node_));
    node_band_detail_->setText(last > 0 ? QStringLiteral("마지막 값 표시 · %1 기준").arg(ui::kit::formatTime(last)) : QStringLiteral("마지막 값 표시"));
  }
  node_band_->setVisible(down);
  setProperty("nodeDown", down);
  if (down && !body_->graphicsEffect()) {
    auto* fx = new QGraphicsOpacityEffect(body_);
    fx->setOpacity(0.6);
    body_->setGraphicsEffect(fx);
  } else if (!down && body_->graphicsEffect()) {
    body_->setGraphicsEffect(nullptr);
  }

  // 버튼: 권한 없음 → 비활성 + "권한: … 필요", 전환 중 → 비활성 + 잠김, 그 밖의 조건 → 비활성 + 이유
  auto gate = [locked](QWidget* w, bool perm_ok, const QString& perm, bool ok, const QString& why, const QString& tip = {}) {
    if (!w) return;
    w->setEnabled(perm_ok && !locked && ok);
    w->setToolTip(!perm_ok ? ui::kit::permissionTooltip(perm) : locked ? kLockedTip : !ok ? why : tip);
  };
  const bool st_ok = can(kStorageManage);
  gate(vol_add_, st_ok, kStorageManage, vol_state_->state() != ui::kit::ScreenState::State::ServerPending,
       QStringLiteral("서버 준비 중 · POST /api/v1/storage/volumes"));
  for (QToolButton* b : vol_remove_) {
    const QString id = b->property("volume").toString();
    const auto it = std::find_if(volumes_.cbegin(), volumes_.cend(), [&](const Volume& v) { return v.id == id; });
    const bool offline = it != volumes_.cend() && it->state == QLatin1String("offline");
    const bool last = isLastRecordVolume(volumes_, id);
    gate(b, st_ok, kStorageManage, !last && !offline && it != volumes_.cend(),
         offline ? QStringLiteral("노드에 연결할 수 없습니다 · 마지막 값") : QStringLiteral("마지막 녹화 볼륨은 제거할 수 없습니다"),
         it != volumes_.cend() ? QStringLiteral("%1 볼륨 제거").arg(it->path) : QString());
  }
  for (QPushButton* b : tgt_retry_) gate(b, st_ok, kStorageManage, true, {});

  const bool sys_ok = can(kSystemConfig);
  const QString cstate = jstr(crypto_, "state");
  gate(cm_run_, sys_ok, kSystemConfig, cstate == QLatin1String("APPROVED") || cstate == QLatin1String("ERROR"),
       QStringLiteral("모듈이 자가시험 중입니다"));
  const json keks = field(keys_, "kek");
  const bool have_kek = std::any_of(keks.begin(), keks.end(), [](const json& k) { return jstr(k, "state") == QLatin1String("active"); });
  gate(key_pass_, sys_ok, kSystemConfig, have_kek, QStringLiteral("활성 KEK 를 아직 모릅니다"),
       QStringLiteral("KEK 교체(다시 감싸기) — 두 노드 준비 확인 뒤 적용"));
  gate(key_backup_btn_, sys_ok, kSystemConfig, keys_.is_object(), QStringLiteral("키 상태를 아직 모릅니다"));
}

void StoragePage::setMessage(QLabel* label, const QString& text, bool bad) {
  label->setText(text);
  label->setVisible(!text.isEmpty());
  label->setProperty("bad", bad);
  setLabelTone(label, bad ? QStringLiteral("bad") : QStringLiteral("ok"));
}

// ---------------------------------------------------------------- 볼륨 동작

QDialog* StoragePage::askAddVolume() {
  if (!deps_.rest || !can(kStorageManage) || switching()) return nullptr;
  auto* dlg = new PanelDialog(QStringLiteral("볼륨 추가"), QStringLiteral("S13-01-add-dialog"), kDialogWidth, this);
  QVBoxLayout* col = dlg->body();
  auto* path = new QLineEdit(dlg);
  path->setObjectName(QStringLiteral("S13-01-add-path"));
  path->setPlaceholderText(QStringLiteral("D:\\nvr\\rec2"));
  col->addWidget(new ui::kit::FormRow(QStringLiteral("경로"), path, dlg, true));
  auto* role = new QComboBox(dlg);
  role->setObjectName(QStringLiteral("S13-01-add-role"));
  for (const char* r : {"record", "event", "spare"}) role->addItem(volumeRoleName(QString::fromLatin1(r)), QString::fromLatin1(r));
  col->addWidget(new ui::kit::FormRow(QStringLiteral("역할"), role, dlg));
  auto* cap = spin(50, 99, QStringLiteral("S13-01-add-max"), dlg);
  cap->setValue(95);
  col->addWidget(new ui::kit::FormRow(QStringLiteral("쓰기 상한(%)"), cap, dlg));
  auto* reserve = spin(1, 1000, QStringLiteral("S13-01-add-reserve"), dlg);
  reserve->setValue(20);
  col->addWidget(new ui::kit::FormRow(QStringLiteral("여유 하한(GB)"), reserve, dlg));
  auto* err = valueLabel(QStringLiteral("S13-01-add-error"), dlg);
  setLabelTone(err, QStringLiteral("bad"));
  err->hide();
  col->addWidget(err);
  auto* buttons = new QHBoxLayout;
  buttons->setSpacing(m::kSpaceMd);
  buttons->addWidget(new ui::HelpButton(QStringLiteral("볼륨 추가"), QStringLiteral("서버가 쓸 폴더 · 디스크를 녹화 · 이벤트 · 핫 스페어 볼륨으로 더합니다."),
                                        QStringLiteral("서버가 쓰기 시험을 하고 용량을 잽니다. 핫 스페어는 녹화 볼륨이 고장 나면 다음 세그먼트부터 "
                                                       "이어받습니다. 추가는 감사 로그에 남습니다."),
                                        dlg));
  buttons->addStretch(1);
  auto* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), dlg);
  cancel->setObjectName(QStringLiteral("S13-01-add-cancel"));
  connect(cancel, &QPushButton::clicked, dlg, &QDialog::reject);
  buttons->addWidget(cancel);
  auto* ok = ui::kit::primaryButton(QStringLiteral("추가"), dlg);
  ok->setObjectName(QStringLiteral("S13-01-add-ok"));
  ok->setEnabled(false);
  connect(path, &QLineEdit::textChanged, ok, [ok](const QString& t) { ok->setEnabled(!t.trimmed().isEmpty()); });
  buttons->addWidget(ok);
  col->addLayout(buttons);
  QPointer<StoragePage> self(this);
  QPointer<QDialog> guard(dlg);
  const QString node = node_;
  connect(ok, &QPushButton::clicked, dlg, [self, guard, path, role, cap, reserve, ok, err, node] {
    if (!self || !guard || self->switching()) return;
    ok->setEnabled(false);
    json body = {{"path", ss(path->text().trimmed())}, {"role", ss(role->currentData().toString())}, {"max_use_pct", cap->value()},
                 {"reserve_gb", reserve->value()}};
    if (!node.isEmpty()) body["node"] = ss(node);
    self->deps_.rest->post(kVolumes, body, [self, guard, ok, err](net::ApiResult r) {
      if (!self) return;
      if (!r.ok) {
        // 창을 닫지 않는다 — 입력을 고쳐 다시 누르게(저장 실패: 입력 유지 + 다시 시도)
        if (guard) err->setText(QStringLiteral("✕ 추가 실패 · %1").arg(failReason(r, kStorageManage))), err->show(), ok->setEnabled(true);
        return;
      }
      if (guard) guard->accept();
      self->setMessage(self->vol_msg_, QStringLiteral("✓ 볼륨 추가됨 · 감사 기록"), false);
      emit self->notice(QStringLiteral("볼륨 추가됨"));
      self->loadVolumes();
    });
  });
  dlg->open();
  return dlg;
}

QDialog* StoragePage::askRemoveVolume(const QString& id) {
  const auto it = std::find_if(volumes_.cbegin(), volumes_.cend(), [&](const Volume& v) { return v.id == id; });
  if (!deps_.rest || it == volumes_.cend() || !can(kStorageManage) || switching() || isLastRecordVolume(volumes_, id) ||
      it->state == QLatin1String("offline"))
    return nullptr;
  const Volume v = *it;
  auto* dlg = new PanelDialog(QStringLiteral("볼륨 제거 · %1").arg(v.path), QStringLiteral("S13-01-remove"), kDialogWidth, this);
  QVBoxLayout* col = dlg->body();
  // 영향 — 주의 칩
  auto* impact = chipLabel(QStringLiteral("S13-01-remove-impact"), dlg);
  QString what = QStringLiteral("%1 %2").arg(volumeRoleName(v.role), v.capacity_bytes > 0 ? formatBytes(v.used_bytes) : QStringLiteral("사용량 모름"));
  if (v.role == QLatin1String("spare")) what = QStringLiteral("녹화 없음 · 자동 전환 대상이 사라짐");
  setChip(impact, QStringLiteral("▲ %1").arg(what), Tone::Warn);
  col->addWidget(impact, 0, Qt::AlignLeft);
  // 제목의 경로는 고정 폭 글꼴(한글 글꼴은 \ 를 ₩ 로 그린다)
  dlg->titleLabel()->setTextFormat(Qt::RichText);
  dlg->titleLabel()->setText(QStringLiteral("볼륨 제거 · <span style=\"font-family:'IBM Plex Mono','Consolas',monospace\">%1</span>")
                                 .arg(v.path.toHtmlEscaped()));
  // 방식
  auto* modes = new QGroupBox(QStringLiteral("방식"), dlg);
  modes->setObjectName(QStringLiteral("S13-01-mode"));
  auto* mcol = new QVBoxLayout(modes);
  mcol->setSpacing(m::kSpaceSm);
  auto* drain = new QRadioButton(QStringLiteral("쓰기만 멈춤 · 기존 녹화는 읽기 전용"), modes);
  drain->setObjectName(QStringLiteral("S13-01-mode-drain"));
  drain->setChecked(true);
  auto* detach = new QRadioButton(QStringLiteral("목록에서 빼기 · 이 볼륨 녹화 재생 불가"), modes);
  detach->setObjectName(QStringLiteral("S13-01-mode-detach"));
  mcol->addWidget(drain);
  mcol->addWidget(detach);
  col->addWidget(modes);
  auto* reason = new QLineEdit(dlg);
  reason->setObjectName(QStringLiteral("S13-01-remove-reason"));
  reason->setPlaceholderText(QStringLiteral("예: 디스크 교체 · 작업 번호"));
  col->addWidget(new ui::kit::FormRow(QStringLiteral("사유"), reason, dlg, true));
  auto* confirm = new QLineEdit(dlg);
  confirm->setObjectName(QStringLiteral("S13-01-remove-path"));
  confirm->setPlaceholderText(v.path);
  confirm->setFont(monoFont(m::kTextBody));
  col->addWidget(new ui::kit::FormRow(QStringLiteral("경로를 입력해 확인"), confirm, dlg, true));
  auto* err = valueLabel(QStringLiteral("S13-01-remove-error"), dlg);
  setLabelTone(err, QStringLiteral("bad"));
  err->hide();
  col->addWidget(err);
  auto* buttons = new QHBoxLayout;
  buttons->setSpacing(m::kSpaceMd);
  buttons->addWidget(new ui::HelpButton(QStringLiteral("볼륨 제거"), QStringLiteral("새 녹화는 남은 녹화 볼륨으로 옮겨 갑니다. 마지막 녹화 볼륨은 제거할 수 없습니다."),
                                        QStringLiteral("목록에서 빼면 그 볼륨의 녹화는 다시 붙일 때까지 재생 · 내보내기가 안 되고, 재생 레인에 다른 곳에 "
                                                       "있음으로 표시됩니다. 열린 파일은 다음 세그먼트 경계에서 닫힙니다. 경로가 일치해야 버튼이 "
                                                       "활성화되며 사유 · 사용자는 감사 로그에 남습니다."),
                                        dlg));
  buttons->addStretch(1);
  auto* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), dlg);
  cancel->setObjectName(QStringLiteral("S13-01-remove-cancel"));
  cancel->setDefault(true);
  connect(cancel, &QPushButton::clicked, dlg, &QDialog::reject);
  buttons->addWidget(cancel);
  buttons->addSpacing(m::kSpaceMd);  // 위험 버튼은 다른 버튼과 16 이상 떼어 둔다
  auto* ok = ui::kit::dangerButton(QStringLiteral("제거"), dlg);
  ok->setObjectName(QStringLiteral("S13-01-remove-ok"));
  ok->setAutoDefault(false);
  buttons->addWidget(ok);
  col->addLayout(buttons);
  auto check = [ok, reason, confirm, path = v.path] {
    const bool ready = !reason->text().trimmed().isEmpty() && confirm->text() == path;
    ok->setEnabled(ready);
    ok->setToolTip(ready ? QString() : reason->text().trimmed().isEmpty() ? QStringLiteral("사유를 입력해야 제거할 수 있습니다")
                                                                          : QStringLiteral("경로가 같아야 제거할 수 있습니다"));
  };
  connect(reason, &QLineEdit::textChanged, dlg, check);
  connect(confirm, &QLineEdit::textChanged, dlg, check);
  check();
  QPointer<StoragePage> self(this);
  QPointer<PanelDialog> guard(dlg);
  // closeDlg(제거) — 서버가 받아야 닫는다. 실패면 창 · 사유 · 경로 · 방식을 그대로 두고 다시 누르게(저장 실패: 변경 유지 + 다시 시도)
  connect(ok, &QPushButton::clicked, dlg, [self, guard, id, detach, reason, ok, err, check] {
    if (!self || !guard || self->switching()) return;
    const bool out = detach->isChecked();
    const json body = {{"reason", ss(reason->text().trimmed())}};
    ok->setEnabled(false);
    err->hide();
    auto done = [self, guard, out, ok, err, check](net::ApiResult r) {
      if (!self) return;
      if (!r.ok) {
        const QString why = r.error.code == QLatin1String("no_target_volume") ? QStringLiteral("받을 녹화 볼륨이 없습니다") : failReason(r, kStorageManage);
        if (guard) {
          err->setText(QStringLiteral("✕ 제거 실패 · %1 · 아무것도 바꾸지 않았습니다").arg(why));
          err->show();
          check();
          guard->adjustSize();
        } else {
          self->setMessage(self->vol_msg_, QStringLiteral("✕ 제거 실패 · %1").arg(why), true);
        }
        return self->loadVolumes();
      }
      if (guard) guard->accept();
      self->setMessage(self->vol_msg_, out ? QStringLiteral("✓ 목록에서 뺐습니다 · 감사 기록") : QStringLiteral("✓ 쓰기 멈춤 · 열린 파일을 닫는 중 · 감사 기록"),
                       false);
      emit self->notice(out ? QStringLiteral("볼륨을 목록에서 뺐습니다") : QStringLiteral("볼륨 쓰기 멈춤"));
      self->loadVolumes();
    };
    if (out)
      self->deps_.rest->request("DELETE", kVolumes + QLatin1Char('/') + id, std::optional<json>(body), done);
    else
      self->deps_.rest->post(kVolumes + QLatin1Char('/') + id + QStringLiteral("/drain"), body, done);
  });
  dlg->open();
  return dlg;
}

void StoragePage::retryTarget(const QString& id) {
  if (!deps_.rest || !can(kStorageManage) || switching()) return;
  QPointer<StoragePage> self(this);
  deps_.rest->post(kTargets + QLatin1Char('/') + id + QStringLiteral("/retry"), json::object(), [self](net::ApiResult r) {
    if (!self) return;
    self->setMessage(self->tgt_msg_, r.ok ? QStringLiteral("✓ 다시 보내는 중") : QStringLiteral("✕ 다시 시도 실패 · %1").arg(failReason(r, kStorageManage)), !r.ok);
    self->loadTargets();
  });
}

// ---------------------------------------------------------------- 비밀번호 확인 창

QDialog* StoragePage::passwordDialog(const QString& name, const QString& title, const QString& body, bool need_reason, const QString& action,
                                     std::function<void(const QString&, const QString&)> done) {
  auto* dlg = new PanelDialog(title, name, kDialogWidth, this);
  QVBoxLayout* col = dlg->body();
  auto* text = new QLabel(body, dlg);
  text->setWordWrap(true);
  col->addWidget(text);
  QLineEdit* reason = nullptr;
  if (need_reason) {
    reason = new QLineEdit(dlg);
    reason->setObjectName(name + QStringLiteral("-reason"));
    col->addWidget(new ui::kit::FormRow(QStringLiteral("사유"), reason, dlg, true));
  }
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
  auto* ok = ui::kit::primaryButton(action, dlg);
  ok->setObjectName(name + QStringLiteral("-ok"));
  ok->setAutoDefault(false);
  auto check = [ok, password, reason] { ok->setEnabled(!password->text().isEmpty() && (!reason || !reason->text().trimmed().isEmpty())); };
  connect(password, &QLineEdit::textChanged, dlg, check);
  if (reason) connect(reason, &QLineEdit::textChanged, dlg, check);
  check();
  connect(ok, &QPushButton::clicked, dlg, &QDialog::accept);
  buttons->addWidget(ok);
  col->addLayout(buttons);
  connect(dlg, &QDialog::accepted, this, [password, reason, done = std::move(done)] {
    done(password->text(), reason ? reason->text().trimmed() : QString());
    password->clear();  // 창이 지워지기 전이라도 비밀번호를 남기지 않는다
  });
  dlg->open();
  return dlg;
}

}  // namespace nvr::client::screens::storage_cluster
