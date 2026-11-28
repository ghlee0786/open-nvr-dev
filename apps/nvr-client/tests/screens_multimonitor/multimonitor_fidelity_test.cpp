// 창 배치(S3) 와이어프레임 대조 시험 — MultiMonitor.dc.html 의 처음 상태(모니터 2/3 연결 · w2 주차장 · w3 야간 순찰 못 찾음)를
// 가짜 화면 목록 · 가짜 서버 저장소로 1440×900 에 띄워 grab 한 PNG 를 남기고(data/e2e/fidelity/s3-multimon*.png),
// DCLogic 핸들러(m.pick · pickMon3 · setNormal · setAlarm · toggleIdentify · toggleFull · askForget · cancelForget · doForget ·
// 닫기 · 탭 메뉴 링크)마다 같은 상태 전환을 확인한다. SB7(분리 → 재시작 복원 → 모니터 없음 → 돌아옴)도 여기서 돈다.
#include <QAccessible>
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QHeaderView>
#include <QTableView>
#include <QElapsedTimer>
#include <QFile>
#include <QFontDatabase>
#include <QPointer>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QTest>
#include <QTimer>
#include <QWindow>
#include <gtest/gtest.h>
// 창 시스템 알림(QPA) — 시험 대상이 Qt6::GuiPrivate 를 받지 않아 설치된 Qt 의 판 폴더에서 찾는다
#if __has_include(<qpa/qwindowsysteminterface.h>)
#include <qpa/qwindowsysteminterface.h>
#else
#include <QtGui/6.8.3/QtGui/qpa/qwindowsysteminterface.h>
#endif

#include "actions/action_registry.h"
#include "common/json_util.h"
#include "common/layout_remote.h"
#include "common/paths.h"
#include "layout/layout_model.h"
#include "layout/layout_sync.h"
#include "monitors/window_manager.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/alarm/alarm_console.h"
#include "screens/installers.h"
#include "screens/multimonitor/arrange_logic.h"
#include "screens/multimonitor/arrange_screen.h"
#include "screens/multimonitor/monitor_map.h"
#include "screens/multimonitor/status_glyph.h"
#include "screens/multimonitor/window_actions.h"
#include "ui/metrics.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/app_bar.h"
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
  json conflict;  // 있으면 다음 put 은 409 와 함께 이 판을 준다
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
      } else if (!conflict.is_null()) {
        r.status = LayoutRemoteResult::Status::Conflict;
        r.layout = server = std::exchange(conflict, json());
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

// 오프스크린 플랫폼은 전체 화면 · 최대화 창을 자기 화면(0,0 800×600)으로 옮긴다 — 실제 Windows 처럼
// 전체 화면 = 그 창이 있던 (가짜) 모니터 전체, 최대화 = 그때 크기(작업 영역)로 되돌려 둔다. 창 상태(isFullScreen ·
// isMaximized)는 플랫폼 상태 그대로 두고 자리만 바로잡는다.
class WindowStateEmulator : public QObject {
 public:
  explicit WindowStateEmulator(const FakeScreens* screens) : screens_(screens) { qApp->installEventFilter(this); }
  ~WindowStateEmulator() override { qApp->removeEventFilter(this); }

  bool eventFilter(QObject* o, QEvent* e) override {
    auto* w = qobject_cast<QWidget*>(o);
    if (!w || !w->isWindow()) return false;
    if (e->type() == QEvent::WindowStateChange) {
      if (w->windowState() & (Qt::WindowFullScreen | Qt::WindowMaximized)) {
        if (!targets_.contains(w)) {
          targets_.insert(w, target(w));
          connect(w, &QObject::destroyed, this, [this, w] { targets_.remove(w); });
        }
      } else {
        targets_.remove(w);
      }
    }
    if (targets_.contains(w) && (e->type() == QEvent::Move || e->type() == QEvent::Resize ||
                                 e->type() == QEvent::WindowStateChange || e->type() == QEvent::Show)) {
      QPointer<QWidget> guard(w);
      QTimer::singleShot(0, this, [this, guard] {
        if (!guard || !targets_.contains(guard)) return;
        if (!(guard->windowState() & (Qt::WindowFullScreen | Qt::WindowMaximized))) {
          targets_.remove(guard);
          return;
        }
        // QWidget::setGeometry 는 전체 화면 · 최대화 상태를 풀고, 오프스크린 플랫폼 창은 그 상태에서 자리를 바꾸지 않는다 —
        // 실제 플랫폼처럼 "창이 그 자리로 옮겨졌다" 는 창 시스템 알림을 보낸다
        if (guard->geometry() != targets_.value(guard) && guard->windowHandle())
          QWindowSystemInterface::handleGeometryChange<QWindowSystemInterface::SynchronousDelivery>(guard->windowHandle(),
                                                                                                  targets_.value(guard));
      });
    }
    return false;
  }

 private:
  QRect target(QWidget* w) const {
    if (w->windowState() & Qt::WindowFullScreen)
      for (const ScreenRef& r : screens_->screens())
        if (r.geometry.contains(w->geometry().center())) return r.geometry;
    return w->geometry();
  }
  const FakeScreens* screens_;
  QHash<QWidget*, QRect> targets_;
};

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
    emulator = std::make_unique<WindowStateEmulator>(&screens);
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
    // 캔버스 처음 상태: w2 = 모니터 2 전체 화면(시리얼 일치), w3 = 모니터 3 전체 화면(지금 없음 → 주 모니터 창 모드).
    windows->restore(json::array({monitors::toJson(spec("w2", b, kLg, true)), monitors::toJson(spec("w3", c, kSamsung, true))}));
    // 전체 화면 w2 가 모니터 2 자리에 있고 창 관리자가 그 자리를 기억할 때까지
    ASSERT_TRUE(test::waitUntil(
        [&] {
          QWidget* w2 = windows->windowForTab(b);
          const json now = windows->toJson();
          return w2 && w2->isFullScreen() && kLg.geometry.contains(w2->geometry().center()) && now.size() == 2 &&
                 now[0]["screen"]["serial"] == "106NTKF4A" && now[0].value("fullscreen", false);
        },
        10000))
        << windows->toJson().dump();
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
  std::unique_ptr<WindowStateEmulator> emulator;  // 마지막에 두어 가장 먼저 지운다
  QString a, b, c;
};

