// 창 배치(S3) 와이어프레임 대조 시험 — MultiMonitor.dc.html 의 처음 상태(모니터 2/3 연결 · w2 주차장 · w3 야간 순찰 못 찾음)를
// 가짜 화면 목록 · 가짜 서버 저장소로 1440×900 에 띄워 grab 한 PNG 를 남기고(data/e2e/fidelity/s3-multimon*.png),
// DCLogic 핸들러(m.pick · pickMon3 · setNormal · setAlarm · toggleIdentify · toggleFull · askForget · cancelForget · doForget)
// 마다 같은 상태 전환을 확인한다.
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFontDatabase>
#include <QLabel>
#include <QPushButton>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QTest>
#include <QTimer>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "common/json_util.h"
#include "common/layout_remote.h"
#include "layout/layout_model.h"
#include "layout/layout_sync.h"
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
using monitors::ScreenRef;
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
  std::vector<ScreenRef> screens() const override {
    auto out = list;
    for (size_t i = 0; i < out.size(); ++i) out[i].index = static_cast<int>(i);
    return out;
  }
  int primary() const override { return 0; }
  void set(std::vector<ScreenRef> l) {
    list = std::move(l);
    emit changed();
  }
};

// 가짜 레이아웃 저장소 — 저장(put)은 바로 성공하거나(online) 오프라인으로 실패한다
class FakeRemote : public ILayoutRemote {
 public:
  json server = json{{"version", 0}};
  bool is_online = true;
  void fetch(std::function<void(LayoutRemoteResult)> done) override {
    QTimer::singleShot(0, this, [this, done] {
      LayoutRemoteResult r;
      r.status = is_online ? LayoutRemoteResult::Status::Ok : LayoutRemoteResult::Status::Offline;
      if (is_online) r.layout = server;
      done(r);
    });
  }
  void put(const json& layout, int64_t, std::function<void(LayoutRemoteResult)> done) override {
    QTimer::singleShot(0, this, [this, layout, done] {
      LayoutRemoteResult r;
      if (!is_online) {
        r.status = LayoutRemoteResult::Status::Offline;
      } else {
        const int64_t next = server.value("version", int64_t{0}) + 1;
        server = layout;
        server["version"] = next;
        r.status = LayoutRemoteResult::Status::Ok;
        r.layout = server;
      }
      done(r);
    });
  }
  bool online() const override { return is_online; }
  void setOnline(bool on) {
    is_online = on;
    emit onlineChanged(on);
  }
};

const ScreenRef kDell = ref("5CD2341KX", "DELL U2723QE", {0, 0, 2560, 1440});
const ScreenRef kLg = ref("106NTKF4A", "LG 27UL850", {2560, 180, 1920, 1080});
const ScreenRef kSamsung = ref("H4ZR600112", "Samsung S24", {2560, -900, 1920, 1080});

monitors::WindowSpec spec(const char* id, const QString& tab, const ScreenRef& screen, bool fullscreen) {
  monitors::WindowSpec w;
  w.id = id;
  w.tab = ss(tab);
  w.screen = screen;
  w.fullscreen = fullscreen;
  return w;
}

}  // namespace

class MultiMonitorFidelity : public ::testing::Test {
 protected:
  // 오프스크린 플랫폼은 시스템 글꼴을 모른다 — 비교 그림이 글자 상자가 되지 않게 Windows 글꼴을 앱 글꼴로 올린다(없으면 건너뜀)
  static void SetUpTestSuite() {
    const QString dir = qEnvironmentVariable("WINDIR", QStringLiteral("C:/Windows")) + QStringLiteral("/Fonts/");
    for (const char* f : {"malgun.ttf", "malgunbd.ttf", "segoeui.ttf", "segoeuib.ttf", "consola.ttf", "seguisym.ttf"})
      if (QFile::exists(dir + QLatin1StringView(f))) QFontDatabase::addApplicationFont(dir + QLatin1StringView(f));
  }

