#include <QMetaMethod>

#include "screens/installers.h"
#include "screens/region_group/region_group_page.h"
#include "screens/screen_host.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// 설정 페이지 "region_group"(지역 · 그룹). settings.open {page} 로 연다.
// 카메라 추가 마법사 3/5 단계로 여는 길(머리줄에 단계 칩 · [이전] · [다음: 녹화 설정]):
//   ① region_group.wizard 의도
//   ② 마법사(설정 페이지 discovery)가 등록을 마치고 보내는 settings.open {page: region_group} — 그 페이지의 intentRequested 를
//      이름으로 듣는다(다른 화면 코드를 고치지 않고 · 모른 채). 페이지 자신의 연결(주 창 열기)이 먼저 불리고 그 뒤에 켠다.
// 다른 길(설정 목록 · 다른 화면의 settings.open)로 열면 마법사 표시는 꺼진다.
void installRegionGroup(const ScreenContext& ctx) {
  if (!ctx.host) return;
  using region_group::RegionGroupPage;
  ScreenHost* host = ctx.host;
  ui::MainWindow* window = ctx.window;
  host->addSettingsPage(QStringLiteral("region_group"), QStringLiteral("지역 · 그룹"), QStringLiteral("카메라"),
                        [ctx, host, window]() -> QWidget* {
                          auto* page = new RegionGroupPage({ctx.rest, ctx.session});
                          QObject::connect(page, &RegionGroupPage::intentRequested, host,
                                           [host](const QString& id, const QVariantMap& args) { host->invoke(id, args); });
                          QObject::connect(page, &RegionGroupPage::notice, host, [window](const QString& text) {
                            if (window) window->showNotice(text);
                          });
                          if (window)
                            QObject::connect(window, &ui::MainWindow::settingsPageOpened, page, [page](const QString& id) {
                              if (id == QLatin1String("region_group")) page->setWizard(false);
                            });
                          return page;
                        });
  auto openWizard = [window] {
    if (auto* page = window ? qobject_cast<RegionGroupPage*>(window->settingsPage(QStringLiteral("region_group"))) : nullptr)
      page->setWizard(true);
  };
  host->registerIntent(QStringLiteral("region_group.wizard"), [host, openWizard](const QVariantMap&) {
    host->invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("region_group")}});
    openWizard();
  });
  if (!window) return;
  auto* entry = new region_group::WizardEntry(openWizard, host);
  QObject::connect(window, &ui::MainWindow::settingsPageOpened, entry, [window, entry](const QString& id) {
    if (id != QLatin1String("discovery")) return;
    QWidget* wizard = window->settingsPage(id);
    if (!wizard || wizard->property("s11WizardEntry").toBool()) return;
    const QMetaObject* mo = wizard->metaObject();
    const int signal = mo->indexOfSignal("intentRequested(QString,QVariantMap)");
    const int slot = entry->metaObject()->indexOfSlot("onIntent(QString,QVariantMap)");
    if (signal < 0 || slot < 0) return;
    wizard->setProperty("s11WizardEntry", true);
    QObject::connect(wizard, mo->method(signal), entry, entry->metaObject()->method(slot));
  });
}

}  // namespace nvr::client::screens
