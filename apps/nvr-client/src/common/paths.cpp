#include "common/paths.h"

#include <QCoreApplication>
#include <QDir>
#include <QStandardPaths>

#include "common/product.h"

namespace nvr::client {

namespace {
QString& settingsDirOverride() {
  static QString dir;
  return dir;
}
}  // namespace

void setSettingsDir(const QString& dir) { settingsDirOverride() = dir.isEmpty() ? QString() : QDir(dir).absolutePath(); }

QString appDataDir() {
  QString dir = settingsDirOverride();
  if (dir.isEmpty()) dir = qEnvironmentVariable("NVR_CLIENT_DATA_DIR");
  if (dir.isEmpty()) {
    // 설치판 경로 규칙대로 앱 이름 단계 없이 <GenericDataLocation>/<조직>: Windows %LOCALAPPDATA%\OpenNVR.
    // 조직 이름이 없으면 제품 폴더 이름을 쓴다(시험은 자기 조직 이름을 둬 설치판 폴더와 섞이지 않는다).
    QString org = QCoreApplication::organizationName();
    if (org.isEmpty()) org = QString::fromUtf8(kProductDirName);
    dir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QLatin1Char('/') + org;
  }
  QDir().mkpath(dir);
  return dir;
}

}  // namespace nvr::client
