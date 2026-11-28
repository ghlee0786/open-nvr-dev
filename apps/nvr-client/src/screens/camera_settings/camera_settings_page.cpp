#include "screens/camera_settings/camera_settings_page.h"

#include <algorithm>
#include <string_view>
#include <utility>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QEvent>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/camera_settings/schedule_grid.h"
#include "screens/camera_settings/settings_widgets.h"
#include "ui/help_button.h"
#include "ui/kit/buttons.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/require_permission.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/kit/toolbar.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::camera_settings {

namespace m = ui::metrics;
using nlohmann::json;
using ui::kit::Probe;

namespace {

const QString kCameras = QStringLiteral("/api/v1/cameras");
const QString kGroups = QStringLiteral("/api/v1/groups");
const QString kManage = QStringLiteral("camera.manage");

struct ModeDef {
  const char* id;
  const char* label;
};
const ModeDef kModes[] = {{"continuous", "연속"}, {"schedule", "스케줄"}, {"event", "이벤트만"}, {"off", "끄기"}};
const int kSegmentPresets[] = {1, 2, 4, 6, 10, 30, 60};

json field(const json& j, const char* key) { return j.is_object() && j.contains(key) ? j.at(key) : json(); }
QString jstr(const json& j, const char* key) {
  const json v = field(j, key);
  return v.is_string() ? qs(v.get<std::string>()) : QString();
}
int jint(const json& j, const char* key, int def) {
  const json v = field(j, key);
  return v.is_number() ? v.get<int>() : def;
}

QString sizeOf(const json* profile) {
  if (!profile || jint(*profile, "width", 0) <= 0) return QStringLiteral("—");
  return QStringLiteral("%1×%2").arg(jint(*profile, "width", 0)).arg(jint(*profile, "height", 0));
}

QString failReason(const net::ApiResult& r) {
  if (r.error.http_status == 0) return QStringLiteral("서버 응답 없음");
  if (r.error.http_status == 403) return QStringLiteral("권한 없음 · camera.manage 필요");
  return r.error.message.isEmpty() ? QStringLiteral("HTTP %1").arg(r.error.http_status) : r.error.message;
}

QFont monoFont(int px, QFont::Weight w = QFont::Normal) {
  QFont f = ui::uiFont(px, w);
  ui::setTabularNumbers(f);
  return f;
}

// 범례 · 붓 견본
class CellSwatch : public QWidget {
 public:
  CellSwatch(char kind, QWidget* parent) : QWidget(parent), kind_(kind) { setFixedSize(12, 10); }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    paintScheduleCell(p, QRectF(rect()), kind_);
  }

 private:
  char kind_;
};

// 카드 안 가는 선(와이어프레임 border-top: 1px ln)
QFrame* divider(QWidget* parent) {
  auto* line = new QFrame(parent);
  line->setObjectName(QStringLiteral("divider"));
  line->setFrameShape(QFrame::NoFrame);
  line->setAttribute(Qt::WA_StyledBackground);
  line->setFixedHeight(1);
  return line;
}

QFrame* strip(const QString& name, const char* tone, QWidget* parent) {
  auto* f = new QFrame(parent);
  f->setObjectName(name);
  f->setProperty("strip", QString::fromLatin1(tone));
  f->setAttribute(Qt::WA_StyledBackground);
  return f;
}

// 칸의 포커스 들어옴(true) · 나감(false)을 알린다
class FocusHook : public QObject {
 public:
  FocusHook(QWidget* w, std::function<void(bool)> fn) : QObject(w), fn_(std::move(fn)) { w->installEventFilter(this); }

 protected:
  bool eventFilter(QObject*, QEvent* e) override {
    if (e->type() == QEvent::FocusIn) fn_(true);
    else if (e->type() == QEvent::FocusOut) fn_(false);
    return false;
  }

 private:
  std::function<void(bool)> fn_;
};

QHBoxLayout* hbox(QWidget* parent = nullptr) {
  auto* row = new QHBoxLayout(parent);
  row->setSpacing(m::kSpaceMd);
  if (parent) row->setContentsMargins(0, 0, 0, 0);
  return row;
}

}  // namespace

CameraSettingsPage::CameraSettingsPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S10"));
  ui::kit::setThemedStyle(this, settingsStyle());
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildToolbar());
  col->addWidget(buildFailBand());
  auto* split = new QHBoxLayout;
  split->setSpacing(0);
  split->addWidget(buildNav());
  state_ = new ui::kit::ScreenState(buildDetail(), this);
  state_->setObjectName(QStringLiteral("S10-state"));
  connect(state_, &ui::kit::ScreenState::retryRequested, this, [this] {
    camera_.isEmpty() ? refreshCameras() : loadCamera(camera_);
  });
  connect(state_, &ui::kit::ScreenState::actionRequested, this, [this] { emit intentRequested(QStringLiteral("camera.add"), {}); });
  split->addWidget(state_, 1);
  col->addLayout(split, 1);

  auto* save_key = new QShortcut(QKeySequence::Save, this);
  save_key->setContext(Qt::WidgetWithChildrenShortcut);
  connect(save_key, &QShortcut::activated, this, &CameraSettingsPage::save);
  auto* undo_key = new QShortcut(QKeySequence::Undo, this);
  undo_key->setContext(Qt::WidgetWithChildrenShortcut);
  connect(undo_key, &QShortcut::activated, this, &CameraSettingsPage::revert);
  if (deps_.session) {
    switching_ = deps_.session->state() == net::SessionManager::State::Reconnecting;
    connect(deps_.session, &net::SessionManager::stateChanged, this,
            [this](net::SessionManager::State s) { setServerSwitching(s == net::SessionManager::State::Reconnecting); });
    // 대기 노드 이름(이중 녹화 라벨)은 로그인 · 장애 조치 뒤 클러스터 노드에서
    connect(deps_.session, &net::SessionManager::loggedIn, this, [this] { refreshUsage(); });
    connect(deps_.session, &net::SessionManager::sessionRestored, this, [this] { refreshUsage(); });
  }
  // REC 글의 "n초 전" 을 1초마다 다시 쓰고, 보이는 동안 5초마다 진단을 다시 받는다
  auto* rec_timer = new QTimer(this);
  rec_timer->setInterval(1000);
  connect(rec_timer, &QTimer::timeout, this, [this] {
    refreshRec();
    if (++rec_ticks_ % 5 == 0 && isVisible() && base_.contains("id") && deps_.rest) loadStats();
  });
  rec_timer->start();
  refreshState();
}

void CameraSettingsPage::setServerSwitching(bool on) {
  if (switching_ == on) return refreshState();
  switching_ = on;
  refreshState();
  refreshMode();
  // 전환이 끝났다 — 전환 중에 누른 저장을 다시 보낸다(스토리보드 공통 규칙 "전환 뒤 다시 보냄")
  if (!on && resend_pending_) {
    resend_pending_ = false;
    save();
  }
}

// ---------------------------------------------------------------- 구성

QWidget* CameraSettingsPage::buildToolbar() {
  auto* bar = new ui::kit::Toolbar(this);
  bar->setObjectName(QStringLiteral("S10-01"));
  // 경로: 설정 › 카메라 › <지역 경로> › [카메라 ▾] — 카메라는 이 칸에서 고른다(바꾼 것이 있으면 잠김)
  path_name_ = new QLabel(QStringLiteral("설정 › 카메라 ›"), bar);
  path_name_->setObjectName(QStringLiteral("S10-path"));
  path_name_->setProperty("muted", true);
  path_name_->setFont(ui::uiFont(m::kTextBody));
  bar->addWidget(path_name_);
  camera_box_ = new QComboBox(bar);
  camera_box_->setObjectName(QStringLiteral("S10-camera"));
  camera_box_->setAccessibleName(QStringLiteral("카메라"));
  camera_box_->setToolTip(QStringLiteral("카메라 바꾸기"));
  camera_box_->setProperty("flat", true);  // 와이어프레임은 굵은 글자 — 누르면 카메라 목록
  camera_box_->setCursor(Qt::PointingHandCursor);
  camera_box_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  // 카메라 목록은 페이지가 보인 뒤에 온다 — 기본(처음 보일 때 한 번)이면 빈 목록 폭에 머물러 이름이 잘린다
  camera_box_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
  bar->addWidget(camera_box_);
  connect(camera_box_, &QComboBox::activated, this, [this] { setCamera(camera_box_->currentData().toString()); });
  bar->addWidget(new ui::HelpButton(
      QStringLiteral("S10 카메라 설정"),
      QStringLiteral("바꾼 값은 저장을 눌러야 서버에 반영됩니다. 바뀐 카드에는 변경됨 표시가 붙습니다."),
      QStringLiteral("저장 Ctrl+S · 되돌리기 Ctrl+Z. 바꾼 것이 있는 동안에는 다른 카메라를 고를 수 없습니다(저장하거나 되돌린 뒤 "
                     "고름). 저장에 실패하면 변경은 화면에 남고 다시 시도할 수 있습니다. 불러오는 중에는 회색 자리표시로 보이고, "
                     "서버 전환 중에는 칸이 잠기고, 그동안 누른 저장은 전환이 끝나면 다시 보냅니다. camera.manage 권한이 없으면 "
                     "모든 칸이 읽기 전용입니다. "
                     "저장은 PUT /api/v1/cameras/{id} 한 번으로 반영돼 일부만 바뀌는 일이 없습니다."),
      bar));
  bar->addStretch();
  status_ = chipLabel(QStringLiteral("S10-status"), bar);
  bar->addWidget(status_);
  revert_ = ui::kit::ghostButton(QStringLiteral("되돌리기"), bar);
  revert_->setObjectName(QStringLiteral("S10-revert"));
  revert_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("되돌리기"), QKeySequence::Undo));
  connect(revert_, &QPushButton::clicked, this, &CameraSettingsPage::revert);
  bar->addWidget(revert_);
  save_ = ui::kit::primaryButton(QStringLiteral("저장"), bar);
  save_->setObjectName(QStringLiteral("S10-save"));
  connect(save_, &QPushButton::clicked, this, &CameraSettingsPage::save);
  bar->addWidget(save_);
  return bar;
}

QWidget* CameraSettingsPage::buildFailBand() {
  fail_band_ = strip(QStringLiteral("S10-failed"), "bad", this);
  fail_band_->setAccessibleName(QStringLiteral("저장 실패"));
  auto* row = new QHBoxLayout(fail_band_);
  row->setContentsMargins(m::kSpaceLg + 2, m::kSpaceMd, m::kSpaceLg + 2, m::kSpaceMd);
  row->setSpacing(m::kSpaceMd + 2);
  auto* head = new QLabel(QStringLiteral("✕ 저장 실패"), fail_band_);
  head->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  health::setTone(head, Tone::Bad);
  row->addWidget(head);
  fail_text_ = new QLabel(fail_band_);
  fail_text_->setObjectName(QStringLiteral("S10-failed-text"));
  row->addWidget(fail_text_);
  row->addWidget(new ui::HelpButton(
      QStringLiteral("저장 실패"), QStringLiteral("변경을 반영하지 못했습니다. 화면의 값은 그대로 남아 있습니다."),
      QStringLiteral("한 요청으로 보내므로 일부만 반영되는 일은 없습니다. 서버 전환 중이면 전환이 끝난 뒤 다시 시도하세요. "
                     "같은 그룹에 적용하다 실패한 카메라는 '적용 예정' 으로 남아 다시 시도할 때 보냅니다."),
      fail_band_));
  row->addStretch(1);
  auto* retry = ui::kit::primaryButton(QStringLiteral("다시 시도"), fail_band_);
  retry->setObjectName(QStringLiteral("S10-retry"));
  connect(retry, &QPushButton::clicked, this, &CameraSettingsPage::save);
  row->addWidget(retry);
  auto* discard = ui::kit::ghostButton(QStringLiteral("버리기"), fail_band_);
  discard->setObjectName(QStringLiteral("S10-discard"));
  connect(discard, &QPushButton::clicked, this, &CameraSettingsPage::revert);
  row->addWidget(discard);
  fail_band_->hide();
  return fail_band_;
}

QWidget* CameraSettingsPage::buildNav() {
  nav_ = new CameraNav(QStringLiteral("S10"), this);
  nav_->setPending(QStringLiteral("video"), QStringLiteral("서버 준비 중 — 영상(Imaging: 밝기 · WDR · 주야간) 설정 엔드포인트가 없습니다"));
  nav_->setCurrent(section_);
  nav_->refreshLinks(deps_.can_open);
  connect(nav_, &CameraNav::picked, this, &CameraSettingsPage::pickNav);
  return nav_;
}