  void SetUp() override {
    const QString data = test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    registry.setActiveScopes({actions::Scope::Grid});
    screens.list = {kDell, kLg};
    a = model.addTab(QStringLiteral("정문 감시"));
    b = model.addTab(QStringLiteral("주차장"));
    c = model.addTab(QStringLiteral("야간 순찰"));
    model.setGridSize(b, 3, 3);
    model.setActiveTab(a);
    window.resize(1440, 900);
    window.move(100, 100);
    windows = std::make_unique<monitors::WindowManager>(&screens, &window, [](const QString& tab) {
      return monitors::TabContent{new QLabel(tab), tab};
    });
    windows->setDebounceMs(20);
    remote.server = layout::toJson(model.layout());  // 서버 판 = 지금 판(받아 와도 탭이 그대로)
    remote.server["version"] = 1;
    sync = std::make_unique<layout::LayoutSync>(&model, &remote, data + QStringLiteral("/layout.json"));
    sync->setDebounceMs(10);
    sync->start();
    screens::installMultimonitor({nullptr, nullptr, &model, sync.get(), &registry, &window, windows.get(), nullptr, &host});
    for (const actions::ActionDef& d : registry.all()) window.addAction(registry.action(d.id));
    window.show();
    window.activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(&window));
    // 캔버스 처음 상태: w2 = 모니터 2(시리얼 일치), w3 = 모니터 3(지금 없음 → 주 모니터 창 모드).
    // 오프스크린 플랫폼은 전체 화면 창을 자기 화면에 두므로 w2 는 창 모드로 둔다(모드 칸만 다르다).
    windows->restore(json::array({monitors::toJson(spec("w2", b, kLg, false)), monitors::toJson(spec("w3", c, kSamsung, true))}));
  }

  ArrangeScreen* open() {
    host.invoke(kArrangeId);
    return window.findChild<ArrangeScreen*>(QStringLiteral("S3"));
  }

  template <class T = QWidget>
  T* find(QWidget* s, const QString& name) {
    return s->findChild<T*>(name);
  }

  void saveShot(const QString& name) {
    const QString dir = QStringLiteral(NVR_SOURCE_DIR) + QStringLiteral("/data/e2e/fidelity");
    QDir().mkpath(dir);
    QApplication::processEvents();
    const QImage shot = window.grab().toImage();
    ASSERT_EQ(shot.size(), QSize(1440, 900));
    ASSERT_TRUE(shot.save(dir + QLatin1Char('/') + name));
  }

  FakeScreens screens;
  FakeRemote remote;
  layout::LayoutModel model;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host{&window, &registry};
  std::unique_ptr<monitors::WindowManager> windows;
  std::unique_ptr<layout::LayoutSync> sync;
  QString a, b, c;
};

TEST_F(MultiMonitorFidelity, GrabsCanvasInitialState) {
  ArrangeScreen* s = open();
  ASSERT_NE(s, nullptr);
  // 캔버스 처음 상태: 순환 켬(야간 순찰만 순환) · 알람 모니터 = 2 · 고른 모니터 = 1
  model.setRotation(true, true);
  model.setTabInRotation(b, false);
  s->selectMonitor(2);
  s->setAlarmRole(true);
  s->selectMonitor(1);
  // 저장 상태 "✓ 서버에 저장됨 HH:MM" — 위 변경이 저장되기를 기다린다
  ASSERT_TRUE(test::waitUntil([&] { return find<QLabel>(s, "S3-06-save")->text().startsWith(QStringLiteral("✓ 서버에 저장됨 ")); }, 10000))
      << find<QLabel>(s, "S3-06-save")->text().toStdString();
  EXPECT_EQ(s->alarmNumber(), 2);
  EXPECT_EQ(s->rows()->item(2, 1)->text(), QStringLiteral("탭 야간 순찰 · 1×1 · 순환"));
  EXPECT_EQ(s->rows()->item(1, 1)->text(), QStringLiteral("탭 주차장 · 3×3"));
  saveShot(QStringLiteral("s3-multimon.png"));
  ui::ThemeManager::instance().setTheme(ui::Theme::Light);
  saveShot(QStringLiteral("s3-multimon-light.png"));
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
}

// ── 핸들러별 상태 전환(캔버스 DCLogic) ─────────────────────────────