TEST_F(MultiMonitorFidelity, GrabsCanvasInitialState) {
  // 메인 창 = 최대화(캔버스 모드 열 "최대화") — 작업 영역 1440×900 으로 본다
  window.showMaximized();
  ASSERT_TRUE(test::waitUntil([&] { return window.isMaximized() && window.size() == QSize(1440, 900); }, 10000))
      << window.width() << "x" << window.height();
  // AppBar 위치 표시 — 앱이 사이트 이름을 위치로 둔 상태(캔버스 AppBar 기본 crumb "관제센터 A")
  window.appBar()->setCrumb(QStringLiteral("관제센터 A"));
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
  // 내용 열 — 나눈 탭만 그리드 크기(캔버스 "탭 주차장 · 3×3" · "탭 야간 순찰 · 순환")
  EXPECT_EQ(s->rows()->item(2, 1)->text(), QStringLiteral("탭 야간 순찰 · 순환"));
  EXPECT_EQ(s->rows()->item(1, 1)->text(), QStringLiteral("탭 주차장 · 3×3"));
  // 모드 열 — 캔버스: 메인 최대화 · w2 전체 화면 · w3 전체 화면(기억한 모드. 지금은 주 모니터 창 모드 = 결과 열)
  EXPECT_EQ(s->rows()->item(0, 3)->text(), QStringLiteral("최대화"));
  EXPECT_EQ(s->rows()->item(1, 3)->text(), QStringLiteral("전체 화면"));
  EXPECT_EQ(s->rows()->item(2, 3)->text(), QStringLiteral("전체 화면"));
  // 배치도 상자 — 태그(주 / ⚑ 알람) · 상태 줄(● 연결 · 창 n / ○ 연결 안 됨)
  EXPECT_EQ(s->map()->box(1)->property("tag").toString(), QStringLiteral("주"));
  EXPECT_EQ(s->map()->box(2)->property("tag").toString(), QStringLiteral("⚑ 알람"));
  EXPECT_EQ(s->map()->box(3)->property("tag").toString(), QString());
  EXPECT_EQ(s->map()->box(1)->property("state").toString(), QStringLiteral("● 연결 · 창 2"));
  EXPECT_EQ(s->map()->box(2)->property("state").toString(), QStringLiteral("● 연결 · 창 1"));
  EXPECT_EQ(s->map()->box(3)->property("state").toString(), QStringLiteral("○ 연결 안 됨"));
  EXPECT_NE(find(s, "S3-01-win-w2"), nullptr);
  EXPECT_EQ(find(s, "S3-01-win-w2")->parentWidget(), s->map()->box(2));
  // 배치도 모양 — 연결 안 된 모니터 3 은 모니터 2 보다 작고(3/4) 그 위에, 모니터 사이는 띄운다, 왼쪽 가장자리 = 너비 5%
  {
    const QRect r1 = s->map()->box(1)->geometry(), r2 = s->map()->box(2)->geometry(), r3 = s->map()->box(3)->geometry();
    EXPECT_LT(r3.width(), r2.width());
    EXPECT_LT(r3.height(), r2.height());
    EXPECT_LT(r3.bottom(), r2.top());
    EXPECT_GE(r2.left() - r1.right(), 12);
    EXPECT_NEAR(r1.left(), s->map()->width() * 0.05 + 8, 3);
  }
  // AppBar 위치 표시 — 캔버스 crumb "관제센터 A › 창 배치"
  EXPECT_EQ(window.appBar()->findChild<QLabel*>(QStringLiteral("appCrumb"))->text(), QStringLiteral("관제센터 A › 창 배치"));
  // 결과 칸 — 캔버스: w2 시리얼 일치, w3 못 찾음. 메인 창은 복원하지 않으므로 결과가 없다
  EXPECT_EQ(s->rows()->item(0, 2)->text(), QStringLiteral("#1 DELL U2723QE · 5CD2341KX"));
  EXPECT_EQ(s->rows()->item(0, 4)->text(), QStringLiteral("—"));
  EXPECT_EQ(s->rows()->item(1, 4)->text(), QStringLiteral("✓ 시리얼 일치"));
  EXPECT_EQ(s->rows()->item(2, 4)->text(), QStringLiteral("⚠ 못 찾음 → 주 모니터 · 창 모드"));
  EXPECT_EQ(find<QLabel>(s, "S3-head-windows")->text(), QStringLiteral("창 3"));
  // 표 열 너비 = 내용에 맞춤(캔버스 자동 너비): 창 열이 가장 좁고 기억한 모니터 열이 내용 열보다 넓다 · 전체 = 표 너비
  auto* table = find<QTableView>(s, "S3-02-table");
  QHeaderView* h = table->horizontalHeader();
  EXPECT_LT(h->sectionSize(0), h->sectionSize(1));
  EXPECT_LT(h->sectionSize(1), h->sectionSize(2));
  EXPECT_LT(h->sectionSize(3), h->sectionSize(2));
  EXPECT_EQ(h->length(), table->viewport()->width());
  EXPECT_FALSE(table->showGrid());  // 세로 구분선 없음 · 줄마다 아래 선(QSS)
  EXPECT_TRUE(table->styleSheet().contains(QStringLiteral("border-bottom")));
  // ⚠ 줄(w3)은 wb 바탕으로 그려진다 — ::item 스타일이 있어도 모델 바탕을 칠한다
  {
    const QImage rows = table->viewport()->grab().toImage();
    const int y = table->rowViewportPosition(2) + table->rowHeight(2) / 2;
    EXPECT_EQ(rows.pixelColor(table->columnViewportPosition(1) + 2, y).rgb(), ui::ThemeManager::instance().color(u"wb").rgb());
    EXPECT_NE(rows.pixelColor(table->columnViewportPosition(1) + 2, table->rowViewportPosition(1) + 4).rgb(),
              ui::ThemeManager::instance().color(u"wb").rgb());
  }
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

  // 보낸 뒤 전체 화면 켬 → 보낸 창이 그 모니터에서 바로 전체 화면
  ASSERT_TRUE(full->isChecked());
  send2->click();
  ASSERT_TRUE(test::waitUntil(
      [&] {
        QWidget* w = windows->windowForTab(a);
        return w && w->isFullScreen() && kLg.geometry.contains(w->geometry().center());
      },
      10000));
  // 끔 → 다음에 보낸 창은 창 모드(야간 순찰: 지금 모니터 1 에 옮겨 와 있다 → 모니터 2 로)
  full->click();
  ASSERT_FALSE(registry.action(kSendFullscreenId)->isChecked());
  model.setActiveTab(c);
  ASSERT_TRUE(test::waitUntil([&] { return find(s, "S3-03-send-2") && find(s, "S3-03-send-2")->isEnabled(); }, 10000));
  find<QPushButton>(s, "S3-03-send-2")->click();
  ASSERT_TRUE(test::waitUntil(
      [&] {
        QWidget* w = windows->windowForTab(c);
        return w && kLg.geometry.contains(w->geometry().center());
      },
      10000));
  EXPECT_FALSE(windows->windowForTab(c)->isFullScreen());
}

