// src/monitors 시험 — resolveScreen 우선순위 · windows[] JSON 왕복 · 오프스크린 화면에서 분리 · 되붙임 · 복원 ·
// 가짜 화면 목록으로 ±1 순환과 모니터 빠짐/돌아옴
#include <QGuiApplication>
#include <QLabel>
#include <QPointer>
#include <QScreen>
#include <QWidget>
#include <gtest/gtest.h>

#include "common/json_util.h"
#include "monitors/screen_ref.h"
#include "monitors/screen_source.h"
#include "monitors/window_manager.h"
#include "support/qt_test_util.h"

using namespace nvr::client;
using namespace nvr::client::monitors;
using nvr::client::test::waitFor;
using nlohmann::json;

namespace {

ScreenRef ref(std::string serial, std::string name, int index, QRect g) {
  ScreenRef s;
  s.serial = std::move(serial);
  s.name = std::move(name);
  s.index = index;
  s.geometry = g;
  return s;
}

class FakeScreens : public ScreenSource {
 public:
  std::vector<ScreenRef> list;
  int prim = 0;
  std::vector<ScreenRef> screens() const override {
    auto out = list;
    for (size_t i = 0; i < out.size(); ++i) out[i].index = static_cast<int>(i);
    return out;
  }
  int primary() const override { return prim; }
  void set(std::vector<ScreenRef> l) {
    list = std::move(l);
    emit changed();
  }
};

TabContent content(const QString& tab) { return {new QLabel(tab), QStringLiteral("이름 ") + tab}; }

// 디바운스가 지나 windowsChanged 가 올 때까지
bool waitChanged(int& count) {
  const int before = count;
  return waitFor([&] { return count > before; }, 10000);
}

QScreen* primaryScreen() { return QGuiApplication::primaryScreen(); }

}  // namespace

// ── resolveScreen ──────────────────────────────────────────────

TEST(ResolveScreen, SerialWinsOverNameAndGeometry) {
  const std::vector<ScreenRef> now = {ref("AAA", "DELL", 0, {0, 0, 1920, 1080}), ref("BBB", "LG", 1, {1920, 0, 2560, 1440})};
  // 이름 · 좌표는 0번을 가리키지만 시리얼은 1번
  auto r = resolveScreen(ref("BBB", "DELL", 0, {0, 0, 1920, 1080}), now, 0);
  EXPECT_EQ(r.index, 1);
  EXPECT_EQ(r.match, ScreenMatch::Serial);
}

TEST(ResolveScreen, NameWhenNoSerial) {
  const std::vector<ScreenRef> now = {ref("", "DELL", 0, {0, 0, 1920, 1080}), ref("", "LG", 1, {1920, 0, 2560, 1440})};
  auto r = resolveScreen(ref("", "LG", 0, {0, 0, 1920, 1080}), now, 0);
  EXPECT_EQ(r.index, 1);
  EXPECT_EQ(r.match, ScreenMatch::Name);
  // 기억한 시리얼이 지금 목록에 없으면 이름으로
  r = resolveScreen(ref("GONE", "LG", 0, {}), now, 0);
  EXPECT_EQ(r.index, 1);
  EXPECT_EQ(r.match, ScreenMatch::Name);
}

TEST(ResolveScreen, SameNameTwiceUsesIndexThenGeometry) {
  const std::vector<ScreenRef> now = {ref("", "PRIMARY", 0, {0, 0, 1920, 1080}), ref("", "DELL", 1, {1920, 0, 1920, 1080}),
                                      ref("", "DELL", 2, {3840, 0, 1920, 1080})};
  auto r = resolveScreen(ref("", "DELL", 2, {}), now, 0);
  EXPECT_EQ(r.index, 2);
  EXPECT_EQ(r.match, ScreenMatch::Name);
  // index 가 이름 후보가 아니면(0번은 다른 이름) 좌표가 가까운 쪽
  r = resolveScreen(ref("", "DELL", 0, {1900, 10, 1920, 1080}), now, 0);
  EXPECT_EQ(r.index, 1);
  r = resolveScreen(ref("", "DELL", 7, {3800, 0, 1920, 1080}), now, 0);
  EXPECT_EQ(r.index, 2);
}

