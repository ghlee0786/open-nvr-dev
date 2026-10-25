// 창 배치(S3) 시험 — 모니터 번호(연결 + 기억만) · 이번 실행 결과 글자 · 탭 메뉴용 동작(새 창 · 모니터 N · 보낸 뒤 전체 화면)
// · 화면(의도 · 키로 열기 · 배치도 · 창 목록 · 끌어 옮기기 · 주 모니터로 옮긴 창 알림 · 기억 지우기 확인 · Esc).
#include <QAction>
#include <QElapsedTimer>
#include <QLabel>
#include <QPushButton>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QTest>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "common/json_util.h"
#include "layout/layout_model.h"
#include "monitors/window_manager.h"
#include "screens/installers.h"
#include "screens/multimonitor/arrange_logic.h"
#include "screens/multimonitor/arrange_screen.h"
#include "screens/multimonitor/monitor_map.h"
#include "screens/multimonitor/window_actions.h"
#include "screens/screen_host.h"
#include "support/qt_test_util.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::multimonitor;
using monitors::ScreenMatch;
using monitors::ScreenRef;
using monitors::WindowState;
using nlohmann::json;

namespace {

ScreenRef ref(std::string serial, std::string name, QRect g) {
  ScreenRef s;
  s.serial = std::move(serial);
  s.name = std::move(name);
  s.geometry = g;
  return s;
}

class FakeScreens : public monitors::ScreenSource {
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

const ScreenRef kDell = ref("5CD2341KX", "DELL U2723QE", {0, 0, 2560, 1440});
const ScreenRef kLg = ref("106NTKF4A", "LG 27UL850", {2560, 180, 1920, 1080});
const ScreenRef kSamsung = ref("H4ZR600112", "Samsung S24", {2560, -900, 1920, 1080});

WindowState state(const char* id, const ScreenRef& remembered) {
  WindowState w;
  w.spec.id = id;
  w.spec.tab = std::string("t-") + id;
  w.spec.screen = remembered;
  w.open = true;
  return w;
}

}  // namespace

// ── 위젯 없는 부분 ─────────────────────────────────────────────

TEST(ArrangeLogic, ConnectedThenRememberedMissingOnce) {
  const std::vector<ScreenRef> now = {kDell, kLg};
  std::vector<WindowState> wins = {state("w2", kLg), state("w3", kSamsung), state("w4", kSamsung), state("w5", {})};
  const auto items = monitorItems(now, 0, wins);
  ASSERT_EQ(items.size(), 3u);  // 같은 기억 화면은 하나, 빈 기억은 없음
  EXPECT_EQ(items[0].number, 1);
  EXPECT_TRUE(items[0].primary);
  EXPECT_TRUE(items[1].connected());
  EXPECT_EQ(items[1].screen, 1);
  EXPECT_FALSE(items[2].connected());
  EXPECT_EQ(items[2].ref.serial, "H4ZR600112");

  EXPECT_EQ(rememberedNumber(wins[0].spec, now, 0, items), 2);
  EXPECT_EQ(rememberedNumber(wins[1].spec, now, 0, items), 3);
  EXPECT_EQ(rememberedNumber(wins[3].spec, now, 0, items), 0);

  EXPECT_EQ(resolutionText(items[0]), QStringLiteral("2560×1440 @ (0,0)"));
  EXPECT_EQ(resolutionText(items[2]), QStringLiteral("1920×1080 · 마지막 위치 (2560,-900)"));
}

TEST(ArrangeLogic, ResultTextPerRestoreOutcome) {
  const std::vector<ScreenRef> now = {kDell, kLg};
  WindowState w = state("w2", kLg);
  EXPECT_EQ(resultText(w, now, 0).text, QStringLiteral("✓ 이번 실행에 분리"));
  w.restored = ScreenMatch::Serial;
  EXPECT_EQ(resultText(w, now, 0).text, QStringLiteral("✓ 시리얼 일치"));
  w.spec.screen = ref("", "LG 27UL850", {});
  EXPECT_EQ(resultText(w, now, 0).text, QStringLiteral("✓ 이름 일치"));
  w.spec.screen = ref("", "", kLg.geometry);
  EXPECT_EQ(resultText(w, now, 0).text, QStringLiteral("✓ 좌표 일치"));
  w.displaced = true;
  const ResultText moved = resultText(w, now, 0);
  EXPECT_EQ(moved.text, QStringLiteral("⚠ 못 찾음 → 주 모니터 · 창 모드"));
  EXPECT_FALSE(moved.ok);
  w.displaced = false;
  w.spec.screen = {};
  EXPECT_EQ(resultText(w, now, 0).text, QStringLiteral("✓ 기억 지움 · 다음 실행부터 주 모니터"));
}

// ── 화면 · 동작 ──────────────────────────────────────────────

class MultiMonitorTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();  // 시험마다 새 client.ini(보낸 뒤 전체 화면이 남는다)
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    registry.setActiveScopes({actions::Scope::Grid});  // 라이브 작업 공간
    screens.list = {kDell, kLg};
    a = model.addTab(QStringLiteral("정문 감시"));
    b = model.addTab(QStringLiteral("주차장"));
    model.setGridSize(b, 3, 3);
    model.setActiveTab(a);
    window.setGeometry(100, 100, 1440, 900);  // 1번(주) 모니터
    windows = std::make_unique<monitors::WindowManager>(&screens, &window, [](const QString& tab) {
      return monitors::TabContent{new QLabel(tab), tab};
    });
    windows->setDebounceMs(20);
    screens::installMultimonitor({nullptr, nullptr, &model, nullptr, &registry, &window, windows.get(), nullptr, &host});
    for (const actions::ActionDef& d : registry.all()) window.addAction(registry.action(d.id));
    window.show();
    window.activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(&window));
  }

  ArrangeScreen* open() {
    host.invoke(kArrangeId);
    return window.findChild<ArrangeScreen*>(QStringLiteral("S3"));
  }

  template <class T = QWidget>
  T* find(QWidget* s, const QString& name) {
    return s->findChild<T*>(name);
  }

  int windowScreen(const QString& tab) {
    QWidget* w = windows->windowForTab(tab);
    if (!w) return -1;
    for (size_t i = 0; i < screens.list.size(); ++i)
      if (screens.list[i].geometry.contains(w->frameGeometry().center())) return static_cast<int>(i);
    return -1;
  }

  // 디바운스 뒤 windowsChanged 로 화면이 다시 그려질 때까지 — 창 이동 · 크기 이벤트가 늦게 오면 디바운스(20 ms)가 다시
  // 걸리므로 고정 시간 대신 windowsChanged 가 디바운스의 다섯 배 동안 더 오지 않을 때까지 본다(부하로 늦으면 그만큼 기다린다).
  void settle() {
    QSignalSpy changed(windows.get(), &monitors::WindowManager::windowsChanged);
    QElapsedTimer quiet;
    quiet.start();
    qsizetype seen = 0;
    ASSERT_TRUE(test::waitUntil(
        [&] {
          if (changed.count() != seen) {
            seen = changed.count();
            quiet.restart();
          }
          return quiet.elapsed() >= 100;
        },
        10000));
  }

  FakeScreens screens;
  layout::LayoutModel model;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host{&window, &registry};
  std::unique_ptr<monitors::WindowManager> windows;
  QString a, b;
};