// 닫기 링크 — [닫기] 를 누르면 화면이 닫히고(Main 으로) AppBar 위치 표시가 원래대로
TEST_F(MultiMonitorFidelity, CloseButtonClosesAndRestoresCrumb) {
  window.appBar()->setCrumb(QStringLiteral("관제센터 A"));
  auto* crumb = window.appBar()->findChild<QLabel*>(QStringLiteral("appCrumb"));
  ASSERT_NE(crumb, nullptr);
  ArrangeScreen* s = open();
  ASSERT_NE(s, nullptr);
  EXPECT_EQ(crumb->text(), QStringLiteral("관제센터 A › 창 배치"));
  EXPECT_EQ(open(), s);  // 다시 열어도 " › 창 배치" 를 두 번 붙이지 않는다
  EXPECT_EQ(crumb->text(), QStringLiteral("관제센터 A › 창 배치"));
  QSignalSpy closed(s, &ArrangeScreen::closed);
  auto* close_btn = find<QPushButton>(s, "S3-close");
  ASSERT_NE(close_btn, nullptr);
  EXPECT_EQ(close_btn->toolTip(), QStringLiteral("닫기 (Esc)"));
  QTest::mouseClick(close_btn, Qt::LeftButton);
  EXPECT_EQ(closed.count(), 1);
  EXPECT_FALSE(s->isVisible());
  EXPECT_EQ(crumb->text(), QStringLiteral("관제센터 A"));
  ASSERT_TRUE(test::waitFor([&] { return window.findChild<ArrangeScreen*>(QStringLiteral("S3")) == nullptr; }));
  // 위치가 없던 앱에서는 "창 배치" 만
  window.appBar()->setCrumb({});
  ArrangeScreen* t = open();
  ASSERT_NE(t, nullptr);
  EXPECT_EQ(crumb->text(), QStringLiteral("창 배치"));
  QTest::keyClick(t, Qt::Key_Escape);
  EXPECT_TRUE(crumb->text().isEmpty());
  EXPECT_FALSE(crumb->isVisible());
}

// 탭 메뉴 링크 — 그리드 편집(캔버스 href=GridEditor.dc.html) = grid.edit {tab} · 이름 바꾸기 = tab.rename(F2) ·
// 순환에서 빼기 / 순환에 넣기 = 활성 탭의 순환 전환
TEST_F(MultiMonitorFidelity, TabMenuEditRenameRotation) {
  QVariantMap edit_args;
  int edits = 0;
  host.registerIntent(QStringLiteral("grid.edit"), [&](const QVariantMap& args) {
    edit_args = args;
    ++edits;
  });
  model.setRotation(true, true);
  ArrangeScreen* s = open();
  ASSERT_NE(s, nullptr);
  auto* rotation = find<QPushButton>(s, "S3-03-rotation");
  ASSERT_TRUE(model.tab(a)->in_rotation);
  EXPECT_EQ(rotation->text(), QStringLiteral("순환에서 빼기"));
  rotation->click();
  EXPECT_FALSE(model.tab(a)->in_rotation);
  ASSERT_TRUE(test::waitFor([&] { return rotation->text() == QStringLiteral("순환에 넣기"); }));
  rotation->click();
  EXPECT_TRUE(model.tab(a)->in_rotation);
  ASSERT_TRUE(test::waitFor([&] { return rotation->text() == QStringLiteral("순환에서 빼기"); }));

  // 그리드 편집 — 이 화면을 닫고 그리드 편집기(S9)를 활성 탭으로 연다
  find<QPushButton>(s, "S3-03-edit")->click();
  EXPECT_EQ(edits, 1);
  EXPECT_EQ(edit_args.value(QStringLiteral("tab")).toString(), a);
  EXPECT_FALSE(s->isVisible());
  ASSERT_TRUE(test::waitFor([&] { return window.findChild<ArrangeScreen*>(QStringLiteral("S3")) == nullptr; }));

  // 이름 바꾸기 — 이 화면을 닫고 탭 바의 이름 바꾸기(tab.rename · F2)를 부른다
  actions::registerDefaults(registry);
  registry.setActiveScopes({actions::Scope::Grid});
  QAction* rename_action = registry.action(QStringLiteral("tab.rename"));
  ASSERT_NE(rename_action, nullptr);
  ASSERT_TRUE(rename_action->isEnabled());
  QSignalSpy renamed(rename_action, &QAction::triggered);
  s = open();
  ASSERT_NE(s, nullptr);
  EXPECT_EQ(find<QPushButton>(s, "S3-03-rename")->toolTip(), QStringLiteral("이름 바꾸기 (F2)"));
  find<QPushButton>(s, "S3-03-rename")->click();
  EXPECT_EQ(renamed.count(), 1);
  EXPECT_FALSE(s->isVisible());
}

