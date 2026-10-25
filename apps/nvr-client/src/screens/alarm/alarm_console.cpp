#include "screens/alarm/alarm_console.h"

#include <algorithm>
#include <memory>
#include <utility>

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QSettings>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "gridview/live_source.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "net/sse_client.h"
#include "ui/help_button.h"
#include "ui/kit/buttons.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/format_time.h"
#include "ui/kit/require_permission.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/kit/toast.h"
#include "ui/metrics.h"
#include "ui/theme.h"
#include "video/video_widget.h"

namespace nvr::client::screens::alarm {

using nlohmann::json;
namespace m = ui::metrics;
using SState = ui::kit::ScreenState::State;

namespace {

const QString kAlarms = QStringLiteral("GET /api/v1/alarms");
const QString kEvents = QStringLiteral("GET /api/v1/events");

QString sevId(int severity) {
  switch (severityOf(severity)) {
    case Severity::Critical: return QStringLiteral("critical");
    case Severity::High: return QStringLiteral("high");
    default: return QStringLiteral("normal");
  }
}

QLabel* label(const QString& text, QWidget* parent, int px = m::kTextSm, QFont::Weight w = QFont::Normal) {
  auto* l = new QLabel(text, parent);
  l->setFont(ui::uiFont(px, w));
  return l;
}

QLabel* chip(const QString& name, QWidget* parent) {
  auto* l = label(QString(), parent, m::kTextXs);
  l->setObjectName(name);
  l->setProperty("role", QStringLiteral("chip"));
  l->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);  // 머리 높이만큼 늘어나지 않게
  QFont f = l->font();
  ui::setTabularNumbers(f);
  l->setFont(f);
  return l;
}

QLabel* sectionTitle(const QString& text, QWidget* parent) {
  auto* l = label(text, parent, m::kTextBody, QFont::DemiBold);
  return l;
}

// 줄 전체를 누르면 고른다
class AlarmRow : public QFrame {
 public:
  using QFrame::QFrame;
  std::function<void()> activated;

 protected:
  void mousePressEvent(QMouseEvent* e) override { e->accept(); }
  void mouseReleaseEvent(QMouseEvent* e) override {
    if (e->button() == Qt::LeftButton && rect().contains(e->position().toPoint()) && activated) activated();
    QFrame::mouseReleaseEvent(e);
  }
};

}  // namespace

AlarmConsole::AlarmConsole(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S16"));
  setAttribute(Qt::WA_StyledBackground);
  if (!deps_.settings_path.isEmpty()) {
    QSettings ini(deps_.settings_path, QSettings::IniFormat);
    sound_on_ = ini.value(QStringLiteral("alarm/sound"), true).toBool();
    blink_on_ = ini.value(QStringLiteral("alarm/blink"), true).toBool();
  }

  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildHead());

  auto* body = new QWidget;
  auto* row = new QHBoxLayout(body);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(0);
  QWidget* queue = buildQueue();
  queue->setFixedWidth(400);
  row->addWidget(queue);
  row->addWidget(buildDetail(), 1);
  QWidget* side = buildSide();
  side->setFixedWidth(400);
  row->addWidget(side);
  state_ = new ui::kit::ScreenState(body, this);
  state_->setObjectName(QStringLiteral("S16-state"));
  connect(state_, &ui::kit::ScreenState::retryRequested, this, &AlarmConsole::reload);
  col->addWidget(state_, 1);

  ui::kit::setThemedStyle(
      this, QStringLiteral(
                "#S16 { background: {{bg}}; }"
                " #S16-00 { background: {{tb}}; border-bottom: 1px solid {{ln}}; }"
                " #S16-00-title { color: {{rect}}; }"
                " #S16-00-live[receiving=\"true\"] { color: {{okt}}; }"
                " #S16-00-live[receiving=\"false\"] { color: {{rect}}; }"
                " #S16-00-switching { color: {{evt}}; }"
                " #S16-01, #S16-02, #S16-side { background: {{pn}}; }"
                " #S16-01 { border-right: 1px solid {{ln}}; }"
                " #S16-side { border-left: 1px solid {{ln}}; }"
                " #S16-01-head, #S16-side QFrame[section=\"true\"] { border-bottom: 1px solid {{ln}}; }"
                " #S16-01-rows { background: {{pn}}; }"
                " QLabel[role=\"chip\"] { color: {{tx2}}; border: 1px solid {{ln2}}; border-radius: 9px; padding: 1px 8px; }"
                " QLabel[role=\"muted\"] { color: {{tx3}}; }"
                " QLabel[role=\"esc\"] { color: {{evt}}; }"
                " QLabel[sev=\"critical\"] { color: {{rect}}; }"
                " QLabel[sev=\"high\"] { color: {{evt}}; }"
                " QLabel[sev=\"normal\"] { color: {{ac}}; }"
                " QLabel[role=\"sevchip\"] { border-radius: 10px; padding: 2px 10px; border: 1px solid {{ln2}}; }"
                " QLabel[role=\"sevchip\"][sev=\"critical\"] { background: {{bb}}; border-color: {{bl}}; }"
                " QLabel[role=\"sevchip\"][sev=\"high\"] { background: {{wb}}; border-color: {{wl}}; }"
                " QFrame[stripe=\"critical\"] { background: {{rec}}; }"
                " QFrame[stripe=\"high\"] { background: {{ev}}; }"
                " QFrame[stripe=\"normal\"] { background: {{ac}}; }"
                " QFrame[alarmRow=\"true\"] { border: none; border-bottom: 1px solid {{ln}}; background: transparent; }"
                " QFrame[alarmRow=\"true\"]:hover { background: {{rs}}; }"
                " QFrame[alarmRow=\"true\"][selected=\"true\"] { background: {{sel}}; border-left: 3px solid {{ac}}; }"
                " QFrame[alarmRow=\"true\"][flash=\"true\"] { background: {{bb}}; }"
                " QLabel[owner=\"me\"] { color: {{act}}; background: {{acb}}; border-radius: 8px; padding: 1px 7px; }"
                " QLabel[owner=\"other\"] { color: {{tx2}}; }"
                " QLabel[owner=\"none\"] { color: {{tx4}}; }"
                " #S16-04-memo-error, #S16-04-fail-text { color: {{rect}}; }"
                " #S16-04-fail, #S16-04-false-confirm { background: {{wb}}; border: 1px solid {{wl}}; border-radius: 6px; }"
                " #S16-04-lock { color: {{tx3}}; }"
                " #S16-02-stage { border-radius: 6px; }"));

  reload_timer_ = new QTimer(this);
  reload_timer_->setInterval(deps_.reload_ms);
  connect(reload_timer_, &QTimer::timeout, this, [this] {
    if (!switching_) reload();
  });
  reload_timer_->start();
  tick_timer_ = new QTimer(this);
  tick_timer_->setInterval(1000);
  connect(tick_timer_, &QTimer::timeout, this, [this] {
    refreshHead();
    // 대기 시간 · 2분 자동 상위 보고 표시는 10초마다 다시 그린다(1초마다 행을 새로 만들지 않는다)
    if (QDateTime::currentSecsSinceEpoch() % 10 == 0) rebuildRows();
  });
  tick_timer_->start();
  sound_timer_ = new QTimer(this);
  sound_timer_->setInterval(deps_.sound_ms);
  connect(sound_timer_, &QTimer::timeout, this, &AlarmConsole::tickSound);
  sound_timer_->start();
  blink_timer_ = new QTimer(this);
  blink_timer_->setInterval(deps_.blink_ms);
  connect(blink_timer_, &QTimer::timeout, this, [this] {
    blink_phase_ = !blink_phase_;
    refreshBlink();
  });
  blink_timer_->start();

  if (deps_.session) {
    connect(deps_.session, &net::SessionManager::stateChanged, this, [this](net::SessionManager::State s) {
      setSwitching(s == net::SessionManager::State::Reconnecting);
    });
    connect(deps_.session, &net::SessionManager::sessionRestored, this, &AlarmConsole::onSessionRestored);
    connect(deps_.session, &net::SessionManager::sseEvent, this, &AlarmConsole::handleSse);
    setSwitching(deps_.session->state() == net::SessionManager::State::Reconnecting);
  }

  sound_->setChecked(sound_on_);
  blink_->setChecked(blink_on_);
  refreshHead();
  refreshDetail();
  refreshSide();
  loadCameras();
  reload();
}

AlarmConsole::~AlarmConsole() { closeLive(); }