TEST_F(MultiMonitorTest, RegistersTabMenuActionsAndArrangeShortcut) {
  ASSERT_TRUE(host.hasIntent(kArrangeId));
  EXPECT_EQ(registry.key(kArrangeId), QKeySequence(QStringLiteral("Ctrl+Shift+W")));
  EXPECT_EQ(registry.key(kDetachNewId), QKeySequence(QStringLiteral("Ctrl+Shift+N")));
  for (int n = 1; n <= kSendSlots; ++n) ASSERT_NE(registry.action(sendActionId(n)), nullptr);
  EXPECT_TRUE(registry.conflicts().isEmpty());
  // 연결 상태 · 모니터 이름은 동작 속성으로
  EXPECT_TRUE(registry.action(sendActionId(2))->property("connected").toBool());
  EXPECT_EQ(registry.action(sendActionId(2))->property("monitorName").toString(), QStringLiteral("LG 27UL850"));
  EXPECT_FALSE(registry.action(sendActionId(3))->property("connected").toBool());

  QAction* full = registry.action(kSendFullscreenId);
  ASSERT_TRUE(full->isCheckable());
  EXPECT_TRUE(full->isChecked());  // 처음은 켜짐

  // 탭 = data(메뉴가 넣는다), 비면 활성 탭. 오프스크린 플랫폼은 전체 화면 창을 자기 화면에 두므로 위치는 창 모드로 본다.
  full->trigger();  // 끔
  EXPECT_FALSE(full->isChecked());
  QAction* send2 = registry.action(sendActionId(2));
  send2->setData(b);
  send2->trigger();
  EXPECT_EQ(windowScreen(b), 1);
  EXPECT_FALSE(windows->windowForTab(b)->isFullScreen());
  EXPECT_TRUE(send2->data().isNull());  // 한 번 쓰면 비운다

  full->trigger();  // 다시 켬
  registry.action(sendActionId(1))->setData(b);
  registry.action(sendActionId(1))->trigger();
  EXPECT_TRUE(windows->windowForTab(b)->isFullScreen());

  registry.action(kDetachNewId)->trigger();  // 활성 탭 → 메인 창 모니터
  EXPECT_EQ(windowScreen(a), 0);

  // 연결 안 된 모니터: 아무것도 하지 않는다
  QWidget* before = windows->windowForTab(b);
  registry.action(sendActionId(3))->setData(b);
  registry.action(sendActionId(3))->trigger();
  EXPECT_EQ(windows->windowForTab(b), before);
  EXPECT_TRUE(before->isFullScreen());

  // 모니터가 늘면 속성도 바뀐다
  screens.set({kDell, kLg, kSamsung});
  EXPECT_TRUE(registry.action(sendActionId(3))->property("connected").toBool());
}

