#include "screens/alarm/alarm_console.h"

#include <algorithm>
#include <memory>
#include <utility>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSet>
#include <QSettings>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QSysInfo>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "gridview/live_source.h"
#include "layout/layout_model.h"
#include "screens/alarm/alarm_replay.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "net/sse_client.h"
#include "screens/alarm/alarm_widgets.h"
#include "ui/app_bar.h"
#include "ui/help_button.h"
#include "ui/icons.h"
#include "ui/kit/buttons.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/format_time.h"
#include "ui/kit/require_permission.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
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
constexpr int kMemoMax = 1000;  // 서버 메모 상한(6526 bad_request{field:memo, max:1000})
constexpr int kSideWidth = 280;  // 캔버스 왼쪽 · 오른쪽 패널(flex-basis 280)

QString sevId(int severity) {
  switch (severityOf(severity)) {
    case Severity::Critical: return QStringLiteral("critical");
    case Severity::High: return QStringLiteral("high");
    default: return QStringLiteral("normal");
  }
}
// 심각도 기호(SVG) · 글자 색 토큰 — ◆ 심각 rect · ▲ 높음 evt · ● 보통 ac(디자인 시스템 3절)
QString sevIcon(int severity) {
  switch (severityOf(severity)) {
    case Severity::Critical: return QStringLiteral("diamond-fill");
    case Severity::High: return QStringLiteral("triangle-fill");
    default: return QStringLiteral("dot");  // 캔버스 ● 보통 — 채운 원(글리프가 아니라 직접 그린다)
  }
}
QString sevToken(int severity) {
  switch (severityOf(severity)) {
    case Severity::Critical: return QStringLiteral("rect");
    case Severity::High: return QStringLiteral("evt");
    default: return QStringLiteral("ac");
  }
}

QLabel* label(const QString& text, QWidget* parent, int px = m::kTextSm, QFont::Weight w = QFont::Normal) {
  auto* l = new QLabel(text, parent);
  l->setFont(ui::uiFont(px, w));
  return l;
}

QLabel* chip(const QString& name, QWidget* parent, const QString& tone = {}) {
  auto* l = label(QString(), parent, m::kTextXs);
  l->setObjectName(name);
  l->setProperty("role", QStringLiteral("chip"));
  if (!tone.isEmpty()) l->setProperty("tone", tone);
  l->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  QFont f = l->font();
  ui::setTabularNumbers(f);
  l->setFont(f);
  return l;
}

// 캔버스 .ph — 패널 제목 줄(제목 · 보조 글자 · 오른쪽 끝 ?)
QFrame* panelHead(const QString& name, const QString& title, QWidget* parent, QLabel** count = nullptr) {
  auto* head = new QFrame(parent);
  head->setObjectName(name);
  head->setProperty("ph", true);
  auto* row = new QHBoxLayout(head);
  row->setContentsMargins(m::kSpaceLg, m::kSpaceMd + m::kSpace2xs, m::kSpaceLg, m::kSpaceMd + m::kSpace2xs);
  row->setSpacing(m::kSpaceMd);
  row->addWidget(label(title, head, m::kTextBody, QFont::DemiBold));
  if (count) {
    *count = label(QString(), head, m::kTextSm);
    (*count)->setProperty("role", QStringLiteral("muted"));
    row->addWidget(*count);
  }
  row->addStretch(1);
  return head;
}

void addHelp(QFrame* head, const QString& title, const QString& body, const QString& detail) {
  static_cast<QHBoxLayout*>(head->layout())->addWidget(new ui::HelpButton(title, body, detail, head));
}

QFrame* card(const QString& name, QWidget* parent) {
  auto* c = new QFrame(parent);
  c->setObjectName(name);
  c->setProperty("card", true);
  return c;
}

// 영상 고정색(v*)은 테마 템플릿에 없어 미리 바꿔 둔다(테마와 무관한 값)
QString videoTokens(QString tpl) {
  for (const QString& t : ui::videoTokenNames()) {
    const QColor c = ui::videoColor(t);
    const QString css = c.alpha() == 255 ? c.name()
                                         : QStringLiteral("rgba(%1,%2,%3,%4)").arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alphaF(), 0, 'f', 2);
    tpl.replace(QStringLiteral("{{%1}}").arg(t), css);
  }
  return tpl;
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

// 두 영상 칸(16:9)을 나란히 — 너비에 맞춰 높이를 정한다
class AspectRow : public QWidget {
 public:
  using QWidget::QWidget;

 protected:
  void resizeEvent(QResizeEvent* e) override {
    QWidget::resizeEvent(e);
    const int pane = (width() - m::kSpaceMd) / 2;
    const int h = std::max(120, pane * 9 / 16);
    if (height() != h) setFixedHeight(h);
  }
};

QPushButton* smallButton(const QString& text, QWidget* parent) {
  auto* b = ui::kit::secondaryButton(text, parent);
  ui::kit::setButtonSmall(b);
  return b;
}

}  // namespace

AlarmConsole::AlarmConsole(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S16"));
  setAttribute(Qt::WA_StyledBackground);
  if (!deps_.settings_path.isEmpty()) {
    QSettings ini(deps_.settings_path, QSettings::IniFormat);
    sound_on_ = ini.value(QStringLiteral("alarm/sound"), true).toBool();
    blink_on_ = ini.value(QStringLiteral("alarm/blink"), true).toBool();
    mon_on_ = ini.value(QStringLiteral("alarm/monitor_on"), true).toBool();
  }
  replay_player_ = new AlarmReplay(deps_.replay_endpoint ? AlarmReplay::EndpointFn(deps_.replay_endpoint)
                                                         : AlarmReplay::sessionEndpoint(deps_.session),
                                   this);
  connect(replay_player_, &AlarmReplay::stateChanged, this, &AlarmConsole::refreshReplay);

  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  if (deps_.app_bar) {
    // 캔버스 맨 위 AppBar(공용 부품을 쓰기만 한다) — 테마(setTheme) · 작업 공간 · 메뉴는 AppBar 가, 사용자 메뉴의
    // 교대 인계 · 로그아웃은 이 콘솔이(담당이 남았으면 인계 먼저 — S16-06).
    app_bar_ = new ui::AppBar(this);
    app_bar_->setObjectName(QStringLiteral("S16-appbar"));
    app_bar_->setUser(me());
    QAction* ho = app_bar_->userMenu()->addAction(QStringLiteral("교대 인계"));
    ho->setObjectName(QStringLiteral("S16-user-handover"));
    connect(ho, &QAction::triggered, this, &AlarmConsole::focusHandover);
    QAction* out = app_bar_->userMenu()->addAction(QStringLiteral("로그아웃"));
    out->setObjectName(QStringLiteral("S16-user-logout"));
    connect(out, &QAction::triggered, this, &AlarmConsole::requestLogout);
    col->addWidget(app_bar_);
  }
  col->addWidget(buildHead());
  col->addWidget(buildToast());

  auto* body = new QWidget;
  auto* row = new QHBoxLayout(body);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(0);
  QWidget* queue = buildQueue();
  queue->setFixedWidth(kSideWidth);
  row->addWidget(queue);
  row->addWidget(buildCenter(), 1);
  QWidget* side = buildSide();
  side->setFixedWidth(kSideWidth);
  row->addWidget(side);
  state_ = new ui::kit::ScreenState(body, this);
  state_->setObjectName(QStringLiteral("S16-state"));
  connect(state_, &ui::kit::ScreenState::retryRequested, this, &AlarmConsole::reload);
  col->addWidget(state_, 1);

  ui::kit::setThemedStyle(
      this, videoTokens(QStringLiteral(
                "#S16 { background: {{bg}}; }"
                " #S16-00 { background: {{bb}}; border-bottom: 1px solid {{bl}}; }"
                " #S16-00-title { color: {{tx}}; }"
                " #S16-toast { background: {{okb}}; border-bottom: 1px solid {{ln}}; }"
                " #S16-toast QLabel { color: {{okt}}; }"
                " QLabel[role=\"chip\"], QWidget[role=\"chip\"] { color: {{tx2}}; border: 1px solid {{ln2}}; border-radius: 9px; padding: 1px 8px; }"
                " QLabel[role=\"chip\"][tone=\"danger\"] { color: {{rect}}; border-color: {{bl}}; }"
                " QLabel[role=\"chip\"][tone=\"on\"] { color: {{act}}; background: {{acb}}; border-color: {{ac}}; }"
                " QWidget[role=\"chip\"] QLabel { border: none; padding: 0; }"
                " #S16-00-live QLabel[receiving=\"true\"] { color: {{okt}}; }"
                " #S16-00-live QLabel[receiving=\"false\"] { color: {{rect}}; }"
                " #S16-00-switching QLabel { color: {{evt}}; }"
                " #S16-01, #S16-side { background: {{pn}}; }"
                " #S16-01 { border-right: 1px solid {{ln}}; }"
                " #S16-side { border-left: 1px solid {{ln}}; }"
                // 캔버스 .ph · 구역 아래 선(border-bottom ln). 테두리 네 변을 먼저 정해야 QFrame 에 아래 선만 그려진다.
                " QFrame[ph=\"true\"] { border: none; border-bottom: 1px solid {{ln}}; }"
                " QFrame[ph=\"true\"][last=\"true\"] { border: none; }"
                " QFrame[section=\"true\"] { border: none; border-bottom: 1px solid {{ln}}; }"
                " #S16-01-rows, #S16-01-empty { background: {{pn}}; }"
                " QLabel[role=\"muted\"] { color: {{tx3}}; }"
                " QLabel[role=\"sub\"] { color: {{tx2}}; }"
                " QLabel[role=\"esc\"] { color: {{evt}}; }"
                " QLabel[role=\"required\"], QLabel[role=\"error\"] { color: {{rect}}; }"
                " QLabel[role=\"ok\"] { color: {{okt}}; }"
                " QWidget[sev=\"critical\"] QLabel#symText { color: {{rect}}; }"
                " QWidget[sev=\"high\"] QLabel#symText { color: {{evt}}; }"
                " QWidget[sev=\"normal\"] QLabel#symText { color: {{ac}}; }"
                " #S16-02-sev { border-radius: 10px; border: 1px solid {{ln2}}; }"
                " #S16-02-sev[sev=\"critical\"] { background: {{bb}}; border-color: {{bl}}; }"
                " #S16-02-sev[sev=\"high\"] { background: {{wb}}; border-color: {{wl}}; }"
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
                " #S16-02-empty { background: {{pn}}; border: 1px dashed {{ln3}}; border-radius: 8px; }"
                " QFrame[card=\"true\"] { background: {{pn}}; border: 1px solid {{ln}}; border-radius: 8px; }"
                " QFrame[card=\"true\"] QFrame[ph=\"true\"] { border: none; border-bottom: 1px solid {{ln}}; border-radius: 0; }"
                " #S16-02-replay { background: {{vbg}}; border: 3px double {{vrecl}}; border-radius: 4px; text-align: left; padding: 0; }"
                " #S16-02-replay:hover { border-color: {{vrecl}}; }"
                " #S16-02-stage { background: {{vbg}}; border: 1px solid {{vov}}; border-radius: 4px; }"
                " QFrame[overlay=\"true\"], QLabel[overlay=\"true\"] { background: {{vov}}; border-radius: 3px; }"
                " QFrame[overlay=\"true\"] QLabel, QLabel[overlay=\"true\"] { color: {{vtx}}; }"
                " QFrame[overlay=\"true\"] QWidget[sev] QLabel#symText { color: {{vrec}}; }"
                " #S16-02-video-note, #S16-02-replay-note { color: {{vtx3}}; }"
                " #S16-06-logout { background: {{wb}}; border: 1px solid {{wl}}; border-radius: 6px; }"
                " #S16-06-logout QLabel#symText { color: {{evt}}; font-weight: 400; }"
                " QPushButton[on=\"true\"] { background: {{acb}}; border-color: {{ac}}; color: {{act}}; font-weight: 600; }"
                " #S16-04-memo-error QLabel#symText { color: {{rect}}; font-weight: 400; }"
                " #S16-04-fail-text { color: {{rect}}; }"
                " #S16-04-fail, #S16-04-false-confirm, #S16-06-confirm { background: {{wb}}; border: 1px solid {{wl}}; border-radius: 6px; }"
                " #S16-04-false-confirm QLabel#symText, #S16-06-confirm QLabel#symText { color: {{evt}}; }"
                " #S16-04-lock { color: {{tx3}}; }"
                " #S16-05-seg { background: {{bg}}; border: 1px solid {{ln2}}; border-radius: 6px; }"
                " #S16-05-seg QPushButton { background: transparent; border: none; color: {{tx3}}; border-radius: 4px; }"
                " #S16-05-seg QPushButton:checked { background: {{acb}}; color: {{act}}; font-weight: 600; }"
                " #S16-05-arrange { background: transparent; border: none; color: {{ac}}; text-decoration: underline; padding: 0; text-align: left; }"
                " #S16-06-error { color: {{rect}}; }"
                // 캔버스 .in — bg 바탕 · ln3 테두리 · 모서리 6 · 안쪽 7/9(메모 오류면 rec 테두리)
                " #S16-04-memo, #S16-06-memo, #S16-06-to { background: {{bg}}; color: {{tx}}; border: 1px solid {{ln3}};"
                " border-radius: 6px; padding: 4px 6px; }"
                " #S16-04-memo[state=\"error\"] { border-color: {{rec}}; }"
                " #S16-06-to { padding: 4px 8px; }"
                " #S16-06-done QLabel#symText { color: {{okt}}; font-weight: 400; }")));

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
    live_clock_->setText(ui::kit::formatTime(now(), ui::kit::TimeFormat::Time));
    // 대기 시간은 10초마다 다시 그린다(1초마다 행을 새로 만들지 않는다)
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
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] {
    sound_->setIcon(speakerIcon(sound_on_));
    setProperty("theme", ui::ThemeManager::instance().theme() == ui::Theme::Dark ? QStringLiteral("dark") : QStringLiteral("light"));
  });
  setProperty("theme", ui::ThemeManager::instance().theme() == ui::Theme::Dark ? QStringLiteral("dark") : QStringLiteral("light"));
  if (deps_.model) connect(deps_.model, &layout::LayoutModel::changed, this, &AlarmConsole::refreshHead);
  // 순환 재개 30초(S2-06)는 마지막 입력부터 센다 — 이 앱 어디서든 키 · 마우스 입력
  qApp->installEventFilter(this);
  // 알람 모니터(S3-05)가 빠지거나 다시 꽂히면 표시를 바꾼다
  connect(qApp, &QGuiApplication::screenAdded, this, &AlarmConsole::refreshSide);
  connect(qApp, &QGuiApplication::screenRemoved, this, &AlarmConsole::refreshSide);

  if (deps_.session) {
    connect(deps_.session, &net::SessionManager::stateChanged, this, [this](net::SessionManager::State s) {
      using S = net::SessionManager::State;
      setSwitching(s == S::Reconnecting);
      if (s == S::LoggedOut || s == S::LoggingIn) setReceiving(false);  // 실시간 수신 없음(대기열 정지)
      if (s == S::LoggedOut) {
        // 앞 사용자의 대기열 · 오늘 처리 수를 곧바로 비운다(다시 받기까지 남지 않게) — 늦게 온 대기열 응답도 버린다(spare 26)
        ++generation_;
        loading_ = false;
        queue_.clear();
        selected_.clear();
        today_ = 0;
        rebuildRows();
        refreshHead();
        refreshCenter();
        refreshSide();
      }
      if (s == S::Online && !switching_) setReceiving(true);
    });
    connect(deps_.session, &net::SessionManager::loggedIn, this, [this] {
      if (app_bar_) app_bar_->setUser(me());
    });
    connect(deps_.session, &net::SessionManager::sessionRestored, this, &AlarmConsole::onSessionRestored);
    connect(deps_.session, &net::SessionManager::sseEvent, this, &AlarmConsole::handleSse);
    // 죽은 Active 장애 조치는 새 노드가 SSE failover 를 다시 보내지 않는다 — 서버가 바뀐 것으로도 안내한다(spare 27)
    connect(deps_.session, &net::SessionManager::failedOver, this, &AlarmConsole::showFailoverNotice);
    setSwitching(deps_.session->state() == net::SessionManager::State::Reconnecting);
  }

  refreshHead();
  refreshCenter();
  refreshSide();
  loadCameras();
  loadUsers();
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