qint64 AlarmConsole::now() const { return deps_.now ? deps_.now() : QDateTime::currentMSecsSinceEpoch() * 1000; }

QString AlarmConsole::me() const {
  if (deps_.session) {
    const QString u = qs(deps_.session->loginInfo().user.username);
    if (!u.isEmpty()) return u;
  }
  return deps_.user;
}

QString AlarmConsole::cameraName(const QString& id) const {
  auto it = camera_names_.find(id);
  return it != camera_names_.end() && !it->second.isEmpty() ? it->second : id;
}

Alarm* AlarmConsole::find(const QString& id) {
  for (Alarm& a : queue_)
    if (a.id == id) return &a;
  return nullptr;
}

const Alarm* AlarmConsole::current() const {
  for (const Alarm& a : queue_)
    if (a.id == selected_) return &a;
  return nullptr;
}

bool AlarmConsole::canProcess(const Alarm& a) const {
  for (const Send& s : pending_)
    if (s.alarm.id == a.id && s.kind != Send::Kind::Claim) return false;  // 이미 보낼 처리가 있다
  if (mode_ == Mode::Events) return a.acked;
  return !a.owner.isEmpty() && a.owner == me();
}

// ---------------------------------------------------------------- 만들기

QWidget* AlarmConsole::buildHead() {
  auto* head = new QWidget(this);
  head->setObjectName(QStringLiteral("S16-00"));
  head->setAttribute(Qt::WA_StyledBackground);
  head->setFixedHeight(48);
  auto* row = new QHBoxLayout(head);
  row->setContentsMargins(m::kSpaceXl, 0, m::kSpaceXl, 0);
  row->setSpacing(m::kSpaceMd);
  auto* title = label(QStringLiteral("◆ 알람 콘솔"), head, m::kTextMd, QFont::DemiBold);
  title->setObjectName(QStringLiteral("S16-00-title"));
  row->addWidget(title);
  pending_n_ = chip(QStringLiteral("S16-00-pending"), head);
  mine_n_ = chip(QStringLiteral("S16-00-mine"), head);
  today_n_ = chip(QStringLiteral("S16-00-today"), head);
  row->addWidget(pending_n_);
  row->addWidget(mine_n_);
  row->addWidget(today_n_);
  live_ = label(QString(), head, m::kTextSm, QFont::DemiBold);
  live_->setObjectName(QStringLiteral("S16-00-live"));
  row->addWidget(live_);
  switching_badge_ = label(QStringLiteral("⟳ 전환 중 · 확인 · 메모는 다시 로그인한 뒤 보냅니다"), head, m::kTextSm, QFont::DemiBold);
  switching_badge_->setObjectName(QStringLiteral("S16-00-switching"));
  switching_badge_->hide();
  row->addWidget(switching_badge_);
  mode_chip_ = chip(QStringLiteral("S16-00-mode"), head);
  mode_chip_->setText(QStringLiteral("이벤트 대체"));
  mode_chip_->setToolTip(QStringLiteral("서버 준비 중 — GET /api/v1/alarms · POST /api/v1/alarms/{id}/claim · resolve · escalate. "
                                        "지금은 확인 안 한 이벤트를 알람처럼 보입니다(담당자 · 상위 보고 없음)."));
  mode_chip_->hide();
  row->addWidget(mode_chip_);
  row->addWidget(new ui::HelpButton(
      QStringLiteral("S16 알람 콘솔"),
      QStringLiteral("처리할 알람이 심각도 → 오래된 순으로 쌓입니다. 확인(담당)한 뒤 조치 메모를 적어 닫습니다."),
      QStringLiteral("같은 카메라 · 유형이 60초 안에 반복되면 한 줄(×N)로 묶습니다. 담당자 없이 2분이 지나면 ⇧ 상위 보고로 "
                     "표시합니다. 다른 사람 담당은 [가져오기](감사 기록). 모두 확인은 영향 범위와 사유를 확인한 뒤 실행합니다. "
                     "실시간 수신이 끊기면 '수신 중단 n초', 서버 전환 중이면 '전환 중' — 그동안의 확인 · 처리는 다시 로그인한 뒤 "
                     "보냅니다. 서버: GET /api/v1/alarms · POST /api/v1/alarms/{id}/claim · resolve · escalate · SSE alarm."),
      head));
  row->addStretch(1);
  ack_all_ = ui::kit::secondaryButton(QStringLiteral("모두 확인"), head);
  ack_all_->setObjectName(QStringLiteral("S16-00-ack-all"));
  connect(ack_all_, &QPushButton::clicked, this, [this] { askAckAll(); });
  row->addWidget(ack_all_);
  to_live_ = ui::kit::secondaryButton(QStringLiteral("라이브로"), head);
  to_live_->setObjectName(QStringLiteral("S16-00-tolive"));
  to_live_->setToolTip(QStringLiteral("고른 알람의 카메라를 라이브에서 봅니다"));
  connect(to_live_, &QPushButton::clicked, this, [this] {
    const Alarm* a = current();
    emit intentRequested(QStringLiteral("live.focusCamera"), {{QStringLiteral("camera"), a ? a->camera : QString()}});
  });
  row->addWidget(to_live_);
  return head;
}

QWidget* AlarmConsole::buildQueue() {
  auto* panel = new QWidget(this);
  panel->setObjectName(QStringLiteral("S16-01"));
  panel->setAttribute(Qt::WA_StyledBackground);
  auto* col = new QVBoxLayout(panel);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);

  auto* head = new QFrame(panel);
  head->setObjectName(QStringLiteral("S16-01-head"));
  auto* hrow = new QHBoxLayout(head);
  hrow->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  hrow->setSpacing(m::kSpaceSm);
  tab_queue_ = ui::kit::ghostButton(QStringLiteral("대기열"), head);
  tab_queue_->setObjectName(QStringLiteral("S16-01-tab-queue"));
  tab_history_ = ui::kit::ghostButton(QStringLiteral("처리 내역"), head);
  tab_history_->setObjectName(QStringLiteral("S16-01-tab-history"));
  auto* tabs = new QButtonGroup(head);
  for (QPushButton* b : {tab_queue_, tab_history_}) {
    b->setCheckable(true);
    tabs->addButton(b);
    hrow->addWidget(b);
  }
  tab_queue_->setChecked(true);
  connect(tab_queue_, &QPushButton::clicked, this, [this] { showHistory(false); });
  connect(tab_history_, &QPushButton::clicked, this, [this] { showHistory(true); });
  queue_n_ = chip(QStringLiteral("S16-01-count"), head);
  hrow->addWidget(queue_n_);
  hrow->addStretch(1);
  col->addWidget(head);

  left_stack_ = new QStackedWidget(panel);
  rows_box_ = new QWidget;
  rows_box_->setObjectName(QStringLiteral("S16-01-rows"));
  rows_ = new QVBoxLayout(rows_box_);
  rows_->setContentsMargins(0, 0, 0, 0);
  rows_->setSpacing(0);
  rows_->addStretch(1);
  auto* scroll = new QScrollArea;
  scroll->setObjectName(QStringLiteral("S16-01-list"));
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll->setWidget(rows_box_);
  queue_state_ = new ui::kit::ScreenState(scroll);
  queue_state_->setObjectName(QStringLiteral("S16-01-state"));
  connect(queue_state_, &ui::kit::ScreenState::actionRequested, this, [this] { showHistory(true); });
  connect(queue_state_, &ui::kit::ScreenState::retryRequested, this, &AlarmConsole::reload);
  left_stack_->addWidget(queue_state_);
  left_stack_->addWidget(buildHistory());
  col->addWidget(left_stack_, 1);
  return panel;
}