// SB7 — 분리(모니터 2 · 전체 화면) → 재시작 복원에서 모니터 2 가 없음 → 주 모니터에 창 모드 + 알림 → 모니터가 돌아오면
// 제자리 · 전체 화면. 헤디드 드라이버는 분리 창을 닫지 못하고 E2E PC 는 모니터 한 대라 이 흐름은 가짜 화면 목록으로 돈다.
TEST_F(MultiMonitorFidelity, Sb7DetachRestartMissingMonitorAndReturn) {
  screens.set({kDell, kLg, kSamsung});  // 처음엔 세 대 모두 — w3 도 제자리
  ArrangeScreen* s = open();
  ASSERT_NE(s, nullptr);
  ASSERT_TRUE(test::waitUntil([&] { return !find(s, "S3-04")->isVisible(); }, 10000));
  // 분리 — 탭 메뉴 "모니터 2 로 보내기"(보낸 뒤 전체 화면 켬)
  find<QPushButton>(s, "S3-03-send-2")->click();
  ASSERT_TRUE(test::waitUntil(
      [&] {
        QWidget* w = windows->windowForTab(a);
        return w && w->isFullScreen() && s->rows()->rowCount() == 4;
      },
      10000))
      << windows->toJson().dump();
  EXPECT_EQ(s->rows()->item(3, 4)->text(), QStringLiteral("✓ 이번 실행에 분리"));
  ASSERT_TRUE(test::waitUntil([&] { return windows->toJson().size() == 3 && windows->toJson()[2]["screen"]["serial"] == "106NTKF4A"; },
                              10000))
      << windows->toJson().dump();
  find<QPushButton>(s, "S3-close")->click();
  ASSERT_TRUE(test::waitFor([&] { return window.findChild<ArrangeScreen*>(QStringLiteral("S3")) == nullptr; }));

  // 재시작 — 창 배치(windows[])를 남기고 분리 창을 모두 닫은 뒤, 모니터 2 · 3 이 빠진 채로 다시 연다
  const json saved = windows->toJson();
  windows->restore(json::array());
  screens.set({kDell});
  windows->restore(saved);
  s = open();
  ASSERT_NE(s, nullptr);
  ASSERT_TRUE(test::waitUntil([&] { return find(s, "S3-04")->isVisible(); }, 10000));
  EXPECT_EQ(find<QLabel>(s, "S3-04-text")->text(), QStringLiteral("⚠ 분리 창 3개를 주 모니터로 옮김"));
  EXPECT_EQ(find<QLabel>(s, "S3-head-monitors")->text(), QStringLiteral("모니터 1/3 연결"));
  ASSERT_EQ(s->rows()->rowCount(), 4);
  EXPECT_EQ(s->rows()->item(3, 0)->text(), qs(saved[2]["id"].get<std::string>()));
  EXPECT_EQ(s->rows()->item(3, 3)->text(), QStringLiteral("전체 화면"));  // 기억한 모드
  EXPECT_EQ(s->rows()->item(3, 4)->text(), QStringLiteral("⚠ 못 찾음 → 주 모니터 · 창 모드"));
  EXPECT_FALSE(windows->windowForTab(a)->isFullScreen());
  EXPECT_TRUE(kDell.geometry.contains(windows->windowForTab(a)->geometry().center()));
  EXPECT_FALSE(s->map()->box(2)->property("connected").toBool());

  // 모니터 2 가 돌아오면 그 모니터 · 전체 화면으로 돌아가고 알림은 남은 창(w3)만
  screens.set({kDell, kLg});
  ASSERT_TRUE(test::waitUntil(
      [&] {
        QWidget* w = windows->windowForTab(a);
        return w && w->isFullScreen() && kLg.geometry.contains(w->geometry().center()) &&
               find<QLabel>(s, "S3-04-text")->text() == QStringLiteral("⚠ 분리 창 1개를 주 모니터로 옮김");
      },
      10000))
      << find<QLabel>(s, "S3-04-text")->text().toStdString();
  EXPECT_EQ(s->rows()->item(3, 4)->text(), QStringLiteral("✓ 시리얼 일치"));
}

// askForget · cancelForget · doForget — 확인 줄(alertdialog · 영향 = 머리 칩과 같은 "창 3") · 취소 · Esc 는 아무것도 바꾸지 않음 ·
// 지우면 저장 상태 글자
TEST_F(MultiMonitorFidelity, ForgetConfirmCancelAndDo) {
  ArrangeScreen* s = open();
  auto* confirm = find(s, "S3-06-confirm");
  EXPECT_FALSE(confirm->isVisible());
  EXPECT_EQ(find<QLabel>(s, "S3-head-windows")->text(), QStringLiteral("창 3"));
  find<QPushButton>(s, "S3-06-forget")->click();
  ASSERT_TRUE(confirm->isVisible());
  EXPECT_EQ(find<QLabel>(s, "S3-06-confirm-text")->text(), QStringLiteral("⚠ 창 3개의 기억한 모니터를 지울까요?"));
  // 접근성: 경고 대화 역할 · 나타나면 포커스가 [취소] 로
  QAccessibleInterface* a11y = QAccessible::queryAccessibleInterface(confirm);
  ASSERT_NE(a11y, nullptr);
  EXPECT_EQ(a11y->role(), QAccessible::AlertMessage);
  EXPECT_EQ(a11y->text(QAccessible::Name), QStringLiteral("모니터 기억 지우기 확인"));
  EXPECT_EQ(QApplication::focusWidget(), find(s, "S3-06-cancel"));
  find<QPushButton>(s, "S3-06-cancel")->click();
  EXPECT_FALSE(confirm->isVisible());
  EXPECT_EQ(windows->toJson()[0]["screen"]["serial"], "106NTKF4A");

  // Esc = 취소(포커스가 [취소] 에 있어도) — 화면은 닫히지 않는다
  find<QPushButton>(s, "S3-06-forget")->click();
  ASSERT_TRUE(confirm->isVisible());
  QTest::keyClick(QApplication::focusWidget(), Qt::Key_Escape);
  EXPECT_FALSE(confirm->isVisible());
  EXPECT_TRUE(s->isVisible());
  EXPECT_EQ(windows->toJson()[0]["screen"]["serial"], "106NTKF4A");

  find<QPushButton>(s, "S3-06-forget")->click();
  find<QPushButton>(s, "S3-06-yes")->click();
  EXPECT_FALSE(confirm->isVisible());
  ASSERT_TRUE(test::waitUntil([&] { return windows->toJson()[0]["screen"] == json::object(); }, 10000));
  ASSERT_TRUE(test::waitUntil([&] { return find<QLabel>(s, "S3-06-save")->text() == QStringLiteral("✓ 기억 지움 · 다음 실행부터"); },
                              10000))
      << find<QLabel>(s, "S3-06-save")->text().toStdString();
  EXPECT_EQ(s->rows()->item(1, 2)->text(), QStringLiteral("기억 없음"));
}

