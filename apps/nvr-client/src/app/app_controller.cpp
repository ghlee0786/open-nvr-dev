#include "app/app_controller.h"

#include <algorithm>
#include <functional>
#include <utility>

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QInputDialog>
#include <QKeyEvent>
#include <QDateTime>
#include <QFile>
#include <kcrypto/kcrypto.h>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QTabBar>
#include <QTimer>

#include "actions/command_palette.h"
#include "app/about_dialog.h"
#include "app/app_live_source.h"
#include "app/login_dialog.h"
#include "app/menu_catalog.h"
#include "common/json_util.h"
#include "common/paths.h"
#include "nvrcore/encoding.h"
#include "common/product.h"
#include "gridview/grid_view.h"
#include "layout/layout_model.h"
#include "layout/layout_sync.h"
#include "monitors/screen_source.h"
#include "monitors/window_manager.h"
#include "net/rest_layout_remote.h"
#include "net/session_manager.h"
#include "screens/installers.h"
#include "screens/live/live_page.h"
#include "screens/login/lock_manager.h"
#include "screens/screen_host.h"
#include "sysmon/local_resource_sampler.h"
#include "sysmon/server_health.h"
#include "ui/app_bar.h"
#include "ui/icons.h"
#include "ui/main_window.h"
#include "ui/theme.h"

#include <nvr_buildinfo.h>

