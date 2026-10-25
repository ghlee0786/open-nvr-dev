// S1 라이브 — 캔버스 Main.dc.html 의 DCLogic 핸들러별 상태 전환 시험(offscreen · 가짜 서버).
// 핸들러 이름은 캔버스 그대로: pick(분할) · toggleRotation · t.pick · addTab · closeTab · undoClose · hideToast · foClear
// · e.ack(정보 · 알람) · r.pick · memoCancel · memoDone · openUnlock/doUnlock(잠금 반응). 대조표: docs/designs/fidelity/s1-live.md
#include <QAction>
#include <QLabel>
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
#include "layout/layout_model.h"
#include "net/rest_client.h"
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
    server.route("GET", "/api/v1/cameras", [](const auto&) {
      return Response::json(200, {{{"id", "cam1"}, {"name", "정문 PTZ-01"}}, {{"id", "cam9"}, {"name", "후문 BulletCam9"}}});
    });
    rest.setBaseUrl(server.url());
    actions::registerDefaults(registry);
    a = model.addTab(QStringLiteral("정문 감시"));
    applyGridPreset(&model, a, QStringLiteral("4x4m"));
    model.setCellCamera(a, 0, 0, QStringLiteral("cam1"));
    b = model.addTab(QStringLiteral("주차장"));
    model.setActiveTab(a);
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
    const screens::ScreenContext ctx{nullptr, &rest, &model, nullptr, &registry, &window, nullptr, nullptr, &host};
    if (with_login) screens::installLogin(ctx);
    screen = new LiveScreen(ctx, page, page);
    for (const actions::ActionDef& d : registry.all()) window.addAction(registry.action(d.id));
    registry.setActiveScopes({actions::Scope::Grid, actions::Scope::Live});
    window.resize(1440, 900);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
  }

  QLabel* label(QWidget* root, const QString& name) { return root->findChild<QLabel*>(name); }

  bool with_login = false;
  FakeHttpServer server;
  net::RestClient rest;
  layout::LayoutModel model;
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
  g->findChild<QPushButton*>(QStringLiteral("S1-13-close"))->click();
  EXPECT_EQ(model.tab(t5), nullptr);
  ui::kit::Toast* toast = screen->lastUndo();
  ASSERT_NE(toast, nullptr);
  EXPECT_EQ(toast->findChild<QLabel*>(QStringLiteral("toastText"))->text(), QStringLiteral("'새 탭' 닫힘"));
  // undoClose — 같은 자리 · 같은 내용 · 활성으로
  toast->undo();
  ASSERT_NE(model.tab(t5), nullptr);
  EXPECT_EQ(qs(model.layout().active_tab), t5);
  EXPECT_EQ(screen->lastUndo(), nullptr);

  // hideToast — ✕ 는 되돌리지 않고 닫기만
  page->findChild<QToolButton*>(QStringLiteral("S1-09-close-") + t5)->click();
  ASSERT_EQ(model.tab(t5), nullptr);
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
  EXPECT_EQ(page->statusText(), QStringLiteral("저장 대기 · 전환 뒤 전송"));
  ASSERT_NE(page->activeGrid(), nullptr);
  EXPECT_TRUE(page->activeGrid()->failover());
  // 전환 중에는 닫을 수 없다
  screen->banner()->dismiss();
  EXPECT_TRUE(bar->isVisible());

  screen->banner()->finish(QStringLiteral("NODE-B"));
  EXPECT_EQ(label(screen->banner(), QStringLiteral("S1-17-text"))->text(), QStringLiteral("NODE-B 로 전환됨"));
  EXPECT_TRUE(label(st, QStringLiteral("S1-16-node"))->text().contains(QStringLiteral("NODE-A 끊김")));
  EXPECT_TRUE(label(st, QStringLiteral("S1-16-peer"))->text().contains(QStringLiteral("NODE-B Active")));
  EXPECT_FALSE(page->activeGrid()->failover());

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
  memo->findChild<QPushButton*>(QStringLiteral("S1-19-result-false"))->click();  // r.pick
  EXPECT_EQ(memo->result(), QStringLiteral("false"));
  memo->findChild<QPushButton*>(QStringLiteral("S1-19-cancel"))->click();  // memoCancel
  ASSERT_TRUE(test::waitFor([&] { return screen->memo() == nullptr; }));
  EXPECT_TRUE(server.requests().isEmpty() || server.requests("POST", "/api/v1/alarms/al2/resolve").isEmpty());
  EXPECT_NE(ev->findChild<QPushButton*>(QStringLiteral("S1-14-ack-0")), nullptr);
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

  delete host.findChild<QObject*>(QStringLiteral("lockManager"));  // 해제(덮개가 사라짐)
  ASSERT_TRUE(test::waitFor([&] { return !screen->controlLocked(); }));
  EXPECT_TRUE(screen->toolbar()->isEnabled());
  EXPECT_TRUE(page->tabBar()->isEnabled());
  EXPECT_TRUE(screen->ptz()->isEnabled());
  EXPECT_FALSE(page->activeGrid()->tileLocked());
  EXPECT_NE(ev->findChild<QPushButton*>(QStringLiteral("S1-14-ack-0")), nullptr);
}

// 상태 표시줄 — 저장 사용률 주의(▲ 70%↑) · 위험(◆ 90%↑)만 보이고, 그 아래는 숨긴다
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