TEST_F(MultiMonitorTest, OpensByIntentAndShortcutShowsMapAndRows) {
  QTest::keyClick(&window, Qt::Key_W, Qt::ControlModifier | Qt::ShiftModifier);
  ArrangeScreen* s = window.findChild<ArrangeScreen*>(QStringLiteral("S3"));
  ASSERT_NE(s, nullptr);
  EXPECT_TRUE(s->isVisible());
  EXPECT_EQ(s->width(), window.width());
  EXPECT_EQ(s->geometry().bottom(), window.rect().bottom());
  EXPECT_EQ(open(), s);  // 하나만
  EXPECT_EQ(window.findChildren<ArrangeScreen*>().size(), 1);

  EXPECT_EQ(find<QLabel>(s, "S3-head-monitors")->text(), QStringLiteral("모니터 2/2 연결"));
  EXPECT_EQ(find<QLabel>(s, "S3-head-windows")->text(), QStringLiteral("창 1"));
  ASSERT_NE(s->map()->box(1), nullptr);
  ASSERT_NE(s->map()->box(2), nullptr);
  EXPECT_TRUE(s->map()->box(1)->property("primary").toBool());
  EXPECT_NE(find(s, "S3-01-win-main"), nullptr);
  EXPECT_EQ(s->rows()->rowCount(), 1);  // 메인
  EXPECT_EQ(s->rows()->item(0, 0)->text(), QStringLiteral("메인"));
  EXPECT_FALSE(find(s, "S3-06-forget")->isEnabled());  // 지울 기억이 없다

  // 탭 메뉴(활성 탭)로 모니터 2 에 보내기
  EXPECT_EQ(find<QLabel>(s, "S3-03-tab")->text(), QStringLiteral("탭 오른쪽 클릭"));
  EXPECT_EQ(find(s, "S3-03")->accessibleName(), QStringLiteral("탭 메뉴 · 정문 감시"));
  find<QPushButton>(s, "S3-03-fullscreen")->click();  // 끔
  EXPECT_FALSE(registry.action(kSendFullscreenId)->isChecked());
  find<QPushButton>(s, "S3-03-send-2")->click();
  EXPECT_EQ(windowScreen(a), 1);
  ASSERT_TRUE(test::waitFor([&] { return find<QLabel>(s, "S3-head-windows")->text() == QStringLiteral("창 2"); }));
  ASSERT_EQ(s->rows()->rowCount(), 2);
  EXPECT_EQ(s->rows()->item(1, 1)->text(), QStringLiteral("탭 정문 감시 · 1×1"));
  EXPECT_EQ(s->rows()->item(1, 2)->text(), QStringLiteral("#2 LG 27UL850 · 106NTKF4A"));
  EXPECT_EQ(s->rows()->item(1, 3)->text(), QStringLiteral("창 모드"));
  EXPECT_EQ(s->rows()->item(1, 4)->text(), QStringLiteral("✓ 이번 실행에 분리"));
  EXPECT_EQ(s->map()->box(2)->property("windows").toInt(), 1);

  // 모니터를 고르면 오른쪽 정보
  s->selectMonitor(2);
  EXPECT_EQ(find<QLabel>(s, "S3-01-detail-serial")->text(), QStringLiteral("106NTKF4A"));
  EXPECT_EQ(find<QLabel>(s, "S3-01-detail-res")->text(), QStringLiteral("1920×1080 @ (2560,180)"));
  EXPECT_EQ(find<QLabel>(s, "S3-01-detail-state")->text(), QStringLiteral("● 연결됨"));

  // 식별: 실제 모니터마다 큰 번호 창
  find<QPushButton>(s, "S3-01-identify")->click();
  EXPECT_TRUE(find(s, "S3-01-1-no")->isVisible());
  QWidget* big = find(s, "S3-identify-2");
  ASSERT_NE(big, nullptr);
  EXPECT_TRUE(big->isWindow());
  EXPECT_TRUE(kLg.geometry.contains(big->geometry().center()));

  // Esc 로 닫는다(식별 창도 함께)
  QTest::keyClick(s, Qt::Key_Escape);
  ASSERT_TRUE(test::waitFor([&] { return window.findChild<ArrangeScreen*>() == nullptr; }));
}