// 설정 메뉴 — 이 페이지 안 묶음은 바꿔 보이고, 그 밖은 해당 화면을 연다(PTZ · 마스킹은 이 카메라로).
// 등록되지 않은 화면의 항목은 비활성(refreshLinks)이라 여기까지 오지 않는다.
void CameraSettingsPage::pickNav(const QString& id) {
  if (id == QLatin1String("stream") || id == QLatin1String("sec") || id == QLatin1String("general")) return setSection(id);
  nav_->setCurrent(section_);
  if (id == QLatin1String("privacy")) return emit privacyRequested(camera_);
  const auto [intent, args] = CameraNav::link(id, camera_);
  if (intent.isEmpty() || (deps_.can_open && !deps_.can_open(intent, args))) return;
  emit intentRequested(intent, args);
}

void CameraSettingsPage::setSection(const QString& id) {
  if (id != QLatin1String("stream") && id != QLatin1String("sec") && id != QLatin1String("general")) return;
  section_ = id;
  nav_->setCurrent(id);
  stream_box_->setVisible(id == QLatin1String("stream"));
  security_card_->setVisible(id == QLatin1String("sec"));
  general_card_->setVisible(id == QLatin1String("general"));
}

QWidget* CameraSettingsPage::buildDetail() {
  auto* scroll = new QScrollArea;
  scroll->setObjectName(QStringLiteral("S10-scroll"));
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  body_ = new QWidget(scroll);
  body_->setObjectName(QStringLiteral("S10-body"));
  auto* col = new QVBoxLayout(body_);
  col->setContentsMargins(m::kSpaceXl, m::kSpaceLg + 2, m::kSpaceXl, m::kSpaceLg + 2);
  col->setSpacing(m::kSpaceLg + 2);
  col->addWidget(buildHead(body_));
  // 스트림 · 녹화 묶음
  stream_box_ = new QWidget(body_);
  stream_box_->setObjectName(QStringLiteral("S10-stream"));
  auto* stream = new QVBoxLayout(stream_box_);
  stream->setContentsMargins(0, 0, 0, 0);
  stream->setSpacing(m::kSpaceLg + 2);
  auto* row1 = hbox();
  row1->setSpacing(m::kSpaceLg + 2);
  row1->addWidget(buildChannels(stream_box_), 1);
  row1->addWidget(buildSegment(stream_box_), 1);
  stream->addLayout(row1);
  stream->addWidget(buildMode(stream_box_));
  auto* row2 = hbox();
  row2->setSpacing(m::kSpaceLg + 2);
  row2->addWidget(buildBuffer(stream_box_), 1);
  row2->addWidget(buildCipher(stream_box_), 1);
  row2->addWidget(buildEvents(stream_box_), 1);
  stream->addLayout(row2);
  col->addWidget(stream_box_);
  // 보안 · 계정 · 일반 · 장치 묶음(카드 너비 560 까지)
  security_card_ = buildSecurity(body_);
  security_card_->setMaximumWidth(560);
  security_card_->setMinimumWidth(480);
  col->addWidget(security_card_, 0, Qt::AlignLeft);
  general_card_ = buildGeneral(body_);
  general_card_->setMaximumWidth(560);
  general_card_->setMinimumWidth(480);
  col->addWidget(general_card_, 0, Qt::AlignLeft);
  security_card_->hide();
  general_card_->hide();
  col->addStretch(1);
  scroll->setWidget(body_);
  return scroll;
}

QWidget* CameraSettingsPage::buildHead(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S10-head"));
  card->box()->setContentsMargins(m::kSpaceLg + 2, m::kSpaceMd + 2, m::kSpaceLg + 2, m::kSpaceMd + 2);
  auto* row = hbox();
  row->setSpacing(m::kSpaceXl);
  head_name_ = new QLabel(card);
  head_name_->setObjectName(QStringLiteral("S10-head-name"));
  head_name_->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  row->addWidget(head_name_);
  head_meta_ = health::mutedLabel(QString(), card);
  head_meta_->setObjectName(QStringLiteral("S10-head-meta"));
  head_meta_->setFont(monoFont(m::kTextSm));
  row->addWidget(head_meta_);
  head_rec_ = new QLabel(card);
  head_rec_->setObjectName(QStringLiteral("S10-head-rec"));
  head_rec_->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  row->addWidget(head_rec_);
  row->addStretch(1);
  // 스트림 진단 · PTZ · 마스킹은 왼쪽 설정 메뉴(진단 · PTZ · 마스킹)로 간다
  auto* replace = ui::kit::secondaryButton(QStringLiteral("장치 교체"), card);
  replace->setObjectName(QStringLiteral("S10-10"));
  replace->setIcon(glyphIcon(Glyph::Swap, ui::ThemeManager::instance().color(u"tx")));
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, replace,
          [replace] { replace->setIcon(glyphIcon(Glyph::Swap, ui::ThemeManager::instance().color(u"tx"))); });
  connect(replace, &QPushButton::clicked, this, [this] { askReplace(); });
  editors_ << replace;
  row->addWidget(replace);
  card->box()->addLayout(row);
  return card;
}

QWidget* CameraSettingsPage::buildChannels(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S10-02"));
  channels_changed_ = changedLabel(QStringLiteral("S10-02-changed"), card);
  cardHead(card, QStringLiteral("채널"), channels_changed_, QStringLiteral("채널"),
           QStringLiteral("녹화 채널은 메인 스트림을 항상 받아 저장하고, 라이브 채널은 보는 사람이 있을 때만 서브 스트림을 엽니다."),
           QStringLiteral("사다리: 작은 타일은 라이브 채널, 1분할 · 전체 화면처럼 큰 타일은 녹화 채널 화질로 바꿉니다(서버가 나눠 "
                          "보내므로 카메라 세션은 늘지 않음). 전송은 TCP 가 기본이고 UDP 는 같은 망에서만 권장합니다. 프로파일 "
                          "목록은 기능 조사 결과입니다."));
  auto profileBox = [&](const QString& label, const QString& name, QComboBox** out) {
    card->box()->addWidget(fieldLabel(label, card));
    auto* c = new QComboBox(card);
    c->setObjectName(name);
    c->setAccessibleName(label);
    card->box()->addWidget(c);
    editors_ << c;
    *out = c;
  };
  profileBox(QStringLiteral("녹화 채널 · 항상"), QStringLiteral("S10-02-record"), &record_profile_);
  profileBox(QStringLiteral("라이브 채널 · 시청 시"), QStringLiteral("S10-02-live"), &live_profile_);
  auto pick = [this](QComboBox* c, const char* key) {
    connect(c, &QComboBox::currentIndexChanged, this, [this, c, key] {
      if (!filling_ && c->currentData().isValid()) setDraft(QString::fromLatin1(key), ss(c->currentData().toString()));
    });
  };
  pick(record_profile_, "record_profile");
  pick(live_profile_, "live_profile");

  // 사다리 미리보기
  auto* ladder = new QFrame(card);
  ladder->setObjectName(QStringLiteral("S10-03"));
  ladder->setProperty("card", true);
  auto* lc = new QGridLayout(ladder);
  lc->setContentsMargins(m::kSpaceMd + 2, m::kSpaceSm, m::kSpaceMd + 2, m::kSpaceSm);
  lc->setHorizontalSpacing(m::kSpaceMd);
  lc->addWidget(health::mutedLabel(QStringLiteral("작은 타일"), ladder), 0, 0);
  ladder_small_ = new QLabel(ladder);
  ladder_small_->setObjectName(QStringLiteral("S10-03-small"));
  lc->addWidget(ladder_small_, 0, 1);
  lc->addWidget(health::mutedLabel(QStringLiteral("1분할 · 전체 화면"), ladder), 1, 0);
  ladder_big_ = new QLabel(ladder);
  ladder_big_->setObjectName(QStringLiteral("S10-03-big"));
  lc->addWidget(ladder_big_, 1, 1);
  ladder_ = new SwitchButton(QStringLiteral("S10-03-ladder"), QStringLiteral("큰 타일 녹화 채널 전환"), ladder);
  lc->addWidget(ladder_, 1, 2);
  lc->setColumnStretch(1, 1);
  lc->setColumnMinimumWidth(0, 108);
  card->box()->addWidget(ladder);
  connect(ladder_, &QAbstractButton::toggled, this, [this](bool on) {
    if (!filling_) setDraft(QStringLiteral("ladder_large_record"), on);
  });

  auto* row = hbox();
  row->addWidget(fieldLabel(QStringLiteral("빠른 시작"), card));
  fast_ = new SwitchButton(QStringLiteral("S10-03-fast"), QStringLiteral("빠른 시작"), card);
  row->addWidget(fast_);
  connect(fast_, &QAbstractButton::toggled, this, [this](bool on) {
    if (!filling_) setDraft(QStringLiteral("fast_start"), on);
  });
  row->addStretch(1);
  row->addWidget(fieldLabel(QStringLiteral("전송"), card));
  transport_ = new QButtonGroup(card);
  transport_->addButton(health::segButton(QStringLiteral("TCP"), QStringLiteral("S10-03-tcp"), card), 0);
  transport_->addButton(health::segButton(QStringLiteral("UDP"), QStringLiteral("S10-03-udp"), card), 1);
  // 멀티캐스트(와이어프레임 t.pick('mc')) — rtsp_transport "multicast" 로 보낸다(PRD 는 2단계 이후 선택 가능 · 계약 요청).
  // 서버가 아직 모르면 저장이 400 으로 실패하고 실패 띠에 원인이 남는다.
  multicast_ = health::segButton(QStringLiteral("멀티캐스트"), QStringLiteral("S10-03-multicast"), card);
  multicast_->setToolTip(QStringLiteral("멀티캐스트 — 카메라 · 망(IGMP)이 지원할 때, 관제실 LAN 의 여러 수신자"));
  transport_->addButton(multicast_, 2);
  for (QAbstractButton* b : transport_->buttons()) editors_ << b;
  row->addWidget(segFrame(transport_, card, QStringLiteral("전송 방식")));
  card->box()->addLayout(row);
  connect(transport_, &QButtonGroup::idClicked, this, [this](int id) {
    setDraft(QStringLiteral("rtsp_transport"), id == 2 ? "multicast" : id == 1 ? "udp" : "tcp");
  });
  card->box()->addStretch(1);
  return card;
}