QWidget* AlarmConsole::buildHistory() {
  auto* box = new QWidget;
  box->setObjectName(QStringLiteral("S16-01-history"));
  auto* col = new QVBoxLayout(box);
  col->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  col->setSpacing(m::kSpaceSm);
  auto* filters = new QHBoxLayout;
  filters->setSpacing(m::kSpaceSm);
  hist_range_ = new QComboBox(box);
  hist_range_->setObjectName(QStringLiteral("S16-01-history-range"));
  hist_range_->addItems({QStringLiteral("오늘"), QStringLiteral("최근 24시간"), QStringLiteral("최근 7일")});
  hist_state_ = new QComboBox(box);
  hist_state_->setObjectName(QStringLiteral("S16-01-history-result"));
  hist_state_->addItem(QStringLiteral("결과 전체"), QString());
  hist_state_->addItem(QStringLiteral("조치 완료"), QStringLiteral("resolved"));
  hist_state_->addItem(QStringLiteral("오경보"), QStringLiteral("false_alarm"));
  hist_state_->addItem(QStringLiteral("상위 보고"), QStringLiteral("escalated"));
  filters->addWidget(hist_range_, 1);
  filters->addWidget(hist_state_, 1);
  col->addLayout(filters);
  auto* search = new QHBoxLayout;
  search->setSpacing(m::kSpaceSm);
  hist_text_ = new QLineEdit(box);
  hist_text_->setObjectName(QStringLiteral("S16-01-history-text"));
  hist_text_->setPlaceholderText(QStringLiteral("카메라 · 유형 · 메모 · 담당자"));
  hist_text_->setClearButtonEnabled(true);
  auto* go = ui::kit::primaryButton(QStringLiteral("검색"), box);
  go->setObjectName(QStringLiteral("S16-01-history-search"));
  search->addWidget(hist_text_, 1);
  search->addWidget(go);
  col->addLayout(search);
  hist_count_ = label(QString(), box, m::kTextXs);
  hist_count_->setObjectName(QStringLiteral("S16-01-history-count"));
  hist_count_->setProperty("role", QStringLiteral("muted"));
  col->addWidget(hist_count_);
  hist_list_ = new QListWidget;
  hist_list_->setObjectName(QStringLiteral("S16-01-history-list"));
  hist_list_->setToolTip(QStringLiteral("두 번 누르면 그 시점 재생"));
  hist_view_ = new ui::kit::ScreenState(hist_list_, box);
  hist_view_->setObjectName(QStringLiteral("S16-01-history-state"));
  hist_view_->showEmpty(QStringLiteral("처리 내역을 검색하세요"), QStringLiteral("기간 · 결과를 고르고 [검색]"));
  connect(hist_view_, &ui::kit::ScreenState::retryRequested, this, &AlarmConsole::searchHistory);
  col->addWidget(hist_view_, 1);

  connect(go, &QPushButton::clicked, this, &AlarmConsole::searchHistory);
  connect(hist_text_, &QLineEdit::returnPressed, this, &AlarmConsole::searchHistory);
  connect(hist_list_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
    emit intentRequested(QStringLiteral("playback.open"),
                         {{QStringLiteral("cameras"), QStringList{item->data(Qt::UserRole).toString()}},
                          {QStringLiteral("at_us"), item->data(Qt::UserRole + 1).toLongLong() - kReplayLeadUs}});
  });
  return box;
}

QWidget* AlarmConsole::buildDetail() {
  auto* panel = new QWidget(this);
  panel->setObjectName(QStringLiteral("S16-02"));
  panel->setAttribute(Qt::WA_StyledBackground);
  auto* outer = new QVBoxLayout(panel);
  outer->setContentsMargins(0, 0, 0, 0);
  detail_stack_ = new QStackedWidget(panel);
  auto* none = label(QStringLiteral("고른 알람이 없습니다"), panel, m::kTextBody);
  none->setObjectName(QStringLiteral("S16-02-none"));
  none->setProperty("role", QStringLiteral("muted"));
  none->setAlignment(Qt::AlignCenter);
  detail_stack_->addWidget(none);

  auto* page = new QWidget;
  auto* col = new QVBoxLayout(page);
  col->setContentsMargins(m::kSpaceXl, m::kSpaceLg, m::kSpaceXl, m::kSpaceLg);
  col->setSpacing(m::kSpaceMd);
  auto* top = new QHBoxLayout;
  top->setSpacing(m::kSpaceMd);
  sev_chip_ = label(QString(), page, m::kTextSm, QFont::DemiBold);
  sev_chip_->setObjectName(QStringLiteral("S16-02-sev"));
  sev_chip_->setProperty("role", QStringLiteral("sevchip"));
  title_ = label(QString(), page, m::kTextMd, QFont::DemiBold);
  title_->setObjectName(QStringLiteral("S16-02-title"));
  alarm_id_ = label(QString(), page, m::kTextXs);
  alarm_id_->setObjectName(QStringLiteral("S16-02-id"));
  alarm_id_->setProperty("role", QStringLiteral("muted"));
  top->addWidget(sev_chip_);
  top->addWidget(title_, 1);
  top->addWidget(alarm_id_);
  col->addLayout(top);
  meta_ = label(QString(), page);
  meta_->setObjectName(QStringLiteral("S16-02-meta"));
  meta_->setProperty("role", QStringLiteral("muted"));
  meta_->setWordWrap(true);
  col->addWidget(meta_);
  owner_ = label(QString(), page);
  owner_->setObjectName(QStringLiteral("S16-02-owner"));
  col->addWidget(owner_);

  auto* vhead = new QHBoxLayout;
  live_label_ = label(QString(), page, m::kTextSm, QFont::DemiBold);
  live_label_->setObjectName(QStringLiteral("S16-02-live"));
  vhead->addWidget(live_label_, 1);
  replay_ = ui::kit::secondaryButton(QStringLiteral("이벤트 재생 · −5초"), page);
  replay_->setObjectName(QStringLiteral("S16-02-replay"));
  replay_->setToolTip(QStringLiteral("이벤트 5초 전부터 재생 화면에서 엽니다"));
  connect(replay_, &QPushButton::clicked, this, [this] {
    const Alarm* a = current();
    if (!a) return;
    emit intentRequested(QStringLiteral("playback.open"), {{QStringLiteral("cameras"), QStringList{a->camera}},
                                                           {QStringLiteral("at_us"), a->opened_us - kReplayLeadUs}});
  });
  vhead->addWidget(replay_);
  col->addLayout(vhead);

  // 관련 카메라 라이브 미리보기 — 영상 위는 테마와 관계없이 영상 고정색
  stage_ = new QWidget(page);
  stage_->setObjectName(QStringLiteral("S16-02-stage"));
  stage_->setAutoFillBackground(true);
  QPalette pal = stage_->palette();
  pal.setColor(QPalette::Window, ui::videoColor(u"vbg"));
  pal.setColor(QPalette::WindowText, ui::videoColor(u"vtx2"));
  stage_->setPalette(pal);
  stage_->setMinimumHeight(240);
  auto* sbox = new QVBoxLayout(stage_);
  sbox->setContentsMargins(0, 0, 0, 0);
  video_ = new video::VideoWidget(stage_);
  video_->setObjectName(QStringLiteral("S16-02-video"));
  video_->hide();
  sbox->addWidget(video_, 1);
  stage_note_ = label(QStringLiteral("영상 없음"), stage_, m::kTextSm);
  stage_note_->setObjectName(QStringLiteral("S16-02-video-note"));
  stage_note_->setAlignment(Qt::AlignCenter);
  sbox->addWidget(stage_note_, 1);
  col->addWidget(stage_, 1);
  detail_stack_->addWidget(page);
  outer->addWidget(detail_stack_);
  return panel;
}