TEST_F(MultiMonitorTest, DragWindowChipToAnotherMonitor) {
  // 창 상자를 잡기 전에 디바운스가 끝나야 한다 — 늦게 오는 windowsChanged 가 배치도를 다시 그리면 잡은 상자가 지워진다
  QSignalSpy changed(windows.get(), &monitors::WindowManager::windowsChanged);
  windows->sendTab(b, 1, false);
  ASSERT_TRUE(test::waitFor([&] { return changed.count() > 0; }));
  settle();
  ArrangeScreen* s = open();
  ASSERT_NE(s, nullptr);
  const QString id = qs(windows->windows()[0].spec.id);
  QWidget* chip = find(s, QStringLiteral("S3-01-win-") + id);
  ASSERT_NE(chip, nullptr);
  EXPECT_EQ(chip->parentWidget(), s->map()->box(2));
  // 합성 끌기: 누르기는 창 상자, 놓기는 모니터 상자(시험 드라이버와 같은 모양)
  QTest::mousePress(chip, Qt::LeftButton, {}, chip->rect().center());
  QWidget* target = s->map()->box(1);
  QTest::mouseRelease(target, Qt::LeftButton, {}, target->rect().center());
  EXPECT_EQ(windowScreen(b), 0);
  EXPECT_FALSE(windows->windowForTab(b)->isFullScreen());  // 모드는 그대로
  EXPECT_TRUE(test::waitFor([&] {
    QWidget* moved = find(s, QStringLiteral("S3-01-win-") + id);
    return moved && moved->parentWidget()->objectName() == QStringLiteral("S3-01-1");
  }));
}