QWidget* CameraSettingsPage::buildSegment(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S10-05"));
  segment_changed_ = changedLabel(QStringLiteral("S10-05-changed"), card);
  cardHead(card, QStringLiteral("세그먼트 길이"), segment_changed_, QStringLiteral("세그먼트 길이"),
           QStringLiteral("녹화를 이 길이의 파일 단위로 닫습니다. 다음 세그먼트부터 적용됩니다."),
           QStringLiteral("세그먼트는 목표 길이를 넘긴 다음 I-frame 에서 닫히므로 GOP 만큼 길어질 수 있습니다. 짧을수록 탐색이 "
                          "빠르고 전원 차단 때 잃는 양이 줄지만 파일 · 인덱스가 늘어납니다. 기본 4초 · 범위 1~60초. 그룹 일괄 "
                          "적용은 대상 목록을 확인한 뒤 저장할 때 반영됩니다."));
  auto* row = hbox();
  auto step = [this](int delta) {
    const int v = jint(field(draft_, "recording"), "segment_seconds", kSegmentDefault) + delta;
    setRecording("segment_seconds", std::clamp(v, kSegmentMin, kSegmentMax));
  };
  auto* down = ui::kit::secondaryButton(QStringLiteral("−"), card);
  down->setObjectName(QStringLiteral("S10-05-down"));
  down->setAccessibleName(QStringLiteral("1초 줄이기"));
  down->setToolTip(QStringLiteral("1초 줄이기"));
  down->setFixedWidth(m::kControl + 2);
  connect(down, &QPushButton::clicked, this, [step] { step(-1); });
  segment_value_ = new QLabel(card);
  segment_value_->setObjectName(QStringLiteral("S10-05-value"));
  segment_value_->setFont(monoFont(m::kTextXl, QFont::Medium));
  segment_value_->setMinimumWidth(64);
  segment_value_->setAlignment(Qt::AlignCenter);
  auto* up = ui::kit::secondaryButton(QStringLiteral("+"), card);
  up->setObjectName(QStringLiteral("S10-05-up"));
  up->setAccessibleName(QStringLiteral("1초 늘리기"));
  up->setToolTip(QStringLiteral("1초 늘리기"));
  up->setFixedWidth(m::kControl + 2);
  connect(up, &QPushButton::clicked, this, [step] { step(1); });
  editors_ << down << up;
  row->addWidget(down);
  row->addWidget(segment_value_);
  row->addWidget(up);
  row->addStretch(1);
  // 실제 · 하루 · 인덱스 — 와이어프레임처럼 −/값/+ 오른쪽의 촘촘한 3줄 격자(gap 2px 10px · 12px), 크기는 내용만큼
  auto* stats_box = new QWidget(card);
  stats_box->setObjectName(QStringLiteral("S10-05-stats"));
  stats_box->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  auto* stats = new QGridLayout(stats_box);
  stats->setContentsMargins(0, 0, 0, 0);
  stats->setHorizontalSpacing(m::kSpaceMd);
  stats->setVerticalSpacing(2);
  auto stat = [&](int r, const QString& key, const QString& name, QLabel** out) {
    auto* k = health::mutedLabel(key, stats_box);
    k->setFont(ui::uiFont(m::kTextSm));
    stats->addWidget(k, r, 0);
    *out = new QLabel(stats_box);
    (*out)->setObjectName(name);
    (*out)->setFont(monoFont(m::kTextSm));
    stats->addWidget(*out, r, 1, Qt::AlignLeft);
  };
  stat(0, QStringLiteral("실제"), QStringLiteral("S10-05-actual"), &segment_actual_);
  stat(1, QStringLiteral("하루"), QStringLiteral("S10-05-perday"), &segment_per_day_);
  stat(2, QStringLiteral("인덱스"), QStringLiteral("S10-05-index"), &segment_index_);
  row->addWidget(stats_box, 0, Qt::AlignVCenter);
  card->box()->addLayout(row);

  segment_presets_ = new QButtonGroup(card);
  segment_presets_->setExclusive(false);
  for (int v : kSegmentPresets) {
    auto* b = health::segButton(QString::number(v), QStringLiteral("S10-05-p%1").arg(v), card);
    b->setToolTip(v == kSegmentDefault ? QStringLiteral("4초 (기본)") : QStringLiteral("%1초").arg(v));
    b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    segment_presets_->addButton(b, v);
    editors_ << b;
  }
  {
    QFrame* presets = segFrame(segment_presets_, card, QStringLiteral("세그먼트 길이 빠른 선택"));
    presets->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    card->box()->addWidget(presets);
  }
  connect(segment_presets_, &QButtonGroup::idClicked, this, [this](int v) { setRecording("segment_seconds", v); });

  card->box()->addWidget(divider(card));
  auto* grow = hbox();
  grow->addWidget(fieldLabel(QStringLiteral("같은 그룹"), card));
  group_label_ = health::mutedLabel(QStringLiteral("—"), card);
  group_label_->setObjectName(QStringLiteral("S10-05-groupname"));
  grow->addWidget(group_label_);
  grow->addStretch(1);
  group_apply_ = ui::kit::secondaryButton(QStringLiteral("그룹에 적용…"), card);
  group_apply_->setObjectName(QStringLiteral("S10-05-group"));
  connect(group_apply_, &QPushButton::clicked, this, [this] { askGroupApply(); });
  grow->addWidget(group_apply_);
  group_pending_box_ = new QWidget(card);
  auto* pending = hbox(group_pending_box_);
  group_pending_label_ = new QLabel(group_pending_box_);
  group_pending_label_->setObjectName(QStringLiteral("S10-05-group-pending"));
  group_pending_label_->setProperty("changed", true);
  pending->addWidget(group_pending_label_);
  auto* cancel = ui::kit::ghostButton(QStringLiteral("취소"), group_pending_box_);
  cancel->setObjectName(QStringLiteral("S10-05-group-cancel"));
  connect(cancel, &QPushButton::clicked, this, [this] {
    group_pending_ = false;
    refreshState();
  });
  pending->addWidget(cancel);
  group_pending_box_->hide();
  grow->addWidget(group_pending_box_);
  card->box()->addLayout(grow);
  // 옆 채널 카드가 더 높으면 남는 자리는 아래로(내용은 위로 붙인다)
  card->box()->addStretch(1);
  return card;
}

QWidget* CameraSettingsPage::buildMode(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S10-04"));
  mode_changed_ = changedLabel(QStringLiteral("S10-04-changed"), card);
  QHBoxLayout* head = cardHead(
      card, QStringLiteral("녹화 모드"), mode_changed_, QStringLiteral("녹화 모드 · 주간 스케줄"),
      QStringLiteral("스케줄 모드에서는 요일 × 시간 칸마다 연속 · 이벤트 · 안 함을 칠합니다."),
      QStringLiteral("붓을 고른 뒤 칸을 누르거나 끌어 칠합니다. 스케줄로 녹화하지 않는 구간은 재생 레인에 스케줄 외로 표시되어 장애 "
                     "공백과 구분됩니다. 끄기는 녹화 공백을 만드는 위험 동작이라 사유 · 카메라 이름 확인을 거칩니다. 실제 반영은 "
                     "저장을 누를 때입니다."));
  modes_ = new QButtonGroup(card);
  for (int i = 0; i < 4; ++i) {
    auto* b = health::segButton(QString::fromUtf8(kModes[i].label), QStringLiteral("S10-04-%1").arg(QString::fromLatin1(kModes[i].id)), card);
    modes_->addButton(b, i);
    editors_ << b;
  }
  // 머리줄(와이어프레임 .ch): 제목 · 변경됨 · ? · 모드 | 늘림 | 붓 · 붓 묶음
  head->insertWidget(head->count() - 1, segFrame(modes_, card, QStringLiteral("녹화 모드")));
  brushes_ = new QButtonGroup(card);
  const std::pair<char, const char*> brushes[] = {{kContinuous, "연속"}, {kEvent, "이벤트"}, {kNone, "안 함"}};
  const char* brush_ids[] = {"c", "e", "n"};
  for (int i = 0; i < 3; ++i) {
    auto* b = health::segButton(QString::fromUtf8(brushes[i].second), QStringLiteral("S10-04-brush-%1").arg(QLatin1String(brush_ids[i])), card);
    b->setIcon([&] {
      QPixmap pm(12 * devicePixelRatio(), 10 * devicePixelRatio());
      pm.setDevicePixelRatio(devicePixelRatio());
      pm.fill(Qt::transparent);
      QPainter p(&pm);
      p.setRenderHint(QPainter::Antialiasing);
      paintScheduleCell(p, QRectF(0, 0, 12, 10), brushes[i].first);
      return QIcon(pm);
    }());
    b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    brushes_->addButton(b, brushes[i].first);
  }
  brushes_->button(kContinuous)->setChecked(true);
  head->addWidget(fieldLabel(QStringLiteral("붓"), card));
  head->addWidget(segFrame(brushes_, card, QStringLiteral("칠할 종류")));
  connect(modes_, &QButtonGroup::idClicked, this, [this](int i) {
    const QString mode = QString::fromLatin1(kModes[i].id);
    if (mode == QLatin1String("off")) {
      if (jstr(field(draft_, "recording"), "mode") != mode) askRecordingOff();
      return refreshMode();
    }
    if (mode == QLatin1String("schedule") && !field(field(draft_, "recording"), "schedule").is_object())
      draft_["recording"]["schedule"] = scheduleToJson(Schedule());
    setRecording("mode", ss(mode));
  });

  grid_ = new ScheduleGrid(card);
  card->box()->addWidget(grid_);
  connect(brushes_, &QButtonGroup::idClicked, this, [this](int kind) { grid_->setBrush(static_cast<char>(kind)); });
  connect(grid_, &ScheduleGrid::changed, this, [this] { setRecording("schedule", scheduleToJson(grid_->schedule())); });

  auto* legend = hbox();
  legend->setSpacing(m::kSpaceLg + 2);
  const std::pair<char, const char*> legends[] = {{kContinuous, "연속"}, {kEvent, "이벤트(빗금)"}, {kNone, "안 함(점선)"}};
  for (const auto& [kind, text] : legends) {
    auto* item = hbox();
    item->setSpacing(m::kSpaceXs + 1);
    item->addWidget(new CellSwatch(kind, card));
    auto* l = health::mutedLabel(QString::fromUtf8(text), card);
    l->setFont(ui::uiFont(m::kTextSm));
    item->addWidget(l);
    legend->addLayout(item);
  }
  legend->addStretch(1);
  schedule_note_ = health::mutedLabel(QStringLiteral("스케줄 모드에서만 적용"), card);
  schedule_note_->setObjectName(QStringLiteral("S10-04-note"));
  schedule_note_->setFont(ui::uiFont(m::kTextSm));
  legend->addWidget(schedule_note_);
  tz_ = health::mutedLabel(QString(), card);
  tz_->setObjectName(QStringLiteral("S10-04-tz"));
  tz_->setFont(monoFont(m::kTextSm));
  legend->addWidget(tz_);
  card->box()->addLayout(legend);
  return card;
}

QWidget* CameraSettingsPage::buildBuffer(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S10-06"));
  buffer_changed_ = changedLabel(QStringLiteral("S10-06-changed"), card);
  cardHead(card, QStringLiteral("버퍼 · 보존"), buffer_changed_, QStringLiteral("버퍼 · 보존"),
           QStringLiteral("사전 버퍼는 이벤트 앞, 사후 시간은 이벤트 뒤에 붙여 저장합니다."),
           QStringLiteral("보존 일수가 지나면 자정 파기(키 삭제)로 지워집니다. 운영 방침의 보존 기간보다 길게 둘 수 없습니다. 용량이 "
                          "모자라면 오래된 것부터 먼저 지우고 파기 기록에 남깁니다."));
  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(m::kSpaceLg);
  grid->setVerticalSpacing(m::kSpaceMd);
  auto seconds = [&](int r, const QString& label, const QString& name, std::initializer_list<int> values, QComboBox** out,
                     const char* key) {
    grid->addWidget(fieldLabel(label, card), r, 0);
    auto* c = new QComboBox(card);
    c->setObjectName(name);
    c->setAccessibleName(label);
    for (int v : values) c->addItem(QStringLiteral("%1초").arg(v), v);
    grid->addWidget(c, r, 1);
    editors_ << c;
    *out = c;
    connect(c, &QComboBox::currentIndexChanged, this, [this, c, key] {
      if (!filling_) setRecording(key, c->currentData().toInt());
    });
  };
  seconds(0, QStringLiteral("사전 버퍼"), QStringLiteral("S10-06-pre"), {0, 3, 5, 10, 15, 30}, &pre_, "pre_event_s");
  seconds(1, QStringLiteral("사후 시간"), QStringLiteral("S10-06-post"), {5, 10, 20, 30, 60}, &post_, "post_event_s");
  grid->addWidget(fieldLabel(QStringLiteral("보존 일수"), card), 2, 0);
  // 보존 일수 = 고르기(와이어프레임 "30일 · 운영 방침"). 운영 방침의 보존 기간(카메라 retention_policy_days)보다 긴 값은
  // 목록에 없다 — 방침 값은 "· 운영 방침" 이 붙는다(fillRetention).
  retention_ = new QComboBox(card);
  retention_->setObjectName(QStringLiteral("S10-06-retention"));
  retention_->setAccessibleName(QStringLiteral("보존 일수"));
  editors_ << retention_;
  grid->addWidget(retention_, 2, 1);
  grid->setColumnStretch(1, 1);
  connect(retention_, &QComboBox::currentIndexChanged, this, [this] {
    if (!filling_ && retention_->currentData().isValid()) setRecording("retention_days", retention_->currentData().toInt());
  });
  card->box()->addLayout(grid);

  card->box()->addWidget(divider(card));
  auto* audio = hbox();
  audio->addWidget(fieldLabel(QStringLiteral("녹음"), card));
  audio_lock_ = glyphChipLabel(QStringLiteral("S10-06-audio-lock"), Glyph::Lock, card);
  audio->addWidget(audio_lock_);
  audio->addWidget(new ui::HelpButton(
      QStringLiteral("녹음 잠금"), QStringLiteral("공개된 장소의 영상정보처리기기는 녹음할 수 없어 기본으로 잠겨 있습니다."),
      QStringLiteral("개인정보보호법 제25조 제5항. 비공개 장소이거나 법적 근거가 있을 때만 시스템관리자가 사유 · 근거 · 재인증과 함께 "
                     "해제를 요청하고, 승인 · 해제는 감사 로그에 남습니다(카메라 site_type · audio_policy · audio_basis, "
                     "PRD R8.10)."),
      card));
  audio->addStretch(1);
  audio_request_ = ui::kit::ghostButton(QStringLiteral("해제 요청…"), card);
  audio_request_->setObjectName(QStringLiteral("S10-06-audio"));
  connect(audio_request_, &QPushButton::clicked, this, [this] { askAudioUnlock(); });
  audio->addWidget(audio_request_);
  card->box()->addLayout(audio);
  return card;
}