QString AlarmConsole::cameraPlace(const QString& id) const {
  auto it = camera_places_.find(id);
  return it != camera_places_.end() ? it->second : QString();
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

bool AlarmConsole::isMine(const Alarm& a) const {
  if (mode_ == Mode::Events) return a.acked;
  return !a.owner.isEmpty() && a.owner == me();
}

bool AlarmConsole::canProcess(const Alarm& a) const {
  for (const Send& s : pending_)
    if (s.alarm.id == a.id && s.kind != Send::Kind::Claim) return false;  // 이미 보낼 처리가 있다
  return isMine(a);
}

// ---------------------------------------------------------------- 만들기

QWidget* AlarmConsole::buildHead() {
  auto* head = new QWidget(this);
  head->setObjectName(QStringLiteral("S16-00"));
  head->setAttribute(Qt::WA_StyledBackground);
  auto* row = new QHBoxLayout(head);
  row->setContentsMargins(m::kSpaceLg, m::kSpaceSm, m::kSpaceLg, m::kSpaceSm);
  row->setSpacing(m::kSpaceMd + m::kSpace2xs);
  auto* title = new SymLabel(QStringLiteral("diamond-fill"), QStringLiteral("rect"), QStringLiteral("알람 콘솔"), m::kTextMd, head,
                             m::kIconXs);
  title->setObjectName(QStringLiteral("S16-00-title"));
  row->addWidget(title);
  pending_n_ = chip(QStringLiteral("S16-00-pending"), head, QStringLiteral("danger"));
  mine_n_ = chip(QStringLiteral("S16-00-mine"), head);
  today_n_ = chip(QStringLiteral("S16-00-today"), head);
  row->addWidget(pending_n_);
  row->addWidget(mine_n_);
  row->addWidget(today_n_);
  live_ = new SymLabel(QStringLiteral("record-fill"), QStringLiteral("okt"), QString(), m::kTextXs, head, m::kIconXs);
  live_->setObjectName(QStringLiteral("S16-00-live"));
  live_->setProperty("role", QStringLiteral("chip"));
  live_->setAttribute(Qt::WA_StyledBackground);
  live_->textLabel()->setFont(ui::uiFont(m::kTextXs));
  live_->layout()->setContentsMargins(m::kSpaceMd, 1, m::kSpaceMd, 1);
  live_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  row->addWidget(live_);
  switching_badge_ = new SymLabel(QStringLiteral("arrows-clockwise"), QStringLiteral("evt"), QStringLiteral("전환 중"), m::kTextXs, head);
  switching_badge_->setObjectName(QStringLiteral("S16-00-switching"));
  switching_badge_->setToolTip(QStringLiteral("서버 전환 중 — 담당 · 메모는 다시 로그인한 뒤 보냅니다"));
  switching_badge_->hide();
  row->addWidget(switching_badge_);
  mode_chip_ = chip(QStringLiteral("S16-00-mode"), head);
  mode_chip_->setText(QStringLiteral("이벤트 대체"));
  mode_chip_->setToolTip(QStringLiteral("서버 준비 중 — GET /api/v1/alarms · POST /api/v1/alarms/{id}/claim · resolve · escalate. "
                                        "지금은 확인 안 한 이벤트를 알람처럼 보입니다(담당자 · 상위 보고 없음)."));
  mode_chip_->hide();
  row->addWidget(mode_chip_);
  row->addWidget(new ui::HelpButton(
      QStringLiteral("S16-00 머리 · 알람 콘솔"),
      QStringLiteral("규칙이 알람으로 올린 건만 여기 모입니다. 담당을 잡고, 조치 메모를 남겨 닫습니다."),
      QStringLiteral("실시간 수신이 끊기면 이 줄이 '○ 수신 중단 n초' 로 바뀌고 대기열은 마지막 상태로 멈춥니다. 서버 전환 중에는 "
                     "'전환 중' 을 띄우고 담당 · 메모는 자동 재로그인 후 다시 보냅니다. 단축키: 조치 완료 F9 · 오경보 F10 · 다음 알람 F12. "
                     "● 보통(정보) 알람만 명령 팔레트의 '알람 모두 확인'(영향 범위 · 사유 · 2차 확인)으로 한꺼번에 담당합니다 — "
                     "◆ 심각 · ▲ 높음은 하나씩."),
      head));
  row->addStretch(1);
  rotation_ = chip(QStringLiteral("S16-00-rotation"), head);
  rotation_->setText(QStringLiteral("순환 멈춤"));
  row->addWidget(rotation_);
  auto* rhelp = new ui::HelpButton(
      QStringLiteral("순환 재개 조건"),
      QStringLiteral("알람이 오면 라이브 탭 순환이 멈춥니다. 미처리 심각 알람이 하나라도 있으면 다시 돌지 않습니다."),
      QStringLiteral("심각 알람이 모두 닫힌 뒤 30초 동안 입력이 없으면 순환을 재개합니다(S2-06). 높음 · 보통 알람은 순환을 막지 않습니다."),
      head);
  row->addWidget(rhelp);
  sound_ = new QToolButton(head);
  sound_->setObjectName(QStringLiteral("S16-00-sound"));
  sound_->setAutoRaise(true);
  sound_->setFixedSize(m::kControl + m::kSpace2xs, m::kControl + m::kSpace2xs);
  sound_->setIconSize(QSize(m::kIcon, m::kIcon));
  connect(sound_, &QToolButton::clicked, this, &AlarmConsole::toggleSound);
  row->addWidget(sound_);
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

QWidget* AlarmConsole::buildToast() {
  toast_band_ = new QFrame(this);
  toast_band_->setObjectName(QStringLiteral("S16-toast"));
  toast_band_->setAccessibleName(QStringLiteral("처리 알림"));
  auto* row = new QHBoxLayout(toast_band_);
  row->setContentsMargins(m::kSpaceLg, m::kSpaceSm, m::kSpaceLg, m::kSpaceSm);
  toast_label_ = new SymLabel(QStringLiteral("check-circle-fill"), QStringLiteral("okt"), QString(), m::kTextSm, toast_band_);
  toast_label_->setObjectName(QStringLiteral("S16-toast-text"));
  toast_label_->textLabel()->setTextFormat(Qt::PlainText);  // 담당자 이름 등 서버 값이 든다
  toast_label_->textLabel()->setFont(ui::uiFontF(m::kTextHelp));
  row->addWidget(toast_label_);
  row->addStretch(1);
  auto* close = new QToolButton(toast_band_);
  close->setObjectName(QStringLiteral("S16-toast-close"));
  close->setIcon(ui::themedIcon(QStringLiteral("x")));
  close->setIconSize(QSize(m::kIconXs, m::kIconXs));
  close->setFixedSize(m::kControlSmall, m::kControlSmall);
  close->setAutoRaise(true);
  close->setAccessibleName(QStringLiteral("알림 닫기"));
  close->setToolTip(QStringLiteral("알림 닫기"));
  connect(close, &QToolButton::clicked, this, &AlarmConsole::closeToast);
  row->addWidget(close);
  toast_band_->hide();
  return toast_band_;
}

QWidget* AlarmConsole::buildQueue() {
  auto* panel = new QWidget(this);
  panel->setObjectName(QStringLiteral("S16-01"));
  panel->setAttribute(Qt::WA_StyledBackground);
  auto* col = new QVBoxLayout(panel);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  QFrame* head = panelHead(QStringLiteral("S16-01-head"), QStringLiteral("대기열"), panel, &queue_n_);
  queue_n_->setObjectName(QStringLiteral("S16-01-count"));
  addHelp(head, QStringLiteral("S16-01 알람 대기열"),
          QStringLiteral("심각도 → 오래된 순으로 정렬됩니다. 같은 카메라 · 같은 유형이 60초 안에 반복되면 한 줄로 묶습니다(×N)."),
          QStringLiteral("2분 안에 아무도 담당하지 않으면 상위 근무자에게 자동 상위 보고되고 ⇧ 표시가 붙습니다. ◆ 심각 · ▲ 높음 · ● 보통. "
                         "다른 사람이 담당 중인 알람은 담당자 이름이 보이고, 가져오려면 [가져오기]로 넘겨받습니다(감사 기록)."));
  col->addWidget(head);

  queue_stack_ = new QStackedWidget(panel);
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
  queue_stack_->addWidget(scroll);

  auto* empty = new QWidget;
  empty->setObjectName(QStringLiteral("S16-01-empty"));
  auto* ecol = new QVBoxLayout(empty);
  ecol->setContentsMargins(m::kSpaceXl, m::kSpace3xl - m::kSpaceXs, m::kSpaceXl, m::kSpaceXl);
  ecol->setSpacing(m::kSpaceSm);
  auto* ok = new QLabel(empty);
  ok->setPixmap(ui::iconPixmap(QStringLiteral("check-circle-fill"), m::kIconMd, ui::ThemeManager::instance().color(u"okt"),
                               devicePixelRatioF()));
  ok->setAlignment(Qt::AlignCenter);
  ecol->addWidget(ok);
  auto* et = label(QStringLiteral("처리 대기 알람 없음"), empty, m::kTextBody, QFont::DemiBold);
  et->setObjectName(QStringLiteral("S16-01-empty-title"));
  et->setAlignment(Qt::AlignCenter);
  ecol->addWidget(et);
  queue_empty_today_ = label(QString(), empty);
  queue_empty_today_->setObjectName(QStringLiteral("S16-01-empty-today"));
  queue_empty_today_->setProperty("role", QStringLiteral("muted"));
  queue_empty_today_->setAlignment(Qt::AlignCenter);
  ecol->addWidget(queue_empty_today_);
  ecol->addStretch(1);
  queue_stack_->addWidget(empty);
  col->addWidget(queue_stack_, 1);
  return panel;
}

QWidget* AlarmConsole::buildCenter() {
  auto* panel = new QWidget(this);
  panel->setObjectName(QStringLiteral("S16-02"));
  auto* outer = new QVBoxLayout(panel);
  outer->setContentsMargins(m::kSpaceLg + m::kSpace2xs, m::kSpaceLg, m::kSpaceLg + m::kSpace2xs, m::kSpaceLg);
  center_stack_ = new QStackedWidget(panel);

  // 빈 상태 — 모든 알람을 처리했습니다 + [라이브로] [처리 내역 검색]
  auto* empty = new QFrame;
  empty->setObjectName(QStringLiteral("S16-02-empty"));
  auto* ecol = new QVBoxLayout(empty);
  ecol->setContentsMargins(m::kSpace2xl, m::kSpace2xl, m::kSpace2xl, m::kSpace2xl);
  ecol->setSpacing(m::kSpaceMd + m::kSpace2xs);
  ecol->addStretch(1);
  auto* et = label(QStringLiteral("모든 알람을 처리했습니다"), empty, m::kTextMd, QFont::DemiBold);
  et->setObjectName(QStringLiteral("S16-02-empty-title"));
  et->setAlignment(Qt::AlignCenter);
  ecol->addWidget(et);
  auto* en = label(QStringLiteral("새 알람이 오면 이 자리에 바로 열립니다."), empty, m::kTextBody);
  en->setProperty("role", QStringLiteral("muted"));
  en->setAlignment(Qt::AlignCenter);
  ecol->addWidget(en);
  auto* eb = new QHBoxLayout;
  eb->setSpacing(m::kSpaceMd);
  eb->addStretch(1);
  auto* go_live = ui::kit::primaryButton(QStringLiteral("라이브로"), empty);
  go_live->setObjectName(QStringLiteral("S16-02-empty-live"));
  connect(go_live, &QPushButton::clicked, this,
          [this] { emit intentRequested(QStringLiteral("live.focusCamera"), {{QStringLiteral("camera"), QString()}}); });
  auto* go_search = ui::kit::secondaryButton(QStringLiteral("처리 내역 검색"), empty);
  go_search->setObjectName(QStringLiteral("S16-02-empty-search"));
  go_search->setToolTip(QStringLiteral("이벤트 검색(S6)에서 오늘 처리한 알람을 봅니다"));
  connect(go_search, &QPushButton::clicked, this, [this] {
    const qint64 t = now();
    const qint64 start = QDateTime::fromMSecsSinceEpoch(t / 1000).date().startOfDay().toMSecsSinceEpoch() * 1000;
    emit intentRequested(QStringLiteral("events.search"), {{QStringLiteral("from_us"), start}, {QStringLiteral("to_us"), t}});
  });
  eb->addWidget(go_live);
  eb->addWidget(go_search);
  eb->addStretch(1);
  ecol->addLayout(eb);
  ecol->addStretch(1);
  center_stack_->addWidget(empty);

  auto* page = new QWidget;
  page->setObjectName(QStringLiteral("S16-02-detail"));
  auto* col = new QVBoxLayout(page);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(m::kSpaceLg);
  // 머리 — 심각도 칩 · 유형 · 카메라 · 번호 · 위치 · 내용 · 담당
  auto* top = new QHBoxLayout;
  top->setSpacing(m::kSpaceMd + m::kSpace2xs);
  sev_chip_ = new SymLabel(QString(), QString(), QString(), m::kTextSm, page);
  sev_chip_->setObjectName(QStringLiteral("S16-02-sev"));
  sev_chip_->setAttribute(Qt::WA_StyledBackground);
  sev_chip_->layout()->setContentsMargins(m::kSpaceMd + m::kSpace2xs, m::kSpace2xs, m::kSpaceMd + m::kSpace2xs, m::kSpace2xs);
  top->addWidget(sev_chip_);
  title_ = label(QString(), page, m::kTextMd, QFont::DemiBold);
  title_->setObjectName(QStringLiteral("S16-02-title"));
  top->addWidget(title_);
  alarm_id_ = new QLabel(page);
  alarm_id_->setFont(ui::monoFont(m::kTextSm));
  alarm_id_->setObjectName(QStringLiteral("S16-02-id"));
  alarm_id_->setProperty("role", QStringLiteral("muted"));
  top->addWidget(alarm_id_);
  meta_ = label(QString(), page);
  meta_->setObjectName(QStringLiteral("S16-02-meta"));
  meta_->setProperty("role", QStringLiteral("muted"));
  meta_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  top->addWidget(meta_, 1);
  ack_ = ui::kit::primaryButton(QStringLiteral("담당하기"), page);
  ack_->setObjectName(QStringLiteral("S16-04-ack"));
  connect(ack_, &QPushButton::clicked, this, &AlarmConsole::acknowledge);
  top->addWidget(ack_);
  owner_ = label(QString(), page);
  owner_->setObjectName(QStringLiteral("S16-02-owner"));
  owner_->setProperty("role", QStringLiteral("muted"));
  top->addWidget(owner_);
  take_ = ui::kit::secondaryButton(QStringLiteral("가져오기"), page);
  take_->setObjectName(QStringLiteral("S16-04-take"));
  connect(take_, &QPushButton::clicked, this, &AlarmConsole::takeOver);
  top->addWidget(take_);
  mine_chip_ = chip(QStringLiteral("S16-02-mine"), page, QStringLiteral("on"));
  mine_chip_->setText(QStringLiteral("내 담당"));
  QFont mf = mine_chip_->font();
  mf.setWeight(QFont::DemiBold);
  mine_chip_->setFont(mf);
  top->addWidget(mine_chip_);
  col->addLayout(top);

  col->addWidget(buildVideo());

  auto* cards = new QHBoxLayout;
  cards->setSpacing(m::kSpaceMd + m::kSpace2xs);
  cards->addWidget(buildSop(), 1, Qt::AlignTop);
  cards->addWidget(buildProcess(), 1, Qt::AlignTop);
  col->addLayout(cards);
  col->addStretch(1);
  center_stack_->addWidget(page);
  outer->addWidget(center_stack_);
  return panel;
}

QWidget* AlarmConsole::buildVideo() {
  auto* box = new QWidget;
  auto* col = new QVBoxLayout(box);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(m::kSpaceLg);
  auto* panes = new AspectRow(box);
  panes->setObjectName(QStringLiteral("S16-02-video"));
  auto* prow = new QHBoxLayout(panes);
  prow->setContentsMargins(0, 0, 0, 0);
  prow->setSpacing(m::kSpaceMd);

  // 이벤트 재생(−5초 반복) — 누르면 재생 화면(S4)에서 그 시점부터 연다
  replay_ = new QPushButton(panes);
  replay_->setObjectName(QStringLiteral("S16-02-replay"));
  replay_->setFlat(true);
  replay_->setToolTip(QStringLiteral("이벤트 5초 전부터 재생 화면에서 엽니다"));
  replay_->setAccessibleName(QStringLiteral("이벤트 재생 · 5초 전부터"));
  replay_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  // 반복 재생 영상(뒤) · 상태 글(가운데) · 표기(위) 를 한 칸에 겹친다
  auto* rgrid = new QGridLayout(replay_);
  rgrid->setContentsMargins(3, 3, 3, 3);  // 3px 이중 테두리 안쪽
  replay_video_ = new video::VideoWidget(replay_);
  replay_video_->setObjectName(QStringLiteral("S16-02-replay-video"));
  replay_video_->setAttribute(Qt::WA_TransparentForMouseEvents);
  replay_video_->setPipeline(replay_player_->pipeline());
  replay_video_->hide();
  rgrid->addWidget(replay_video_, 0, 0);
  replay_note_ = label(QString(), replay_);
  replay_note_->setObjectName(QStringLiteral("S16-02-replay-note"));
  replay_note_->setAlignment(Qt::AlignCenter);
  replay_note_->setWordWrap(true);
  replay_note_->setAttribute(Qt::WA_TransparentForMouseEvents);
  rgrid->addWidget(replay_note_, 0, 0);
  auto* rover = new QWidget(replay_);
  rover->setAttribute(Qt::WA_TransparentForMouseEvents);
  rgrid->addWidget(rover, 0, 0);
  auto* rcol = new QVBoxLayout(rover);
  rcol->setContentsMargins(m::kSpaceMd - 3, m::kSpaceMd - 3, m::kSpaceMd - 3, m::kSpaceSm - 3);
  auto* rtop = new QFrame(rover);
  rtop->setProperty("overlay", true);
  rtop->setAttribute(Qt::WA_TransparentForMouseEvents);
  auto* rtrow = new QHBoxLayout(rtop);
  rtrow->setContentsMargins(m::kSpaceMd, m::kSpace2xs, m::kSpaceMd, m::kSpace2xs);
  rtrow->setSpacing(m::kSpaceSm);
  replay_sev_ = new SymLabel(QString(), QStringLiteral("vrec"), QString(), m::kTextSm, rtop);
  replay_sev_->setProperty("sev", QStringLiteral("video"));
  rtrow->addWidget(replay_sev_);
  rtrow->addWidget(label(QStringLiteral("이벤트 재생 · −5초 반복"), rtop));
  auto* rtl = new QHBoxLayout;
  rtl->addWidget(rtop);
  rtl->addStretch(1);
  rcol->addLayout(rtl);
  rcol->addStretch(1);
  replay_time_ = new QLabel(rover);
  replay_time_->setObjectName(QStringLiteral("S16-02-replay-time"));
  replay_time_->setFont(ui::monoFont(m::kTextXs));
  replay_time_->setProperty("overlay", true);
  replay_time_->setContentsMargins(m::kSpaceXs, 0, m::kSpaceXs, 0);
  auto* rbl = new QHBoxLayout;
  rbl->addWidget(replay_time_);
  rbl->addStretch(1);
  rcol->addLayout(rbl);
  connect(replay_, &QPushButton::clicked, this, [this] {
    const Alarm* a = current();
    if (!a) return;
    // 재생 화면(S4)에서 그 시점부터. PLAYBACK 권한이 없는 EVENT 사용자는 그 알람 구간만(limit=alarm — 구간 밖 탐색 회색,
    // 24시간 안 · 최대 60초 · 서버가 alarm_replay 티켓으로 막는다)
    const auto [from, to] = replayWindow(a->opened_us, replay_player_->camera() == a->camera ? replay_player_->toUs() : 0);
    QVariantMap args{{QStringLiteral("cameras"), QStringList{a->camera}},
                     {QStringLiteral("at_us"), from},
                     {QStringLiteral("from_us"), from},
                     {QStringLiteral("to_us"), to},
                     {QStringLiteral("event_id"), a->event_id},
                     {QStringLiteral("alarm_id"), a->id}};
    if (!hasPermission(QStringLiteral("PLAYBACK"))) {
      args.insert(QStringLiteral("limit"), QStringLiteral("alarm"));
      args.insert(QStringLiteral("within_hours"), 24);
    }
    emit intentRequested(QStringLiteral("playback.open"), args);
  });
  prow->addWidget(replay_, 1);

  // 라이브 — 영상 위는 테마와 관계없이 영상 고정색
  live_stage_ = new QWidget(panes);
  live_stage_->setObjectName(QStringLiteral("S16-02-stage"));
  live_stage_->setAttribute(Qt::WA_StyledBackground);
  auto* grid = new QGridLayout(live_stage_);
  grid->setContentsMargins(1, 1, 1, 1);
  video_ = new video::VideoWidget(live_stage_);
  video_->setObjectName(QStringLiteral("S16-02-live-video"));
  video_->hide();
  grid->addWidget(video_, 0, 0);
  stage_note_ = label(QStringLiteral("영상 없음"), live_stage_);
  stage_note_->setObjectName(QStringLiteral("S16-02-video-note"));
  stage_note_->setAlignment(Qt::AlignCenter);
  grid->addWidget(stage_note_, 0, 0);
  auto* over = new QWidget(live_stage_);
  over->setAttribute(Qt::WA_TransparentForMouseEvents);
  auto* ocol = new QVBoxLayout(over);
  ocol->setContentsMargins(0, 0, 0, m::kSpaceSm);
  auto* bar = new QFrame(over);
  bar->setProperty("overlay", true);
  auto* brow = new QHBoxLayout(bar);
  brow->setContentsMargins(m::kSpaceMd, m::kSpaceXs + 1, m::kSpaceMd, m::kSpaceXs + 1);
  live_label_ = label(QString(), bar, m::kTextSm, QFont::DemiBold);
  live_label_->setObjectName(QStringLiteral("S16-02-live"));
  brow->addWidget(live_label_, 1);
  // ● REC — 라이브 칸 카메라가 실제로 녹화 중일 때만(카메라 목록 recording_state · SSE recording_state)
  rec_badge_ = new SymLabel(QStringLiteral("dot"), QStringLiteral("vrec"), QStringLiteral("REC"), m::kTextSm, bar);
  rec_badge_->setObjectName(QStringLiteral("S16-02-rec"));
  rec_badge_->setProperty("sev", QStringLiteral("video"));
  rec_badge_->setAccessibleName(QStringLiteral("녹화 중"));
  rec_badge_->hide();
  brow->addWidget(rec_badge_);
  ocol->addWidget(bar);
  ocol->addStretch(1);
  live_clock_ = new QLabel(over);
  live_clock_->setObjectName(QStringLiteral("S16-02-live-clock"));
  live_clock_->setFont(ui::monoFont(m::kTextXs));
  live_clock_->setProperty("overlay", true);
  live_clock_->setContentsMargins(m::kSpaceXs, 0, m::kSpaceXs, 0);
  auto* cl = new QHBoxLayout;
  cl->setContentsMargins(m::kSpaceMd, 0, 0, 0);
  cl->addWidget(live_clock_);
  cl->addStretch(1);
  ocol->addLayout(cl);
  grid->addWidget(over, 0, 0);
  prow->addWidget(live_stage_, 1);
  col->addWidget(panes);

  // 인접 카메라 — 라이브 칸만 바꾼다
  nearby_box_ = new QWidget(box);
  nearby_box_->setObjectName(QStringLiteral("S16-02-nearby"));
  nearby_row_ = new QHBoxLayout(nearby_box_);
  nearby_row_->setContentsMargins(0, 0, 0, 0);
  nearby_row_->setSpacing(m::kSpaceSm);
  auto* nl = label(QStringLiteral("인접 카메라"), nearby_box_);
  nl->setProperty("role", QStringLiteral("muted"));
  nearby_row_->addWidget(nl);
  auto* nhelp = new ui::HelpButton(
      QStringLiteral("S16-02 알람 영상"),
      QStringLiteral("왼쪽은 이벤트 5초 전부터 반복 재생, 오른쪽은 지금 라이브입니다. 인접 카메라를 누르면 라이브 칸만 바뀝니다."),
      QStringLiteral("인접 카메라는 E-map(S17) 배치와 규칙의 카메라 범위로 정합니다. 왼쪽 칸을 누르면 재생 화면(S4)에서 그 시점부터 엽니다. "
                     "PLAYBACK 권한이 없는 EVENT 사용자는 그 알람 구간만 봅니다."),
      nearby_box_);
  nearby_row_->addWidget(nhelp);
  nearby_row_->addStretch(1);
  col->addWidget(nearby_box_);
  return box;
}

QWidget* AlarmConsole::buildSop() {
  QFrame* c = card(QStringLiteral("S16-03"), this);
  auto* col = new QVBoxLayout(c);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  QFrame* head = panelHead(QStringLiteral("S16-03-head"), QStringLiteral("대응 절차"), c, &sop_count_);
  sop_count_->setObjectName(QStringLiteral("S16-03-count"));
  addHelp(head, QStringLiteral("S16-03 대응 절차"),
          QStringLiteral("규칙마다 정한 점검 목록입니다. 항목을 누르면 체크되고, 체크 내역은 조치 기록에 함께 남습니다."),
          QStringLiteral("절차는 이벤트 규칙(S19)에서 편집합니다. 전부 체크하지 않아도 닫을 수 있지만, 빠진 항목은 근무 일지에 표시됩니다."));
  col->addWidget(head);
  auto* body = new QWidget(c);
  auto* bcol = new QVBoxLayout(body);
  bcol->setContentsMargins(m::kSpaceMd, m::kSpaceSm, m::kSpaceMd, m::kSpaceMd + m::kSpace2xs);
  bcol->setSpacing(0);
  sop_rows_ = new QVBoxLayout;
  sop_rows_->setSpacing(0);
  bcol->addLayout(sop_rows_);
  sop_none_ = label(QStringLiteral("이 알람의 규칙에 대응 절차가 없습니다 — 이벤트 규칙(S19)에서 정합니다."), body);
  sop_none_->setObjectName(QStringLiteral("S16-03-none"));
  sop_none_->setProperty("role", QStringLiteral("muted"));
  sop_none_->setWordWrap(true);
  sop_none_->setContentsMargins(m::kSpaceXs, m::kSpaceSm, m::kSpaceXs, m::kSpaceSm);
  bcol->addWidget(sop_none_);
  col->addWidget(body);
  return c;
}

QWidget* AlarmConsole::buildProcess() {
  QFrame* c = card(QStringLiteral("S16-04"), this);
  auto* col = new QVBoxLayout(c);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  QFrame* head = panelHead(QStringLiteral("S16-04-head"), QStringLiteral("처리"), c);
  save_status_ = label(QString(), head, m::kTextXs);
  save_status_->setObjectName(QStringLiteral("S16-04-status"));
  save_status_->setProperty("role", QStringLiteral("muted"));
  save_status_->setProperty("saveState", QStringLiteral("idle"));
  static_cast<QHBoxLayout*>(head->layout())->insertWidget(1, save_status_);
  addHelp(head, QStringLiteral("S16-04 처리"),
          QStringLiteral("조치 메모를 남겨야 닫을 수 있습니다. 라이브 이벤트 패널 · 이벤트 검색의 [확인]도 알람이면 같은 메모 창을 엽니다."),
          QStringLiteral("조치 완료 F9 · 오경보 F10 · 다음 알람 F12. 오경보는 규칙의 오경보율에 반영되므로 한 번 더 묻습니다. 상위 보고는 "
                         "상위 근무자에게 넘기고 내 담당은 유지합니다. 담당자 · 메모 · 시각은 감사 로그와 근무 일지로 갑니다."));
  col->addWidget(head);

  lock_note_ = label(QStringLiteral("담당한 뒤 처리할 수 있습니다."), c);
  lock_note_->setFont(ui::uiFontF(m::kTextHelp));
  lock_note_->setObjectName(QStringLiteral("S16-04-lock"));
  lock_note_->setWordWrap(true);
  lock_note_->setContentsMargins(m::kSpaceLg, m::kSpaceXl, m::kSpaceLg, m::kSpaceXl);
  col->addWidget(lock_note_);

  process_box_ = new QWidget(c);
  process_box_->setObjectName(QStringLiteral("S16-04-body"));
  auto* pcol = new QVBoxLayout(process_box_);
  pcol->setContentsMargins(m::kSpaceLg, m::kSpaceMd + m::kSpace2xs, m::kSpaceLg, m::kSpaceLg);
  pcol->setSpacing(m::kSpaceMd);
  auto* lrow = new QHBoxLayout;
  lrow->setSpacing(m::kSpaceSm);
  auto* ml = label(QStringLiteral("조치 메모"), process_box_);
  ml->setProperty("role", QStringLiteral("sub"));
  auto* req = label(QStringLiteral("필수"), process_box_, m::kTextXs);
  req->setProperty("role", QStringLiteral("required"));
  lrow->addWidget(ml);
  lrow->addWidget(req);
  lrow->addStretch(1);
  pcol->addLayout(lrow);
  memo_ = new QPlainTextEdit(process_box_);
  memo_->setObjectName(QStringLiteral("S16-04-memo"));
  memo_->setAccessibleName(QStringLiteral("조치 메모, 필수"));
  ml->setBuddy(memo_);
  memo_->setPlaceholderText(QStringLiteral("예: 순찰조 출동, 현장 확인"));
  memo_->setFixedHeight(m::kControl * 2);
  memo_->setTabChangesFocus(true);
  connect(memo_, &QPlainTextEdit::textChanged, this, [this] {
    if (const QString t = memo_->toPlainText(); t.size() > kMemoMax) {  // 서버 상한(1000자)까지만
      memo_->setPlainText(t.left(kMemoMax));
      memo_->moveCursor(QTextCursor::End);
      return;
    }
    if (selected_.isEmpty()) return;
    memos_[selected_] = memo_->toPlainText();
    if (memo_err_ && memoValid(memo_->toPlainText())) {
      memo_err_ = false;
      refreshMemoError();
    }
  });
  pcol->addWidget(memo_);
  memo_error_ = new SymLabel(QStringLiteral("x-circle-fill"), QStringLiteral("rect"), QStringLiteral("조치 메모를 입력해야 닫을 수 있습니다"),
                             m::kTextSm, process_box_);
  memo_error_->setObjectName(QStringLiteral("S16-04-memo-error"));
  memo_error_->setAccessibleName(QStringLiteral("조치 메모를 입력해야 닫을 수 있습니다"));
  memo_error_->hide();
  pcol->addWidget(memo_error_);
  quick_row_ = new QHBoxLayout;
  quick_row_->setSpacing(m::kSpaceXs);
  quick_row_->addStretch(1);
  pcol->addLayout(quick_row_);

  false_confirm_ = new QFrame(process_box_);
  false_confirm_->setObjectName(QStringLiteral("S16-04-false-confirm"));
  auto* fcol = new QVBoxLayout(false_confirm_);
  fcol->setContentsMargins(m::kSpaceMd + m::kSpace2xs, m::kSpaceMd + m::kSpace2xs, m::kSpaceMd + m::kSpace2xs, m::kSpaceMd + m::kSpace2xs);
  fcol->setSpacing(m::kSpaceMd);
  fcol->addWidget(new SymLabel(QStringLiteral("triangle-fill"), QStringLiteral("evt"), QStringLiteral("오경보로 닫을까요?"), m::kTextBody,
                               false_confirm_));
  auto* fnote = label(QStringLiteral("규칙 오경보율에 반영됩니다."), false_confirm_);
  fnote->setProperty("role", QStringLiteral("sub"));
  fcol->addWidget(fnote);
  auto* frow = new QHBoxLayout;
  frow->setSpacing(m::kSpaceSm);
  auto* fyes = ui::kit::primaryButton(QStringLiteral("오경보로 닫기"), false_confirm_);
  fyes->setObjectName(QStringLiteral("S16-04-false-yes"));
  auto* fno = ui::kit::ghostButton(QStringLiteral("취소"), false_confirm_);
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
  connect(fno, &QPushButton::clicked, this, &AlarmConsole::cancelFalseAlarm);
  pcol->addWidget(false_confirm_);

  auto* acts = new QHBoxLayout;
  acts->setSpacing(m::kSpaceSm);
  done_ = ui::kit::primaryButton(QStringLiteral("조치 완료"), process_box_);
  done_->setObjectName(QStringLiteral("S16-04-done"));
  done_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("조치 완료"), QKeySequence(Qt::Key_F9)));
  false_ = ui::kit::secondaryButton(QStringLiteral("오경보"), process_box_);
  false_->setObjectName(QStringLiteral("S16-04-false"));
  false_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("오경보"), QKeySequence(Qt::Key_F10)));
  escalate_ = ui::kit::secondaryButton(QStringLiteral("상위 보고"), process_box_);
  escalate_->setObjectName(QStringLiteral("S16-04-escalate"));
  next_ = ui::kit::ghostButton(QStringLiteral("다음 알람"), process_box_);
  next_->setObjectName(QStringLiteral("S16-04-next"));
  next_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("다음 알람"), QKeySequence(Qt::Key_F12)));
  connect(done_, &QPushButton::clicked, this, [this] { closeSelected(Close::Done); });
  connect(false_, &QPushButton::clicked, this, &AlarmConsole::askFalseAlarm);
  connect(escalate_, &QPushButton::clicked, this, [this] { closeSelected(Close::Escalate); });
  connect(next_, &QPushButton::clicked, this, &AlarmConsole::selectNext);
  for (QPushButton* b : {done_, false_, escalate_}) acts->addWidget(b);
  acts->addStretch(1);
  acts->addWidget(next_);
  pcol->addLayout(acts);

  fail_band_ = new QFrame(process_box_);
  fail_band_->setObjectName(QStringLiteral("S16-04-fail"));
  auto* brow = new QHBoxLayout(fail_band_);
  brow->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceMd, m::kSpaceMd);
  fail_text_ = label(QString(), fail_band_, m::kTextXs, QFont::DemiBold);
  fail_text_->setObjectName(QStringLiteral("S16-04-fail-text"));
  fail_text_->setWordWrap(true);
  brow->addWidget(fail_text_, 1);
  auto* retry = smallButton(QStringLiteral("다시 시도"), fail_band_);
  retry->setObjectName(QStringLiteral("S16-04-retry"));
  auto* discard = ui::kit::ghostButton(QStringLiteral("버리기"), fail_band_);
  ui::kit::setButtonSmall(discard);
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
  col->addWidget(process_box_);
  return c;
}

