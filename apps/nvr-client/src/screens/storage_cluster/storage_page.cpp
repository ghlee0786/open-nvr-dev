#include "screens/storage_cluster/storage_page.h"

#include <algorithm>
#include <optional>
#include <utility>

#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QShortcut>
#include <QSpinBox>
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
const QString kStorageManage = QStringLiteral("storage.manage");
const QString kCameraManage = QStringLiteral("camera.manage");
const QString kSystemConfig = QStringLiteral("system.config");
const QString kLockedTip = QStringLiteral("서버 전환 중 · 변경 잠김");
constexpr int kColumnWidth = 440;  // 오른쪽 열(암호 모듈 · 키)
constexpr int kPathWidth = 180;
constexpr int kBarWidth = 140;
constexpr int kSpinWidth = 64;

QSpinBox* spin(int lo, int hi, const QString& name, QWidget* parent) {
  auto* s = new QSpinBox(parent);
  s->setObjectName(name);
  s->setRange(lo, hi);
  s->setFixedWidth(kSpinWidth);
  s->setAlignment(Qt::AlignRight);
  return s;
}

}  // namespace

// ---------------------------------------------------------------- 화면

StoragePage::StoragePage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S13"));
  ui::kit::setThemedStyle(this, camera_settings::settingsStyle() +
                                    QStringLiteral(" #S13-body { background: {{bg}}; }"
                                                   " QFrame[row=\"true\"] { border: none; border-bottom: 1px solid {{ln}}; }"
                                                   " QFrame[row=\"true\"][dim=\"true\"] QLabel { color: {{tx4}}; }"
                                                   " QProgressBar { background: {{rs}}; border: none; border-radius: %1px; }"
                                                   " QProgressBar::chunk { background: {{ac}}; border-radius: %1px; }"
                                                   " QProgressBar[tone=\"warn\"]::chunk { background: {{ev}}; }"
                                                   " QProgressBar[tone=\"bad\"]::chunk { background: {{rec}}; }"
                                                   " QLabel[head=\"true\"] { color: {{tx3}}; }")
                                        .arg(m::kRadiusXs));
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildToolbar());
  col->addWidget(buildBands());

  auto* scroll = new QScrollArea(this);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  auto* body = new QWidget;
  body->setObjectName(QStringLiteral("S13-body"));
  auto* split = new QHBoxLayout(body);
  split->setContentsMargins(m::kSpaceXl, m::kSpaceXl, m::kSpaceXl, m::kSpaceXl);
  split->setSpacing(m::kSpaceXl);
  auto* left = new QVBoxLayout;
  left->setSpacing(m::kSpaceXl);
  left->addWidget(buildVolumes(body));
  left->addWidget(buildPolicy(body));
  left->addWidget(buildTargets(body));
  left->addStretch(1);
  auto* right = new QVBoxLayout;
  right->setSpacing(m::kSpaceXl);
  auto* crypto = buildCrypto(body);
  auto* keys = buildKeys(body);
  crypto->setFixedWidth(kColumnWidth);
  keys->setFixedWidth(kColumnWidth);
  right->addWidget(crypto);
  right->addWidget(keys);
  right->addStretch(1);
  split->addLayout(left, 1);
  split->addLayout(right);
  scroll->setWidget(body);
  col->addWidget(scroll, 1);

  auto* save_key = new QShortcut(QKeySequence::Save, this);
  save_key->setContext(Qt::WidgetWithChildrenShortcut);
  connect(save_key, &QShortcut::activated, this, [this] { askSave(); });
  auto* undo_key = new QShortcut(QKeySequence::Undo, this);
  undo_key->setContext(Qt::WidgetWithChildrenShortcut);
  connect(undo_key, &QShortcut::activated, this, &StoragePage::revert);

  if (deps_.session) {
    connect(deps_.session, &net::SessionManager::stateChanged, this, [this] { refreshState(); });
    connect(deps_.session, &net::SessionManager::loggedIn, this, [this] { refreshState(); });
    // 전환이 끝나면 새 노드의 값으로 다시 읽는다(편집 중인 보존 정책은 남긴다 — 저장은 사용자가 다시 누른다)
    connect(deps_.session, &net::SessionManager::sessionRestored, this, [this] {
      if (loaded_) reload();
    });
  }
  refreshState();
}

QWidget* StoragePage::buildToolbar() {
  auto* bar = new ui::kit::Toolbar(this);
  bar->setObjectName(QStringLiteral("S13-head"));
  auto* title = new QLabel(QStringLiteral("저장소 · 키"), bar);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  bar->addWidget(title);
  bar->addWidget(new ui::HelpButton(
      QStringLiteral("S13 저장소 · 키"), QStringLiteral("볼륨 · 보존 예측 · 이벤트 저장 대상과 암호 모듈 · 키 상태를 봅니다."),
      QStringLiteral("볼륨 · 이벤트 저장 대상은 storage.manage, 카메라 보존 정책은 camera.manage, 암호 모듈 · 키는 system.config 권한이 "
                     "필요합니다. 권한이 없으면 버튼이 꺼지고 툴팁에 필요한 권한이 나옵니다. 서버에 아직 없는 기능은 그 구역만 '서버 준비 "
                     "중'으로 보입니다. 서버 전환 중에는 변경이 잠깁니다. 저장 Ctrl+S · 되돌리기 Ctrl+Z."),
      bar));
  notice_ = chipLabel(QStringLiteral("S13-notice"), bar);
  notice_->hide();
  bar->addWidget(notice_);
  bar->addStretch();
  status_ = chipLabel(QStringLiteral("S13-status"), bar);
  bar->addWidget(status_);
  revert_ = ui::kit::ghostButton(QStringLiteral("되돌리기"), bar);
  revert_->setObjectName(QStringLiteral("S13-revert"));
  revert_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("되돌리기"), QKeySequence::Undo));
  connect(revert_, &QPushButton::clicked, this, &StoragePage::revert);
  bar->addWidget(revert_);
  save_ = ui::kit::primaryButton(QStringLiteral("저장"), bar);
  save_->setObjectName(QStringLiteral("S13-save"));
  connect(save_, &QPushButton::clicked, this, [this] { askSave(); });
  bar->addWidget(save_);
  return bar;
}