QWidget* CameraSettingsPage::buildCipher(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S10-07"));
  cipher_changed_ = changedLabel(QStringLiteral("S10-07-changed"), card);
  cardHead(card, QStringLiteral("암호 · 이중 녹화"), cipher_changed_, QStringLiteral("암호 · 이중 녹화"),
           QStringLiteral("세그먼트는 고른 암호 스위트로 저장됩니다. 이중 녹화를 켜면 대기 노드도 같은 카메라를 따로 녹화합니다."),
           QStringLiteral("ARIA-256-GCM 이 기본, LEA-256-GCM 은 처리량이 더 높습니다. 바꾸면 다음 날 키부터 적용되고 이전 녹화는 "
                          "원래 스위트로 그대로 열립니다. 이중 녹화는 카메라 세션이 하나 늘고 저장 용량이 두 배가 됩니다. 끄면 장애 "
                          "조치 때 전환 시간만큼 공백이 생길 수 있습니다."));
  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(m::kSpaceLg);
  grid->setVerticalSpacing(m::kSpaceMd);
  grid->addWidget(fieldLabel(QStringLiteral("암호 스위트"), card), 0, 0);
  cipher_ = new QComboBox(card);
  cipher_->setObjectName(QStringLiteral("S10-07-cipher"));
  cipher_->setAccessibleName(QStringLiteral("암호 스위트"));
  cipher_->addItem(QStringLiteral("ARIA-256-GCM · 기본"), QStringLiteral("ARIA256-GCM"));
  cipher_->addItem(QStringLiteral("LEA-256-GCM · 고속"), QStringLiteral("LEA256-GCM"));
  editors_ << cipher_;
  grid->addWidget(cipher_, 0, 1);
  connect(cipher_, &QComboBox::currentIndexChanged, this, [this] {
    if (!filling_) setRecording("cipher_suite", ss(cipher_->currentData().toString()));
  });
  grid->addWidget(fieldLabel(QStringLiteral("이중 녹화"), card), 1, 0);
  auto* dual = hbox();
  dual_ = new SwitchButton(QStringLiteral("S10-07-dual"), QStringLiteral("이중 녹화"), card);
  editors_ << dual_;
  dual->addWidget(dual_);
  dual_label_ = new QLabel(card);
  dual_label_->setObjectName(QStringLiteral("S10-07-dual-label"));
  dual->addWidget(dual_label_, 1);
  grid->addLayout(dual, 1, 1);
  grid->setColumnStretch(1, 1);
  connect(dual_, &QAbstractButton::toggled, this, [this](bool on) {
    if (!filling_) setRecording("dual_record", on);
  });
  card->box()->addLayout(grid);
  card->box()->addStretch(1);
  return card;
}

QWidget* CameraSettingsPage::buildEvents(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S10-08"));
  cardHead(card, QStringLiteral("이벤트 저장 · 사용량"), nullptr, QStringLiteral("이벤트 저장 · 예상 사용량"),
           QStringLiteral("이벤트 클립을 따로 저장할 곳입니다. 녹화본에 표시만을 고르면 녹화본에 표시만 남깁니다."),
           QStringLiteral("원격 대상이 끊기면 클립은 로컬 디스크 버퍼에 쌓였다가 다시 올라갑니다. 대상 상태는 저장소에서 봅니다. 예상 "
                          "사용량 = 실측 비트레이트(스트림 진단의 녹화 채널) × 보존 일수 × 이중 녹화(2). 대상 목록은 "
                          "GET /api/v1/storage/event-targets(storage.manage)에서 받습니다."));
  card->box()->addWidget(fieldLabel(QStringLiteral("이벤트 영상"), card));
  event_target_ = new QComboBox(card);
  event_target_->setObjectName(QStringLiteral("S10-08-target"));
  event_target_->setAccessibleName(QStringLiteral("이벤트 영상"));
  card->box()->addWidget(event_target_);
  connect(event_target_, &QComboBox::currentIndexChanged, this, [this] {
    if (!filling_ && event_target_->currentData().isValid())
      setRecording("event_storage", ss(event_target_->currentData().toString()));
  });
  event_pending_ = new QPushButton(card);
  event_pending_->setObjectName(QStringLiteral("S10-08-pending"));
  event_pending_->setProperty("link", true);
  health::setTone(event_pending_, Tone::Warn);
  event_pending_->setFont(ui::uiFont(m::kTextSm));
  event_pending_->setCursor(Qt::PointingHandCursor);
  event_pending_->setToolTip(QStringLiteral("저장소 › 이벤트 저장 대상"));
  event_pending_->hide();
  connect(event_pending_, &QPushButton::clicked, this, [this] {
    const QVariantMap args{{QStringLiteral("page"), QStringLiteral("storage")}};
    if (deps_.can_open && !deps_.can_open(QStringLiteral("settings.open"), args)) return;
    emit intentRequested(QStringLiteral("settings.open"), args);
  });
  card->box()->addWidget(event_pending_, 0, Qt::AlignLeft);
  card->box()->addWidget(divider(card));
  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(m::kSpaceLg);
  grid->setVerticalSpacing(m::kSpaceXs);
  auto row = [&](int r, const QString& key, const QString& name, QLabel** out) {
    grid->addWidget(health::mutedLabel(key, card), r, 0);
    *out = new QLabel(card);
    (*out)->setObjectName(name);
    (*out)->setFont(monoFont(m::kTextSm));
    grid->addWidget(*out, r, 1);
  };
  row(0, QStringLiteral("노드당"), QStringLiteral("S10-09-node"), &usage_node_);
  row(1, QStringLiteral("합계"), QStringLiteral("S10-09-total"), &usage_total_);
  grid->setColumnStretch(1, 1);
  card->box()->addLayout(grid);
  card->box()->addStretch(1);
  return card;
}

QWidget* CameraSettingsPage::buildGeneral(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S10-general"));
  general_changed_ = changedLabel(QStringLiteral("S10-general-changed"), card);
  cardHead(card, QStringLiteral("일반 · 장치"), general_changed_, QStringLiteral("일반 · 장치"),
           QStringLiteral("카메라 이름과 접속 주소입니다."),
           QStringLiteral("주소나 포트를 바꾸면 서버는 저장된 비밀번호를 버리므로 보안 · 계정에서 비밀번호도 함께 넣습니다. 같은 자리의 "
                          "장치를 바꿨다면 새로 등록하지 말고 [장치 교체]로 카메라 ID 를 유지합니다."));
  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(m::kSpaceLg);
  grid->setVerticalSpacing(m::kSpaceMd);
  auto line = [&](int r, const QString& label, const QString& name, const char* key) {
    grid->addWidget(fieldLabel(label, card), r, 0);
    auto* e = new QLineEdit(card);
    e->setObjectName(name);
    e->setAccessibleName(label);
    grid->addWidget(e, r, 1);
    editors_ << e;
    connect(e, &QLineEdit::textEdited, this,
            [this, key](const QString& text) { setDraft(QString::fromLatin1(key), ss(text.trimmed())); });
    return e;
  };
  name_ = line(0, QStringLiteral("이름"), QStringLiteral("S10-name"), "name");
  host_ = line(1, QStringLiteral("주소"), QStringLiteral("S10-host"), "host");
  grid->addWidget(fieldLabel(QStringLiteral("HTTP 포트"), card), 2, 0);
  port_ = new QSpinBox(card);
  port_->setObjectName(QStringLiteral("S10-port"));
  port_->setAccessibleName(QStringLiteral("HTTP 포트"));
  port_->setRange(1, 65535);
  editors_ << port_;
  grid->addWidget(port_, 2, 1);
  grid->setColumnStretch(1, 1);
  connect(port_, &QSpinBox::valueChanged, this, [this](int v) {
    if (!filling_) setDraft(QStringLiteral("http_port"), v);
  });
  card->box()->addLayout(grid);
  card->box()->addStretch(1);
  return card;
}

QWidget* CameraSettingsPage::buildSecurity(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S10-sec"));
  security_changed_ = changedLabel(QStringLiteral("S10-sec-changed"), card);
  cardHead(card, QStringLiteral("보안 · 계정"), security_changed_, QStringLiteral("S10-01 RTSP Basic 인증"),
           QStringLiteral("카메라 인증은 Digest 를 씁니다. Basic 은 비밀번호가 사실상 평문으로 오가므로 기본으로 꺼져 있습니다."),
           QStringLiteral("Basic 만 지원하는 카메라(기능 조사 ⚠ basic_only)는 이 카메라에서만 허용해야 등록 · 녹화됩니다. 켜면 경고가 "
                          "붙고, 허용 · 해제는 저장할 때 감사 로그에 남습니다(카메라 allow_basic_auth, PRD R15). 계정 비밀번호는 바꿀 "
                          "때만 넣습니다 — 서버가 암호화해 저장하며 이 PC 에는 남지 않습니다."));
  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(m::kSpaceLg);
  grid->setVerticalSpacing(m::kSpaceMd);
  grid->addWidget(fieldLabel(QStringLiteral("계정"), card), 0, 0);
  user_ = new QLineEdit(card);
  user_->setObjectName(QStringLiteral("S10-sec-user"));
  user_->setAccessibleName(QStringLiteral("계정"));
  grid->addWidget(user_, 0, 1);
  connect(user_, &QLineEdit::textEdited, this, [this](const QString& t) { setDraft(QStringLiteral("username"), ss(t.trimmed())); });
  grid->addWidget(fieldLabel(QStringLiteral("비밀번호"), card), 1, 0);
  password_ = new QLineEdit(card);
  password_->setObjectName(QStringLiteral("S10-sec-password"));
  password_->setAccessibleName(QStringLiteral("비밀번호"));
  password_->setEchoMode(QLineEdit::Password);
  password_->setPlaceholderText(QStringLiteral("바꿀 때만 입력"));
  grid->addWidget(password_, 1, 1);
  connect(password_, &QLineEdit::textEdited, this, [this](const QString& t) { setDraft(QStringLiteral("password"), ss(t)); });
  // 와이어프레임처럼 저장된 비밀번호는 ●●● 로 보인다(서버는 돌려주지 않으므로 자리 표시). 누르면 비워 새로 넣고,
  // 아무것도 넣지 않고 나가면 다시 ●●● — 이 표시는 초안에 들어가지 않는다.
  new FocusHook(password_, [this](bool in) {
    if (in && password_mask_) return showPasswordMask(false);
    if (!in && password_->text().isEmpty() && !draft_.contains("password") && !jstr(base_, "username").isEmpty())
      showPasswordMask(true);
  });
  editors_ << user_ << password_;
  grid->addWidget(fieldLabel(QStringLiteral("인증 방식"), card), 2, 0);
  auth_label_ = new QLabel(QStringLiteral("Digest"), card);
  auth_label_->setObjectName(QStringLiteral("S10-sec-auth"));
  auth_label_->setFont(monoFont(m::kTextSm));
  grid->addWidget(auth_label_, 2, 1);
  grid->addWidget(fieldLabel(QStringLiteral("Basic 허용"), card), 3, 0);
  auto* brow = hbox();
  basic_ = new SwitchButton(QStringLiteral("S10-sec-basic"), QStringLiteral("RTSP Basic 인증 허용"), card);
  brow->addWidget(basic_);
  basic_label_ = new QLabel(card);
  basic_label_->setObjectName(QStringLiteral("S10-sec-basic-label"));
  brow->addWidget(basic_label_, 1);
  grid->addLayout(brow, 3, 1);
  grid->setColumnStretch(1, 1);
  card->box()->addLayout(grid);
  connect(basic_, &QAbstractButton::toggled, this, [this](bool on) {
    if (!filling_) setDraft(QStringLiteral("allow_basic_auth"), on);
  });
  // 켜면: ▲ Basic 허용 · 이 카메라만 · 저장하면 감사 기록
  basic_warn_ = new QFrame(card);
  basic_warn_->setObjectName(QStringLiteral("S10-sec-warn"));
  basic_warn_->setAttribute(Qt::WA_StyledBackground);
  basic_warn_->setAccessibleName(QStringLiteral("Basic 허용 경고"));
  auto* wrow = new QHBoxLayout(basic_warn_);
  wrow->setContentsMargins(m::kSpaceMd + 2, m::kSpaceMd, m::kSpaceMd + 2, m::kSpaceMd);
  wrow->setSpacing(m::kSpaceMd);
  auto* whead = new QLabel(QStringLiteral("▲ Basic 허용"), basic_warn_);
  whead->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  health::setTone(whead, Tone::Warn);
  wrow->addWidget(whead);
  auto* wtext = new QLabel(QStringLiteral("이 카메라만 · 저장하면 감사 기록"), basic_warn_);
  wtext->setFont(ui::uiFont(m::kTextSm));
  wrow->addWidget(wtext, 1);
  ui::kit::setThemedStyle(basic_warn_, QStringLiteral("#S10-sec-warn { background: {{wb}}; border: 1px solid {{wl}}; border-radius: 6px; }"
                                                      " #S10-sec-warn QLabel { background: transparent; }"));
  basic_warn_->hide();
  card->box()->addWidget(basic_warn_);
  card->box()->addStretch(1);
  return card;
}

