// S1 라이브 — 캔버스 Main.dc.html 의 DCLogic 핸들러별 상태 전환 시험(offscreen · 가짜 서버).
// 핸들러 이름은 캔버스 그대로: setTheme · p.pick(분할) · toggleRotation · m.pick(트리 보기) · t.pick · addTab · closeTab ·
// undoClose · hideToast · foClear · openUnlock · closeUnlock · doUnlock(POST /auth/unlock) · e.ack(정보 · 알람) · r.pick ·
// memoCancel · memoDone. 대조표: docs/designs/fidelity/s1-live.md
#include <memory>

#include <QAction>
#include <QTemporaryDir>
#include <QDir>
#include <QFileInfo>
#include <QDateTime>
#include <QDockWidget>
#include <QGraphicsOpacityEffect>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QStatusBar>
#include <QTabBar>
#include <QTest>
#include <QToolBar>
#include <QToolButton>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "common/json_util.h"
#include "gridview/grid_view.h"
#include "gridview/tile_widget.h"
#include "layout/layout_model.h"
#include "layout/layout_sync.h"
#include "memory_layout_remote.h"
#include "net/rest_client.h"
#include "nvrcore/dto.h"
#include "net/session_manager.h"
#include "screens/installers.h"
#include "screens/live/alarm_memo.h"
#include "screens/live/event_panel.h"
#include "screens/live/failover_banner.h"
#include "screens/live/live_page.h"
#include "screens/live/live_presets.h"
#include "screens/live/live_rotation.h"
#include "screens/live/live_screen.h"
#include "screens/live/live_status.h"
#include "screens/live/live_toolbar.h"
#include "screens/live/ptz_panel.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/toast.h"
#include "ui/theme.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::live;
using nlohmann::json;
using test::FakeHttpServer;
using Response = FakeHttpServer::Response;

namespace {

LiveEvent alarmEvent() {
  return {QStringLiteral("e2"), QStringLiteral("cam9"), QStringLiteral("camera_offline"), QStringLiteral("al2"), 3, 1'000'000, false};
}

class LiveHandlers : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(server.listen());
    server.route("GET", "/api/v1/cameras", [this](const auto&) {
      json c1{{"id", "cam1"}, {"name", "정문 PTZ-01"}, {"recording_state", cam1_rec}, {"effective_perms", cam1_perms}};
      if (!cam1_since.is_null()) c1["recording_state_since_us"] = cam1_since;  // 서버 GET /cameras(routes_cameras.cpp:248)
      return Response::json(200, {c1,
                                  {{"id", "cam9"}, {"name", "후문 BulletCam9"}, {"effective_perms", nvr::perm::LIVE}}});
    });
    rest.setBaseUrl(server.url());
    actions::registerDefaults(registry);
    a = model.addTab(QStringLiteral("정문 감시"));
    applyGridPreset(&model, a, QStringLiteral("4x4m"));
    model.setCellCamera(a, 0, 0, QStringLiteral("cam1"));
    b = model.addTab(QStringLiteral("주차장"));
    model.setActiveTab(a);
    if (with_sync) {
      sync = std::make_unique<layout::LayoutSync>(&model, &remote, test::tempDataDir() + QStringLiteral("/layout-cache.json"));
      sync->setDebounceMs(0);
      remote.seed(layout::toJson(model.layout()));  // 서버 판 = 지금 판(받아도 그대로)
      sync->start();
      ASSERT_TRUE(test::waitFor([&] { return remote.fetches() > 0; }));
      ASSERT_FALSE(sync->dirty());
    }
    page = new LivePage(&model, [this](const QString& tab) { return new gridview::GridView(&model, tab, nullptr); },
                        [](const QString&) { return false; });
    host.setWorkspacePage(Workspace::Live, page);
    const auto refresh = [this] {
      page->refreshTabs();
      page->showActiveTab();
    };
    QObject::connect(&model, &layout::LayoutModel::tabsChanged, page, refresh);
    QObject::connect(&model, &layout::LayoutModel::activeTabChanged, page, refresh);
    QObject::connect(&model, &layout::LayoutModel::replaced, page, refresh);
    refresh();
    // 순환 켬/끔 동작은 조립(AppController)이 레이아웃에 남긴다 — 같은 일을 여기서
    QObject::connect(registry.action(QStringLiteral("tab.rotation.toggle")), &QAction::triggered, &model, [this] {
      model.setRotation(!model.layout().rotation_enabled, model.layout().pause_on_event);
    });
    screens::ScreenContext ctx{nullptr, &rest, &model, sync.get(), &registry, &window, nullptr, nullptr, &host};
    if (with_login) {
      // 실제 해제 길(POST /api/v1/auth/unlock)을 타려면 세션이 온라인이어야 한다
      server.route("POST", "/api/v1/auth/login", [](const auto&) {
        return Response::json(200, {{"token", "tok"},
                                    {"user", {{"id", "u1"}, {"username", "kim"}}},
                                    {"session", {{"kind", "work"}, {"idle_s", 0}, {"lock_mode", "operation"}}},
                                    {"cluster", {{"nodes", json::array()}}}});
      });
      server.route("GET", "/api/v1/events/stream", [](const auto&) { return Response::sseStream(); });
      server.route("POST", "/api/v1/auth/unlock", [](const FakeHttpServer::Request& r) {
        if (r.json().value("password", "") == "pw") return Response::json(200, json::object());
        return Response::json(401, {{"error", {{"code", "invalid_credentials"}, {"message", "틀렸다"},
                                               {"details", {{"remaining", 4}}}}}});
      });
      session.login({server.url().toString()}, QStringLiteral("kim"), QStringLiteral("pw"));
      ASSERT_TRUE(test::waitUntil([&] { return session.state() == net::SessionManager::State::Online; }, 10000));
      ctx.session = &session;
      screens::installCameraTree(ctx);  // m.pick · 잠금 흐림(트리) — 트리는 camera_tree 모듈
      screens::installLogin(ctx);
    }
    screen = new LiveScreen(ctx, page, page);
    for (const actions::ActionDef& d : registry.all()) window.addAction(registry.action(d.id));
    registry.setActiveScopes({actions::Scope::Grid, actions::Scope::Live});
    window.resize(1440, 900);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
  }

  QLabel* label(QWidget* root, const QString& name) { return root->findChild<QLabel*>(name); }
  // 이 경로 밖의 POST(쓰기)가 있었나
  int postsExcept(const QString& path) const {
    int n = 0;
    for (const auto& r : server.requests())
      if (r.method == "POST" && r.path != path) ++n;
    return n;
  }
  static qreal opacityOf(QWidget* w) {
    auto* e = w ? qobject_cast<QGraphicsOpacityEffect*>(w->graphicsEffect()) : nullptr;
    return e ? e->opacity() : 1.0;
  }

  bool with_login = false, with_sync = false;
  json cam1_rec = "recording";
  json cam1_since;  // 있으면 GET /cameras 의 recording_state_since_us
  uint32_t cam1_perms = nvr::perm::LIVE | nvr::perm::PLAYBACK | nvr::perm::EXPORT;
  FakeHttpServer server;
  net::SessionManager session;
  net::RestClient rest;
  layout::LayoutModel model;
  test::MemoryLayoutRemote remote;
  std::unique_ptr<layout::LayoutSync> sync;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host{&window, &registry};
  LivePage* page = nullptr;
  LiveScreen* screen = nullptr;
  QString a, b;
};