QWidget* AlarmConsole::buildSide() {
  auto* panel = new QWidget(this);
  panel->setObjectName(QStringLiteral("S16-side"));
  panel->setAttribute(Qt::WA_StyledBackground);
  auto* col = new QVBoxLayout(panel);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);

  // S16-04 처리
  auto* proc = new QFrame(panel);
  proc->setObjectName(QStringLiteral("S16-04"));
  proc->setProperty("section", true);
  auto* pcol = new QVBoxLayout(proc);
  pcol->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  pcol->setSpacing(m::kSpaceMd);
  auto* phead = new QHBoxLayout;
  phead->addWidget(sectionTitle(QStringLiteral("처리"), proc));
  phead->addStretch(1);
  save_status_ = label(QString(), proc, m::kTextXs);
  save_status_->setObjectName(QStringLiteral("S16-04-status"));
  save_status_->setProperty("role", QStringLiteral("muted"));
  save_status_->setProperty("saveState", QStringLiteral("idle"));
  phead->addWidget(save_status_);
  pcol->addLayout(phead);

  auto* claim = new QHBoxLayout;
  claim->setSpacing(m::kSpaceSm);
  ack_ = ui::kit::primaryButton(QStringLiteral("확인"), proc);
  ack_->setObjectName(QStringLiteral("S16-04-ack"));
  connect(ack_, &QPushButton::clicked, this, &AlarmConsole::acknowledge);
  take_ = ui::kit::secondaryButton(QStringLiteral("가져오기"), proc);
  take_->setObjectName(QStringLiteral("S16-04-take"));
  connect(take_, &QPushButton::clicked, this, &AlarmConsole::takeOver);
  claim->addWidget(ack_);
  claim->addWidget(take_);
  claim->addStretch(1);
  pcol->addLayout(claim);
  lock_note_ = label(QStringLiteral("확인(담당)한 뒤 처리할 수 있습니다."), proc);
  lock_note_->setObjectName(QStringLiteral("S16-04-lock"));
  lock_note_->setWordWrap(true);
  pcol->addWidget(lock_note_);

  auto* memo_label = label(QStringLiteral("조치 메모 · 필수"), proc, m::kTextXs, QFont::DemiBold);
  pcol->addWidget(memo_label);
  memo_ = new QPlainTextEdit(proc);
  memo_->setObjectName(QStringLiteral("S16-04-memo"));
  memo_->setPlaceholderText(QStringLiteral("무엇을 확인하고 어떻게 조치했는지"));
  memo_->setFixedHeight(96);
  memo_->setTabChangesFocus(true);
  connect(memo_, &QPlainTextEdit::textChanged, this, [this] {
    if (selected_.isEmpty()) return;
    memos_[selected_] = memo_->toPlainText();
    if (memoValid(memo_->toPlainText())) memo_error_->hide();
  });
  pcol->addWidget(memo_);
  memo_error_ = label(QStringLiteral("✕ 조치 메모를 입력해야 닫을 수 있습니다"), proc, m::kTextXs, QFont::DemiBold);
  memo_error_->setObjectName(QStringLiteral("S16-04-memo-error"));
  memo_error_->hide();
  pcol->addWidget(memo_error_);

  false_confirm_ = new QFrame(proc);
  false_confirm_->setObjectName(QStringLiteral("S16-04-false-confirm"));
  auto* fcol = new QVBoxLayout(false_confirm_);
  fcol->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  fcol->addWidget(label(QStringLiteral("▲ 오경보로 닫을까요?"), false_confirm_, m::kTextSm, QFont::DemiBold));
  auto* fnote = label(QStringLiteral("규칙 오경보율에 반영됩니다."), false_confirm_, m::kTextXs);
  fnote->setProperty("role", QStringLiteral("muted"));
  fcol->addWidget(fnote);
  auto* frow = new QHBoxLayout;
  auto* fyes = ui::kit::primaryButton(QStringLiteral("오경보로 닫기"), false_confirm_);
  fyes->setObjectName(QStringLiteral("S16-04-false-yes"));
  auto* fno = ui::kit::secondaryButton(QStringLiteral("취소"), false_confirm_);
  fno->setObjectName(QStringLiteral("S16-04-false-no"));
  frow->addWidget(fyes);
  frow->addWidget(fno);
  frow->addStretch(1);
  fcol->addLayout(frow);
  false_confirm_->hide();
  connect(fyes, &QPushButton::clicked, this, [this] {
    false_ask_ = false;
    false_confirm_->hide();
    closeSelected(Close::FalseAlarm);
  });
  connect(fno, &QPushButton::clicked, this, [this] {
    false_ask_ = false;
    false_confirm_->hide();
  });
  pcol->addWidget(false_confirm_);

  auto* acts = new QHBoxLayout;
  acts->setSpacing(m::kSpaceSm);
  done_ = ui::kit::primaryButton(QStringLiteral("조치 완료"), proc);
  done_->setObjectName(QStringLiteral("S16-04-done"));
  false_ = ui::kit::secondaryButton(QStringLiteral("오경보"), proc);
  false_->setObjectName(QStringLiteral("S16-04-false"));
  escalate_ = ui::kit::secondaryButton(QStringLiteral("상위 보고"), proc);
  escalate_->setObjectName(QStringLiteral("S16-04-escalate"));
  next_ = ui::kit::ghostButton(QStringLiteral("다음 알람"), proc);
  next_->setObjectName(QStringLiteral("S16-04-next"));
  connect(done_, &QPushButton::clicked, this, [this] { closeSelected(Close::Done); });
  connect(false_, &QPushButton::clicked, this, &AlarmConsole::askFalseAlarm);
  connect(escalate_, &QPushButton::clicked, this, [this] { closeSelected(Close::Escalate); });
  connect(next_, &QPushButton::clicked, this, &AlarmConsole::selectNext);
  for (QPushButton* b : {done_, false_, escalate_}) acts->addWidget(b);
  acts->addStretch(1);
  acts->addWidget(next_);
  pcol->addLayout(acts);

  fail_band_ = new QFrame(proc);
  fail_band_->setObjectName(QStringLiteral("S16-04-fail"));
  auto* brow = new QHBoxLayout(fail_band_);
  brow->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceMd, m::kSpaceMd);
  fail_text_ = label(QString(), fail_band_, m::kTextXs, QFont::DemiBold);
  fail_text_->setObjectName(QStringLiteral("S16-04-fail-text"));
  fail_text_->setWordWrap(true);
  brow->addWidget(fail_text_, 1);
  auto* retry = ui::kit::secondaryButton(QStringLiteral("다시 시도"), fail_band_);
  retry->setObjectName(QStringLiteral("S16-04-retry"));
  auto* discard = ui::kit::ghostButton(QStringLiteral("버리기"), fail_band_);
  discard->setObjectName(QStringLiteral("S16-04-discard"));
  brow->addWidget(retry);
  brow->addWidget(discard);
  fail_band_->hide();
  connect(retry, &QPushButton::clicked, this, [this] {
    if (!fail_) return;
    Send s = *fail_;
    fail_.reset();
    fail_band_->hide();
    send(s);
  });
  connect(discard, &QPushButton::clicked, this, [this] {
    if (!fail_) return;
    memos_.erase(fail_->alarm.id);
    if (fail_->alarm.id == selected_) memo_->clear();
    fail_.reset();
    fail_band_->hide();
    setSaveState(QStringLiteral("idle"), QString());
  });
  pcol->addWidget(fail_band_);
  col->addWidget(proc);

  // S16-05 알람 표시 — 소리 · 깜빡임
  auto* show = new QFrame(panel);
  show->setObjectName(QStringLiteral("S16-05"));
  show->setProperty("section", true);
  auto* scol = new QVBoxLayout(show);
  scol->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  scol->setSpacing(m::kSpaceSm);
  auto* shead = new QHBoxLayout;
  shead->addWidget(sectionTitle(QStringLiteral("알람 표시"), show));
  shead->addStretch(1);
  shead->addWidget(new ui::HelpButton(
      QStringLiteral("S16-05 알람 표시"),
      QStringLiteral("◆ 심각 = 알람 화면 · 소리 반복 / ▲ 높음 = 타일 테두리 · 배너 / ● 보통 = 이벤트 패널."),
      QStringLiteral("소리는 확인 안 한 심각 알람이 있는 동안 반복합니다. 깜빡임은 확인 안 한 알람 줄을 깜빡입니다. 설정은 이 PC 에 "
                     "남습니다. 심각 알람이 오면 이 창을 앞으로 띄웁니다."),
      show));
  scol->addLayout(shead);
  sound_ = new QCheckBox(QStringLiteral("소리 — 확인 안 한 ◆ 심각 알람 동안 반복"), show);
  sound_->setObjectName(QStringLiteral("S16-05-sound"));
  blink_ = new QCheckBox(QStringLiteral("깜빡임 — 확인 안 한 알람 줄"), show);
  blink_->setObjectName(QStringLiteral("S16-05-blink"));
  connect(sound_, &QCheckBox::toggled, this, &AlarmConsole::setSoundEnabled);
  connect(blink_, &QCheckBox::toggled, this, &AlarmConsole::setBlinkEnabled);
  scol->addWidget(sound_);
  scol->addWidget(blink_);
  col->addWidget(show);
  col->addStretch(1);
  return panel;
}

// ---------------------------------------------------------------- 불러오기

void AlarmConsole::loadCameras() {
  if (!deps_.rest) return;
  QPointer<AlarmConsole> self(this);
  deps_.rest->get(QStringLiteral("/api/v1/cameras"), [self](net::ApiResult r) {
    if (!self || !r.ok) return;
    const json* list = r.body.is_array() ? &r.body : nullptr;
    if (!list && r.body.is_object())
      if (auto it = r.body.find("cameras"); it != r.body.end() && it->is_array()) list = &*it;
    if (!list) return;
    for (const json& c : *list)
      if (c.is_object() && c.contains("id") && c["id"].is_string())
        self->camera_names_[qs(c["id"].get<std::string>())] = qs(c.value("name", std::string()));
    self->rebuildRows();
    self->refreshDetail();
  });
}

void AlarmConsole::reload() { loadQueue(); }