// ---------------------------------------------------------------- 불러오기

void CameraSettingsPage::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  // 다른 화면은 나중에 등록될 수 있으므로 보일 때마다 메뉴 링크를 다시 판정한다
  nav_->refreshLinks(deps_.can_open);
  if (!loaded_) refreshCameras();
}

void CameraSettingsPage::refreshCameras() {
  if (!deps_.rest) return;
  loaded_ = true;
  if (camera_.isEmpty()) state_->showLoading();
  QPointer<CameraSettingsPage> self(this);
  deps_.rest->get(kCameras, [self](net::ApiResult r) {
    if (!self) return;
    if (!r.ok) {
      if (r.status == 403) return self->state_->showNoPermission(QStringLiteral("camera.manage"));
      return self->state_->showError(QStringLiteral("카메라 목록을 받지 못했습니다 — %1").arg(failReason(r)));
    }
    self->cameras_ = r.body.is_array() ? r.body : json::array();
    {
      const QSignalBlocker block(self->camera_box_);
      self->camera_box_->clear();
      for (const json& c : self->cameras_) {
        self->camera_box_->addItem(jstr(c, "name"), jstr(c, "id"));
        self->camera_box_->setItemData(self->camera_box_->count() - 1, jstr(c, "host"), Qt::ToolTipRole);
      }
    }
    if (self->cameras_.empty()) {
      self->camera_.clear();
      self->base_ = self->draft_ = json::object();
      self->refreshState();
      return self->state_->showEmpty(QStringLiteral("등록된 카메라가 없습니다"), QStringLiteral("카메라 추가 마법사로 등록합니다"),
                                     QStringLiteral("카메라 추가"));
    }
    const QString keep = self->camera_;
    if (keep.isEmpty() || !self->cameraById(keep).is_object()) {
      self->camera_.clear();
      return self->setCamera(jstr(self->cameras_.front(), "id"));
    }
    // 고른 카메라 표시를 되살린다
    {
      const QSignalBlocker block(self->camera_box_);
      self->camera_box_->setCurrentIndex(self->camera_box_->findData(keep));
    }
    if (!self->base_.contains("id")) self->loadCamera(keep);
  });
  loadRegions();
  loadTargets();
}

// 경로의 지역 이름(GET /regions) — 못 받으면 "설정 › 카메라 ›" 만 보인다
void CameraSettingsPage::loadRegions() {
  QPointer<CameraSettingsPage> self(this);
  deps_.rest->get(QStringLiteral("/api/v1/regions"), [self](net::ApiResult r) {
    if (!self) return;
    self->regions_ = r.ok && r.body.is_array() ? r.body : json::array();
    self->refreshState();
  });
}

// 이벤트 저장 대상(GET /storage/event-targets) — 404 · 501 이면 서버 준비 중, 403 이면 storage.manage 없음
void CameraSettingsPage::loadTargets() {
  QPointer<CameraSettingsPage> self(this);
  deps_.rest->get(QStringLiteral("/api/v1/storage/event-targets"), [self](net::ApiResult r) {
    if (!self) return;
    switch (ui::kit::classifyProbe(r)) {
      case Probe::Available:
        // 서버 꼴 {items:[{id, kind, config}]}(routes_storage.cpp eventTargets)
        self->targets_ = r.body.is_object() && r.body.contains("items") && r.body["items"].is_array() ? r.body["items"]
                                                                                                    : json::array();
        self->targets_note_.clear();
        break;
      case Probe::ServerPending:
        self->targets_ = json::array();
        self->targets_note_ = QStringLiteral("서버 준비 중 — GET /api/v1/storage/event-targets");
        break;
      case Probe::NoPermission:
        self->targets_ = json::array();
        self->targets_note_ = ui::kit::permissionTooltip(QStringLiteral("storage.manage"));
        break;
      case Probe::Error:
        self->targets_ = json::array();
        self->targets_note_ = QStringLiteral("저장 대상 목록을 받지 못했습니다 — %1").arg(failReason(r));
        break;
    }
    self->fillTargets();
    self->refreshState();
  });
}

namespace {
QString targetLabel(const json& t) {
  // 이름 · 주소는 서버가 config 안에 둔다(없으면 대상 자체의 같은 키 — 저장소 화면 storage_page 와 같게)
  const auto conf = [&](const char* key) { return jstr(t, key).isEmpty() ? jstr(field(t, "config"), key) : jstr(t, key); };
  const QString kind = jstr(t, "kind"), name = conf("name").isEmpty() ? jstr(t, "id") : conf("name");
  if (kind == QLatin1String("none")) return QStringLiteral("녹화본에 표시만");
  if (kind == QLatin1String("local")) return QStringLiteral("로컬 · %1").arg(name);
  const QString addr = jstr(t, "address").isEmpty() ? conf("url") : jstr(t, "address");
  return QStringLiteral("원격 · %1%2").arg(name, addr.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(addr));
}
}  // namespace

void CameraSettingsPage::fillTargets() {
  const bool was = filling_;
  filling_ = true;
  event_target_->clear();
  const QString cur = jstr(field(draft_, "recording"), "event_storage");
  for (const json& t : targets_) event_target_->addItem(targetLabel(t), jstr(t, "id"));
  if (event_target_->findData(cur) < 0) {
    // 목록을 못 받았거나 목록에 없는 값 — 지금 값만(빈 값 = 녹화본에 표시만)
    event_target_->addItem(cur.isEmpty() || cur == QLatin1String("none") ? QStringLiteral("녹화본에 표시만") : cur, cur);
  }
  event_target_->setCurrentIndex(event_target_->findData(cur));
  event_target_->setToolTip(targets_note_);
  filling_ = was;
}

json CameraSettingsPage::cameraById(const QString& id) const {
  for (const json& c : cameras_)
    if (jstr(c, "id") == id) return c;
  return json();
}

void CameraSettingsPage::setCamera(const QString& id) {
  if (id.isEmpty() || (id != camera_ && (dirtyCount() > 0 || saving_))) {
    // 고른 표시를 지금 카메라로 되돌린다
    const QSignalBlocker block(camera_box_);
    camera_box_->setCurrentIndex(camera_box_->findData(camera_));
    return;
  }
  {
    const QSignalBlocker block(camera_box_);
    camera_box_->setCurrentIndex(camera_box_->findData(id));
  }
  if (id == camera_ && base_.contains("id")) return;
  if (!loaded_) {
    // 목록을 받기 전에 불렸으면(PTZ · 마스킹 화면의 [카메라 설정] 등) 목록을 받은 뒤 이 카메라를 연다
    camera_ = id;
    return refreshCameras();
  }
  loadCamera(id);
}

void CameraSettingsPage::loadCamera(const QString& id) {
  if (!deps_.rest) return;
  const int gen = ++generation_;
  camera_ = id;
  base_ = draft_ = json::object();
  failed_ = forbidden_ = group_pending_ = resend_pending_ = false;
  off_reason_.clear();
  record_kbps_ = 0;
  record_state_.clear();
  last_segment_us_ = 0;
  group_name_.clear();
  group_members_.clear();
  state_->showLoading();
  refreshState();
  QPointer<CameraSettingsPage> self(this);
  deps_.rest->get(kCameras + QLatin1Char('/') + id, [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    if (!r.ok || !r.body.is_object()) {
      if (r.status == 403) return self->state_->showNoPermission(QStringLiteral("camera.manage"));
      return self->state_->showError(QStringLiteral("카메라 설정을 받지 못했습니다 — %1").arg(failReason(r)));
    }
    self->base_ = r.body;
    if (!self->base_.contains("recording") || !self->base_["recording"].is_object()) self->base_["recording"] = json::object();
    self->draft_ = self->base_;
    self->fillFields();
    self->state_->showReady();
    self->refreshState();
    self->loadGroups();
    self->loadStats();
  });
}

void CameraSettingsPage::loadGroups() {
  const json groups = field(base_, "groups");
  group_name_.clear();
  group_members_.clear();
  refreshSegment();
  if (!groups.is_array() || groups.empty() || !groups.front().is_string()) return;
  const QString first = qs(groups.front().get<std::string>());
  const int gen = generation_;
  QPointer<CameraSettingsPage> self(this);
  deps_.rest->get(kGroups + QLatin1Char('/') + first, [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_ || !r.ok) return;
    self->group_name_ = jstr(r.body, "name");
    for (const json& mbr : field(r.body, "members"))
      if (mbr.is_string()) self->group_members_ << qs(mbr.get<std::string>());
    self->refreshSegment();
  });
}

void CameraSettingsPage::loadStats() {
  const int gen = generation_;
  QPointer<CameraSettingsPage> self(this);
  deps_.rest->get(kCameras + QLatin1Char('/') + camera_ + QStringLiteral("/diagnostics"), [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    const json rec = r.ok ? field(field(r.body, "channels"), "record") : json();
    const json kbps = field(field(rec, "stats"), "bitrate_kbps");
    self->record_kbps_ = kbps.is_number() ? kbps.get<double>() : 0;
    self->record_state_ = jstr(rec, "state");
    const json last = field(rec, "last_segment_us");
    self->last_segment_us_ = last.is_number() ? last.get<qint64>() : 0;
    self->refreshState();
  });
}

// ---------------------------------------------------------------- 초안

void CameraSettingsPage::fillFields() {
  filling_ = true;
  name_->setText(jstr(draft_, "name"));
  host_->setText(jstr(draft_, "host"));
  port_->setValue(jint(draft_, "http_port", 80));
  user_->setText(jstr(draft_, "username"));
  showPasswordMask(!jstr(draft_, "username").isEmpty());
  auto profiles = [this](QComboBox* c, const char* key) {
    c->clear();
    const QString cur = jstr(draft_, key);
    for (const json& p : field(draft_, "media_profiles")) c->addItem(profileLabel(p), jstr(p, "token"));
    if (!cur.isEmpty() && c->findData(cur) < 0) c->addItem(cur + QStringLiteral(" · 조사 결과에 없음"), cur);
    if (c->count() == 0) c->addItem(QStringLiteral("프로파일 없음 · 기능 조사 필요"));
    c->setCurrentIndex(std::max(0, c->findData(cur)));
  };
  profiles(record_profile_, "record_profile");
  profiles(live_profile_, "live_profile");
  {
    const QString t = jstr(draft_, "rtsp_transport");
    transport_->button(t == QLatin1String("multicast") ? 2 : t == QLatin1String("udp") ? 1 : 0)->setChecked(true);
  }
  const json rec = field(draft_, "recording");
  auto pickData = [](QComboBox* c, int v) {
    if (c->findData(v) < 0) c->addItem(QStringLiteral("%1초").arg(v), v);
    c->setCurrentIndex(c->findData(v));
  };
  pickData(pre_, jint(rec, "pre_event_s", 5));
  pickData(post_, jint(rec, "post_event_s", 10));
  fillRetention(jint(rec, "retention_days", 30));
  const QString suite = jstr(rec, "cipher_suite");
  if (!suite.isEmpty() && cipher_->findData(suite) < 0) cipher_->addItem(suite, suite);
  cipher_->setCurrentIndex(std::max(0, cipher_->findData(suite)));
  dual_->setChecked(field(rec, "dual_record").is_boolean() && rec.at("dual_record").get<bool>());
  fillTargets();
  fillSwitch(ladder_, "ladder_large_record", true);
  fillSwitch(fast_, "fast_start", true);
  fillSwitch(basic_, "allow_basic_auth", false);
  // 녹음은 카메라 audio_policy(R8.10). 없거나 disabled = 잠김
  const QString audio = jstr(draft_, "audio_policy");
  const bool audio_locked = audio.isEmpty() || audio == QLatin1String("disabled");
  audio_lock_->setProperty("glyph", audio_locked);  // 잠김 = 자물쇠 아이콘 + "잠김"
  ui::kit::repolish(audio_lock_);
  setChip(audio_lock_,
          audio_locked                              ? QStringLiteral("잠김")
          : audio == QLatin1String("live_only")     ? QStringLiteral("▲ 청취만 허용")
                                                    : QStringLiteral("▲ 녹음 · 청취 허용"),
          Tone::Warn);
  audio_lock_->setAccessibleName(QStringLiteral("녹음 %1").arg(audio_lock_->text()));
  filling_ = false;
  refreshMode();
}

