// 라이브 작업 공간(S1) 시험 — 분할 프리셋 · 탭 순환 · 탭 바(닫기 · 되돌리기 · 메뉴) · 도구줄 · 이벤트 패널(가짜 서버)
// · PTZ(서버 준비 중) · 아래 타임라인 · 전환 배너 · 상태 표시줄 · 화면 모듈 조립(도크 · 하단 패널 · 의도 · 동작).
#include <functional>

#include <QAction>
#include <QComboBox>
#include <QLabel>
#include <QRegularExpression>
#include <QDockWidget>
#include <QMenu>
#include <QPushButton>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTabBar>
#include <QTest>
#include <QToolBar>
#include <QToolButton>
#include <QWheelEvent>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "common/json_util.h"
#include "gridview/grid_view.h"
#include "layout/grid_engine.h"
#include "layout/layout_model.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/live/alarm_memo.h"
#include "screens/live/event_panel.h"
#include "screens/live/failover_banner.h"
#include "screens/live/live_page.h"
#include "screens/live/live_presets.h"
#include "screens/live/live_rotation.h"
#include "screens/live/live_screen.h"
#include "screens/live/live_status.h"
#include "screens/live/live_timeline.h"
#include "screens/live/live_toolbar.h"
#include "screens/live/ptz_panel.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "timeline/timeline_widget.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/toast.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::live;
using nlohmann::json;
using test::FakeHttpServer;
using Response = FakeHttpServer::Response;
using SState = ui::kit::ScreenState::State;

namespace {

QStringList cellCameras(const layout::LayoutModel& m, const QString& tab) {
  QStringList out;
  for (const layout::Cell& c : m.tab(tab)->grid.cells) out << (c.camera ? qs(*c.camera) : QString());
  return out;
}

// 탭 하나에 카메라를 행 우선으로 채운다
QString addTab(layout::LayoutModel& m, const QString& name, int n, const QStringList& cams) {
  const QString id = m.addTab(name);
  m.setGridSize(id, n, n);
  for (int i = 0; i < cams.size(); ++i) m.setCellCamera(id, i / n, i % n, cams[i]);
  return id;
}

QStringList camList(int n) {
  QStringList out;
  for (int i = 1; i <= n; ++i) out << QStringLiteral("cam%1").arg(i);
  return out;
}

class LiveTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  }
};

}  // namespace

// ---------------------------------------------------------------- 분할 프리셋

TEST_F(LiveTest, PresetShapesAreRecognised) {
  EXPECT_EQ(presetOf(presetGrid(QStringLiteral("1"))), QStringLiteral("1"));
  EXPECT_EQ(presetOf(presetGrid(QStringLiteral("3x3"))), QStringLiteral("3x3"));
  const layout::Grid merged = presetGrid(QStringLiteral("4x4m"));
  EXPECT_EQ(merged.cells.size(), 13u);  // 2×2 하나 + 12
  EXPECT_EQ(merged.cells[0].rs, 2);
  EXPECT_EQ(presetOf(merged), QStringLiteral("4x4m"));
  EXPECT_EQ(presetGrid(QStringLiteral("1+7")).cells.size(), 8u);
  layout::Grid plain = presetGrid(QStringLiteral("2x2"));
  plain.cols = 3;
  EXPECT_EQ(presetOf(layout::normalize(plain)), QString());  // 2×3 은 프리셋이 아니다
}

TEST_F(LiveTest, ApplyPresetRefillsInOrderAndReportsOverflow) {
  layout::LayoutModel m;
  const QString tab = addTab(m, QStringLiteral("정문"), 4, camList(10));
  // 4×4 병합(13칸) → 10대 모두 들어가고 순서 그대로
  EXPECT_TRUE(applyGridPreset(&m, tab, QStringLiteral("4x4m")).isEmpty());
  EXPECT_EQ(presetOf(m.tab(tab)->grid), QStringLiteral("4x4m"));
  EXPECT_EQ(cellCameras(m, tab).mid(0, 10), camList(10));
  // 2×2 → 4대만, 나머지 6대는 돌려준다
  EXPECT_EQ(applyGridPreset(&m, tab, QStringLiteral("2x2")), camList(10).mid(4));
  EXPECT_EQ(cellCameras(m, tab), camList(4));
  // 병합이 남지 않는다
  EXPECT_EQ(presetOf(m.tab(tab)->grid), QStringLiteral("2x2"));
  // 1+7 은 큰 칸이 첫 카메라
  applyGridPreset(&m, tab, QStringLiteral("1+7"));
  EXPECT_EQ(m.tab(tab)->grid.cells[0].rs, 3);
  EXPECT_EQ(cellCameras(m, tab).mid(0, 4), camList(4));
  // 모르는 id · 없는 탭은 아무것도 하지 않는다
  EXPECT_TRUE(applyGridPreset(&m, tab, QStringLiteral("9x9")).isEmpty());
  EXPECT_EQ(presetOf(m.tab(tab)->grid), QStringLiteral("1+7"));
}

// U-046 시연 결함 2: 툴바 4분할 → 1분할 → 4분할 — 넘친 카메라는 탭에 숨김으로 남고(S1-03) 다시 늘리면 차례로 돌아온다
TEST_F(LiveTest, PresetShrinkThenGrowRestoresHiddenCameras) {
  layout::LayoutModel m;
  const QString tab = addTab(m, QStringLiteral("정문"), 2, camList(3));
  EXPECT_EQ(applyGridPreset(&m, tab, QStringLiteral("1")), camList(3).mid(1));
  EXPECT_EQ(cellCameras(m, tab), camList(1));
  EXPECT_EQ(m.tab(tab)->hidden.size(), 2u);
  EXPECT_TRUE(applyGridPreset(&m, tab, QStringLiteral("2x2")).isEmpty());
  EXPECT_EQ(cellCameras(m, tab), camList(3) << QString());  // 4칸에 3대 — 마지막 칸은 빈 칸
  EXPECT_TRUE(m.tab(tab)->hidden.empty());
}

// ---------------------------------------------------------------- 탭 순환

TEST_F(LiveTest, RotationAdvancesAfterDwellAndHoldsOnCriticalAlarm) {
  layout::LayoutModel m;
  const QString a = m.addTab(QStringLiteral("A")), b = m.addTab(QStringLiteral("B")), c = m.addTab(QStringLiteral("C"));
  m.setTabDwell(a, 2);
  m.setTabDwell(b, 3);
  m.setTabInRotation(b, false);  // B 는 건너뛴다
  m.setActiveTab(a);
  TabRotation rot(&m);
  EXPECT_FALSE(rot.enabled());
  EXPECT_EQ(rot.statusText(), QString());
  rot.tick();
  EXPECT_EQ(qs(m.layout().active_tab), a);

  m.setRotation(true, true);
  EXPECT_EQ(rot.statusText(), QStringLiteral("다음 탭까지 2초"));
  rot.tick();
  EXPECT_EQ(rot.statusText(), QStringLiteral("다음 탭까지 1초"));
  rot.tick();
  EXPECT_EQ(qs(m.layout().active_tab), c);
  EXPECT_EQ(rot.remainingSeconds(), 15);  // C 의 기본 머무는 시간

  rot.setAlarmPending(true);
  EXPECT_TRUE(rot.held());
  EXPECT_EQ(rot.statusText(), QStringLiteral("순환 멈춤 · 심각 알람 처리 대기"));
  for (int i = 0; i < 20; ++i) rot.tick();
  EXPECT_EQ(qs(m.layout().active_tab), c);
  // 닫힌 뒤 30초 동안 입력이 없으면 재개(디자인 Alarm.dc.html:48 · Storyboard2 SB8)
  rot.setAlarmPending(false);
  EXPECT_FALSE(rot.held());
  EXPECT_EQ(rot.statusText(), QStringLiteral("순환 멈춤 · 입력 없으면 30초 뒤 재개"));
  for (int i = 0; i < 30; ++i) rot.tick();
  EXPECT_EQ(rot.statusText(), QStringLiteral("다음 탭까지 15초"));
  EXPECT_EQ(qs(m.layout().active_tab), c);
  for (int i = 0; i < 15; ++i) rot.tick();
  EXPECT_EQ(qs(m.layout().active_tab), a);
}

// 심각 알람이 닫힌 뒤의 30초 — 그 사이 입력이 있으면 다시 30초. 입력 멈춤(pause_on_input)을 꺼도 이 30초는 기다린다.
// 알람으로 멈추지 않았으면(pause_on_event 끔 · 순환 끔) 기다릴 것이 없다.
TEST_F(LiveTest, RotationWaitsThirtySecondsAfterCriticalAlarmCloses) {
  layout::LayoutModel m;
  const QString a = m.addTab(QStringLiteral("A")), b = m.addTab(QStringLiteral("B"));
  m.setTabDwell(a, 15);
  m.setTabDwell(b, 15);
  m.setActiveTab(a);
  layout::Layout l = m.layout();
  l.extra["live"]["pause_on_input"] = false;
  m.replace(l);
  m.setRotation(true, true);
  TabRotation rot(&m);
  rot.setAlarmPending(true);
  for (int i = 0; i < 60; ++i) rot.tick();
  rot.setAlarmPending(false);
  for (int i = 0; i < 20; ++i) rot.tick();
  EXPECT_EQ(rot.statusText(), QStringLiteral("순환 멈춤 · 입력 없으면 10초 뒤 재개"));
  rot.noteInput();
  for (int i = 0; i < 30; ++i) {
    EXPECT_TRUE(rot.inputHeld()) << i;
    rot.tick();
  }
  EXPECT_FALSE(rot.inputHeld());
  EXPECT_EQ(rot.remainingSeconds(), 15);
  rot.noteInput();  // 30초가 지난 뒤의 입력은 설정(pause_on_input 끔)대로 세지 않는다
  EXPECT_FALSE(rot.inputHeld());
  // 다시 오면 다시 기다린다
  rot.setAlarmPending(true);
  EXPECT_TRUE(rot.held());
  rot.setAlarmPending(false);
  EXPECT_TRUE(rot.inputHeld());
  // 기다리는 동안 순환을 껐다 켜면(사람이 켬) 바로 센다
  m.setRotation(false, true);
  m.setRotation(true, true);
  EXPECT_FALSE(rot.inputHeld());
  // 이벤트로 멈추지 않는 설정이면 닫혀도 기다리지 않는다
  m.setRotation(true, false);
  rot.setAlarmPending(true);
  EXPECT_FALSE(rot.held());
  rot.setAlarmPending(false);
  EXPECT_FALSE(rot.inputHeld());
}

// 창 단축키로 잡힌 키(수식키 없는 방향키 · Return 등)도 입력이다 — Qt 는 그 키에 KeyPress 를 보내지 않는다
TEST_F(LiveTest, RotationCountsWindowShortcutsAsInput) {
  layout::LayoutModel m;
  m.addTab(QStringLiteral("A"));
  m.addTab(QStringLiteral("B"));
  m.setRotation(true, true);
  QWidget w;
  actions::ActionRegistry reg;
  actions::registerDefaults(reg);
  for (const actions::ActionDef& d : reg.all()) w.addAction(reg.action(d.id));
  reg.setActiveScopes({actions::Scope::Grid, actions::Scope::Live});
  w.show();
  w.activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(&w));
  for (const auto& [id, key] : {std::pair{"tile.select.left", Qt::Key_Left}, {"tile.maximize", Qt::Key_Return}, {"live.snapshot", Qt::Key_S}, {"tab.rename", Qt::Key_F2}}) {
    TabRotation rot(&m);
    QSignalSpy fired(reg.action(QLatin1StringView(id)), &QAction::triggered);
    ASSERT_FALSE(rot.inputHeld());
    QTest::keyClick(&w, key);
    EXPECT_EQ(fired.count(), 1) << id;  // 정말 창 단축키를 거쳤다
    EXPECT_TRUE(rot.inputHeld()) << id;
  }
  // 동작을 프로그램이 부른 것은 입력이 아니다
  TabRotation rot(&m);
  reg.action(QStringLiteral("tile.select.left"))->trigger();
  EXPECT_FALSE(rot.inputHeld());
  // 순환을 켜는 단축키(Ctrl+R)는 켠 뒤 바로 센다
  m.setRotation(false, true);
  QObject::connect(reg.action(QStringLiteral("tab.rotation.toggle")), &QAction::triggered, &w, [&] { m.setRotation(true, true); });
  QTest::keyClick(&w, Qt::Key_R, Qt::ControlModifier);
  EXPECT_TRUE(rot.enabled());
  EXPECT_FALSE(rot.inputHeld());
}

