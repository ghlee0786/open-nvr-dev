// S3-05 · S16-05 — 콘솔을 한 번도 열지 않은 상태에서 온 첫 심각 알람(SSE alarm)도 지정한 알람 모니터에 뜬다(리뷰 U-002 ui P1).
// 가상 화면 둘(offscreen configfile)이 필요해 따로 둔 시험 실행 파일이다 — QApplication 이 생기기 전에 플랫폼 인자를 정한다.
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QScreen>
#include <QSettings>
#include <QWidget>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "common/paths.h"
#include "net/session_manager.h"
#include "net/sse_client.h"
#include "screens/alarm/alarm_console.h"
#include "screens/installers.h"
#include "screens/screen_context.h"
#include "screens/screen_host.h"
#include "support/qt_test_util.h"
#include "ui/main_window.h"

using namespace nvr::client;
using nlohmann::json;

namespace {

// 왼쪽 MAIN(주) · 오른쪽 ALARM 두 화면. qt_gtest_main 은 QT_QPA_PLATFORM 이 비었을 때만 offscreen 을 넣는다.
const bool kTwoScreens = [] {
  // 프로세스마다 다른 파일 — 병렬 검사에서 같은 시험이 동시에 돌아도 덜 쓴 파일을 읽지 않는다
  const QString path = QDir::tempPath() + QStringLiteral("/nvr-alarm-monitor-screens-%1.json").arg(QCoreApplication::applicationPid());
  QFile f(path);
  if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
    f.write(R"({"screens":[{"name":"MAIN","x":0,"y":0,"width":1920,"height":1080,"logicalDpi":96,"logicalBaseDpi":96,"dpr":1},
                           {"name":"ALARM","x":1920,"y":0,"width":1920,"height":1080,"logicalDpi":96,"logicalBaseDpi":96,"dpr":1}]})");
  f.close();
  // 플랫폼 인자는 ':' 로 나뉘므로 드라이브 문자(C:)가 든 절대 경로를 넘기지 못한다 — 현재 폴더 기준 상대 경로로
  qputenv("QT_QPA_PLATFORM", ("offscreen:configfile=" + QDir::current().relativeFilePath(path)).toLocal8Bit());
  return true;
}();

}  // namespace

TEST(AlarmMonitorInstall, FirstCriticalAlarmOpensConsoleOnAlarmMonitor) {
  ASSERT_TRUE(kTwoScreens);
  const QList<QScreen*> screens = QGuiApplication::screens();
  ASSERT_EQ(screens.size(), 2) << "offscreen configfile 이 적용되지 않았다";
  // 목록 순서는 플랫폼이 정한다 — 이름으로 찾는다
  QScreen *alarm_screen = nullptr, *main_screen = nullptr;
  for (QScreen* s : screens) (s->name() == QLatin1String("ALARM") ? alarm_screen : main_screen) = s;
  ASSERT_NE(alarm_screen, nullptr);
  ASSERT_NE(main_screen, nullptr);

  test::tempDataDir();
  QSettings(appDataDir() + QStringLiteral("/client.ini"), QSettings::IniFormat)
      .setValue(QStringLiteral("monitors/alarm_monitor"),
                QStringLiteral(R"({"name":"ALARM","geometry":[1920,0,1920,1080]})"));

  ui::MainWindow window;
  actions::ActionRegistry registry;
  actions::registerDefaults(registry);
  screens::ScreenHost host(&window, &registry);
  net::SessionManager session;
  screens::ScreenContext ctx;
  ctx.session = &session;
  ctx.actions = &registry;
  ctx.window = &window;
  ctx.host = &host;
  screens::installAlarm(ctx);
  window.setGeometry(main_screen->availableGeometry().adjusted(50, 50, -50, -50));
  window.show();
  ASSERT_EQ(window.toolWindow(QStringLiteral("alarm")), nullptr);  // 콘솔을 한 번도 열지 않았다

  net::SseEvent ev;
  ev.event = QStringLiteral("alarm");
  ev.data = json{{"id", "a1"}, {"camera_id", "cam1"}, {"type", "intrusion"}, {"severity", 3}, {"state", "open"}};
  emit session.sseEvent(ev);

  QWidget* tool = window.toolWindow(QStringLiteral("alarm"));
  ASSERT_NE(tool, nullptr);
  auto* c = tool->findChild<screens::alarm::AlarmConsole*>(QStringLiteral("S16"));
  ASSERT_NE(c, nullptr);
  EXPECT_EQ(c->alarmScreen(), alarm_screen);
  EXPECT_TRUE(tool->isVisible());
  EXPECT_TRUE(test::waitFor([&] { return tool->screen() == alarm_screen; }, 5000))
      << "콘솔이 " << tool->screen()->name().toStdString() << " 에 떴다";
  EXPECT_TRUE(alarm_screen->geometry().contains(tool->frameGeometry().topLeft()));
  tool->hide();
}
