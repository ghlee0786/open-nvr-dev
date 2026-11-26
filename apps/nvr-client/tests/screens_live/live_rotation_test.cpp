// 탭 순환 S2-06 나머지 — 일반 이벤트가 오면 30초 멈춤 · 분리 창도 각자 순환(live.rotate_windows).
// 디자인 S2-06 「이벤트가 오면 멈춤 · 입력 30초 동안 멈춤 · 분리 창도 각자 순환」, GridEditor.dc.html S2-06 도움말
// 「이벤트가 오면 순환을 멈추고 … 처리하지 않은 심각 알람이 남아 있으면 30초가 지나도 다시 돌지 않습니다」.
#include <QLabel>
#include <QWidget>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "common/json_util.h"
#include "gridview/grid_view.h"
#include "layout/layout_model.h"
#include "monitors/screen_source.h"
#include "monitors/window_manager.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "net/sse_client.h"
#include "screens/live/live_page.h"
#include "screens/live/live_rotation.h"
#include "screens/live/live_screen.h"
#include "screens/screen_host.h"
#include "support/qt_test_util.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::live;
using nlohmann::json;

namespace {

class RotationTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  }
};

// 탭을 1×1 로 두고 그 칸에 카메라
void putCamera(layout::LayoutModel& m, const QString& tab, const QString& camera) {
  m.setGridSize(tab, 1, 1);
  m.setCellCamera(tab, 0, 0, camera);
}

void setRotateWindows(layout::LayoutModel& m, bool on) {
  layout::Layout l = m.layout();
  l.extra["live"]["rotate_windows"] = on;
  m.replace(l);
}

}  // namespace

// 일반 이벤트(SSE event — 심각도와 상관없이) → 30초 멈춤. 이벤트 멈춤(pause_on_event)을 끄면 세지 않는다.
// 입력 멈춤(pause_on_input)과는 따로다.
TEST_F(RotationTest, EventPausesRotationForThirtySeconds) {
  layout::LayoutModel m;
  const QString a = m.addTab(QStringLiteral("A")), b = m.addTab(QStringLiteral("B"));
  putCamera(m, a, QStringLiteral("cam1"));
  putCamera(m, b, QStringLiteral("cam2"));
  m.setTabDwell(a, 5);
  m.setTabDwell(b, 5);
  m.setActiveTab(a);
  layout::Layout l = m.layout();
  l.extra["live"]["pause_on_input"] = false;
  m.replace(l);
  m.setRotation(true, true);
  TabRotation rot(&m);
  rot.tick();
  rot.tick();
  rot.noteEvent(QStringLiteral("cam1"));
  EXPECT_TRUE(rot.eventHeld());
  EXPECT_EQ(rot.statusText(), QStringLiteral("순환 멈춤 · 이벤트 · 30초 뒤 재개"));
  for (int i = 0; i < 30; ++i) {
    EXPECT_TRUE(rot.eventHeld()) << i;
    rot.tick();
  }
  EXPECT_FALSE(rot.eventHeld());
  EXPECT_EQ(qs(m.layout().active_tab), a);
  EXPECT_EQ(rot.statusText(), QStringLiteral("다음 탭까지 3초"));  // 멈춘 값에서 이어 센다
  for (int i = 0; i < 3; ++i) rot.tick();
  EXPECT_EQ(qs(m.layout().active_tab), b);

  m.setRotation(true, false);  // 이벤트로 멈추지 않음
  rot.noteEvent(QStringLiteral("cam2"));
  EXPECT_FALSE(rot.eventHeld());
  // 순환이 꺼져 있을 때 온 이벤트는 켤 때 남지 않는다
  m.setRotation(false, true);
  rot.noteEvent(QStringLiteral("cam2"));
  m.setRotation(true, true);
  EXPECT_FALSE(rot.eventHeld());
}

