#include <QAction>
#include <QPointer>

#include "actions/action_registry.h"
#include "actions/command_palette.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "screens/shortcuts/shortcut_help.h"
#include "screens/shortcuts/shortcuts_page.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

namespace {

// 팔레트의 '화면' 결과 — 인자 없이 열 수 있는 화면만. 설정 페이지는 등록됐는지, 나머지는 의도가 있는지로 켠다
// (다른 카드가 아직 합쳐지지 않았으면 비활성 + '준비 중' 툴팁으로 보인다).
struct ScreenEntry {
  const char* id;
  const char* title;
  const char* page;    // 설정 페이지 id, 아니면 nullptr
  const char* intent;  // page 가 nullptr 일 때 부를 의도
};
constexpr ScreenEntry kScreens[] = {
    {"settings.shortcuts", "단축키", "shortcuts", nullptr},
    {"settings.camera", "카메라 설정", "camera", nullptr},
    {"settings.privacy", "PTZ · 마스킹", "privacy", nullptr},
    {"settings.discovery", "카메라 추가", "discovery", nullptr},
    {"settings.region_group", "지역 · 그룹", "region_group", nullptr},
    {"settings.roles", "사용자 · 권한", "roles", nullptr},
    {"settings.storage", "저장소", "storage", nullptr},
    {"settings.cluster", "이중화 상태", "cluster", nullptr},
    {"alarm.console", "알람 콘솔", nullptr, "alarm.console"},
    {"emap.open", "E-map", nullptr, "emap.open"},
    {"rules.open", "이벤트 규칙", nullptr, "rules.open"},
    {"audit.open", "감사 로그", nullptr, "audit.open"},
    {"bookmark.list", "북마크 · 증거 보존", nullptr, "bookmark.list"},
    {"export.requests", "반출 요청", nullptr, "export.requests"},
    {"download.open", "녹화 다운로드", nullptr, "download.open"},
    {"system.health", "시스템 상태", nullptr, "system.health"},
    {"monitors.arrange", "창 배치", nullptr, "monitors.arrange"},
};

}  // namespace

// 설정 페이지 "shortcuts"(S15 단축키) · 의도 'palette.open {query?}' · 단축키 도움말 덮개(help.shortcuts, F1).
// 명령 팔레트 자체는 조립(AppController)이 만들어 app.palette(Ctrl+K)에 잇는다 — 여기서는 주 창의 자식으로 찾아 쓴다.
// 메뉴(addMenuAction)는 넣지 않는다 — tests/app 이 주 메뉴의 하위 메뉴 수를 2개로 고정해 두었다(다른 화면과 같은 이유).
void installShortcuts(const ScreenContext& ctx) {
  if (!ctx.host || !ctx.window) return;
  ScreenHost* host = ctx.host;
  ui::MainWindow* window = ctx.window;
  actions::ActionRegistry* registry = ctx.actions;

  auto help = QPointer<shortcuts::ShortcutHelp>(new shortcuts::ShortcutHelp(registry, host->overlayParent()));
  QObject::connect(help, &shortcuts::ShortcutHelp::editRequested, host, [host] {
    host->invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("shortcuts")}});
  });
  if (registry)
    if (QAction* a = registry->action(QStringLiteral("help.shortcuts")))
      QObject::connect(a, &QAction::triggered, help, &shortcuts::ShortcutHelp::toggle);

  host->addSettingsPage(QStringLiteral("shortcuts"), QStringLiteral("단축키"), QStringLiteral("도구"),
                        [ctx, window, help]() -> QWidget* {
                          auto* page = new shortcuts::ShortcutsPage({ctx.actions, ctx.sync});
                          QObject::connect(page, &shortcuts::ShortcutsPage::notice, page, [window](const QString& text) {
                            window->showNotice(text);
                          });
                          QObject::connect(page, &shortcuts::ShortcutsPage::helpRequested, page, [help] {
                            if (help) help->open();
                          });
                          return page;
                        });

  host->registerIntent(QStringLiteral("palette.open"), [window, registry](const QVariantMap& args) {
    if (auto* palette = window->findChild<actions::CommandPalette*>())
      palette->popupWithQuery(args.value(QStringLiteral("query")).toString());
    else if (QAction* a = registry ? registry->action(QStringLiteral("app.palette")) : nullptr)
      a->trigger();
  });

  if (auto* palette = window->findChild<actions::CommandPalette*>()) {
    palette->setScreenSource([host, window] {
      QList<actions::PaletteItem> out;
      const QStringList pages = window->settingsPageIds();
      for (const ScreenEntry& e : kScreens) {
        const bool on = e.page ? pages.contains(QLatin1StringView(e.page)) : host->hasIntent(QLatin1StringView(e.intent));
        actions::PaletteItem item{actions::PaletteItem::Kind::Screen, QLatin1StringView(e.id), QString::fromUtf8(e.title),
                                  e.page ? QStringLiteral("설정") : QStringLiteral("화면"), {}};
        item.enabled = on;
        if (!on) item.disabled_reason = QStringLiteral("준비 중 — 이 화면은 아직 설치되지 않았다");
        out << item;
      }
      return out;
    });
    QObject::connect(palette, &actions::CommandPalette::screenChosen, host, [host](const QString& id) {
      for (const ScreenEntry& e : kScreens) {
        if (id != QLatin1StringView(e.id)) continue;
        if (e.page)
          host->invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QString::fromLatin1(e.page)}});
        else
          host->invoke(QString::fromLatin1(e.intent));
      }
    });
  }
}

}  // namespace nvr::client::screens