TEST(ResolveScreen, GeometryOnly) {
  const std::vector<ScreenRef> now = {ref("A", "X", 0, {0, 0, 1920, 1080}), ref("B", "Y", 1, {1920, 0, 2560, 1440})};
  auto r = resolveScreen(ref("", "", -1, {1920, 0, 2560, 1440}), now, 0);
  EXPECT_EQ(r.index, 1);
  EXPECT_EQ(r.match, ScreenMatch::Geometry);
}

// 알람 모니터(S3-05) — 동형 모니터가 흔한 관제석에서 엉뚱한 화면으로 가지 않게, 양쪽 시리얼이 다르면 연결 안 됨
TEST(FindAssignedScreen, DifferentSerialIsNotTheAssignedMonitor) {
  const QRect g(1920, 0, 1920, 1080);
  const ScreenRef main = ref("M", "MAIN", 0, {0, 0, 1920, 1080});
  const ScreenRef want = ref("A", "DELL", -1, g);
  EXPECT_EQ(findAssignedScreen(want, {main, ref("A", "DELL", 1, {-1920, 0, 1920, 1080})}), 1);  // 시리얼이 같으면 자리가 바뀌어도
  EXPECT_EQ(findAssignedScreen(want, {main, ref("B", "DELL", 1, {5000, 0, 800, 600})}), std::nullopt);  // 같은 모델, 다른 시리얼
  EXPECT_EQ(findAssignedScreen(want, {main, ref("B", "LG", 1, g)}), std::nullopt);                      // 같은 좌표, 다른 시리얼
  EXPECT_EQ(findAssignedScreen(want, {main, ref("B", "DELL", 1, g), ref("", "DELL", 2, {3840, 0, 1920, 1080})}), 2);  // 시리얼 모르는 같은 모델
  EXPECT_EQ(findAssignedScreen(want, {main, ref("", "LG", 1, g)}), 1);       // 시리얼을 모르면 좌표
  EXPECT_EQ(findAssignedScreen(ref("", "DELL", -1, {}), {main, ref("B", "DELL", 1, g)}), 1);  // 기억에 시리얼이 없으면 이름
  EXPECT_EQ(findAssignedScreen(want, {main}), std::nullopt);  // 주 모니터로 물러서지 않는다
  EXPECT_EQ(findAssignedScreen(want, {}), std::nullopt);
  // S3-04 창 복원의 순서는 그대로 — 시리얼이 달라도 이름으로 찾는다
  EXPECT_EQ(resolveScreen(want, {main, ref("B", "DELL", 1, g)}, 0).match, ScreenMatch::Name);
}

TEST(ResolveScreen, NothingMatchesFallsBackToPrimary) {
  const std::vector<ScreenRef> now = {ref("A", "X", 0, {0, 0, 1920, 1080}), ref("B", "Y", 1, {-1920, 0, 1920, 1080})};
  auto r = resolveScreen(ref("C", "Z", 0, {5000, 0, 800, 600}), now, 1);
  EXPECT_EQ(r.index, 1);
  EXPECT_EQ(r.match, ScreenMatch::Primary);
  // 비어 있는 기억(빈 문자열은 맞추지 않음)
  r = resolveScreen(ScreenRef{}, {ref("", "", 0, {0, 0, 10, 10})}, 0);
  EXPECT_EQ(r.index, 0);
  EXPECT_EQ(r.match, ScreenMatch::Primary);
  EXPECT_EQ(resolveScreen(ScreenRef{}, {}, 0).index, -1);
}

// ── JSON ───────────────────────────────────────────────────────

TEST(WindowSpecJson, R11RoundTripKeepsUnknownKeys) {
  const json in = json::parse(R"([
    {"id":"w2","kind":"tab","tab":"t3",
     "screen":{"serial":"5CD1234","name":"DELL U2723QE","index":1,"geometry":[1920,0,2560,1440],"dpr":1.5},
     "fullscreen":true,"future":{"a":1}},
    {"id":"w3","kind":"tab","tab":"t4","screen":{"name":"LG"},"fullscreen":false,"rect":[100,50,800,600]},
    {"id":"w4","kind":"panel","panel":"alarms","screen":{"index":0},"fullscreen":false}
  ])");
  json out = json::array();
  for (const json& j : in) out.push_back(toJson(windowSpecFromJson(j)));
  EXPECT_EQ(out, in);

  const WindowSpec s = windowSpecFromJson(in[1]);
  EXPECT_EQ(s.tab, "t4");
  ASSERT_TRUE(s.rect.has_value());
  EXPECT_EQ(*s.rect, QRect(100, 50, 800, 600));
  EXPECT_FALSE(windowSpecFromJson(in[0]).rect.has_value());
  EXPECT_EQ(windowSpecFromJson(toJson(s)), s);
}