void CameraSettingsPage::showPasswordMask(bool on) {
  password_mask_ = on;
  const QSignalBlocker block(password_);
  password_->setText(on ? QString(10, QLatin1Char('*')) : QString());
  password_->setAccessibleDescription(on ? QStringLiteral("저장된 비밀번호 — 바꿀 때만 새로 입력") : QString());
}

void CameraSettingsPage::fillRetention(int days) {
  const bool was = filling_;
  filling_ = true;
  retention_->clear();
  // 운영 방침의 보존 기간(일) — 카메라 retention_policy_days(이 화면이 정한 이름 · 계약 요청). 없으면 상한 없이 고른다.
  const int policy = jint(base_, "retention_policy_days", 0);
  QList<int> values = {7, 14, 30, 60, 90, 180, 365};
  if (policy > 0) {
    values.erase(std::remove_if(values.begin(), values.end(), [policy](int v) { return v > policy; }), values.end());
    if (!values.contains(policy)) values << policy;
  }
  if (days > 0 && !values.contains(days)) values << days;
  std::sort(values.begin(), values.end());
  for (int v : values)
    retention_->addItem(v == policy ? QStringLiteral("%1일 · 운영 방침").arg(v) : QStringLiteral("%1일").arg(v), v);
  retention_->setCurrentIndex(std::max(0, retention_->findData(days)));
  // 칸 툴팁은 refreshState 가 baseTip 으로 되살린다
  retention_->setProperty("baseTip", policy > 0 ? QStringLiteral("운영 방침의 보존 기간 %1일보다 길게 둘 수 없습니다").arg(policy)
                                                : QStringLiteral("보존 일수"));
  filling_ = was;
}

void CameraSettingsPage::fillSwitch(SwitchButton* sw, const char* key, bool def) {
  const json v = field(draft_, key);
  sw->setChecked(v.is_boolean() ? v.get<bool>() : def);
  // 서버가 이 키를 돌려주지 않으면(구현 전) 바꿔도 저장되지 않으므로 잠근다
  sw->setProperty("serverPending", !field(base_, key).is_boolean());
}

void CameraSettingsPage::setDraft(const QString& key, const json& value) {
  if (filling_ || camera_.isEmpty() || !base_.contains("id")) return;
  const std::string k = ss(key);
  if (key == QLatin1String("password") && value.is_string() && value.get<std::string>().empty())
    draft_.erase(k);
  else
    draft_[k] = value;
  failed_ = false;
  refreshState();
}

void CameraSettingsPage::setRecording(const char* key, const json& value) {
  if (filling_ || camera_.isEmpty() || !base_.contains("id")) return;
  draft_["recording"][key] = value;
  failed_ = false;
  if (std::string_view(key) == "mode") refreshMode();
  refreshState();
}

int CameraSettingsPage::dirtyCount() const {
  if (!base_.contains("id")) return 0;
  return static_cast<int>(changedKeys(base_, draft_).size()) + (group_pending_ ? 1 : 0);
}

bool CameraSettingsPage::readOnly() const {
  return forbidden_ || (deps_.session && !deps_.session->hasGlobalPermission(kManage));
}

void CameraSettingsPage::revert() {
  if (saving_) return;
  draft_ = base_;
  group_pending_ = false;
  failed_ = false;
  resend_pending_ = false;
  off_reason_.clear();
  fillFields();
  refreshState();
}

// ---------------------------------------------------------------- 표시

void CameraSettingsPage::refreshMode() {
  const json rec = field(draft_, "recording");
  const QString mode = jstr(rec, "mode").isEmpty() ? QStringLiteral("continuous") : jstr(rec, "mode");
  for (int i = 0; i < 4; ++i) modes_->button(i)->setChecked(mode == QLatin1String(kModes[i].id));
  const Schedule sched = scheduleFromJson(field(rec, "schedule"));
  grid_->setSchedule(sched);
  const bool on = mode == QLatin1String("schedule");
  const bool editable = !readOnly() && !saving_ && !switching_;
  grid_->setEditable(on && editable);
  for (QAbstractButton* b : brushes_->buttons()) b->setEnabled(on && editable);
  schedule_note_->setVisible(!on);
  tz_->setText(sched.tz);
}

void CameraSettingsPage::refreshSegment() {
  const json rec = field(draft_, "recording");
  const int seg = jint(rec, "segment_seconds", kSegmentDefault);
  segment_value_->setText(QStringLiteral("%1초").arg(seg));
  const SegmentStats st = segmentStats(seg, gopSeconds(findProfile(draft_, jstr(draft_, "record_profile"))));
  segment_actual_->setText(QStringLiteral("%1~%2초").arg(st.actual_min, 0, 'f', 1).arg(st.actual_max, 0, 'f', 1));
  segment_per_day_->setText(QStringLiteral("약 %1개").arg(QLocale(QLocale::English).toString(st.per_day)));
  segment_index_->setText(QStringLiteral("%1 MB/일").arg(st.index_mb, 0, 'f', 1));
  for (QAbstractButton* b : segment_presets_->buttons()) b->setChecked(segment_presets_->id(b) == seg);
  group_label_->setText(group_name_.isEmpty() ? QStringLiteral("그룹 없음")
                                              : QStringLiteral("%1 · %2대").arg(group_name_).arg(group_members_.size()));
  group_apply_->setVisible(!group_pending_);
  group_apply_->setEnabled(group_members_.size() > 1 && !readOnly() && !saving_);
  group_pending_box_->setVisible(group_pending_);
  group_pending_label_->setText(QStringLiteral("● %1대에 적용 예정").arg(group_members_.size()));
}

// 와이어프레임 recLabel: 초안 모드가 끄기면 "○ 녹화 꺼짐"(확인 즉시 — 저장 전에도), 아니면 "● REC · 세그먼트 n초 전 닫힘".
// 마지막 세그먼트 시각은 진단(channels.record.last_segment_us)에서 받는다 — 없으면 녹화 채널 상태만.
void CameraSettingsPage::refreshRec() {
  if (!base_.contains("id")) {
    head_rec_->clear();
  } else if (jstr(field(draft_, "recording"), "mode") == QLatin1String("off")) {
    head_rec_->setText(QStringLiteral("○ 녹화 꺼짐"));
    health::setTone(head_rec_, Tone::Muted);
  } else if (record_state_ == QLatin1String("streaming")) {
    if (last_segment_us_ > 0) {
      const qint64 age = std::max<qint64>(0, (QDateTime::currentMSecsSinceEpoch() * 1000 - last_segment_us_) / 1000000);
      head_rec_->setText(age < 60 ? QStringLiteral("● REC · 세그먼트 %1초 전 닫힘").arg(age)
                                  : QStringLiteral("● REC · 세그먼트 %1분 전 닫힘").arg(age / 60));
    } else {
      head_rec_->setText(QStringLiteral("● REC · 녹화 채널 수신 중"));
    }
    health::setTone(head_rec_, Tone::Bad);
  } else {
    head_rec_->setText(record_state_.isEmpty() ? QString() : QStringLiteral("○ 녹화 채널 %1").arg(record_state_));
    health::setTone(head_rec_, Tone::Warn);
  }
}

QString CameraSettingsPage::standbyNode() const {
  if (!deps_.session) return {};
  const QString active = deps_.session->activeNodeId();
  const QList<nvr::dto::ClusterNode> nodes = deps_.session->nodes();
  for (const auto& n : nodes)
    if (n.role == "standby" && qs(n.id) != active) return qs(n.id);
  for (const auto& n : nodes)
    if (!n.id.empty() && qs(n.id) != active) return qs(n.id);
  return {};
}

void CameraSettingsPage::refreshUsage() {
  const json rec = field(draft_, "recording");
  const int days = jint(rec, "retention_days", 30);
  const bool dual = field(rec, "dual_record").is_boolean() && rec.at("dual_record").get<bool>();
  usage_node_->setText(usagePerNode(record_kbps_, days));
  usage_total_->setText(usageTotal(record_kbps_, days, dual));
  // 와이어프레임 "NODE-B 도 녹화 · 세션 +1" — 노드 이름은 로그인 응답의 클러스터 노드(대기 노드)
  const QString node = standbyNode();
  dual_label_->setText(!dual           ? QStringLiteral("꺼짐 · 전환 시 공백 가능")
                       : node.isEmpty() ? QStringLiteral("대기 노드도 녹화 · 세션 +1")
                                        : QStringLiteral("%1 도 녹화 · 세션 +1").arg(node));
}

