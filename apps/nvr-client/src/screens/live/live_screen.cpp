#include "screens/live/live_screen.h"

#include <algorithm>

#include <QApplication>
#include <QAction>
#include <QDateTime>
#include <QDir>
#include <QDockWidget>
#include <QEvent>
#include <QGraphicsOpacityEffect>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabBar>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

#include "actions/action_registry.h"
#include "app/app_live_source.h"
#include "common/json_util.h"
#include "gridview/grid_view.h"
#include "layout/grid_engine.h"
#include "layout/layout_model.h"
#include "layout/layout_sync.h"
#include "monitors/window_manager.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/live/alarm_memo.h"
#include "screens/live/event_panel.h"
#include "screens/live/failover_banner.h"
#include "screens/live/live_lock_band.h"
#include "screens/live/live_page.h"
#include "screens/alarm/alarm_logic.h"
#include "screens/live/live_rotation.h"
#include "screens/live/live_status.h"
#include "screens/live/live_timeline.h"
#include "screens/live/live_toolbar.h"
#include "screens/live/ptz_panel.h"
#include "screens/screen_host.h"
#include "nvrcore/dto.h"
#include "ui/kit/format_time.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/require_permission.h"
#include "ui/kit/style.h"
#include "ui/kit/toast.h"
#include "ui/main_window.h"
#include "ui/metrics.h"
#include "ui/theme.h"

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

// 캔버스 dim — 불투명도 0.45(조작은 setEnabled · LockManager 가 막는다)
constexpr qreal kDimOpacity = 0.45;
void setDimmed(QWidget* w, bool on) {
  if (!w) return;
  if (on) {
    auto* e = new QGraphicsOpacityEffect(w);
    e->setOpacity(kDimOpacity);
    w->setGraphicsEffect(e);
  } else {
    w->setGraphicsEffect(nullptr);
  }
}

// GET /api/v1/cameras 의 recording_state — 문자열 또는 {state, since_us}. 1 recording · 2 not_recording · 3 gap, 0 = 없음
std::pair<int, qint64> recordingOf(const json& c) {
  auto it = c.find("recording_state");
  if (it == c.end()) return {0, 0};
  std::string state;
  qint64 since = 0;
  if (it->is_string()) {
    state = it->get<std::string>();
    // 서버 GET /cameras 는 문자열 곁에 recording_state_since_us 를 낸다(routes_cameras.cpp)
    if (auto s = c.find("recording_state_since_us"); s != c.end() && s->is_number_integer()) since = s->get<qint64>();
  } else if (it->is_object()) {
    if (auto s = it->find("state"); s != it->end() && s->is_string()) state = s->get<std::string>();
    if (auto s = it->find("since_us"); s != it->end() && s->is_number_integer()) since = s->get<qint64>();
  }
  if (state == "recording") return {1, 0};
  if (state == "not_recording") return {2, 0};
  if (state == "gap") return {3, since};
  return {0, 0};
}