// m.pick — 모니터 상자를 누르면 sel 이 바뀌고 오른쪽 정보가 그 모니터로
TEST_F(MultiMonitorFidelity, PickMonitorShowsDetail) {
  ArrangeScreen* s = open();
  ASSERT_NE(s, nullptr);
  EXPECT_EQ(s->map()->selected(), 1);
  EXPECT_EQ(find<QLabel>(s, "S3-01-detail-state")->text(), QStringLiteral("● 연결됨 · 주 모니터"));
  EXPECT_EQ(find<QLabel>(s, "S3-01-detail-windows")->text(), QStringLiteral("메인 · w3 야간 순찰(옮겨 옴)"));
  QWidget* box2 = s->map()->box(2);
  ASSERT_NE(box2, nullptr);
  QTest::mouseClick(box2, Qt::LeftButton, {}, QPoint(box2->width() / 2, 6));
  EXPECT_EQ(s->map()->selected(), 2);
  EXPECT_EQ(find<QLabel>(s, "S3-01-detail-name")->text(), QStringLiteral("LG 27UL850"));
  EXPECT_EQ(find<QLabel>(s, "S3-01-detail-serial")->text(), QStringLiteral("106NTKF4A"));
  EXPECT_EQ(find<QLabel>(s, "S3-01-detail-res")->text(), QStringLiteral("1920×1080 @ (2560,180)"));
  // 키보드로도(Space)
  QWidget* box3 = s->map()->box(3);
  box3->setFocus();
  QTest::keyClick(box3, Qt::Key_Space);
  EXPECT_EQ(s->map()->selected(), 3);
}

// pickMon3 — 옮김 알림의 [자세히] = 없는 모니터 고르기
TEST_F(MultiMonitorFidelity, MovedBannerDetailPicksMissingMonitor) {
  ArrangeScreen* s = open();
  ASSERT_TRUE(find(s, "S3-04")->isVisible());
  EXPECT_EQ(find<QLabel>(s, "S3-04-text")->text(), QStringLiteral("⚠ 분리 창 1개를 주 모니터로 옮김"));
  EXPECT_EQ(find<QPushButton>(s, "S3-04-detail")->height(), 24);  // 작은 보조 버튼
  find<QPushButton>(s, "S3-04-detail")->click();
  EXPECT_EQ(s->map()->selected(), 3);
  EXPECT_EQ(find<QLabel>(s, "S3-01-detail-state")->text(), QStringLiteral("○ 연결 안 됨"));
  EXPECT_EQ(find<QLabel>(s, "S3-01-detail-res")->text(), QStringLiteral("1920×1080 · 마지막 위치 (2560,-900)"));
}

