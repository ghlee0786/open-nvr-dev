// nvr-client 진입점.
//   nvr-client [--server <url[,url…]>] [--user <이름>] [--overlay]
//   비밀번호는 환경 변수 NVR_PASSWORD. 서버 · 사용자 · 비밀번호 중 하나라도 없으면 임시 로그인 대화 상자를 띄운다
//   (2차에서 로그인 화면 S0 으로 바뀐다). 로그인이 실패해도 대화 상자로 돌아간다.
//   e2e 프리셋 빌드에만: --e2e-port <n> — 127.0.0.1:<n> 에서 시험 드라이버(src/e2e)를 켠다.
#include <QApplication>
#include <QCommandLineParser>

#include "app/app_controller.h"
#include "app/login_dialog.h"
#include "common/media_types.h"
#include "common/product.h"
#include "ui/icons.h"
#include "ui/main_window.h"
#include "ui/theme.h"
#ifdef NVR_E2E_DRIVER
#include <cstdio>

#include "e2e/e2e_driver.h"
#endif

using namespace nvr::client;

int main(int argc, char* argv[]) {
  QApplication app(argc, argv);
  // 로컬 데이터 폴더(appDataDir)가 조직 이름을 따른다 — %LOCALAPPDATA%\OpenNVR.
  QApplication::setApplicationName(QString::fromUtf8(kProductName));
  QApplication::setOrganizationName(QString::fromUtf8(kProductDirName));
  QApplication::setWindowIcon(ui::appIcon());
  registerMetaTypes();
  ui::ThemeManager::instance();  // client.ini 의 테마를 복원해 적용한다

  QCommandLineParser args;
  args.setApplicationDescription(QStringLiteral("%1 클라이언트").arg(QLatin1StringView(kProductName)));
  args.addHelpOption();
  args.addOption({QStringLiteral("server"), QStringLiteral("서버 주소(이중화 노드는 쉼표로)"), QStringLiteral("url")});
  args.addOption({QStringLiteral("user"), QStringLiteral("사용자 이름(비밀번호는 환경 변수 NVR_PASSWORD)"),
                  QStringLiteral("이름")});
  args.addOption({QStringLiteral("overlay"), QStringLiteral("지연 오버레이(요약)를 켠 채 시작")});
#ifdef NVR_E2E_DRIVER
  args.addOption(
      {QStringLiteral("e2e-port"), QStringLiteral("시험 드라이버를 127.0.0.1:<n> 에서 켠다"), QStringLiteral("n")});
#endif
  args.process(app);

  app::AppController::Options options;
  options.latency_overlay = args.isSet(QStringLiteral("overlay"));
  app::AppController controller(options);
#ifdef NVR_E2E_DRIVER
  // 로그인 대화 상자보다 먼저 켜야 시나리오가 로그인부터 조작할 수 있다
  e2e::E2eDriver driver;
  driver.setScreenHost(controller.screenHost());
  if (args.isSet(QStringLiteral("e2e-port"))) {
    bool ok = false;
    const uint port = args.value(QStringLiteral("e2e-port")).toUInt(&ok);
    if (!ok || port == 0 || port > 65535 || !driver.listen(quint16(port))) {
      std::fprintf(stderr, "e2e 드라이버를 켜지 못했다(--e2e-port %s)\n",
                   qPrintable(args.value(QStringLiteral("e2e-port"))));
      return 2;
    }
  }
#endif

  QStringList servers = app::splitServers(args.value(QStringLiteral("server")));
  QString user = args.value(QStringLiteral("user"));
  QString password = qEnvironmentVariable("NVR_PASSWORD");
  // 대화 상자로 받는다. 취소하면 false.
  auto ask = [&](const QString& error) {
    app::LoginDialog dialog(controller.window()->isVisible() ? controller.window() : nullptr);
    dialog.setServers(servers);
    dialog.setUser(user);
    dialog.setError(error);
    if (dialog.exec() != QDialog::Accepted) return false;
    servers = dialog.servers();
    user = dialog.user();
    password = dialog.password();
    return true;
  };
  QObject::connect(&controller, &app::AppController::loginFailed, &controller, [&](const net::ApiError& e) {
    // 신호 처리 중에 모달 루프를 돌리지 않도록 한 번 미룬다.
    QMetaObject::invokeMethod(
        &controller,
        [&, message = e.message] {
          if (ask(QStringLiteral("로그인하지 못했다: %1").arg(message)))
            controller.start(servers, user, password);
          else
            QApplication::quit();
        },
        Qt::QueuedConnection);
  });

  if ((servers.isEmpty() || user.isEmpty() || password.isEmpty()) && !ask({})) return 0;
  controller.start(servers, user, password);
  return QApplication::exec();
}