QWidget* AlarmConsole::buildSide() {
  auto* panel = new QWidget(this);
  panel->setObjectName(QStringLiteral("S16-side"));
  panel->setAttribute(Qt::WA_StyledBackground);
  auto* col = new QVBoxLayout(panel);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);

  // S16-05 알람 화면
  QFrame* head = panelHead(QStringLiteral("S16-05"), QStringLiteral("알람 화면"), panel);
  addHelp(head, QStringLiteral("S16-05 알람 화면 전환"),
          QStringLiteral("심각 알람이 오면 지정한 알람 모니터에 알람 화면을 띄웁니다. 알람 모니터가 없으면 주 창 위에 팝업으로 띄웁니다."),
          QStringLiteral("원래 화면은 덮어쓰지 않고 그 위에 임시 레이어로 띄우며, 알람을 닫으면 원래 화면(분리 창 · 순환 포함)으로 돌아갑니다. "
                         "알람 모니터는 관제석마다 모니터 배치(S3)에서 정합니다. 지정한 모니터가 빠지면 자동으로 주 창 팝업으로 바뀝니다."));
  col->addWidget(head);
  auto* mon = new QFrame(panel);
  mon->setProperty("section", true);
  auto* mcol = new QVBoxLayout(mon);
  mcol->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  mcol->setSpacing(m::kSpaceMd + m::kSpace2xs);
  auto* ml = label(QStringLiteral("알람 모니터"), mon);
  ml->setProperty("role", QStringLiteral("sub"));
  mcol->addWidget(ml);
  auto* seg = new QFrame(mon);
  seg->setObjectName(QStringLiteral("S16-05-seg"));
  seg->setAccessibleName(QStringLiteral("알람 모니터"));
  auto* srow = new QHBoxLayout(seg);
  srow->setContentsMargins(m::kSpace2xs, m::kSpace2xs, m::kSpace2xs, m::kSpace2xs);
  srow->setSpacing(m::kSpace2xs);
  mon_set_ = new QPushButton(seg);
  mon_set_->setObjectName(QStringLiteral("S16-05-mon"));
  mon_none_ = new QPushButton(QStringLiteral("없음"), seg);
  mon_none_->setObjectName(QStringLiteral("S16-05-none"));
  for (QPushButton* b : {mon_set_, mon_none_}) {
    b->setCheckable(true);
    b->setFixedHeight(m::kControlSmall);
    b->setFont(ui::uiFontF(m::kTextHelp));
    srow->addWidget(b, 1);
  }
  connect(mon_set_, &QPushButton::clicked, this, [this] { setAlarmMonitorOn(true); });
  connect(mon_none_, &QPushButton::clicked, this, [this] { setAlarmMonitorOn(false); });
  mcol->addWidget(seg);
  auto* drow = new QHBoxLayout;
  drow->setSpacing(m::kSpaceMd + m::kSpace2xs);
  mon_diagram_ = new MonitorDiagram(mon);
  mon_diagram_->setObjectName(QStringLiteral("S16-05-diagram"));
  drow->addWidget(mon_diagram_);
  mon_label_ = label(QString(), mon);
  mon_label_->setObjectName(QStringLiteral("S16-05-label"));
  mon_label_->setWordWrap(true);
  drow->addWidget(mon_label_, 1);
  mcol->addLayout(drow);
  auto* arrange = new QPushButton(QStringLiteral("모니터 배치"), mon);
  arrange->setObjectName(QStringLiteral("S16-05-arrange"));
  arrange->setFont(ui::uiFont(m::kTextSm));
  arrange->setCursor(Qt::PointingHandCursor);
  connect(arrange, &QPushButton::clicked, this, [this] { emit intentRequested(QStringLiteral("monitors.arrange"), {}); });
  auto* arow = new QHBoxLayout;
  arow->addWidget(arrange);
  arow->addStretch(1);
  mcol->addLayout(arow);
  col->addWidget(mon);

  auto* legend = new QFrame(panel);
  legend->setObjectName(QStringLiteral("S16-05-legend"));
  legend->setProperty("section", true);
  auto* lcol = new QVBoxLayout(legend);
  lcol->setContentsMargins(m::kSpaceLg, m::kSpaceMd + m::kSpace2xs, m::kSpaceLg, m::kSpaceMd + m::kSpace2xs);
  lcol->setSpacing(m::kSpaceSm);
  const struct {
    int sev;
    const char* what;
  } rows[] = {{3, "알람 화면 · 소리 반복"}, {2, "타일 테두리 · 배너"}, {1, "이벤트 패널"}};
  for (const auto& r : rows) {
    auto* line = new QHBoxLayout;
    line->setSpacing(m::kSpaceMd);
    auto* s = new SymLabel(sevIcon(r.sev), sevToken(r.sev), severityName(r.sev), m::kTextSm, legend);
    s->setProperty("sev", sevId(r.sev));
    s->textLabel()->setFont(ui::uiFont(m::kTextSm));
    s->setFixedWidth(56);
    line->addWidget(s);
    line->addWidget(label(QString::fromUtf8(r.what), legend), 1);
    lcol->addLayout(line);
  }
  col->addWidget(legend);

  // S16-06 교대 인계
  QFrame* hhead = panelHead(QStringLiteral("S16-06"), QStringLiteral("교대 인계"), panel);
  hhead->setProperty("last", true);
  addHelp(hhead, QStringLiteral("S16-06 교대 인계"),
          QStringLiteral("미처리 알람과 내 담당 알람을 다음 근무자에게 넘기고 인계 메모를 남깁니다."),
          QStringLiteral("담당 알람이 남은 채 로그아웃하려 하면 이 인계 창이 먼저 뜹니다. 인계하면 이 관제석은 조작 잠금이 되고(영상 · 알람은 "
                         "계속 보임), 다음 근무자가 자기 계정으로 잠금을 풉니다. 인계 메모 · 넘긴 알람 목록은 감사 로그와 근무 일지에 남습니다."));
  col->addWidget(hhead);
  auto* hbody = new QWidget(panel);
  auto* hcol = new QVBoxLayout(hbody);
  hcol->setContentsMargins(m::kSpaceLg, 0, m::kSpaceLg, m::kSpaceLg);
  hcol->setSpacing(m::kSpaceMd);
  auto* crow = new QHBoxLayout;
  crow->setSpacing(m::kSpaceSm);
  ho_pending_ = chip(QStringLiteral("S16-06-pending"), hbody);
  ho_mine_ = chip(QStringLiteral("S16-06-mine"), hbody);
  crow->addWidget(ho_pending_);
  crow->addWidget(ho_mine_);
  crow->addStretch(1);
  hcol->addLayout(crow);
  // 담당이 남은 채 로그아웃하려 함 — 인계가 먼저(S16-06). [로그아웃 취소]
  ho_logout_band_ = new QFrame(hbody);
  ho_logout_band_->setObjectName(QStringLiteral("S16-06-logout"));
  auto* lgcol = new QVBoxLayout(ho_logout_band_);
  lgcol->setContentsMargins(m::kSpaceMd + m::kSpace2xs, m::kSpaceMd, m::kSpaceMd + m::kSpace2xs, m::kSpaceMd);
  lgcol->setSpacing(m::kSpaceSm);
  ho_logout_text_ = new SymLabel(QStringLiteral("triangle-fill"), QStringLiteral("evt"), QString(), m::kTextSm, ho_logout_band_);
  ho_logout_text_->setObjectName(QStringLiteral("S16-06-logout-text"));
  ho_logout_text_->textLabel()->setWordWrap(true);
  lgcol->addWidget(ho_logout_text_);
  auto* lgcancel = ui::kit::ghostButton(QStringLiteral("로그아웃 취소"), ho_logout_band_);
  ui::kit::setButtonSmall(lgcancel);
  lgcancel->setObjectName(QStringLiteral("S16-06-logout-cancel"));
  connect(lgcancel, &QPushButton::clicked, this, &AlarmConsole::cancelLogout);
  auto* lgrow = new QHBoxLayout;
  lgrow->addWidget(lgcancel);
  lgrow->addStretch(1);
  lgcol->addLayout(lgrow);
  ho_logout_band_->hide();
  hcol->addWidget(ho_logout_band_);
  ho_stack_ = new QStackedWidget(hbody);
  // 대기 — 다음 근무자 · 인계 메모 · [인계]
  auto* idle = new QWidget;
  auto* icol = new QVBoxLayout(idle);
  icol->setContentsMargins(0, 0, 0, 0);
  icol->setSpacing(m::kSpaceMd);
  auto* tl = label(QStringLiteral("다음 근무자"), idle);
  tl->setProperty("role", QStringLiteral("sub"));
  icol->addWidget(tl);
  ho_to_ = new QComboBox(idle);
  ho_to_->setObjectName(QStringLiteral("S16-06-to"));
  ho_to_->addItem(QStringLiteral("이 관제석의 다음 근무자"), QString());
  tl->setBuddy(ho_to_);
  icol->addWidget(ho_to_);
  auto* hl = label(QStringLiteral("인계 메모"), idle);
  hl->setProperty("role", QStringLiteral("sub"));
  icol->addWidget(hl);
  ho_memo_ = new QPlainTextEdit(idle);
  ho_memo_->setObjectName(QStringLiteral("S16-06-memo"));
  ho_memo_->setAccessibleName(QStringLiteral("인계 메모"));
  ho_memo_->setFixedHeight(m::kControl * 2);
  ho_memo_->setTabChangesFocus(true);
  hl->setBuddy(ho_memo_);
  icol->addWidget(ho_memo_);
  ho_ask_ = ui::kit::primaryButton(QStringLiteral("인계"), idle);
  ho_ask_->setObjectName(QStringLiteral("S16-06-ask"));
  connect(ho_ask_, &QPushButton::clicked, this, &AlarmConsole::askHandover);
  icol->addWidget(ho_ask_);
  ho_stack_->addWidget(idle);
  // 확인 — ▲ 누구에게 인계할까요? · 내 담당 n건 · 조작 잠금
  auto* confirm = new QFrame;
  confirm->setObjectName(QStringLiteral("S16-06-confirm"));
  auto* ccol = new QVBoxLayout(confirm);
  ccol->setContentsMargins(m::kSpaceMd + m::kSpace2xs, m::kSpaceMd + m::kSpace2xs, m::kSpaceMd + m::kSpace2xs, m::kSpaceMd + m::kSpace2xs);
  ccol->setSpacing(m::kSpaceMd);
  ho_confirm_title_ = new SymLabel(QStringLiteral("triangle-fill"), QStringLiteral("evt"), QString(), m::kTextBody, confirm);
  ho_confirm_title_->setObjectName(QStringLiteral("S16-06-confirm-title"));
  ccol->addWidget(ho_confirm_title_);
  ho_confirm_text_ = label(QString(), confirm);
  ho_confirm_text_->setObjectName(QStringLiteral("S16-06-confirm-text"));
  ho_confirm_text_->setProperty("role", QStringLiteral("sub"));
  ho_confirm_text_->setWordWrap(true);
  ccol->addWidget(ho_confirm_text_);
  ho_error_label_ = label(QString(), confirm, m::kTextSm);
  ho_error_label_->setObjectName(QStringLiteral("S16-06-error"));
  ho_error_label_->setWordWrap(true);
  ho_error_label_->hide();
  ccol->addWidget(ho_error_label_);
  auto* cb = new QHBoxLayout;
  cb->setSpacing(m::kSpaceSm);
  ho_do_ = ui::kit::primaryButton(QStringLiteral("인계 확정"), confirm);
  ho_do_->setObjectName(QStringLiteral("S16-06-do"));
  auto* hcancel = ui::kit::ghostButton(QStringLiteral("취소"), confirm);
  hcancel->setObjectName(QStringLiteral("S16-06-cancel"));
  connect(ho_do_, &QPushButton::clicked, this, &AlarmConsole::doHandover);
  connect(hcancel, &QPushButton::clicked, this, &AlarmConsole::cancelHandover);
  cb->addWidget(ho_do_);
  cb->addWidget(hcancel);
  cb->addStretch(1);
  ccol->addLayout(cb);
  auto* cwrap = new QWidget;
  auto* cwcol = new QVBoxLayout(cwrap);
  cwcol->setContentsMargins(0, 0, 0, 0);
  cwcol->addWidget(confirm);
  cwcol->addStretch(1);
  ho_stack_->addWidget(cwrap);
  // 완료 — ✓ 시각 누구에게 인계됨 · [근무 일지 출력]
  auto* done = new QWidget;
  done->setObjectName(QStringLiteral("S16-06-done"));
  auto* dcol = new QVBoxLayout(done);
  dcol->setContentsMargins(0, 0, 0, 0);
  dcol->setSpacing(m::kSpaceMd);
  ho_done_label_ = new SymLabel(QStringLiteral("check-circle-fill"), QStringLiteral("okt"), QString(), m::kTextBody, done);
  ho_done_label_->setObjectName(QStringLiteral("S16-06-done-text"));
  dcol->addWidget(ho_done_label_);
  auto* log = ui::kit::secondaryButton(QStringLiteral("근무 일지 출력"), done);
  log->setObjectName(QStringLiteral("S16-06-log"));
  log->setEnabled(false);
  log->setToolTip(QStringLiteral("서버 준비 중 — 근무 일지(인계 · 알람 처리 기록) 출력"));
  dcol->addWidget(log);
  dcol->addStretch(1);
  ho_stack_->addWidget(done);
  hcol->addWidget(ho_stack_);
  col->addWidget(hbody);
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
      if (c.is_object() && c.contains("id") && c["id"].is_string()) {
        const QString id = qs(c["id"].get<std::string>());
        self->camera_names_[id] = qs(c.value("name", std::string()));
        self->camera_places_[id] = qs(c.value("location", std::string()));
        // 녹화 상태 — PRD GET /cameras 의 recording_state(recording · not_recording · gap). 그 뒤로는 SSE recording_state.
        if (auto it = c.find("recording_state"); it != c.end() && it->is_string())
          self->recording_[id] = it->get<std::string>() == "recording";
      }
    self->rebuildRows();
    self->refreshCenter();
  });
}

