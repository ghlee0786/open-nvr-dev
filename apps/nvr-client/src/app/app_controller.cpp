#include "app/app_controller.h"

#include <algorithm>
#include <utility>

#include <QAction>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QSignalBlocker>
#include <QTabBar>
#include <QTimer>
#include <QVBoxLayout>

#include "actions/command_palette.h"
#include "app/app_live_source.h"
#include "common/json_util.h"
#include "common/paths.h"
#include "common/product.h"
#include "gridview/grid_view.h"
#include "layout/layout_model.h"
#include "layout/layout_sync.h"
#include "monitors/screen_source.h"
#include "monitors/window_manager.h"
#include "net/rest_layout_remote.h"
#include "net/session_manager.h"
#include "sysmon/local_resource_sampler.h"
#include "sysmon/server_health.h"
#include "ui/app_bar.h"
#include "ui/main_window.h"
#include "ui/theme.h"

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
    default: return {};
  }
}

AppController::AppController(Options options, QObject* parent)
    : QObject(parent), options_(options), session_(new net::SessionManager(this)),
      remote_(new net::RestLayoutRemote(session_, this)), model_(new layout::LayoutModel(this)),
      sync_(new layout::LayoutSync(model_, remote_, appDataDir() + QStringLiteral("/layout-cache.json"), this)),
      actions_(new actions::ActionRegistry(this)), live_(new AppLiveSource(session_, this)),
      sampler_(new sysmon::LocalResourceSampler(this)), health_timer_(new QTimer(this)),
      window_(new ui::MainWindow),
      overlay_(options.latency_overlay ? video::OverlayMode::Summary : video::OverlayMode::Off) {
  actions::registerDefaults(*actions_);
  // 레지스트리는 위젯을 모른다 — 창에 붙여야 단축키가 눌린다.
  for (const actions::ActionDef& d : actions_->all()) window_->addAction(actions_->action(d.id));

  // 라이브 작업 공간 = 탭 바 + 활성 탭 그리드
  live_page_ = new QWidget;
  live_page_->setObjectName(QStringLiteral("livePage"));
  live_layout_ = new QVBoxLayout(live_page_);
  live_layout_->setContentsMargins(0, 0, 0, 0);
  live_layout_->setSpacing(0);
  tab_bar_ = new QTabBar(live_page_);
  tab_bar_->setObjectName(QStringLiteral("liveTabs"));
  tab_bar_->setExpanding(false);
  live_layout_->addWidget(tab_bar_);
  window_->setWorkspaceWidget(Workspace::Live, live_page_);
  connect(tab_bar_, &QTabBar::currentChanged, this, [this](int i) {
    if (i >= 0) model_->setActiveTab(tab_bar_->tabData(i).toString());
  });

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
    showActiveTab();
  });
  connect(windows_, &monitors::WindowManager::tabReattached, this, &AppController::showActiveTab);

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

  connect(model_, &layout::LayoutModel::tabsChanged, this, [this] {
    refreshTabs();
    showActiveTab();
  });
  connect(model_, &layout::LayoutModel::activeTabChanged, this, [this] {
    refreshTabs();
    showActiveTab();
  });
  connect(model_, &layout::LayoutModel::replaced, this, &AppController::onLayoutReplaced);
  connect(model_, &layout::LayoutModel::shortcutsChanged, this, &AppController::applyShortcutsFromLayout);
  connect(actions_, &actions::ActionRegistry::keysChanged, this, [this] {
    if (!applying_keys_) model_->setShortcuts(actions_->userOverrides());
  });
  connect(sync_, &layout::LayoutSync::pendingChanged, this, &AppController::refreshStatus);

  connect(window_, &ui::MainWindow::workspaceChanged, this,
          [this](Workspace w) { actions_->setActiveScopes(scopesFor(w)); });
  actions_->setActiveScopes(scopesFor(window_->workspace()));

  connect(session_, &net::SessionManager::stateChanged, this, &AppController::refreshStatus);
  connect(session_, &net::SessionManager::loggedIn, this, [this] {
    const QString title = QStringLiteral("%1 — %2").arg(QLatin1StringView(kProductName), qs(session_->loginInfo().user.username));
    window_->appBar()->setTitle(title);
    window_->setWindowTitle(title);
    if (!sync_started_) {
      sync_started_ = true;
      sync_->start();  // 캐시 → 서버 판(→ onLayoutReplaced 가 단축키 · 분리 창을 되살린다)
    }
    fetchCameras();
    pollHealth();
  });
  connect(session_, &net::SessionManager::sessionRestored, this, [this] {
    refreshStatus();
    fetchCameras();
  });
  connect(session_, &net::SessionManager::failedOver, this,
          [this](const QString&, const QUrl&, const QString& notice) { window_->showNotice(notice, 10000); });
  connect(session_, &net::SessionManager::loginFailed, this, &AppController::loginFailed);
  connect(session_, &net::SessionManager::sseEvent, this, &AppController::onSse);

  connect(sampler_, &sysmon::LocalResourceSampler::updated, window_->appBar(), &ui::AppBar::setResources);
  health_timer_->setInterval(options_.health_interval_ms);
  connect(health_timer_, &QTimer::timeout, this, &AppController::pollHealth);
  connect(window_->appBar(), &ui::AppBar::resourceScopeChanged, this, [this](ResourceScope s) {
    if (s == ResourceScope::Server) pollHealth();
  });

  connectActions();
  buildMenu();
  buildStatusBar();
  refreshTabs();
  showActiveTab();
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
      if (!activeTab().isEmpty()) model_->setGridSize(activeTab(), n, n);
    });
  for (int n = 1; n <= 9; ++n)
    on(QStringLiteral("tab.goto.%1").arg(n), [this, n] {
      const auto& tabs = model_->layout().tabs;
      if (n <= static_cast<int>(tabs.size())) model_->setActiveTab(qs(tabs[static_cast<size_t>(n - 1)].id));
    });
  on(QStringLiteral("tab.next"), [this] { stepTab(1); });
  on(QStringLiteral("tab.prev"), [this] { stepTab(-1); });
  on(QStringLiteral("tab.new"), [this] {
    const QString id = model_->addTab(QStringLiteral("탭 %1").arg(model_->layout().tabs.size() + 1));
    model_->setActiveTab(id);
  });
  on(QStringLiteral("tab.close"), [this] {
    if (model_->layout().tabs.size() > 1) model_->removeTab(activeTab());  // 마지막 탭은 남긴다
  });
  on(QStringLiteral("tab.rename"), [this] {
    const layout::Tab* t = model_->tab(activeTab());
    if (!t) return;
    bool ok = false;
    const QString name = QInputDialog::getText(window_, QStringLiteral("탭 이름 바꾸기"), QStringLiteral("이름"),
                                               QLineEdit::Normal, qs(t->name), &ok);
    if (ok && !name.trimmed().isEmpty()) model_->renameTab(activeTab(), name.trimmed());
  });
  // 순환 켬/끔만 레이아웃에 남긴다. 탭을 실제로 돌리는 화면(S2)은 2차다.
  on(QStringLiteral("tab.rotation.toggle"), [this] {
    const layout::Layout& l = model_->layout();
    model_->setRotation(!l.rotation_enabled, l.pause_on_event);
    window_->showNotice(model_->layout().rotation_enabled ? QStringLiteral("탭 순환 켬") : QStringLiteral("탭 순환 끔"));
  });

  auto onGrid = [&](const QString& id, auto fn) {
    on(id, [this, fn] {
      if (grid_) fn(grid_.data());
    });
  };
  onGrid(QStringLiteral("tile.select.up"), [](gridview::GridView* g) { g->moveSelection(-1, 0); });
  onGrid(QStringLiteral("tile.select.down"), [](gridview::GridView* g) { g->moveSelection(1, 0); });
  onGrid(QStringLiteral("tile.select.left"), [](gridview::GridView* g) { g->moveSelection(0, -1); });
  onGrid(QStringLiteral("tile.select.right"), [](gridview::GridView* g) { g->moveSelection(0, 1); });
  onGrid(QStringLiteral("tile.maximize"), [](gridview::GridView* g) { g->maximizeSelected(); });
  onGrid(QStringLiteral("tile.restore"), [](gridview::GridView* g) { g->restoreMaximized(); });
  onGrid(QStringLiteral("tile.clear"), [](gridview::GridView* g) { g->clearSelected(); });
  onGrid(QStringLiteral("grid.merge"), [](gridview::GridView* g) { g->mergeSelection(); });
  onGrid(QStringLiteral("grid.unmerge"), [](gridview::GridView* g) { g->unmergeSelected(); });

  for (int step : {1, -1})
    on(step > 0 ? QStringLiteral("window.detach.next") : QStringLiteral("window.detach.prev"), [this, step] {
      if (activeTab().isEmpty()) return;
      windows_->detachTab(activeTab(), step);
      showActiveTab();
    });

  // 누를 때마다 끔 → 요약 → 자세히 → 끔
  on(QStringLiteral("live.latency_overlay"), [this] { setOverlay(video::nextOverlayMode(overlay_)); });
  setOverlay(overlay_);  // 메뉴 글자에 지금 단계를 보인다
}

