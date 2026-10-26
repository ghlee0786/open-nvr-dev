#include <QAction>

#include "actions/action_registry.h"
#include "layout/layout_model.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "screens/shortcuts/input_devices.h"
#include "screens/shortcuts/shortcuts_page.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// 설정 페이지 "shortcuts"(도구 › 단축키). settings.open {page: "shortcuts"} · 의도 shortcuts.open · F1(help.shortcuts)로 연다.
// "도구 › 단축키…"(settings.page.shortcuts — addSettingsPage 가 등록)의 자리는 app/menu_catalog.cpp 의 구성표가 정한다.
// 명령 팔레트 자체(Ctrl+K)는 공용 actions::CommandPalette 이고, 이 페이지의 S15-01 은 같은 검색의 미리보기다.
void installShortcuts(const ScreenContext& ctx) {
  if (!ctx.host || !ctx.window) return;
  ScreenHost* host = ctx.host;
  ui::MainWindow* window = ctx.window;
  layout::LayoutModel* model = ctx.model;
  host->addSettingsPage(QStringLiteral("shortcuts"), QStringLiteral("단축키"), QStringLiteral("도구"), [ctx, host, window, model]() -> QWidget* {
    auto* page = new shortcuts::ShortcutsPage({ctx.actions, ctx.model, ctx.sync, ctx.rest, ctx.session});
    QObject::connect(page, &shortcuts::ShortcutsPage::intentRequested, host,
                     [host](const QString& id, const QVariantMap& args) { host->invoke(id, args); });
    QObject::connect(page, &shortcuts::ShortcutsPage::tabChosen, window, [window, model](const QString& tab) {
      window->setWorkspace(Workspace::Live);
      if (model) model->setActiveTab(tab);
    });
    return page;
  });
  host->registerIntent(QStringLiteral("shortcuts.open"),
                       [host](const QVariantMap&) { host->invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("shortcuts")}}); });
  if (ctx.actions) {
    if (QAction* help = ctx.actions->action(QStringLiteral("help.shortcuts")))
      QObject::connect(help, &QAction::triggered, host, [host] { host->invoke(QStringLiteral("shortcuts.open")); });
    // S15-04 USB 조이스틱 → PTZ 동작(스틱 · 비틀기 · 버튼). 꽂히기를 2초마다 보고, 꽂힌 동안 50ms 마다 읽는다.
    auto* joystick = new shortcuts::JoystickInput(ctx.actions, shortcuts::systemInputProbe(), host);
    joystick->setObjectName(QStringLiteral("S15-04-joystick"));
    joystick->start();
  }
}

}  // namespace nvr::client::screens