TEST(WindowSpecJson, MalformedValuesBecomeDefaults) {
  const WindowSpec s = windowSpecFromJson(json::parse(R"({"id":5,"screen":{"index":"x","geometry":[1,2]},"fullscreen":"y","rect":"z"})"));
  EXPECT_EQ(s.id, "");
  EXPECT_EQ(s.kind, "tab");
  EXPECT_EQ(s.screen.index, -1);
  EXPECT_TRUE(s.screen.geometry.isNull());
  EXPECT_FALSE(s.fullscreen);
  EXPECT_FALSE(s.rect.has_value());
  EXPECT_EQ(windowSpecFromJson(json("nope")), WindowSpec{});
}

// ── WindowManager(오프스크린 실제 화면) ────────────────────────

class WindowManagerTest : public ::testing::Test {
 protected:
  QtScreenSource screens;
  QWidget main;
  WindowManager mgr{&screens, &main, content};
  int changed = 0;
  QStringList reattached;

  void SetUp() override {
    main.setGeometry(primaryScreen()->geometry().adjusted(10, 10, -10, -10));
    QObject::connect(&mgr, &WindowManager::windowsChanged, [this] { ++changed; });
    QObject::connect(&mgr, &WindowManager::tabReattached, [this](const QString& t) { reattached << t; });
  }
};

TEST_F(WindowManagerTest, DetachCreatesWindowAndReportsSpec) {
  const QString id = mgr.detachTab(QStringLiteral("t1"), +1);
  EXPECT_TRUE(id.startsWith('w'));
  QWidget* w = mgr.windowForTab(QStringLiteral("t1"));
  ASSERT_NE(w, nullptr);
  EXPECT_TRUE(w->isWindow());
  EXPECT_TRUE(w->isVisible());
  EXPECT_EQ(w->windowTitle(), QStringLiteral("이름 t1 — Open NVR"));
  ASSERT_NE(w->findChild<QLabel*>(), nullptr);

  ASSERT_TRUE(waitChanged(changed));
  const json j = mgr.toJson();
  ASSERT_EQ(j.size(), 1u);
  EXPECT_EQ(j[0]["id"], ss(id));
  EXPECT_EQ(j[0]["kind"], "tab");
  EXPECT_EQ(j[0]["tab"], "t1");
  EXPECT_EQ(j[0]["fullscreen"], false);
  EXPECT_EQ(screenRefFromJson(j[0]["screen"]), describe(primaryScreen()));  // 화면이 하나 → 같은 화면
  EXPECT_TRUE(primaryScreen()->geometry().contains(w->geometry()));
  ASSERT_TRUE(j[0].contains("rect"));

  // 다시 분리하면 새 창이 아니라 같은 창을 옮긴다
  EXPECT_EQ(mgr.detachTab(QStringLiteral("t1"), -1), id);
  EXPECT_EQ(mgr.windowForTab(QStringLiteral("t1")), w);
  EXPECT_EQ(mgr.toJson().size(), 1u);
}

TEST_F(WindowManagerTest, ReattachAndCloseEmitTabReattached) {
  mgr.detachTab(QStringLiteral("t1"));
  mgr.detachTab(QStringLiteral("t2"));
  QPointer<QWidget> w1 = mgr.windowForTab(QStringLiteral("t1"));
  QPointer<QWidget> w2 = mgr.windowForTab(QStringLiteral("t2"));
  ASSERT_TRUE(w1 && w2);

  mgr.reattach(QStringLiteral("t1"));
  EXPECT_EQ(reattached, QStringList{QStringLiteral("t1")});
  EXPECT_EQ(mgr.windowForTab(QStringLiteral("t1")), nullptr);
  EXPECT_TRUE(waitFor([&] { return w1.isNull(); }));

  w2->close();  // 사용자가 창을 닫음
  EXPECT_EQ(reattached, (QStringList{QStringLiteral("t1"), QStringLiteral("t2")}));
  EXPECT_TRUE(waitFor([&] { return w2.isNull(); }));
  ASSERT_TRUE(waitChanged(changed));
  EXPECT_EQ(mgr.toJson(), json::array());
}