void AlarmConsole::loadQueue() {
  if (!deps_.rest || loading_) return;
  loading_ = true;
  const int gen = ++generation_;
  QPointer<AlarmConsole> self(this);
  if (mode_ != Mode::Events) {
    deps_.rest->get(QStringLiteral("/api/v1/alarms"), [self, gen](net::ApiResult r) {
      if (!self || gen != self->generation_) return;
      self->loading_ = false;
      const ui::kit::Probe probe = ui::kit::classifyProbe(r);
      if (probe == ui::kit::Probe::ServerPending) {
        // 서버에 알람이 아직 없다 — 미확인 이벤트로 대신한다
        self->mode_ = Mode::Events;
        self->loadQueue();
        return;
      }
      if (!ui::kit::applyProbe(self->state_, probe, r, {kAlarms}, QStringLiteral("EVENT"))) return;
      self->mode_ = Mode::Alarms;
      QList<Alarm> open;
      for (const Alarm& a : alarmsFromJson(r.body))
        if (!isClosed(a)) open << a;
      self->applyQueue(open);
      self->loadToday();
    });
    return;
  }
  const qint64 from = now() - 24LL * 3600 * 1'000'000;
  deps_.rest->get(QStringLiteral("/api/v1/events?acked=false&from=%1&limit=1000").arg(from), [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    self->loading_ = false;
    if (!ui::kit::applyProbe(self->state_, ui::kit::classifyProbe(r), r, {kAlarms, kEvents}, QStringLiteral("EVENT"))) return;
    self->applyQueue(alarmsFromEvents(r.body));
    self->loadToday();
  });
}

void AlarmConsole::loadToday() {
  if (!deps_.rest || mode_ == Mode::Unknown) return;
  const qint64 t = now();
  const qint64 start = QDateTime::fromMSecsSinceEpoch(t / 1000).date().startOfDay().toMSecsSinceEpoch() * 1000;
  QPointer<AlarmConsole> self(this);
  const Mode mode = mode_;
  const QString path = mode == Mode::Alarms
                           ? QStringLiteral("/api/v1/alarms?state=resolved,false_alarm&from=%1&to=%2").arg(start).arg(t + 1)
                           : QStringLiteral("/api/v1/events?acked=true&from=%1&limit=1000").arg(start);
  deps_.rest->get(path, [self, mode, start](net::ApiResult r) {
    if (!self || !r.ok || mode != self->mode_) return;
    int n = 0;
    if (mode == Mode::Alarms) {
      for (const Alarm& a : alarmsFromJson(r.body))
        if (isClosed(a) && a.closed_us >= start) ++n;
    } else {
      n = static_cast<int>(historyFromEvents(r.body).size());
    }
    self->today_ = n;
    self->refreshHead();
  });
}

void AlarmConsole::applyQueue(QList<Alarm> alarms) {
  // 이벤트 대체 모드의 확인은 이 관제석에만 있다 — 다시 받아도 잃지 않는다
  for (Alarm& a : alarms)
    if (const Alarm* old = find(a.id); old && mode_ == Mode::Events) a.acked = old->acked;
  sortQueue(alarms);
  QSet<QString> before;
  for (const Alarm& a : queue_) before.insert(a.id);
  const bool first = state_->state() != SState::Ready;
  bool critical_new = false;
  for (const Alarm& a : alarms)
    if (!before.contains(a.id) && !a.acked && severityOf(a.severity) == Severity::Critical) critical_new = true;
  queue_ = alarms;
  state_->showReady();
  if (selected_.isEmpty() || !current()) selected_ = queue_.isEmpty() ? QString() : queue_.first().id;
  rebuildRows();
  refreshHead();
  refreshDetail();
  refreshSide();
  applyPendingFocus();
  if (critical_new && !first) {
    emit criticalArrived();
    tickSound();
  }
}

void AlarmConsole::upsert(const Alarm& in) {
  Alarm a = in;
  const bool fresh = !find(a.id);
  queue_.erase(std::remove_if(queue_.begin(), queue_.end(), [&](const Alarm& x) { return x.id == a.id; }), queue_.end());
  if (!isClosed(a)) queue_ << a;
  sortQueue(queue_);
  if (selected_.isEmpty() || !current()) selected_ = queue_.isEmpty() ? QString() : queue_.first().id;
  if (state_->state() == SState::Loading) state_->showReady();
  rebuildRows();
  refreshHead();
  refreshDetail();
  refreshSide();
  if (fresh && !isClosed(a) && !a.acked && severityOf(a.severity) == Severity::Critical) {
    emit criticalArrived();
    tickSound();
  }
}

void AlarmConsole::handleSse(const net::SseEvent& ev) {
  if (ev.event == QLatin1String("alarm")) {
    if (mode_ != Mode::Alarms) return;
    if (auto a = alarmFromJson(ev.data)) {
      if (isClosed(*a) && a->closed_us >= QDateTime::fromMSecsSinceEpoch(now() / 1000).date().startOfDay().toMSecsSinceEpoch() * 1000 &&
          find(a->id))
        ++today_;
      upsert(*a);
    }
  } else if (ev.event == QLatin1String("event")) {
    if (mode_ == Mode::Events) QTimer::singleShot(300, this, [this] { loadQueue(); });
  } else if (ev.event == QLatin1String("reset")) {
    reload();
  }
}

// ---------------------------------------------------------------- 그리기

void AlarmConsole::rebuildRows() {
  for (QFrame* w : row_widgets_) delete w;
  row_widgets_.clear();
  const qint64 t = now();
  const QString self_user = me();
  for (int i = 0; i < queue_.size(); ++i) {
    const Alarm& a = queue_[i];
    const QString sev = sevId(a.severity);
    auto* row = new AlarmRow(rows_box_);
    row->setObjectName(QStringLiteral("S16-01-row-%1").arg(i));
    row->setProperty("alarmRow", true);
    row->setProperty("alarmId", a.id);
    row->setProperty("severity", sev);
    row->setProperty("acked", a.acked);
    row->setProperty("owner", a.owner);
    row->setProperty("count", a.count);
    row->setProperty("escalated", escalated(a, t));
    row->setProperty("selected", a.id == selected_);
    row->setProperty("flash", false);
    row->setCursor(Qt::PointingHandCursor);
    row->setAccessibleName(QStringLiteral("%1 %2 %3").arg(severityName(a.severity), typeName(a.type), cameraName(a.camera)));
    row->activated = [this, id = a.id] { select(id); };
    auto* box = new QHBoxLayout(row);
    box->setContentsMargins(m::kSpaceLg, 9, m::kSpaceLg, 9);
    box->setSpacing(10);
    auto* stripe = new QFrame(row);
    stripe->setFixedWidth(3);
    stripe->setProperty("stripe", sev);
    box->addWidget(stripe);
    auto* body = new QVBoxLayout;
    body->setSpacing(2);
    auto* line = new QHBoxLayout;
    line->setSpacing(m::kSpaceSm);
    auto* sym = label(severitySymbol(a.severity) + QLatin1Char(' ') + severityName(a.severity), row, m::kTextXs, QFont::DemiBold);
    sym->setProperty("sev", sev);
    line->addWidget(sym);
    auto* type = label(typeName(a.type) + (a.count > 1 ? QStringLiteral(" ×%1").arg(a.count) : QString()), row, m::kTextSm,
                       QFont::DemiBold);
    line->addWidget(type);
    if (escalated(a, t)) {
      auto* esc = label(QStringLiteral("⇧ 상위 보고"), row, m::kTextXs);
      esc->setProperty("role", QStringLiteral("esc"));
      line->addWidget(esc);
    }
    line->addStretch(1);
    body->addLayout(line);
    auto* cam = label(cameraName(a.camera), row);
    cam->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    body->addWidget(cam);
    auto* when = label(ui::kit::formatTime(a.opened_us, ui::kit::TimeFormat::Time) + QStringLiteral(" · ") + waitText(a.opened_us, t),
                       row, m::kTextXs);
    when->setProperty("role", QStringLiteral("muted"));
    QFont f = when->font();
    ui::setTabularNumbers(f);
    when->setFont(f);
    body->addWidget(when);
    box->addLayout(body, 1);
    QString who = a.owner.isEmpty() ? (mode_ == Mode::Events ? QString() : QStringLiteral("미배정"))
                                    : (a.owner == self_user ? QStringLiteral("나") : a.owner);
    if (a.acked && who.isEmpty()) who = QStringLiteral("✓ 확인");
    auto* owner = label(who, row, m::kTextXs);
    owner->setProperty("owner", a.owner.isEmpty() ? (a.acked ? QStringLiteral("me") : QStringLiteral("none"))
                                : a.owner == self_user ? QStringLiteral("me")
                                                       : QStringLiteral("other"));
    box->addWidget(owner);
    rows_->insertWidget(i, row);
    row_widgets_ << row;
  }
  if (!queue_.isEmpty())
    queue_state_->showReady();
  else if (mode_ != Mode::Unknown)
    queue_state_->showEmpty(QStringLiteral("모든 알람을 처리했습니다"), QStringLiteral("새 알람이 오면 이 자리에 바로 열립니다."),
                            QStringLiteral("처리 내역 검색"));
  refreshBlink();
}