class LiveHandlersWithLogin : public LiveHandlers {
 protected:
  void SetUp() override {
    with_login = true;
    LiveHandlers::SetUp();
  }
};

class LiveHandlersWithSync : public LiveHandlers {
 protected:
  void SetUp() override {
    with_sync = true;
    LiveHandlers::SetUp();
  }
};

}  // namespace

// p.pick — 분할 프리셋 버튼: 활성 탭 모양이 바뀌고 그 버튼만 켜진다(캔버스 cls 'b on')
TEST_F(LiveHandlers, PresetPickChangesActiveTabShape) {
  LiveToolbar* bar = screen->toolbar();
  EXPECT_TRUE(bar->presetButton(QStringLiteral("4x4m"))->isChecked());
  bar->presetButton(QStringLiteral("2x2"))->click();
  EXPECT_EQ(presetOf(model.tab(a)->grid), QStringLiteral("2x2"));
  EXPECT_TRUE(bar->presetButton(QStringLiteral("2x2"))->isChecked());
  EXPECT_FALSE(bar->presetButton(QStringLiteral("4x4m"))->isChecked());
  ASSERT_NE(page->activeGrid(), nullptr);
  EXPECT_EQ(page->activeGrid()->tiles().size(), 4u);
}

// toggleRotation — [순환] → "순환 중"(켜짐) · 탭 바 오른쪽 "다음 탭까지 n초", 다시 누르면 꺼지고 "순환"
TEST_F(LiveHandlers, ToggleRotationShowsCountdown) {
  auto* rot = screen->toolbar()->findChild<QPushButton*>(QStringLiteral("S1-05"));
  ASSERT_NE(rot, nullptr);
  rot->click();
  EXPECT_TRUE(model.layout().rotation_enabled);
  EXPECT_TRUE(rot->isChecked());
  EXPECT_EQ(rot->text(), QStringLiteral("순환 중"));
  EXPECT_TRUE(page->statusText().startsWith(QStringLiteral("다음 탭까지 ")));
  rot->click();
  EXPECT_FALSE(model.layout().rotation_enabled);
  EXPECT_EQ(rot->text(), QStringLiteral("순환"));
  EXPECT_FALSE(page->statusText().startsWith(QStringLiteral("다음 탭까지")));
}

// t.pick — 탭을 누르면 그 탭이 활성(그리드가 그 탭으로) · 닫기 단추는 활성 탭에만
TEST_F(LiveHandlers, TabPickSwitchesGridAndCloseButton) {
  page->tabBar()->setCurrentIndex(1);
  EXPECT_EQ(qs(model.layout().active_tab), b);
  ASSERT_NE(page->activeGrid(), nullptr);
  EXPECT_EQ(page->activeGrid()->tabId(), b);
  EXPECT_TRUE(page->findChild<QToolButton*>(QStringLiteral("S1-09-close-") + b)->isVisible());
  EXPECT_FALSE(page->findChild<QToolButton*>(QStringLiteral("S1-09-close-") + a)->isVisible());
}

// addTab → closeTab → undoClose / hideToast — 빈 탭 안내 · 바로 닫고 10초 되돌리기 토스트
TEST_F(LiveHandlers, AddTabCloseUndoAndHideToast) {
  page->findChild<QToolButton*>(QStringLiteral("S1-09-new"))->click();
  ASSERT_EQ(model.layout().tabs.size(), 3u);
  const QString t5 = qs(model.layout().tabs.back().id);
  EXPECT_EQ(qs(model.layout().active_tab), t5);
  EXPECT_EQ(qs(model.tab(t5)->name), QStringLiteral("새 탭"));
  EXPECT_EQ(presetOf(model.tab(t5)->grid), QStringLiteral("4x4m"));  // 지금 분할을 따른다
  gridview::GridView* g = page->activeGrid();
  ASSERT_NE(g, nullptr);
  auto* empty = g->findChild<QWidget*>(QStringLiteral("S1-13"));
  ASSERT_NE(empty, nullptr);
  EXPECT_TRUE(test::waitFor([&] { return empty->isVisible(); }));  // 빈 탭 안내(그리드가 배치를 마친 뒤 뜬다)

  // closeTab — 빈 탭 안내의 [탭 닫기]
  // 빈 탭 카드의 아이콘(캔버스 그리드 + 더하기)
  auto* icon = empty->findChild<QLabel*>(QStringLiteral("S1-13-icon"));
  ASSERT_NE(icon, nullptr);
  EXPECT_FALSE(icon->pixmap().isNull());
  g->findChild<QPushButton*>(QStringLiteral("S1-13-close"))->click();
  EXPECT_EQ(model.tab(t5), nullptr);
  EXPECT_EQ(qs(model.layout().active_tab), a);  // 캔버스 closeTab: tab = t1(첫 탭)
  ASSERT_NE(page->activeGrid(), nullptr);
  EXPECT_EQ(page->activeGrid()->tabId(), a);
  EXPECT_EQ(page->tabBar()->currentIndex(), 0);
  ui::kit::Toast* toast = screen->lastUndo();
  ASSERT_NE(toast, nullptr);
  EXPECT_EQ(toast->findChild<QLabel*>(QStringLiteral("toastText"))->text(), QStringLiteral("'새 탭' 닫힘"));
  // 캔버스 toast: 그리드 영역 아래 가운데
  EXPECT_EQ(toast->parentWidget(), page);
  EXPECT_EQ(toast->x(), (page->width() - toast->width()) / 2);
  EXPECT_GT(toast->y() + toast->height(), page->height() - 40);
  // undoClose — 같은 자리 · 같은 내용 · 활성으로
  toast->undo();
  ASSERT_NE(model.tab(t5), nullptr);
  EXPECT_EQ(qs(model.layout().active_tab), t5);
  EXPECT_EQ(screen->lastUndo(), nullptr);

  // hideToast — ✕ 는 되돌리지 않고 닫기만
  page->findChild<QToolButton*>(QStringLiteral("S1-09-close-") + t5)->click();
  ASSERT_EQ(model.tab(t5), nullptr);
  EXPECT_EQ(qs(model.layout().active_tab), a);
  ASSERT_NE(screen->lastUndo(), nullptr);
  screen->lastUndo()->dismiss();
  EXPECT_EQ(screen->lastUndo(), nullptr);
  EXPECT_EQ(model.tab(t5), nullptr);
  // 마지막 남은 탭은 닫지 않는다(닫기 단추도 없다)
  page->findChild<QToolButton*>(QStringLiteral("S1-09-close-") + b)->click();
  EXPECT_EQ(model.layout().tabs.size(), 1u);
  EXPECT_FALSE(page->findChild<QToolButton*>(QStringLiteral("S1-09-close-") + a)->isVisible());
}