void AppController::buildMenu() {
  QMenu* m = window_->appBar()->mainMenu();
  auto add = [&](const char* id) {
    if (QAction* a = actions_->action(QString::fromLatin1(id))) m->addAction(a);
  };
  for (const char* id : {"workspace.live", "workspace.playback", "workspace.events", "workspace.settings",
                         "workspace.diagnostics"})
    add(id);
  m->addSeparator();
  for (const char* id : {"app.palette", "app.fullscreen", "theme.toggle", "live.latency_overlay", "window.detach.next",
                         "window.detach.prev"})
    add(id);
  m->addSeparator();
  QAction* quit = m->addAction(QStringLiteral("종료"));
  quit->setObjectName(QStringLiteral("app.quit"));
  connect(quit, &QAction::triggered, window_, &QWidget::close);
}

void AppController::buildStatusBar() {
  conn_label_ = new QLabel(window_);
  conn_label_->setObjectName(QStringLiteral("statusConnection"));
  node_label_ = new QLabel(window_);
  node_label_->setObjectName(QStringLiteral("statusNode"));
  pending_label_ = new QLabel(QStringLiteral("저장 대기"), window_);
  pending_label_->setObjectName(QStringLiteral("statusPending"));
  pending_label_->setToolTip(QStringLiteral("레이아웃 변경을 아직 서버에 저장하지 못했다"));
  window_->addStatusWidget(pending_label_);
  window_->addStatusWidget(node_label_);
  window_->addStatusWidget(conn_label_);
  refreshStatus();
}