void AlarmConsole::refreshHead() {
  const int pending = static_cast<int>(queue_.size());
  pending_n_->setText(QStringLiteral("대기 %1").arg(pending));
  mine_n_->setText(QStringLiteral("내 담당 %1").arg(countMine(queue_, me())));
  today_n_->setText(QStringLiteral("오늘 처리 %1").arg(today_));
  queue_n_->setText(QString::number(pending));
  live_->setProperty("receiving", receiving_);
  live_->setText(receiving_ ? QStringLiteral("● 실시간 수신")
                            : QStringLiteral("○ 수신 중단 %1초").arg(stalled_.isValid() ? stalled_.elapsed() / 1000 : 0));
  ui::kit::repolish(live_);
  switching_badge_->setVisible(switching_);
  mode_chip_->setVisible(mode_ == Mode::Events);
  setProperty("pendingCount", pending);
  setProperty("hasPending", pending > 0);
  setProperty("todayCount", today_);
  setProperty("mode", mode_ == Mode::Alarms ? QStringLiteral("alarms") : mode_ == Mode::Events ? QStringLiteral("events") : QString());
  const AckAllImpact impact = ackAllImpact(queue_, me());
  ack_all_->setEnabled(impact.targets > 0);
  ack_all_->setToolTip(impact.targets > 0 ? QStringLiteral("확인 안 한 알람 %1건을 모두 확인합니다").arg(impact.targets)
                                          : QStringLiteral("확인할 알람이 없습니다"));
}

void AlarmConsole::refreshDetail() {
  const Alarm* a = current();
  detail_stack_->setCurrentIndex(a ? 1 : 0);
  if (!a) {
    closeLive();
    return;
  }
  const QString sev = sevId(a->severity);
  sev_chip_->setText(severitySymbol(a->severity) + QLatin1Char(' ') + severityName(a->severity));
  sev_chip_->setProperty("sev", sev);
  ui::kit::repolish(sev_chip_);
  title_->setText(typeName(a->type) + QStringLiteral(" · ") + cameraName(a->camera));
  alarm_id_->setText(a->id);
  QStringList meta{ui::kit::formatTime(a->opened_us)};
  if (a->count > 1) meta << QStringLiteral("%1회 묶음").arg(a->count);
  if (!a->rule.isEmpty()) meta << QStringLiteral("규칙 %1").arg(a->rule);
  meta << waitText(a->opened_us, now());
  meta_->setText(meta.join(QStringLiteral(" · ")));
  const QString self_user = me();
  owner_->setText(a->owner.isEmpty()
                      ? (mode_ == Mode::Events ? (a->acked ? QStringLiteral("✓ 이 관제석에서 확인함") : QStringLiteral("확인 전"))
                                               : QStringLiteral("담당자 없음"))
                  : a->owner == self_user ? QStringLiteral("내 담당")
                                          : QStringLiteral("%1 처리 중").arg(a->owner));
  live_label_->setText(QStringLiteral("라이브 · %1").arg(cameraName(a->camera)));
  replay_->setEnabled(!a->camera.isEmpty());
  if (isVisible()) openLive();
}

void AlarmConsole::refreshSide() {
  const Alarm* a = current();
  const QString self_user = me();
  const bool other = a && !a->owner.isEmpty() && a->owner != self_user;
  const bool process = a && canProcess(*a) && busy_ == 0;
  ack_->setEnabled(a && !a->acked && !other && busy_ == 0);
  ack_->setToolTip(mode_ == Mode::Events ? QStringLiteral("확인 — 이 관제석의 소리 · 깜빡임을 멈춥니다(담당자 지정은 서버 준비 중)")
                                         : QStringLiteral("확인 — 내 담당으로 둡니다"));
  take_->setEnabled(other && mode_ == Mode::Alarms && busy_ == 0);
  take_->setToolTip(mode_ == Mode::Events ? QStringLiteral("서버 준비 중 — POST /api/v1/alarms/{id}/claim")
                                          : QStringLiteral("다른 사람 담당을 내 담당으로 가져옵니다(감사 기록)"));
  bool sending = false;
  for (const Send& s : pending_)
    if (a && s.alarm.id == a->id && s.kind != Send::Kind::Claim) sending = true;
  lock_note_->setVisible(a && !process);
  lock_note_->setText(sending  ? QStringLiteral("⟳ 서버 전환이 끝나면 이 처리를 보냅니다.")
                      : other  ? QStringLiteral("%1 님이 처리 중입니다. [가져오기] 한 뒤 처리할 수 있습니다.").arg(a->owner)
                               : QStringLiteral("확인(담당)한 뒤 처리할 수 있습니다."));
  memo_->setEnabled(process);
  done_->setEnabled(process);
  false_->setEnabled(process);
  escalate_->setEnabled(process && mode_ == Mode::Alarms);
  escalate_->setToolTip(mode_ == Mode::Events ? QStringLiteral("서버 준비 중 — POST /api/v1/alarms/{id}/escalate")
                                              : QStringLiteral("상위 보고 — 조치 메모와 함께 상급자에게 넘깁니다"));
  next_->setEnabled(queue_.size() > 1);
  if (!process) false_confirm_->hide();
  // 주 버튼은 하나 — 확인 전에는 [확인], 확인 뒤에는 [조치 완료]
  // 보조 버튼은 kind 가 없다(ui/kit/buttons)
  ack_->setProperty("kind", a && !a->acked ? QVariant(QStringLiteral("primary")) : QVariant());
  done_->setProperty("kind", a && a->acked ? QVariant(QStringLiteral("primary")) : QVariant());
  ui::kit::repolish(ack_);
  ui::kit::repolish(done_);
  const QString memo = a ? QString(memos_.count(a->id) ? memos_.at(a->id) : QString()) : QString();
  if (memo_->toPlainText() != memo) {
    const QSignalBlocker block(memo_);
    memo_->setPlainText(memo);
  }
  if (memoValid(memo)) memo_error_->hide();
}

void AlarmConsole::refreshBlink() {
  bool any = false;
  for (QFrame* row : row_widgets_) {
    const bool unacked = !row->property("acked").toBool();
    any = any || unacked;
    const bool flash = blink_on_ && unacked && blink_phase_;
    if (row->property("flash").toBool() == flash) continue;
    row->setProperty("flash", flash);
    ui::kit::repolish(row);
  }
  setProperty("blinking", blink_on_ && any);
}

bool AlarmConsole::soundActive() const {
  if (!sound_on_) return false;
  return std::any_of(queue_.begin(), queue_.end(),
                     [](const Alarm& a) { return !a.acked && severityOf(a.severity) == Severity::Critical; });
}

bool AlarmConsole::blinking() const {
  return blink_on_ && std::any_of(queue_.begin(), queue_.end(), [](const Alarm& a) { return !a.acked; });
}

void AlarmConsole::tickSound() {
  setProperty("alarmSound", soundActive());
  if (!soundActive()) return;
  QApplication::beep();
  ++sounds_;
}

void AlarmConsole::setSoundEnabled(bool on) {
  if (sound_on_ == on) return;
  sound_on_ = on;
  sound_->setChecked(on);
  setProperty("alarmSound", soundActive());
  saveSettings();
}

void AlarmConsole::setBlinkEnabled(bool on) {
  if (blink_on_ == on) return;
  blink_on_ = on;
  blink_->setChecked(on);
  refreshBlink();
  saveSettings();
}

void AlarmConsole::saveSettings() const {
  if (deps_.settings_path.isEmpty()) return;
  QSettings ini(deps_.settings_path, QSettings::IniFormat);
  ini.setValue(QStringLiteral("alarm/sound"), sound_on_);
  ini.setValue(QStringLiteral("alarm/blink"), blink_on_);
}

// ---------------------------------------------------------------- 고르기