// 같은 상태의 반복 입력(휠 · 키 자동 반복)은 다시 알리지 않고, 같은 글이면 라이브 화면의 스타일을 다시 입히지 않는다
TEST_F(LiveTest, RepeatedInputDoesNotRestyle) {
  layout::LayoutModel m;
  m.addTab(QStringLiteral("A"));
  m.addTab(QStringLiteral("B"));
  m.setRotation(true, true);
  TabRotation rot(&m);
  QSignalSpy status(&rot, &TabRotation::statusChanged);
  for (int i = 0; i < 100; ++i) rot.noteInput();
  EXPECT_EQ(status.count(), 1);  // 멈춤으로 바뀐 한 번
  rot.tick();
  EXPECT_EQ(status.count(), 2);  // 29초
  rot.tick();
  EXPECT_EQ(status.count(), 3);

  struct StyleCounter : QObject {
    int n = 0;
    bool eventFilter(QObject*, QEvent* e) override {
      if (e->type() == QEvent::StyleChange) ++n;
      return false;
    }
  } counter;
  LivePage page(&m, [&m](const QString& tab) { return new gridview::GridView(&m, tab, nullptr); }, [](const QString&) { return false; });
  page.refreshTabs();
  page.showActiveTab();
  page.setStatusText(QStringLiteral("순환 멈춤"), false);
  page.installEventFilter(&counter);
  for (int i = 0; i < 20; ++i) page.setStatusText(QStringLiteral("순환 멈춤"), false);
  EXPECT_EQ(counter.n, 0);
  page.setStatusText(QStringLiteral("순환 멈춤"), true);  // 같은 글이라도 경고 색이 바뀌면 입힌다
  EXPECT_GT(counter.n, 0);
  EXPECT_EQ(page.statusText(), QStringLiteral("순환 멈춤"));
  page.setStatusText(QStringLiteral("다음 탭까지 3초"), true);
  EXPECT_EQ(page.statusText(), QStringLiteral("다음 탭까지 3초"));
}

// S2-06 "입력 30초 동안 멈춤" — 마지막 입력부터 30초 동안 세지 않고, 순환을 켜는 입력은 세지 않는다
TEST_F(LiveTest, RotationPausesThirtySecondsAfterInput) {
  layout::LayoutModel m;
  const QString a = m.addTab(QStringLiteral("A")), b = m.addTab(QStringLiteral("B"));
  m.setTabDwell(a, 15);
  m.setTabDwell(b, 15);
  m.setActiveTab(a);
  TabRotation rot(&m);
  rot.noteInput();          // 순환을 켜는 클릭
  m.setRotation(true, true);
  EXPECT_FALSE(rot.inputHeld());
  for (int i = 0; i < 5; ++i) rot.tick();
  EXPECT_EQ(rot.remainingSeconds(), 10);

  rot.noteInput();
  EXPECT_TRUE(rot.inputHeld());
  EXPECT_FALSE(rot.held());  // 심각 알람 멈춤과 따로
  EXPECT_EQ(rot.statusText(), QStringLiteral("순환 멈춤 · 입력 없으면 30초 뒤 재개"));
  for (int i = 0; i < 20; ++i) rot.tick();
  EXPECT_EQ(rot.statusText(), QStringLiteral("순환 멈춤 · 입력 없으면 10초 뒤 재개"));
  rot.noteInput();  // 다시 입력하면 처음부터 30초
  for (int i = 0; i < 30; ++i) {
    EXPECT_TRUE(rot.inputHeld()) << i;
    rot.tick();
  }
  EXPECT_FALSE(rot.inputHeld());
  EXPECT_EQ(rot.remainingSeconds(), 10);  // 멈춘 동안 줄지 않았다
  EXPECT_EQ(qs(m.layout().active_tab), a);
  for (int i = 0; i < 10; ++i) rot.tick();
  EXPECT_EQ(qs(m.layout().active_tab), b);

  // 재개 조건 = 미처리 심각 알람 0 그리고 입력 없음 30초
  rot.noteInput();
  rot.setAlarmPending(true);
  for (int i = 0; i < 40; ++i) rot.tick();
  EXPECT_TRUE(rot.held());
  rot.setAlarmPending(false);
  EXPECT_TRUE(rot.inputHeld());  // 닫힌 때부터 30초
  for (int i = 0; i < 30; ++i) rot.tick();
  EXPECT_FALSE(rot.inputHeld());
  for (int i = 0; i < 15; ++i) rot.tick();
  EXPECT_EQ(qs(m.layout().active_tab), a);

  // 그리드 편집에서 "입력 30초 동안 멈춤" 을 끄면 멈추지 않는다
  layout::Layout l = m.layout();
  l.extra["live"]["pause_on_input"] = false;
  m.replace(l);
  rot.noteInput();
  EXPECT_FALSE(rot.inputHeld());
  for (int i = 0; i < 15; ++i) rot.tick();
  EXPECT_EQ(qs(m.layout().active_tab), b);
}