// setAlarm · setNormal — 한 대만 · 일반은 고른 모니터가 알람 모니터일 때만 푼다 · 연결 안 되면 주 창 팝업 안내
TEST_F(MultiMonitorFidelity, AlarmRoleOneMonitorAndFallback) {
  ArrangeScreen* s = open();
  auto* normal = find<QPushButton>(s, "S3-05-normal");
  auto* alarm = find<QPushButton>(s, "S3-05-alarm");
  EXPECT_TRUE(normal->isChecked());
  EXPECT_FALSE(alarm->isChecked());
  EXPECT_EQ(s->alarmNumber(), 0);

  s->selectMonitor(2);
  alarm->click();
  EXPECT_EQ(s->alarmNumber(), 2);
  EXPECT_TRUE(alarm->isChecked());
  EXPECT_FALSE(normal->isChecked());
  EXPECT_TRUE(s->map()->box(2)->property("alarm").toBool());
  EXPECT_TRUE(s->map()->box(2)->accessibleName().endsWith(QStringLiteral(" 알람 모니터")));
  ASSERT_TRUE(loadAlarmMonitor().has_value());  // 이 PC 의 client.ini
  EXPECT_EQ(loadAlarmMonitor()->serial, "106NTKF4A");
  EXPECT_FALSE(find(s, "S3-05-fallback")->isVisible());

  s->selectMonitor(1);  // 다른 모니터를 알람으로 → 앞 지정은 풀린다
  EXPECT_TRUE(normal->isChecked());
  alarm->click();
  EXPECT_EQ(s->alarmNumber(), 1);
  EXPECT_FALSE(s->map()->box(2)->property("alarm").toBool());

  s->selectMonitor(2);  // 알람 모니터가 아닌 모니터의 [일반] 은 아무것도 바꾸지 않는다
  normal->click();
  EXPECT_EQ(s->alarmNumber(), 1);
  EXPECT_TRUE(normal->isChecked());
  s->selectMonitor(1);
  normal->click();
  EXPECT_EQ(s->alarmNumber(), 0);
  EXPECT_FALSE(loadAlarmMonitor().has_value());

  // 알람 모니터(2)가 빠지면 기억만 하는 모니터로 남고 "주 창 팝업" 안내
  s->selectMonitor(2);
  alarm->click();
  screens.set({kDell});
  ASSERT_TRUE(test::waitUntil([&] { return s->map()->box(2) && !s->map()->box(2)->property("connected").toBool(); }, 10000));
  EXPECT_EQ(s->alarmNumber(), 2);
  s->selectMonitor(2);
  EXPECT_TRUE(alarm->isChecked());
  EXPECT_TRUE(find(s, "S3-05-fallback")->isVisible());
  EXPECT_EQ(find<QLabel>(s, "S3-05-fallback")->text(), QStringLiteral("⚠ 연결 안 됨 · 지금은 주 창 팝업으로 뜸"));
}

// toggleIdentify — 켜면 연결된 모니터 상자마다 큰 번호(연결 안 된 모니터는 없음), 끄면 사라진다
TEST_F(MultiMonitorFidelity, IdentifyToggles) {
  ArrangeScreen* s = open();
  auto* identify = find<QPushButton>(s, "S3-01-identify");
  EXPECT_FALSE(identify->icon().isNull());
  identify->click();
  EXPECT_TRUE(identify->isChecked());
  EXPECT_TRUE(find(s, "S3-01-1-no")->isVisible());
  EXPECT_TRUE(find(s, "S3-01-2-no")->isVisible());
  EXPECT_FALSE(find(s, "S3-01-3-no")->isVisible());
  EXPECT_NE(find(s, "S3-identify-1"), nullptr);
  EXPECT_EQ(find(s, "S3-identify-3"), nullptr);
  identify->click();
  EXPECT_FALSE(identify->isChecked());
  EXPECT_FALSE(find(s, "S3-01-1-no")->isVisible());
  EXPECT_TRUE(test::waitFor([&] { return find(s, "S3-identify-1") == nullptr; }));
}

// toggleFull — 보낸 뒤 전체 화면(✓) 켜고 끄기 · 탭 메뉴는 탭이 있는 모니터를 빼고 · 연결 안 됨은 흐림 + 툴팁
TEST_F(MultiMonitorFidelity, TabMenuFullscreenToggleAndItems) {
  ArrangeScreen* s = open();
  auto* full = find<QPushButton>(s, "S3-03-fullscreen");
  QLabel* mark = find<QLabel>(s, "S3-03-fullscreen-note");
  EXPECT_TRUE(full->isChecked());
  EXPECT_TRUE(mark->isVisible());
  full->click();
  EXPECT_FALSE(registry.action(kSendFullscreenId)->isChecked());
  EXPECT_FALSE(mark->isVisible());
  full->click();
  EXPECT_TRUE(registry.action(kSendFullscreenId)->isChecked());
  EXPECT_TRUE(mark->isVisible());

  EXPECT_EQ(find(s, "S3-03-send-1"), nullptr);  // 정문 감시는 모니터 1(메인 창)에 있다
  auto* send2 = find<QPushButton>(s, "S3-03-send-2");
  ASSERT_NE(send2, nullptr);
  EXPECT_TRUE(send2->isEnabled());
  EXPECT_TRUE(send2->toolTip().startsWith(QStringLiteral("다음 모니터로 (")));
  auto* send3 = find<QPushButton>(s, "S3-03-send-3");
  EXPECT_FALSE(send3->isEnabled());
  EXPECT_EQ(send3->toolTip(), QStringLiteral("모니터 3 연결 안 됨 — 연결되면 보낼 수 있습니다"));
  EXPECT_EQ(find<QLabel>(s, "S3-03-send-3-note")->text(), QStringLiteral("연결 안 됨"));
}

