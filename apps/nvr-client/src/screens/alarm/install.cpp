#include <memory>
#include <tuple>

#include <QAction>
#include <QApplication>
#include <QMenu>
#include <QPointer>
#include <QScreen>
#include <QSet>

#include "actions/action_registry.h"
#include "app/app_live_source.h"
#include "common/paths.h"
#include "net/session_manager.h"
#include "net/sse_client.h"
#include "screens/alarm/alarm_console.h"
#include "screens/alarm/alarm_logic.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "ui/app_bar.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// "창" 의 별도 창 = 알람 콘솔(S16). 의도 alarm.console {} · alarm.resolve {alarm_id?|alarm?, event?, camera?}(live 의 이벤트 패널이 부른다).
// 동작: alarm.ack(확인) · alarm.ack_all(모두 확인)은 기본 동작에 잇고, 조치 완료 F9 · 오경보 F10 · 다음 알람 F12 를 더한다(설계 단축키 표).
// 알람 범위(Scope::Alarm)는 이 창이 활성 창일 때만 켠다 — 작업 공간이 바뀌면 AppController 가 범위를 다시 정하므로 그 뒤에도 다시 맞춘다.
// SSE 로 확인 안 한 ◆ 심각 알람이 오면 창을 앞으로 띄운다 — S3-05 알람 모니터가 지정 · 연결되어 있으면 그 모니터로, 없으면 주 창 위.
// 창 맨 위 AppBar(콘솔이 싣는다)에 주 창 메뉴 · 작업 공간을 잇고, 교대 인계 · 로그아웃을 전역 동작으로도 등록한다.
void installAlarm(const ScreenContext& ctx) {
  using actions::Scope;
  using alarm::AlarmConsole;
  if (!ctx.host || !ctx.window) return;
  ui::MainWindow* window = ctx.window;
  ScreenHost* host = ctx.host;
  actions::ActionRegistry* actions = ctx.actions;
  const QString tool_id = QStringLiteral("alarm");
  auto console = std::make_shared<QPointer<AlarmConsole>>();

  auto open = [window, tool_id]() -> AlarmConsole* {
    QWidget* w = window->openToolWindow(tool_id);
    if (!w) return nullptr;
    w->resize(w->size().expandedTo(QSize(1440, 900)));
    return w->findChild<AlarmConsole*>(QStringLiteral("S16"));
  };
  // 심각 알람 — 콘솔을 앞으로 띄우고, 알람 모니터(S16-05 · S3-05)가 지정 · 연결되어 있으면 그 모니터로(아니면 주 창 위 팝업 그대로)
  auto raise_alarm = [open] {
    AlarmConsole* c = open();
    if (!c) return;
    if (QScreen* s = c->alarmScreen())
      if (QWidget* w = c->window(); w && w->screen() != s) w->move(s->availableGeometry().topLeft());
  };

  QList<QAction*> alarm_actions;
  if (actions) {
    for (const char* id : {"alarm.ack", "alarm.ack_all"})
      if (QAction* a = actions->action(QString::fromLatin1(id))) alarm_actions << a;
    alarm_actions << actions->add({QStringLiteral("alarm.done"), QStringLiteral("알람 조치 완료(메모 필수)"), QKeySequence(Qt::Key_F9), Scope::Alarm})
                  << actions->add({QStringLiteral("alarm.false_alarm"), QStringLiteral("알람 오경보로 닫기"), QKeySequence(Qt::Key_F10), Scope::Alarm})
                  << actions->add({QStringLiteral("alarm.next"), QStringLiteral("다음 알람"), QKeySequence(Qt::Key_F12), Scope::Alarm});
    auto on = [console](const char* id, void (*run)(AlarmConsole*)) {
      return std::make_pair(QString::fromLatin1(id), [console, run] {
        if (*console) run(*console);
      });
    };
    for (const auto& [id, run] : {on("alarm.ack", [](AlarmConsole* c) { c->acknowledge(); }),
                                  on("alarm.ack_all", [](AlarmConsole* c) { c->askAckAll(); }),
                                  on("alarm.done", [](AlarmConsole* c) { c->closeSelected(AlarmConsole::Close::Done); }),
                                  on("alarm.false_alarm", [](AlarmConsole* c) { c->askFalseAlarm(); }),
                                  on("alarm.next", [](AlarmConsole* c) { c->selectNext(); })})
      if (QAction* a = actions->action(id)) QObject::connect(a, &QAction::triggered, host, run);
  }

  // "창 › 알람 콘솔"(window.tool.alarm)
  host->addToolWindow(tool_id, QStringLiteral("알람 콘솔"), [ctx, host, window, console, alarm_actions, raise_alarm] {
    AlarmConsole::Deps d;
    d.rest = ctx.rest;
    d.session = ctx.session;
    d.live = ctx.live;
    d.model = ctx.model;  // 순환 칩(S16-00) — 레이아웃의 탭 순환 상태
    d.settings_path = appDataDir() + QStringLiteral("/client.ini");
    auto* c = new AlarmConsole(std::move(d));
    *console = c;
    QObject::connect(c, &AlarmConsole::intentRequested, host,
                     [host](const QString& id, const QVariantMap& args) { host->invoke(id, args); });
    QObject::connect(c, &AlarmConsole::logoutApproved, c, [session = ctx.session] {
      if (session) session->logout();
    });
    // 맨 위 AppBar(캔버스) — 메뉴는 주 창 메뉴와 같은 항목, 작업 공간을 누르면 주 창을 그 작업 공간으로 앞에 띄운다
    if (ui::AppBar* bar = c->appBar()) {
      ui::AppBar* main_bar = window->appBar();
      if (main_bar) bar->mainMenu()->addActions(main_bar->mainMenu()->actions());
      bar->setWorkspace(window->workspace());
      QObject::connect(window, &ui::MainWindow::workspaceChanged, bar, &ui::AppBar::setWorkspace);
      QObject::connect(bar, &ui::AppBar::workspaceRequested, window, [window](Workspace w) {
        window->setWorkspace(w);
        window->raise();
        window->activateWindow();
      });
      if (main_bar) QObject::connect(bar, &ui::AppBar::paletteRequested, main_bar, &ui::AppBar::paletteRequested);
    }
    // 동작은 주 창에 붙어 있다(WindowShortcut) — 이 별도 창에서도 단축키가 눌리게 함께 붙인다
    c->addActions(alarm_actions);
    // 숨겨 둔 창에 새 심각 알람이 오면 다시 앞으로(이미 떠 있으면 openToolWindow 는 앞으로 가져오기만 한다).
    QObject::connect(c, &AlarmConsole::criticalArrived, c, raise_alarm);
    return c;
  });

  host->registerIntent(QStringLiteral("alarm.console"), [open](const QVariantMap&) { open(); });
  host->registerIntent(QStringLiteral("alarm.resolve"), [open](const QVariantMap& args) {
    AlarmConsole* c = open();
    if (!c) return;
    QString alarm_id = args.value(QStringLiteral("alarm_id")).toString();
    if (alarm_id.isEmpty()) alarm_id = args.value(QStringLiteral("alarm")).toString();
    c->focusAlarm(alarm_id, args.value(QStringLiteral("event")).toString(), args.value(QStringLiteral("camera")).toString());
  });
  // 사용자 메뉴의 "교대 인계"(S16-06) — 콘솔을 열고 인계 메모 칸으로
  host->registerIntent(QStringLiteral("alarm.handover"), [open](const QVariantMap&) {
    if (AlarmConsole* c = open()) c->focusHandover();
  });
  // 로그아웃 전 확인 — 내 담당 알람이 남았으면 인계 칸에 "인계한 뒤 로그아웃" 을 띄우고, 인계가 끝나면(또는 담당이 없으면) 로그아웃.
  // 부르는 곳: 알람 창 AppBar 사용자 메뉴(로그아웃) · 명령 팔레트 동작 alarm.logout. 주 창 사용자 메뉴는 공용 몫(보고 요청).
  host->registerIntent(QStringLiteral("alarm.logout"), [open, session = ctx.session](const QVariantMap&) {
    if (AlarmConsole* c = open())
      c->requestLogout();  // logoutApproved → session->logout()(창을 만들 때 이었다)
    else if (session)
      session->logout();
  });
  if (actions) {
    // 명령 팔레트 · 단축키 도움말에서도 닿게(키 없음, 전역)
    for (const auto& [id, name, intent] : {std::tuple{"alarm.handover", "교대 인계", "alarm.handover"},
                                           std::tuple{"alarm.logout", "로그아웃(담당 알람은 인계 먼저)", "alarm.logout"}}) {
      QAction* a = actions->add({QString::fromLatin1(id), QString::fromUtf8(name), QKeySequence(), Scope::Global});
      QObject::connect(a, &QAction::triggered, host, [host, intent = QString::fromLatin1(intent)] { host->invoke(intent, {}); });
    }
  }

  auto apply_scope = [actions, console] {
    if (!actions) return;
    QSet<Scope> scopes = actions->activeScopes();
    const bool on = *console && (*console)->isVisible() && (*console)->isActiveWindow();
    if (on == scopes.contains(Scope::Alarm)) return;
    if (on)
      scopes.insert(Scope::Alarm);
    else
      scopes.remove(Scope::Alarm);
    actions->setActiveScopes(scopes);
  };
  QObject::connect(qApp, &QGuiApplication::focusWindowChanged, host, apply_scope);
  QObject::connect(qApp, &QApplication::focusChanged, host, apply_scope);
  QObject::connect(window, &ui::MainWindow::workspaceChanged, host, apply_scope);

  if (ctx.session) {
    QObject::connect(ctx.session, &net::SessionManager::sseEvent, host, [raise_alarm, console](const net::SseEvent& ev) {
      if (ev.event != QLatin1String("alarm")) return;
      const auto a = alarm::alarmFromJson(ev.data);
      if (!a || alarm::isClosed(*a) || a->acked || alarm::severityOf(a->severity) != alarm::Severity::Critical) return;
      if (*console && (*console)->isVisible()) return;  // 이미 떠 있으면 콘솔이 스스로 소리 · 깜빡임을 낸다
      raise_alarm();  // 콘솔을 처음 여는 첫 심각 알람도 알람 모니터로(첫 적재는 criticalArrived 를 내지 않는다)
    });
  }
}

}  // namespace nvr::client::screens