QWidget* StoragePage::buildBands() {
  auto* w = new QWidget(this);
  auto* col = new QVBoxLayout(w);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);

  fail_band_ = new QFrame(w);
  fail_band_->setObjectName(QStringLiteral("S13-failed"));
  fail_band_->setProperty("strip", QStringLiteral("bad"));
  fail_band_->setAttribute(Qt::WA_StyledBackground);
  auto* row = new QHBoxLayout(fail_band_);
  row->setContentsMargins(m::kSpaceXl, m::kSpaceSm, m::kSpaceXl, m::kSpaceSm);
  row->setSpacing(m::kSpaceMd);
  auto* head = new QLabel(QStringLiteral("✕ 저장 실패"), fail_band_);
  head->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  health::setTone(head, Tone::Bad);
  row->addWidget(head);
  fail_text_ = new QLabel(fail_band_);
  fail_text_->setObjectName(QStringLiteral("S13-failed-text"));
  row->addWidget(fail_text_, 1);
  auto* retry = ui::kit::primaryButton(QStringLiteral("다시 저장"), fail_band_);
  retry->setObjectName(QStringLiteral("S13-failed-retry"));
  connect(retry, &QPushButton::clicked, this, [this] { askSave(); });
  row->addWidget(retry);
  auto* discard = ui::kit::ghostButton(QStringLiteral("버리기"), fail_band_);
  discard->setObjectName(QStringLiteral("S13-failed-discard"));
  connect(discard, &QPushButton::clicked, this, &StoragePage::revert);
  row->addWidget(discard);
  fail_band_->hide();
  col->addWidget(fail_band_);

  switch_band_ = new QFrame(w);
  switch_band_->setObjectName(QStringLiteral("S13-switching"));
  switch_band_->setProperty("strip", QStringLiteral("warn"));
  switch_band_->setAttribute(Qt::WA_StyledBackground);
  auto* srow = new QHBoxLayout(switch_band_);
  srow->setContentsMargins(m::kSpaceXl, m::kSpaceSm, m::kSpaceXl, m::kSpaceSm);
  auto* stext = new QLabel(QStringLiteral("↻ 서버 전환 중… · 변경 잠김 · 전환이 끝나면 다시 불러옵니다(편집 중인 정책은 남깁니다)"), switch_band_);
  health::setTone(stext, Tone::Warn);
  srow->addWidget(stext, 1);
  switch_band_->hide();
  col->addWidget(switch_band_);
  return w;
}

QWidget* StoragePage::buildVolumes(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S13-01"));
  auto* head = cardHead(card, QStringLiteral("볼륨"), nullptr, QStringLiteral("S13-01 볼륨"),
                        QStringLiteral("녹화 · 이벤트 · 핫 스페어 볼륨의 사용률과 상태입니다. 쓰기 상한은 볼륨마다 정합니다(기본 95%)."),
                        QStringLiteral("상한에 닿거나 여유가 reserve_gb 아래로 내려가면 오래된 녹화부터 지우고 파기 기록에 남깁니다. 볼륨이 고장 "
                                       "나면 핫 스페어로 자동 전환합니다. 제거는 '쓰기만 멈춤'(기존 녹화는 읽기 전용) 또는 '목록에서 빼기'(그 "
                                       "볼륨 녹화는 다시 붙일 때까지 재생 불가)이며 사유 · 경로 확인을 거쳐 감사 로그에 남습니다. 마지막 녹화 볼륨은 "
                                       "제거할 수 없습니다. 노드에 연결할 수 없으면 마지막 값을 흐리게 보이고 시각을 붙입니다."));
  vol_add_ = ui::kit::secondaryButton(QStringLiteral("볼륨 추가"), card);
  vol_add_->setObjectName(QStringLiteral("S13-01-add"));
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

QWidget* StoragePage::buildPolicy(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S13-02"));
  cardHead(card, QStringLiteral("보존 정책 · 예측"), nullptr, QStringLiteral("S13-02 보존 정책 · 예측"),
           QStringLiteral("카메라마다 보존 일수 · 이벤트 사전/사후 녹화 · 이벤트 저장 대상을 정하고, 평균 비트레이트로 그 일수를 채울 수 있는지 봅니다."),
           QStringLiteral("예상은 녹화 볼륨(쓰기 상한까지)을 모든 카메라가 나눠 쓴다고 보고 계산합니다. 부족하면 ▲ 로 표시하며, 해결은 보존 일수 · "
                          "비트레이트 조정이나 볼륨 추가입니다. 사전 녹화는 이벤트 앞, 사후 녹화는 이벤트 뒤에 붙는 시간입니다(PRD R6 "
                          "pre_event_s · post_event_s). 보존 기간을 줄이면 지난 녹화가 곧 지워지고 키가 파기되므로 사유와 확인을 거칩니다. "
                          "camera.manage 권한이 필요합니다."));
  auto* content = new QWidget;
  auto* box = new QVBoxLayout(content);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(m::kSpaceMd);
  pol_grid_host_ = new QWidget(content);
  pol_grid_ = new QGridLayout(pol_grid_host_);
  pol_grid_->setContentsMargins(0, 0, 0, 0);
  pol_grid_->setHorizontalSpacing(m::kSpaceLg);
  pol_grid_->setVerticalSpacing(m::kSpaceXs);
  box->addWidget(pol_grid_host_);
  pol_total_ = valueLabel(QStringLiteral("S13-02-total"), content);
  box->addWidget(pol_total_);
  pol_state_ = new ui::kit::ScreenState(content, card);
  pol_state_->setObjectName(QStringLiteral("S13-02-state"));
  connect(pol_state_, &ui::kit::ScreenState::retryRequested, this, &StoragePage::loadPolicy);
  card->box()->addWidget(pol_state_);
  return card;
}

QWidget* StoragePage::buildTargets(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S13-03"));
  cardHead(card, QStringLiteral("이벤트 저장 대상"), nullptr, QStringLiteral("S13-03 이벤트 저장 대상"),
           QStringLiteral("이벤트 클립을 보낼 로컬 · 원격 대상입니다. 카메라마다 대상을 고릅니다(보존 정책 표 · S10-08)."),
           QStringLiteral("원격 대상이 끊기면 클립을 로컬 디스크 버퍼에 쌓고 다시 시도합니다. 버퍼가 넘치면 경보를 냅니다. 대상이 하나도 없으면 "
                          "녹화본에 표시만 남습니다. 다시 시도는 storage.manage 권한이 필요합니다."));
  auto* content = new QWidget;
  auto* box = new QVBoxLayout(content);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(0);
  tgt_rows_ = new QVBoxLayout;
  tgt_rows_->setSpacing(0);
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
  loadVolumes();
  loadPolicy();
  loadTargets();
  loadCrypto();
  loadKeys();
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
      self->refreshEstimate();
      return self->refreshState();
    }
    self->volumes_ = volumesFromJson(r.body);
    self->volumes_known_ = true;
    self->fillVolumes();
    self->refreshEstimate();
    self->refreshState();
  });
}