// 메인 줄 — 메인 창의 모니터는 기억하지도 복원하지도 않는다: 지금 모니터와 "—", 경고 없음, ini 에 아무것도 남기지 않는다
TEST_F(MultiMonitorFidelity, MainRowShowsCurrentMonitorWithoutMemory) {
  QSettings ini(appDataDir() + QStringLiteral("/client.ini"), QSettings::IniFormat);
  ini.setValue(QStringLiteral("monitors/main_monitor"), QString::fromStdString(monitors::toJson(kLg).dump()));  // 앞 판이 남긴 값
  ini.sync();
  ArrangeScreen* s = open();
  EXPECT_EQ(s->rows()->item(0, 2)->text(), QStringLiteral("#1 DELL U2723QE · 5CD2341KX"));
  EXPECT_EQ(s->rows()->item(0, 4)->text(), QStringLiteral("—"));
  EXPECT_EQ(s->rows()->item(0, 4)->foreground().color(), ui::ThemeManager::instance().color(u"tx3"));
  EXPECT_EQ(find<QLabel>(s, "S3-head-monitors")->text(), QStringLiteral("모니터 2/3 연결"));
}

// S3-05 지정은 client.ini 의 monitors/alarm_monitor 에 남고, 다시 시작한 창 배치와 알람 콘솔(S16)이 같은 지정을 읽는다
TEST_F(MultiMonitorFidelity, AlarmMonitorSurvivesRestartAndReachesConsole) {
  ArrangeScreen* s = open();
  s->selectMonitor(2);
  find<QPushButton>(s, "S3-05-alarm")->click();
  const QString path = appDataDir() + QStringLiteral("/client.ini");
  // 두 화면이 나눠 쓰는 계약 — 파일 · 키 · 값 모양을 글자 그대로 확인한다
  const json saved = json::parse(QSettings(path, QSettings::IniFormat).value(QStringLiteral("monitors/alarm_monitor")).toString().toStdString(), nullptr, false);
  ASSERT_TRUE(saved.is_object());
  EXPECT_EQ(saved.value("serial", ""), "106NTKF4A");
  EXPECT_EQ(saved.value("name", ""), "LG 27UL850");
  EXPECT_EQ(saved["geometry"], json::array({2560, 180, 1920, 1080}));

  // 다시 시작 — 새 동작 객체 · 새 화면
  WindowActions again({nullptr, nullptr, &model, nullptr, nullptr, &window, windows.get(), nullptr, &host});
  ASSERT_TRUE(again.alarmMonitor().has_value());
  EXPECT_EQ(again.alarmMonitor()->serial, "106NTKF4A");
  ArrangeScreen fresh({nullptr, nullptr, &model, nullptr, nullptr, &window, windows.get(), nullptr, &host}, &again, &window);
  fresh.refresh();
  EXPECT_EQ(fresh.alarmNumber(), 2);

  // 알람 콘솔 — 같은 ini 로
  net::RestClient rest;
  const auto console = [&] {
    screens::alarm::AlarmConsole::Deps d;
    d.rest = &rest;
    d.user = QStringLiteral("me");
    d.settings_path = path;
    d.screens = [this] { return screens.screens(); };
    d.reload_ms = 600000;
    d.app_bar = false;
    return std::make_unique<screens::alarm::AlarmConsole>(std::move(d));
  };
  auto c1 = console();
  EXPECT_TRUE(c1->alarmMonitorAssigned());
  EXPECT_TRUE(c1->alarmMonitorConnected());
  EXPECT_EQ(c1->alarmMonitorNumber(), 2);
  // 앞서 S3 가 쓴 값이 아니라 다른 쪽에서 쓴 값도 S3 가 같은 키로 읽는다
  QSettings(path, QSettings::IniFormat).setValue(QStringLiteral("monitors/alarm_monitor"), QString::fromStdString(monitors::toJson(kDell).dump()));
  ASSERT_TRUE(loadAlarmMonitor().has_value());
  EXPECT_EQ(loadAlarmMonitor()->serial, "5CD2341KX");
  // 풀면 키가 사라진다
  s->selectMonitor(2);
  find<QPushButton>(s, "S3-05-normal")->click();
  EXPECT_FALSE(QSettings(path, QSettings::IniFormat).contains(QStringLiteral("monitors/alarm_monitor")));
  EXPECT_FALSE(console()->alarmMonitorAssigned());
}