// 서버 전환 중 → 전환됨 → foClear — 배너 · 상태 표시줄 노드 · 탭 바 저장 글 · 타일(T12)이 함께 바뀐다
TEST_F(LiveHandlers, FailoverSwitchingDoneAndClear) {
  LiveStatusBar* st = screen->status();
  st->setNode(QStringLiteral("NODE-A"));
  st->setPeer(QStringLiteral("NODE-B"), QStringLiteral("standby"));
  EXPECT_EQ(label(st, QStringLiteral("S1-16-peer"))->text().contains(QStringLiteral("NODE-B Standby")), true);

  screen->banner()->startSwitching(QStringLiteral("NODE-B"));
  auto* bar = window.findChild<QToolBar*>(QStringLiteral("S1-17-bar"));
  ASSERT_TRUE(test::waitFor([&] { return bar->isVisible() && screen->banner()->isVisible(); }));
  EXPECT_EQ(label(screen->banner(), QStringLiteral("S1-17-text"))->text(), QStringLiteral("NODE-B 로 전환 중…"));
  EXPECT_TRUE(label(st, QStringLiteral("S1-16-node"))->text().contains(QStringLiteral("NODE-A 응답 없음")));
  EXPECT_TRUE(label(st, QStringLiteral("S1-16-peer"))->text().contains(QStringLiteral("NODE-B 승격 중")));
  EXPECT_EQ(page->statusText(), QStringLiteral("저장 보류 · 전환 뒤 전송"));  // 올릴 판이 없다(동기화 없음)
  ASSERT_NE(page->activeGrid(), nullptr);
  EXPECT_TRUE(page->activeGrid()->failover());
  gridview::TileWidget* tile = page->activeGrid()->tileAt(0, 0);
  ASSERT_NE(tile, nullptr);
  ASSERT_EQ(tile->camera(), QStringLiteral("cam1"));
  EXPECT_EQ(tile->recordingState(), gridview::RecordingState::Unknown);  // T12 "확인 중"
  // 전환 중에는 닫을 수 없다
  screen->banner()->dismiss();
  EXPECT_TRUE(bar->isVisible());

  screen->banner()->finish(QStringLiteral("NODE-B"));
  EXPECT_EQ(label(screen->banner(), QStringLiteral("S1-17-text"))->text(), QStringLiteral("NODE-B 로 전환됨"));
  EXPECT_TRUE(label(st, QStringLiteral("S1-16-node"))->text().contains(QStringLiteral("NODE-A 끊김")));
  EXPECT_TRUE(label(st, QStringLiteral("S1-16-peer"))->text().contains(QStringLiteral("NODE-B Active")));
  EXPECT_FALSE(page->activeGrid()->failover());
  // 전환됨 — 새 노드의 GET /cameras recording_state 로 타일이 다시 ● REC(캔버스 isRec = live && !switching)
  server.clearRequests();
  cam1_rec = {{"state", "recording"}, {"since_us", 0}};
  ASSERT_TRUE(test::waitUntil([&] { return tile->recordingState() == gridview::RecordingState::Recording; }, 10000));
  EXPECT_FALSE(server.requests("GET", "/api/v1/cameras").isEmpty());

  // foClear — ✕ 로 배너를 닫으면 평상 표기로
  screen->banner()->findChild<QToolButton*>(QStringLiteral("S1-17-close"))->click();
  EXPECT_FALSE(bar->isVisible());
  EXPECT_EQ(st->failover(), QString());
}

