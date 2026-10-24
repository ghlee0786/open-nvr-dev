#include "common/paths.h"

#include <QDir>
#include <QStandardPaths>

namespace nvr::client {

QString appDataDir() {
  QString dir = qEnvironmentVariable("NVR_CLIENT_DATA_DIR");
  if (dir.isEmpty()) dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
  QDir().mkpath(dir);
  return dir;
}

}  // namespace nvr::client