TEST_F(LiveTest, RotationCountsKeyMouseAndWheelAsInput) {
  layout::LayoutModel m;
  m.addTab(QStringLiteral("A"));
  m.addTab(QStringLiteral("B"));
  m.setRotation(true, true);
  QWidget w;
  w.resize(50, 50);
  w.show();
  const auto heldAfter = [&](const std::function<void()>& act) {
    TabRotation rot(&m);
    EXPECT_FALSE(rot.inputHeld());
    act();
    return rot.inputHeld();
  };
  EXPECT_TRUE(heldAfter([&] { QTest::keyClick(&w, Qt::Key_Down); }));
  EXPECT_TRUE(heldAfter([&] { QTest::mouseClick(&w, Qt::LeftButton); }));
  EXPECT_TRUE(heldAfter([&] {
    QWheelEvent e(QPointF(5, 5), w.mapToGlobal(QPointF(5, 5)), {}, QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(&w, &e);
  }));
  EXPECT_FALSE(heldAfter([&] { m.setTabInRotation(qs(m.layout().tabs[1].id), false); }));  // 프로그램이 바꾼 것은 입력이 아니다
}

// SB8 — 다음 탭 2초 전 미리 연결. 멈추면 버리고, 다시 셀 때 2초를 남긴다
TEST_F(LiveTest, RotationPrefetchesNextTabTwoSecondsBefore) {
  layout::LayoutModel m;
  const QString a = m.addTab(QStringLiteral("A")), b = m.addTab(QStringLiteral("B")), c = m.addTab(QStringLiteral("C"));
  for (const QString& t : {a, b, c}) m.setTabDwell(t, 15);
  m.setTabInRotation(b, false);
  m.setActiveTab(a);
  TabRotation rot(&m);
  QSignalSpy want(&rot, &TabRotation::prefetchRequested), end(&rot, &TabRotation::prefetchEnded);
  m.setRotation(true, true);
  for (int i = 0; i < 12; ++i) rot.tick();
  EXPECT_EQ(rot.remainingSeconds(), 3);
  EXPECT_EQ(want.count(), 0);
  rot.tick();
  ASSERT_EQ(want.count(), 1);  // 2초 전, 순환에서 뺀 B 는 건너뛴다
  EXPECT_EQ(want[0][0].toString(), c);
  rot.tick();
  EXPECT_EQ(want.count(), 1);
  EXPECT_EQ(end.count(), 0);
  rot.tick();
  EXPECT_EQ(qs(m.layout().active_tab), c);
  EXPECT_EQ(end.count(), 0);  // 새 그리드가 이어받을 때까지 둔다
  rot.tick();
  EXPECT_EQ(end.count(), 1);

  // 미리 연결한 뒤 입력 → 버린다. 재개하면 2초 전에 다시
  for (int i = 0; i < 12; ++i) rot.tick();
  ASSERT_EQ(want.count(), 2);
  EXPECT_EQ(want[1][0].toString(), a);
  rot.noteInput();
  EXPECT_EQ(end.count(), 2);
  for (int i = 0; i < 30; ++i) rot.tick();
  EXPECT_EQ(want.count(), 2);
  rot.tick();
  ASSERT_EQ(want.count(), 3);
  EXPECT_EQ(rot.remainingSeconds(), 2);
  EXPECT_EQ(qs(m.layout().active_tab), c);

  // 심각 알람 · 순환 끔 · 다음 탭이 빠짐 → 버린다
  rot.setAlarmPending(true);
  EXPECT_EQ(end.count(), 3);
  rot.setAlarmPending(false);
  for (int i = 0; i < 30; ++i) rot.tick();  // 닫힌 뒤 30초
  EXPECT_EQ(want.count(), 3);
  rot.tick();
  ASSERT_EQ(want.count(), 4);
  m.setTabInRotation(a, false);
  EXPECT_EQ(end.count(), 4);
  m.setTabInRotation(a, true);
  rot.tick();
  ASSERT_EQ(want.count(), 5);
  m.setRotation(false, true);
  EXPECT_EQ(end.count(), 5);

  // 사람이 다른 탭으로 옮기면 버린다
  m.setRotation(true, true);
  for (int i = 0; i < 13; ++i) rot.tick();
  ASSERT_EQ(want.count(), 6);
  m.setActiveTab(b);
  EXPECT_EQ(end.count(), 6);
  EXPECT_EQ(rot.remainingSeconds(), 15);
}

// ---------------------------------------------------------------- 탭 바

TEST_F(LiveTest, RestoredTabKeepsIdContentAndPlace) {
  layout::LayoutModel m;
  const QString a = m.addTab(QStringLiteral("A")), b = addTab(m, QStringLiteral("B"), 2, camList(3));
  m.addTab(QStringLiteral("C"));
  const layout::Tab saved = *m.tab(b);
  m.removeTab(b);
  const layout::Layout back = withTabRestored(m.layout(), saved, 1, true);
  ASSERT_EQ(back.tabs.size(), 3u);
  EXPECT_EQ(qs(back.tabs[1].id), b);
  EXPECT_EQ(back.tabs[1].grid, saved.grid);
  EXPECT_EQ(qs(back.active_tab), b);
  // 이미 있으면 그대로
  EXPECT_EQ(withTabRestored(back, saved, 0, false).tabs.size(), 3u);
  EXPECT_EQ(qs(withTabRestored(m.layout(), saved, 99, false).tabs.back().id), b);
  EXPECT_EQ(qs(withTabRestored(m.layout(), saved, 99, false).active_tab), a);
  EXPECT_EQ(tabMeta(saved), QStringLiteral("2×2 · 순환 15초"));
}

TEST_F(LiveTest, LivePageTabBarClosesMovesAndReportsClosedTabs) {
  layout::LayoutModel m;
  const QString a = m.addTab(QStringLiteral("A")), b = addTab(m, QStringLiteral("B"), 2, camList(2));
  m.setActiveTab(b);
  LivePage page(&m, [&m](const QString& tab) { return new gridview::GridView(&m, tab, nullptr); },
                [](const QString&) { return false; });
  QObject::connect(&m, &layout::LayoutModel::tabsChanged, &page, [&page] {
    page.refreshTabs();
    page.showActiveTab();
  });
  page.refreshTabs();
  page.showActiveTab();
  ASSERT_EQ(page.tabBar()->count(), 2);
  EXPECT_EQ(page.tabBar()->parentWidget(), &page);
  // 닫기 단추는 활성 탭에만(x 아이콘)
  ASSERT_NE(page.findChild<QToolButton*>(QStringLiteral("S1-09-close-") + b), nullptr);
  EXPECT_FALSE(page.findChild<QToolButton*>(QStringLiteral("S1-09-close-") + b)->isHidden());
  EXPECT_TRUE(page.findChild<QToolButton*>(QStringLiteral("S1-09-close-") + a)->isHidden());
  EXPECT_TRUE(page.tabBar()->isMovable());
  EXPECT_TRUE(page.tabBar()->tabToolTip(1).contains(QStringLiteral("2×2")));
  ASSERT_NE(page.activeGrid(), nullptr);

  QSignalSpy closed(&page, &LivePage::tabClosed);
  emit page.tabBar()->tabCloseRequested(1);
  ASSERT_EQ(closed.size(), 1);
  EXPECT_EQ(qs(closed[0][0].value<layout::Tab>().id), b);
  EXPECT_EQ(closed[0][1].toInt(), 1);
  EXPECT_TRUE(closed[0][2].toBool());
  EXPECT_EQ(m.layout().tabs.size(), 1u);
  // 마지막 탭은 닫지 않는다
  emit page.tabBar()->tabCloseRequested(0);
  EXPECT_EQ(m.layout().tabs.size(), 1u);

  // 새 탭 단추 = 새 탭을 만들고 활성으로
  page.findChild<QToolButton*>(QStringLiteral("S1-09-new"))->click();
  ASSERT_EQ(m.layout().tabs.size(), 2u);
  EXPECT_EQ(m.layout().active_tab, m.layout().tabs[1].id);
  EXPECT_EQ(qs(m.layout().tabs[1].name), QStringLiteral("새 탭"));
  EXPECT_EQ(LivePage::newTabName(m.layout()), QStringLiteral("새 탭 2"));

  // 통째로 바뀐 판(서버 · 되돌리기)은 닫힘으로 세지 않는다
  closed.clear();
  layout::Layout l = m.layout();
  l.tabs.pop_back();
  m.replace(l);
  EXPECT_EQ(closed.size(), 0);
  EXPECT_EQ(qs(m.layout().tabs[0].id), a);

  page.setStatusText(QStringLiteral("다음 탭까지 3초"));
  EXPECT_EQ(page.findChild<QLabel*>(QStringLiteral("S1-09-status"))->text(), QStringLiteral("다음 탭까지 3초"));
}

TEST_F(LiveTest, TabMenuOffersDetachRenameEditRotationClose) {
  layout::LayoutModel m;
  const QString a = m.addTab(QStringLiteral("A")), b = m.addTab(QStringLiteral("B"));
  LivePage page(&m, [&m](const QString& tab) { return new gridview::GridView(&m, tab, nullptr); },
                [](const QString&) { return false; });
  QSignalSpy detach(&page, &LivePage::detachRequested), edit(&page, &LivePage::gridEditRequested),
      rename(&page, &LivePage::renameRequested);
  QMenu* menu = page.tabMenu(b);
  ASSERT_NE(menu, nullptr);
  EXPECT_EQ(menu->objectName(), QStringLiteral("S1-09-menu"));
  const auto act = [menu](const char* id) { return menu->findChild<QAction*>(QLatin1StringView(id)); };
  act("S1-09-menu-detach")->trigger();
  ASSERT_EQ(detach.size(), 1);
  EXPECT_EQ(detach[0][0].toString(), b);
  EXPECT_EQ(detach[0][1].toInt(), 1);
  act("S1-09-menu-edit")->trigger();
  EXPECT_EQ(edit.size(), 1);
  act("S1-09-menu-rename")->trigger();
  EXPECT_EQ(rename.size(), 1);
  EXPECT_EQ(act("S1-09-menu-rotation")->text(), QStringLiteral("순환에서 빼기"));
  act("S1-09-menu-rotation")->trigger();
  EXPECT_FALSE(m.tab(b)->in_rotation);
  EXPECT_EQ(page.tabMenu(b)->findChild<QAction*>(QStringLiteral("S1-09-menu-rotation"))->text(), QStringLiteral("순환에 넣기"));
  page.tabMenu(b)->findChild<QAction*>(QStringLiteral("S1-09-menu-close"))->trigger();
  EXPECT_EQ(m.tab(b), nullptr);
  EXPECT_FALSE(page.tabMenu(a)->findChild<QAction*>(QStringLiteral("S1-09-menu-close"))->isEnabled());
  EXPECT_EQ(page.tabMenu(QStringLiteral("없음")), nullptr);
}

// ---------------------------------------------------------------- 도구줄

TEST_F(LiveTest, ToolbarPresetButtonsApplyAndShowCurrentShape) {
  layout::LayoutModel m;
  const QString tab = addTab(m, QStringLiteral("정문"), 3, camList(9));
  m.setActiveTab(tab);
  LiveToolbar bar(&m);
  EXPECT_TRUE(bar.presetButton(QStringLiteral("3x3"))->isChecked());
  EXPECT_FALSE(bar.presetButton(QStringLiteral("1"))->isChecked());
  QSignalSpy applied(&bar, &LiveToolbar::presetApplied);
  bar.presetButton(QStringLiteral("2x2"))->click();
  ASSERT_EQ(applied.size(), 1);
  EXPECT_EQ(applied[0][1].toStringList(), camList(9).mid(4));
  EXPECT_TRUE(bar.presetButton(QStringLiteral("2x2"))->isChecked());
  EXPECT_FALSE(bar.presetButton(QStringLiteral("3x3"))->isChecked());
  // 지금 모양을 다시 눌러도 꺼지지 않는다
  bar.presetButton(QStringLiteral("2x2"))->click();
  EXPECT_TRUE(bar.presetButton(QStringLiteral("2x2"))->isChecked());

  QSignalSpy edit(&bar, &LiveToolbar::editRequested), rot(&bar, &LiveToolbar::rotationToggleRequested),
      detach(&bar, &LiveToolbar::detachRequested), palette(&bar, &LiveToolbar::paletteRequested);
  bar.findChild<QPushButton*>(QStringLiteral("S1-04"))->click();
  bar.findChild<QPushButton*>(QStringLiteral("S1-05"))->click();
  bar.findChild<QToolButton*>(QStringLiteral("S1-06"))->click();
  bar.findChild<QPushButton*>(QStringLiteral("S1-07"))->click();
  EXPECT_EQ(edit.size(), 1);
  EXPECT_EQ(rot.size(), 1);
  EXPECT_EQ(detach.size(), 1);
  EXPECT_EQ(palette.size(), 1);
  auto* rotation = bar.findChild<QPushButton*>(QStringLiteral("S1-05"));
  EXPECT_FALSE(rotation->isChecked());  // 순환은 레이아웃 값을 따른다
  m.setRotation(true, true);
  EXPECT_TRUE(rotation->isChecked());
  EXPECT_EQ(rotation->text(), QStringLiteral("순환 중"));
  ui::ThemeManager::instance().setTheme(ui::Theme::Light);
  EXPECT_FALSE(bar.grab().isNull());
}

// ---------------------------------------------------------------- 이벤트 패널

TEST_F(LiveTest, EventJsonFromRestAndSse) {
  const auto ev = liveEventFromJson({{"id", "e1"}, {"camera_id", "cam1"}, {"type", "motion"}, {"severity", 3},
                                     {"start_us", 1000}, {"acked_us", 0}, {"data", {{"alarm_id", "al9"}}}});
  ASSERT_TRUE(ev);
  EXPECT_EQ(ev->camera, QStringLiteral("cam1"));
  EXPECT_EQ(ev->alarm, QStringLiteral("al9"));
  EXPECT_EQ(ev->severity, 3);
  EXPECT_FALSE(ev->acked);
  EXPECT_TRUE(liveEventFromJson({{"id", "e2"}, {"camera_id", "c"}, {"acked_us", 5}})->acked);
  EXPECT_FALSE(liveEventFromJson({{"camera_id", "c"}}));
  EXPECT_FALSE(liveEventFromJson(json::array()));
  EXPECT_EQ(eventTypeName(QStringLiteral("motion")), QStringLiteral("모션 감지"));
  EXPECT_EQ(eventTypeName(QStringLiteral("custom_x")), QStringLiteral("custom_x"));
}

TEST_F(LiveTest, EventPanelLoadsAcksAndHandsAlarmsOver) {
  FakeHttpServer server;
  ASSERT_TRUE(server.listen());
  server.route("GET", "/api/v1/events", [](const auto&) {
    return Response::json(200, {{"events",
                                 {{{"id", "e2"}, {"camera_id", "cam2"}, {"type", "motion"}, {"severity", 2}, {"start_us", 2'000'000}},
                                  {{"id", "e1"}, {"camera_id", "cam1"}, {"type", "intrusion"}, {"severity", 3},
                                   {"start_us", 1'000'000}, {"data", {{"alarm_id", "al1"}}}}}},
                                {"next_cursor", ""}});
  });
  server.route("POST", "/api/v1/events/e2/ack", [](const auto&) { return Response::json(200, {{"ok", true}}); });
  net::RestClient rest;
  rest.setBaseUrl(server.url());
  EventPanel panel(&rest);
  panel.setCameraNames([](const QString& c) { return QStringLiteral("이름-") + c; });
  QSignalSpy critical(&panel, &EventPanel::criticalPendingChanged);
  panel.reload();
  ASSERT_TRUE(test::waitFor([&] { return panel.events().size() == 2; }));
  EXPECT_EQ(panel.state()->state(), SState::Ready);
  EXPECT_EQ(panel.unackedCount(), 2);
  EXPECT_EQ(panel.findChild<QLabel*>(QStringLiteral("S1-14-unacked"))->text(), QStringLiteral("미확인 2"));
  EXPECT_TRUE(panel.criticalPending());
  ASSERT_EQ(critical.size(), 1);
  // 새 것이 위
  EXPECT_EQ(panel.findChild<QWidget*>(QStringLiteral("S1-14-row-0"))->property("eventId").toString(), QStringLiteral("e2"));

  // 정보 이벤트 [확인] → POST ack → 확인됨
  panel.findChild<QPushButton*>(QStringLiteral("S1-14-ack-0"))->click();
  ASSERT_TRUE(test::waitFor([&] { return panel.unackedCount() == 1; }));
  EXPECT_EQ(server.requests("POST", "/api/v1/events/e2/ack").size(), 1);
  EXPECT_EQ(panel.findChild<QPushButton*>(QStringLiteral("S1-14-ack-0")), nullptr);

  // 알람 연결 이벤트는 서버에 바로 확인하지 않고 조치 메모로 넘긴다
  QSignalSpy alarm(&panel, &EventPanel::alarmResolveRequested);
  panel.findChild<QPushButton*>(QStringLiteral("S1-14-ack-1"))->click();
  ASSERT_EQ(alarm.size(), 1);
  EXPECT_EQ(alarm[0][0].value<LiveEvent>().alarm, QStringLiteral("al1"));
  EXPECT_EQ(server.requests("POST", "/api/v1/events/e1/ack").size(), 0);

  // 행을 누르면 그 시점 재생
  QSignalSpy play(&panel, &EventPanel::playRequested);
  QWidget* row = panel.findChild<QWidget*>(QStringLiteral("S1-14-row-1"));
  panel.resize(320, 400);
  panel.show();
  QTest::mouseClick(row, Qt::LeftButton, {}, QPoint(20, 10));
  ASSERT_EQ(play.size(), 1);
  EXPECT_EQ(play[0][0].toString(), QStringLiteral("cam1"));
  EXPECT_EQ(play[0][1].toLongLong(), 1'000'000);

  // SSE 로 온 것은 맨 위에
  panel.addEvent({QStringLiteral("e3"), QStringLiteral("cam3"), QStringLiteral("motion"), {}, 1, 3'000'000, false});
  EXPECT_EQ(panel.events().first().id, QStringLiteral("e3"));
  EXPECT_EQ(panel.unackedCount(), 2);

  // 수신이 끊기면 머리에 "수신 중단 n초"
  auto* stall = panel.findChild<QLabel*>(QStringLiteral("S1-14-stall"));
  EXPECT_TRUE(stall->isHidden());
  panel.setReceiving(false);
  EXPECT_FALSE(stall->isHidden());
  EXPECT_TRUE(stall->text().startsWith(QStringLiteral("수신 중단 ")));
  panel.setReceiving(true);
  EXPECT_TRUE(stall->isHidden());
}

TEST_F(LiveTest, EventPanelShowsServerPendingAndEmpty) {
  FakeHttpServer server;
  ASSERT_TRUE(server.listen());
  net::RestClient rest;
  rest.setBaseUrl(server.url());
  EventPanel panel(&rest);
  panel.reload();  // 라우트가 없다 = 404 = 서버 준비 중
  ASSERT_TRUE(test::waitFor([&] { return panel.state()->state() == SState::ServerPending; }));
  server.route("GET", "/api/v1/events", [](const auto&) { return Response::json(200, {{"events", json::array()}}); });
  panel.reload();
  ASSERT_TRUE(test::waitFor([&] { return panel.state()->state() == SState::Empty; }));
  server.route("POST", "/api/v1/events/x/ack", [](const auto&) { return Response::error(403, "forbidden", "권한 없음"); });
  panel.addEvent({QStringLiteral("x"), QStringLiteral("cam1"), QStringLiteral("motion"), {}, 1, 10, false});
  EXPECT_EQ(panel.state()->state(), SState::Ready);
  QSignalSpy notice(&panel, &EventPanel::notice);
  panel.acknowledge(QStringLiteral("x"));
  ASSERT_TRUE(test::waitFor([&] { return notice.size() == 1; }));
  EXPECT_EQ(notice[0][0].toString(), QStringLiteral("권한: EVENT 필요"));
  EXPECT_EQ(panel.unackedCount(), 1);
}

// ---------------------------------------------------------------- PTZ

TEST_F(LiveTest, PtzPanelIsEmptyWithoutCameraAndPendingWithoutServer) {
  FakeHttpServer server;
  ASSERT_TRUE(server.listen());
  net::RestClient rest;
  rest.setBaseUrl(server.url());
  PtzPanel ptz(&rest);
  EXPECT_EQ(ptz.state()->state(), SState::Empty);
  ptz.setCamera(QStringLiteral("cam1"), QStringLiteral("정문 PTZ-01"));
  ASSERT_TRUE(test::waitFor([&] { return ptz.state()->state() == SState::ServerPending; }));
  EXPECT_EQ(ptz.findChild<QLabel*>(QStringLiteral("S1-15-camera"))->text(), QStringLiteral("정문 PTZ-01"));

  server.route("GET", "/api/v1/cameras/cam2/ptz", [](const auto&) {
    return Response::json(200, {{"presets", {{{"token", "1"}, {"name", "정문 전경"}}, {{"token", "2"}, {"name", "차단기"}}}}});
  });
  server.route("POST", "/api/v1/cameras/cam2/ptz", [](const auto&) { return Response::json(200, {{"ok", true}}); });
  ptz.setCamera(QStringLiteral("cam2"), QStringLiteral("PTZ 2"));
  ASSERT_TRUE(test::waitFor([&] { return ptz.state()->state() == SState::Ready; }));
  EXPECT_EQ(ptz.findChild<QComboBox*>(QStringLiteral("S1-15-preset"))->count(), 2);
  ptz.findChild<QToolButton*>(QStringLiteral("S1-15-left"))->click();  // 누름 = move, 놓음 = stop(U-046 카드 4a)
  ASSERT_TRUE(test::waitFor([&] { return server.requests("POST", "/api/v1/cameras/cam2/ptz").size() == 2; }));
  const json body = server.requests("POST", "/api/v1/cameras/cam2/ptz")[0].json();
  EXPECT_EQ(body["action"], "move");
  EXPECT_EQ(body["pan"], -1.0);
  EXPECT_EQ(server.requests("POST", "/api/v1/cameras/cam2/ptz")[1].json()["action"], "stop");
  ptz.setCamera({}, {});
  EXPECT_EQ(ptz.state()->state(), SState::Empty);
}

// U-046 카드 4a: 서버 move · zoom 은 1초 연속 이동이라 누르고 있는 동안 다시 보내고 놓으면 stop. 제한 위반(403 + reason)은
// 「권한: PTZ 필요」 가 아니라 서버 사유 글로 — 권한이 있는데 권한이 없다고 오해하지 않게
TEST_F(LiveTest, PtzHoldMovesUntilReleaseAndShowsLimitReason) {
  FakeHttpServer server;
  ASSERT_TRUE(server.listen());
  net::RestClient rest;
  rest.setBaseUrl(server.url());
  server.route("GET", "/api/v1/cameras/cam2/ptz", [](const auto&) {
    return Response::json(200, {{"presets", {{{"token", "1"}, {"name", "정문 전경"}}}}});
  });
  server.route("POST", "/api/v1/cameras/cam2/ptz", [](const FakeHttpServer::Request& r) {
    if (r.json().value("action", "") == "preset")
      return Response::json(403, {{"error", {{"code", "forbidden"}, {"message", "허용하지 않은 프리셋이다"}, {"details", {{"reason", "preset_not_allowed"}}}}}});
    return Response::json(200, {{"ok", true}});
  });
  PtzPanel ptz(&rest);
  QSignalSpy notices(&ptz, &PtzPanel::notice);
  ptz.setCamera(QStringLiteral("cam2"), QStringLiteral("PTZ 2"));
  ASSERT_TRUE(test::waitFor([&] { return ptz.state()->state() == SState::Ready; }));
  const auto actions = [&] {
    QStringList out;
    for (const auto& r : server.requests("POST", "/api/v1/cameras/cam2/ptz")) out << QString::fromStdString(r.json().value("action", ""));
    return out;
  };
  auto* left = ptz.findChild<QToolButton*>(QStringLiteral("S1-15-left"));
  QTest::mousePress(left, Qt::LeftButton);
  ASSERT_TRUE(test::waitFor([&] { return actions().count(QStringLiteral("move")) >= 2; }, 5000)) << actions().join(QStringLiteral(",")).toStdString();
  EXPECT_FALSE(actions().contains(QStringLiteral("stop")));
  QTest::mouseRelease(left, Qt::LeftButton);
  ASSERT_TRUE(test::waitFor([&] { return !actions().isEmpty() && actions().last() == QStringLiteral("stop"); }));
  const qsizetype after = actions().size();
  QTest::qWait(1200);
  EXPECT_EQ(actions().size(), after);  // 놓은 뒤에는 다시 보내지 않는다
  auto* zoom = ptz.findChild<QPushButton*>(QStringLiteral("S1-15-zoom-in"));
  QTest::mousePress(zoom, Qt::LeftButton);
  ASSERT_TRUE(test::waitFor([&] { return actions().last() == QStringLiteral("zoom"); }));
  QTest::mouseRelease(zoom, Qt::LeftButton);
  ASSERT_TRUE(test::waitFor([&] { return actions().last() == QStringLiteral("stop"); }));
  // 허용하지 않은 프리셋 — 서버 사유 글
  auto* presets = ptz.findChild<QComboBox*>(QStringLiteral("S1-15-preset"));
  emit presets->activated(0);
  ASSERT_TRUE(test::waitFor([&] { return notices.size() == 1; }));
  EXPECT_EQ(notices[0][0].toString(), QStringLiteral("PTZ — 허용하지 않은 프리셋이다"));
}

// 실카메라 real-66: [홈] 을 카메라가 ter:NoHomePosition 으로 거절하면 서버가 502 camera_failed · details.reason no_home_position(t17r f68f) —
// 「PTZ 조작 실패 — …」 가 아니라 무엇이 없고 어떻게 하면 되는지 알린다(총괄 00:20)
// 설정 키(ptz_limits.home_preset)를 보이지 않고, 화면 길도 적지 않는다 — 「PTZ · 마스킹」 의 「홈 복귀」 칸은 시간만 고르고 홈 프리셋은 보여 주기만 해 클라에 정하는 곳이 없다(t183 재확인 MAJOR)
TEST_F(LiveTest, PtzHomeWithoutHomePositionExplains) {
  FakeHttpServer server;
  ASSERT_TRUE(server.listen());
  net::RestClient rest;
  rest.setBaseUrl(server.url());
  server.route("GET", "/api/v1/cameras/cam2/ptz", [](const auto&) { return Response::json(200, {{"presets", json::array()}}); });
  server.route("POST", "/api/v1/cameras/cam2/ptz", [](const FakeHttpServer::Request& r) {
    if (r.json().value("action", "") == "home")
      return Response::json(502, {{"error", {{"code", "camera_failed"}, {"message", "카메라가 거절했다"}, {"details", {{"reason", "no_home_position"}}}}}});
    return Response::json(200, {{"ok", true}});
  });
  PtzPanel ptz(&rest);
  QSignalSpy notices(&ptz, &PtzPanel::notice);
  ptz.setCamera(QStringLiteral("cam2"), QStringLiteral("PTZ 2"));
  ASSERT_TRUE(test::waitFor([&] { return ptz.state()->state() == SState::Ready; }));
  auto* home = ptz.findChild<QToolButton*>(QStringLiteral("S1-15-home"));
  ASSERT_NE(home, nullptr);
  QTest::mouseClick(home, Qt::LeftButton);
  ASSERT_TRUE(test::waitFor([&] { return notices.size() == 1; }));
  EXPECT_EQ(notices[0][0].toString(),
            QStringLiteral("이 카메라에 홈 위치가 없습니다 — 관리자가 홈 복귀 프리셋을 정하면 그 프리셋으로 갑니다"));
}

// U-046 카드 4b: GET /ptz 의 limits(ptz_limits — PRD R15)를 보여 준다. 범위 · 프리셋 이동 금지(presets 빈 배열) ·
// 홈(home_preset 이 없고 범위나 허용 프리셋을 좁혔으면 서버가 home_not_allowed — 단추를 끈다). 409 conflict{controller} 는 잠김.
TEST_F(LiveTest, PtzShowsLimitsAndLocksOnConflict) {
  FakeHttpServer server;
  ASSERT_TRUE(server.listen());
  net::RestClient rest;
  rest.setBaseUrl(server.url());
  server.route("GET", "/api/v1/cameras/cam2/ptz", [](const auto&) {
    return Response::json(200, {{"presets", json::array()}, {"limits", {{"pan", {-90, 90}}, {"tilt", {-30, 10}}, {"presets", json::array()}}}});
  });
  server.route("GET", "/api/v1/cameras/cam3/ptz", [](const auto&) {
    return Response::json(200, {{"presets", {{{"token", "1"}, {"name", "정문 전경"}}}},
                                {"limits", {{"presets", {"1"}}, {"home_preset", "1"}}}});
  });
  server.route("GET", "/api/v1/cameras/cam4/ptz", [](const auto&) {
    return Response::json(200, {{"presets", {{{"token", "1"}, {"name", "정문 전경"}}}}, {"limits", nullptr}});
  });
  server.route("POST", "/api/v1/cameras/cam4/ptz", [](const auto&) {
    return Response::json(409, {{"error", {{"code", "conflict"}, {"message", "다른 사용자가 PTZ 를 제어 중이다"},
                                           {"details", {{"controller", {{"user", "kim"}, {"priority", 9}}}}}}}});
  });
  // 서버가 주는 정규형(normalizePtzLimits — 늘 pan · tilt · presets 를 채움): 기본 범위 · presets null = 좁히지 않음(t183 MAJOR)
  server.route("GET", "/api/v1/cameras/cam5/ptz", [](const auto&) {
    return Response::json(200, {{"presets", {{{"token", "1"}, {"name", "정문 전경"}}}},
                                {"limits", {{"pan", {-180, 180}}, {"tilt", {-90, 90}}, {"home_return_s", 0}, {"presets", nullptr}}}});
  });
  server.route("GET", "/api/v1/cameras/cam6/ptz", [](const auto&) {
    return Response::json(200, {{"presets", {{{"token", "1"}, {"name", "정문 전경"}}}},
                                {"limits", {{"pan", {-180, 180}}, {"tilt", {-90, 90}}, {"home_return_s", 0}, {"presets", {"1"}}}}});
  });
  PtzPanel ptz(&rest);
  QSignalSpy notices(&ptz, &PtzPanel::notice);
  auto* limits = ptz.findChild<QLabel*>(QStringLiteral("S1-15-limits"));
  auto* home = ptz.findChild<QToolButton*>(QStringLiteral("S1-15-home"));
  auto* presets = ptz.findChild<QComboBox*>(QStringLiteral("S1-15-preset"));
  ASSERT_TRUE(limits && home && presets);

  ptz.setCamera(QStringLiteral("cam2"), QStringLiteral("PTZ 2"));
  ASSERT_TRUE(test::waitFor([&] { return ptz.state()->state() == SState::Ready; }));
  EXPECT_FALSE(limits->isHidden());
  EXPECT_EQ(limits->text(), QStringLiteral("제한: 팬 -90~90° · 틸트 -30~10° · 프리셋 이동 금지 · 홈 막힘"));
  EXPECT_FALSE(home->isEnabled());
  EXPECT_FALSE(presets->isEnabled());

  ptz.setCamera(QStringLiteral("cam3"), QStringLiteral("PTZ 3"));
  ASSERT_TRUE(test::waitFor([&] { return ptz.state()->state() == SState::Ready && presets->count() == 1; }));
  EXPECT_EQ(limits->text(), QStringLiteral("제한: 허용 프리셋 1개 · 홈 = 정문 전경"));
  EXPECT_TRUE(home->isEnabled());

  // 정규형 기본 범위 · presets null — 제한 없음과 같다
  ptz.setCamera(QStringLiteral("cam5"), QStringLiteral("PTZ 5"));
  ASSERT_TRUE(test::waitFor([&] { return ptz.state()->state() == SState::Ready && limits->isHidden(); }));
  EXPECT_TRUE(home->isEnabled());
  // 기본 범위 + 허용 프리셋 좁힘 — 범위 글은 없고 프리셋 · 홈 막힘
  ptz.setCamera(QStringLiteral("cam6"), QStringLiteral("PTZ 6"));
  ASSERT_TRUE(test::waitFor([&] { return ptz.state()->state() == SState::Ready && !limits->isHidden(); }));
  EXPECT_EQ(limits->text(), QStringLiteral("제한: 허용 프리셋 1개 · 홈 막힘"));
  EXPECT_FALSE(home->isEnabled());

  ptz.setCamera(QStringLiteral("cam4"), QStringLiteral("PTZ 4"));
  ASSERT_TRUE(test::waitFor([&] { return ptz.state()->state() == SState::Ready && limits->isHidden(); }));
  EXPECT_TRUE(home->isEnabled());
  // 다른 사람이 쥐고 있다 — 제어 중 · 잠김, 조작 끔
  home->click();
  ASSERT_TRUE(test::waitFor([&] { return notices.size() == 1; }));
  EXPECT_EQ(notices[0][0].toString(), QStringLiteral("PTZ — 다른 사용자가 PTZ 를 제어 중이다"));
  EXPECT_EQ(ptz.findChild<QLabel*>(QStringLiteral("S1-15-controller"))->text(), QStringLiteral("제어 중: kim · 잠김"));
  EXPECT_FALSE(ptz.findChild<QWidget*>(QStringLiteral("S1-15-controls"))->isEnabled());
}

// U-046 ui PTZ 전환 중 보류(디자인 S1-17 「조작 보류」): 서버 전환 중에는 누르는 동안 다시 보내기를 멈추고 조작을 끄며
// 「전환 중 · 조작 보류」. 끝나면 새 노드에 PTZ 상태(제어자 · 제한)를 다시 묻고 조작을 켠다.
TEST_F(LiveTest, PtzHoldsDuringFailoverAndReprobesAfter) {
  FakeHttpServer server;
  ASSERT_TRUE(server.listen());
  net::RestClient rest;
  rest.setBaseUrl(server.url());
  server.route("GET", "/api/v1/cameras/cam2/ptz", [](const auto&) {
    return Response::json(200, {{"presets", {{{"token", "1"}, {"name", "정문 전경"}}}}});
  });
  server.route("POST", "/api/v1/cameras/cam2/ptz", [](const auto&) { return Response::json(200, {{"ok", true}}); });
  PtzPanel ptz(&rest);
  ptz.setCamera(QStringLiteral("cam2"), QStringLiteral("PTZ 2"));
  ASSERT_TRUE(test::waitFor([&] { return ptz.state()->state() == SState::Ready; }));
  auto* controls = ptz.findChild<QWidget*>(QStringLiteral("S1-15-controls"));
  auto* controller = ptz.findChild<QLabel*>(QStringLiteral("S1-15-controller"));
  const auto moves = [&] { return server.requests("POST", "/api/v1/cameras/cam2/ptz").size(); };
  auto* left = ptz.findChild<QToolButton*>(QStringLiteral("S1-15-left"));
  QTest::mousePress(left, Qt::LeftButton);
  ASSERT_TRUE(test::waitFor([&] { return moves() >= 1; }));
  ptz.setSwitching(true);
  EXPECT_FALSE(controls->isEnabled());
  EXPECT_EQ(controller->text(), QStringLiteral("전환 중 · 조작 보류"));
  const qsizetype held = moves();
  QTest::qWait(1500);
  EXPECT_EQ(moves(), held);  // 다시 보내지 않는다(끊긴 노드에 쌓지 않는다)
  QTest::mouseRelease(left, Qt::LeftButton);
  QTest::qWait(300);
  EXPECT_EQ(moves(), held);  // 놓아도 보내지 않는다(서버 이동은 1초 뒤 저절로 멈춘다)
  // 전환 중 다른 PTZ 칸을 골라 probe 가 성공해도 보류 글이 남는다(t183 c788 리뷰 MINOR 1)
  server.route("GET", "/api/v1/cameras/cam3/ptz", [](const auto&) { return Response::json(200, {{"presets", json::array()}}); });
  ptz.setCamera(QStringLiteral("cam3"), QStringLiteral("PTZ 3"));
  ASSERT_TRUE(test::waitFor([&] { return !server.requests("GET", "/api/v1/cameras/cam3/ptz").isEmpty() && ptz.state()->state() == SState::Ready; }));
  EXPECT_EQ(controller->text(), QStringLiteral("전환 중 · 조작 보류"));
  EXPECT_FALSE(controls->isEnabled());
  ptz.setCamera(QStringLiteral("cam2"), QStringLiteral("PTZ 2"));
  ASSERT_TRUE(test::waitFor([&] { return ptz.state()->state() == SState::Ready; }));
  const qsizetype probes = server.requests("GET", "/api/v1/cameras/cam2/ptz").size();
  ptz.setSwitching(false);
  ASSERT_TRUE(test::waitFor([&] { return server.requests("GET", "/api/v1/cameras/cam2/ptz").size() == probes + 1; }));
  ASSERT_TRUE(test::waitFor([&] { return ptz.state()->state() == SState::Ready && controls->isEnabled(); }));
  EXPECT_EQ(controller->text(), QStringLiteral("제어 중: 없음"));
}

// U-046 ui(디자인 T3 「정보 이벤트는 확인하면 해제, 알람 연결 이벤트는 조치 메모」): 그 카메라의 미확인 이벤트를 다 확인했을 때만
// cameraEventsAcked(카메라) — 정보 이벤트는 확인 기록(markAcked), 알람 연결 이벤트는 조치 메모를 기록한 뒤(markAcked)에만.
TEST_F(LiveTest, CameraEventsAckedOnlyWhenAllOfThatCameraAreAcked) {
  EventPanel panel(nullptr);
  QSignalSpy cleared(&panel, &EventPanel::cameraEventsAcked);
  panel.addEvent({QStringLiteral("a1"), QStringLiteral("cam1"), QStringLiteral("motion"), {}, 1, 10, false});
  panel.addEvent({QStringLiteral("a2"), QStringLiteral("cam1"), QStringLiteral("motion"), {}, 1, 20, false});
  panel.addEvent({QStringLiteral("al"), QStringLiteral("cam2"), QStringLiteral("intrusion"), QStringLiteral("al9"), 3, 30, false});  // 미확인
  panel.markAcked(QStringLiteral("a1"));
  EXPECT_EQ(cleared.size(), 0);  // cam1 에 미확인 a2 가 남았다
  panel.markAcked(QStringLiteral("a2"));
  ASSERT_EQ(cleared.size(), 1);
  EXPECT_EQ(cleared[0][0].toString(), QStringLiteral("cam1"));
  // 알람 연결 — [확인] 은 조치 메모로 넘길 뿐 해제하지 않는다. 메모를 기록하면(markAcked) 해제
  QSignalSpy memo(&panel, &EventPanel::alarmResolveRequested);
  panel.acknowledge(QStringLiteral("al"));
  EXPECT_EQ(memo.size(), 1);
  EXPECT_EQ(cleared.size(), 1);
  panel.markAcked(QStringLiteral("al"));
  ASSERT_EQ(cleared.size(), 2);
  EXPECT_EQ(cleared[1][0].toString(), QStringLiteral("cam2"));
}

// U-046 MINOR(minor-backlog 477 · 478): 목록 상한(kMaxRows) 밖으로 밀려난 미확인도 그 카메라의 미확인으로 센다 — 보이는 것만
// 확인했다고 T3 을 풀지 않고, 밀려난 것을 확인 기록하면(알람 조치 메모 등 markAcked) 그때 푼다.
TEST_F(LiveTest, CameraEventsAckedCountsUnackedPushedOutOfList) {
  EventPanel panel(nullptr);
  QSignalSpy cleared(&panel, &EventPanel::cameraEventsAcked);
  panel.addEvent({QStringLiteral("old"), QStringLiteral("cam1"), QStringLiteral("intrusion"), QStringLiteral("al1"), 3, 1, false});
  for (int i = 0; i < EventPanel::kMaxRows; ++i)
    panel.addEvent({QStringLiteral("b%1").arg(i), QStringLiteral("cam2"), QStringLiteral("motion"), {}, 1, 10 + i, true});
  ASSERT_EQ(panel.unackedCount(), 0);  // cam1 의 old 는 목록에서 밀려났다
  panel.addEvent({QStringLiteral("n1"), QStringLiteral("cam1"), QStringLiteral("motion"), {}, 1, 500, false});
  panel.markAcked(QStringLiteral("n1"));
  EXPECT_EQ(cleared.size(), 0);  // 밀려난 old 가 아직 미확인 — 표시는 그대로
  panel.markAcked(QStringLiteral("old"));
  ASSERT_EQ(cleared.size(), 1);
  EXPECT_EQ(cleared[0][0].toString(), QStringLiteral("cam1"));
}

// t183 MINOR(총괄 16:42): 밀려난 미확인 id 는 상한(kMaxPushedUnacked 1만)까지만 — 넘으면 가장 오래된 것부터 버리고, 버린 카메라는
// 다시 받을 때(reload)까지 T3 을 유지한다(그 id 를 모르니 풀 길이 없다). 시험은 상한을 2 로 낮춰 본다.
TEST_F(LiveTest, PushedUnackedIsCappedAndDroppedCameraKeepsMark) {
  EXPECT_EQ(EventPanel::kMaxPushedUnacked, 10000);
  EventPanel panel(nullptr);
  panel.setPushedUnackedLimit(2);
  QSignalSpy cleared(&panel, &EventPanel::cameraEventsAcked);
  panel.addEvent({QStringLiteral("o1"), QStringLiteral("cam1"), QStringLiteral("motion"), {}, 1, 1, false});
  for (int i = 0; i < EventPanel::kMaxRows; ++i)
    panel.addEvent({QStringLiteral("b%1").arg(i), QStringLiteral("cam3"), QStringLiteral("motion"), {}, 1, 10 + i, true});
  // 목록보다 오래된 미확인 둘(cam2) — 들어오자마자 밀려난다. 셋째에서 상한 2 를 넘어 가장 오래된 o1(cam1)을 버린다
  panel.addEvent({QStringLiteral("o2"), QStringLiteral("cam2"), QStringLiteral("motion"), {}, 1, 2, false});
  panel.addEvent({QStringLiteral("o3"), QStringLiteral("cam2"), QStringLiteral("motion"), {}, 1, 3, false});
  panel.addEvent({QStringLiteral("n1"), QStringLiteral("cam1"), QStringLiteral("motion"), {}, 1, 500, false});
  panel.markAcked(QStringLiteral("n1"));
  EXPECT_EQ(cleared.size(), 0);  // cam1 은 버린 미확인이 있다 — 표시 유지
  panel.markAcked(QStringLiteral("o2"));
  EXPECT_EQ(cleared.size(), 0);
  panel.markAcked(QStringLiteral("o3"));
  ASSERT_EQ(cleared.size(), 1);  // cam2 는 남긴 두 id 를 다 확인 — 해제
  EXPECT_EQ(cleared[0][0].toString(), QStringLiteral("cam2"));
}

// ---------------------------------------------------------------- 아래 타임라인

TEST_F(LiveTest, TimelineShowsActiveTabCamerasAndOpensPlaybackFromFlags) {
  FakeHttpServer server;
  ASSERT_TRUE(server.listen());
  QStringList asked;
  server.route("GET", "/api/v1/recordings/timeline", [&](const FakeHttpServer::Request& r) {
    asked << r.query.queryItemValue(QStringLiteral("cameras"));
    const qint64 from = r.query.queryItemValue(QStringLiteral("from")).toLongLong();
    return Response::json(200, {{"cameras",
                                 {{{"id", "cam1"}, {"spans", {{from, from + 60'000'000, 1}}},
                                   {"events", {{from + 1'000'000, "motion", "ev1", 3}}}},
                                  {{"id", "cam2"}, {"spans", json::array()}, {"events", json::array()}}}}});
  });
  net::RestClient rest;
  rest.setBaseUrl(server.url());
  layout::LayoutModel m;
  const QString empty = m.addTab(QStringLiteral("빈 탭"));
  const QString tab = addTab(m, QStringLiteral("정문"), 2, camList(2));
  m.setActiveTab(empty);
  LiveTimeline tl(&rest, &m);
  // 처음에는 머리 줄만(캔버스 S1 에는 아래 타임라인이 없다) — 누르면 레인을 편다
  EXPECT_FALSE(tl.expanded());
  EXPECT_TRUE(tl.state()->isHidden());
  EXPECT_EQ(tl.maximumHeight(), LiveTimeline::kHeadHeight + 1);
  auto* toggle = tl.findChild<QToolButton*>(QStringLiteral("S1-timeline-toggle"));
  ASSERT_NE(toggle, nullptr);
  toggle->click();
  EXPECT_TRUE(tl.expanded());
  EXPECT_FALSE(tl.state()->isHidden());
  EXPECT_GT(tl.minimumHeight(), LiveTimeline::kHeadHeight * 3);
  toggle->click();
  EXPECT_FALSE(tl.expanded());
  tl.setExpanded(true);
  tl.refresh();
  EXPECT_EQ(tl.state()->state(), SState::Empty);
  tl.setCameraNames([](const QString& c) { return QStringLiteral("이름-") + c; });
  m.setActiveTab(tab);
  ASSERT_TRUE(test::waitFor([&] { return tl.state()->state() == SState::Ready; }));
  EXPECT_EQ(asked.last(), QStringLiteral("cam1,cam2"));
  ASSERT_EQ(tl.timeline()->lanes().size(), 2);
  EXPECT_EQ(tl.timeline()->lanes()[0].label, QStringLiteral("이름-cam1"));
  ASSERT_EQ(tl.timeline()->flags().size(), 1);
  EXPECT_GT(tl.timeline()->playhead(), 0);

  QSignalSpy open(&tl, &LiveTimeline::openRequested);
  emit tl.timeline()->flagActivated(tl.timeline()->flags()[0]);
  ASSERT_EQ(open.size(), 1);
  EXPECT_EQ(open[0][0].toStringList(), QStringList{QStringLiteral("cam1")});
  EXPECT_EQ(open[0][1].toLongLong(), tl.timeline()->flags()[0].at_us);
  EXPECT_EQ(tl.state()->property("openedAt").toLongLong(), tl.timeline()->flags()[0].at_us);
  emit tl.timeline()->seekRequested(12345);
  ASSERT_EQ(open.size(), 2);
  EXPECT_EQ(open[1][0].toStringList(), camList(2));
}

// ---------------------------------------------------------------- 배너 · 상태 표시줄

TEST_F(LiveTest, FailoverBannerSwitchingThenDone) {
  FailoverBanner banner;
  EXPECT_TRUE(banner.isHidden());
  banner.finish(QStringLiteral("NODE-B"));  // 전환 중이 아니면 아무것도 하지 않는다
  EXPECT_TRUE(banner.isHidden());
  banner.startSwitching();
  EXPECT_FALSE(banner.isHidden());
  EXPECT_EQ(banner.property("bannerState").toString(), QStringLiteral("switching"));
  EXPECT_EQ(banner.findChild<QLabel*>(QStringLiteral("S1-17-elapsed"))->text(), QStringLiteral("0초"));
  banner.dismiss();  // 전환 중에는 닫히지 않는다
  EXPECT_FALSE(banner.isHidden());
  banner.finish(QStringLiteral("NODE-B"));
  EXPECT_EQ(banner.property("bannerState").toString(), QStringLiteral("done"));
  EXPECT_EQ(banner.findChild<QLabel*>(QStringLiteral("S1-17-text"))->text(), QStringLiteral("NODE-B 로 전환됨"));
  QSignalSpy gap(&banner, &FailoverBanner::gapRequested);
  banner.findChild<QPushButton*>(QStringLiteral("S1-17-gap"))->click();
  ASSERT_EQ(gap.size(), 1);
  EXPECT_LE(gap[0][0].toLongLong(), gap[0][1].toLongLong());
  banner.findChild<QToolButton*>(QStringLiteral("S1-17-close"))->click();
  EXPECT_TRUE(banner.isHidden());
}

// U-046 카드 3(PRD R7.7 ⑤): 「녹화 공백 최대 n초」 — 서버가 잰 값(SSE cluster 의 max_gap_ms)이 올 때만, 전환이 끝난 배너에.
// null(아직 못 잼)이면 그리지 않고, 같은 전환의 두 번째 이벤트가 값을 실어 오면 그때 붙인다. n 은 초로 올림(최대를 줄여 말하지 않게).
TEST_F(LiveTest, FailoverBannerShowsServerMeasuredMaxGap) {
  FailoverBanner banner;
  auto* text = banner.findChild<QLabel*>(QStringLiteral("S1-17-text"));
  banner.startSwitching(QStringLiteral("NODE-B"));
  banner.setMaxGap(8200);  // 전환 중에는 붙이지 않는다(아직 다른 전환의 값일 수 있다)
  EXPECT_EQ(text->text(), QStringLiteral("NODE-B 로 전환 중…"));
  banner.finish(QStringLiteral("NODE-B"));
  EXPECT_EQ(text->text(), QStringLiteral("NODE-B 로 전환됨"));
  banner.setMaxGap(std::nullopt);  // 아직 못 잼
  EXPECT_EQ(text->text(), QStringLiteral("NODE-B 로 전환됨"));
  banner.setMaxGap(8200);
  EXPECT_EQ(text->text(), QStringLiteral("NODE-B 로 전환됨 · 녹화 공백 최대 9초"));
  banner.setMaxGap(8000);
  EXPECT_EQ(text->text(), QStringLiteral("NODE-B 로 전환됨 · 녹화 공백 최대 8초"));
  // 다음 전환은 새로 — 앞 값을 끌고 가지 않는다
  banner.startSwitching(QStringLiteral("NODE-A"));
  banner.finish(QStringLiteral("NODE-A"));
  EXPECT_EQ(text->text(), QStringLiteral("NODE-A 로 전환됨"));
}

TEST_F(LiveTest, StatusBarShowsHealthAndTiles) {
  LiveStatusBar bar;
  const auto text = [&](const char* id) { return bar.findChild<QLabel*>(QLatin1StringView(id))->text(); };
  EXPECT_TRUE(text("S1-16-recording").contains(QStringLiteral("—")));
  bar.setNode(QStringLiteral("NODE-A"));
  bar.setHealth({{"cameras", 48}, {"recording", 45}, {"role", "active"}, {"kcrypto_state", "APPROVED"}});
  bar.setTiles(10, 9, 6, 3);
  EXPECT_TRUE(text("S1-16-node").contains(QStringLiteral("NODE-A Active")));
  EXPECT_TRUE(text("S1-16-recording").contains(QStringLiteral("45/48")));
  EXPECT_TRUE(text("S1-16-connected").contains(QStringLiteral("9/10")));
  EXPECT_TRUE(text("S1-16-decoder").endsWith(QStringLiteral("HW+SW")));
  EXPECT_TRUE(text("S1-16-crypto").contains(QStringLiteral("암호 모듈 정상")));
  bar.setHealth({{"role", "standby"}, {"kcrypto_state", "ERROR"}});
  EXPECT_TRUE(text("S1-16-node").contains(QStringLiteral("Standby")));
  EXPECT_TRUE(text("S1-16-crypto").contains(QStringLiteral("ERROR")));
  // [시스템 상태] · 시각은 주 창 끝 묶음에만 있다(겹치지 않게)
  EXPECT_EQ(bar.findChild<QWidget*>(QStringLiteral("S1-16-health")), nullptr);
  EXPECT_EQ(bar.findChild<QWidget*>(QStringLiteral("S1-16-clock")), nullptr);
}

// ---------------------------------------------------------------- 화면 모듈 조립

class LiveScreenTest : public LiveTest {
 protected:
  void SetUp() override {
    LiveTest::SetUp();
    ASSERT_TRUE(server.listen());
    server.route("GET", "/api/v1/cameras", [](const auto&) {
      return Response::json(200, {{{"id", "cam1"}, {"name", "정문 PTZ-01"}}, {{"id", "cam2"}, {"name", "로비"}},
                                  {{"id", "cam9"}, {"name", "후문"}}});
    });
    rest.setBaseUrl(server.url());
    actions::registerDefaults(registry);
    a = model.addTab(QStringLiteral("정문 감시"));
    model.setGridSize(a, 2, 2);
    model.setCellCamera(a, 0, 0, QStringLiteral("cam1"));
    b = addTab(model, QStringLiteral("주차장"), 2, {QStringLiteral("cam2")});
    model.setActiveTab(a);
    page = new LivePage(&model, [this](const QString& tab) { return new gridview::GridView(&model, tab, nullptr); },
                        [](const QString&) { return false; });
    host.setWorkspacePage(Workspace::Live, page);
    QObject::connect(&model, &layout::LayoutModel::tabsChanged, page, [this] {
      page->refreshTabs();
      page->showActiveTab();
    });
    QObject::connect(&model, &layout::LayoutModel::activeTabChanged, page, [this] {
      page->refreshTabs();
      page->showActiveTab();
    });
    QObject::connect(&model, &layout::LayoutModel::replaced, page, [this] {
      page->refreshTabs();
      page->showActiveTab();
    });
    page->refreshTabs();
    page->showActiveTab();
    host.registerIntent(QStringLiteral("playback.open"), [this](const QVariantMap& args) { opened << args; });
    host.registerIntent(QStringLiteral("grid.edit"), [this](const QVariantMap& args) { edited << args; });
    screen = new LiveScreen({&session, &rest, &model, nullptr, &registry, &window, nullptr, nullptr, &host}, page, page);
    for (const actions::ActionDef& d : registry.all()) window.addAction(registry.action(d.id));
    registry.setActiveScopes({actions::Scope::Grid, actions::Scope::Live});  // 라이브 작업 공간
  }

  FakeHttpServer server;
  net::RestClient rest;
  net::SessionManager session;
  layout::LayoutModel model;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host{&window, &registry};
  LivePage* page = nullptr;
  LiveScreen* screen = nullptr;
  QString a, b;
  QList<QVariantMap> opened, edited;
};

// 결정 L — 순환을 멈추는 「미처리 심각」 은 연결된 알람이 닫혔는지로 본다(확인 ack 가 아니라). 디자인 「모두 닫힌 뒤」 · 콘솔 칩과 같은 기준.
// 알람 상태를 모르는 서버(GET /alarms 404)면 전처럼 이벤트 확인으로 본다.
TEST(EventPanelAlarm, CriticalPendingFollowsAlarmClosedNotAck) {
  FakeHttpServer server;
  ASSERT_TRUE(server.listen());
  bool alarms_known = true;
  server.route("GET", "/api/v1/events", [](const auto&) {
    return Response::json(200, {{"events",
                                 {{{"id", "e1"}, {"camera_id", "cam1"}, {"type", "intrusion"}, {"severity", 3}, {"start_us", 1'000'000},
                                   {"acked_us", 5}, {"data", {{"alarm_id", "al1"}}}},
                                  {{"id", "e3"}, {"camera_id", "cam3"}, {"type", "intrusion"}, {"severity", 3}, {"start_us", 900'000},
                                   {"data", {{"alarm_id", "al3"}}}}}},
                                {"next_cursor", ""}});
  });
  server.route("GET", "/api/v1/alarms", [&](const auto&) {
    if (!alarms_known) return Response::error(404, "not_found", QStringLiteral("없는 경로"));
    return Response::json(200, json::array({{{"id", "al1"}, {"state", "claimed"}, {"severity", 3}}}));  // al3 은 목록에 없음 = 닫힘
  });
  net::RestClient rest;
  rest.setBaseUrl(server.url());
  {
    EventPanel panel(&rest);
    panel.reload();
    ASSERT_TRUE(test::waitFor([&] { return panel.events().size() == 2 && panel.criticalPending(); }));
    // 확인(ack)했지만 알람이 열려 있다 → 멈춤 유지
    QTest::qWait(300);
    EXPECT_TRUE(panel.criticalPending());
    // 알람이 닫히면(SSE alarm) 멈춤이 풀린다 — e3 는 확인하지 않았지만 그 알람(al3)은 열린 목록에 없다
    QSignalSpy changed(&panel, &EventPanel::criticalPendingChanged);
    panel.setAlarmState(QStringLiteral("al1"), QStringLiteral("resolved"));
    EXPECT_FALSE(panel.criticalPending());
    ASSERT_EQ(changed.size(), 1);
    // 다시 열리면(escalated) 다시 멈춤
    panel.setAlarmState(QStringLiteral("al3"), QStringLiteral("escalated"));
    EXPECT_TRUE(panel.criticalPending());
    panel.setAlarmState(QStringLiteral("al3"), QStringLiteral("false_alarm"));
    EXPECT_FALSE(panel.criticalPending());
  }
  // 알람 목록을 모르는 서버 — 전처럼 확인 안 한 심각 이벤트(e3)
  alarms_known = false;
  EventPanel panel(&rest);
  panel.reload();
  ASSERT_TRUE(test::waitFor([&] { return panel.events().size() == 2; }));
  QTest::qWait(300);
  EXPECT_TRUE(panel.criticalPending());
}

// 조립: 라이브 화면이 SSE alarm 을 이벤트 패널에 넘긴다
TEST_F(LiveScreenTest, AlarmSseReachesEventPanel) {
  auto* panel = window.findChild<EventPanel*>(QStringLiteral("S1-14"));
  ASSERT_NE(panel, nullptr);
  panel->addEvent({QStringLiteral("e9"), QStringLiteral("cam1"), QStringLiteral("intrusion"), QStringLiteral("al9"), 3, 1, true});
  panel->setAlarmState(QStringLiteral("al9"), QStringLiteral("open"));
  ASSERT_TRUE(panel->criticalPending());
  emit session.sseEvent({QStringLiteral("alarm"), json{{"id", "al9"}, {"state", "resolved"}, {"severity", 3}}, {}});
  EXPECT_FALSE(panel->criticalPending());
}

TEST_F(LiveScreenTest, AttachesToolbarDockBottomPanelAndStatus) {
  auto* controls = window.findChild<QToolBar*>(QStringLiteral("S1-toolbar-bar"));
  ASSERT_NE(controls, nullptr);
  EXPECT_EQ(controls->widgetForAction(controls->actions().value(0)), screen->toolbar());
  EXPECT_NE(window.findChild<QToolBar*>(QStringLiteral("S1-17-bar")), nullptr);
  EXPECT_EQ(window.bottomPanel(Workspace::Live), screen->timeline());
  ASSERT_NE(screen->eventsDock(), nullptr);
  EXPECT_EQ(screen->eventsDock()->objectName(), QStringLiteral("events"));
  EXPECT_NE(screen->eventsDock()->findChild<QWidget*>(QStringLiteral("S1-14")), nullptr);
  EXPECT_NE(screen->eventsDock()->findChild<QWidget*>(QStringLiteral("S1-15")), nullptr);
  EXPECT_NE(window.statusBar()->findChild<QWidget*>(QStringLiteral("S1-16")), nullptr);
  EXPECT_TRUE(host.hasIntent(QStringLiteral("live.focusCamera")));
  EXPECT_NE(registry.action(QStringLiteral("live.events.toggle")), nullptr);
  // 카메라 이름을 받아 온다
  ASSERT_TRUE(test::waitFor([&] { return screen->cameraName(QStringLiteral("cam1")) == QStringLiteral("정문 PTZ-01"); }));

  // 라이브가 아닌 작업 공간에서는 도구줄 · 이벤트 도크를 숨긴다
  window.show();
  EXPECT_TRUE(controls->isVisible());
  window.setWorkspace(Workspace::Playback);
  EXPECT_FALSE(controls->isVisible());
  EXPECT_FALSE(screen->eventsDock()->isVisible());
  window.setWorkspace(Workspace::Live);
  EXPECT_TRUE(screen->eventsDock()->isVisible());

  // [편집] → grid.edit {tab}
  screen->toolbar()->findChild<QPushButton*>(QStringLiteral("S1-04"))->click();
  ASSERT_EQ(edited.size(), 1);
  EXPECT_EQ(edited[0].value(QStringLiteral("tab")).toString(), a);
}

TEST_F(LiveScreenTest, EventsPanelOpensAndClosesByButtonAndAction) {
  window.show();
  EXPECT_TRUE(screen->eventsDock()->isVisible());
  // 캔버스 패널 머리에는 닫기 단추가 없다 — 접기는 Ctrl+E(live.events.toggle)
  EXPECT_EQ(screen->events()->findChild<QToolButton*>(QStringLiteral("S1-14-close")), nullptr);
  QAction* toggle = registry.action(QStringLiteral("live.events.toggle"));
  ASSERT_NE(toggle, nullptr);
  EXPECT_EQ(toggle->shortcut(), QKeySequence(QStringLiteral("Ctrl+E")));
  toggle->trigger();
  EXPECT_FALSE(screen->eventsDock()->isVisible());
  EXPECT_FALSE(screen->eventsOpen());
  toggle->trigger();
  EXPECT_TRUE(screen->eventsDock()->isVisible());
  EXPECT_TRUE(toggle->isChecked());
}

TEST_F(LiveScreenTest, ClosingTabPostsUndoToastThatRestoresIt) {
  const layout::Tab before = *model.tab(b);
  model.setActiveTab(b);
  emit page->tabBar()->tabCloseRequested(1);
  ASSERT_EQ(model.tab(b), nullptr);
  ui::kit::Toast* toast = screen->lastUndo();
  ASSERT_NE(toast, nullptr);
  EXPECT_EQ(toast->findChild<QLabel*>(QStringLiteral("toastText"))->text(), QStringLiteral("'주차장' 닫힘"));
  // Ctrl+Z 와 같은 동작
  registry.action(QStringLiteral("live.undo"))->trigger();
  ASSERT_NE(model.tab(b), nullptr);
  EXPECT_EQ(*model.tab(b), before);
  EXPECT_EQ(qs(model.layout().tabs[1].id), b);
  EXPECT_EQ(qs(model.layout().active_tab), b);
  EXPECT_EQ(screen->lastUndo(), nullptr);
  EXPECT_EQ(page->tabBar()->count(), 2);
}

TEST_F(LiveScreenTest, FocusCameraSelectsItsTabOrPlacesIt) {
  screen->focusCamera(QStringLiteral("cam2"));
  EXPECT_EQ(qs(model.layout().active_tab), b);
  ASSERT_NE(page->activeGrid(), nullptr);
  EXPECT_EQ(page->selectedCamera(), QStringLiteral("cam2"));
  host.invoke(QStringLiteral("live.focusCamera"), {{QStringLiteral("camera"), QStringLiteral("cam1")}});
  EXPECT_EQ(qs(model.layout().active_tab), a);
  EXPECT_EQ(page->selectedCamera(), QStringLiteral("cam1"));
  // 어느 탭에도 없으면 활성 탭의 첫 빈 칸
  screen->focusCamera(QStringLiteral("cam9"));
  EXPECT_EQ(cellCameras(model, a), (QStringList{QStringLiteral("cam1"), QStringLiteral("cam9"), QString(), QString()}));
  EXPECT_EQ(page->selectedCamera(), QStringLiteral("cam9"));
}

// U-046 ui(디자인 T3): 이벤트가 온 타일(T3)은 그 이벤트를 확인하면 이벤트 표시가 해제된다(앞에는 앱 어디서도 clearEvent 를
// 부르지 않아 T3 이 남았다 — C7 sb5 헤드리스에서 찾음).
TEST_F(LiveScreenTest, AckClearsTileEventMark) {
  gridview::GridView* grid = page->activeGrid();
  ASSERT_NE(grid, nullptr);
  QWidget* tile = grid->findChild<QWidget*>(QStringLiteral("S1-10-0-0"));
  ASSERT_NE(tile, nullptr);
  grid->flashEvent(QStringLiteral("cam1"), QStringLiteral("motion"), 777);
  ASSERT_TRUE(test::waitFor([&] { return tile->property("tileStates").toStringList().contains(QStringLiteral("T3")); }));
  screen->events()->addEvent({QStringLiteral("e1"), QStringLiteral("cam1"), QStringLiteral("motion"), {}, 1, 777, false});
  screen->events()->markAcked(QStringLiteral("e1"));  // 확인 기록(POST ack 성공 뒤와 같다)
  ASSERT_TRUE(test::waitFor([&] { return !tile->property("tileStates").toStringList().contains(QStringLiteral("T3")); }))
      << tile->property("tileStates").toStringList().join(QLatin1Char(',')).toStdString();
}

// U-046 MINOR(minor-backlog 477 · 478 ①): 다른 운영자가 확인한 이벤트 — 서버 SSE event_acked {id, camera_id, acked_by, acked_us}
// (처음 확인일 때만 · 거름은 event 와 같음, t17r 4d0d · PRD R12.4)로 목록에 확인 표시, 그 카메라 미확인이 다 확인되면 타일 T3 해제.
TEST_F(LiveScreenTest, EventAckedSseFromOtherOperatorClearsTileEventMark) {
  gridview::GridView* grid = page->activeGrid();
  ASSERT_NE(grid, nullptr);
  QWidget* tile = grid->findChild<QWidget*>(QStringLiteral("S1-10-0-0"));
  ASSERT_NE(tile, nullptr);
  grid->flashEvent(QStringLiteral("cam1"), QStringLiteral("motion"), 777);
  ASSERT_TRUE(test::waitFor([&] { return tile->property("tileStates").toStringList().contains(QStringLiteral("T3")); }));
  screen->events()->addEvent({QStringLiteral("e1"), QStringLiteral("cam1"), QStringLiteral("motion"), {}, 1, 777, false});
  screen->events()->addEvent({QStringLiteral("e2"), QStringLiteral("cam1"), QStringLiteral("motion"), {}, 1, 778, false});
  const auto acked = [](const char* id) {
    return net::SseEvent{QStringLiteral("event_acked"),
                         json{{"id", id}, {"camera_id", "cam1"}, {"acked_by", "kim.op"}, {"acked_us", 900}}, {}};
  };
  emit session.sseEvent(acked("e1"));
  EXPECT_EQ(screen->events()->unackedCount(), 1);
  EXPECT_TRUE(tile->property("tileStates").toStringList().contains(QStringLiteral("T3")));  // e2 가 아직 미확인
  emit session.sseEvent(acked("e2"));
  EXPECT_EQ(screen->events()->unackedCount(), 0);
  ASSERT_TRUE(test::waitFor([&] { return !tile->property("tileStates").toStringList().contains(QStringLiteral("T3")); }))
      << tile->property("tileStates").toStringList().join(QLatin1Char(',')).toStdString();
}

TEST_F(LiveScreenTest, EventRowsAndTimelineOpenPlayback) {
  screen->events()->addEvent({QStringLiteral("e1"), QStringLiteral("cam1"), QStringLiteral("motion"), {}, 1, 777, false});
  emit screen->events()->playRequested(QStringLiteral("cam1"), 777);
  ASSERT_EQ(opened.size(), 1);
  EXPECT_EQ(opened[0].value(QStringLiteral("cameras")).toStringList(), QStringList{QStringLiteral("cam1")});
  EXPECT_EQ(opened[0].value(QStringLiteral("at_us")).toLongLong(), 777);
  emit screen->timeline()->openRequested({QStringLiteral("cam1")}, 888);
  ASSERT_EQ(opened.size(), 2);
  EXPECT_EQ(opened[1].value(QStringLiteral("at_us")).toLongLong(), 888);
  // 알람 연결 이벤트 → 알람 조치 메모 창(S1-19) → [알람 콘솔에서 열기] = alarm.resolve
  QVariantMap resolved;
  host.registerIntent(QStringLiteral("alarm.resolve"), [&](const QVariantMap& args) { resolved = args; });
  screen->events()->addEvent({QStringLiteral("e2"), QStringLiteral("cam1"), QStringLiteral("intrusion"), QStringLiteral("al7"), 3, 999, false});
  screen->events()->acknowledge(QStringLiteral("e2"));
  ASSERT_NE(screen->memo(), nullptr);
  screen->memo()->findChild<QPushButton*>(QStringLiteral("S1-19-console"))->click();
  EXPECT_EQ(resolved.value(QStringLiteral("alarm")).toString(), QStringLiteral("al7"));
  EXPECT_EQ(resolved.value(QStringLiteral("event")).toString(), QStringLiteral("e2"));
  // 처리 안 된 심각 알람이 있으면 순환을 멈춘다
  model.setRotation(true, true);
  EXPECT_TRUE(screen->rotation()->held());
  EXPECT_EQ(page->statusText(), QStringLiteral("순환 멈춤 · 심각 알람 처리 대기"));
}

// 로그아웃(직무 분리) — 앞 사용자의 실시간 이벤트 · 되돌리기 토스트 · PTZ 카메라 · 카메라 이름을 다음 사용자에게 남기지 않는다
TEST_F(LiveScreenTest, SignedOutClearsPreviousUser) {
  ASSERT_TRUE(test::waitFor([&] { return screen->cameraName(QStringLiteral("cam1")) == QStringLiteral("정문 PTZ-01"); }));
  screen->events()->addEvent({QStringLiteral("e1"), QStringLiteral("cam1"), QStringLiteral("motion"), {}, 1, 777, false});
  model.setActiveTab(b);
  emit page->tabBar()->tabCloseRequested(1);
  ASSERT_NE(screen->lastUndo(), nullptr);
  emit page->selectedCameraChanged(QStringLiteral("cam1"));
  ASSERT_EQ(screen->ptz()->camera(), QStringLiteral("cam1"));

  screen->signedOut();
  EXPECT_TRUE(screen->events()->events().isEmpty());
  EXPECT_EQ(screen->lastUndo(), nullptr);
  EXPECT_TRUE(screen->ptz()->camera().isEmpty());
  EXPECT_EQ(screen->cameraName(QStringLiteral("cam1")), QStringLiteral("cam1"));
  // 레이아웃(사용자별 서버 판)은 건드리지 않는다
  EXPECT_EQ(model.layout().tabs.size(), 1u);
}

// GET /cameras/{id}/ptz 의 supported(onvif/ptz.cpp:188)가 false 면 조작부를 숨기고 그렇다고 알린다 — 누르면 400 unsupported 만
// 돌아오던 것(U-054 K1 ⑮). 서버 꼴 그대로(정규형 limits · controller null).
TEST_F(LiveTest, PtzPanelHidesControlsWhenCameraHasNoPtz) {
  FakeHttpServer server;
  ASSERT_TRUE(server.listen());
  net::RestClient rest;
  rest.setBaseUrl(server.url());
  server.route("GET", "/api/v1/cameras/cam7/ptz", [](const auto&) {
    return Response::json(200, json::parse(R"({"camera_id":"cam7","supported":false,"presets":[],
      "limits":{"pan":[-180,180],"tilt":[-90,90],"home_return_s":0,"presets":null},"controller":null,"locked":false})"));
  });
  PtzPanel ptz(&rest);
  ptz.setCamera(QStringLiteral("cam7"), QStringLiteral("고정 카메라"));
  ASSERT_TRUE(test::waitFor([&] { return ptz.state()->state() == SState::Empty; }));
  EXPECT_TRUE(server.requests("POST", "/api/v1/cameras/cam7/ptz").isEmpty());
  ptz.findChild<QToolButton*>(QStringLiteral("S1-15-left"))->click();
  EXPECT_TRUE(server.requests("POST", "/api/v1/cameras/cam7/ptz").isEmpty());  // 지원하지 않는 카메라엔 보내지 않는다
}

// 빈 상태 제목(stateTitle)이 오른쪽 도크 최소 폭(live_screen.cpp right->setMinimumWidth(260))에서 잘려 「'Z 를 지원하지…」 로
// 보이던 것(t183 0a74 · U-046 MINOR) — 좁은 폭에서도 글 전체가 보여야 한다(줄바꿈 · 말줄임 없음).
TEST_F(LiveTest, PtzEmptyTitleFitsNarrowDock) {
  FakeHttpServer server;
  ASSERT_TRUE(server.listen());
  net::RestClient rest;
  rest.setBaseUrl(server.url());
  server.route("GET", "/api/v1/cameras/cam7/ptz", [](const auto&) {
    return Response::json(200, json::parse(R"({"camera_id":"cam7","supported":false,"presets":[],"controller":null,"locked":false})"));
  });
  PtzPanel ptz(&rest);
  ptz.resize(260, 480);
  ptz.show();
  ptz.setCamera(QStringLiteral("cam7"), QStringLiteral("고정 카메라"));
  ASSERT_TRUE(test::waitFor([&] { return ptz.state()->state() == SState::Empty; }));
  QCoreApplication::processEvents();
  auto* title = ptz.findChild<QLabel*>(QStringLiteral("stateTitle"));
  ASSERT_NE(title, nullptr);
  ASSERT_EQ(title->text(), QStringLiteral("PTZ 를 지원하지 않는 카메라다"));
  // 글꼴 · DPI 에 따라 260 에 한 줄로 들어갈 수도 있다(오프스크린) — 패널을 제목 한 줄보다 좁게 해 실제 도크에서 잘린 경우를 만든다
  const int need = title->fontMetrics().horizontalAdvance(title->text());
  ptz.setFixedWidth(qMin(260, need - 40));  // 고정 폭 — 레이아웃 최소 폭이 창을 넓히지 못하게(도크 폭처럼)
  QCoreApplication::processEvents();
  const QRect r(title->mapTo(&ptz, QPoint(0, 0)), title->size());
  EXPECT_GE(r.left(), 0);
  EXPECT_LE(r.right(), ptz.width());  // 라벨이 패널 밖으로 나가지 않는다
  // 한 줄에 다 들어가거나, 줄을 바꿔 그 높이를 다 받는다
  EXPECT_TRUE(title->contentsRect().width() >= need ||
              (title->wordWrap() && title->height() >= title->heightForWidth(title->width())))
      << "width " << title->contentsRect().width() << " need " << need << " wrap " << title->wordWrap();
}

// 서버가 남기는 이벤트 type(U-054 K5 R2): PullPoint 는 motion · input · relay · other(onvif/pullpoint.cpp eventKind), 서버
// 사건은 camera.offline · camera.online · camera.auth_failed · recording.gap · storage.volume_offline 등 — 원시 문자열로 두지 않는다.
TEST_F(LiveTest, EventTypeNamesFollowServerTypes) {
  EXPECT_EQ(eventTypeName(QStringLiteral("motion")), QStringLiteral("모션 감지"));
  EXPECT_EQ(eventTypeName(QStringLiteral("input")), QStringLiteral("IO 입력"));
  EXPECT_EQ(eventTypeName(QStringLiteral("relay")), QStringLiteral("릴레이 출력"));
  EXPECT_EQ(eventTypeName(QStringLiteral("other")), QStringLiteral("기타 이벤트"));
  EXPECT_EQ(eventTypeName(QStringLiteral("camera.offline")), QStringLiteral("연결 끊김"));
  EXPECT_EQ(eventTypeName(QStringLiteral("camera.online")), QStringLiteral("연결 복구"));
  EXPECT_EQ(eventTypeName(QStringLiteral("camera.auth_failed")), QStringLiteral("카메라 인증 실패"));
  EXPECT_EQ(eventTypeName(QStringLiteral("recording.gap")), QStringLiteral("녹화 공백"));
  EXPECT_EQ(eventTypeName(QStringLiteral("storage.volume_offline")), QStringLiteral("볼륨 오프라인"));
  EXPECT_EQ(eventTypeName(QStringLiteral("storage.volume_full")), QStringLiteral("볼륨 가득 참"));
}