// e.ack(정보) — [확인] → "확인됨", 미확인 수가 준다. 심각도 표기(기호 · 색)는 그대로
TEST_F(LiveHandlers, InfoAckShowsConfirmedNote) {
  server.route("POST", "/api/v1/events/e1/ack", [](const auto&) { return Response::json(200, {{"ok", true}}); });
  EventPanel* ev = screen->events();
  ev->addEvent({QStringLiteral("e1"), QStringLiteral("cam1"), QStringLiteral("motion"), {}, 2, 5'000'000, false});
  EXPECT_EQ(label(ev, QStringLiteral("S1-14-unacked"))->text(), QStringLiteral("미확인 1"));
  ev->findChild<QPushButton*>(QStringLiteral("S1-14-ack-0"))->click();
  ASSERT_TRUE(test::waitFor([&] { return ev->unackedCount() == 0; }, 10000));
  ASSERT_NE(label(ev, QStringLiteral("S1-14-note-0")), nullptr);
  EXPECT_EQ(label(ev, QStringLiteral("S1-14-note-0"))->text(), QStringLiteral("확인됨"));
  EXPECT_EQ(label(ev, QStringLiteral("S1-14-type-0"))->text(), QStringLiteral("모션 감지"));
  EXPECT_EQ(label(ev, QStringLiteral("S1-14-unacked"))->text(), QStringLiteral("미확인 0"));
  // 서버에서 이미 처리된 채 온 알람 = ✓ 처리됨, 표시 글자 없음
  ev->addEvent({QStringLiteral("e4"), QStringLiteral("cam1"), QStringLiteral("intrusion"), QStringLiteral("al4"), 3, 1'000, true});
  EXPECT_EQ(label(ev, QStringLiteral("S1-14-type-1"))->text(), QStringLiteral("침입 · 처리됨"));
  EXPECT_EQ(label(ev, QStringLiteral("S1-14-note-1")), nullptr);
}

// e.ack(알람) → 메모 창 · r.pick · memoCancel — 취소하면 아무것도 보내지 않고 [확인] 그대로
TEST_F(LiveHandlers, AlarmAckOpensMemoAndCancelKeepsIt) {
  EventPanel* ev = screen->events();
  ev->addEvent(alarmEvent());
  ev->findChild<QPushButton*>(QStringLiteral("S1-14-ack-0"))->click();
  AlarmMemoDialog* memo = screen->memo();
  ASSERT_NE(memo, nullptr);
  EXPECT_TRUE(memo->isVisible());
  EXPECT_EQ(memo->objectName(), QStringLiteral("S1-19"));
  EXPECT_EQ(label(memo, QStringLiteral("S1-19-type"))->text(), QStringLiteral("연결 끊김"));
  EXPECT_EQ(label(memo, QStringLiteral("S1-19-camera"))->text(), screen->cameraName(QStringLiteral("cam9")));
  EXPECT_EQ(memo->result(), QStringLiteral("done"));
  // 캔버스 memo 바탕 — 주 창 전체를 덮는 어두운 막
  QWidget* scrim = screen->memoScrim();
  ASSERT_NE(scrim, nullptr);
  EXPECT_TRUE(scrim->isVisible());
  EXPECT_EQ(scrim->geometry(), window.rect());
  memo->findChild<QPushButton*>(QStringLiteral("S1-19-result-false"))->click();  // r.pick
  EXPECT_EQ(memo->result(), QStringLiteral("false"));
  memo->findChild<QPushButton*>(QStringLiteral("S1-19-cancel"))->click();  // memoCancel
  ASSERT_TRUE(test::waitFor([&] { return screen->memo() == nullptr && screen->memoScrim() == nullptr; }));
  // 아무것도 보내지 않았다 — 알람 처리 · 이벤트 확인 · 인계 어느 쪽도
  EXPECT_EQ(postsExcept(QString()), 0);
  EXPECT_NE(ev->findChild<QPushButton*>(QStringLiteral("S1-14-ack-0")), nullptr);
  EXPECT_EQ(label(ev, QStringLiteral("S1-14-note-0")), nullptr);
}

// memoDone — 메모가 비면 보내지 않고 오류, 적으면 POST /alarms/{id}/resolve {memo} → 행 "조치 기록"
TEST_F(LiveHandlers, MemoDoneRequiresMemoThenResolves) {
  server.route("POST", "/api/v1/alarms/al2/resolve", [](const auto&) { return Response::json(200, {{"state", "resolved"}}); });
  EventPanel* ev = screen->events();
  ev->addEvent(alarmEvent());
  ev->acknowledge(QStringLiteral("e2"));
  AlarmMemoDialog* memo = screen->memo();
  ASSERT_NE(memo, nullptr);
  memo->findChild<QPushButton*>(QStringLiteral("S1-19-done"))->click();
  EXPECT_EQ(memo->errorText(), QStringLiteral("조치 메모를 입력해야 기록할 수 있습니다"));
  EXPECT_TRUE(server.requests("POST", "/api/v1/alarms/al2/resolve").isEmpty());
  memo->findChild<QPlainTextEdit*>(QStringLiteral("S1-19-memo"))->setPlainText(QStringLiteral("현장 확인 — 스위치 포트 불량"));
  EXPECT_EQ(memo->errorText(), QString());
  memo->findChild<QPushButton*>(QStringLiteral("S1-19-done"))->click();
  ASSERT_TRUE(test::waitFor([&] { return screen->memo() == nullptr; }, 10000));
  ASSERT_EQ(server.requests("POST", "/api/v1/alarms/al2/resolve").size(), 1);
  EXPECT_EQ(server.requests("POST", "/api/v1/alarms/al2/resolve")[0].json()["memo"], "현장 확인 — 스위치 포트 불량");
  EXPECT_FALSE(server.requests("POST", "/api/v1/alarms/al2/resolve")[0].json().contains("result"));
  ASSERT_NE(label(ev, QStringLiteral("S1-14-note-0")), nullptr);
  EXPECT_EQ(label(ev, QStringLiteral("S1-14-note-0"))->text(), QStringLiteral("조치 기록"));
  EXPECT_EQ(ev->unackedCount(), 0);
}

// 알람 API 가 없는 서버(404) — 오경보도 이벤트 확인 {memo} 로 같은 기록. 인계는 대체가 없어 창이 남는다
TEST_F(LiveHandlers, MemoFallsBackToEventAckAndHandoverNeedsServer) {
  server.route("POST", "/api/v1/events/e2/ack", [](const auto&) { return Response::json(200, {{"ok", true}}); });
  screen->openMemo(alarmEvent());
  AlarmMemoDialog* memo = screen->memo();
  ASSERT_NE(memo, nullptr);
  memo->setMemo(QStringLiteral("인계함"));
  memo->setResult(QStringLiteral("handover"));
  memo->submit();
  ASSERT_TRUE(test::waitFor([&] { return !memo->errorText().isEmpty(); }, 10000));
  EXPECT_TRUE(memo->errorText().contains(QStringLiteral("/api/v1/handovers")));
  EXPECT_EQ(screen->memo(), memo);  // 메모를 잃지 않게 창을 둔다
  ASSERT_EQ(server.requests("POST", "/api/v1/handovers").size(), 1);
  EXPECT_EQ(server.requests("POST", "/api/v1/handovers")[0].json()["alarm_ids"], json::array({"al2"}));

  memo->setResult(QStringLiteral("false"));
  memo->submit();
  ASSERT_TRUE(test::waitFor([&] { return screen->memo() == nullptr; }, 10000));
  ASSERT_EQ(server.requests("POST", "/api/v1/alarms/al2/resolve").size(), 1);
  EXPECT_EQ(server.requests("POST", "/api/v1/alarms/al2/resolve")[0].json()["result"], "false_alarm");
  ASSERT_EQ(server.requests("POST", "/api/v1/events/e2/ack").size(), 1);
  EXPECT_EQ(server.requests("POST", "/api/v1/events/e2/ack")[0].json()["memo"], "인계함");
}

// 서버 전환 중에는 메모 창의 [확인 기록]을 막는다(전환 뒤 기록)
TEST_F(LiveHandlers, MemoBlockedWhileSwitching) {
  screen->openMemo(alarmEvent());
  AlarmMemoDialog* memo = screen->memo();
  ASSERT_NE(memo, nullptr);
  auto* done = memo->findChild<QPushButton*>(QStringLiteral("S1-19-done"));
  EXPECT_TRUE(done->isEnabled());
  screen->banner()->startSwitching(QStringLiteral("NODE-B"));
  EXPECT_FALSE(done->isEnabled());
  EXPECT_TRUE(memo->errorText().startsWith(QStringLiteral("서버 전환 중")));
  screen->banner()->finish(QStringLiteral("NODE-B"));
  EXPECT_TRUE(done->isEnabled());
}

// [알람 콘솔에서 열기] → alarm.resolve 의도(S16) 뒤 닫힘
TEST_F(LiveHandlers, MemoConsoleOpensAlarmConsole) {
  QVariantMap got;
  host.registerIntent(QStringLiteral("alarm.resolve"), [&](const QVariantMap& args) { got = args; });
  // 의도 live.alarmMemo 로도 연다(명령 팔레트 · E2E)
  EXPECT_TRUE(host.hasIntent(QStringLiteral("live.alarmMemo")));
  host.invoke(QStringLiteral("live.alarmMemo"), {{QStringLiteral("alarm"), QStringLiteral("al2")},
                                                {QStringLiteral("event"), QStringLiteral("e2")},
                                                {QStringLiteral("camera"), QStringLiteral("cam9")}});
  ASSERT_NE(screen->memo(), nullptr);
  EXPECT_EQ(screen->memo()->event().alarm, QStringLiteral("al2"));
  screen->memo()->findChild<QPushButton*>(QStringLiteral("S1-19-console"))->click();
  EXPECT_EQ(got.value(QStringLiteral("alarm")).toString(), QStringLiteral("al2"));
  ASSERT_TRUE(test::waitFor([&] { return screen->memo() == nullptr; }));
}

// openUnlock · doUnlock — login 모듈의 조작 잠금 덮개(S1-18)가 뜨면 도구줄 · 탭 · PTZ 를 막고 [확인] 은 "잠김",
// 타일은 T13. 덮개가 사라지면(해제) 모두 되돌린다.
TEST_F(LiveHandlersWithLogin, ControlLockDimsControlsAndRestores) {
  EventPanel* ev = screen->events();
  ev->addEvent({QStringLiteral("e1"), QStringLiteral("cam1"), QStringLiteral("motion"), {}, 2, 5'000'000, false});
  host.invoke(QStringLiteral("session.controlLock"), {{QStringLiteral("on"), true}});
  ASSERT_NE(window.findChild<QWidget*>(QStringLiteral("S1-18")), nullptr);
  EXPECT_TRUE(screen->controlLocked());
  EXPECT_FALSE(screen->toolbar()->isEnabled());
  EXPECT_FALSE(page->tabBar()->isEnabled());
  EXPECT_FALSE(screen->ptz()->isEnabled());
  ASSERT_NE(page->activeGrid(), nullptr);
  EXPECT_TRUE(page->activeGrid()->tileLocked());
  EXPECT_EQ(ev->findChild<QPushButton*>(QStringLiteral("S1-14-ack-0")), nullptr);
  EXPECT_EQ(label(ev, QStringLiteral("S1-14-note-0"))->text(), QStringLiteral("잠김"));
  // 잠긴 동안 알람 메모 창은 열지 않는다
  screen->openMemo(alarmEvent());
  EXPECT_EQ(screen->memo(), nullptr);
  // 캔버스 dim — 도구줄 · 탭 바 · 트리 · PTZ 불투명도 0.45, 트리도 조작을 막는다
  auto* controls = window.findChild<QToolBar*>(QStringLiteral("S1-toolbar-bar"));
  EXPECT_DOUBLE_EQ(opacityOf(controls), 0.45);
  EXPECT_DOUBLE_EQ(opacityOf(page->tabBar()), 0.45);
  EXPECT_DOUBLE_EQ(opacityOf(screen->ptz()), 0.45);
  auto* tree = window.findChild<QDockWidget*>(QStringLiteral("cameraTree"));
  ASSERT_NE(tree, nullptr);
  EXPECT_FALSE(tree->widget()->isEnabled());
  EXPECT_DOUBLE_EQ(opacityOf(tree->widget()), 0.45);

  // 띠(S1-18) — 자물쇠 아이콘 · 닫힘 단계는 [잠금 해제] 하나, 띠가 도구줄을 아래로 민다
  ControlLockBand* band = screen->lockBand();
  ASSERT_NE(band, nullptr);
  auto* bar = window.findChild<QWidget*>(QStringLiteral("S1-18-bar"));
  auto* password = window.findChild<QLineEdit*>(QStringLiteral("S1-18-password"));
  auto* unlock = window.findChild<QPushButton*>(QStringLiteral("S1-18-unlock"));
  ASSERT_TRUE(bar && password && unlock);
  auto* lock_icon = bar->findChild<QLabel*>(QStringLiteral("S1-18-icon"));
  ASSERT_NE(lock_icon, nullptr);
  EXPECT_FALSE(lock_icon->pixmap().isNull());
  EXPECT_FALSE(band->unlockOpen());
  EXPECT_FALSE(password->isVisible());
  EXPECT_FALSE(window.findChild<QPushButton*>(QStringLiteral("S1-18-switch"))->isVisible());
  EXPECT_EQ(unlock->text(), QStringLiteral("잠금 해제"));
  QToolBar* space = band->spacer();
  ASSERT_NE(space, nullptr);
  ASSERT_TRUE(test::waitFor([&] { return space->isVisible() && space->height() >= bar->height(); }));
  EXPECT_GE(controls->mapTo(&window, QPoint(0, 0)).y(), bar->mapTo(&window, QPoint(0, bar->height())).y());
  // 띠가 빈 줄 위에 보인다(빈 줄이 띠를 가리지 않는다)
  bool on_top = false;
  for (QWidget* w = window.childAt(bar->mapTo(&window, bar->rect().center())); w; w = w->parentWidget())
    on_top = on_top || w == bar;
  EXPECT_TRUE(on_top);

  // openUnlock — 비밀번호 칸 · [취소] · [해제]
  unlock->click();
  EXPECT_TRUE(band->unlockOpen());
  auto* cancel = window.findChild<QPushButton*>(QStringLiteral("S1-18-close-unlock"));
  ASSERT_NE(cancel, nullptr);
  EXPECT_TRUE(password->isVisible());
  EXPECT_TRUE(cancel->isVisible());
  EXPECT_EQ(unlock->text(), QStringLiteral("해제"));
  // closeUnlock — 닫힘 단계로, 아무것도 보내지 않는다
  cancel->click();
  EXPECT_FALSE(band->unlockOpen());
  EXPECT_FALSE(password->isVisible());
  EXPECT_EQ(unlock->text(), QStringLiteral("잠금 해제"));
  EXPECT_TRUE(server.requests("POST", "/api/v1/auth/unlock").isEmpty());

  // doUnlock — 틀린 비밀번호는 서버가 거절, 잠금 · 열린 단계 그대로
  unlock->click();
  password->setText(QStringLiteral("nope"));
  unlock->click();
  ASSERT_TRUE(test::waitUntil([&] { return server.requests("POST", "/api/v1/auth/unlock").size() == 1; }, 10000));
  auto* error = bar->findChild<QLabel*>(QStringLiteral("S1-18-error"));
  ASSERT_TRUE(test::waitUntil([&] { return error && error->isVisible(); }, 10000));
  EXPECT_TRUE(screen->controlLocked());
  EXPECT_TRUE(band->unlockOpen());
  // 맞는 비밀번호 → POST /api/v1/auth/unlock {password} → 덮개가 사라지고 화면이 풀린다
  password->setText(QStringLiteral("pw"));
  unlock->click();
  ASSERT_TRUE(test::waitUntil([&] { return !screen->controlLocked(); }, 10000));
  ASSERT_EQ(server.requests("POST", "/api/v1/auth/unlock").size(), 2);
  EXPECT_EQ(server.requests("POST", "/api/v1/auth/unlock")[1].json().value("password", ""), "pw");
  EXPECT_EQ(window.findChild<QWidget*>(QStringLiteral("S1-18")), nullptr);
  EXPECT_EQ(screen->lockBand(), nullptr);
  EXPECT_EQ(window.findChild<QToolBar*>(QStringLiteral("S1-18-space")), nullptr);
  EXPECT_TRUE(screen->toolbar()->isEnabled());
  EXPECT_TRUE(page->tabBar()->isEnabled());
  EXPECT_TRUE(screen->ptz()->isEnabled());
  EXPECT_TRUE(tree->widget()->isEnabled());
  EXPECT_DOUBLE_EQ(opacityOf(controls), 1.0);
  EXPECT_DOUBLE_EQ(opacityOf(tree->widget()), 1.0);
  EXPECT_FALSE(page->activeGrid()->tileLocked());
  EXPECT_NE(ev->findChild<QPushButton*>(QStringLiteral("S1-14-ack-0")), nullptr);
}

// m.pick — 카메라 트리 보기(지역 · 그룹 · 전체) 세그먼트: 누른 것만 켜진다(트리는 camera_tree 모듈, 라이브 왼쪽 도크)
TEST_F(LiveHandlersWithLogin, TreeModePickSwitchesSegment) {
  auto* tree = window.findChild<QDockWidget*>(QStringLiteral("cameraTree"));
  ASSERT_NE(tree, nullptr);
  const auto mode = [&](const char* id) {
    return tree->findChild<QAbstractButton*>(QStringLiteral("S1-08-mode-") + QLatin1String(id));
  };
  ASSERT_TRUE(mode("region") && mode("group") && mode("all"));
  EXPECT_TRUE(mode("region")->isChecked());
  for (const char* id : {"group", "all", "region"}) {
    mode(id)->click();
    for (const char* other : {"region", "group", "all"})
      EXPECT_EQ(mode(other)->isChecked(), QLatin1String(id) == QLatin1String(other)) << id << " / " << other;
  }
}

// setTheme — AppBar 테마 단추(공용)가 바꾼 테마를 라이브 화면이 다시 칠한다(캔버스 th-dark ↔ th-light)
TEST_F(LiveHandlers, ThemeSwitchRepaintsLiveScreen) {
  auto& tm = ui::ThemeManager::instance();
  const auto pn = [&] { return tm.color(u"pn").name(QColor::HexRgb); };
  const QString dark_pn = pn();
  EXPECT_TRUE(screen->ptz()->styleSheet().contains(dark_pn, Qt::CaseInsensitive));
  tm.setTheme(ui::Theme::Light);
  const QString light_pn = pn();
  ASSERT_NE(dark_pn, light_pn);
  EXPECT_TRUE(screen->ptz()->styleSheet().contains(light_pn, Qt::CaseInsensitive));
  EXPECT_TRUE(screen->events()->styleSheet().contains(light_pn, Qt::CaseInsensitive));
  EXPECT_FALSE(screen->ptz()->styleSheet().contains(dark_pn, Qt::CaseInsensitive));
  tm.setTheme(ui::Theme::Dark);
  EXPECT_TRUE(screen->ptz()->styleSheet().contains(dark_pn, Qt::CaseInsensitive));
}

// 상태 표시줄 연결 n/N — 탭을 바꾸거나 닫으면 그 탭의 타일로 바로 다시 센다(1초 주기를 기다리지 않는다)
TEST_F(LiveHandlers, StatusConnectionCountFollowsActiveTab) {
  auto* connected = label(screen->status(), QStringLiteral("S1-16-connected"));
  ASSERT_TRUE(test::waitFor([&] { return connected->text().contains(QStringLiteral("0/1")); }));
  applyGridPreset(&model, b, QStringLiteral("2x2"));
  model.setCellCamera(b, 0, 0, QStringLiteral("cam9"));
  model.setCellCamera(b, 0, 1, QStringLiteral("cam1"));
  page->tabBar()->setCurrentIndex(1);
  ASSERT_TRUE(test::waitFor([&] { return connected->text().contains(QStringLiteral("0/2")); }, 500));
  page->tabBar()->setCurrentIndex(0);
  ASSERT_TRUE(test::waitFor([&] { return connected->text().contains(QStringLiteral("0/1")); }, 500));
  // 서버가 셈을 주면(health.connected / cameras) 그것 — 캔버스 46/48 · 복제 지연
  screen->status()->setPeer(QStringLiteral("NODE-B"), QStringLiteral("standby"));
  screen->status()->setHealth({{"cameras", 48}, {"connected", 46}, {"replication", {{"lag_ms", 400}}}});
  EXPECT_TRUE(connected->text().contains(QStringLiteral("46/48")));
  EXPECT_TRUE(label(screen->status(), QStringLiteral("S1-16-peer"))->text().contains(QStringLiteral("NODE-B Standby · 지연 0.4초")));
}

// 탭 바 오른쪽 저장 글 — 처음 "자동 저장됨 HH:MM", 전환 중 올리지 못한 판이 있으면 "저장 대기 1건 · 전환 뒤 전송"
TEST_F(LiveHandlersWithSync, TabBarSaveStatusAndPendingCount) {
  EXPECT_TRUE(page->statusText().startsWith(QStringLiteral("자동 저장됨 ")));
  remote.setOnline(false);
  screen->banner()->startSwitching(QStringLiteral("NODE-B"));
  model.renameTab(b, QStringLiteral("주차장 2"));
  ASSERT_TRUE(test::waitFor([&] { return sync->dirty(); }));
  EXPECT_EQ(page->statusText(), QStringLiteral("저장 대기 1건 · 전환 뒤 전송"));
  screen->banner()->finish(QStringLiteral("NODE-B"));
  EXPECT_EQ(page->statusText(), QStringLiteral("저장 대기 1건"));
  remote.setOnline(true);  // 다시 붙으면 올린다
  ASSERT_TRUE(test::waitUntil([&] { return !sync->dirty(); }, 10000));
  ASSERT_TRUE(test::waitFor([&] { return page->statusText().startsWith(QStringLiteral("자동 저장됨 ")); }));
}

// PTZ "제어 중: 누구"(S1-15) — 다른 사용자가 더 높은 우선순위로 쥐고 있으면 잠김
TEST_F(LiveHandlers, PtzShowsControllerAndLocks) {
  server.route("GET", "/api/v1/cameras/cam1/ptz", [](const auto&) {
    return Response::json(200, {{"presets", json::array()}, {"controller", {{"user", "park"}, {"priority", 5}}}, {"locked", true}});
  });
  page->activeGrid()->selectCell(0, 0);
  auto* who = label(screen->ptz(), QStringLiteral("S1-15-controller"));
  ASSERT_NE(who, nullptr);
  ASSERT_TRUE(test::waitUntil([&] { return who->text() == QStringLiteral("제어 중: park · 잠김"); }, 10000));
  EXPECT_FALSE(screen->ptz()->findChild<QWidget*>(QStringLiteral("S1-15-controls"))->isEnabled());
  screen->ptz()->setController({}, false);
  EXPECT_EQ(who->text(), QStringLiteral("제어 중: 없음"));
  EXPECT_TRUE(screen->ptz()->findChild<QWidget*>(QStringLiteral("S1-15-controls"))->isEnabled());
}

// 상태 표시줄 — 저장 사용률 주의(▲ 70%↑) · 위험(◆ 90%↑)만 보이고, 그 아래는 숨긴다
// C4 L1 · L2(S1-10 · 디자인 단축키 표 「라이브 I · S · A · Z」 · PRD E2E-S1-09 · KEY-02): 고른 타일의 카메라로
// I = 30초 전부터 재생(PLAYBACK 없으면 「재생 권한 필요」 · 재생 0회) · S = 스냅샷(EXPORT — 저장 전 POST /snapshots/save, 없으면 저장
// 0회) · A = 이 판 범위 밖 안내 · Z = 디지털 줌 1 → 2 → 4 → 1.
TEST_F(LiveHandlers, LiveKeysReplaySnapshotAudioZoom) {
  QTemporaryDir shots;  // 사용자 그림 폴더(Pictures/NVR)에 남기지 않는다(총괄 · t183 MINOR ④)
  ASSERT_TRUE(shots.isValid());
  screen->setSnapshotDir(shots.path());
  QList<QVariantMap> opened;
  host.registerIntent(QStringLiteral("playback.open"), [&](const QVariantMap& args) { opened << args; });
  server.route("POST", "/api/v1/snapshots/save",
               [](const auto&) { return Response::json(200, {{"id", "snap-1"}, {"watermark", "kim · snap-1"}}); });
  model.setCellCamera(a, 0, 2, QStringLiteral("cam9"));  // 4x4m 은 (0,0)~(1,1) 이 한 타일 — 그 밖 칸
  auto* grid = page->activeGrid();
  ASSERT_NE(grid, nullptr);
  ASSERT_TRUE(test::waitFor([&] { return screen->cameraPermissions(QStringLiteral("cam9")).has_value(); }));
  const auto trigger = [&](const char* id) { registry.action(QString::fromLatin1(id))->trigger(); };
  const auto notice = [&] { return label(&window, QStringLiteral("statusNotice"))->text(); };

  grid->selectCell(0, 0);  // cam1 — 재생 · 내보내기 권한 있음
  const qint64 before = QDateTime::currentMSecsSinceEpoch() * 1000;
  trigger("live.replay");
  ASSERT_EQ(opened.size(), 1);
  EXPECT_EQ(opened[0].value(QStringLiteral("cameras")).toStringList(), QStringList{QStringLiteral("cam1")});
  const qint64 at = opened[0].value(QStringLiteral("at_us")).toLongLong();
  EXPECT_GE(at, before - 31'000'000);
  EXPECT_LE(at, QDateTime::currentMSecsSinceEpoch() * 1000 - 29'000'000);

  trigger("live.snapshot");
  ASSERT_TRUE(test::waitFor([&] { return !screen->lastSnapshot().isEmpty(); }));
  const auto saves = server.requests("POST", QStringLiteral("/api/v1/snapshots/save"));
  ASSERT_EQ(saves.size(), 1);
  EXPECT_EQ(saves[0].json()["camera"], "cam1");
  EXPECT_EQ(saves[0].json()["source"], "live");
  EXPECT_TRUE(QFileInfo::exists(screen->lastSnapshot())) << screen->lastSnapshot().toStdString();
  EXPECT_TRUE(screen->lastSnapshot().startsWith(shots.path())) << screen->lastSnapshot().toStdString();

  trigger("live.zoom");
  EXPECT_EQ(grid->tileAt(0, 0)->zoom(), 2);
  trigger("live.zoom");
  trigger("live.zoom");
  EXPECT_EQ(grid->tileAt(0, 0)->zoom(), 1);

  trigger("live.audio");
  EXPECT_EQ(notice(), QStringLiteral("오디오 켜기/끄기는 이 판에서 지원하지 않습니다"));

  grid->selectCell(0, 2);  // cam9 — 라이브만
  // 디자인 S1-10: PLAYBACK 없으면 I 는 비활성 + 「재생 권한 필요」(472f MINOR ②) — 메뉴 · 단축키가 같은 동작이라 둘 다 꺼진다
  QAction* replay = registry.action(QStringLiteral("live.replay"));
  EXPECT_FALSE(replay->isEnabled());
  EXPECT_EQ(replay->toolTip(), QStringLiteral("재생 권한 필요"));
  trigger("live.replay");
  EXPECT_EQ(opened.size(), 1);  // 재생 0회
  registry.setActiveScopes({actions::Scope::Grid, actions::Scope::Live});  // 범위를 다시 정해도 꺼진 채
  EXPECT_FALSE(replay->isEnabled());
  trigger("live.snapshot");
  EXPECT_EQ(server.requests("POST", QStringLiteral("/api/v1/snapshots/save")).size(), 1);  // 저장 0회
  EXPECT_TRUE(notice().contains(QStringLiteral("EXPORT"))) << notice().toStdString();

  grid->selectCell(1, 2);  // 빈 칸 — 권한 문제가 아니므로 켜져 있고 누르면 안내
  EXPECT_TRUE(replay->isEnabled());
  trigger("live.replay");
  EXPECT_EQ(opened.size(), 1);
  EXPECT_EQ(notice(), QStringLiteral("카메라 타일을 먼저 고릅니다"));
  grid->selectCell(0, 0);  // cam1 — 다시 켜진다
  EXPECT_TRUE(replay->isEnabled());
  EXPECT_TRUE(replay->toolTip() != QStringLiteral("재생 권한 필요"));
}

// 서버에 POST /snapshots/save 가 없으면(404) 라이브 S 도 재생처럼 「서버 준비 중」 안내 — 늘 실패 안내가 아니다(총괄 · t183 MINOR ①).
TEST_F(LiveHandlers, LiveSnapshotWithoutServerSaysServerPending) {
  QTemporaryDir shots;
  ASSERT_TRUE(shots.isValid());
  screen->setSnapshotDir(shots.path());
  page->activeGrid()->selectCell(0, 0);  // cam1
  registry.action(QStringLiteral("live.snapshot"))->trigger();
  const auto notice = [&] { return label(&window, QStringLiteral("statusNotice"))->text(); };
  ASSERT_TRUE(test::waitFor([&] { return server.requests("POST", QStringLiteral("/api/v1/snapshots/save")).size() == 1; }));
  ASSERT_TRUE(test::waitFor([&] { return !notice().isEmpty(); }));
  EXPECT_EQ(notice(), QStringLiteral("스냅샷 — 서버 준비 중 (POST /api/v1/snapshots/save)"));
  EXPECT_TRUE(screen->lastSnapshot().isEmpty());
  EXPECT_TRUE(QDir(shots.path()).isEmpty());
}

TEST_F(LiveHandlers, StatusBarStorageWarningAndPeer) {
  LiveStatusBar* st = screen->status();
  auto* storage = label(st, QStringLiteral("S1-16-storage"));
  st->setHealth({{"volumes", {{{"path", "F:"}, {"used_pct", 50}}}}});
  EXPECT_TRUE(storage->parentWidget()->isHidden());
  st->setHealth({{"volumes", {{{"path", "F:"}, {"used_pct", 88}, {"retention_days", 41}}}}});
  EXPECT_FALSE(storage->parentWidget()->isHidden());
  EXPECT_TRUE(storage->text().contains(QStringLiteral("저장 F: 88% · 보존 약 41일")));
  st->setHealth({{"volumes", {{{"id", "D"}, {"used_bytes", 95}, {"total_bytes", 100}}}}});
  EXPECT_TRUE(storage->text().contains(QStringLiteral("저장 D: 95%")));
  EXPECT_TRUE(label(st, QStringLiteral("S1-16-peer"))->parentWidget()->isHidden());  // 단일 노드
}

// 서버 GET /system/health 의 실제 꼴(PRD · routes_system.cpp healthVolumes — volumes[]{id, role, state, total_bytes, free_bytes},
// 공간을 못 읽은 볼륨은 두 바이트 값이 null)로 저장 경고가 70% ▲ · 90% ◆ 에서 뜬다. 앞에는 used_pct · used_bytes 만 읽어
// 실서버에서는 경고가 한 번도 뜨지 않았다(U-054 서버 ↔ 클라이언트 계약).
// 서버 GET /system/health 의 camera_states{online, offline, auth_failed, unsupported, idle, disabled}(합 = cameras, routes_system.cpp)로
// 「연결 n/N」 — n = online. 앞에는 서버가 내지 않는 connected 를 읽어 늘 이 화면 타일 셈이었다(U-054 · 디자인 S1-16).
TEST_F(LiveHandlers, StatusBarConnectedFromServerCameraStates) {
  auto* connected = label(screen->status(), QStringLiteral("S1-16-connected"));
  screen->status()->setHealth({{"cameras", 5},
                               {"camera_states", {{"online", 3}, {"offline", 1}, {"auth_failed", 0}, {"unsupported", 0}, {"idle", 1}, {"disabled", 0}}},
                               {"recording", 3}});
  EXPECT_TRUE(connected->text().contains(QStringLiteral("3/5"))) << connected->text().toStdString();
}

// 서버 GET /cameras 는 recording_state 를 문자열로 두고 곁에 recording_state_since_us(공백 시작 UTC μs)를 낸다(routes_cameras.cpp:248).
// 타일 「녹화 공백 n초」 는 그 시각부터 센다 — 앞에는 객체 꼴의 since_us 만 읽어 받은 때부터 0초로 셌다.
TEST_F(LiveHandlers, RecordingGapSinceFromServerField) {
  cam1_rec = "gap";
  cam1_since = static_cast<qint64>(QDateTime::currentMSecsSinceEpoch() - 600'000) * 1000;  // 10분 전
  gridview::TileWidget* tile = page->activeGrid()->tileAt(0, 0);
  ASSERT_NE(tile, nullptr);
  ASSERT_EQ(tile->camera(), QStringLiteral("cam1"));
  ASSERT_TRUE(test::waitUntil([&] { return tile->recordingState() == gridview::RecordingState::Gap; }, 10000));
  const QString text = tile->badgeText();
  ASSERT_TRUE(text.startsWith(QStringLiteral("녹화 공백 "))) << text.toStdString();
  const int seconds = text.mid(6).chopped(1).toInt();
  EXPECT_GE(seconds, 590) << text.toStdString();
}

TEST_F(LiveHandlers, StatusBarStorageWarningFromServerHealthShape) {
  LiveStatusBar* st = screen->status();
  auto* storage = label(st, QStringLiteral("S1-16-storage"));
  const auto vol = [](const char* id, json total, json free) {
    return json{{"id", id}, {"role", "primary"}, {"state", "online"}, {"total_bytes", total}, {"free_bytes", free}};
  };
  const json unread = vol("V0", nullptr, nullptr);  // 공간을 못 읽은 볼륨 — 건너뛴다
  const QString warn = ui::ThemeManager::instance().color(u"evt").name();
  const QString danger = ui::ThemeManager::instance().color(u"rect").name();

  st->setHealth({{"volumes", {unread, vol("V1", 1000, 310)}}});  // 69%
  EXPECT_TRUE(storage->parentWidget()->isHidden());

  st->setHealth({{"volumes", {unread, vol("V1", 1000, 300)}}});  // 70% ▲
  EXPECT_FALSE(storage->parentWidget()->isHidden());
  EXPECT_TRUE(storage->text().contains(QStringLiteral("저장 V1: 70%"))) << storage->text().toStdString();
  EXPECT_TRUE(storage->text().contains(warn));

  st->setHealth({{"volumes", {vol("V1", 1000, 300), unread, vol("V2", 1000, 100)}}});  // 가장 찬 V2 90% ◆
  EXPECT_TRUE(storage->text().contains(QStringLiteral("저장 V2: 90%"))) << storage->text().toStdString();
  EXPECT_TRUE(storage->text().contains(danger));

  st->setHealth({{"volumes", {unread}}});  // 읽은 볼륨이 없으면 숨김
  EXPECT_TRUE(storage->parentWidget()->isHidden());
}
