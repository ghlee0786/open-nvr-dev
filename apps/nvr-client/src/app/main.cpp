// nvr-client 진입점 — 최소 골격. 조립(AppController)은 c11 이 채운다.
#include <QApplication>
#include <QMainWindow>

#include "common/media_types.h"

int main(int argc, char* argv[]) {
  QApplication app(argc, argv);
  // QStandardPaths(appDataDir) · QSettings 경로가 이 이름을 따른다.
  QApplication::setApplicationName(QStringLiteral("nvr-client"));
  QApplication::setOrganizationName(QStringLiteral("nvr-client"));
  nvr::client::registerMetaTypes();

  QMainWindow window;
  window.setWindowTitle(QStringLiteral("NVR 클라이언트"));
  window.resize(1280, 800);
  window.show();
  return app.exec();
}