void CameraSettingsPage::refreshState() {
  const bool have = base_.contains("id");
  const QStringList changed = have ? changedKeys(base_, draft_) : QStringList();
  const int dirty = dirtyCount();
  const bool ro = readOnly();
  const bool locked = switching_;
  auto any =[&](std::initializer_list<const char*> keys) {
    return std::any_of(keys.begin(), keys.end(), [&](const char* k) { return changed.contains(QString::fromLatin1(k)); });
  };
  general_changed_->setVisible(any({"name", "host", "http_port"}));
  channels_changed_->setVisible(any({"record_profile", "live_profile", "rtsp_transport", "fast_start", "ladder_large_record"}));
  segment_changed_->setVisible(any({"recording.segment_seconds"}) || group_pending_);
  mode_changed_->setVisible(any({"recording.mode", "recording.schedule"}));
  buffer_changed_->setVisible(any({"recording.pre_event_s", "recording.post_event_s", "recording.retention_days"}));
  cipher_changed_->setVisible(any({"recording.cipher_suite", "recording.dual_record"}));
  security_changed_->setVisible(any({"username", "password", "allow_basic_auth"}));

  QString state;
  if (!have) {
    status_->hide();
  } else {
    status_->show();
    if (ro) {
      setChip(status_, QStringLiteral("읽기 전용 · camera.manage 필요"), Tone::Muted), state = QStringLiteral("readonly");
    } else if (saving_) {
      setChip(status_, QStringLiteral("저장 중…"), Tone::Normal), state = QStringLiteral("saving");
    } else if (failed_) {
      setChip(status_, QStringLiteral("✕ 저장 실패"), Tone::Bad), state = QStringLiteral("failed");
    } else if (locked && resend_pending_) {
      setChip(status_, QStringLiteral("● 저장 대기 · 전환 뒤 보냄"), Tone::Warn), state = QStringLiteral("queued");
    } else if (locked) {
      setChip(status_, QStringLiteral("● 저장 잠김 · 서버 전환 중"), Tone::Warn), state = QStringLiteral("locked");
    } else if (dirty > 0) {
      setChip(status_, QStringLiteral("● 저장 안 됨 · %1").arg(dirty), Tone::Warn), state = QStringLiteral("dirty");
    } else {
      setChip(status_, QStringLiteral("✓ 저장됨"), Tone::Ok), state = QStringLiteral("saved");
    }
  }
  status_->setProperty("saveState", state);
  // 서버 전환 중: 칸은 잠그고, 저장은 눌러 둘 수 있다(전환이 끝나면 다시 보낸다 — 공통 규칙 "변경 잠김 · 전환 뒤 다시 보냄")
  save_->setEnabled(have && dirty > 0 && !ro && !saving_ && !(locked && resend_pending_));
  save_->setToolTip(locked ? QStringLiteral("서버 전환 중 — 누르면 전환이 끝난 뒤 보냅니다")
                           : ro ? ui::kit::permissionTooltip(kManage) : ui::kit::tooltipWithKey(QStringLiteral("저장"), QKeySequence::Save));
  revert_->setEnabled(have && dirty > 0 && !saving_);
  fail_band_->setVisible(failed_);
  fail_text_->setText(QStringLiteral("%1 · 변경 %2개 유지").arg(fail_reason_).arg(dirty));
  camera_box_->setEnabled(dirty == 0 && !saving_ && !locked);
  camera_box_->setToolTip(dirty > 0 ? QStringLiteral("저장하거나 되돌린 뒤 다른 카메라를 고릅니다") : QStringLiteral("카메라 바꾸기"));
  const bool editable = have && !ro && !saving_ && !locked;
  const QString lock_tip = locked ? QStringLiteral("서버 전환 중 · 변경 잠김") : ro ? ui::kit::permissionTooltip(kManage) : QString();
  for (QWidget* w : editors_) {
    w->setEnabled(editable);
    // 잠긴 까닭을 툴팁으로(원래 툴팁은 처음 한 번 기억해 둔다)
    if (!w->property("baseTip").isValid()) w->setProperty("baseTip", w->toolTip());
    w->setToolTip(editable || lock_tip.isEmpty() ? w->property("baseTip").toString() : lock_tip);
  }
  for (SwitchButton* sw : {ladder_, fast_, basic_}) {
    const bool pending = sw->property("serverPending").toBool();
    sw->setEnabled(editable && !pending);
    sw->setToolTip(pending ? QStringLiteral("서버 준비 중 — 카메라 응답에 이 설정이 없습니다")
                           : !lock_tip.isEmpty() ? lock_tip : sw->accessibleName());
  }
  // 보안 · 계정: Basic 허용 스위치 · 인증 방식 · 경고 띠
  const bool basic = field(draft_, "allow_basic_auth").is_boolean() && draft_.at("allow_basic_auth").get<bool>();
  basic_label_->setText(basic ? QStringLiteral("⚠ 허용 · 평문 자격 증명") : QStringLiteral("꺼짐 · 기본"));
  basic_label_->setFont(ui::uiFont(m::kTextSm, basic ? QFont::DemiBold : QFont::Normal));
  health::setTone(basic_label_, basic ? Tone::Warn : Tone::Muted);
  auth_label_->setText(basic ? QStringLiteral("Digest · Basic") : QStringLiteral("Digest"));
  basic_warn_->setVisible(basic);
  // 이벤트 저장: 고른 대상의 업로드 대기
  event_target_->setEnabled(editable && !targets_.empty());
  event_target_->setToolTip(!targets_note_.isEmpty() ? targets_note_ : lock_tip);
  event_pending_->hide();
  for (const json& t : targets_) {
    if (jstr(t, "id") != jstr(field(draft_, "recording"), "event_storage")) continue;
    const int pending = jint(t, "pending", 0);
    if (pending <= 0) break;
    event_pending_->setText(QStringLiteral("▲ 업로드 대기 %1%2")
                                .arg(pending)
                                .arg(jstr(t, "state") == QLatin1String("retrying") ? QStringLiteral(" · 재시도 중") : QString()));
    event_pending_->show();
  }
  {
    const QVariantMap storage{{QStringLiteral("page"), QStringLiteral("storage")}};
    const bool can = !deps_.can_open || deps_.can_open(QStringLiteral("settings.open"), storage);
    event_pending_->setEnabled(can);
    event_pending_->setToolTip(can ? QStringLiteral("저장소 › 이벤트 저장 대상")
                                   : CameraNav::unavailableTip(QStringLiteral("settings.open"), storage));
  }
  // 녹음 해제 요청: camera.manage + 서버가 audio_policy 를 돌려줄 때(R8.10)
  const bool audio_contract = field(base_, "audio_policy").is_string();
  audio_request_->setEnabled(editable && audio_contract);
  audio_request_->setToolTip(!audio_contract     ? QStringLiteral("서버 준비 중 — 카메라 audio_policy · site_type")
                             : !lock_tip.isEmpty() ? lock_tip
                                                   : QStringLiteral("녹음 잠금 해제 요청"));

  const QString name = jstr(draft_, "name");
  // 경로: 설정 › 카메라 › <상위 지역 …> ›
  QStringList crumb = {QStringLiteral("설정"), QStringLiteral("카메라")};
  {
    QStringList chain;
    QString rid = jstr(draft_, "region_id");
    for (int guard = 0; !rid.isEmpty() && guard < 16; ++guard) {
      const auto it = std::find_if(regions_.begin(), regions_.end(), [&](const json& r) { return jstr(r, "id") == rid; });
      if (it == regions_.end()) break;
      chain.prepend(jstr(*it, "name"));
      rid = jstr(*it, "parent_id");
    }
    crumb << chain;
  }
  path_name_->setText(crumb.join(QStringLiteral(" › ")) + QStringLiteral(" ›"));
  fitFlatCombo(camera_box_);
  head_name_->setText(name);
  QStringList meta = {camera_.left(8)};
  if (!jstr(draft_, "model").isEmpty()) meta << jstr(draft_, "model");
  if (!jstr(draft_, "host").isEmpty()) meta << jstr(draft_, "host");
  head_meta_->setText(have ? meta.join(QStringLiteral(" · ")) : QString());
  head_meta_->setToolTip(camera_);
  refreshRec();
  const json* rec_p = findProfile(draft_, jstr(draft_, "record_profile"));
  const json* live_p = findProfile(draft_, jstr(draft_, "live_profile"));
  ladder_small_->setText(QStringLiteral("라이브 · %1").arg(sizeOf(live_p ? live_p : rec_p)));
  ladder_big_->setText(QStringLiteral("녹화 · %1").arg(sizeOf(rec_p)));
  refreshSegment();
  refreshUsage();
  grid_->setEditable(jstr(field(draft_, "recording"), "mode") == QLatin1String("schedule") && editable);
  group_apply_->setEnabled(group_apply_->isEnabled() && !locked);
}

// ---------------------------------------------------------------- 저장

void CameraSettingsPage::save() {
  if (!deps_.rest || saving_ || readOnly() || dirtyCount() == 0) return;
  if (switching_) {
    // 서버 전환 중 — 지금은 보내지 않고, 전환이 끝나면 setServerSwitching(false) 가 다시 부른다
    resend_pending_ = true;
    refreshState();
    return;
  }
  json patch = savePatch(base_, draft_);
  // 사유는 서버 감사 기록용 — 지금 서버는 모르는 키를 무시한다
  if (!off_reason_.isEmpty() && patch.contains("recording")) patch["reason"] = ss(off_reason_);
  saving_ = true;
  failed_ = false;
  group_failed_ = 0;
  refreshState();
  refreshMode();
  const int gen = generation_;
  if (patch.empty()) return saveGroup(0, gen);
  QPointer<CameraSettingsPage> self(this);
  deps_.rest->put(kCameras + QLatin1Char('/') + camera_, patch, [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    self->finishSave(r);
  });
}

void CameraSettingsPage::finishSave(const net::ApiResult& r) {
  if (!r.ok) {
    saving_ = false;
    if (r.status == 403) forbidden_ = true;
    fail(failReason(r));
    return;
  }
  // 서버가 돌려준 저장 결과를 새 기준으로(비밀번호는 응답에 없으므로 칸도 비운다)
  base_ = r.body.is_object() ? r.body : draft_;
  if (!base_.contains("recording") || !base_["recording"].is_object()) base_["recording"] = json::object();
  base_.erase("password");
  draft_ = base_;
  off_reason_.clear();
  fillFields();
  if (group_pending_) return saveGroup(0, generation_);
  saving_ = false;
  refreshState();
  refreshMode();
  emit notice(QStringLiteral("저장했습니다"));
  loadStats();
}

void CameraSettingsPage::saveGroup(int index, int generation) {
  QStringList others = group_members_;
  others.removeAll(camera_);
  if (index >= others.size()) {
    saving_ = false;
    if (group_failed_ > 0) {
      fail(QStringLiteral("같은 그룹 %1대 중 %2대에 적용하지 못했습니다").arg(others.size()).arg(group_failed_));
    } else {
      group_pending_ = false;
      refreshState();
      emit notice(QStringLiteral("저장했습니다 · 같은 그룹 %1대에 세그먼트 %2초 적용")
                      .arg(others.size())
                      .arg(jint(field(base_, "recording"), "segment_seconds", kSegmentDefault)));
    }
    refreshMode();
    return;
  }
  const json body = {{"segment_seconds", jint(field(draft_, "recording"), "segment_seconds", kSegmentDefault)}};
  QPointer<CameraSettingsPage> self(this);
  deps_.rest->put(kCameras + QLatin1Char('/') + others[index] + QStringLiteral("/recording"), body,
                  [self, index, generation](net::ApiResult r) {
                    if (!self || generation != self->generation_) return;
                    if (!r.ok) ++self->group_failed_;
                    self->saveGroup(index + 1, generation);
                  });
}

void CameraSettingsPage::fail(const QString& reason) {
  failed_ = true;
  fail_reason_ = reason;
  refreshState();
  refreshMode();
}

// ---------------------------------------------------------------- 대화 상자