// 지금 순환 중인 탭에 없는 카메라의 이벤트로는 멈추지 않는다(리뷰 52c3 M1 — 이벤트가 잦은 현장에서 순환이 서지 않게).
// 다음 탭의 카메라도 지금 화면에 없으므로 세지 않는다.
TEST_F(RotationTest, EventOfCameraNotOnScreenDoesNotPause) {
  layout::LayoutModel m;
  const QString a = m.addTab(QStringLiteral("A")), b = m.addTab(QStringLiteral("B"));
  putCamera(m, a, QStringLiteral("cam1"));
  putCamera(m, b, QStringLiteral("cam2"));
  m.setTabDwell(a, 3);
  m.setActiveTab(a);
  m.setRotation(true, true);
  TabRotation rot(&m);
  rot.noteEvent(QStringLiteral("cam9"));
  rot.noteEvent(QStringLiteral("cam2"));
  rot.noteEvent(QString());
  EXPECT_FALSE(rot.eventHeld());
  for (int i = 0; i < 3; ++i) rot.tick();
  EXPECT_EQ(qs(m.layout().active_tab), b);
}

// 멈춘 동안 이어서 온 이벤트로는 30초를 늘리지 않는다 — 처음 이벤트에서 30초 뒤 넘어간다(리뷰 52c3 M1)
TEST_F(RotationTest, EventsDuringPauseDoNotExtendIt) {
  layout::LayoutModel m;
  const QString a = m.addTab(QStringLiteral("A")), b = m.addTab(QStringLiteral("B"));
  putCamera(m, a, QStringLiteral("cam1"));
  m.setTabDwell(a, 1);
  m.setActiveTab(a);
  layout::Layout l = m.layout();
  l.extra["live"]["pause_on_input"] = false;
  m.replace(l);
  m.setRotation(true, true);
  TabRotation rot(&m);
  rot.noteEvent(QStringLiteral("cam1"));
  for (int i = 0; i < 29; ++i) {
    rot.noteEvent(QStringLiteral("cam1"));  // 매초 같은 카메라 이벤트
    rot.tick();
  }
  EXPECT_EQ(rot.statusText(), QStringLiteral("순환 멈춤 · 이벤트 · 1초 뒤 재개"));
  rot.tick();
  EXPECT_FALSE(rot.eventHeld());
  // 멈출 때 미리 연결을 버렸으므로 다시 셀 때 미리 연결할 시간(3초)을 남긴다(TabRotation::cancelPrefetch)
  EXPECT_EQ(rot.statusText(), QStringLiteral("다음 탭까지 3초"));
  for (int i = 0; i < 3; ++i) rot.tick();
  EXPECT_EQ(qs(m.layout().active_tab), b);
}

// 분리 창이 각자 순환 중이면 그 창이 띄운 탭의 카메라 이벤트도 멈춘다
TEST_F(RotationTest, EventOfCameraInRotatingWindowPauses) {
  layout::LayoutModel m;
  const QString a = m.addTab(QStringLiteral("A")), c = m.addTab(QStringLiteral("C"));
  putCamera(m, c, QStringLiteral("cam3"));
  m.setActiveTab(a);
  m.setRotation(true, true);
  TabRotation rot(&m);
  rot.setWindows({[&] { return QStringList{c}; }, [](const QString&, const QString&) { return false; }});
  rot.noteEvent(QStringLiteral("cam3"));
  EXPECT_FALSE(rot.eventHeld());  // 창 순환이 꺼져 있으면 창 화면은 순환 중이 아니다
  setRotateWindows(m, true);
  rot.noteEvent(QStringLiteral("cam3"));
  EXPECT_TRUE(rot.eventHeld());
}

// 이벤트로 멈추면 미리 연결도 버린다
TEST_F(RotationTest, EventCancelsPrefetch) {
  layout::LayoutModel m;
  const QString a = m.addTab(QStringLiteral("A")), b = m.addTab(QStringLiteral("B"));
  putCamera(m, a, QStringLiteral("cam1"));
  m.setTabDwell(a, 3);
  m.setActiveTab(a);
  m.setRotation(true, true);
  TabRotation rot(&m);
  int want = 0, ended = 0;
  QObject::connect(&rot, &TabRotation::prefetchRequested, [&] { ++want; });
  QObject::connect(&rot, &TabRotation::prefetchEnded, [&] { ++ended; });
  rot.tick();  // 2초 남음 → 미리 연결
  ASSERT_EQ(want, 1);
  rot.noteEvent(QStringLiteral("cam1"));
  EXPECT_EQ(ended, 1);
  (void)b;
}