TEST_F(WindowManagerTest, RestoreReopensSameScreenSizeAndFullscreen) {
  const QRect g = primaryScreen()->geometry();
  WindowSpec a;
  a.id = "w10";
  a.tab = "t1";
  a.screen = describe(primaryScreen());
  a.rect = QRect(g.x() + 20, g.y() + 30, 400, 300);
  WindowSpec b = a;
  b.id = "w11";
  b.tab = "t2";
  b.fullscreen = true;
  b.rect.reset();
  WindowSpec panel;
  panel.id = "w12";
  panel.kind = "panel";
  panel.extra = {{"panel", "alarms"}};
  const json in = json::array({toJson(a), toJson(b), toJson(panel)});

  mgr.restore(in);
  QWidget* wa = mgr.windowForTab(QStringLiteral("t1"));
  QWidget* wb = mgr.windowForTab(QStringLiteral("t2"));
  ASSERT_TRUE(wa && wb);
  EXPECT_EQ(wa->geometry(), *a.rect);
  EXPECT_FALSE(wa->isFullScreen());
  EXPECT_TRUE(wb->isFullScreen());
  EXPECT_EQ(mgr.toJson(), in);
  ASSERT_TRUE(waitChanged(changed));
  EXPECT_EQ(mgr.toJson(), in);

  // 다시 restore 하면 열린 창은 먼저 되붙는다
  mgr.restore(json::array());
  EXPECT_EQ(reattached.size(), 2);
  EXPECT_EQ(mgr.windowForTab(QStringLiteral("t1")), nullptr);
}

TEST_F(WindowManagerTest, MissingMonitorOpensOnPrimaryButRemembersOriginal) {
  WindowSpec s;
  s.id = "w5";
  s.tab = "t1";
  s.screen = ref("NOPE", "없는 모니터", 3, {9000, 0, 1920, 1080});
  s.fullscreen = true;
  const json in = json::array({toJson(s)});

  mgr.restore(in);
  QWidget* w = mgr.windowForTab(QStringLiteral("t1"));
  ASSERT_NE(w, nullptr);
  EXPECT_FALSE(w->isFullScreen());  // 주 모니터에는 창 모드로
  EXPECT_TRUE(primaryScreen()->geometry().contains(w->frameGeometry().center()));
  ASSERT_TRUE(waitChanged(changed));
  EXPECT_EQ(mgr.toJson(), in);  // 원래 screen · fullscreen 그대로
}

TEST_F(WindowManagerTest, FactoryWithoutWidgetOpensNothing) {
  WindowManager m(&screens, &main, [](const QString&) { return TabContent{}; });
  EXPECT_EQ(m.detachTab(QStringLiteral("gone")), QString());
  EXPECT_EQ(m.toJson(), json::array());
}

// ── 가짜 화면 목록 ────────────────────────────────────────────

class FakeScreensTest : public ::testing::Test {
 protected:
  FakeScreens screens;
  QWidget main;
  std::unique_ptr<WindowManager> mgr;
  int changed = 0;

  void SetUp() override {
    screens.list = {ref("S0", "LEFT", 0, {0, 0, 1920, 1080}), ref("S1", "MID", 1, {1920, 0, 1920, 1080}),
                    ref("S2", "RIGHT", 2, {3840, 0, 2560, 1440})};
    screens.prim = 0;
    main.setGeometry(2000, 100, 1600, 900);  // 메인 창은 1번 화면
    mgr = std::make_unique<WindowManager>(&screens, &main, content);
    QObject::connect(mgr.get(), &WindowManager::windowsChanged, [this] { ++changed; });
  }