// 같은 모델이지만 시리얼이 다른 모니터는 알람 모니터가 아니다 — 연결 안 됨 + 주 창 팝업 안내(콘솔도 같은 판정).
// 분리 창 복원(S3-04)은 그대로 이름으로 찾는다.
TEST_F(MultiMonitorFidelity, AlarmMonitorSameModelOtherSerialIsNotConnected) {
  ArrangeScreen* s = open();
  s->selectMonitor(2);
  find<QPushButton>(s, "S3-05-alarm")->click();
  ASSERT_EQ(s->alarmNumber(), 2);
  const ScreenRef twin = ref("OTHER-SERIAL", "LG 27UL850", kLg.geometry);
  screens.set({kDell, twin});
  ASSERT_TRUE(test::waitUntil([&] { return s->alarmNumber() > 2; }, 10000)) << s->alarmNumber();
  const int alarm = s->alarmNumber();
  EXPECT_TRUE(s->map()->box(2)->property("connected").toBool());
  EXPECT_FALSE(s->map()->box(2)->property("alarm").toBool());
  ASSERT_NE(s->map()->box(alarm), nullptr);
  EXPECT_FALSE(s->map()->box(alarm)->property("connected").toBool());
  EXPECT_TRUE(s->map()->box(alarm)->property("alarm").toBool());
  s->selectMonitor(alarm);
  EXPECT_TRUE(find(s, "S3-05-fallback")->isVisible());
  EXPECT_EQ(find<QLabel>(s, "S3-01-detail-serial")->text(), QStringLiteral("106NTKF4A"));
  s->selectMonitor(2);
  EXPECT_TRUE(find<QPushButton>(s, "S3-05-normal")->isChecked());
  EXPECT_FALSE(find(s, "S3-05-fallback")->isVisible());
  EXPECT_EQ(s->rows()->item(1, 4)->text(), QStringLiteral("✓ 이름 일치"));  // w2 는 S3-04 순서대로 그 모니터에

  net::RestClient rest;
  screens::alarm::AlarmConsole::Deps d;
  d.rest = &rest;
  d.settings_path = appDataDir() + QStringLiteral("/client.ini");
  d.screens = [this] { return screens.screens(); };
  d.app_bar = false;
  screens::alarm::AlarmConsole console(std::move(d));
  EXPECT_TRUE(console.alarmMonitorAssigned());
  EXPECT_FALSE(console.alarmMonitorConnected());
}

// 주 창 팝업 안내는 빠진 알람 모니터에만 — 빠졌어도 알람 모니터가 아니면 없다
TEST_F(MultiMonitorFidelity, FallbackOnlyForMissingAlarmMonitor) {
  ArrangeScreen* s = open();
  s->selectMonitor(3);  // Samsung — 기억만 하는 모니터, 알람 아님
  ASSERT_EQ(find<QLabel>(s, "S3-01-detail-state")->text(), QStringLiteral("○ 연결 안 됨"));
  EXPECT_FALSE(find(s, "S3-05-fallback")->isVisible());
  find<QPushButton>(s, "S3-05-alarm")->click();  // 빠진 모니터도 지정할 수 있다
  EXPECT_TRUE(find(s, "S3-05-fallback")->isVisible());
  s->selectMonitor(1);
  EXPECT_FALSE(find(s, "S3-05-fallback")->isVisible());
}

// 서버 전환 중에는 잠긴 단추를 지나쳐 온 요청(끌어 놓기 · 확인 줄 · 새 창)도 아무것도 하지 않는다
TEST_F(MultiMonitorFidelity, ServerSwitchIgnoresRequestsThatSlipThrough) {
  ArrangeScreen* s = open();
  s->setServerSwitching(true);
  emit s->map()->windowDropped(b, 1);
  emit find<QPushButton>(s, "S3-06-yes")->clicked();
  emit find<QPushButton>(s, "S3-02-detach")->clicked();
  QApplication::processEvents();
  EXPECT_EQ(windows->toJson()[0]["screen"]["serial"], "106NTKF4A");
  EXPECT_EQ(windows->windowForTab(a), nullptr);
  s->setServerSwitching(false);
  emit s->map()->windowDropped(b, 1);  // 풀리면 옮긴다
  ASSERT_TRUE(test::waitUntil([&] { return windows->toJson()[0]["screen"]["serial"] == "5CD2341KX"; }, 10000)) << windows->toJson().dump();
}

// 세션이 장애 조치에 들어가면 스스로 잠그고, Online 으로 돌아오면 푼다
TEST_F(MultiMonitorFidelity, SessionFailoverLocksScreen) {
  test::FakeHttpServer http;
  ASSERT_TRUE(http.listen());
  // 로그인 · 세션 재개(PRD R7.7 — 장애 조치는 재개, U-046 카드 2a)가 같은 모양으로 답한다
  const auto answer = [&](const test::FakeHttpServer::Request&) {
    return test::FakeHttpServer::Response::json(
        200, {{"token", "t"}, {"resume_secret", "sec"}, {"user", {{"id", "u1"}, {"username", "u"}}}, {"permissions", json::array()},
              {"cluster", {{"nodes", json::array({{{"id", "A"}, {"url", ss(http.url().toString())}, {"role", "active"}}})}}}});
  };
  http.route("POST", "/api/v1/auth/login", answer);
  http.route("POST", "/api/v1/auth/resume", answer);
  http.route("GET", "/api/v1/events/stream", [](const auto&) { return test::FakeHttpServer::Response::sseStream(); });
  net::SessionManager session;
  session.login({http.url().toString()}, QStringLiteral("u"), QStringLiteral("비밀번호-1234"));
  ASSERT_TRUE(test::waitUntil([&] { return session.state() == net::SessionManager::State::Online; }, 10000));
  WindowActions acts({&session, nullptr, &model, nullptr, nullptr, &window, windows.get(), nullptr, &host});
  ArrangeScreen s({&session, nullptr, &model, nullptr, nullptr, &window, windows.get(), nullptr, &host}, &acts, &window);
  EXPECT_FALSE(s.serverSwitching());
  session.reportConnectionLost(QStringLiteral("시험"));
  EXPECT_EQ(session.state(), net::SessionManager::State::Reconnecting);
  EXPECT_TRUE(s.serverSwitching());
  ASSERT_TRUE(test::waitUntil([&] { return session.state() == net::SessionManager::State::Online; }, 15000));
  EXPECT_FALSE(s.serverSwitching());
}

// 409 — 다른 PC 의 변경과 합쳐 저장되면 그렇게 알린다
TEST_F(MultiMonitorFidelity, ConflictMergeIsShown) {
  ArrangeScreen* s = open();
  auto* save = find<QLabel>(s, "S3-06-save");
  ASSERT_TRUE(test::waitUntil([&] { return save->property("saveKind").toString() == QStringLiteral("saved"); }, 10000));
  layout::Layout other = layout::fromJson(remote.server);
  for (layout::Tab& t : other.tabs)
    if (qs(t.id) == c) t.name = "다른 PC 이름";
  remote.conflict = layout::toJson(other);
  remote.conflict["version"] = remote.server.value("version", 0) + 1;
  model.setTabInRotation(b, false);
  ASSERT_TRUE(test::waitUntil([&] { return save->property("saveKind").toString() == QStringLiteral("merged"); }, 15000))
      << save->text().toStdString();
  EXPECT_TRUE(save->text().startsWith(QStringLiteral("✓ 다른 PC 의 변경을 합침")));
  EXPECT_EQ(model.tab(c)->name, "다른 PC 이름");
}