// 분리 창 각자 순환 — rotate_windows 를 켜면 창마다 지금 탭의 머무는 시간 뒤 다음 순환 탭으로 넘긴다.
// 메인 창 · 다른 창에 떠 있는 탭은 건너뛴다. 순환에서 뺀 탭을 띄운 창은 그대로 둔다. 멈춤은 메인과 같다.
TEST_F(RotationTest, DetachedWindowsRotateEachOnOwnDwell) {
  layout::LayoutModel m;
  const QString a = m.addTab(QStringLiteral("A")), b = m.addTab(QStringLiteral("B")), c = m.addTab(QStringLiteral("C")),
                d = m.addTab(QStringLiteral("D")), e = m.addTab(QStringLiteral("E"));
  for (const QString& t : {a, b, c, d, e}) m.setTabDwell(t, 100);
  putCamera(m, a, QStringLiteral("cam1"));
  m.setTabDwell(b, 3);
  m.setTabDwell(c, 2);
  m.setTabInRotation(e, false);
  m.setActiveTab(a);
  m.setRotation(true, true);

  QStringList shown{b};  // 분리 창들이 띄운 탭
  QList<QPair<QString, QString>> moves;
  TabRotation rot(&m);
  rot.setWindows({[&] { return shown; },
                  [&](const QString& from, const QString& to) {
                    moves << qMakePair(from, to);
                    shown[shown.indexOf(from)] = to;
                    return true;
                  }});
  // 꺼져 있으면(기본) 창은 돌지 않는다
  for (int i = 0; i < 5; ++i) rot.tick();
  EXPECT_TRUE(moves.isEmpty());

  setRotateWindows(m, true);
  for (int i = 0; i < 2; ++i) rot.tick();
  EXPECT_TRUE(moves.isEmpty());
  rot.tick();  // B 의 3초
  ASSERT_EQ(moves.size(), 1);
  EXPECT_EQ(moves[0], qMakePair(b, c));
  // C 의 2초 — D(빈 순환 탭), A 는 메인에 떠 있으니 건너뛴다
  rot.tick();
  rot.tick();
  ASSERT_EQ(moves.size(), 2);
  EXPECT_EQ(moves[1], qMakePair(c, d));
  EXPECT_EQ(qs(m.layout().active_tab), a);  // 메인은 제 시간대로

  // 멈추면 창도 멈춘다
  rot.noteEvent(QStringLiteral("cam1"));
  for (int i = 0; i < 29; ++i) rot.tick();
  EXPECT_EQ(moves.size(), 2);

  // 순환에서 뺀 탭을 띄운 창은 고정, 둘째 창은 그 탭을 건너뛴다
  shown = QStringList{e, d};
  moves.clear();
  for (int i = 0; i < 101; ++i) rot.tick();
  for (const auto& mv : moves) {
    EXPECT_NE(mv.first, e);
    EXPECT_NE(mv.second, e);
  }
  EXPECT_TRUE(shown.contains(e));
  EXPECT_FALSE(shown.contains(qs(m.layout().active_tab)));  // 메인과 창이 같은 탭을 띄우지 않는다
  EXPECT_FALSE(moves.isEmpty());
}

// 창 순환이 켜져 있으면 메인 순환도 분리 창에 떠 있는 탭을 건너뛴다(「분리된 창에 표시 중」 빈 화면으로 가지 않게)
TEST_F(RotationTest, MainSkipsTabsShownInWindowsWhenWindowsRotate) {
  layout::LayoutModel m;
  const QString a = m.addTab(QStringLiteral("A")), b = m.addTab(QStringLiteral("B")), c = m.addTab(QStringLiteral("C"));
  m.setTabDwell(a, 2);
  m.setTabDwell(b, 100);
  m.setTabDwell(c, 100);
  m.setActiveTab(a);
  m.setRotation(true, true);
  setRotateWindows(m, true);
  TabRotation rot(&m);
  rot.setWindows({[&] { return QStringList{b}; }, [](const QString&, const QString&) { return false; }});
  rot.tick();
  rot.tick();
  EXPECT_EQ(qs(m.layout().active_tab), c);
}