ui::kit::DangerConfirm* CameraSettingsPage::askRecordingOff() {
  if (!base_.contains("id") || readOnly()) return nullptr;
  const QString name = jstr(draft_, "name");
  auto* dlg = new ui::kit::DangerConfirm(
      QStringLiteral("녹화 끄기"),
      QStringLiteral("○ 끄는 동안 녹화 공백 — 그 사이 영상은 다시 만들 수 없습니다. 꺼진 구간은 재생 레인에 녹화 꺼짐으로 남습니다. "
                     "실제 반영은 저장을 누를 때입니다."),
      name.isEmpty() ? camera_ : name, QStringLiteral("녹화 끄기"), this);
  dlg->setObjectName(QStringLiteral("S10-04-off"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  QPointer<CameraSettingsPage> self(this);
  connect(dlg, &QDialog::accepted, this, [self, dlg] {
    if (!self) return;
    self->off_reason_ = dlg->reason();
    self->setRecording("mode", "off");
  });
  connect(dlg, &QDialog::finished, this, [this] { refreshMode(); });
  dlg->open();
  return dlg;
}

QDialog* CameraSettingsPage::askGroupApply() {
  if (group_members_.size() < 2 || readOnly()) return nullptr;
  const int seg = jint(field(draft_, "recording"), "segment_seconds", kSegmentDefault);
  auto* dlg = new QDialog(this);
  dlg->setObjectName(QStringLiteral("S10-05-dialog"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  dlg->setWindowTitle(QStringLiteral("그룹에 적용"));
  ui::kit::setThemedStyle(dlg, settingsStyle());
  auto* col = new QVBoxLayout(dlg);
  col->setContentsMargins(m::kSpaceXl + 2, m::kSpaceXl + 2, m::kSpaceXl + 2, m::kSpaceXl + 2);
  col->setSpacing(m::kSpaceLg);
  auto* title = new QLabel(QStringLiteral("세그먼트 %1초 · %2 에 적용").arg(seg).arg(group_name_), dlg);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  col->addWidget(title);
  auto* list = new Card(dlg);
  list->setObjectName(QStringLiteral("S10-05-dialog-list"));
  list->box()->setContentsMargins(m::kSpaceMd + 2, m::kSpaceSm, m::kSpaceMd + 2, m::kSpaceSm);
  for (const QString& id : group_members_) {
    const json c = id == camera_ ? base_ : cameraById(id);
    auto* row = hbox();
    row->addWidget(new QLabel(c.is_object() ? jstr(c, "name") : id, list), 1);
    auto* from = health::mutedLabel(c.is_object() ? QStringLiteral("%1초").arg(jint(field(c, "recording"), "segment_seconds", kSegmentDefault))
                                                  : QStringLiteral("—"),
                                    list);
    from->setFont(monoFont(m::kTextSm));
    row->addWidget(from);
    row->addWidget(new QLabel(QStringLiteral("→"), list));
    auto* to = new QLabel(QStringLiteral("%1초").arg(seg), list);
    to->setFont(monoFont(m::kTextSm));
    row->addWidget(to);
    list->box()->addLayout(row);
  }
  col->addWidget(list);
  col->addWidget(health::mutedLabel(QStringLiteral("다음 세그먼트부터 · 저장할 때 반영 · 감사 기록"), dlg));
  auto* buttons = hbox();
  buttons->addStretch(1);
  auto* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), dlg);
  cancel->setObjectName(QStringLiteral("S10-05-dialog-cancel"));
  connect(cancel, &QPushButton::clicked, dlg, &QDialog::reject);
  buttons->addWidget(cancel);
  auto* apply = ui::kit::primaryButton(QStringLiteral("%1대에 적용").arg(group_members_.size()), dlg);
  apply->setObjectName(QStringLiteral("S10-05-dialog-apply"));
  connect(apply, &QPushButton::clicked, dlg, &QDialog::accept);
  buttons->addWidget(apply);
  col->addLayout(buttons);
  connect(dlg, &QDialog::accepted, this, [this] {
    group_pending_ = true;
    failed_ = false;
    refreshState();
  });
  dlg->open();
  return dlg;
}

QDialog* CameraSettingsPage::askAudioUnlock() {
  if (!base_.contains("id") || readOnly() || !audio_request_->isEnabled()) return nullptr;
  auto* dlg = new QDialog(this);
  dlg->setObjectName(QStringLiteral("S10-06-dialog"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  dlg->setWindowTitle(QStringLiteral("녹음 잠금 해제 요청"));
  dlg->setMinimumWidth(460);
  ui::kit::setThemedStyle(dlg, settingsStyle());
  auto* col = new QVBoxLayout(dlg);
  col->setContentsMargins(m::kSpaceXl + 2, m::kSpaceXl + 2, m::kSpaceXl + 2, m::kSpaceXl + 2);
  col->setSpacing(m::kSpaceLg);
  auto* title = new QLabel(QStringLiteral("녹음 잠금 해제 요청"), dlg);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  col->addWidget(title);
  auto* chip = chipLabel(QStringLiteral("S10-06-dialog-chip"), dlg);
  setChip(chip, QStringLiteral("▲ 공개 장소는 녹음 불가"), Tone::Warn);
  col->addWidget(chip, 0, Qt::AlignLeft);
  auto field_box = [&](const QString& label, QWidget* w) {
    auto* box = new QVBoxLayout;
    box->setSpacing(m::kSpaceXs + 1);
    box->addWidget(fieldLabel(label, dlg));
    box->addWidget(w);
    col->addLayout(box);
  };
  auto* basis = new QComboBox(dlg);
  basis->setObjectName(QStringLiteral("S10-06-basis"));
  basis->setAccessibleName(QStringLiteral("근거"));
  basis->addItem(QStringLiteral("비공개 장소"), QStringLiteral("consent"));
  basis->addItem(QStringLiteral("법령에 근거 있음"), QStringLiteral("law"));
  field_box(QStringLiteral("근거"), basis);
  auto* why = new QLineEdit(dlg);
  why->setObjectName(QStringLiteral("S10-06-reason"));
  why->setAccessibleName(QStringLiteral("사유"));
  why->setPlaceholderText(QStringLiteral("근거 문서 번호 · 설명"));
  field_box(QStringLiteral("사유"), why);
  auto* pw = new QLineEdit(dlg);
  pw->setObjectName(QStringLiteral("S10-06-password"));
  pw->setAccessibleName(QStringLiteral("비밀번호 재확인"));
  pw->setEchoMode(QLineEdit::Password);
  field_box(QStringLiteral("비밀번호 재확인"), pw);
  auto* result = new QLabel(dlg);
  result->setObjectName(QStringLiteral("S10-06-result"));
  result->setWordWrap(true);
  result->hide();
  col->addWidget(result);
  auto* buttons = hbox();
  auto* note = health::mutedLabel(QStringLiteral("시스템관리자 승인 후 적용"), dlg);
  note->setFont(ui::uiFont(m::kTextSm));
  buttons->addWidget(note, 1);
  auto* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), dlg);
  cancel->setObjectName(QStringLiteral("S10-06-cancel"));
  connect(cancel, &QPushButton::clicked, dlg, &QDialog::reject);
  buttons->addWidget(cancel);
  auto* send = ui::kit::primaryButton(QStringLiteral("요청 보내기"), dlg);
  send->setObjectName(QStringLiteral("S10-06-send"));
  send->setEnabled(false);
  buttons->addWidget(send);
  col->addLayout(buttons);
  auto ready = [why, pw, send] { send->setEnabled(!why->text().trimmed().isEmpty() && !pw->text().isEmpty()); };
  connect(why, &QLineEdit::textChanged, dlg, ready);
  connect(pw, &QLineEdit::textChanged, dlg, ready);
  const QString path = kCameras + QLatin1Char('/') + camera_;
  QPointer<CameraSettingsPage> self(this);
  QPointer<QDialog> guard(dlg);
  connect(send, &QPushButton::clicked, dlg, [=, this] {
    send->setEnabled(false);
    // R8.10: 비공개 장소 + 근거(ground · doc_ref · reason) — 재인증 비밀번호는 current_password(카메라 password 와 겹치지 않게)
    const QString reason = why->text().trimmed();
    const json body = {{"site_type", "non_public"},
                       {"audio_policy", "live_and_record"},
                       {"audio_basis", {{"ground", ss(basis->currentData().toString())}, {"doc_ref", ss(reason.section(QStringLiteral(" · "), 0, 0))},
                                        {"reason", ss(reason)}}},
                       {"current_password", ss(pw->text())}};
    deps_.rest->put(path, body, [self, guard, send, result](net::ApiResult r) {
      if (!self || !guard) return;
      send->setEnabled(true);
      QString text;
      if (r.ok && r.body.is_object() && r.body.contains("audio_policy")) {
        emit self->notice(QStringLiteral("녹음 해제를 요청했습니다 · 시스템관리자 승인 후 적용"));
        guard->accept();
        return self->loadCamera(self->camera_);
      }
      if (r.ok) {
        text = QStringLiteral("서버 준비 중 — audio_policy 를 저장하지 않았습니다");
      } else if (r.error.code == QLatin1String("audio_forbidden_public")) {
        text = QStringLiteral("공개 장소 카메라는 녹음할 수 없습니다(개인정보 보호법 제25조 제5항)");
      } else if (r.status == 401) {
        text = QStringLiteral("비밀번호가 맞지 않습니다");
      } else if (r.status == 403) {
        text = ui::kit::permissionTooltip(kManage);
      } else {
        text = QStringLiteral("요청하지 못했습니다 — %1").arg(failReason(r));
      }
      result->setText(text);
      health::setTone(result, r.ok ? Tone::Muted : Tone::Bad);
      result->show();
    });
  });
  dlg->open();
  return dlg;
}

QDialog* CameraSettingsPage::askReplace() {
  if (!base_.contains("id") || readOnly()) return nullptr;
  auto* dlg = new QDialog(this);
  dlg->setObjectName(QStringLiteral("S10-10-dialog"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  dlg->setWindowTitle(QStringLiteral("장치 교체"));
  dlg->setMinimumWidth(500);
  ui::kit::setThemedStyle(dlg, settingsStyle());
  auto* col = new QVBoxLayout(dlg);
  col->setContentsMargins(m::kSpaceXl + 2, m::kSpaceXl + 2, m::kSpaceXl + 2, m::kSpaceXl + 2);
  col->setSpacing(m::kSpaceLg);
  auto* head = hbox();
  auto* title = new QLabel(QStringLiteral("장치 교체"), dlg);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  head->addWidget(title);
  head->addStretch(1);
  head->addWidget(new ui::HelpButton(
      QStringLiteral("장치 교체"), QStringLiteral("같은 자리의 카메라를 바꿀 때 새로 등록하지 않고 카메라 ID 를 유지합니다."),
      QStringLiteral("권한 · 레이아웃 · 그룹 · 녹화 이력이 끊기지 않고, 재생 타임라인에 교체 마커가 남습니다. 해상도나 화각이 바뀌면 "
                     "마스크는 다시 확인할 때까지 내보내기에 쓰이지 않습니다. 서버 엔드포인트: POST /api/v1/cameras/{id}/replace."),
      dlg));
  col->addLayout(head);
  auto* info = new QGridLayout;
  info->setHorizontalSpacing(m::kSpaceLg);
  info->addWidget(health::mutedLabel(QStringLiteral("유지"), dlg), 0, 0);
  info->addWidget(new QLabel(QStringLiteral("%1 · %2").arg(camera_.left(8), jstr(base_, "name")), dlg), 0, 1);
  info->addWidget(health::mutedLabel(QStringLiteral("현재 장치"), dlg), 1, 0);
  QStringList dev;
  for (const char* k : {"model", "serial", "host"})
    if (!jstr(base_, k).isEmpty()) dev << (std::string_view(k) == "serial" ? QStringLiteral("S/N ") : QString()) + jstr(base_, k);
  info->addWidget(new QLabel(dev.join(QStringLiteral(" · ")), dlg), 1, 1);
  info->setColumnStretch(1, 1);
  col->addLayout(info);
  auto* fields = hbox();
  auto edit = [&](const QString& label, const QString& name, const QString& value, bool secret) {
    auto* box = new QVBoxLayout;
    box->setSpacing(m::kSpaceXs);
    box->addWidget(fieldLabel(label, dlg));
    auto* e = new QLineEdit(value, dlg);
    e->setObjectName(name);
    e->setAccessibleName(label);
    if (secret) e->setEchoMode(QLineEdit::Password);
    box->addWidget(e);
    fields->addLayout(box, secret ? 1 : 2);
    return e;
  };
  QLineEdit* host = edit(QStringLiteral("새 장치 주소"), QStringLiteral("S10-10-host"), jstr(base_, "host"), false);
  QLineEdit* user = edit(QStringLiteral("계정"), QStringLiteral("S10-10-user"), jstr(base_, "username"), false);
  QLineEdit* pass = edit(QStringLiteral("비밀번호"), QStringLiteral("S10-10-password"), {}, true);
  col->addLayout(fields);
  auto* steps = new QLabel(QStringLiteral("1. 기능 조사 · 프로파일 다시 연결\n2. 마스크 · PTZ 범위 재확인\n3. 타임라인에 교체 표시"), dlg);
  col->addWidget(steps);
  auto* result = new QLabel(dlg);
  result->setObjectName(QStringLiteral("S10-10-result"));
  result->setWordWrap(true);
  result->hide();
  col->addWidget(result);
  auto* buttons = hbox();
  buttons->addStretch(1);
  auto* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), dlg);
  cancel->setObjectName(QStringLiteral("S10-10-cancel"));
  connect(cancel, &QPushButton::clicked, dlg, &QDialog::reject);
  buttons->addWidget(cancel);
  auto* start = ui::kit::primaryButton(QStringLiteral("조사 시작"), dlg);
  start->setObjectName(QStringLiteral("S10-10-start"));
  buttons->addWidget(start);
  col->addLayout(buttons);
  const QString path = kCameras + QLatin1Char('/') + camera_ + QStringLiteral("/replace");
  QPointer<CameraSettingsPage> self(this);
  QPointer<QDialog> guard(dlg);
  connect(start, &QPushButton::clicked, dlg, [=, this] {
    start->setEnabled(false);
    const json body = {{"host", ss(host->text().trimmed())},
                       {"port", jint(base_, "http_port", 80)},
                       {"username", ss(user->text().trimmed())},
                       {"password", ss(pass->text())}};
    deps_.rest->post(path, body, [self, guard, start, result, path](net::ApiResult r) {
      if (!self || !guard) return;
      start->setEnabled(true);
      const Probe probe = ui::kit::classifyProbe(r);
      result->setProperty("screenState", probe == Probe::ServerPending ? QStringLiteral("server_pending") : QString());
      switch (probe) {
        case Probe::Available:
          emit self->notice(QStringLiteral("장치 교체 조사를 시작했습니다"));
          guard->accept();
          return self->loadCamera(self->camera_);
        case Probe::ServerPending:
          result->setText(QStringLiteral("서버 준비 중 — POST %1 이 아직 없습니다").arg(path));
          break;
        case Probe::NoPermission:
          result->setText(ui::kit::permissionTooltip(kManage));
          break;
        case Probe::Error:
          result->setText(QStringLiteral("조사를 시작하지 못했습니다 — %1").arg(failReason(r)));
          break;
      }
      health::setTone(result, probe == Probe::ServerPending ? Tone::Muted : Tone::Bad);
      result->show();
    });
  });
  dlg->open();
  return dlg;
}

}  // namespace nvr::client::screens::camera_settings