// 빈 탭 카드 아이콘(캔버스: 2×2 칸 중 셋 + 더하기, 28px, tx4)
QPixmap emptyTabIcon(qreal dpr) {
  const int px = 28;
  QPixmap pm(QSize(px, px) * dpr);
  pm.setDevicePixelRatio(dpr);
  pm.fill(Qt::transparent);
  QPainter g(&pm);
  g.setRenderHint(QPainter::Antialiasing);
  QPen pen(ui::ThemeManager::instance().color(u"tx4"), 1.6 * px / 24.0);
  pen.setCapStyle(Qt::RoundCap);
  g.setPen(pen);
  g.scale(px / 24.0, px / 24.0);
  g.drawRoundedRect(QRectF(3, 3, 8, 8), 1, 1);
  g.drawRoundedRect(QRectF(13, 3, 8, 8), 1, 1);
  g.drawRoundedRect(QRectF(3, 13, 8, 8), 1, 1);
  g.drawLine(QPointF(17, 14), QPointF(17, 20));
  g.drawLine(QPointF(14, 17), QPointF(20, 17));
  return pm;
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
    ptz_->setSwitching(s == QLatin1String("switching"));  // PTZ 조작 보류(S1-17)
    // 전환이 끝나면 새 노드의 녹화 상태로 타일을 다시 채운다(T12 "확인 중" 에서 ● REC 로 — 캔버스 isRec)
    if (s == QLatin1String("done")) fetchCameras();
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
    if (!banner_->switching()) applyRecording(g);
    decorateEmptyTab(g);
    scheduleStatus();  // 탭을 바꾸면 연결 n/N · 디코더를 그 탭 타일로 바로 다시 센다
  });
  status_soon_.setSingleShot(true);
  status_soon_.setInterval(0);
  connect(&status_soon_, &QTimer::timeout, this, &LiveScreen::refreshStatus);
  page_->installEventFilter(this);  // 되돌리기 토스트를 그리드 아래 가운데로
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this,
          [this] { decorateEmptyTab(page_->activeGrid()); });
  connect(page_, &LivePage::selectedCameraChanged, this, [this](const QString& camera) {
    ptz_->setCamera(camera, cameraName(camera));
    updateReplayAction();
  });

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
  dock_->setTitleBarWidget(new QWidget(dock_));  // 머리는 패널 안에 있다(제목 · 미확인 · ?). 접기는 Ctrl+E(live.events.toggle)
  connect(events_, &EventPanel::playRequested, this, [this](const QString& camera, qint64 at) {
    ctx_.host->invoke(QStringLiteral("playback.open"),
                      {{QStringLiteral("cameras"), QStringList{camera}}, {QStringLiteral("at_us"), at}});
  });
  connect(events_, &EventPanel::alarmResolveRequested, this, &LiveScreen::openMemo);
  // 디자인 T3 — 확인하면 그 카메라 타일의 이벤트 표시를 해제(주 창 · 분리 창의 모든 격자)
  connect(events_, &EventPanel::cameraEventsAcked, this, [](const QString& camera) {
    for (QWidget* top : QApplication::topLevelWidgets())
      for (gridview::GridView* g : top->findChildren<gridview::GridView*>()) g->clearEvent(camera);
  });
  connect(events_, &EventPanel::criticalPendingChanged, rotation_, &TabRotation::setAlarmPending);
  connect(events_, &EventPanel::notice, ctx_.window, [this](const QString& t) { ctx_.window->showNotice(t); });
  connect(ptz_, &PtzPanel::notice, ctx_.window, [this](const QString& t) { ctx_.window->showNotice(t); });

  // 라이브 단축키(디자인 단축키 표 「라이브 I · S · A · Z」 · C4 L2)
  const auto onAction = [this](const char* id, auto fn) {
    if (QAction* a = ctx_.actions ? ctx_.actions->action(QLatin1StringView(id)) : nullptr) connect(a, &QAction::triggered, this, fn);
  };
  onAction("live.replay", [this] { instantReplay(); });
  onAction("live.snapshot", [this] { takeSnapshot(); });
  onAction("live.zoom", [this] { zoomSelected(); });
  // 오디오(청취)는 이 판 범위 밖 — 단축키는 남기고 안내만(나중에 처리기만 바꾸면 된다)
  onAction("live.audio", [this] { ctx_.window->showNotice(QStringLiteral("오디오 켜기/끄기는 이 판에서 지원하지 않습니다")); });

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
  if (ctx_.windows) {  // 분리 창도 각자 순환(S2-06)
    monitors::WindowManager* w = ctx_.windows;
    rotation_->setWindows({[w] {
                             QStringList out;
                             for (const monitors::WindowState& s : w->windows())
                               if (s.open) out << qs(s.spec.tab);
                             return out;
                           },
                           [w](const QString& from, const QString& to) { return w->retarget(from, to); }});
  }
  if (ctx_.live) {
    connect(rotation_, &TabRotation::prefetchRequested, this, &LiveScreen::prefetchTab);
    connect(rotation_, &TabRotation::prefetchEnded, ctx_.live, &app::AppLiveSource::cancelPrefetch);
  }
  if (ctx_.sync) {
    // 지금 레이아웃이 서버 판과 같으면 그때 저장된 것으로 본다(캔버스 "자동 저장됨 14:31")
    if (!ctx_.sync->dirty()) saved_us_ = QDateTime::currentMSecsSinceEpoch() * 1000;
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
    // "보기" 메뉴(live.events.toggle) · "보기 › 탭"(live.undo)의 자리는 app/menu_catalog.cpp 의 구성표가 정한다(DECISIONS 14 를 바꿈).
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

std::optional<uint32_t> LiveScreen::cameraPermissions(const QString& camera) const {
  auto it = perms_.find(camera);
  if (it == perms_.end()) return std::nullopt;
  return it->second;
}

bool LiveScreen::allows(const QString& camera, uint32_t bit) const {
  const auto p = cameraPermissions(camera);
  return !p || (*p & bit) != 0;  // 모르면 서버가 판정한다(재생 · 저장 허가)
}

// I — 고른 카메라를 30초 전부터 재생(S1-10 · PLAYBACK 필요 — 없으면 「재생 권한 필요」, 재생하지 않는다)
void LiveScreen::instantReplay() {
  const QString camera = page_->selectedCamera();
  if (camera.isEmpty()) return ctx_.window->showNotice(QStringLiteral("카메라 타일을 먼저 고릅니다"));
  if (!allows(camera, nvr::perm::PLAYBACK)) return ctx_.window->showNotice(QStringLiteral("재생 권한 필요"));
  const qint64 at = QDateTime::currentMSecsSinceEpoch() * 1000 - 30'000'000;
  ctx_.host->invoke(QStringLiteral("playback.open"), {{QStringLiteral("cameras"), QStringList{camera}}, {QStringLiteral("at_us"), at}});
}

void LiveScreen::updateReplayAction() {
  QAction* a = ctx_.actions ? ctx_.actions->action(QStringLiteral("live.replay")) : nullptr;
  if (!a) return;
  const QString camera = page_->selectedCamera();
  const bool denied = !camera.isEmpty() && !allows(camera, nvr::perm::PLAYBACK);  // 빈 칸은 권한 문제가 아니다(누르면 안내)
  ctx_.actions->setBlocked(QStringLiteral("live.replay"), denied);
  a->setToolTip(denied ? QStringLiteral("재생 권한 필요") : a->text());
}

// Z — 고른 타일의 디지털 줌(1 → 2 → 4 → 1)
void LiveScreen::zoomSelected() {
  gridview::GridView* grid = page_->activeGrid();
  const auto at = grid ? grid->currentCell() : std::nullopt;
  gridview::TileWidget* tile = at ? grid->tileAt(at->y(), at->x()) : nullptr;
  if (!tile || tile->camera().isEmpty()) return ctx_.window->showNotice(QStringLiteral("카메라 타일을 먼저 고릅니다"));
  tile->cycleZoom();
  ctx_.window->showNotice(tile->zoom() == 1 ? QStringLiteral("디지털 줌 끔") : QStringLiteral("디지털 줌 %1×").arg(tile->zoom()));
}

// S — 지금 화면을 저장(PRD R8.9 · EXPORT): 저장 전에 서버가 허가 · 기록하고(POST /snapshots/save), 200 일 때만 응답의 워터마크를
// 넣어 그림 폴더/NVR 에 PNG 로 남긴다(재생 스냅샷과 같은 규칙)
void LiveScreen::takeSnapshot() {
  gridview::GridView* grid = page_->activeGrid();
  const auto cell = grid ? grid->currentCell() : std::nullopt;
  gridview::TileWidget* tile = cell ? grid->tileAt(cell->y(), cell->x()) : nullptr;
  const QString camera = tile ? tile->camera() : QString();
  if (camera.isEmpty()) return ctx_.window->showNotice(QStringLiteral("카메라 타일을 먼저 고릅니다"));
  if (!allows(camera, nvr::perm::EXPORT)) return ctx_.window->showNotice(ui::kit::permissionTooltip(QStringLiteral("EXPORT")));
  if (!ctx_.rest) return;
  const qint64 at = QDateTime::currentMSecsSinceEpoch() * 1000;
  const QImage image = tile->video()->lastFrameImage();
  QPointer<LiveScreen> self(this);
  ctx_.rest->post(QStringLiteral("/api/v1/snapshots/save"), json{{"camera", ss(camera)}, {"ts_us", at}, {"source", "live"}},
                  [self, camera, at, image](net::ApiResult r) {
                    if (!self) return;
                    switch (ui::kit::classifyProbe(r)) {  // 재생 S 와 같은 판정(서버에 없으면 「서버 준비 중」)
                      case ui::kit::Probe::Available: break;
                      case ui::kit::Probe::ServerPending:
                        return self->ctx_.window->showNotice(QStringLiteral("스냅샷 — 서버 준비 중 (POST /api/v1/snapshots/save)"));
                      case ui::kit::Probe::NoPermission:
                        return self->ctx_.window->showNotice(ui::kit::permissionTooltip(QStringLiteral("EXPORT")));
                      case ui::kit::Probe::Error: {
                        const QString why = r.error.message.isEmpty() ? QStringLiteral("HTTP %1").arg(r.status) : r.error.message;
                        return self->ctx_.window->showNotice(QStringLiteral("스냅샷을 저장하지 못했습니다 · %1").arg(why));
                      }
                    }
                    const QString watermark = r.body.is_object() && r.body.contains("watermark") && r.body["watermark"].is_string()
                                                  ? qs(r.body["watermark"].get<std::string>())
                                                  : QString();
                    QImage out = image.isNull() ? QImage(QSize(640, 360), QImage::Format_RGB32) : image.convertToFormat(QImage::Format_RGB32);
                    if (image.isNull()) out.fill(Qt::black);
                    {
                      QPainter p(&out);
                      p.setPen(Qt::white);
                      const QString line = QStringLiteral("%1 · %2%3").arg(
                          self->cameraName(camera), ui::kit::formatTime(at, ui::kit::TimeFormat::DateTime),
                          watermark.isEmpty() ? QString() : QStringLiteral(" · ") + watermark);
                      p.drawText(QRect(8, out.height() - 24, out.width() - 16, 20), Qt::AlignLeft | Qt::AlignVCenter, line);
                    }
                    const QString dir = !self->snapshot_dir_.isEmpty()
                                            ? self->snapshot_dir_
                                            : QStandardPaths::writableLocation(QStandardPaths::PicturesLocation) + QStringLiteral("/NVR");
                    QDir().mkpath(dir);
                    QString safe = self->cameraName(camera);
                    safe.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")), QStringLiteral("_"));
                    const QString path = QStringLiteral("%1/%2_%3.png").arg(
                        dir, safe, QDateTime::fromMSecsSinceEpoch(at / 1000).toString(QStringLiteral("yyyyMMdd-HHmmss-zzz")));
                    if (!out.save(path))
                      return self->ctx_.window->showNotice(QStringLiteral("파일을 쓰지 못했습니다 %1").arg(QDir::toNativeSeparators(path)));
                    self->last_snapshot_ = path;
                    self->ctx_.window->showNotice(QStringLiteral("스냅샷을 저장했습니다 · %1").arg(QDir::toNativeSeparators(path)));
                  });
}

QString LiveScreen::cameraName(const QString& camera) const {
  auto it = names_.find(camera);
  return it != names_.end() && !it->second.isEmpty() ? it->second : camera;
}

void LiveScreen::signedOut() {
  // 레이아웃(탭 · 칸)은 사용자별 서버 판이라 여기서 바꾸지 않는다(바꾸면 서버에 올라간다)
  events_->clear();
  if (memo_) memo_->close();  // 어두운 막은 창이 지워질 때 함께 걷힌다
  for (ui::kit::Toast* t : page_->findChildren<ui::kit::Toast*>(Qt::FindDirectChildrenOnly)) t->dismiss();
  ptz_->setCamera({}, {});
  names_.clear();
  recording_.clear();
  saved_us_ = 0;  // 「자동 저장됨」 은 앞 사용자의 저장 시각이다(spare 26)
  refreshTabStatus();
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
  // 캔버스 memo 바탕 — 주 창 전체에 어두운 막(sh). 창이 닫히면(지워지면) 함께 걷는다.
  if (!scrim_) {
    scrim_ = new QWidget(ctx_.window);
    scrim_->setObjectName(QStringLiteral("S1-19-scrim"));
    scrim_->setAttribute(Qt::WA_StyledBackground);
    ui::kit::setThemedStyle(scrim_, QStringLiteral("#S1-19-scrim { background: {{sh}}; }"));
    ctx_.window->installEventFilter(this);
  }
  scrim_->setGeometry(ctx_.window->rect());
  scrim_->show();
  scrim_->raise();
  connect(memo_, &QObject::destroyed, this, [this, dialog = static_cast<QObject*>(memo_.data())] {
    // 새 메모 창으로 바뀌었으면 막을 그대로 둔다
    if ((!memo_ || memo_.data() == dialog) && scrim_) scrim_->deleteLater();
  });
  memo_->open();
}

bool LiveScreen::eventFilter(QObject* watched, QEvent* event) {
  if (event->type() == QEvent::Resize) {
    if (watched == ctx_.window && scrim_) scrim_->setGeometry(ctx_.window->rect());
    if (watched == page_) QTimer::singleShot(0, this, &LiveScreen::centerToasts);  // kit Toast 가 먼저 오른쪽 아래로 놓는다
  }
  return QObject::eventFilter(watched, event);
}

void LiveScreen::centerToasts() {
  // 캔버스 toast: 그리드 영역 아래 가운데(left 50% · bottom 14px)
  for (ui::kit::Toast* t : page_->findChildren<ui::kit::Toast*>(Qt::FindDirectChildrenOnly))
    if (!t->isDismissed()) t->move((page_->width() - t->width()) / 2, t->y());
}

void LiveScreen::scheduleStatus() { status_soon_.start(); }

void LiveScreen::applyRecording(gridview::GridView* grid) {
  if (!grid) return;
  for (const auto& [camera, rec] : recording_) {
    using RS = gridview::RecordingState;
    const RS s = rec.first == 1 ? RS::Recording : rec.first == 2 ? RS::NotRecording : RS::Gap;
    grid->setRecordingState(camera, s, rec.second);
  }
}

void LiveScreen::decorateEmptyTab(gridview::GridView* grid) {
  // 빈 탭 카드(S1-13 — 그리드가 그린다) 맨 위에 캔버스 아이콘(그리드 + 더하기)을 얹는다
  QWidget* card = grid ? grid->findChild<QWidget*>(QStringLiteral("S1-13")) : nullptr;
  auto* box = card ? qobject_cast<QBoxLayout*>(card->layout()) : nullptr;
  if (!box) return;
  auto* icon = card->findChild<QLabel*>(QStringLiteral("S1-13-icon"));
  if (!icon) {
    icon = new QLabel(card);
    icon->setObjectName(QStringLiteral("S1-13-icon"));
    icon->setAlignment(Qt::AlignCenter);
    box->insertWidget(0, icon, 0, Qt::AlignHCenter);
  }
  icon->setPixmap(emptyTabIcon(card->devicePixelRatioF()));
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
  // 캔버스 ctlStyle · tabBarStyle · treeStyle · ptzStyle 의 dim(불투명도 0.45)
  setDimmed(controls_bar_, locked);
  setDimmed(page_->tabBar(), locked);
  setDimmed(page_->findChild<QToolButton*>(QStringLiteral("S1-09-new")), locked);
  setDimmed(ptz_, locked);
  if (auto* tree = ctx_.window->findChild<QDockWidget*>(QStringLiteral("cameraTree")); tree && tree->widget()) {
    tree->widget()->setEnabled(!locked);
    setDimmed(tree->widget(), locked);
  }
  if (locked && memo_) memo_->reject();
}

void LiveScreen::onLockChanged() {
  // 덮개 "S1-18"(조작 잠금)이 있는 동안 잠금. 화면 잠금(S0-lock)은 화면 전체를 가리므로 따로 반응하지 않는다.
  QWidget* cover = ctx_.host->overlayParent() ? ctx_.host->overlayParent()->findChild<QWidget*>(QStringLiteral("S1-18"))
                                              : nullptr;
  if (cover && cover != lock_cover_) {
    lock_cover_ = cover;
    delete band_;
    band_ = new ControlLockBand(cover, ctx_.window, banner_bar_, this);  // 캔버스 띠 모양 · 단계 · 도구줄 밀어 내기
    connect(cover, &QObject::destroyed, this, [this] {
      delete band_;
      setControlLocked(false);
    });
  }
  if (!lock_cover_) delete band_;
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
  // 캔버스 closeTab: 닫은 탭이 보이던 탭이면 첫 탭으로(tab = t1). 되돌리면 닫은 탭이 다시 활성.
  if (active && !ctx_.model->layout().tabs.empty())
    ctx_.model->setActiveTab(qs(ctx_.model->layout().tabs.front().id));
  if (ctx_.sync) ctx_.sync->flush();  // 탭 닫기는 바로 저장한다
  QPointer<LiveScreen> self(this);
  undo_ = ui::kit::Toast::post(page_, QStringLiteral("'%1' 닫힘").arg(qs(tab.name)), [self, tab, index, active] {
    if (!self) return;
    self->ctx_.model->replace(withTabRestored(self->ctx_.model->layout(), tab, index, active));
    if (self->ctx_.sync) self->ctx_.sync->flush();
  });
  centerToasts();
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
  if (ev.event == QLatin1String("alarm")) {
    // 순환 멈춤은 알람이 닫혔는지로 본다(결정 L)
    if (auto a = alarm::alarmFromJson(ev.data)) events_->setAlarmState(a->id, a->state);
    return;
  }
  // 전환 이벤트(failover · switchover)의 max_gap_ms — 서버가 잰 녹화 공백 최대(PRD R7.7 ⑤ · R12.4). null 은 아직 못 잼
  if (ev.event == QLatin1String("cluster")) {
    const nlohmann::json& d = ev.data;
    if (!d.is_object()) return;
    const std::string kind = d.value("event", std::string());
    if (kind != "failover" && kind != "switchover") return;
    const auto it = d.find("max_gap_ms");
    if (it != d.end() && it->is_number_integer()) banner_->setMaxGap(it->get<qint64>());
    return;
  }
  // 다른 운영자가 확인했다(PRD R12.4 event_acked {id, camera_id, acked_by, acked_us} — 처음 확인일 때만)
  if (ev.event == QLatin1String("event_acked")) {
    if (ev.data.is_object() && ev.data.contains("id") && ev.data["id"].is_string())
      events_->markAckedElsewhere(QString::fromStdString(ev.data["id"].get<std::string>()));
    return;
  }
  if (ev.event != QLatin1String("event")) return;
  if (auto e = liveEventFromJson(ev.data)) {
    events_->addEvent(*e);
    rotation_->noteEvent(e->camera);  // S2-06 「이벤트가 오면 멈춤」 — 순환 중인 화면의 카메라만
  }
}

void LiveScreen::fetchCameras() {
  if (!ctx_.rest) return;
  QPointer<LiveScreen> self(this);
  ctx_.rest->get(QStringLiteral("/api/v1/cameras"), [self](net::ApiResult r) {
    if (!self || !r.ok || !r.body.is_array()) return;
    self->names_.clear();
    self->perms_.clear();
    for (const json& c : r.body) {
      if (!c.is_object() || !c.contains("id") || !c["id"].is_string()) continue;
      const QString id = qs(c["id"].get<std::string>());
      self->names_[id] = c.contains("name") && c["name"].is_string() ? qs(c["name"].get<std::string>()) : QString();
      if (c.contains("effective_perms") && c["effective_perms"].is_number_unsigned()) self->perms_[id] = c["effective_perms"].get<uint32_t>();
      if (const auto rec = recordingOf(c); rec.first != 0) self->recording_[id] = rec;
    }
    // 전환 중에는 새 노드가 확인하기 전이라 타일을 "확인 중" 에 둔다(GridView::setFailover)
    if (!self->banner_->switching()) self->applyRecording(self->page_->activeGrid());
    self->updateReplayAction();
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
      gridview::LiveHandle* h = t->handle();
      if (h) connect(h, &gridview::LiveHandle::statusChanged, this, &LiveScreen::scheduleStatus, Qt::UniqueConnection);
      if (!h || h->status().conn != gridview::LiveStatus::Conn::Live) continue;
      ++live;
      (h->pipeline()->hardwareActive() ? hw : sw)++;
    }
  status_->setTiles(placed, live, hw, sw);
}

void LiveScreen::prefetchTab(const QString& tab) {
  const layout::Tab* t = ctx_.model->tab(tab);
  const gridview::GridView* grid = page_->activeGrid();
  // 안 보이거나 크기를 모르거나 분리 창에 이미 떠 있으면 하지 않는다
  if (!t || !grid || !grid->isVisible() || (ctx_.windows && ctx_.windows->windowForTab(tab))) return;
  const std::vector<QRect> rects = layout::cellRects(t->grid, grid->size(), gridview::GridView::kGapPx);
  const qreal dpr = grid->devicePixelRatioF();
  std::vector<app::AppLiveSource::PrefetchTile> tiles;
  for (size_t i = 0; i < rects.size() && i < t->grid.cells.size(); ++i) {
    const auto& camera = t->grid.cells[i].camera;
    if (!camera) continue;
    tiles.push_back({qs(*camera), QSize(qRound(rects[i].width() * dpr), qRound(rects[i].height() * dpr))});
  }
  ctx_.live->prefetch(tiles);
}

void LiveScreen::refreshTabStatus() {
  // 탭 바 오른쪽: 전환 중 저장 보류 > 순환 > 저장 대기 > 자동 저장됨.
  // 건수 = 서버에 아직 올리지 못한 레이아웃 판 수(LayoutSync 는 레이아웃 전체를 한 판으로 올린다 — 있으면 1건)
  const int pending = ctx_.sync && ctx_.sync->dirty() ? 1 : 0;
  if (banner_->switching()) {
    page_->setStatusText(pending > 0 ? QStringLiteral("저장 대기 %1건 · 전환 뒤 전송").arg(pending)
                                     : QStringLiteral("저장 보류 · 전환 뒤 전송"),
                         true);
  } else if (rotation_->enabled()) {
    page_->setStatusText(rotation_->statusText(), rotation_->held());
  } else if (pending > 0) {
    page_->setStatusText(QStringLiteral("저장 대기 %1건").arg(pending), true);
  } else {
    page_->setStatusText(saved_us_ > 0 ? QStringLiteral("자동 저장됨 %1")
                                             .arg(ui::kit::formatTime(saved_us_, ui::kit::TimeFormat::Time).left(5))
                                       : QString());
  }
}

}  // namespace nvr::client::screens::live