// askForget · cancelForget · doForget — 확인 줄 · 취소는 아무것도 바꾸지 않음 · 지우면 저장 상태 글자
TEST_F(MultiMonitorFidelity, ForgetConfirmCancelAndDo) {
  ArrangeScreen* s = open();
  EXPECT_FALSE(find(s, "S3-06-confirm")->isVisible());
  find<QPushButton>(s, "S3-06-forget")->click();
  ASSERT_TRUE(find(s, "S3-06-confirm")->isVisible());
  EXPECT_EQ(find(s, "S3-06-confirm")->findChildren<QLabel*>().front()->text(),
            QStringLiteral("⚠ 창 2개의 기억한 모니터를 지울까요?"));
  find<QPushButton>(s, "S3-06-cancel")->click();
  EXPECT_FALSE(find(s, "S3-06-confirm")->isVisible());
  EXPECT_EQ(windows->toJson()[0]["screen"]["serial"], "106NTKF4A");

  find<QPushButton>(s, "S3-06-forget")->click();
  find<QPushButton>(s, "S3-06-yes")->click();
  EXPECT_FALSE(find(s, "S3-06-confirm")->isVisible());
  ASSERT_TRUE(test::waitUntil([&] { return windows->toJson()[0]["screen"] == json::object(); }, 10000));
  ASSERT_TRUE(test::waitUntil([&] { return find<QLabel>(s, "S3-06-save")->text() == QStringLiteral("✓ 기억 지움 · 다음 실행부터"); },
                              10000))
      << find<QLabel>(s, "S3-06-save")->text().toStdString();
}

// 저장 실패 — "⚠ 저장 안 됨" + [다시 시도] → 다시 올라가면 "✓ 서버에 저장됨"
TEST_F(MultiMonitorFidelity, SaveFailureShowsWarningAndRetry) {
  ArrangeScreen* s = open();
  auto* save = find<QLabel>(s, "S3-06-save");
  auto* retry = find<QPushButton>(s, "S3-06-retry");
  EXPECT_FALSE(retry->isVisible());
  remote.is_online = false;
  model.setTabInRotation(b, false);
  ASSERT_TRUE(test::waitUntil([&] { return save->text() == QStringLiteral("⚠ 저장 안 됨 · 이 PC 에 임시 기억"); }, 15000))
      << save->text().toStdString();
  EXPECT_TRUE(save->property("warn").toBool());
  EXPECT_TRUE(retry->isVisible());
  remote.is_online = true;
  retry->click();
  ASSERT_TRUE(test::waitUntil([&] { return save->text().startsWith(QStringLiteral("✓ 서버에 저장됨")); }, 10000)) << save->text().toStdString();
  EXPECT_FALSE(retry->isVisible());
}

// 빈 상태 — 분리 창이 없으면 원인 + [새 창으로 분리], 누르면 분리되고 빈 상태가 사라진다
TEST_F(MultiMonitorFidelity, EmptyStateOffersDetach) {
  windows->reattach(b);
  windows->reattach(c);
  ArrangeScreen* s = open();
  ASSERT_TRUE(test::waitUntil([&] { return s->property("screenState").toString() == QStringLiteral("empty"); }, 10000));
  EXPECT_TRUE(find(s, "S3-02-empty")->isVisible());
  EXPECT_FALSE(find(s, "S3-06-forget")->isEnabled());
  EXPECT_FALSE(find(s, "S3-06-forget")->toolTip().isEmpty());
  find<QPushButton>(s, "S3-02-detach")->click();
  EXPECT_NE(windows->windowForTab(a), nullptr);
  ASSERT_TRUE(test::waitUntil([&] { return s->property("screenState").toString() == QStringLiteral("ready"); }, 10000));
  EXPECT_FALSE(find(s, "S3-02-empty")->isVisible());
}