void StoragePage::loadPolicy() {
  if (!deps_.rest) return;
  if (order_.isEmpty()) pol_state_->showLoading();
  const int gen = generation_;
  QPointer<StoragePage> self(this);
  deps_.rest->get(kCameras, [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    if (!ui::kit::applyProbe(self->pol_state_, ui::kit::classifyProbe(r), r, {QStringLiteral("GET /api/v1/cameras")}))
      return self->refreshState();
    self->cameras_ = r.body.is_array() ? r.body : json::array();
    const bool dirty = self->dirtyCount() > 0;
    self->order_.clear();
    self->names_.clear();
    QMap<QString, Policy> base;
    for (const json& c : self->cameras_) {
      const QString id = jstr(c, "id");
      if (id.isEmpty()) continue;
      self->order_ << id;
      self->names_[id] = jstr(c, "name").isEmpty() ? id : jstr(c, "name");
      const json rec = field(c, "recording");
      Policy p;
      p.retention_days = static_cast<int>(jint(rec, "retention_days", 30));
      p.pre_event_s = static_cast<int>(jint(rec, "pre_event_s", 5));
      p.post_event_s = static_cast<int>(jint(rec, "post_event_s", 10));
      p.event_storage = jstr(rec, "event_storage");
      base[id] = p;
      // 실측 전에는 녹화 프로파일의 설정 비트레이트로 계산한다
      if (!self->kbps_.contains(id))
        for (const json& mp : field(c, "media_profiles"))
          if (jstr(mp, "token") == jstr(c, "record_profile") && jnum(mp, "bitrate_kbps") > 0) self->kbps_[id] = jnum(mp, "bitrate_kbps");
    }
    self->base_ = base;
    // 전환 · 다시 불러오기 중에도 편집한 값은 남긴다(없어진 카메라만 뺀다)
    if (!dirty) {
      self->draft_ = base;
    } else {
      for (auto it = self->draft_.begin(); it != self->draft_.end();)
        it = base.contains(it.key()) ? std::next(it) : self->draft_.erase(it);
      for (const QString& id : self->order_)
        if (!self->draft_.contains(id)) self->draft_[id] = base[id];
    }
    if (self->order_.isEmpty()) {
      self->pol_state_->showEmpty(QStringLiteral("카메라가 없습니다"), QStringLiteral("카메라를 추가하면 보존 정책을 정할 수 있습니다"));
      return self->refreshState();
    }
    self->pol_state_->showReady();
    self->fillPolicy();
    self->refreshState();
    // 실측 평균 비트레이트(녹화 채널) — 받는 대로 예측을 고친다
    for (const QString& id : self->order_)
      self->deps_.rest->get(kCameras + QLatin1Char('/') + id + QStringLiteral("/diagnostics"), [self, gen, id](net::ApiResult d) {
        if (!self || gen != self->generation_ || !d.ok) return;
        const double kbps = jnum(field(field(field(d.body, "channels"), "record"), "stats"), "bitrate_kbps");
        if (kbps <= 0) return;
        self->kbps_[id] = kbps;
        self->refreshEstimate();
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
    // 서버는 배열 또는 {targets:[…]} 로 준다
    self->targets_ = r.body.is_array() ? r.body : field(r.body, "targets").is_array() ? field(r.body, "targets") : json::array();
    self->fillTargets();
    if (!self->order_.isEmpty()) self->fillPolicy();  // 대상 고르기 목록을 새로
    self->refreshState();
  });
}

// ---------------------------------------------------------------- 채우기

void StoragePage::fillVolumes() {
  clearLayout(vol_rows_);
  vol_remove_.clear();
  if (volumes_.isEmpty()) {
    vol_state_->showEmpty(QStringLiteral("볼륨이 없습니다"), QStringLiteral("녹화할 볼륨이 없으면 녹화가 시작되지 않습니다"), QStringLiteral("볼륨 추가"));
    return;
  }
  vol_state_->showReady();
  auto* host = vol_rows_->parentWidget();
  // 머리줄
  auto* hrow = new QFrame(host);
  hrow->setProperty("row", true);
  auto* hl = new QHBoxLayout(hrow);
  hl->setContentsMargins(0, m::kSpaceXs, 0, m::kSpaceXs);
  hl->setSpacing(m::kSpaceLg);
  const std::pair<QString, int> heads[] = {{QStringLiteral("경로"), kPathWidth}, {QStringLiteral("역할"), 64}, {QStringLiteral("사용"), kBarWidth + 140},
                                           {QStringLiteral("상태"), 0}};
  for (const auto& [text, width] : heads) {
    auto* l = new QLabel(text, hrow);
    l->setProperty("head", true);
    l->setFont(ui::uiFont(m::kTextSm));
    if (width) l->setFixedWidth(width);
    hl->addWidget(l, width ? 0 : 1);
  }
  hl->addSpacing(64);
  vol_rows_->addWidget(hrow);

  for (const Volume& v : volumes_) {
    auto* row = new QFrame(host);
    row->setObjectName(QStringLiteral("S13-01-vol-%1").arg(v.id));
    row->setProperty("row", true);
    row->setProperty("volumeState", v.state);
    const bool offline = v.state == QLatin1String("offline");
    row->setProperty("dim", offline);
    auto* rl = new QHBoxLayout(row);
    rl->setContentsMargins(0, m::kSpaceSm, 0, m::kSpaceSm);
    rl->setSpacing(m::kSpaceLg);
    auto* path = monoLabel(v.path, QStringLiteral("S13-01-path-%1").arg(v.id), row);
    path->setFixedWidth(kPathWidth);
    path->setToolTip(v.node.isEmpty() ? v.path : QStringLiteral("%1 · %2").arg(v.node, v.path));
    rl->addWidget(path);
    auto* role = new QLabel(volumeRoleName(v.role), row);
    role->setFixedWidth(64);
    rl->addWidget(role);
    auto* bar = new QProgressBar(row);
    bar->setObjectName(QStringLiteral("S13-01-bar-%1").arg(v.id));
    bar->setRange(0, 100);
    bar->setValue(static_cast<int>(usedPct(v)));
    bar->setTextVisible(false);
    bar->setFixedSize(kBarWidth, m::kSpaceMd);
    const double pct = usedPct(v);
    health::setTone(bar, pct >= v.max_use_pct ? Tone::Bad : pct >= v.max_use_pct - 10 ? Tone::Warn : Tone::Normal);
    rl->addWidget(bar);
    auto* used = new QLabel(v.capacity_bytes > 0 ? QStringLiteral("%1% · %2 / %3 · 상한 %4%")
                                                       .arg(pct, 0, 'f', 0)
                                                       .arg(formatBytes(v.used_bytes), formatBytes(v.capacity_bytes))
                                                       .arg(v.max_use_pct)
                                                 : QStringLiteral("용량 모름"),
                            row);
    used->setObjectName(QStringLiteral("S13-01-used-%1").arg(v.id));
    used->setFixedWidth(140);
    used->setFont(ui::uiFont(m::kTextSm));
    rl->addWidget(used);
    QString st = volumeStateText(v.state);
    if (offline && v.state_us > 0) st += QStringLiteral(" · 마지막 값 %1").arg(ui::kit::formatTime(v.state_us, ui::kit::TimeFormat::DateTime));
    auto* state = new QLabel(st, row);
    state->setObjectName(QStringLiteral("S13-01-state-%1").arg(v.id));
    health::setTone(state, v.state == QLatin1String("active")    ? Tone::Ok
                           : v.state == QLatin1String("draining") ? Tone::Warn
                           : v.state == QLatin1String("drained")  ? Tone::Muted
                                                                  : Tone::Bad);
    rl->addWidget(state, 1);
    auto* remove = ui::kit::ghostButton(QStringLiteral("제거"), row);
    remove->setObjectName(QStringLiteral("S13-01-remove-%1").arg(v.id));
    remove->setProperty("volume", v.id);
    connect(remove, &QPushButton::clicked, this, [this, id = v.id] { askRemoveVolume(id); });
    vol_remove_ << remove;
    rl->addWidget(remove);
    vol_rows_->addWidget(row);
  }
}

void StoragePage::fillPolicy() {
  filling_ = true;
  clearLayout(pol_grid_);
  days_.clear(), pre_.clear(), post_.clear(), target_.clear(), est_.clear(), avg_.clear();
  const QStringList heads = {QStringLiteral("카메라"), QStringLiteral("평균"), QStringLiteral("보존(일)"), QStringLiteral("사전(초)"),
                             QStringLiteral("사후(초)"), QStringLiteral("이벤트 저장"), QStringLiteral("예상")};
  for (int c = 0; c < heads.size(); ++c) {
    auto* l = new QLabel(heads[c], pol_grid_host_);
    l->setProperty("head", true);
    l->setFont(ui::uiFont(m::kTextSm));
    pol_grid_->addWidget(l, 0, c);
  }
  int r = 1;
  for (const QString& id : order_) {
    const Policy p = draft_.value(id);
    auto* name = new QLabel(names_.value(id), pol_grid_host_);
    name->setObjectName(QStringLiteral("S13-02-name-%1").arg(id));
    pol_grid_->addWidget(name, r, 0);
    auto* avg = new QLabel(pol_grid_host_);
    avg->setObjectName(QStringLiteral("S13-02-avg-%1").arg(id));
    avg->setFont(ui::uiFont(m::kTextSm));
    avg_[id] = avg;
    pol_grid_->addWidget(avg, r, 1);
    auto* days = spin(1, 3650, QStringLiteral("S13-02-days-%1").arg(id), pol_grid_host_);
    days->setValue(p.retention_days);
    connect(days, &QSpinBox::valueChanged, this, [this, id](int v) {
      if (filling_) return;
      draft_[id].retention_days = v;
      refreshEstimate();
      refreshState();
    });
    days_[id] = days;
    pol_grid_->addWidget(days, r, 2);
    auto* pre = spin(0, 60, QStringLiteral("S13-02-pre-%1").arg(id), pol_grid_host_);
    pre->setValue(p.pre_event_s);
    connect(pre, &QSpinBox::valueChanged, this, [this, id](int v) {
      if (!filling_) draft_[id].pre_event_s = v, refreshState();
    });
    pre_[id] = pre;
    pol_grid_->addWidget(pre, r, 3);
    auto* post = spin(0, 600, QStringLiteral("S13-02-post-%1").arg(id), pol_grid_host_);
    post->setValue(p.post_event_s);
    connect(post, &QSpinBox::valueChanged, this, [this, id](int v) {
      if (!filling_) draft_[id].post_event_s = v, refreshState();
    });
    post_[id] = post;
    pol_grid_->addWidget(post, r, 4);
    auto* target = new QComboBox(pol_grid_host_);
    target->setObjectName(QStringLiteral("S13-02-target-%1").arg(id));
    target->addItem(QStringLiteral("서버 기본"), QString());
    for (const json& t : targets_)
      if (!jstr(t, "id").isEmpty()) target->addItem(jstr(t, "name").isEmpty() ? jstr(t, "id") : jstr(t, "name"), jstr(t, "id"));
    target->addItem(QStringLiteral("저장 안 함 · 표시만"), QStringLiteral("none"));
    // 서버에 있는데 대상 목록에서 못 찾은 값도 그대로 보인다(대상 API 가 없을 때)
    if (target->findData(p.event_storage) < 0) target->addItem(p.event_storage, p.event_storage);
    target->setCurrentIndex(target->findData(p.event_storage));
    connect(target, &QComboBox::activated, this, [this, id, target] {
      if (!filling_) draft_[id].event_storage = target->currentData().toString(), refreshState();
    });
    target_[id] = target;
    pol_grid_->addWidget(target, r, 5);
    auto* est = new QLabel(pol_grid_host_);
    est->setObjectName(QStringLiteral("S13-02-est-%1").arg(id));
    est_[id] = est;
    pol_grid_->addWidget(est, r, 6);
    ++r;
  }
  pol_grid_->setColumnStretch(0, 1);
  filling_ = false;
  refreshEstimate();
}

void StoragePage::refreshEstimate() {
  QList<RetentionInput> in;
  for (const QString& id : order_) in << RetentionInput{id, kbps_.value(id), draft_.value(id).retention_days};
  const double usable = volumes_known_ ? usableRecordBytes(volumes_) : 0;
  const RetentionEstimate e = estimateRetention(in, usable);
  for (int i = 0; i < order_.size(); ++i) {
    const QString& id = order_[i];
    if (QLabel* avg = avg_.value(id)) avg->setText(kbps_.value(id) > 0 ? QStringLiteral("%1 Mbps").arg(kbps_.value(id) / 1000.0, 0, 'f', 1) : QStringLiteral("—"));
    QLabel* est = est_.value(id);
    if (!est) continue;
    const double d = e.est_days.value(i, -1);
    const int set = draft_.value(id).retention_days;
    if (d < 0 || usable <= 0) {
      est->setText(QStringLiteral("—"));
      est->setToolTip(d < 0 ? QStringLiteral("비트레이트를 아직 모릅니다") : QStringLiteral("녹화 볼륨 용량을 모릅니다"));
      health::setTone(est, Tone::Muted);
      est->setProperty("estimate", QStringLiteral("unknown"));
    } else if (d + 0.5 < set) {
      est->setText(QStringLiteral("▲ %1일").arg(static_cast<int>(d)));
      est->setToolTip(QStringLiteral("설정 %1일을 채우지 못합니다").arg(set));
      health::setTone(est, Tone::Warn);
      est->setProperty("estimate", QStringLiteral("short"));
    } else {
      est->setText(QStringLiteral("✓ %1일").arg(set));
      est->setToolTip({});
      health::setTone(est, Tone::Ok);
      est->setProperty("estimate", QStringLiteral("ok"));
    }
  }
  if (!pol_total_) return;
  QString text = QStringLiteral("%1대 · 하루 %2 · 필요 %3").arg(order_.size()).arg(formatBytes(e.per_day), formatBytes(e.need));
  text += usable > 0 ? QStringLiteral(" / 보유 %1").arg(formatBytes(usable)) : QStringLiteral(" / 보유 —");
  if (e.shortfall) text = QStringLiteral("▲ ") + text + QStringLiteral(" · 용량 부족");
  pol_total_->setText(text);
  pol_total_->setProperty("shortfall", e.shortfall);
  health::setTone(pol_total_, e.shortfall ? Tone::Warn : Tone::Muted);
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
    auto* row = new QFrame(host);
    row->setObjectName(QStringLiteral("S13-03-target-%1").arg(id));
    row->setProperty("row", true);
    row->setProperty("targetState", state);
    auto* rl = new QHBoxLayout(row);
    rl->setContentsMargins(0, m::kSpaceSm, 0, m::kSpaceSm);
    rl->setSpacing(m::kSpaceLg);
    auto* name = monoLabel(jstr(t, "name").isEmpty() ? id : jstr(t, "name"), QStringLiteral("S13-03-name-%1").arg(id), row);
    name->setFixedWidth(kPathWidth);
    rl->addWidget(name);
    auto* where = new QLabel(QStringLiteral("%1 · %2").arg(kind == QLatin1String("remote") ? QStringLiteral("원격") : QStringLiteral("로컬"),
                                                         jstr(t, kind == QLatin1String("remote") ? "url" : "path")),
                             row);
    where->setFixedWidth(160);
    rl->addWidget(where);
    QString text;
    Tone tone = Tone::Ok;
    if (state == QLatin1String("ok")) {
      text = QStringLiteral("✓ 정상");
      if (t.contains("cameras")) text += QStringLiteral(" · %1대").arg(jint(t, "cameras"));
      if (t.contains("today_clips"))
        text += QStringLiteral(" · 오늘 %1개 · %2").arg(jint(t, "today_clips")).arg(formatBytes(jnum(t, "today_bytes")));
    } else {
      tone = state == QLatin1String("retrying") ? Tone::Warn : Tone::Bad;
      text = state == QLatin1String("retrying") ? QStringLiteral("▲ 재시도 중") : QStringLiteral("✕ 연결 안 됨");
      text += QStringLiteral(" · 대기 %1개 %2").arg(jint(t, "queued")).arg(formatBytes(jnum(t, "queued_bytes")));
      if (jint(t, "last_ok_us") > 0)
        text += QStringLiteral(" · 마지막 성공 %1").arg(ui::kit::formatTime(jint(t, "last_ok_us"), ui::kit::TimeFormat::Time));
    }
    if (t.contains("buffer_max_bytes"))
      text += QStringLiteral(" · 버퍼 %1 / %2").arg(formatBytes(jnum(t, "buffer_bytes")), formatBytes(jnum(t, "buffer_max_bytes")));
    auto* st = new QLabel(text, row);
    st->setObjectName(QStringLiteral("S13-03-state-%1").arg(id));
    st->setWordWrap(true);
    health::setTone(st, tone);
    rl->addWidget(st, 1);
    if (kind == QLatin1String("remote") && state != QLatin1String("ok")) {
      auto* retry = ui::kit::secondaryButton(QStringLiteral("다시 시도"), row);
      retry->setObjectName(QStringLiteral("S13-03-retry-%1").arg(id));
      connect(retry, &QPushButton::clicked, this, [this, id] { retryTarget(id); });
      tgt_retry_ << retry;
      rl->addWidget(retry);
    }
    tgt_rows_->addWidget(row);
  }
}

// ---------------------------------------------------------------- 상태

bool StoragePage::can(const QString& perm) const { return !deps_.session || deps_.session->hasGlobalPermission(perm); }

bool StoragePage::switching() const { return deps_.session && deps_.session->state() == net::SessionManager::State::Reconnecting; }

int StoragePage::dirtyCount() const {
  int n = 0;
  for (auto it = draft_.cbegin(); it != draft_.cend(); ++it)
    if (base_.contains(it.key()) && !(base_.value(it.key()) == it.value())) ++n;
  return n;
}

void StoragePage::setPolicy(const QString& camera, const Policy& p) {
  if (!draft_.contains(camera) || saving_) return;
  draft_[camera] = p;
  filling_ = true;
  if (auto* s = days_.value(camera)) s->setValue(p.retention_days);
  if (auto* s = pre_.value(camera)) s->setValue(p.pre_event_s);
  if (auto* s = post_.value(camera)) s->setValue(p.post_event_s);
  if (auto* c = target_.value(camera)) c->setCurrentIndex(std::max(0, c->findData(p.event_storage)));
  filling_ = false;
  refreshEstimate();
  refreshState();
}

void StoragePage::revert() {
  if (saving_) return;
  draft_ = base_;
  fail_reason_.clear();
  save_failed_.clear();
  if (!order_.isEmpty()) fillPolicy();
  refreshState();
}

void StoragePage::refreshState() {
  const bool locked = switching();
  const int dirty = dirtyCount();
  const bool cam_ok = can(kCameraManage);
  QString state;
  if (!cam_ok) setChip(status_, QStringLiteral("보존 정책 읽기 전용 · camera.manage 필요"), Tone::Muted), state = QStringLiteral("readonly");
  else if (saving_) setChip(status_, QStringLiteral("저장 중…"), Tone::Normal), state = QStringLiteral("saving");
  else if (!fail_reason_.isEmpty()) setChip(status_, QStringLiteral("✕ 저장 실패"), Tone::Bad), state = QStringLiteral("failed");
  else if (dirty > 0 && locked) setChip(status_, QStringLiteral("● 저장 잠김 · 서버 전환 중"), Tone::Warn), state = QStringLiteral("locked");
  else if (dirty > 0) setChip(status_, QStringLiteral("● 저장 안 됨 · %1대").arg(dirty), Tone::Warn), state = QStringLiteral("dirty");
  else setChip(status_, QStringLiteral("✓ 저장됨"), Tone::Ok), state = QStringLiteral("saved");
  status_->setProperty("saveState", state);
  status_->setVisible(!order_.isEmpty());
  if (dirty > 0) notice_->hide();
  fail_band_->setVisible(!fail_reason_.isEmpty());
  fail_text_->setText(QStringLiteral("%1 · 변경 %2대 유지").arg(fail_reason_).arg(dirty));
  switch_band_->setVisible(locked);
  setProperty("switching", locked);

  // 버튼: 권한 없음 → 비활성 + "권한: … 필요", 전환 중 → 비활성 + 잠김, 그 밖의 조건 → 비활성 + 이유
  auto gate = [locked](QWidget* w, bool perm_ok, const QString& perm, bool ok, const QString& why, const QString& tip = {}) {
    if (!w) return;
    w->setEnabled(perm_ok && !locked && ok);
    w->setToolTip(!perm_ok ? ui::kit::permissionTooltip(perm) : locked ? kLockedTip : !ok ? why : tip);
  };
  gate(save_, cam_ok, kCameraManage, dirty > 0 && !saving_, QStringLiteral("바꾼 정책이 없습니다"),
       ui::kit::tooltipWithKey(QStringLiteral("저장"), QKeySequence::Save));
  revert_->setEnabled(dirty > 0 && !saving_);
  for (auto* w : days_) gate(w, cam_ok, kCameraManage, !saving_, {});
  for (auto* w : pre_) gate(w, cam_ok, kCameraManage, !saving_, {}, QStringLiteral("이벤트 앞에 붙이는 사전 녹화 시간"));
  for (auto* w : post_) gate(w, cam_ok, kCameraManage, !saving_, {}, QStringLiteral("이벤트 뒤에 붙이는 사후 녹화 시간"));
  for (auto* w : target_) gate(w, cam_ok, kCameraManage, !saving_, {});
  for (auto it = draft_.cbegin(); it != draft_.cend(); ++it) {
    const bool changed = base_.contains(it.key()) && !(base_.value(it.key()) == it.value());
    if (QLabel* name = findChild<QLabel*>(QStringLiteral("S13-02-name-%1").arg(it.key()))) {
      name->setProperty("changed", changed);
      ui::kit::repolish(name);
    }
  }

  const bool st_ok = can(kStorageManage);
  gate(vol_add_, st_ok, kStorageManage, vol_state_->state() != ui::kit::ScreenState::State::ServerPending,
       QStringLiteral("서버 준비 중 · POST /api/v1/storage/volumes"));
  for (QPushButton* b : vol_remove_) {
    const QString id = b->property("volume").toString();
    const auto it = std::find_if(volumes_.cbegin(), volumes_.cend(), [&](const Volume& v) { return v.id == id; });
    const bool last = isLastRecordVolume(volumes_, id);
    gate(b, st_ok, kStorageManage, !last && it != volumes_.cend(), QStringLiteral("마지막 녹화 볼륨은 제거할 수 없습니다"),
         QStringLiteral("볼륨 제거(쓰기 멈춤 · 목록에서 빼기)"));
  }
  for (QPushButton* b : tgt_retry_) gate(b, st_ok, kStorageManage, true, {});

  const bool sys_ok = can(kSystemConfig);
  const QString cstate = jstr(crypto_, "state");
  gate(cm_run_, sys_ok, kSystemConfig, cstate == QLatin1String("APPROVED") || cstate == QLatin1String("ERROR"),
       QStringLiteral("모듈이 자가시험 중입니다"));
  const json keks = field(keys_, "kek");
  const bool have_kek = std::any_of(keks.begin(), keks.end(), [](const json& k) { return jstr(k, "state") == QLatin1String("active"); });
  gate(key_rotate_, sys_ok, kSystemConfig, have_kek, QStringLiteral("활성 KEK 를 아직 모릅니다"),
       QStringLiteral("KEK 회전(재감싸기) — 위험 동작 · 사유 · 확인"));
  gate(key_backup_btn_, sys_ok, kSystemConfig, keys_.is_object(), QStringLiteral("키 상태를 아직 모릅니다"));
}

void StoragePage::setMessage(QLabel* label, const QString& text, bool bad) {
  label->setText(text);
  label->setVisible(!text.isEmpty());
  label->setProperty("bad", bad);
  health::setTone(label, bad ? Tone::Bad : Tone::Ok);
}

// ---------------------------------------------------------------- 볼륨 동작

QDialog* StoragePage::askAddVolume() {
  if (!deps_.rest || !can(kStorageManage) || switching()) return nullptr;
  auto* dlg = new QDialog(this);
  dlg->setObjectName(QStringLiteral("S13-01-add-dialog"));
  dlg->setWindowTitle(QStringLiteral("볼륨 추가"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  auto* col = new QVBoxLayout(dlg);
  col->setContentsMargins(m::kSpaceXl, m::kSpaceXl, m::kSpaceXl, m::kSpaceLg);
  col->setSpacing(m::kSpaceMd);
  auto* head = new QHBoxLayout;
  auto* title = new QLabel(QStringLiteral("볼륨 추가"), dlg);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  head->addWidget(title);
  head->addStretch(1);
  head->addWidget(new ui::HelpButton(QStringLiteral("볼륨 추가"), QStringLiteral("서버가 쓸 폴더 · 디스크를 녹화 · 이벤트 · 핫 스페어 볼륨으로 더합니다."),
                                     QStringLiteral("서버가 쓰기 시험을 하고 용량을 잽니다. 핫 스페어는 녹화 볼륨이 고장 나면 다음 세그먼트부터 이어받습니다. "
                                                    "추가는 감사 로그에 남습니다."),
                                     dlg));
  col->addLayout(head);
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
  health::setTone(err, Tone::Bad);
  err->hide();
  col->addWidget(err);
  auto* buttons = new QHBoxLayout;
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
  connect(ok, &QPushButton::clicked, dlg, [self, guard, path, role, cap, reserve, ok, err] {
    if (!self || !guard || self->switching()) return;
    ok->setEnabled(false);
    const json body = {{"path", ss(path->text().trimmed())},
                       {"role", ss(role->currentData().toString())},
                       {"max_use_pct", cap->value()},
                       {"reserve_gb", reserve->value()}};
    self->deps_.rest->post(kVolumes, body, [self, guard, ok, err](net::ApiResult r) {
      if (!self) return;
      if (!r.ok) {
        // 창을 닫지 않는다 — 입력을 고쳐 다시 누르게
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
  if (!deps_.rest || it == volumes_.cend() || !can(kStorageManage) || switching() || isLastRecordVolume(volumes_, id)) return nullptr;
  const Volume v = *it;
  auto* dlg = new ui::kit::DangerConfirm(
      QStringLiteral("볼륨 제거 · %1").arg(v.path),
      QStringLiteral("▲ %1 볼륨 · 사용 %2. 새 녹화는 남은 녹화 볼륨(없으면 핫 스페어)으로 옮겨 갑니다. 열린 파일은 다음 세그먼트 경계에서 닫힙니다. "
                     "사유와 사용자는 감사 로그에 남습니다.")
          .arg(volumeRoleName(v.role), v.capacity_bytes > 0 ? formatBytes(v.used_bytes) : QStringLiteral("모름")),
      v.path, QStringLiteral("제거"), this);
  dlg->setObjectName(QStringLiteral("S13-01-remove"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  // 방식 — DangerConfirm 의 영향 문장 바로 아래에 끼운다
  auto* modes = new QWidget(dlg);
  auto* mcol = new QVBoxLayout(modes);
  mcol->setContentsMargins(0, 0, 0, 0);
  mcol->setSpacing(m::kSpaceXs);
  mcol->addWidget(fieldLabel(QStringLiteral("방식"), modes));
  auto* drain = new QRadioButton(QStringLiteral("쓰기만 멈춤 · 기존 녹화는 읽기 전용으로 재생"), modes);
  drain->setObjectName(QStringLiteral("S13-01-mode-drain"));
  drain->setChecked(true);
  auto* detach = new QRadioButton(QStringLiteral("목록에서 빼기 · 이 볼륨 녹화는 다시 붙일 때까지 재생 · 내보내기 불가"), modes);
  detach->setObjectName(QStringLiteral("S13-01-mode-detach"));
  mcol->addWidget(drain);
  mcol->addWidget(detach);
  if (auto* box = qobject_cast<QVBoxLayout*>(dlg->layout())) box->insertWidget(2, modes);
  QPointer<StoragePage> self(this);
  connect(dlg, &QDialog::accepted, this, [self, dlg, id, detach] {
    if (!self || self->switching()) return;
    const bool out = detach->isChecked();
    const json body = {{"reason", ss(dlg->reason())}};
    auto done = [self, out](net::ApiResult r) {
      if (!self) return;
      if (!r.ok) {
        const QString why = r.error.code == QLatin1String("no_target_volume") ? QStringLiteral("받을 녹화 볼륨이 없습니다")
                                                                              : failReason(r, kStorageManage);
        self->setMessage(self->vol_msg_, QStringLiteral("✕ 제거 실패 · %1").arg(why), true);
      } else {
        self->setMessage(self->vol_msg_,
                         out ? QStringLiteral("✓ 목록에서 뺐습니다 · 감사 기록") : QStringLiteral("✓ 쓰기 멈춤 · 열린 파일을 닫는 중 · 감사 기록"), false);
        emit self->notice(out ? QStringLiteral("볼륨을 목록에서 뺐습니다") : QStringLiteral("볼륨 쓰기 멈춤"));
      }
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

// ---------------------------------------------------------------- 보존 정책 저장

QDialog* StoragePage::askSave() {
  if (!deps_.rest || saving_ || switching() || !can(kCameraManage) || dirtyCount() == 0) return nullptr;
  QStringList cut;
  for (const QString& id : order_)
    if (draft_.value(id).retention_days < base_.value(id).retention_days)
      cut << QStringLiteral("· %1 : %2일 → %3일").arg(names_.value(id)).arg(base_.value(id).retention_days).arg(draft_.value(id).retention_days);
  if (cut.isEmpty()) {
    save({});
    return nullptr;
  }
  // 보존 단축 = 지난 녹화 파기 — 다음 보존 작업(1분마다)에서 지우고 그날 DEK 를 지우면 되돌릴 수 없다
  auto* dlg = new ui::kit::DangerConfirm(
      QStringLiteral("보존 기간 단축 · %1대").arg(cut.size()),
      QStringLiteral("✕ 줄인 기간보다 오래된 녹화는 다음 보존 작업(1분 안)에서 지워지고 그 날짜의 키가 파기되어 되돌릴 수 없습니다. 증거 보존 "
                     "잠금 구간은 지우지 않습니다. 감사 로그에 남습니다.\n%1")
          .arg(cut.join(QLatin1Char('\n'))),
      QStringLiteral("보존 단축"), QStringLiteral("적용"), this);
  dlg->setObjectName(QStringLiteral("S13-02-danger"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  QPointer<StoragePage> self(this);
  connect(dlg, &QDialog::accepted, this, [self, dlg] {
    if (self) self->save(dlg->reason());
  });
  dlg->open();
  return dlg;
}

void StoragePage::save(const QString& reason) {
  if (!deps_.rest || saving_ || switching() || dirtyCount() == 0) return;
  saving_ = true;
  fail_reason_.clear();
  save_failed_.clear();
  QStringList changed;
  for (const QString& id : order_)
    if (!(draft_.value(id) == base_.value(id))) changed << id;
  save_left_ = changed.size();
  refreshState();
  QPointer<StoragePage> self(this);
  for (const QString& id : changed) {
    const Policy p = draft_.value(id);
    json body = {{"retention_days", p.retention_days}, {"pre_event_s", p.pre_event_s}, {"post_event_s", p.post_event_s}, {"event_storage", ss(p.event_storage)}};
    // 사유는 서버 감사 기록용(retention.change) — 지금 서버는 모르는 키를 무시한다
    if (!reason.isEmpty()) body["reason"] = ss(reason);
    deps_.rest->put(kCameras + QLatin1Char('/') + id + QStringLiteral("/recording"), body, [self, id, p](net::ApiResult r) {
      if (!self) return;
      if (r.ok) {
        // 저장된 카메라는 기준을 올린다 — 실패한 것만 "변경 유지"로 남는다
        self->base_[id] = p;
      } else {
        self->save_failed_ << id;
        self->fail_reason_ = failReason(r, kCameraManage);
      }
      if (--self->save_left_ == 0) self->finishSave();
    });
  }
}

void StoragePage::finishSave() {
  saving_ = false;
  if (fail_reason_.isEmpty()) {
    const QString text = QStringLiteral("보존 정책 적용됨 · 감사 기록");
    setChip(notice_, QStringLiteral("✓ %1").arg(text), Tone::Ok);
    notice_->show();
    emit notice(text);
  }
  refreshEstimate();
  refreshState();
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
  auto* dlg = new QDialog(this);
  dlg->setObjectName(name);
  dlg->setWindowTitle(title);
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  auto* col = new QVBoxLayout(dlg);
  col->setContentsMargins(m::kSpaceXl, m::kSpaceXl, m::kSpaceXl, m::kSpaceLg);
  col->setSpacing(m::kSpaceMd);
  auto* head = new QLabel(title, dlg);
  head->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  col->addWidget(head);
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
  connect(dlg, &QDialog::accepted, this, [dlg, password, reason, done = std::move(done)] {
    done(password->text(), reason ? reason->text().trimmed() : QString());
    password->clear();  // 창이 지워지기 전이라도 비밀번호를 남기지 않는다
    Q_UNUSED(dlg);
  });
  dlg->open();
  return dlg;
}

}  // namespace nvr::client::screens::storage_cluster