void AppController::refreshStatus() {
  if (!conn_label_) return;
  switch (session_->state()) {
    case State::LoggedOut: conn_label_->setText(QStringLiteral("로그아웃됨")); break;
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

QString AppController::activeTab() const { return qs(model_->layout().active_tab); }

void AppController::refreshTabs() {
  const QSignalBlocker block(tab_bar_);
  while (tab_bar_->count() > 0) tab_bar_->removeTab(0);
  for (const layout::Tab& t : model_->layout().tabs) {
    const int i = tab_bar_->addTab(qs(t.name));
    tab_bar_->setTabData(i, qs(t.id));
    if (t.id == model_->layout().active_tab) tab_bar_->setCurrentIndex(i);
  }
}

void AppController::showActiveTab() {
  const QString tab = activeTab();
  const bool detached = !tab.isEmpty() && windows_ && windows_->windowForTab(tab);
  if (live_content_ && grid_ && grid_->tabId() == tab && !detached) return;
  if (live_content_ && !grid_ && live_content_->property("nvrTab").toString() == tab &&
      live_content_->property("nvrDetached").toBool() == detached)
    return;
  delete live_content_;  // 그리드면 그 라이브를 닫는다
  grid_ = nullptr;
  if (!tab.isEmpty() && !detached) {
    grid_ = makeGrid(tab);
    live_content_ = grid_;
  } else {
    auto* label = new QLabel(detached ? QStringLiteral("이 탭은 분리된 창에 표시 중이다") : QStringLiteral("탭이 없다"));
    label->setAlignment(Qt::AlignCenter);
    label->setProperty("nvrTab", tab);
    label->setProperty("nvrDetached", detached);
    live_content_ = label;
  }
  live_layout_->addWidget(live_content_, 1);
  if (grid_) grid_->setFocus();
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
    for (const json& c : r.body) {
      if (!c.is_object()) continue;
      const QString id = jstr(c, "id");
      if (id.isEmpty()) continue;
      self->cameras_[id] = {jstr(c, "name")};
      self->camera_order_ << id;
    }
    // 이름을 다시 그린다(setCameraInfo 가 타일을 다시 맞춘다)
    for (gridview::GridView* g : self->grids()) self->applyCameraInfo(g);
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
  }
}

void AppController::onLayoutReplaced() {
  applyShortcutsFromLayout();
  // 로그인 뒤 서버 판(또는 캐시 · 409 병합)이 들어오면 분리 창을 그 판대로 되살린다.
  const json& windows = model_->layout().windows;
  if (windows != windows_->toJson()) windows_->restore(windows);
  refreshTabs();
  showActiveTab();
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
  if (grid_ && grid_->currentCell()) {
    at = *grid_->currentCell();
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

}  // namespace nvr::client::app