void AlarmConsole::select(const QString& id) {
  if (!find(id)) return;
  selected_ = id;
  false_ask_ = false;
  memo_error_->hide();
  for (QFrame* row : row_widgets_) {
    row->setProperty("selected", row->property("alarmId").toString() == id);
    ui::kit::repolish(row);
  }
  refreshDetail();
  refreshSide();
}

void AlarmConsole::selectNext() {
  if (queue_.isEmpty()) return;
  qsizetype i = 0;
  for (; i < queue_.size(); ++i)
    if (queue_[i].id == selected_) break;
  select(queue_[(i + 1) % queue_.size()].id);
}

void AlarmConsole::focusAlarm(const QString& alarm_id, const QString& event_id, const QString& camera) {
  pending_focus_ = Focus{alarm_id, event_id, camera};
  applyPendingFocus();
}

void AlarmConsole::applyPendingFocus() {
  if (!pending_focus_ || mode_ == Mode::Unknown) return;
  const Focus f = *pending_focus_;
  pending_focus_.reset();
  const Alarm* hit = nullptr;
  auto pick = [&](auto pred) {
    if (hit) return;
    for (const Alarm& a : queue_)
      if (pred(a)) {
        hit = &a;
        return;
      }
  };
  if (!f.alarm.isEmpty()) pick([&](const Alarm& a) { return a.id == f.alarm || a.event_ids.contains(f.alarm); });
  if (!f.event.isEmpty()) pick([&](const Alarm& a) { return a.event_id == f.event || a.event_ids.contains(f.event); });
  if (!f.camera.isEmpty()) pick([&](const Alarm& a) { return a.camera == f.camera; });
  if (!hit) return;
  select(hit->id);
  if (memo_->isEnabled()) memo_->setFocus(Qt::OtherFocusReason);
}

// ---------------------------------------------------------------- 확인 · 처리

void AlarmConsole::acknowledge() {
  const Alarm* a = current();
  if (!a || a->acked || (!a->owner.isEmpty() && a->owner != me())) return;
  send({Send::Kind::Claim, *a, {}});
}

void AlarmConsole::takeOver() {
  const Alarm* a = current();
  if (!a || mode_ != Mode::Alarms || a->owner.isEmpty() || a->owner == me()) return;
  send({Send::Kind::Claim, *a, {}});
}

QDialog* AlarmConsole::askAckAll() {
  const AckAllImpact impact = ackAllImpact(queue_, me());
  if (impact.targets == 0) return nullptr;
  auto* dlg = new ui::kit::DangerConfirm(QStringLiteral("알람 모두 확인"), ackAllImpactText(impact), QStringLiteral("모두 확인"),
                                         QStringLiteral("모두 확인"), this);
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  connect(dlg, &QDialog::accepted, this, [this, dlg] { ackAll(dlg->reason()); });
  dlg->open();
  return dlg;
}

void AlarmConsole::ackAll(const QString& reason) {
  const QString self_user = me();
  QList<Alarm> targets;
  for (const Alarm& a : queue_)
    if (!a.acked && (a.owner.isEmpty() || a.owner == self_user)) targets << a;
  for (const Alarm& a : targets) send({Send::Kind::Claim, a, reason});
}

void AlarmConsole::askFalseAlarm() {
  const Alarm* a = current();
  if (!a || !canProcess(*a)) return;
  if (!memoValid(memo_->toPlainText())) {
    memo_error_->show();
    return;
  }
  false_ask_ = true;
  false_confirm_->show();
}

bool AlarmConsole::closeSelected(Close how) {
  const Alarm* a = current();
  if (!a || !canProcess(*a) || busy_ > 0) return false;
  const QString memo = memo_->toPlainText().trimmed();
  if (!memoValid(memo)) {
    memo_error_->show();
    memo_->setFocus(Qt::OtherFocusReason);
    return false;
  }
  const Send::Kind kind = how == Close::Done ? Send::Kind::Done : how == Close::FalseAlarm ? Send::Kind::FalseAlarm : Send::Kind::Escalate;
  if (kind == Send::Kind::Escalate && mode_ != Mode::Alarms) return false;
  send({kind, *a, memo});
  return true;
}

void AlarmConsole::send(Send s) {
  if (!deps_.rest) return;
  const bool online = !deps_.session || deps_.session->state() == net::SessionManager::State::Online;
  if (switching_ || !online) {
    // 서버 전환 중 — 지우지 않고 모았다가 다시 로그인되면 보낸다. 확인은 이 화면에서 먼저 반영한다.
    pending_ << s;
    if (s.kind == Send::Kind::Claim)
      if (Alarm* a = find(s.alarm.id)) {
        a->acked = true;
        if (mode_ == Mode::Alarms) a->owner = me();
      }
    setSaveState(QStringLiteral("pending"), QStringLiteral("⟳ 전환 뒤 보냄 %1건").arg(pending_.size()));
    rebuildRows();
    refreshHead();
    refreshDetail();
    refreshSide();
    return;
  }

  if (mode_ == Mode::Events) {
    if (s.kind == Send::Kind::Claim) {  // 대체 모드의 확인은 이 관제석에서만
      finish(s);
      return;
    }
    // 묶음의 이벤트를 모두 확인한다(오경보는 메모 앞에 표시) — 하나라도 실패하면 실패로 본다(다시 확인해도 괜찮다)
    const QString memo = s.kind == Send::Kind::FalseAlarm ? QStringLiteral("[오경보] ") + s.memo : s.memo;
    const QStringList ids = s.alarm.event_ids.isEmpty() ? QStringList{s.alarm.id} : s.alarm.event_ids;
    ++busy_;
    setSaveState(QStringLiteral("saving"), QStringLiteral("저장 중…"));
    refreshSide();
    auto left = std::make_shared<int>(static_cast<int>(ids.size()));
    auto fail = std::make_shared<std::optional<net::ApiResult>>();
    QPointer<AlarmConsole> self(this);
    for (const QString& id : ids)
      deps_.rest->post(QStringLiteral("/api/v1/events/%1/ack").arg(id), {{"memo", ss(memo)}}, [self, s, left, fail](net::ApiResult r) {
        if (!r.ok && !*fail) *fail = r;
        if (--*left > 0 || !self) return;
        --self->busy_;
        if (*fail)
          self->failed(s, **fail);
        else
          self->finish(s);
      });
    return;
  }

  QString path;
  json body = json::object();
  switch (s.kind) {
    case Send::Kind::Claim:
      path = QStringLiteral("/api/v1/alarms/%1/claim").arg(s.alarm.id);
      if (!s.memo.isEmpty()) body["reason"] = ss(s.memo);  // 모두 확인의 사유(서버 감사)
      break;
    case Send::Kind::Done:
      path = QStringLiteral("/api/v1/alarms/%1/resolve").arg(s.alarm.id);
      body["memo"] = ss(s.memo);
      break;
    case Send::Kind::FalseAlarm:
      path = QStringLiteral("/api/v1/alarms/%1/resolve").arg(s.alarm.id);
      body["memo"] = ss(s.memo);
      body["result"] = "false_alarm";
      break;
    case Send::Kind::Escalate:
      path = QStringLiteral("/api/v1/alarms/%1/escalate").arg(s.alarm.id);
      body["memo"] = ss(s.memo);
      break;
  }
  ++busy_;
  setSaveState(QStringLiteral("saving"), QStringLiteral("저장 중…"));
  refreshSide();
  QPointer<AlarmConsole> self(this);
  deps_.rest->post(path, body, [self, s](net::ApiResult r) {
    if (!self) return;
    --self->busy_;
    if (!r.ok) {
      self->failed(s, r);
      return;
    }
    Send done = s;
    if (auto a = alarmFromJson(r.body)) done.alarm = *a;  // 서버가 바뀐 알람 행을 돌려주면 그것으로
    self->finish(done);
  });
}