namespace nvr::client::app {

using nlohmann::json;
using actions::Scope;
using State = net::SessionManager::State;

namespace {

// SSE · REST JSON 은 모양이 틀려도 예외 없이 읽는다.
QString jstr(const json& j, const char* key) {
  auto it = j.find(key);
  return it != j.end() && it->is_string() ? qs(it->get<std::string>()) : QString();
}

int64_t ji64(const json& j, const char* key) {
  auto it = j.find(key);
  return it != j.end() && it->is_number_integer() ? it->get<int64_t>() : 0;
}

}  // namespace

QSet<Scope> AppController::scopesFor(Workspace w) {
  switch (w) {
    case Workspace::Live: return {Scope::Grid, Scope::Live};
    case Workspace::Playback: return {Scope::Playback};
    case Workspace::Settings: return {Scope::Settings};
    default: return {};
  }
}

// 사용자마다 레이아웃 캐시(spare 19) — 이름에는 사용자 id 를 그대로 쓰지 않고 SHA-256(kcrypto) 앞 16자. id 가 비거나 해시를
// 못 하면 빈 경로 = 캐시를 쓰지 않는다(사용자끼리 한 파일을 나누지 않게).
QString AppController::layoutCachePath(const std::string& user_id) {
  if (user_id.empty()) return {};
  uint8_t h[32];
  if (kc_sha256(reinterpret_cast<const uint8_t*>(user_id.data()), user_id.size(), h) != KC_OK) return {};
  return appDataDir() + QStringLiteral("/layout-cache-%1.json").arg(QString::fromStdString(nvr::hexEncode(h).substr(0, 16)));
}

AppController::AppController(Options options, QObject* parent)
    : QObject(parent), options_(options), session_(new net::SessionManager(this)),
      remote_(new net::RestLayoutRemote(session_, this)), model_(new layout::LayoutModel(this)),
      sync_(new layout::LayoutSync(model_, remote_, appDataDir() + QStringLiteral("/layout-cache.json"), this)),
      actions_(new actions::ActionRegistry(this)), live_(new AppLiveSource(session_, this)),
      sampler_(new sysmon::LocalResourceSampler(this)), health_timer_(new QTimer(this)),
      window_(new ui::MainWindow),
      overlay_(options.latency_overlay ? video::OverlayMode::Summary : video::OverlayMode::Off) {
  // 옛 판의 PC 공용 레이아웃 캐시(앞 사용자 카메라 배치가 남은 앱 자기 파일) — 사용자별 캐시로 바뀌어 지운다(spare 19)
  QFile::remove(appDataDir() + QStringLiteral("/layout-cache.json"));
  actions::registerDefaults(*actions_);
  // 레지스트리는 위젯을 모른다 — 창에 붙여야 단축키가 눌린다.
  for (const actions::ActionDef& d : actions_->all()) window_->addAction(actions_->action(d.id));

  screens_ = new screens::ScreenHost(window_, actions_, this);
  // 라이브 작업 공간 = 탭 바 + 활성 탭 그리드. 그리드는 분리 창과 같은 makeGrid 로 만든다.
  live_page_ = new screens::live::LivePage(
      model_, [this](const QString& tab) { return makeGrid(tab); },
      [this](const QString& tab) { return windows_ && windows_->windowForTab(tab); });
  screens_->setWorkspacePage(Workspace::Live, live_page_);

  windows_ = new monitors::WindowManager(
      new monitors::QtScreenSource(this), window_,
      [this](const QString& tab) {
        const layout::Tab* t = model_->tab(tab);
        if (!t) return monitors::TabContent{};
        return monitors::TabContent{makeGrid(tab), qs(t->name)};
      },
      this);
  connect(windows_, &monitors::WindowManager::windowsChanged, this, [this] {
    model_->setWindows(windows_->toJson());
    live_page_->showActiveTab();
  });
  connect(windows_, &monitors::WindowManager::tabReattached, live_page_, &screens::live::LivePage::showActiveTab);

  palette_ = new actions::CommandPalette(actions_, window_);
  palette_->setCameraSource([this] {
    QList<actions::PaletteItem> out;
    for (const QString& id : camera_order_)
      out.push_back({actions::PaletteItem::Kind::Camera, id, cameras_[id].name, QStringLiteral("카메라"), {}});
    return out;
  });
  palette_->setTabSource([this] {
    QList<actions::PaletteItem> out;
    for (const layout::Tab& t : model_->layout().tabs)
      out.push_back({actions::PaletteItem::Kind::Tab, qs(t.id), qs(t.name), QStringLiteral("탭"), {}});
    return out;
  });
  connect(palette_, &actions::CommandPalette::cameraChosen, this, &AppController::placeCamera);
  connect(palette_, &actions::CommandPalette::tabChosen, this, [this](const QString& tab) {
    window_->setWorkspace(Workspace::Live);
    model_->setActiveTab(tab);
  });
  connect(window_->appBar(), &ui::AppBar::paletteRequested, palette_, &actions::CommandPalette::popup);

  connect(model_, &layout::LayoutModel::tabsChanged, this, &AppController::refreshLive);
  connect(model_, &layout::LayoutModel::activeTabChanged, this, &AppController::refreshLive);
  connect(model_, &layout::LayoutModel::replaced, this, &AppController::onLayoutReplaced);
  connect(model_, &layout::LayoutModel::shortcutsChanged, this, &AppController::applyShortcutsFromLayout);
  connect(actions_, &actions::ActionRegistry::keysChanged, this, [this] {
    if (!applying_keys_) model_->setShortcuts(actions_->userOverrides());
  });
  connect(sync_, &layout::LayoutSync::pendingChanged, this, &AppController::refreshStatus);

  connect(window_, &ui::MainWindow::workspaceChanged, this,
          [this](Workspace w) { actions_->setActiveScopes(scopesFor(w)); });
  actions_->setActiveScopes(scopesFor(window_->workspace()));
  window_->installEventFilter(this);

  connect(session_, &net::SessionManager::stateChanged, this, &AppController::refreshStatus);
  connect(session_, &net::SessionManager::loggedIn, this, [this] {
    const QString title = QStringLiteral("%1 — %2").arg(QLatin1StringView(kProductName), qs(session_->loginInfo().user.username));
    window_->appBar()->setTitle(title);
    window_->setWindowTitle(title);
    if (!sync_started_) {
      sync_started_ = true;
      // 사용자마다 캐시 — 앞 사용자의 올리지 못한 판이 이 계정으로 올라가지 않게(spare 19)
      sync_->setCachePath(layoutCachePath(session_->loginInfo().user.id));
      sync_->start();  // 캐시 → 서버 판(→ onLayoutReplaced 가 단축키 · 분리 창을 되살린다)
    }
    fetchCameras();
    pollHealth();
    checkServerVersion();
    installScreens();
    // S1-01: AppBar 사용자 "이름 ▾" — 메뉴는 세션 잠금 · 로그아웃(키맵 동작 그대로라 키 · 사용 가능 여부가 같다)
    window_->appBar()->setUser(qs(session_->loginInfo().user.username));
    window_->appBar()->setCrumb(qs(session_->loginInfo().site.name));  // 사이트(관제센터) 이름 — 비면 숨는다(PRD R12 로그인 응답)
    QMenu* user_menu = window_->appBar()->userMenu();
    user_menu->clear();  // 다시 로그인 — 레지스트리 동작은 메뉴 것이 아니라 지워지지 않는다
    for (const char* id : {"app.lock", "alarm.logout"})
      if (QAction* a = actions_->action(QString::fromLatin1(id))) user_menu->addAction(a);
  });
  connect(session_, &net::SessionManager::stateChanged, this, [this](net::SessionManager::State s) {
    if (s != net::SessionManager::State::LoggedOut) return;
    window_->appBar()->setUser({});
    window_->appBar()->setCrumb({});
    window_->setWorkspace(Workspace::Live);  // 다음 사용자는 첫 작업 공간에서(앞 사용자가 머문 곳 아님, spare 26)
    // 로그아웃 — 대기 중 저장 취소 · 모델 비움. 다음 로그인(같은 사용자든 다른 사용자든)에서 그 사용자 판부터 다시(spare 19)
    if (sync_started_) {
      sync_started_ = false;
      sync_->stop();
    }
  });
  connect(session_, &net::SessionManager::sessionRestored, this, [this] {
    refreshStatus();
    fetchCameras();
  });
  connect(session_, &net::SessionManager::failedOver, this,
          [this](const QString&, const QUrl&, const QString& notice) { window_->showNotice(notice, 10000); });
  // 실패 뒤 대화 상자를 다시 여는 쪽은 문장만 넘긴다 — 코드(틀림 · 잠김 · 지문)는 여기서 대화 상자에 맡겨 둔다
  connect(session_, &net::SessionManager::loginFailed, this, &LoginDialog::rememberFailure);
  connect(session_, &net::SessionManager::loginFailed, this, &AppController::loginFailed);
  // 로그인 중 대화 상자는 로그인이 끝나면(성공 · 실패 · 로그아웃) 닫는다
  connect(session_, &net::SessionManager::stateChanged, this, [this](State s) {
    if (s == State::LoggingIn || !login_progress_) return;
    login_progress_->hide();
    login_progress_->deleteLater();
  });
  connect(session_, &net::SessionManager::trustFailuresChanged, this, &AppController::refreshTrustWarning);
  connect(session_, &net::SessionManager::sseEvent, this, &AppController::onSse);

  connect(sampler_, &sysmon::LocalResourceSampler::updated, window_->appBar(), &ui::AppBar::setResources);
  health_timer_->setInterval(options_.health_interval_ms);
  connect(health_timer_, &QTimer::timeout, this, &AppController::pollHealth);
  connect(window_->appBar(), &ui::AppBar::resourceScopeChanged, this, [this](ResourceScope s) {
    if (s == ResourceScope::Server) pollHealth();
  });

  connectActions();
  // 레지스트리 밖의 메뉴 항목 — 단축키 · 명령 팔레트 대상이 아니라 메뉴에만 있다
  quit_ = new QAction(QStringLiteral("종료"), this);
  quit_->setObjectName(QStringLiteral("app.quit"));
  connect(quit_, &QAction::triggered, window_, &QWidget::close);
  about_ = new QAction(QStringLiteral("정보…"), this);
  about_->setObjectName(QStringLiteral("help.about"));
  connect(about_, &QAction::triggered, this, [this] {
    // 형상 출력(R21.3 · V5) — 실행 파일 해시 · 매니페스트 · 무결성 구성 · [지금 검증]
    AboutDialog::Deps d;
    d.can_verify = session_->hasGlobalPermission(QStringLiteral("system.config"));  // PRD 2459 「관리자가 지금 검증」
    auto* dlg = new AboutDialog(std::move(d), window_);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->open();
  });
  buildMenu();
  connect(screens_, &screens::ScreenHost::menuChanged, this, &AppController::buildMenu);
  buildStatusBar();
  refreshLive();
}

AppController::~AppController() {
  sampler_->stop();
  // 그리드가 라이브를 닫으므로 창들을 소스보다 먼저 지운다.
  delete windows_;
  windows_ = nullptr;
  delete window_;
  window_ = nullptr;
  delete live_;
  live_ = nullptr;
}

void AppController::start(const QStringList& servers, const QString& user, const QString& password) {
  window_->resize(1280, 800);
  window_->show();
  if (!sampler_->isRunning()) sampler_->start(1000);
  health_timer_->start();
  // S0 로그인 대화 상자를 '로그인 중'(입력 막음)으로 주 창 위에 둔다. 주 창의 활성은 빼앗지 않는다.
  if (!login_progress_) {
    login_progress_ = new LoginDialog(window_);
    login_progress_->setObjectName(QStringLiteral("loginProgress"));
    login_progress_->setAttribute(Qt::WA_ShowWithoutActivating);
    login_progress_->setGeometry(window_->geometry());
    login_progress_->show();
  }
  login_progress_->setServers(servers);
  login_progress_->setUser(user);
  login_progress_->setStatus(screens::login::LoginScreen::Status::Busy);
  session_->login(servers, user, password);
}

void AppController::connectActions() {
  auto on = [this](const QString& id, auto fn) {
    if (QAction* a = actions_->action(id)) connect(a, &QAction::triggered, this, fn);
  };
  for (Workspace w : {Workspace::Live, Workspace::Playback, Workspace::Events, Workspace::Settings,
                      Workspace::Diagnostics})
    on(QStringLiteral("workspace.") + workspaceId(w), [this, w] { window_->setWorkspace(w); });
  on(QStringLiteral("app.fullscreen"), [this] {
    if (window_->isFullScreen())
      window_->showNormal();
    else
      window_->showFullScreen();
  });
  on(QStringLiteral("theme.toggle"), [] { ui::ThemeManager::instance().toggle(); });

  for (int n = 1; n <= 8; ++n)
    on(QStringLiteral("grid.layout.%1x%1").arg(n), [this, n] {
      if (activeTab().isEmpty()) return;
      const QStringList hidden = model_->setGridSize(activeTab(), n, n);
      if (!hidden.isEmpty())  // 넘친 카메라는 탭에 숨김으로 남는다(디자인 S1-03) — 알린다
        window_->showNotice(QStringLiteral("카메라 %1대 숨김 — 분할을 늘리면 다시 보입니다").arg(hidden.size()), 10000);
    });
  for (int n = 1; n <= 9; ++n)
    on(QStringLiteral("tab.goto.%1").arg(n), [this, n] {
      const auto& tabs = model_->layout().tabs;
      if (detachedFocused()) return;
      if (n <= static_cast<int>(tabs.size())) model_->setActiveTab(qs(tabs[static_cast<size_t>(n - 1)].id));
    });
  on(QStringLiteral("tab.next"), [this] { if (!detachedFocused()) stepTab(1); });
  on(QStringLiteral("tab.prev"), [this] { if (!detachedFocused()) stepTab(-1); });
  on(QStringLiteral("tab.new"), [this] {
    if (detachedFocused()) return;
    const QString id = model_->addTab(QStringLiteral("탭 %1").arg(model_->layout().tabs.size() + 1));
    model_->setActiveTab(id);
  });
  on(QStringLiteral("tab.close"), [this] {
    if (model_->layout().tabs.size() > 1) model_->removeTab(activeTab());  // 마지막 탭은 남긴다
  });
  on(QStringLiteral("tab.rename"), [this] {
    const QString id = activeTab();  // 대화 상자가 뜨면 활성 창이 바뀐다 — 처음 잡은 탭을 끝까지 쓴다(t183)
    const layout::Tab* t = model_->tab(id);
    if (!t) return;
    bool ok = false;
    const QString name = QInputDialog::getText(window_, QStringLiteral("탭 이름 바꾸기"), QStringLiteral("이름"),
                                               QLineEdit::Normal, qs(t->name), &ok);
    if (ok && !name.trimmed().isEmpty()) model_->renameTab(id, name.trimmed());
  });
  // 순환 켬/끔만 레이아웃에 남긴다. 탭을 실제로 돌리는 화면(S2)은 2차다.
  on(QStringLiteral("tab.rotation.toggle"), [this] {
    const layout::Layout& l = model_->layout();
    model_->setRotation(!l.rotation_enabled, l.pause_on_event);
    window_->showNotice(model_->layout().rotation_enabled ? QStringLiteral("탭 순환 켬") : QStringLiteral("탭 순환 끔"));
  });

  auto onGrid = [&](const QString& id, auto fn) {
    on(id, [this, fn, id] {
      gridview::GridView* g = activeGrid();
      const QWidget* w = QApplication::activeWindow();
      qCDebug(gridview::lcKeys).noquote() << "동작" << id << "활성 창" << (!w ? "없음" : w == window_ ? "주 창" : "분리 창")
                                          << "격자" << (g ? g->tabId() : QStringLiteral("없음"));
      if (g) fn(g);
    });
  };
  onGrid(QStringLiteral("tile.select.up"), [](gridview::GridView* g) { g->moveSelection(-1, 0); });
  onGrid(QStringLiteral("tile.select.down"), [](gridview::GridView* g) { g->moveSelection(1, 0); });
  onGrid(QStringLiteral("tile.select.left"), [](gridview::GridView* g) { g->moveSelection(0, -1); });
  onGrid(QStringLiteral("tile.select.right"), [](gridview::GridView* g) { g->moveSelection(0, 1); });
  onGrid(QStringLiteral("tile.maximize"), [](gridview::GridView* g) { g->maximizeSelected(); });
  onGrid(QStringLiteral("tile.restore"), [](gridview::GridView* g) { g->restoreMaximized(); });
  on(QStringLiteral("app.back"), [this] { stepBack(); });
  on(QStringLiteral("settings.save"), [this] { saveSettingsPage(); });
  onGrid(QStringLiteral("tile.clear"), [](gridview::GridView* g) { g->clearSelected(); });

  for (int step : {1, -1})
    on(step > 0 ? QStringLiteral("window.detach.next") : QStringLiteral("window.detach.prev"), [this, step] {
      if (activeTab().isEmpty()) return;
      windows_->detachTab(activeTab(), step);
      live_page_->showActiveTab();
    });

  // 누를 때마다 끔 → 요약 → 자세히 → 끔
  on(QStringLiteral("live.latency_overlay"), [this] { setOverlay(video::nextOverlayMode(overlay_)); });
  setOverlay(overlay_);  // 메뉴 글자에 지금 단계를 보인다
}

QTabBar* AppController::tabBar() const { return live_page_->tabBar(); }

// 그리드 동작이 작용할 격자 — 분리 창이 활성이면 그 창의 격자, 아니면 주 창 라이브 격자(E2E-KEY-07 · SB7 「포커스 창에만」)
gridview::GridView* AppController::activeGrid() const {
  if (QWidget* w = QApplication::activeWindow(); w && w != window_)
    if (auto* g = w->findChild<gridview::GridView*>()) return g;
  return live_page_->activeGrid();
}

void AppController::installScreens() {
  if (screens_installed_) return;
  screens_installed_ = true;
  screen_ctx_ = {session_, session_->rest(), model_, sync_, actions_, window_, windows_, live_, screens_};
  screens::installAll(screen_ctx_);
  // 화면 모듈이 등록한 동작도 창에 붙여야 단축키가 눌린다(이미 붙은 것은 Qt 가 거른다)
  for (const actions::ActionDef& d : actions_->all()) window_->addAction(actions_->action(d.id));
  // 분리 창에도 그리드 동작을 — WindowShortcut 은 붙은 창이 활성일 때만 눌린다(E2E-KEY-07)
  QList<QAction*> grid;
  for (const actions::ActionDef& d : actions_->all())
    if (d.scope == actions::Scope::Grid) grid << actions_->action(d.id);
  windows_->setWindowActions(grid);
  buildMenu();
}

void AppController::buildMenu() {
  QMenu* m = window_->appBar()->mainMenu();
  // 메뉴 이름의 하위 메뉴 9개는 한 번만 만들고, 다시 만들 때는 비우고 채운다 — 알람 창 AppBar 가 mainMenu() 의 항목(하위 메뉴)을
  // 복사해 두므로(screens/alarm/install.cpp) 하위 메뉴 자체는 그대로 둔다.
  if (!m->findChild<QMenu*>(QStringLiteral("menu_파일"), Qt::FindDirectChildrenOnly))
    for (const QString& name : screens::ScreenHost::menuNames())
      m->addMenu(name)->setObjectName(QStringLiteral("menu_") + name);

  auto actionOf = [this](const QString& id) -> QAction* {
    if (QAction* a = actions_->action(id)) return a;
    if (id == quit_->objectName()) return quit_;
    if (id == about_->objectName()) return about_;
    return nullptr;
  };
  auto withIcon = [](QAction* a, const QString& icon) {
    if (!icon.isEmpty()) a->setIcon(ui::themedIcon(icon));
    return a;
  };
  // 묶음 사이에만 구분선 — 앞에 항목이 있고 이 묶음에서 첫 항목을 넣을 때 하나
  struct Filler {
    QMenu* menu;
    bool any = false, need_separator = false;
    void beginGroup() { need_separator = any; }
    void place(QAction* a) {
      if (need_separator) menu->addSeparator();
      need_separator = false;
      any = true;
      menu->addAction(a);
    }
  };
  // 표에 있는 id(하위 메뉴 안 포함) — 화면 모듈 항목에서 겹치는 것을 뺀다
  QSet<QString> listed;
  std::function<void(const MenuGroups&)> collect = [&](const MenuGroups& groups) {
    for (const auto& group : groups)
      for (const MenuItem& it : group) {
        listed.insert(it.id);
        collect(it.groups);
      }
  };
  std::function<void(QMenu*, const QString&, const MenuGroups&)> fill = [&](QMenu* menu, const QString& name,
                                                                          const MenuGroups& groups) {
    Filler f{menu};
    for (const auto& group : groups) {
      f.beginGroup();
      for (const MenuItem& it : group) {
        if (!it.submenu.isEmpty()) {
          auto* sub = new QMenu(it.submenu, menu);
          sub->setObjectName(QStringLiteral("menu_") + name + QLatin1Char('_') + it.submenu);
          fill(sub, name, it.groups);
          if (sub->isEmpty())
            delete sub;
          else
            f.place(withIcon(sub->menuAction(), it.icon));
        } else if (it.id == kScreenItems) {
          // 화면 모듈이 넣은 것(표에 이미 있는 id 는 빼고) — menuGroup 이 같은 것끼리 처음 나온 차례로 한 묶음
          QStringList order;
          std::map<QString, QList<QAction*>> by_group;
          for (const QString& id : screens_->menuActions(name)) {
            QAction* a = listed.contains(id) ? nullptr : actionOf(id);
            if (!a) continue;
            const QString g = screens_->menuGroup(id);
            if (!order.contains(g)) order << g;
            by_group[g] << withIcon(a, menuIcon(id));
          }
          for (const QString& g : order) {
            f.beginGroup();
            for (QAction* a : by_group[g]) f.place(a);
          }
          f.beginGroup();
        } else if (QAction* a = actionOf(it.id)) {
          f.place(withIcon(a, it.icon));
        }
      }
    }
  };
  for (const MenuSpec& spec : menuCatalog()) {
    QMenu* sub = m->findChild<QMenu*>(QStringLiteral("menu_") + spec.name, Qt::FindDirectChildrenOnly);
    if (!sub) continue;
    // 안의 하위 메뉴(그리드 · 탭 · PTZ)는 지우고, 동작은 떼기만 한다(레지스트리 · 조립이 소유)
    qDeleteAll(sub->findChildren<QMenu*>(Qt::FindDirectChildrenOnly));
    sub->clear();
    listed.clear();
    collect(spec.groups);
    fill(sub, spec.name, spec.groups);
  }
}

void AppController::buildStatusBar() {
  conn_label_ = new QLabel(window_);
  conn_label_->setObjectName(QStringLiteral("statusConnection"));
  node_label_ = new QLabel(window_);
  node_label_->setObjectName(QStringLiteral("statusNode"));
  pending_label_ = new QLabel(QStringLiteral("저장 대기"), window_);
  pending_label_->setObjectName(QStringLiteral("statusPending"));
  pending_label_->setToolTip(QStringLiteral("레이아웃 변경을 아직 서버에 저장하지 못했다"));
  trust_label_ = new QLabel(window_);
  trust_label_->setObjectName(QStringLiteral("statusTrust"));
  trust_label_->hide();
  window_->addStatusWidget(trust_label_);
  security_label_ = new QLabel(window_);
  security_label_->setObjectName(QStringLiteral("statusSecurity"));
  security_label_->setTextFormat(Qt::PlainText);  // 계정 이름은 로그인 시도자가 정한 값 — 서식 · 링크로 해석하지 않는다
  security_label_->hide();
  window_->addStatusWidget(security_label_);
  window_->addStatusWidget(pending_label_);
  window_->addStatusWidget(node_label_);
  window_->addStatusWidget(conn_label_);
  refreshStatus();
  refreshTrustWarning();
}

void AppController::refreshTrustWarning() {
  const auto& failures = session_->trustFailures();
  QStringList lines;
  QSet<QString> nodes;
  for (const net::TrustFailure& f : failures) {
    nodes.insert(f.host_port);
    lines << QStringLiteral("%1 · %2 · %3")
                 .arg(f.host_port, f.code, QDateTime::fromMSecsSinceEpoch(f.at_us / 1000).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
  }
  trust_label_->setText(QStringLiteral("▲ 인증서 확인 필요 · 노드 %1대").arg(nodes.size()));
  trust_label_->setToolTip(QStringLiteral("인증서를 믿을 수 없어 연결하지 않은 노드\n") + lines.join(QLatin1Char('\n')));
  trust_label_->setVisible(!failures.isEmpty());
}

bool AppController::locked() const {
  const auto* lock = screens_->findChild<screens::login::LockManager*>(QStringLiteral("lockManager"));
  return lock && lock->isLocked();
}

void AppController::refreshStatus() {
  if (!conn_label_) return;
  switch (session_->state()) {
    case State::LoggedOut:
      conn_label_->setText(QStringLiteral("로그아웃됨"));
      security_lines_.clear();  // 다음 사용자에게 앞 관리 세션의 통보를 남기지 않는다
      security_critical_ = false;
      security_label_->hide();
      security_label_->clear();
      security_label_->setToolTip({});
      security_label_->setProperty("severity", QVariant());
      break;
    case State::LoggingIn: conn_label_->setText(QStringLiteral("로그인 중…")); break;
    case State::Online: conn_label_->setText(QStringLiteral("연결됨")); break;
    case State::Reconnecting: conn_label_->setText(QStringLiteral("다시 연결 중…")); break;
  }
  const QString node = session_->activeNodeId();
  node_label_->setText(session_->state() == State::LoggedOut ? QString()
                       : !node.isEmpty()                    ? QStringLiteral("노드 %1").arg(node)
                                                            : session_->activeUrl().authority());
  pending_label_->setVisible(sync_->dirty());
}

// 탭 · 분할 동작(tab.* · grid.layout · window.detach/send · live.undo)과 placeCamera 가 작용할 탭 — 분리 창이 활성이면 그 창의 탭,
// 아니면 주 창 활성 탭(E2E-KEY-07 · SB7 5 「Ctrl+4 → 분리 창만」, t183 MAJOR · 총괄 (나))
QString AppController::activeTab() const {
  if (const QString t = windows_->tabOfWindow(QApplication::activeWindow()); !t.isEmpty()) return t;
  return qs(model_->layout().active_tab);
}

// 분리 창이 포커스다 — 탭 이동 · 새 탭(Alt+N · Ctrl+Tab · Ctrl+T)은 주 창 탭을 바꾸지 않는다(분리 창은 탭 하나만 보인다, 디자인 SB7)
bool AppController::detachedFocused() const { return !windows_->tabOfWindow(QApplication::activeWindow()).isEmpty(); }

void AppController::refreshLive() {
  live_page_->refreshTabs();
  live_page_->showActiveTab();
}

gridview::GridView* AppController::makeGrid(const QString& tab) {
  auto* g = new gridview::GridView(model_, tab, live_);
  g->setOverlayMode(overlay_);
  applyCameraInfo(g);
  for (const auto& [camera, on] : recording_) g->setRecording(camera, on);
  std::erase_if(grids_, [](const QPointer<gridview::GridView>& p) { return p.isNull(); });
  grids_.emplace_back(g);
  return g;
}

void AppController::applyCameraInfo(gridview::GridView* g) {
  g->setCameraInfo([this](const QString& camera) {
    auto it = cameras_.find(camera);
    return gridview::CameraLabel{it != cameras_.end() && !it->second.name.isEmpty() ? it->second.name : camera, {}};
  });
}

QList<gridview::GridView*> AppController::grids() const {
  QList<gridview::GridView*> out;
  for (const auto& g : grids_)
    if (g) out.push_back(g);
  return out;
}

void AppController::fetchCameras() {
  QPointer<AppController> self(this);
  session_->rest()->get(QStringLiteral("/api/v1/cameras"), [self](net::ApiResult r) {
    if (!self || !r.ok || !r.body.is_array()) return;
    self->cameras_.clear();
    self->camera_order_.clear();
    std::map<QString, QString> record_profiles;  // 라이브 타일 MAIN/SUB 판정(STREAM_INFO profile 토큰과 비교, U-054 S6)
    for (const json& c : r.body) {
      if (!c.is_object()) continue;
      const QString id = jstr(c, "id");
      if (id.isEmpty()) continue;
      self->cameras_[id] = {jstr(c, "name")};
      self->camera_order_ << id;
      if (const QString rec = jstr(c, "record_profile"); !rec.isEmpty()) record_profiles[id] = rec;
    }
    self->live_->setRecordProfiles(std::move(record_profiles));
    // 이름을 다시 그린다(setCameraInfo 가 타일을 다시 맞춘다)
    for (gridview::GridView* g : self->grids()) self->applyCameraInfo(g);
  });
}

void AppController::checkServerVersion() {
  QPointer<AppController> self(this);
  session_->rest()->get(QStringLiteral("/api/v1/system/version"), [self](net::ApiResult r) {
    if (!self || !r.ok || !r.body.is_object() || !r.body.contains("version") || !r.body["version"].is_string()) return;
    const QString server = qs(r.body["version"].get<std::string>());
    const QString mine = QStringLiteral(NVR_PRODUCT_VERSION);
    if (server == mine) return;
    self->window_->showNotice(
        QStringLiteral("⚠ 서버 제품 버전 %1 · 이 클라이언트 %2 — 버전이 다릅니다. 같은 판으로 맞추세요").arg(server, mine), 30000);
  });
}

void AppController::pollHealth() {
  if (session_->state() != State::Online) return;
  QPointer<AppController> self(this);
  session_->rest()->get(QStringLiteral("/api/v1/system/health"), [self](net::ApiResult r) {
    if (self && r.ok) self->window_->appBar()->setResources(sysmon::fromHealthJson(r.body));
  });
}

void AppController::onSse(const net::SseEvent& ev) {
  const json& d = ev.data;
  if (!d.is_object()) return;
  if (ev.event == QLatin1String("recording_state")) {
    const QString camera = jstr(d, "camera");
    if (camera.isEmpty()) return;
    const bool on = jstr(d, "state") == QLatin1String("recording");
    recording_[camera] = on;
    for (gridview::GridView* g : grids()) g->setRecording(camera, on);
  } else if (ev.event == QLatin1String("event")) {
    const QString camera = jstr(d, "camera_id");
    if (camera.isEmpty()) return;
    for (gridview::GridView* g : grids()) g->flashEvent(camera, jstr(d, "type"), ji64(d, "start_us"));
  } else if (ev.event == QLatin1String("security_alert") && jstr(d, "kind") == QLatin1String("account_locked")) {
    // 계정 잠김 즉시 통보(R8.5) — 관리 세션에만 온다. 모달 없이 상태 표시줄에 남긴다
    const QString user = jstr(d, "user");
    const bool critical = jstr(d, "severity") == QLatin1String("critical");
    security_critical_ = security_critical_ || critical;
    security_lines_ << QStringLiteral("%1 · %2 · %3%4")
                           .arg(QDateTime::fromMSecsSinceEpoch(ji64(d, "ts_us") / 1000).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")),
                                user, jstr(d, "ip"), critical ? QStringLiteral(" · 관리 권한 계정") : QString());
    security_label_->setText(QStringLiteral("%1 계정 잠김 %2건 · 마지막 %3")
                                 .arg(security_critical_ ? QStringLiteral("◆") : QStringLiteral("▲"))
                                 .arg(security_lines_.size())
                                 .arg(user));
    // 툴팁은 늘 리치 텍스트로 그려지므로(<qt>) 글은 이스케이프해 글자 그대로 보인다
    security_label_->setToolTip(QStringLiteral("<qt>계정 잠김 통보(시각 · 계정 · 접속 IP)<br>") +
                                security_lines_.join(QLatin1Char('\n')).toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")) +
                                QStringLiteral("</qt>"));
    security_label_->setProperty("severity", security_critical_ ? QStringLiteral("critical") : QStringLiteral("warning"));
    security_label_->show();
  }
}

void AppController::onLayoutReplaced() {
  applyShortcutsFromLayout();
  // 로그인 뒤 서버 판(또는 캐시 · 409 병합)이 들어오면 분리 창을 그 판대로 되살린다.
  const json& windows = model_->layout().windows;
  if (windows != windows_->toJson()) windows_->restore(windows);
  refreshLive();
}

void AppController::applyShortcutsFromLayout() {
  const auto& shortcuts = model_->layout().shortcuts;
  if (shortcuts == actions_->userOverrides()) return;
  applying_keys_ = true;
  actions_->applyUserOverrides(shortcuts);  // 모르는 id · 충돌은 건너뛰되 레이아웃에서 지우지는 않는다
  applying_keys_ = false;
}

void AppController::placeCamera(const QString& camera) {
  window_->setWorkspace(Workspace::Live);
  const QString tab = activeTab();
  const layout::Tab* t = model_->tab(tab);
  if (!t) return;
  // 선택한 칸, 없으면 첫 빈 칸, 그것도 없으면 왼쪽 위(x = 열, y = 행)
  QPoint at(0, 0);
  if (gridview::GridView* g = activeGrid(); g && g->currentCell()) {
    at = *g->currentCell();
  } else {
    auto empty = std::find_if(t->grid.cells.begin(), t->grid.cells.end(), [](const layout::Cell& c) { return !c.camera; });
    if (empty != t->grid.cells.end()) at = QPoint(empty->c, empty->r);
  }
  model_->setCellCamera(tab, at.y(), at.x(), camera);
}

void AppController::stepTab(int delta) {
  const auto& tabs = model_->layout().tabs;
  const int n = static_cast<int>(tabs.size());
  if (n == 0) return;
  int i = 0;
  while (i < n && tabs[static_cast<size_t>(i)].id != model_->layout().active_tab) ++i;
  model_->setActiveTab(qs(tabs[static_cast<size_t>(((i + delta) % n + n) % n)].id));
}

void AppController::setOverlay(video::OverlayMode mode) {
  overlay_ = mode;
  for (gridview::GridView* g : grids()) g->setOverlayMode(mode);
  if (QAction* a = actions_->action(QStringLiteral("live.latency_overlay"))) {
    const char* step = mode == video::OverlayMode::Off ? "끔" : mode == video::OverlayMode::Summary ? "요약" : "자세히";
    a->setText(QStringLiteral("지연 측정 오버레이: %1").arg(QString::fromUtf8(step)));
  }
}

bool AppController::eventFilter(QObject* watched, QEvent* event) {
  if (watched == window_ && event->type() == QEvent::KeyPress) {
    const auto* k = static_cast<QKeyEvent*>(event);
    if (!k->isAutoRepeat())
      if (QAction* a = actions_->unhandledAction(k->keyCombination())) {
        a->trigger();
        return true;
      }
  }
  return QObject::eventFilter(watched, event);
}

void AppController::stepBack() {
  gridview::GridView* g = window_->workspace() == Workspace::Live ? activeGrid() : nullptr;
  if (g && g->maximizedCell())
    g->restoreMaximized();
  else if (window_->isFullScreen())
    window_->showNormal();
}

void AppController::saveSettingsPage() {
  QWidget* page = window_->settingsPage(window_->currentSettingsPage());
  if (!page) return;
  for (QAbstractButton* b : page->findChildren<QAbstractButton*>())
    if (b->objectName().endsWith(QLatin1String("-save")) && b->isVisible() && b->isEnabled()) return b->click();
}

}  // namespace nvr::client::app
