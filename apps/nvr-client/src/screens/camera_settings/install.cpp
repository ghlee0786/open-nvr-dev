#include "app/app_live_source.h"
#include "screens/camera_settings/camera_settings_page.h"
#include "screens/camera_settings/privacy_page.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// 설정 페이지 "camera"(카메라 설정) · "privacy"(PTZ · 마스킹). settings.open {page} 로 연다.
// 카메라 설정의 [PTZ · 마스킹] 은 그 카메라로 프라이버시 페이지를 연다.
void installCameraSettings(const ScreenContext& ctx) {
  if (!ctx.host) return;
  using camera_settings::CameraSettingsPage;
  using camera_settings::PrivacyPage;
  ScreenHost* host = ctx.host;
  ui::MainWindow* window = ctx.window;
  auto intent = [host](const QString& id, const QVariantMap& args) { host->invoke(id, args); };
  auto notice = [window](const QString& text) {
    if (window) window->showNotice(text);
  };
  // 설정 메뉴 · 링크가 갈 곳이 등록돼 있는가(settings.open 은 그 설정 페이지, 그 밖은 의도) — 없으면 항목 비활성 + 툴팁
  auto can_open = [host, window](const QString& id, const QVariantMap& args) {
    if (id == QLatin1String("settings.open"))
      return window && window->settingsPageIds().contains(args.value(QStringLiteral("page")).toString());
    return host->hasIntent(id);
  };

  host->addSettingsPage(QStringLiteral("camera"), QStringLiteral("카메라 설정"), QStringLiteral("카메라"),
                        [ctx, host, window, intent, notice, can_open]() -> QWidget* {
                          auto* page = new CameraSettingsPage({ctx.rest, ctx.session, can_open});
                          QObject::connect(page, &CameraSettingsPage::intentRequested, host, intent);
                          QObject::connect(page, &CameraSettingsPage::notice, host, notice);
                          QObject::connect(page, &CameraSettingsPage::privacyRequested, host, [host, window](const QString& camera) {
                            host->invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("privacy")}});
                            if (auto* p = window ? qobject_cast<PrivacyPage*>(window->settingsPage(QStringLiteral("privacy"))) : nullptr)
                              p->setCamera(camera);
                          });
                          return page;
                        });
  host->addSettingsPage(QStringLiteral("privacy"), QStringLiteral("PTZ · 마스킹"), QStringLiteral("카메라"),
                        [ctx, host, window, intent, notice, can_open]() -> QWidget* {
                          auto* page = new PrivacyPage({ctx.rest, ctx.live, ctx.session, can_open});
                          QObject::connect(page, &PrivacyPage::intentRequested, host, intent);
                          QObject::connect(page, &PrivacyPage::notice, host, notice);
                          // 설정 메뉴의 카메라 묶음 · [카메라 설정] — 같은 카메라 · 그 묶음으로 카메라 설정을 연다
                          QObject::connect(page, &PrivacyPage::cameraSettingsRequested, host,
                                           [host, window](const QString& camera, const QString& section) {
                                             host->invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("camera")}});
                                             auto* p = window ? qobject_cast<CameraSettingsPage*>(window->settingsPage(QStringLiteral("camera")))
                                                              : nullptr;
                                             if (!p) return;
                                             p->setSection(section);
                                             if (!camera.isEmpty()) p->setCamera(camera);
                                           });
                          return page;
                        });
}

}  // namespace nvr::client::screens