// ── 조립: LiveScreen 이 SSE event 를 순환에 알리고, 실제 분리 창(WindowManager)을 순환시킨다 ──

namespace {

class RotationScreenTest : public RotationTest {
 protected:
  void SetUp() override {
    RotationTest::SetUp();
    actions::registerDefaults(registry);
    a = model.addTab(QStringLiteral("A"));
    b = model.addTab(QStringLiteral("B"));
    c = model.addTab(QStringLiteral("C"));
    for (const QString& t : {a, b, c}) model.setTabDwell(t, 100);
    model.setActiveTab(a);
    windows = new monitors::WindowManager(
        &screens, &window, [](const QString& tab) { return monitors::TabContent{new QLabel(tab), tab}; }, &window);
    page = new LivePage(&model, [this](const QString& tab) { return new gridview::GridView(&model, tab, nullptr); },
                        [this](const QString& tab) { return windows->windowForTab(tab) != nullptr; });
    host.setWorkspacePage(Workspace::Live, page);
    screen = new LiveScreen({&session, &rest, &model, nullptr, &registry, &window, windows, nullptr, &host}, page, page);
  }

  net::RestClient rest;
  net::SessionManager session;
  layout::LayoutModel model;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host{&window, &registry};
  monitors::QtScreenSource screens;
  monitors::WindowManager* windows = nullptr;
  LivePage* page = nullptr;
  LiveScreen* screen = nullptr;
  QString a, b, c;
};

}  // namespace

TEST_F(RotationScreenTest, SseEventPausesRotation) {
  model.setGridSize(a, 1, 1);
  model.setCellCamera(a, 0, 0, QStringLiteral("cam1"));
  model.setRotation(true, true);
  net::SseEvent ev;
  ev.event = QStringLiteral("event");
  ev.data = json{{"id", "e1"}, {"camera_id", "cam1"}, {"type", "motion"}, {"severity", 1}, {"start_us", 1}};
  emit session.sseEvent(ev);
  EXPECT_TRUE(screen->rotation()->eventHeld());
  // 화면에 없는 카메라의 이벤트는 세지 않는다
  model.setRotation(false, true);
  model.setRotation(true, true);
  ev.data["camera_id"] = "cam9";
  emit session.sseEvent(ev);
  EXPECT_FALSE(screen->rotation()->eventHeld());
  // event 가 아닌 SSE 는 세지 않는다
  model.setRotation(false, true);
  model.setRotation(true, true);
  ev.event = QStringLiteral("camera_status");
  emit session.sseEvent(ev);
  EXPECT_FALSE(screen->rotation()->eventHeld());
}

TEST_F(RotationScreenTest, DetachedWindowShowsNextRotationTab) {
  ASSERT_FALSE(windows->detachTab(b).isEmpty());
  QWidget* w = windows->windowForTab(b);
  ASSERT_NE(w, nullptr);
  model.setTabDwell(b, 1);
  model.setRotation(true, true);
  setRotateWindows(model, true);
  screen->rotation()->tick();
  // 같은 창이 C 를 띄운다 — B 는 창에서 내려오고 창 제목 · 내용 · 기억(windows[])이 C 로
  EXPECT_EQ(windows->windowForTab(c), w);
  EXPECT_EQ(windows->windowForTab(b), nullptr);
  EXPECT_TRUE(w->windowTitle().startsWith(c));
  EXPECT_TRUE(test::waitFor([&] { return w->findChild<QLabel*>() && w->findChild<QLabel*>()->text() == c; }, 5000));
  EXPECT_EQ(windows->toJson()[0]["tab"], ss(c));
  EXPECT_EQ(qs(model.layout().active_tab), a);
}