  int specScreen(const QString& tab) {
    for (const json& j : mgr->toJson())
      if (j.value("tab", "") == ss(tab)) return screenRefFromJson(j["screen"]).index;
    return -100;
  }
  int windowScreen(const QString& tab) {
    const QPoint c = mgr->windowForTab(tab)->frameGeometry().center();
    for (const ScreenRef& s : screens.screens())
      if (s.geometry.contains(c)) return s.index;
    return -1;
  }
};

TEST_F(FakeScreensTest, DetachCyclesThroughScreensPlusMinusOne) {
  const QString t = QStringLiteral("t1");
  mgr->detachTab(t, +1);  // 메인(1) 의 다음 = 2
  EXPECT_EQ(windowScreen(t), 2);
  ASSERT_TRUE(waitChanged(changed));
  EXPECT_EQ(specScreen(t), 2);

  mgr->detachTab(t, +1);  // 창(2) 의 다음 = 0(순환)
  EXPECT_EQ(windowScreen(t), 0);
  ASSERT_TRUE(waitChanged(changed));
  EXPECT_EQ(specScreen(t), 0);

  mgr->detachTab(t, -1);  // 창(0) 의 이전 = 2(순환)
  EXPECT_EQ(windowScreen(t), 2);
  ASSERT_TRUE(waitChanged(changed));
  EXPECT_EQ(specScreen(t), 2);

  mgr->detachTab(QStringLiteral("t2"), -1);  // 새 창: 메인(1) 의 이전 = 0
  EXPECT_EQ(windowScreen(QStringLiteral("t2")), 0);
}

TEST_F(FakeScreensTest, RemovedScreenMovesToPrimaryAndAddedScreenBringsBack) {
  const QString t = QStringLiteral("t1");
  mgr->detachTab(t, +1);
  ASSERT_TRUE(waitChanged(changed));
  const json before = mgr->toJson();
  const QRect geom = mgr->windowForTab(t)->geometry();

  const ScreenRef right = screens.list[2];
  screens.set({screens.list[0], screens.list[1]});  // 오른쪽 모니터 빠짐
  EXPECT_EQ(windowScreen(t), 0);
  ASSERT_TRUE(waitChanged(changed));
  EXPECT_EQ(mgr->toJson(), before);  // 원래 화면 기억

  screens.set({screens.list[0], screens.list[1], right});  // 돌아옴
  EXPECT_EQ(windowScreen(t), 2);
  EXPECT_EQ(mgr->windowForTab(t)->geometry(), geom);
  ASSERT_TRUE(waitChanged(changed));
  EXPECT_EQ(mgr->toJson(), before);
}

TEST_F(FakeScreensTest, RestoreFindsScreenBySerialAfterReorder) {
  WindowSpec s;
  s.id = "w1";
  s.tab = "t1";
  s.screen = ref("S2", "RIGHT", 2, {3840, 0, 2560, 1440});
  s.rect = QRect(3840 + 100, 50, 800, 600);
  // 다른 PC: 같은 모니터가 0번 · 다른 좌표
  screens.list = {ref("S2", "RIGHT", 0, {0, 0, 2560, 1440}), ref("S0", "LEFT", 1, {2560, 0, 1920, 1080})};
  mgr->restore(json::array({toJson(s)}));
  EXPECT_EQ(mgr->windowForTab(QStringLiteral("t1"))->geometry(), QRect(100, 50, 800, 600));  // 화면 안 같은 자리
}

TEST_F(FakeScreensTest, SendTabPutsWindowOnGivenScreenAndMode) {
  const QString t = QStringLiteral("t1");
  EXPECT_TRUE(mgr->sendTab(t, 5, false).isEmpty());  // 없는 화면
  EXPECT_EQ(mgr->windowForTab(t), nullptr);

  const QString id = mgr->sendTab(t, 2, false);  // 새로 분리
  ASSERT_FALSE(id.isEmpty());
  ASSERT_TRUE(waitChanged(changed));
  auto w = mgr->windows();
  ASSERT_EQ(w.size(), 1u);
  EXPECT_EQ(qs(w[0].spec.id), id);
  EXPECT_TRUE(w[0].open);
  EXPECT_EQ(w[0].screen, 2);
  EXPECT_FALSE(w[0].fullscreen);
  EXPECT_FALSE(w[0].restored.has_value());  // 이번 실행에 분리
  EXPECT_EQ(specScreen(t), 2);

  EXPECT_EQ(mgr->sendTab(t, 0, false), id);  // 이미 분리된 창은 옮긴다
  ASSERT_TRUE(waitChanged(changed));
  EXPECT_EQ(mgr->windows()[0].screen, 0);
  EXPECT_EQ(specScreen(t), 0);

  // 전체 화면으로 보내기(오프스크린 플랫폼은 전체 화면 창을 자기 화면에 두므로 위치는 보지 않는다)
  EXPECT_EQ(mgr->sendTab(t, 1, true), id);
  EXPECT_TRUE(mgr->windowForTab(t)->isFullScreen());
  EXPECT_TRUE(mgr->windows()[0].fullscreen);
}