// 오류 상태 — 모니터 목록이 비면 원인 줄 + [다시 시도], 직전 배치도 · 창 목록은 흐리게 그대로. 다시 읽으면 돌아온다
TEST_F(MultiMonitorFidelity, ErrorStateKeepsDimmedValuesAndRetries) {
  ArrangeScreen* s = open();
  EXPECT_FALSE(find(s, "S3-01-error")->isVisible());
  screens.set({});
  ASSERT_TRUE(test::waitUntil([&] { return s->property("screenState").toString() == QStringLiteral("error"); }, 10000));
  EXPECT_TRUE(find(s, "S3-01-error")->isVisible());
  EXPECT_EQ(find<QLabel>(s, "S3-01-error-text")->text(), QStringLiteral("⚠ 모니터 정보를 읽지 못함"));
  // 직전 값 유지 — 상자 · 창 목록이 남고 흐리다
  ASSERT_NE(s->map()->box(1), nullptr);
  ASSERT_NE(s->map()->box(2), nullptr);
  EXPECT_EQ(s->rows()->rowCount(), 3);
  EXPECT_TRUE(s->map()->property("stale").toBool());
  ASSERT_NE(s->map()->graphicsEffect(), nullptr);
  EXPECT_TRUE(find(s, "S3-02")->property("stale").toBool());
  // [다시 시도] — 아직 없으면 그대로 오류
  find<QPushButton>(s, "S3-01-retry")->click();
  EXPECT_EQ(s->property("screenState").toString(), QStringLiteral("error"));
  screens.list = {kDell, kLg};  // 알림 없이 돌아온 모니터 — [다시 시도] 가 다시 읽는다
  find<QPushButton>(s, "S3-01-retry")->click();
  EXPECT_EQ(s->property("screenState").toString(), QStringLiteral("ready"));
  EXPECT_FALSE(find(s, "S3-01-error")->isVisible());
  EXPECT_FALSE(s->map()->property("stale").toBool());
  EXPECT_EQ(s->map()->graphicsEffect(), nullptr);
}

// 이미 저장 대기(dirty)인 채 창 배치를 처음 열어도 — 경고 시간이 지나면 「저장 안 됨」 · [다시 시도](리뷰 U-002 ui P2)
TEST_F(MultiMonitorFidelity, OpenedWhileDirtyStillWarns) {
  remote.is_online = false;
  model.setTabInRotation(b, false);
  ASSERT_TRUE(test::waitUntil([&] { return sync->dirty(); }, 10000));
  ArrangeScreen* s = open();
  ASSERT_NE(s, nullptr);
  auto* save = find<QLabel>(s, "S3-06-save");
  EXPECT_EQ(save->property("saveKind").toString(), QStringLiteral("pending"));
  ASSERT_TRUE(test::waitUntil([&] { return save->property("saveKind").toString() == QStringLiteral("failed"); }, 15000))
      << save->text().toStdString();
  EXPECT_TRUE(find(s, "S3-06-retry")->isVisible());
}

// 서버 전환 중 — 역할 · 기억 지우기 · 보내기 잠김 + "⟳ 서버 전환 중", 끝나면 못 올린 변경을 다시 보낸다
TEST_F(MultiMonitorFidelity, ServerSwitchLocksChangesAndResends) {
  ArrangeScreen* s = open();
  auto* save = find<QLabel>(s, "S3-06-save");
  ASSERT_TRUE(test::waitUntil([&] { return save->property("saveKind").toString() == QStringLiteral("saved"); }, 10000));
  // 전환 전에 못 올린 변경
  remote.is_online = false;
  model.setTabInRotation(b, false);
  ASSERT_TRUE(test::waitUntil([&] { return save->property("saveKind").toString() == QStringLiteral("failed"); }, 15000))
      << save->text().toStdString();

  s->setServerSwitching(true);
  EXPECT_TRUE(s->serverSwitching());
  EXPECT_EQ(save->text(), QStringLiteral("⟳ 서버 전환 중 · 변경 잠김"));
  EXPECT_EQ(save->property("saveKind").toString(), QStringLiteral("switching"));
  EXPECT_FALSE(find(s, "S3-06-forget")->isEnabled());
  EXPECT_FALSE(find(s, "S3-05-alarm")->isEnabled());
  EXPECT_FALSE(find(s, "S3-03-send-2")->isEnabled());
  EXPECT_FALSE(find(s, "S3-03-detach")->isEnabled());
  EXPECT_FALSE(find(s, "S3-06-retry")->isVisible());
  // 잠긴 동안 부른 변경은 아무것도 하지 않는다
  s->selectMonitor(2);
  s->setAlarmRole(true);
  EXPECT_EQ(s->alarmNumber(), 0);
  s->requestForget();
  EXPECT_FALSE(find(s, "S3-06-confirm")->isVisible());
  // 식별 · 고르기는 그대로
  EXPECT_TRUE(find(s, "S3-01-identify")->isEnabled());

  remote.is_online = true;  // 새 노드 — 알림 없이 돌아온다. 전환이 끝나면 화면이 다시 보낸다
  s->setServerSwitching(false);
  ASSERT_TRUE(test::waitUntil([&] { return save->property("saveKind").toString() == QStringLiteral("saved"); }, 10000))
      << save->text().toStdString();
  EXPECT_FALSE(sync->dirty());
  EXPECT_TRUE(find(s, "S3-06-forget")->isEnabled());
  EXPECT_TRUE(find(s, "S3-05-alarm")->isEnabled());
  EXPECT_TRUE(find(s, "S3-03-send-2")->isEnabled());
}

