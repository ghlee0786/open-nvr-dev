#include "screens/live/live_screen.h"

#include <algorithm>

#include <QAction>
#include <QDateTime>
#include <QDockWidget>
#include <QPointer>
#include <QStatusBar>
#include <QToolBar>
#include <QVBoxLayout>

#include "actions/action_registry.h"
#include "common/json_util.h"
#include "gridview/grid_view.h"
#include "layout/layout_model.h"
#include "layout/layout_sync.h"
#include "monitors/window_manager.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/live/alarm_memo.h"
#include "screens/live/event_panel.h"
#include "screens/live/failover_banner.h"
#include "screens/live/live_page.h"
#include "screens/live/live_rotation.h"
#include "screens/live/live_status.h"
#include "screens/live/live_timeline.h"
#include "screens/live/live_toolbar.h"
#include "screens/live/ptz_panel.h"
#include "screens/screen_host.h"
#include "ui/kit/format_time.h"
#include "ui/kit/style.h"
#include "ui/kit/toast.h"
#include "ui/main_window.h"

namespace nvr::client::screens::live {

using nlohmann::json;
using State = net::SessionManager::State;

namespace {

constexpr int kHealthMs = 5000;

QToolBar* topBar(ui::MainWindow* window, const QString& id, QWidget* content) {
  auto* bar = new QToolBar(window);
  bar->setObjectName(id);
  bar->setMovable(false);
  bar->setFloatable(false);
  bar->toggleViewAction()->setVisible(false);  // 창 오른쪽 클릭 메뉴에 끄기 항목을 두지 않는다
  bar->setContextMenuPolicy(Qt::PreventContextMenu);
  ui::kit::setThemedStyle(bar, QStringLiteral("QToolBar { border: none; padding: 0; spacing: 0; background: {{tb}}; }"));
  bar->addWidget(content);
  bar->setContentsMargins(0, 0, 0, 0);  // 캔버스: 배너 · 도구줄이 창 폭 끝까지 붙는다(도구줄 기본 여백 없이)
  if (bar->layout()) {
    bar->layout()->setContentsMargins(0, 0, 0, 0);
    bar->layout()->setSpacing(0);
  }
  window->addToolBar(Qt::TopToolBarArea, bar);
  return bar;
}

// 지금 붙은 노드가 아닌 첫 노드(이중화의 상대) — 이름 · 역할
std::pair<QString, QString> peerOf(net::SessionManager* s) {
  if (!s) return {};
  const QString active = s->activeNodeId();
  for (const auto& node : s->nodes())
    if (qs(node.id) != active && !node.id.empty()) return {qs(node.id), qs(node.role)};
  return {};
}

// 타일 쪽(GridView)의 전환 표시(setFailover)는 다른 작업이 병렬로 넣고 있다. 그 함수가 있는 판 · 없는 판 어느 쪽과
// 합쳐져도 빌드되도록 있을 때만 부른다(없으면 배너만 전환을 보인다).
template <class Grid>
void setGridFailover(Grid* g, bool on) {
  if constexpr (requires { g->setFailover(on); })
    if (g) g->setFailover(on);
}

}  // namespace

LiveScreen::LiveScreen(const ScreenContext& ctx, LivePage* page, QObject* parent)
    : QObject(parent), ctx_(ctx), page_(page), toolbar_(new LiveToolbar(ctx.model)), banner_(new FailoverBanner),
      events_(new EventPanel(ctx.rest)), ptz_(new PtzPanel(ctx.rest)), timeline_(new LiveTimeline(ctx.rest, ctx.model)),
      status_(new LiveStatusBar), rotation_(new TabRotation(ctx.model, this)) {
  // 위쪽: 서버 전환 배너(모든 작업 공간) → 줄바꿈 → 라이브 도구줄(라이브일 때만). 도크 위를 가로질러 캔버스처럼 창 폭 전체.
  banner_->setAutoHide(false);
  banner_->show();
  banner_bar_ = topBar(ctx_.window, QStringLiteral("S1-17-bar"), banner_);
  ctx_.window->addToolBarBreak(Qt::TopToolBarArea);
  controls_bar_ = topBar(ctx_.window, QStringLiteral("S1-toolbar-bar"), toolbar_);
  banner_bar_->setVisible(false);
  connect(banner_, &FailoverBanner::stateChanged, this, [this](const QString& s) {
    banner_bar_->setVisible(!s.isEmpty());
    status_->setFailover(s, banner_->target());  // S1-16 노드 표기도 함께(캔버스 nodeTx)
    setGridFailover(page_->activeGrid(), s == QLatin1String("switching"));  // T12 — 정지 화면 · REC 자리 "확인 중"
    if (memo_) memo_->setSwitching(s == QLatin1String("switching"));
    refreshTabStatus();
  });

  connect(toolbar_, &LiveToolbar::editRequested, this,
          [this] { ctx_.host->invoke(QStringLiteral("grid.edit"), {{QStringLiteral("tab"), qs(ctx_.model->layout().active_tab)}}); });
  connect(toolbar_, &LiveToolbar::rotationToggleRequested, this, [this] { trigger("tab.rotation.toggle"); });
  connect(toolbar_, &LiveToolbar::detachRequested, this, [this] { trigger("window.detach.next"); });
  connect(toolbar_, &LiveToolbar::paletteRequested, this, [this] {
    if (ctx_.host->hasIntent(QStringLiteral("palette.open")))
      ctx_.host->invoke(QStringLiteral("palette.open"));
    else
      trigger("app.palette");
  });
  connect(toolbar_, &LiveToolbar::presetApplied, this, [this](const QString&, const QStringList& overflow) {
    if (overflow.isEmpty()) return;
    QStringList names;
    for (const QString& c : overflow) names << cameraName(c);
    ctx_.window->showNotice(QStringLiteral("칸이 모자라 카메라 %1대가 빠졌다: %2").arg(overflow.size()).arg(names.join(QStringLiteral(", "))),
                            10000);
  });

  connect(page_, &LivePage::tabClosed, this, &LiveScreen::onTabClosed);
  connect(page_, &LivePage::gridEditRequested, this,
          [this](const QString& tab) { ctx_.host->invoke(QStringLiteral("grid.edit"), {{QStringLiteral("tab"), tab}}); });
  connect(page_, &LivePage::detachRequested, this, [this](const QString& tab, int step) {
    if (!ctx_.windows) return;
    ctx_.windows->detachTab(tab, step);
    page_->showActiveTab();
  });
  connect(page_, &LivePage::renameRequested, this, [this](const QString& tab) {
    ctx_.model->setActiveTab(tab);  // 이름 바꾸기 동작은 활성 탭을 바꾼다
    trigger("tab.rename");
  });
  connect(page_, &LivePage::gridChanged, this, [this](gridview::GridView* g) {
    setGridFailover(g, banner_->switching());
    if (g) g->setTileLocked(locked_);
  });
  connect(page_, &LivePage::selectedCameraChanged, this,
          [this](const QString& camera) { ptz_->setCamera(camera, cameraName(camera)); });

  // 오른쪽 도크 = 실시간 이벤트 + PTZ(캔버스의 오른쪽 열)
  auto* right = new QWidget;
  right->setObjectName(QStringLiteral("S1-right"));
  right->setMinimumWidth(260);
  right->setMaximumWidth(330);
  auto* rbox = new QVBoxLayout(right);
  rbox->setContentsMargins(0, 0, 0, 0);
  rbox->setSpacing(0);
  rbox->addWidget(events_, 1);
  rbox->addWidget(ptz_);
  dock_ = ctx_.host->addRightDock(QStringLiteral("events"), QStringLiteral("실시간 이벤트"), right);
  dock_->setTitleBarWidget(new QWidget(dock_));  // 머리는 패널 안에 있다(제목 · 미확인 · ? · 닫기)
  connect(events_, &EventPanel::closeRequested, this, [this] { setEventsOpen(false); });
  connect(events_, &EventPanel::playRequested, this, [this](const QString& camera, qint64 at) {
    ctx_.host->invoke(QStringLiteral("playback.open"),
                      {{QStringLiteral("cameras"), QStringList{camera}}, {QStringLiteral("at_us"), at}});
  });
  connect(events_, &EventPanel::alarmResolveRequested, this, &LiveScreen::openMemo);
  connect(events_, &EventPanel::criticalPendingChanged, rotation_, &TabRotation::setAlarmPending);
  connect(events_, &EventPanel::notice, ctx_.window, [this](const QString& t) { ctx_.window->showNotice(t); });
  connect(ptz_, &PtzPanel::notice, ctx_.window, [this](const QString& t) { ctx_.window->showNotice(t); });

  ctx_.host->addBottomPanel(Workspace::Live, timeline_);
  connect(timeline_, &LiveTimeline::openRequested, this, [this](const QStringList& cameras, qint64 at) {
    ctx_.host->invoke(QStringLiteral("playback.open"), {{QStringLiteral("cameras"), cameras}, {QStringLiteral("at_us"), at}});
  });
  connect(banner_, &FailoverBanner::gapRequested, this, [this](qint64 from, qint64) {
    ctx_.host->invoke(QStringLiteral("playback.open"), {{QStringLiteral("cameras"), timeline_->cameras()},
                                                       {QStringLiteral("at_us"), from}});
  });

  // 상태 표시줄 — 기본 항목(저장 대기 · 노드 · 연결) 왼쪽에, 알림 글자 자리를 남긴 채
  ctx_.window->statusBar()->insertPermanentWidget(0, status_);
  health_timer_.setInterval(kHealthMs);
  connect(&health_timer_, &QTimer::timeout, this, &LiveScreen::pollHealth);
  health_timer_.start();
  tiles_timer_.setInterval(1000);
  connect(&tiles_timer_, &QTimer::timeout, this, &LiveScreen::refreshStatus);
  tiles_timer_.start();

  connect(rotation_, &TabRotation::statusChanged, this, &LiveScreen::refreshTabStatus);
  if (ctx_.sync) {
    connect(ctx_.sync, &layout::LayoutSync::pendingChanged, this, &LiveScreen::refreshTabStatus);
    connect(ctx_.sync, &layout::LayoutSync::saved, this, [this] {
      saved_us_ = QDateTime::currentMSecsSinceEpoch() * 1000;
      refreshTabStatus();
    });
  }

  if (ctx_.actions) {
    const auto add = [this](const char* id, const char* name, const char* key, actions::Scope scope) {
      const bool fresh = !ctx_.actions->action(QLatin1StringView(id));
      QAction* a = ctx_.actions->add({QLatin1StringView(id), QString::fromUtf8(name), QKeySequence::fromString(QLatin1StringView(key)), scope});
      return fresh ? a : nullptr;
    };
    if (QAction* undo = add("live.undo", "되돌리기(탭 닫기)", "Ctrl+Z", actions::Scope::Grid))
      connect(undo, &QAction::triggered, this, [this] {
        if (ui::kit::Toast* t = lastUndo()) t->undo();
      });
    if (QAction* toggle = add("live.events.toggle", "실시간 이벤트 패널", "Ctrl+E", actions::Scope::Live))
      connect(toggle, &QAction::triggered, this, [this] { setEventsOpen(!events_open_); });
    // 보기 메뉴에는 아직 넣지 않는다 — 조립 시험이 화면 모듈의 메뉴 항목이 없다고 가정한다(DECISIONS 14). 키 · 명령 팔레트로 연다.
  }

  // 조작 잠금 — login 모듈이 먼저 설치된다(installAll 순서와 상관없게 이름으로 찾는다. 없으면 잠금 반응 없음)
  if (QObject* lock = ctx_.host->findChild<QObject*>(QStringLiteral("lockManager")))
    if (lock->metaObject()->indexOfSignal("lockChanged(nvr::client::screens::login::LockManager::Kind)") >= 0)
      connect(lock, SIGNAL(lockChanged(nvr::client::screens::login::LockManager::Kind)), this, SLOT(onLockChanged()));

  // 알람 조치 메모 창을 바로 연다(명령 팔레트 · E2E) — {alarm, event, camera, type?, at_us?}
  ctx_.host->registerIntent(QStringLiteral("live.alarmMemo"), [this](const QVariantMap& args) {
    LiveEvent ev;
    ev.alarm = args.value(QStringLiteral("alarm")).toString();
    ev.id = args.value(QStringLiteral("event")).toString();
    ev.camera = args.value(QStringLiteral("camera")).toString();
    ev.type = args.value(QStringLiteral("type")).toString();
    ev.at_us = args.value(QStringLiteral("at_us")).toLongLong();
    if (ev.at_us <= 0) ev.at_us = QDateTime::currentMSecsSinceEpoch() * 1000;
    if (!ev.alarm.isEmpty() && !ev.id.isEmpty()) openMemo(ev);
  });
  ctx_.host->registerIntent(QStringLiteral("live.focusCamera"), [this](const QVariantMap& args) {
    focusCamera(args.value(QStringLiteral("camera")).toString());
  });

  if (ctx_.session) {
    connect(ctx_.session, &net::SessionManager::stateChanged, this, &LiveScreen::onSessionState);
    connect(ctx_.session, &net::SessionManager::failedOver, this,
            [this](const QString& node, const QUrl& url) { banner_->finish(node.isEmpty() ? url.authority() : node); });
    connect(ctx_.session, &net::SessionManager::sessionRestored, this, [this] {
      banner_->finish({});  // 노드가 바뀌었으면 failedOver 가 먼저 끝냈다
      setGridFailover(page_->activeGrid(), false);
      events_->reload();
      fetchCameras();
      pollHealth();
    });
    connect(ctx_.session, &net::SessionManager::sseEvent, this, &LiveScreen::onSse);
  }
  connect(ctx_.window, &ui::MainWindow::workspaceChanged, this, &LiveScreen::applyWorkspace);
  applyWorkspace();
  events_->setCameraNames([this](const QString& c) { return cameraName(c); });
  timeline_->setCameraNames([this](const QString& c) { return cameraName(c); });
  events_->reload();
  timeline_->refresh();
  fetchCameras();
  pollHealth();
  onSessionState();
  refreshStatus();
  refreshTabStatus();
}

ui::kit::Toast* LiveScreen::lastUndo() const { return undo_ && !undo_->isDismissed() ? undo_.data() : nullptr; }

QString LiveScreen::cameraName(const QString& camera) const {
  auto it = names_.find(camera);
  return it != names_.end() && !it->second.isEmpty() ? it->second : camera;
}

void LiveScreen::openMemo(const LiveEvent& ev) {
  if (locked_) return;
  if (memo_) memo_->close();
  memo_ = new AlarmMemoDialog(ctx_.rest, ev, cameraName(ev.camera), ctx_.window);
  memo_->setAttribute(Qt::WA_DeleteOnClose);
  memo_->setSwitching(banner_->switching());
  connect(memo_, &AlarmMemoDialog::recorded, events_, [this](const QString& id) { events_->markAcked(id); });
  connect(memo_, &AlarmMemoDialog::consoleRequested, this, [this](const LiveEvent& e) {
    ctx_.host->invoke(QStringLiteral("alarm.resolve"), {{QStringLiteral("alarm"), e.alarm},
                                                       {QStringLiteral("event"), e.id},
                                                       {QStringLiteral("camera"), e.camera},
                                                       {QStringLiteral("type"), e.type},
                                                       {QStringLiteral("at_us"), e.at_us}});
  });
  memo_->open();
}

void LiveScreen::setControlLocked(bool locked) {
  if (locked_ == locked) return;
  locked_ = locked;
  // 캔버스 dim — 도구줄 · 탭 바 · PTZ 흐림(조작 막음), 이벤트 [확인] → 잠김, 타일은 T13. 영상 · 알람 · 상태는 그대로.
  toolbar_->setEnabled(!locked);
  page_->setLocked(locked);
  ptz_->setEnabled(!locked);
  events_->setLocked(locked);
  if (gridview::GridView* g = page_->activeGrid()) g->setTileLocked(locked);
  if (locked && memo_) memo_->reject();
}

void LiveScreen::onLockChanged() {
  // 덮개 "S1-18"(조작 잠금)이 있는 동안 잠금. 화면 잠금(S0-lock)은 화면 전체를 가리므로 따로 반응하지 않는다.
  QWidget* cover = ctx_.host->overlayParent() ? ctx_.host->overlayParent()->findChild<QWidget*>(QStringLiteral("S1-18"))
                                              : nullptr;
  if (cover && cover != lock_cover_) {
    lock_cover_ = cover;
    connect(cover, &QObject::destroyed, this, [this] { setControlLocked(false); });
  }
  setControlLocked(lock_cover_ != nullptr);
}

void LiveScreen::trigger(const char* action_id) {
  if (QAction* a = ctx_.actions ? ctx_.actions->action(QLatin1StringView(action_id)) : nullptr) a->trigger();
}

void LiveScreen::setEventsOpen(bool open) {
  events_open_ = open;
  if (QAction* a = ctx_.actions ? ctx_.actions->action(QStringLiteral("live.events.toggle")) : nullptr) {
    a->setCheckable(true);
    a->setChecked(open);
  }
  applyWorkspace();
}

void LiveScreen::applyWorkspace() {
  const bool live = ctx_.window->workspace() == Workspace::Live;
  controls_bar_->setVisible(live);
  dock_->setVisible(live && events_open_);
}

void LiveScreen::onTabClosed(const layout::Tab& tab, int index, bool active) {
  if (ctx_.sync) ctx_.sync->flush();  // 탭 닫기는 바로 저장한다
  QPointer<LiveScreen> self(this);
  undo_ = ui::kit::Toast::post(ctx_.host->overlayParent(), QStringLiteral("'%1' 닫힘").arg(qs(tab.name)),
                               [self, tab, index, active] {
                                 if (!self) return;
                                 self->ctx_.model->replace(withTabRestored(self->ctx_.model->layout(), tab, index, active));
                                 if (self->ctx_.sync) self->ctx_.sync->flush();
                               });
}

void LiveScreen::focusCamera(const QString& camera) {
  if (camera.isEmpty()) return;
  ctx_.window->setWorkspace(Workspace::Live);
  const layout::Layout& l = ctx_.model->layout();
  const auto has = [&](const layout::Tab& t) {
    return std::any_of(t.grid.cells.begin(), t.grid.cells.end(), [&](const layout::Cell& c) { return c.camera && qs(*c.camera) == camera; });
  };
  const layout::Tab* target = ctx_.model->tab(qs(l.active_tab));
  if (!target || !has(*target)) {
    auto it = std::find_if(l.tabs.begin(), l.tabs.end(), has);
    if (it != l.tabs.end()) target = &*it;
  }
  if (target && has(*target)) {
    const QString id = qs(target->id);
    ctx_.model->setActiveTab(id);
    page_->showActiveTab();
    const layout::Tab* t = ctx_.model->tab(id);
    for (const layout::Cell& c : t->grid.cells)
      if (c.camera && qs(*c.camera) == camera) {
        if (gridview::GridView* g = page_->activeGrid()) g->selectCell(c.r, c.c);
        break;
      }
    return;
  }
  // 어느 탭에도 없다 — 활성 탭의 첫 빈 칸에(있는 카메라를 덮지 않는다)
  const layout::Tab* t = ctx_.model->tab(qs(l.active_tab));
  if (!t) return;
  auto empty = std::find_if(t->grid.cells.begin(), t->grid.cells.end(), [](const layout::Cell& c) { return !c.camera; });
  if (empty == t->grid.cells.end()) {
    ctx_.window->showNotice(QStringLiteral("빈 칸이 없어 %1 을(를) 놓지 못했다").arg(cameraName(camera)));
    return;
  }
  const int r = empty->r, c = empty->c;
  ctx_.model->setCellCamera(qs(t->id), r, c, camera);
  if (gridview::GridView* g = page_->activeGrid()) g->selectCell(r, c);
}

void LiveScreen::onSessionState() {
  if (!ctx_.session) return;
  const State s = ctx_.session->state();
  events_->setReceiving(s == State::Online);
  if (s == State::Reconnecting) {
    banner_->startSwitching(peerOf(ctx_.session).first);
    setGridFailover(page_->activeGrid(), true);
  }
}

void LiveScreen::onSse(const net::SseEvent& ev) {
  if (ev.event != QLatin1String("event")) return;
  if (auto e = liveEventFromJson(ev.data)) events_->addEvent(*e);
}

void LiveScreen::fetchCameras() {
  if (!ctx_.rest) return;
  QPointer<LiveScreen> self(this);
  ctx_.rest->get(QStringLiteral("/api/v1/cameras"), [self](net::ApiResult r) {
    if (!self || !r.ok || !r.body.is_array()) return;
    self->names_.clear();
    for (const json& c : r.body) {
      if (!c.is_object() || !c.contains("id") || !c["id"].is_string()) continue;
      self->names_[qs(c["id"].get<std::string>())] =
          c.contains("name") && c["name"].is_string() ? qs(c["name"].get<std::string>()) : QString();
    }
    const auto name = [s = self.data()](const QString& c) { return s->cameraName(c); };
    self->events_->setCameraNames(name);
    self->timeline_->setCameraNames(name);
  });
}

void LiveScreen::pollHealth() {
  if (!ctx_.rest || (ctx_.session && ctx_.session->state() != State::Online)) return;
  QPointer<LiveScreen> self(this);
  ctx_.rest->get(QStringLiteral("/api/v1/system/health"), [self](net::ApiResult r) {
    if (self && r.ok) self->status_->setHealth(r.body);
  });
}

void LiveScreen::refreshStatus() {
  if (ctx_.session) {
    status_->setNode(!ctx_.session->activeNodeId().isEmpty() ? ctx_.session->activeNodeId()
                                                             : ctx_.session->activeUrl().authority());
    const auto [peer, role] = peerOf(ctx_.session);
    status_->setPeer(peer, role);
  }
  int placed = 0, live = 0, hw = 0, sw = 0;
  if (gridview::GridView* g = page_->activeGrid())
    for (const gridview::TileWidget* t : g->tiles()) {
      if (t->camera().isEmpty()) continue;
      ++placed;
      const gridview::LiveHandle* h = t->handle();
      if (!h || h->status().conn != gridview::LiveStatus::Conn::Live) continue;
      ++live;
      (h->pipeline()->hardwareActive() ? hw : sw)++;
    }
  status_->setTiles(placed, live, hw, sw);
}

void LiveScreen::refreshTabStatus() {
  // 탭 바 오른쪽: 전환 중 저장 보류 > 순환 > 저장 대기 > 자동 저장됨
  if (banner_->switching()) {
    page_->setStatusText(QStringLiteral("저장 대기 · 전환 뒤 전송"), true);
  } else if (rotation_->enabled()) {
    page_->setStatusText(rotation_->statusText(), rotation_->held());
  } else if (ctx_.sync && ctx_.sync->dirty()) {
    page_->setStatusText(QStringLiteral("저장 대기"), true);
  } else {
    page_->setStatusText(saved_us_ > 0 ? QStringLiteral("자동 저장됨 %1")
                                             .arg(ui::kit::formatTime(saved_us_, ui::kit::TimeFormat::Time).left(5))
                                       : QString());
  }
}

}  // namespace nvr::client::screens::live