TEST_F(FakeScreensTest, DetachStepZeroOpensOnMainWindowScreen) {
  mgr->detachTab(QStringLiteral("t1"), 0);
  EXPECT_EQ(windowScreen(QStringLiteral("t1")), 1);  // 메인 창 화면
}

TEST_F(FakeScreensTest, ForgetScreensKeepsWindowsButNextRestoreUsesPrimary) {
  const QString t = QStringLiteral("t1");
  mgr->sendTab(t, 2, false);
  ASSERT_TRUE(waitChanged(changed));
  EXPECT_TRUE(mgr->toJson()[0].contains("rect"));
  mgr->forgetScreens();
  ASSERT_TRUE(waitChanged(changed));
  const json forgotten = mgr->toJson();
  ASSERT_EQ(forgotten.size(), 1u);
  EXPECT_EQ(forgotten[0]["screen"], json::object());
  EXPECT_FALSE(forgotten[0].contains("rect"));
  EXPECT_FALSE(forgotten[0]["fullscreen"].get<bool>());
  EXPECT_EQ(windowScreen(t), 2);  // 지금 창은 그대로

  // 다른 창이 움직여 디바운스가 다시 돌아도 지운 기억을 지금 자리로 다시 적지 않는다
  mgr->sendTab(QStringLiteral("t2"), 1, false);
  ASSERT_TRUE(waitChanged(changed));
  EXPECT_EQ(mgr->toJson()[0]["screen"], json::object());

  // 다음 실행: 주 모니터 · 창 모드, 결과는 "못 찾음"
  WindowManager next(&screens, &main, content);
  next.restore(forgotten);
  auto w = next.windows();
  ASSERT_EQ(w.size(), 1u);
  EXPECT_EQ(w[0].screen, 0);
  EXPECT_FALSE(w[0].fullscreen);
  EXPECT_TRUE(w[0].displaced);
  ASSERT_TRUE(w[0].restored.has_value());
  EXPECT_EQ(*w[0].restored, ScreenMatch::Primary);

  // 사용자가 다시 보내면 그 화면을 기억한다
  mgr->sendTab(t, 1, false);
  ASSERT_TRUE(waitChanged(changed));
  EXPECT_EQ(specScreen(t), 1);
}

TEST_F(FakeScreensTest, WindowsReportRestoreMatch) {
  WindowSpec a;
  a.id = "w1";
  a.tab = "t1";
  a.screen = ref("S2", "RIGHT", 2, {3840, 0, 2560, 1440});
  WindowSpec b = a;
  b.id = "w2";
  b.tab = "t2";
  b.screen = ref("GONE", "MISSING", 3, {6400, 0, 1920, 1080});
  mgr->restore(json::array({toJson(a), toJson(b)}));
  auto w = mgr->windows();
  ASSERT_EQ(w.size(), 2u);
  EXPECT_EQ(*w[0].restored, ScreenMatch::Serial);
  EXPECT_FALSE(w[0].displaced);
  EXPECT_EQ(w[0].screen, 2);
  EXPECT_EQ(*w[1].restored, ScreenMatch::Primary);
  EXPECT_TRUE(w[1].displaced);
  EXPECT_EQ(w[1].screen, 0);
  EXPECT_EQ(w[1].spec.screen.serial, "GONE");  // 기억은 그대로
  EXPECT_EQ(mgr->screenSource(), &screens);
}