void AlarmConsole::finish(const Send& s) {
  fail_.reset();
  fail_band_->hide();
  const QString self_user = me();
  switch (s.kind) {
    case Send::Kind::Claim:
      if (Alarm* a = find(s.alarm.id)) {
        a->acked = true;
        if (mode_ == Mode::Alarms) {
          a->owner = s.alarm.owner.isEmpty() || s.alarm.owner == a->owner ? self_user : s.alarm.owner;
          a->state = QStringLiteral("claimed");
        }
      }
      setSaveState(QStringLiteral("acked"), QStringLiteral("확인됨 · %1").arg(ui::kit::formatTime(now(), ui::kit::TimeFormat::Time)));
      break;
    case Send::Kind::Escalate:
      if (Alarm* a = find(s.alarm.id)) {
        a->state = QStringLiteral("escalated");
        a->owner.clear();
      }
      memos_.erase(s.alarm.id);
      setSaveState(QStringLiteral("saved"), QStringLiteral("상위 보고함 · %1").arg(ui::kit::formatTime(now(), ui::kit::TimeFormat::Time)));
      ui::kit::Toast::post(this, QStringLiteral("⇧ %1 — 상위 보고했습니다").arg(typeName(s.alarm.type)));
      break;
    case Send::Kind::Done:
    case Send::Kind::FalseAlarm: {
      const bool was_selected = s.alarm.id == selected_;
      qsizetype at = 0;
      for (; at < queue_.size(); ++at)
        if (queue_[at].id == s.alarm.id) break;
      if (at < queue_.size()) queue_.removeAt(at);
      memos_.erase(s.alarm.id);
      ++today_;
      if (was_selected) selected_ = queue_.isEmpty() ? QString() : queue_[std::min(at, queue_.size() - 1)].id;
      const QString result = s.kind == Send::Kind::Done ? QStringLiteral("조치 완료") : QStringLiteral("오경보");
      setSaveState(QStringLiteral("saved"), QStringLiteral("%1 · %2").arg(result, ui::kit::formatTime(now(), ui::kit::TimeFormat::Time)));
      ui::kit::Toast::post(this, QStringLiteral("✓ %1 · %2 — %3로 닫았습니다").arg(typeName(s.alarm.type), cameraName(s.alarm.camera), result));
      break;
    }
  }
  rebuildRows();
  refreshHead();
  refreshDetail();
  refreshSide();
  setProperty("alarmSound", soundActive());
}

void AlarmConsole::failed(const Send& s, const net::ApiResult& r) {
  if (r.error.http_status == 0 || r.error.code == QLatin1String("offline")) {
    // 연결이 끊겼다(서버 전환) — 다시 로그인되면 보낸다
    pending_ << s;
    setSaveState(QStringLiteral("pending"), QStringLiteral("⟳ 전환 뒤 보냄 %1건").arg(pending_.size()));
    refreshSide();
    return;
  }
  QString why;
  switch (ui::kit::classifyProbe(r)) {
    case ui::kit::Probe::NoPermission: why = ui::kit::permissionTooltip(QStringLiteral("EVENT")); break;
    case ui::kit::Probe::ServerPending:
      why = QStringLiteral("서버 준비 중 — %1")
                .arg(mode_ == Mode::Events ? QStringLiteral("POST /api/v1/events/{id}/ack") : QStringLiteral("POST /api/v1/alarms/{id}/…"));
      break;
    default: why = r.error.message.isEmpty() ? r.error.code : r.error.message; break;
  }
  fail_ = s;
  fail_text_->setText(QStringLiteral("⚠ 저장 안 됨 · %1").arg(why));
  fail_band_->show();
  setSaveState(QStringLiteral("failed"), QStringLiteral("⚠ 저장 안 됨"));
  refreshSide();
}

void AlarmConsole::setSaveState(const QString& state, const QString& text) {
  save_status_->setProperty("saveState", state);
  save_status_->setText(text);
}

void AlarmConsole::setSwitching(bool on) {
  if (switching_ == on && receiving_ == !on) return;
  switching_ = on;
  receiving_ = !on;
  if (on) stalled_.start();
  refreshHead();
  refreshSide();
}

void AlarmConsole::onSessionRestored() {
  setSwitching(false);
  flushPending();
  reload();
}

void AlarmConsole::flushPending() {
  const QList<Send> list = pending_;
  pending_.clear();
  if (list.isEmpty()) return;
  setSaveState(QStringLiteral("idle"), QString());
  for (const Send& s : list) send(s);
}

// ---------------------------------------------------------------- 처리 내역

void AlarmConsole::showHistory(bool on) {
  left_stack_->setCurrentIndex(on ? 1 : 0);
  tab_queue_->setChecked(!on);
  tab_history_->setChecked(on);
  if (on && history_.isEmpty()) searchHistory();
}

void AlarmConsole::searchHistory() {
  if (!deps_.rest) return;
  HistoryFilter f;
  f.range = static_cast<HistoryFilter::Range>(std::clamp(hist_range_->currentIndex(), 0, 2));
  f.state = hist_state_->currentData().toString();
  f.text = hist_text_->text();
  const qint64 t = now();
  const auto [from, to] =
      historyRange(f, t, QDateTime::fromMSecsSinceEpoch(t / 1000).date().startOfDay().toMSecsSinceEpoch() * 1000);
  hist_view_->showLoading();
  const bool alarms = mode_ != Mode::Events;
  const QString path = alarms ? QStringLiteral("/api/v1/alarms?state=resolved,false_alarm,escalated&from=%1&to=%2").arg(from).arg(to)
                              : QStringLiteral("/api/v1/events?acked=true&from=%1&to=%2&limit=1000").arg(from).arg(to);
  QPointer<AlarmConsole> self(this);
  deps_.rest->get(path, [self, f, alarms](net::ApiResult r) {
    if (!self) return;
    const QStringList endpoints = alarms ? QStringList{kAlarms} : QStringList{kEvents};
    if (!ui::kit::applyProbe(self->hist_view_, ui::kit::classifyProbe(r), r, endpoints, QStringLiteral("EVENT"))) return;
    QList<Alarm> rows;
    for (const Alarm& a : alarms ? alarmsFromJson(r.body) : historyFromEvents(r.body))
      if ((!alarms || isClosed(a) || a.state == QLatin1String("escalated")) && matchesHistory(a, f, self->cameraName(a.camera)))
        rows << a;
    std::stable_sort(rows.begin(), rows.end(), [](const Alarm& a, const Alarm& b) {
      return std::max(a.closed_us, a.opened_us) > std::max(b.closed_us, b.opened_us);
    });
    self->history_ = rows;
    self->hist_list_->clear();
    for (const Alarm& a : rows) {
      QStringList parts{ui::kit::formatTime(a.closed_us > 0 ? a.closed_us : a.opened_us), resultName(a.state),
                        severitySymbol(a.severity) + QLatin1Char(' ') + typeName(a.type), self->cameraName(a.camera)};
      if (!a.owner.isEmpty()) parts << a.owner;
      if (!a.memo.isEmpty()) parts << a.memo;
      auto* item = new QListWidgetItem(parts.join(QStringLiteral(" · ")), self->hist_list_);
      item->setData(Qt::UserRole, a.camera);
      item->setData(Qt::UserRole + 1, a.opened_us);
    }
    self->hist_count_->setText(QStringLiteral("%1건").arg(rows.size()));
    if (rows.isEmpty())
      self->hist_view_->showEmpty(QStringLiteral("조건에 맞는 처리 내역이 없습니다"), QStringLiteral("기간을 넓히거나 검색어를 지웁니다"));
    else
      self->hist_view_->showReady();
  });
}

// ---------------------------------------------------------------- 라이브 미리보기

void AlarmConsole::openLive() {
  const Alarm* a = current();
  const QString camera = a ? a->camera : QString();
  if (camera == live_camera_ && (live_handle_ || !deps_.live)) return;
  closeLive();
  live_camera_ = camera;
  if (camera.isEmpty()) return;
  if (!deps_.live) {
    stage_note_->setText(QStringLiteral("영상 없음"));
    return;
  }
  const QSize px = (stage_->size().expandedTo(QSize(320, 180))) * devicePixelRatioF();
  live_handle_ = deps_.live->open(camera, px, this);
  video_->setPipeline(live_handle_ ? live_handle_->pipeline() : nullptr);
  video_->setVisible(!live_handle_.isNull());
  stage_note_->setVisible(live_handle_.isNull());
  stage_note_->setText(live_handle_ ? QString() : QStringLiteral("영상을 열지 못했습니다"));
}

void AlarmConsole::closeLive() {
  live_camera_.clear();
  if (!live_handle_) return;
  video_->setPipeline(nullptr);
  video_->hide();
  stage_note_->show();
  if (deps_.live) deps_.live->close(live_handle_);
  live_handle_->deleteLater();
  live_handle_ = nullptr;
}

void AlarmConsole::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  openLive();
}

void AlarmConsole::hideEvent(QHideEvent* event) {
  QWidget::hideEvent(event);
  closeLive();  // 창을 닫으면(숨기면) 영상 연결을 놓는다
}

void AlarmConsole::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  if (live_handle_ && deps_.live) deps_.live->resize(live_handle_, stage_->size() * devicePixelRatioF());
}

}  // namespace nvr::client::screens::alarm