void AlarmConsole::loadUsers() {
  if (!deps_.rest) return;
  QPointer<AlarmConsole> self(this);
  // 다음 근무자 후보 — 사용자 목록을 볼 권한이 없으면(403) "이 관제석의 다음 근무자"(to_user 없음)만 둔다
  deps_.rest->get(QStringLiteral("/api/v1/users"), [self](net::ApiResult r) {
    if (!self || !r.ok) return;
    const json* list = r.body.is_array() ? &r.body : nullptr;
    if (!list && r.body.is_object())
      for (const char* k : {"items", "users"})
        if (auto it = r.body.find(k); it != r.body.end() && it->is_array()) list = &*it;
    if (!list) return;
    int at = 0;
    for (const json& u : *list) {
      if (!u.is_object()) continue;
      const QString name = qs(u.value("username", std::string()));
      if (name.isEmpty() || name == self->me()) continue;
      const QString display = qs(u.value("display_name", std::string()));
      self->ho_to_->insertItem(at, display.isEmpty() ? name : display, name);
      // 확인 · 완료 문구에는 사람 이름("박야간에게 인계할까요?")
      self->ho_to_->setItemData(at++, personName(display, name), Qt::UserRole + 1);
    }
    self->ho_to_->setCurrentIndex(0);
  });
}