TEST_F(MultiMonitorTest, MissingMonitorShowsDashedBoxBannerAndForgetConfirm) {
  monitors::WindowSpec gone;
  gone.id = "w3";
  gone.tab = ss(b);
  gone.screen = kSamsung;
  gone.fullscreen = true;
  windows->restore(json::array({monitors::toJson(gone)}));
  ArrangeScreen* s = open();
  ASSERT_NE(s, nullptr);
  EXPECT_EQ(find<QLabel>(s, "S3-head-monitors")->text(), QStringLiteral("모니터 2/3 연결"));
  QWidget* missing = s->map()->box(3);
  ASSERT_NE(missing, nullptr);
  EXPECT_FALSE(missing->property("connected").toBool());
  EXPECT_EQ(find(s, "S3-01-win-w3")->parentWidget()->objectName(), QStringLiteral("S3-01-1"));  // 주 모니터에 옮겨 와 있다
  EXPECT_TRUE(find(s, "S3-01-win-w3")->property("moved").toBool());

  ASSERT_TRUE(find(s, "S3-04")->isVisible());
  EXPECT_EQ(find<QLabel>(s, "S3-04-text")->text(), QStringLiteral("⚠ 분리 창 1개를 주 모니터로 옮김"));
  find<QPushButton>(s, "S3-04-detail")->click();
  EXPECT_EQ(s->map()->selected(), 3);
  EXPECT_EQ(find<QLabel>(s, "S3-01-detail-state")->text(), QStringLiteral("○ 연결 안 됨"));
  EXPECT_EQ(find<QLabel>(s, "S3-01-detail-windows")->text(), QStringLiteral("없음 (w3 은 주 모니터로)"));
  ASSERT_EQ(s->rows()->rowCount(), 2);
  EXPECT_EQ(s->rows()->item(1, 2)->text(), QStringLiteral("#3 Samsung S24 · H4ZR600112"));
  EXPECT_EQ(s->rows()->item(1, 3)->text(), QStringLiteral("전체 화면"));
  EXPECT_EQ(s->rows()->item(1, 4)->text(), QStringLiteral("⚠ 못 찾음 → 주 모니터 · 창 모드"));
  // 탭 메뉴: 연결 안 된 모니터는 흐림
  EXPECT_FALSE(find(s, "S3-03-send-3")->isEnabled());
  EXPECT_EQ(find<QLabel>(s, "S3-03-send-3-note")->text(), QStringLiteral("연결 안 됨"));

  // 기억 지우기 → 확인 → [취소] · Esc 는 확인 줄만 닫는다 → 다시 → [지우기]
  find<QPushButton>(s, "S3-06-forget")->click();
  ASSERT_TRUE(find(s, "S3-06-confirm")->isVisible());
  QTest::keyClick(s, Qt::Key_Escape);
  EXPECT_FALSE(find(s, "S3-06-confirm")->isVisible());
  EXPECT_TRUE(s->isVisible());
  find<QPushButton>(s, "S3-06-forget")->click();
  QSignalSpy changed(windows.get(), &monitors::WindowManager::windowsChanged);
  find<QPushButton>(s, "S3-06-yes")->click();
  // 디바운스 뒤 다시 적은 뒤에도 잊은 채여야 한다
  ASSERT_TRUE(test::waitUntil([&] { return changed.count() > 0; }, 10000));
  EXPECT_EQ(windows->toJson()[0]["screen"], json::object());
  EXPECT_FALSE(windows->toJson()[0]["fullscreen"].get<bool>());
  EXPECT_NE(windows->windowForTab(b), nullptr);  // 창은 그대로

  // 모니터가 돌아오면 다시 그린다
  s = open();
  screens.set({kDell, kLg, kSamsung});
  EXPECT_EQ(find<QLabel>(s, "S3-head-monitors")->text(), QStringLiteral("모니터 3/3 연결"));
}