// 저장 실패 — [버리기] 는 못 올린 창 배치 변경을 버리고 마지막으로 저장된 배치로 되돌린다
TEST_F(MultiMonitorFidelity, SaveFailureDiscardRestoresSavedArrangement) {
  // 앱처럼 창 배치를 레이아웃 windows[] 에 적는다
  QObject::connect(windows.get(), &monitors::WindowManager::windowsChanged, &model,
                   [this] { model.setWindows(windows->toJson()); });
  model.setWindows(windows->toJson());
  ArrangeScreen* s = open();
  auto* save = find<QLabel>(s, "S3-06-save");
  ASSERT_TRUE(test::waitUntil([&] { return save->property("saveKind").toString() == QStringLiteral("saved"); }, 10000))
      << save->text().toStdString();
  const json saved = model.layout().windows;
  ASSERT_EQ(saved.size(), 2u);

  remote.is_online = false;
  windows->sendTab(b, 0, false);  // w2 를 모니터 1 로 — 올리지 못한다
  ASSERT_TRUE(test::waitUntil([&] { return save->property("saveKind").toString() == QStringLiteral("failed"); }, 15000))
      << save->text().toStdString();
  EXPECT_NE(windows->toJson()[0]["screen"]["serial"], "106NTKF4A");
  EXPECT_TRUE(find(s, "S3-06-retry")->isVisible());
  auto* discard = find<QPushButton>(s, "S3-06-discard");
  ASSERT_TRUE(discard->isVisible());
  discard->click();
  ASSERT_TRUE(test::waitUntil([&] { return windows->toJson()[0]["screen"]["serial"] == "106NTKF4A"; }, 10000));
  EXPECT_TRUE(sameArrangement(model.layout().windows, saved));
  ASSERT_TRUE(test::waitUntil([&] { return save->property("saveKind").toString() == QStringLiteral("discarded"); }, 10000))
      << save->text().toStdString();
  EXPECT_FALSE(discard->isVisible());
}

// [버리기] 는 창 배치만 되돌린다 — 배치가 그대로면 내밀지 않고, 다른 저장 실패가 남으면 ⚠ 를 덮지 않는다
TEST_F(MultiMonitorFidelity, DiscardKeepsOtherUnsavedChangesWarning) {
  QObject::connect(windows.get(), &monitors::WindowManager::windowsChanged, &model,
                   [this] { model.setWindows(windows->toJson()); });
  model.setWindows(windows->toJson());
  ArrangeScreen* s = open();
  auto* save = find<QLabel>(s, "S3-06-save");
  const auto kind = [&] { return save->property("saveKind").toString(); };
  ASSERT_TRUE(test::waitUntil([&] { return kind() == QStringLiteral("saved"); }, 10000)) << save->text().toStdString();
  auto* discard = find<QPushButton>(s, "S3-06-discard");
  auto* retry = find<QPushButton>(s, "S3-06-retry");

  // 순환만 바꿔 저장하지 못했다 — 되돌릴 배치가 없다
  remote.is_online = false;
  model.setTabInRotation(b, false);
  ASSERT_TRUE(test::waitUntil([&] { return kind() == QStringLiteral("failed"); }, 15000)) << save->text().toStdString();
  EXPECT_FALSE(discard->isVisible());
  EXPECT_TRUE(retry->isVisible());

  // 배치도 바꿨다 — 버리면 배치만 돌아가고 순환은 여전히 저장 안 됨
  windows->sendTab(b, 0, false);
  ASSERT_TRUE(test::waitUntil([&] { return discard->isVisible(); }, 10000));
  discard->click();
  ASSERT_TRUE(test::waitUntil([&] { return windows->toJson()[0]["screen"]["serial"] == "106NTKF4A"; }, 10000));
  ASSERT_TRUE(test::waitUntil([&] { return !discard->isVisible(); }, 10000));
  EXPECT_EQ(kind(), QStringLiteral("failed")) << save->text().toStdString();
  EXPECT_TRUE(save->property("warn").toBool());
  EXPECT_TRUE(retry->isVisible());

  // 다시 올라가면 저장됨
  remote.is_online = true;
  retry->click();
  ASSERT_TRUE(test::waitUntil([&] { return kind() == QStringLiteral("saved"); }, 10000)) << save->text().toStdString();
}

// 상태 기호는 글자에서 떼어 아이콘으로 그린다(글자는 그대로 · 앞 기호만)
TEST(MultiMonitorGlyph, SplitsLeadingStatusSymbol) {
  EXPECT_EQ(splitGlyph(QStringLiteral("✓ 서버에 저장됨")), std::make_pair(Glyph::CheckCircle, QStringLiteral("서버에 저장됨")));
  EXPECT_EQ(splitGlyph(QStringLiteral("⚠ 저장 안 됨")).first, Glyph::Warning);
  EXPECT_EQ(splitGlyph(QStringLiteral("⚑ 알람")), std::make_pair(Glyph::Flag, QStringLiteral("알람")));
  EXPECT_EQ(splitGlyph(QStringLiteral("● 연결 · 창 2")).first, Glyph::Dot);
  EXPECT_EQ(splitGlyph(QStringLiteral("○ 연결 안 됨")).first, Glyph::Ring);
  EXPECT_EQ(splitGlyph(QStringLiteral("⟳ 서버 전환 중")).first, Glyph::Sync);
  EXPECT_EQ(splitGlyph(QStringLiteral("저장 중…")), std::make_pair(Glyph::None, QStringLiteral("저장 중…")));
  // 아이콘으로 그리면 기호 자리의 너비 = 아이콘 12 + 간격 4
  const QFontMetrics fm(ui::uiFont(12));
  EXPECT_EQ(glyphTextWidth(fm, QStringLiteral("✓ 저장")), 12 + 4 + fm.horizontalAdvance(QStringLiteral("저장")));
  // ● 연결됨 · 메뉴 ✓ 도 공용 아이콘 check-circle-fill(3절 "정상") — 화면 안에서 따로 그리지 않는다
  const auto paint = [](Glyph g) {
    QImage img(16, 16, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    paintGlyph(p, QRectF(0, 0, 16, 16), g, Qt::green);
    return img;
  };
  const QImage check_circle = paint(Glyph::CheckCircle);
  EXPECT_NE(check_circle, paint(Glyph::None));
  EXPECT_EQ(paint(Glyph::Dot), check_circle);
  EXPECT_EQ(paint(Glyph::Check), check_circle);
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