void AlarmConsole::reload() { loadQueue(); }

void AlarmConsole::loadQueue() {
  if (!deps_.rest || loading_) return;
  loading_ = true;
  const int gen = ++generation_;
  QPointer<AlarmConsole> self(this);
  if (mode_ != Mode::Events) {
    deps_.rest->get(QStringLiteral("/api/v1/alarms?state=open,claimed,escalated"), [self, gen](net::ApiResult r) {
      if (!self || gen != self->generation_) return;
      self->loading_ = false;
      self->noteLoad(r);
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
    self->noteLoad(r);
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
                           ? QStringLiteral("/api/v1/alarms?state=resolved,false_alarm&closed_from=%1&closed_to=%2").arg(start).arg(t + 1)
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

void AlarmConsole::noteLoad(const net::ApiResult& r) {
  const bool online = !deps_.session || deps_.session->state() == net::SessionManager::State::Online;
  if (!r.ok && (r.error.http_status == 0 || r.error.code == QLatin1String("offline")))
    setReceiving(false);  // 받지 못함 — 대기열은 마지막 값을 흐리게 둔다(ScreenState 오류 띠)
  else if (!switching_ && online)
    setReceiving(true);
}

void AlarmConsole::applyQueue(QList<Alarm> alarms) {
  // 이벤트 대체 모드의 담당은 이 관제석에만 있다 — 다시 받아도 잃지 않는다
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
  if (selected_.isEmpty() || !current()) {
    selected_ = queue_.isEmpty() ? QString() : queue_.first().id;
    live_index_ = 0;
  }
  rebuildRows();
  refreshHead();
  refreshCenter();
  refreshSide();
  applyPendingFocus();
  evaluateLogout();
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
  if (selected_.isEmpty() || !current()) {
    selected_ = queue_.isEmpty() ? QString() : queue_.first().id;
    live_index_ = 0;
  }
  if (state_->state() == SState::Loading) state_->showReady();
  rebuildRows();
  refreshHead();
  refreshCenter();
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
  } else if (ev.event == QLatin1String("recording_state")) {
    // PRD SSE recording_state {camera, state: recording · not_recording · gap, reason?, since_us}
    if (!ev.data.is_object()) return;
    auto cam = ev.data.find("camera");
    auto st = ev.data.find("state");
    if (cam == ev.data.end() || !cam->is_string() || st == ev.data.end() || !st->is_string()) return;
    recording_[qs(cam->get<std::string>())] = st->get<std::string>() == "recording";
    refreshRec();
  } else if (ev.event == QLatin1String("event")) {
    if (mode_ == Mode::Events) QTimer::singleShot(300, this, [this] { loadQueue(); });
  } else if (ev.event == QLatin1String("reset")) {
    reload();
  } else if (ev.event == QLatin1String("cluster") && ev.data.is_object()) {
    const std::string kind = ev.data.value("event", std::string());
    if (kind == "failover" || kind == "switchover" || kind == "fenced") showFailoverNotice();
  }
}

// 열린 알람 · 담당 · 메모는 이중화 전환을 넘지 않는다(PRD R7.7) — 새 Active 에서 같은 이벤트가 다시 나면 다시 열린다
// 한 전환의 SSE failover 와 서버 바뀜(failedOver)은 겹쳐 온다 — 30초 안의 것은 같은 전환으로 보고 한 번만(닫은 것도 다시 안 띄움)
void AlarmConsole::showFailoverNotice() {
  const qint64 t = now();
  if (failover_notice_us_ > 0 && t - failover_notice_us_ < 30LL * 1'000'000) return;
  failover_notice_us_ = t;
  showToast(QStringLiteral("서버가 전환되어 처리 중이던 알람은 다시 확인하세요"));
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
    row->setProperty("escalated", escalated(a));
    row->setProperty("selected", a.id == selected_);
    row->setProperty("flash", false);
    row->setCursor(Qt::PointingHandCursor);
    row->setAccessibleName(QStringLiteral("%1 %2 %3").arg(severityName(a.severity), typeName(a.type), cameraName(a.camera)));
    row->activated = [this, id = a.id] { select(id); };
    auto* box = new QHBoxLayout(row);
    // 캔버스 행 높이 ≈66(안쪽 9/12 · 세 줄 · 줄 사이 2). 한글 글꼴은 Qt 줄 높이가 CSS normal 보다 커서 위아래 8 · 줄 사이 0 으로 맞춘다.
    box->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
    box->setSpacing(m::kSpaceMd + m::kSpace2xs);
    auto* stripe = new QFrame(row);
    stripe->setFixedWidth(3);
    stripe->setProperty("stripe", sev);
    box->addWidget(stripe);
    auto* body = new QVBoxLayout;
    body->setSpacing(0);
    auto* line = new QHBoxLayout;
    line->setSpacing(m::kSpaceSm);
    auto* sym = new SymLabel(sevIcon(a.severity), sevToken(a.severity), severityName(a.severity), m::kTextXs, row, m::kIconXs - 2);
    sym->setProperty("sev", sev);
    line->addWidget(sym);
    auto* type = new QLabel(typeName(a.type) + (a.count > 1 ? QStringLiteral(" ×%1").arg(a.count) : QString()), row);
    type->setFont(ui::uiFontF(m::kTextHelp, QFont::DemiBold));
    line->addWidget(type);
    if (escalated(a)) {
      auto* esc = label(QStringLiteral("⇧ 상위 보고"), row, m::kTextXs);
      esc->setObjectName(QStringLiteral("S16-01-esc-%1").arg(i));
      esc->setProperty("role", QStringLiteral("esc"));
      line->addWidget(esc);
    }
    line->addStretch(1);
    body->addLayout(line);
    QString cam = cameraName(a.camera);
    const QString place = cameraPlace(a.camera);
    if (!place.isEmpty()) cam += QStringLiteral(" · ") + place.split(QStringLiteral(" › ")).last();
    auto* camera = label(cam, row);
    camera->setProperty("role", QStringLiteral("sub"));
    camera->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    body->addWidget(camera);
    auto* when = new QLabel(ui::kit::formatTime(a.opened_us, ui::kit::TimeFormat::Time) + QStringLiteral(" · ") + waitText(a.opened_us, t), row);
    when->setFont(ui::monoFont(m::kTextXs));
    when->setProperty("role", QStringLiteral("muted"));
    body->addWidget(when);
    box->addLayout(body, 1);
    QString who = a.owner.isEmpty() ? (mode_ == Mode::Events ? QString() : QStringLiteral("미배정"))
                                    : (a.owner == self_user ? QStringLiteral("나") : a.owner);
    if (mode_ == Mode::Events && a.acked) who = QStringLiteral("나");
    auto* owner = label(who, row, m::kTextXs);
    owner->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    owner->setProperty("owner", isMine(a) ? QStringLiteral("me") : a.owner.isEmpty() ? QStringLiteral("none") : QStringLiteral("other"));
    box->addWidget(owner, 0, Qt::AlignVCenter);
    rows_->insertWidget(i, row);
    row_widgets_ << row;
  }
  queue_stack_->setCurrentIndex(queue_.isEmpty() && mode_ != Mode::Unknown ? 1 : 0);
  refreshBlink();
}

void AlarmConsole::refreshHead() {
  const int pending = static_cast<int>(queue_.size());
  const int mine = static_cast<int>(std::count_if(queue_.begin(), queue_.end(), [this](const Alarm& a) { return isMine(a); }));
  pending_n_->setText(QStringLiteral("대기 %1").arg(pending));
  mine_n_->setText(QStringLiteral("내 담당 %1").arg(mine));
  today_n_->setText(QStringLiteral("오늘 처리 %1").arg(today_));
  queue_n_->setText(QString::number(pending));
  queue_empty_today_->setText(QStringLiteral("오늘 처리 %1").arg(today_));
  live_->textLabel()->setProperty("receiving", receiving_);
  live_->setSymbol(receiving_ ? QStringLiteral("record-fill") : QStringLiteral("circle"), receiving_ ? QStringLiteral("okt") : QStringLiteral("rect"));
  live_->setText(receiving_ ? QStringLiteral("실시간 수신")
                            : QStringLiteral("수신 중단 %1초").arg(std::max<qint64>(0, (now() - stalled_since_us_) / 1'000'000)));
  live_->setToolTip(receiving_ ? QString() : QStringLiteral("실시간 수신이 끊겼습니다 — 대기열은 마지막 상태로 멈춰 있습니다"));
  ui::kit::repolish(live_->textLabel());
  setProperty("receiving", receiving_);
  switching_badge_->setVisible(switching_);
  mode_chip_->setVisible(mode_ == Mode::Events);
  // 순환 칩(S2-06) — 미처리 심각 알람이 있으면 멈춤, 모두 닫히고(또는 입력 뒤) 30초 동안 입력이 없어야 재개
  const bool critical = std::any_of(queue_.begin(), queue_.end(), [](const Alarm& a) { return severityOf(a.severity) == Severity::Critical; });
  const qint64 t = now();
  if (critical_open_ && !critical) critical_cleared_us_ = t;
  critical_open_ = critical;
  const qint64 since = std::max(last_input_us_, critical_cleared_us_);
  RotationChip chip_state;
  bool show_rotation = true;
  if (deps_.model) {
    const auto& l = deps_.model->layout();
    chip_state = rotationChip(l.rotation_enabled, l.pause_on_event, critical, since < 0 ? -1 : t - since);
  } else {
    // 순환 상태(켜짐)를 모르면 멈춤 조건만 보인다
    chip_state.state = critical ? Rotation::Held : Rotation::Running;
    show_rotation = critical;
  }
  static const char* const kRotIds[] = {"off", "held", "resuming", "running"};
  const QString rot = QString::fromLatin1(kRotIds[static_cast<int>(chip_state.state)]);
  rotation_->setVisible(show_rotation);
  rotation_->setText(rotationText(chip_state));
  switch (chip_state.state) {
    case Rotation::Off: rotation_->setToolTip(QStringLiteral("라이브 탭 순환이 꺼져 있습니다")); break;
    case Rotation::Held: rotation_->setToolTip(QStringLiteral("미처리 심각 알람이 있어 라이브 탭 순환이 멈춰 있습니다")); break;
    case Rotation::Resuming:
      rotation_->setToolTip(QStringLiteral("심각 알람이 닫혔거나 입력이 있었습니다 — %1초 동안 입력이 없으면 순환을 재개합니다").arg(chip_state.resume_in_s));
      break;
    case Rotation::Running: rotation_->setToolTip(QStringLiteral("라이브 탭이 순환 중입니다 — 심각 알람이 오면 멈춥니다")); break;
  }
  setProperty("rotation", show_rotation ? rot : QString());
  const QString aria = sound_on_ ? QStringLiteral("알람 소리 켜짐") : QStringLiteral("알람 소리 꺼짐");
  if (sound_->property("soundOn") != QVariant(sound_on_)) sound_->setIcon(speakerIcon(sound_on_));  // 바뀔 때만 다시 그린다
  sound_->setAccessibleName(aria);
  sound_->setToolTip(aria);
  sound_->setProperty("soundOn", sound_on_);
  sound_->setProperty("iconName", sound_on_ ? QStringLiteral("soundOn") : QStringLiteral("soundOff"));
  ho_pending_->setText(QStringLiteral("미처리 %1").arg(pending));
  ho_mine_->setText(QStringLiteral("내 담당 %1").arg(mine));
  setProperty("pendingCount", pending);
  setProperty("hasPending", pending > 0);
  setProperty("todayCount", today_);
  setProperty("mode", mode_ == Mode::Alarms ? QStringLiteral("alarms") : mode_ == Mode::Events ? QStringLiteral("events") : QString());
}

void AlarmConsole::refreshCenter() {
  const Alarm* a = current();
  center_stack_->setCurrentIndex(a ? 1 : 0);
  if (!a) {
    closeLive();
    replay_player_->stop();
    refreshSop();
    refreshProcess();
    return;
  }
  const QString sev = sevId(a->severity);
  sev_chip_->setSymbol(sevIcon(a->severity), sevToken(a->severity));
  sev_chip_->setText(severityName(a->severity));
  sev_chip_->setProperty("sev", sev);
  ui::kit::repolish(sev_chip_);
  ui::kit::repolish(sev_chip_->textLabel());
  title_->setText(typeName(a->type) + QStringLiteral(" · ") + cameraName(a->camera));
  alarm_id_->setText(alarmNumber(*a));
  QStringList meta;
  if (const QString place = cameraPlace(a->camera); !place.isEmpty()) meta << place;
  meta << ui::kit::formatTime(a->opened_us, ui::kit::TimeFormat::Time);
  if (!a->summary.isEmpty()) meta << a->summary;
  if (a->count > 1 && !a->summary.contains(QStringLiteral("묶음"))) meta << QStringLiteral("%1회 묶음").arg(a->count);
  meta_->setText(meta.join(QStringLiteral(" · ")));
  meta_->setToolTip(meta_->text());
  // 담당 — [담당하기] / "누구 처리 중" [가져오기] / 내 담당
  const bool mine = isMine(*a);
  const bool other = mode_ == Mode::Alarms && !a->owner.isEmpty() && !mine;
  const bool can_claim = !mine && !other;
  ack_->setVisible(can_claim);
  ack_->setEnabled(can_claim && busy_ == 0);
  ack_->setToolTip(mode_ == Mode::Events ? QStringLiteral("담당하기 — 이 관제석의 소리 · 깜빡임을 멈춥니다(담당자 지정은 서버 준비 중)")
                                         : QStringLiteral("담당하기 — 내 담당으로 둡니다"));
  owner_->setVisible(other);
  owner_->setText(QStringLiteral("%1 처리 중").arg(a->owner));
  // 이벤트 대체 모드에는 담당자가 없어 [가져오기] 가 나올 일이 없다(담당자 지정은 서버 준비 중 — 머리의 "이벤트 대체" 칩 툴팁)
  take_->setVisible(other);
  take_->setEnabled(other && busy_ == 0);
  take_->setToolTip(QStringLiteral("다른 사람 담당을 내 담당으로 가져옵니다(감사 기록)"));
  mine_chip_->setVisible(mine);
  // 영상
  replay_sev_->setSymbol(sevIcon(a->severity), QStringLiteral("vrec"));
  replay_sev_->setText(severityName(a->severity));
  replay_time_->setText(replayStartText(a->opened_us) + QStringLiteral(" ▶"));
  replay_->setEnabled(!a->camera.isEmpty());
  // 인접 카메라
  for (QPushButton* b : nearby_buttons_) delete b;
  nearby_buttons_.clear();
  const QStringList cams = nearbyCameras(*a);
  if (live_index_ >= cams.size()) live_index_ = 0;
  for (int i = 0; i < cams.size(); ++i) {
    auto* b = smallButton(cameraName(cams[i]), nearby_box_);
    b->setObjectName(QStringLiteral("S16-02-near-%1").arg(i));
    b->setProperty("on", i == live_index_);
    b->setCheckable(true);
    b->setChecked(i == live_index_);
    connect(b, &QPushButton::clicked, this, [this, i] { pickNearby(i); });
    nearby_row_->insertWidget(1 + i, b);
    nearby_buttons_ << b;
  }
  live_label_->setText(QStringLiteral("라이브 · %1").arg(cameraName(liveCamera())));
  live_clock_->setText(ui::kit::formatTime(now(), ui::kit::TimeFormat::Time));
  refreshRec();
  if (isVisible()) {
    openLive();
    openReplay();
  }
  refreshReplay();
  refreshSop();
  refreshProcess();
}

void AlarmConsole::openReplay() {
  const Alarm* a = current();
  if (!a) return replay_player_->stop();
  replay_player_->start(a->camera, a->event_id, a->opened_us);
}

void AlarmConsole::refreshReplay() {
  const bool playing = replay_player_->state() == AlarmReplay::State::Playing;
  replay_video_->setVisible(playing);
  replay_note_->setVisible(!playing);
  replay_note_->setText(replay_player_->message());
  replay_->setProperty("replayState", static_cast<int>(replay_player_->state()));
  replay_->setProperty("replayLoops", replay_player_->loops());
}

bool AlarmConsole::liveRecording() const {
  auto it = recording_.find(liveCamera());
  return it != recording_.end() && it->second;
}

void AlarmConsole::refreshRec() {
  rec_badge_->setVisible(current() && liveRecording());
}

void AlarmConsole::refreshSop() {
  for (SopRow* b : sop_boxes_) delete b;
  sop_boxes_.clear();
  const Alarm* a = current();
  const QList<SopItem> items = a ? a->sop : QList<SopItem>{};
  const QList<bool> checks = sopChecks();
  // 캔버스 sp.pick — 담당과 상관없이 언제든 체크한다(체크 내역은 조치 완료 · 오경보 때 함께 보낸다)
  for (int i = 0; i < items.size(); ++i) {
    auto* b = new SopRow(items[i].label, sop_rows_->parentWidget());
    b->setObjectName(QStringLiteral("S16-03-item-%1").arg(i));
    b->setChecked(i < checks.size() && checks[i]);
    connect(b, &SopRow::clicked, this, [this, i] { toggleSop(i); });
    sop_rows_->addWidget(b);
    sop_boxes_ << b;
  }
  sop_none_->setVisible(a && items.isEmpty());
  sop_count_->setText(items.isEmpty() ? QString() : sopProgress(checks, static_cast<int>(items.size())));
}

QList<bool> AlarmConsole::sopChecks() const {
  const Alarm* a = current();
  if (!a) return {};
  if (auto it = sops_.find(a->id); it != sops_.end()) return it->second;
  QList<bool> out;
  for (const SopItem& s : a->sop) out << s.done;
  return out;
}

void AlarmConsole::refreshProcess() {
  const Alarm* a = current();
  const bool mine = a && isMine(*a);
  const bool process = a && canProcess(*a) && busy_ == 0;
  bool sending = false;
  for (const Send& s : pending_)
    if (a && s.alarm.id == a->id && s.kind != Send::Kind::Claim) sending = true;
  lock_note_->setVisible(a && (!mine || sending));
  lock_note_->setText(sending ? QStringLiteral("⟳ 서버 전환이 끝나면 이 처리를 보냅니다.") : QStringLiteral("담당한 뒤 처리할 수 있습니다."));
  process_box_->setVisible(mine && !sending);
  memo_->setEnabled(process);
  done_->setEnabled(process);
  false_->setEnabled(process);
  escalate_->setEnabled(process && mode_ == Mode::Alarms);
  escalate_->setToolTip(mode_ == Mode::Events ? QStringLiteral("서버 준비 중 — POST /api/v1/alarms/{id}/escalate")
                                              : QStringLiteral("상위 보고(메모 필수) — 상위 근무자에게 넘기고 내 담당은 유지합니다"));
  next_->setEnabled(queue_.size() > 1);
  false_confirm_->setVisible(process && false_ask_);
  const QString memo = a ? QString(memos_.count(a->id) ? memos_.at(a->id) : QString()) : QString();
  if (memo_->toPlainText() != memo) {
    const QSignalBlocker block(memo_);
    memo_->setPlainText(memo);
  }
  // 빠른 메모
  for (QPushButton* b : quick_buttons_) delete b;
  quick_buttons_.clear();
  if (a) {
    const QStringList quick = quickMemos(*a);
    for (int i = 0; i < quick.size(); ++i) {
      auto* b = smallButton(QStringLiteral("+ ") + quick[i], process_box_);
      b->setObjectName(QStringLiteral("S16-04-quick-%1").arg(i));
      b->setEnabled(process);
      connect(b, &QPushButton::clicked, this, [this, i] { addQuickMemo(i); });
      quick_row_->insertWidget(i, b);
      quick_buttons_ << b;
    }
  }
  refreshMemoError();
}

void AlarmConsole::refreshMemoError() {
  memo_error_->setVisible(memo_err_);
  memo_->setProperty("state", memo_err_ ? QVariant(QStringLiteral("error")) : QVariant());
  ui::kit::repolish(memo_);
}

void AlarmConsole::refreshSide() {
  const bool assigned = alarmMonitorAssigned();
  const int n = alarmMonitorNumber();
  mon_set_->setText(!assigned ? QStringLiteral("지정 안 됨") : n > 0 ? QStringLiteral("모니터 %1").arg(n) : QStringLiteral("알람 모니터"));
  mon_set_->setEnabled(assigned);
  mon_set_->setToolTip(assigned ? QStringLiteral("모니터 배치(S3-05)에서 정한 알람 모니터에 알람 화면을 띄웁니다")
                                : QStringLiteral("알람 모니터가 없습니다 — 모니터 배치(S3-05)에서 지정합니다"));
  mon_set_->setChecked(mon_on_ && assigned);
  mon_none_->setChecked(!mon_on_ || !assigned);
  const bool connected = mon_on_ && alarmMonitorConnected();
  mon_diagram_->setAlarmMonitor(connected);
  mon_label_->setText(!mon_on_   ? QStringLiteral("주 창 위 팝업")
                      : !assigned ? QStringLiteral("알람 모니터 지정 안 됨 · 주 창 위 팝업")
                      : connected ? QStringLiteral("모니터 %1 · %2 에 임시 레이어").arg(n).arg(stationName())
                                  : QStringLiteral("알람 모니터 연결 안 됨 · 지금은 주 창 위 팝업"));
  setProperty("alarmMonitor", mon_on_ && assigned ? QStringLiteral("mon") : QStringLiteral("none"));
  setProperty("alarmMonitorConnected", connected);

  ho_stack_->setCurrentIndex(ho_ == Handover::Idle ? 0 : ho_ == Handover::Done ? 2 : 1);
  ho_ask_->setEnabled(!switching_);
  ho_ask_->setToolTip(switching_ ? QStringLiteral("서버 전환 중 — 전환이 끝난 뒤 인계합니다") : QString());
  const int mine = mineCount();
  ho_logout_band_->setVisible(logout_wanted_ && mine > 0 && ho_ != Handover::Done);
  ho_logout_text_->setText(QStringLiteral("담당 알람 %1건이 남아 있습니다 — 인계한 뒤 로그아웃합니다").arg(mine));
  setProperty("logoutPending", logout_wanted_);
  ho_confirm_title_->setText(QStringLiteral("%1에게 인계할까요?").arg(ho_to_name_));
  ho_confirm_text_->setText(handoverConfirmText(mine));
  ho_error_label_->setText(ho_error_);
  ho_error_label_->setVisible(!ho_error_.isEmpty());
  ui::kit::setButtonBusy(ho_do_, ho_ == Handover::Sending);
  if (ho_ != Handover::Sending) ho_do_->setEnabled(!switching_);
  ho_done_label_->setText(ho_done_text_);
  setProperty("handover", ho_ == Handover::Idle ? QStringLiteral("idle") : ho_ == Handover::Confirm ? QStringLiteral("confirm")
                                              : ho_ == Handover::Sending                             ? QStringLiteral("sending")
                                                                                                     : QStringLiteral("done"));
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
  setProperty("alarmSound", soundActive());
  refreshHead();
  saveSettings();
}

void AlarmConsole::setBlinkEnabled(bool on) {
  if (blink_on_ == on) return;
  blink_on_ = on;
  refreshBlink();
  saveSettings();
}

void AlarmConsole::setAlarmMonitorOn(bool on) {
  mon_on_ = on;
  saveSettings();
  refreshSide();
}

std::optional<monitors::ScreenRef> AlarmConsole::assignedMonitor() const {
  // S3-05 — 창 배치 화면이 client.ini monitors/alarm_monitor 에 ScreenRef JSON(시리얼 · 이름 · 좌표)으로 남긴다
  if (deps_.settings_path.isEmpty()) return std::nullopt;
  const QString text = QSettings(deps_.settings_path, QSettings::IniFormat).value(QStringLiteral("monitors/alarm_monitor")).toString();
  if (text.isEmpty()) return std::nullopt;
  const json j = json::parse(text.toStdString(), nullptr, false);
  if (j.is_discarded() || !j.is_object()) return std::nullopt;
  monitors::ScreenRef ref = monitors::screenRefFromJson(j);
  if (ref.serial.empty() && ref.name.empty() && ref.geometry.isEmpty()) return std::nullopt;
  return ref;
}

std::vector<monitors::ScreenRef> AlarmConsole::currentScreens() const {
  if (deps_.screens) return deps_.screens();
  std::vector<monitors::ScreenRef> out;
  for (QScreen* s : QGuiApplication::screens()) out.push_back(monitors::describe(s));
  return out;
}

bool AlarmConsole::alarmMonitorAssigned() const { return assignedMonitor().has_value(); }

int AlarmConsole::alarmMonitorNumber() const {
  const auto ref = assignedMonitor();
  if (!ref) return 0;
  if (const auto at = monitors::findAssignedScreen(*ref, currentScreens())) return *at + 1;
  return ref->index >= 0 ? ref->index + 1 : 0;  // 빠져 있으면 기억한 번호
}

bool AlarmConsole::alarmMonitorConnected() const {
  const auto ref = assignedMonitor();
  return ref && monitors::findAssignedScreen(*ref, currentScreens()).has_value();
}

QScreen* AlarmConsole::alarmScreen() const {
  if (!mon_on_) return nullptr;
  const auto ref = assignedMonitor();
  if (!ref) return nullptr;
  const QList<QScreen*> screens = QGuiApplication::screens();
  const auto at = monitors::findAssignedScreen(*ref, currentScreens());
  return at && *at < screens.size() ? screens[*at] : nullptr;
}

bool AlarmConsole::hasPermission(const QString& perm) const {
  if (deps_.has_permission) return deps_.has_permission(perm);
  return !deps_.session || deps_.session->hasGlobalPermission(perm);
}

QString AlarmConsole::stationName() const {
  if (!deps_.station.isEmpty()) return deps_.station;
  if (!deps_.settings_path.isEmpty()) {
    const QString s = QSettings(deps_.settings_path, QSettings::IniFormat).value(QStringLiteral("station/name")).toString();
    if (!s.isEmpty()) return s;
  }
  return QStringLiteral("관제석 %1").arg(QSysInfo::machineHostName());
}

void AlarmConsole::saveSettings() const {
  if (deps_.settings_path.isEmpty()) return;
  QSettings ini(deps_.settings_path, QSettings::IniFormat);
  ini.setValue(QStringLiteral("alarm/sound"), sound_on_);
  ini.setValue(QStringLiteral("alarm/blink"), blink_on_);
  ini.setValue(QStringLiteral("alarm/monitor_on"), mon_on_);
}

void AlarmConsole::showToast(const QString& text) {
  toast_ = text;
  toast_label_->setText(text);
  toast_band_->setVisible(!text.isEmpty());
}

void AlarmConsole::closeToast() { showToast(QString()); }

// ---------------------------------------------------------------- 고르기

void AlarmConsole::select(const QString& id) {
  if (!find(id)) return;
  selected_ = id;
  false_ask_ = false;
  memo_err_ = false;
  live_index_ = 0;
  for (QFrame* row : row_widgets_) {
    row->setProperty("selected", row->property("alarmId").toString() == id);
    ui::kit::repolish(row);
  }
  refreshCenter();
}

void AlarmConsole::selectNext() {
  if (queue_.isEmpty()) return;
  qsizetype i = 0;
  for (; i < queue_.size(); ++i)
    if (queue_[i].id == selected_) break;
  select(queue_[(i + 1) % queue_.size()].id);
}

QString AlarmConsole::liveCamera() const {
  const Alarm* a = current();
  if (!a) return {};
  const QStringList cams = nearbyCameras(*a);
  return live_index_ >= 0 && live_index_ < cams.size() ? cams[live_index_] : a->camera;
}

void AlarmConsole::pickNearby(int index) {
  const Alarm* a = current();
  if (!a || index < 0 || index >= nearbyCameras(*a).size()) return;
  live_index_ = index;
  for (int i = 0; i < nearby_buttons_.size(); ++i) {
    nearby_buttons_[i]->setChecked(i == index);
    nearby_buttons_[i]->setProperty("on", i == index);
    ui::kit::repolish(nearby_buttons_[i]);
  }
  live_label_->setText(QStringLiteral("라이브 · %1").arg(cameraName(liveCamera())));
  if (isVisible()) openLive();
}

void AlarmConsole::toggleSop(int index) {
  const Alarm* a = current();
  if (!a || index < 0 || index >= a->sop.size()) return;
  QList<bool> checks = sopChecks();
  while (checks.size() < a->sop.size()) checks << false;
  checks[index] = !checks[index];
  sops_[a->id] = checks;
  for (int i = 0; i < sop_boxes_.size(); ++i) {
    const QSignalBlocker block(sop_boxes_[i]);
    sop_boxes_[i]->setChecked(checks.value(i));
  }
  sop_count_->setText(sopProgress(checks, static_cast<int>(a->sop.size())));
}

void AlarmConsole::addQuickMemo(int index) {
  const Alarm* a = current();
  if (!a || !canProcess(*a)) return;
  const QStringList quick = quickMemos(*a);
  if (index < 0 || index >= quick.size()) return;
  memos_[a->id] = appendMemo(memos_.count(a->id) ? memos_.at(a->id) : QString(), quick[index]);
  memo_err_ = false;
  {
    const QSignalBlocker block(memo_);
    memo_->setPlainText(memos_[a->id]);
  }
  refreshMemoError();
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
  if (memo_->isEnabled() && memo_->isVisible()) memo_->setFocus(Qt::OtherFocusReason);
}

// ---------------------------------------------------------------- 담당 · 처리

void AlarmConsole::acknowledge() {
  const Alarm* a = current();
  if (!a || isMine(*a) || (mode_ == Mode::Alarms && !a->owner.isEmpty())) return;
  send({Send::Kind::Claim, *a, {}, {}});
}

void AlarmConsole::takeOver() {
  const Alarm* a = current();
  if (!a || mode_ != Mode::Alarms || a->owner.isEmpty() || a->owner == me()) return;
  send({Send::Kind::Claim, *a, {}, {}});
}

QDialog* AlarmConsole::askAckAll() {
  const AckAllImpact impact = ackAllImpact(queue_, me());
  if (impact.targets == 0) {
    if (impact.held > 0) showToast(QStringLiteral("모두 확인은 ● 보통 알람만 — ◆ 심각 · ▲ 높음 %1건은 하나씩 담당하세요").arg(impact.held));
    return nullptr;
  }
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
  for (const Alarm& a : queue_)  // 정보 수준(● 보통)만 — ◆ 심각 · ▲ 높음은 하나씩(설계 결정 "정보 이벤트만 한 번에 확인")
    if (!a.acked && bulkAckable(a) && (a.owner.isEmpty() || a.owner == self_user)) targets << a;
  for (const Alarm& a : targets) send({Send::Kind::Claim, a, reason, {}});
}

void AlarmConsole::askFalseAlarm() {
  const Alarm* a = current();
  if (!a || !canProcess(*a)) return;
  if (!memoValid(memo_->toPlainText())) {
    memo_err_ = true;
    refreshMemoError();
    return;
  }
  false_ask_ = true;
  false_confirm_->show();
}

void AlarmConsole::cancelFalseAlarm() {
  false_ask_ = false;
  false_confirm_->hide();
}

bool AlarmConsole::closeSelected(Close how) {
  const Alarm* a = current();
  if (!a || !canProcess(*a) || busy_ > 0) return false;
  const Send::Kind kind = how == Close::Done ? Send::Kind::Done : how == Close::FalseAlarm ? Send::Kind::FalseAlarm : Send::Kind::Escalate;
  if (kind == Send::Kind::Escalate && mode_ != Mode::Alarms) return false;
  const QString memo = memo_->toPlainText().trimmed();
  // PRD R15 "처리(해결 · 오경보 · 상향)는 메모 필수" — 상위 보고도 메모 없이는 보내지 않는다(자동 문구로 채우지 않는다)
  if (!memoValid(memo)) {
    memo_err_ = true;
    refreshMemoError();
    memo_->setFocus(Qt::OtherFocusReason);
    return false;
  }
  QList<SopItem> sop = a->sop;
  const QList<bool> checks = sopChecks();
  for (int i = 0; i < sop.size(); ++i) sop[i].done = checks.value(i);
  send({kind, *a, memo, sop});
  return true;
}

void AlarmConsole::send(Send s) {
  if (!deps_.rest) return;
  const bool online = !deps_.session || deps_.session->state() == net::SessionManager::State::Online;
  if (switching_ || !online) {
    // 서버 전환 중 — 지우지 않고 모았다가 다시 로그인되면 보낸다. 담당은 이 화면에서 먼저 반영한다.
    pending_ << s;
    if (s.kind == Send::Kind::Claim)
      if (Alarm* a = find(s.alarm.id)) {
        a->acked = true;
        if (mode_ == Mode::Alarms) a->owner = me();
      }
    setSaveState(QStringLiteral("pending"), QStringLiteral("⟳ 전환 뒤 보냄 %1건").arg(pending_.size()));
    rebuildRows();
    refreshHead();
    refreshCenter();
    refreshSide();
    return;
  }

  if (mode_ == Mode::Events) {
    if (s.kind == Send::Kind::Claim) {  // 대체 모드의 담당은 이 관제석에서만
      finish(s);
      return;
    }
    // 묶음의 이벤트를 모두 확인한다(오경보는 메모 앞에 표시) — 하나라도 실패하면 실패로 본다(다시 확인해도 괜찮다)
    const QString memo = s.kind == Send::Kind::FalseAlarm ? QStringLiteral("[오경보] ") + s.memo : s.memo;
    const QStringList ids = s.alarm.event_ids.isEmpty() ? QStringList{s.alarm.id} : s.alarm.event_ids;
    ++busy_;
    setSaveState(QStringLiteral("saving"), QStringLiteral("저장 중…"));
    refreshProcess();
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
  auto sopJson = [&s] {
    json arr = json::array();
    for (const SopItem& i : s.sop) arr.push_back({{"label", ss(i.label)}, {"done", i.done}});
    return arr;
  };
  switch (s.kind) {
    case Send::Kind::Claim:
      path = QStringLiteral("/api/v1/alarms/%1/claim").arg(s.alarm.id);
      if (!s.memo.isEmpty()) body["reason"] = ss(s.memo);  // 모두 확인의 사유(서버 감사)
      break;
    case Send::Kind::Done:
      path = QStringLiteral("/api/v1/alarms/%1/resolve").arg(s.alarm.id);
      body["memo"] = ss(s.memo);
      if (!s.sop.isEmpty()) body["sop"] = sopJson();
      break;
    case Send::Kind::FalseAlarm:
      path = QStringLiteral("/api/v1/alarms/%1/resolve").arg(s.alarm.id);
      body["memo"] = ss(s.memo);
      body["result"] = "false_alarm";
      if (!s.sop.isEmpty()) body["sop"] = sopJson();
      break;
    case Send::Kind::Escalate:
      path = QStringLiteral("/api/v1/alarms/%1/escalate").arg(s.alarm.id);
      body["memo"] = ss(s.memo);
      break;
  }
  ++busy_;
  setSaveState(QStringLiteral("saving"), QStringLiteral("저장 중…"));
  refreshProcess();
  QPointer<AlarmConsole> self(this);
  deps_.rest->post(path, body, [self, s](net::ApiResult r) {
    if (!self) return;
    --self->busy_;
    if (!r.ok) {
      self->failed(s, r);
      return;
    }
    Send done = s;
    if (auto a = alarmFromJson(r.body)) {  // 서버가 바뀐 알람 행을 돌려주면 그 담당자 · 상태로
      done.alarm.owner = a->owner;
      done.alarm.state = a->state;
    }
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
          if (a->state != QLatin1String("escalated")) a->state = QStringLiteral("claimed");
        }
      }
      setSaveState(QStringLiteral("acked"), QStringLiteral("담당함 · %1").arg(ui::kit::formatTime(now(), ui::kit::TimeFormat::Time)));
      break;
    case Send::Kind::Escalate:
      // 상위 근무자에게 넘기고 내 담당은 유지한다(⇧ 표시)
      if (Alarm* a = find(s.alarm.id)) a->state = QStringLiteral("escalated");
      setSaveState(QStringLiteral("saved"), QStringLiteral("상위 보고함 · %1").arg(ui::kit::formatTime(now(), ui::kit::TimeFormat::Time)));
      showToast(QStringLiteral("%1 상위 보고함 · 담당 유지").arg(alarmNumber(s.alarm)));      break;
    case Send::Kind::Done:
    case Send::Kind::FalseAlarm: {
      queue_.erase(std::remove_if(queue_.begin(), queue_.end(), [&](const Alarm& x) { return x.id == s.alarm.id; }), queue_.end());
      memos_.erase(s.alarm.id);
      sops_.erase(s.alarm.id);
      ++today_;
      if (s.alarm.id == selected_ || !current()) {
        selected_ = queue_.isEmpty() ? QString() : queue_.first().id;  // 남은 첫 알람
        live_index_ = 0;
      }
      false_ask_ = false;
      memo_err_ = false;
      const bool done = s.kind == Send::Kind::Done;
      setSaveState(QStringLiteral("saved"), QStringLiteral("%1 · %2").arg(done ? QStringLiteral("조치 완료") : QStringLiteral("오경보"),
                                                                          ui::kit::formatTime(now(), ui::kit::TimeFormat::Time)));
      const QString no = alarmNumber(s.alarm);
      showToast(done ? QStringLiteral("%1 조치 완료 · 기록됨").arg(no) : QStringLiteral("%1 오경보로 닫음 · 기록됨").arg(no));
      break;
    }
  }
  rebuildRows();
  refreshHead();
  refreshCenter();
  refreshSide();
  setProperty("alarmSound", soundActive());
  evaluateLogout();
}

void AlarmConsole::failed(const Send& s, const net::ApiResult& r) {
  if (r.error.http_status == 0 || r.error.code == QLatin1String("offline")) {
    // 연결이 끊겼다(서버 전환) — 다시 로그인되면 보낸다
    pending_ << s;
    setSaveState(QStringLiteral("pending"), QStringLiteral("⟳ 전환 뒤 보냄 %1건").arg(pending_.size()));
    refreshProcess();
    return;
  }
  if (mode_ == Mode::Alarms) {
    // 큐를 읽은 서버의 거절 — 다시 보내도 같다: 다시 시도 띠 없이 사유를 알린다
    const int st = r.error.http_status;
    if (r.error.code == QLatin1String("memo_required") || st == 404 || st == 409) {
      fail_.reset();
      fail_band_->hide();
      setSaveState(QStringLiteral("failed"), QStringLiteral("⚠ 저장 안 됨"));
      if (st == 400) {
        memo_err_ = true;
        refreshMemoError();
        refreshProcess();
        return;
      }
      const json d = r.body.is_object() && r.body.contains("error") ? r.body["error"].value("details", json::object()) : json::object();
      QString why;
      if (st == 404)
        why = QStringLiteral("알람이 없거나 볼 권한이 없습니다");
      else if (d.is_object() && d.value("owner", json()).is_string())
        why = QStringLiteral("%1 님이 담당 중 — 먼저 가져오기").arg(QString::fromStdString(d["owner"].get<std::string>()));
      else if (d.is_object() && d.contains("state"))
        why = QStringLiteral("이미 닫힌 알람입니다");
      else
        why = QStringLiteral("그새 바뀌었습니다");
      showToast(QStringLiteral("%1 · %2 — 목록을 다시 읽습니다").arg(why, alarmNumber(s.alarm)));
      refreshProcess();
      loadQueue();
      return;
    }
  }
  QString why;
  switch (ui::kit::classifyProbe(r)) {
    case ui::kit::Probe::NoPermission: why = ui::kit::permissionTooltip(QStringLiteral("EVENT")); break;
    case ui::kit::Probe::ServerPending:
      why = QStringLiteral("서버 준비 중 — %1")
                .arg(mode_ == Mode::Events ? QStringLiteral("POST /api/v1/events/{id}/ack") : QStringLiteral("POST /api/v1/alarms/{id}/…"));
      break;
    default:
      why = r.error.http_status == 423 ? QStringLiteral("조작 잠금 중 — 잠금을 푼 뒤 다시 시도")
                                       : (r.error.message.isEmpty() ? r.error.code : r.error.message);
      break;
  }
  fail_ = s;
  fail_text_->setText(QStringLiteral("⚠ 저장 안 됨 · %1").arg(why));
  fail_band_->show();
  setSaveState(QStringLiteral("failed"), QStringLiteral("⚠ 저장 안 됨"));
  refreshProcess();
}

void AlarmConsole::setSaveState(const QString& state, const QString& text) {
  save_status_->setProperty("saveState", state);
  save_status_->setText(text);
}

void AlarmConsole::setSwitching(bool on) {
  if (switching_ == on) {
    if (on) setReceiving(false);
    return;
  }
  switching_ = on;
  setReceiving(!on);
  refreshHead();
  refreshProcess();
  refreshSide();
}

void AlarmConsole::setReceiving(bool on) {
  if (receiving_ == on) return;
  receiving_ = on;
  if (!on) stalled_since_us_ = now();
  refreshHead();
}

bool AlarmConsole::eventFilter(QObject* watched, QEvent* event) {
  switch (event->type()) {
    case QEvent::KeyPress:
    case QEvent::MouseButtonPress:
    case QEvent::Wheel:
      last_input_us_ = now();  // 순환 재개 30초는 마지막 입력부터
      break;
    default: break;
  }
  return QWidget::eventFilter(watched, event);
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

// ---------------------------------------------------------------- 교대 인계

void AlarmConsole::askHandover() {
  if (ho_ != Handover::Idle || switching_) return;
  const QString to = ho_to_->currentData().toString();
  const QString person = ho_to_->currentData(Qt::UserRole + 1).toString();
  ho_to_name_ = to.isEmpty() ? QStringLiteral("다음 근무자") : person.isEmpty() ? to : person;
  ho_error_.clear();
  ho_ = Handover::Confirm;
  refreshSide();
}

int AlarmConsole::mineCount() const {
  return static_cast<int>(std::count_if(queue_.begin(), queue_.end(), [this](const Alarm& a) { return isMine(a); }));
}

void AlarmConsole::requestLogout() {
  logout_wanted_ = true;
  evaluateLogout();
  if (logout_wanted_) focusHandover();
}

void AlarmConsole::cancelLogout() {
  if (!logout_wanted_) return;
  logout_wanted_ = false;
  refreshSide();
}

void AlarmConsole::focusHandover() {
  if (ho_ == Handover::Idle) ho_memo_->setFocus(Qt::OtherFocusReason);
}

void AlarmConsole::evaluateLogout() {
  if (!logout_wanted_) return;
  if (mode_ == Mode::Unknown && deps_.rest) return refreshSide();  // 대기열을 받은 뒤 판단한다
  if (mineCount() == 0 || ho_ == Handover::Done) {
    logout_wanted_ = false;
    refreshSide();
    emit logoutApproved();
    return;
  }
  refreshSide();
}

void AlarmConsole::cancelHandover() {
  if (ho_ != Handover::Confirm) return;
  ho_ = Handover::Idle;
  ho_error_.clear();
  refreshSide();
}

void AlarmConsole::doHandover() {
  if (ho_ != Handover::Confirm || !deps_.rest || switching_) return;
  json ids = json::array();
  for (const Alarm& a : queue_)
    if (isMine(a)) ids.push_back(ss(a.id));
  json body = {{"memo", ss(ho_memo_->toPlainText().trimmed())}, {"alarm_ids", ids}};
  const QString to = ho_to_->currentData().toString();
  if (!to.isEmpty()) body["to_user"] = ss(to);
  else body["station"] = ss(stationName());  // PRD — to_user 가 없으면 이 관제석에 다음으로 로그인한 사용자가 받는다
  ho_ = Handover::Sending;
  ho_error_.clear();
  refreshSide();
  QPointer<AlarmConsole> self(this);
  deps_.rest->post(QStringLiteral("/api/v1/handovers"), body, [self](net::ApiResult r) {
    if (!self) return;
    if (!r.ok) {
      self->ho_ = Handover::Confirm;
      const ui::kit::Probe p = ui::kit::classifyProbe(r);
      self->ho_error_ = p == ui::kit::Probe::ServerPending ? QStringLiteral("⚠ 인계 안 됨 · 서버 준비 중 — POST /api/v1/handovers")
                        : p == ui::kit::Probe::NoPermission ? QStringLiteral("⚠ 인계 안 됨 · %1").arg(ui::kit::permissionTooltip(QStringLiteral("EVENT")))
                                                            : QStringLiteral("⚠ 인계 안 됨 · %1").arg(r.error.message.isEmpty() ? r.error.code : r.error.message);
      self->refreshSide();
      return;
    }
    self->ho_ = Handover::Done;
    self->ho_done_text_ = QStringLiteral("%1 %2에게 인계됨")
                              .arg(QDateTime::fromMSecsSinceEpoch(self->now() / 1000).toString(QStringLiteral("HH:mm")), self->ho_to_name_);
    self->showToast(QStringLiteral("%1에게 인계함 · 조작 잠금").arg(self->ho_to_name_));
    self->refreshSide();
    // 이 관제석은 조작 잠금(영상 · 알람은 계속 보임) — 다음 근무자가 자기 계정으로 푼다
    emit self->intentRequested(QStringLiteral("session.controlLock"), {{QStringLiteral("on"), true}});
    // 로그아웃하려다 인계 창이 먼저 떴던 것이면 이제 로그아웃
    if (self) self->evaluateLogout();
  });
}

// ---------------------------------------------------------------- 라이브

void AlarmConsole::openLive() {
  const QString camera = liveCamera();
  if (camera == live_camera_ && (live_handle_ || !deps_.live)) return;
  closeLive();
  live_camera_ = camera;
  if (camera.isEmpty()) return;
  if (!deps_.live) {
    stage_note_->setText(QStringLiteral("영상 없음"));
    return;
  }
  const QSize px = (live_stage_->size().expandedTo(QSize(320, 180))) * devicePixelRatioF();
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
  refreshSide();  // 알람 모니터 지정(S3-05)이 바뀌었을 수 있다
  openLive();
}

void AlarmConsole::hideEvent(QHideEvent* event) {
  QWidget::hideEvent(event);
  closeLive();  // 창을 닫으면(숨기면) 영상 연결을 놓는다
}

void AlarmConsole::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  if (live_handle_ && deps_.live) deps_.live->resize(live_handle_, live_stage_->size() * devicePixelRatioF());
}

}  // namespace nvr::client::screens::alarm
