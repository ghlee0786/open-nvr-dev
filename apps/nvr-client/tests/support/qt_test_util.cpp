#include "support/qt_test_util.h"

#include <memory>
#include <vector>

#include <QDir>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTest>

#include "support/test_support.h"

namespace nvr::client::test {

bool waitFor(std::function<bool()> pred, int timeout_ms) { return QTest::qWaitFor(pred, timeout_ms); }

bool waitUntil(std::function<bool()> pred, int timeout_ms) { return waitFor(std::move(pred), timeout_ms); }

bool listenLocal(QTcpServer& server, quint16 port) {
  if (port != 0) return server.listen(QHostAddress::LocalHost, port);
  for (int attempt = 0; attempt < 5; ++attempt)
    if (server.listen(QHostAddress::LocalHost, nvr::test::allocatePort())) return true;
  return false;
}

QString tempDataDir() {
  static std::vector<std::unique_ptr<QTemporaryDir>> dirs;
  auto& dir = dirs.emplace_back(std::make_unique<QTemporaryDir>(QDir::tempPath() + "/nvr-client-test-XXXXXX"));
  const QString path = dir->path();
  // Windows 의 qputenv 는 로컬 코드 페이지로 넣고 qEnvironmentVariable 은 와이드로 읽으므로 toLocal8Bit 로 맞춘다.
  qputenv("NVR_CLIENT_DATA_DIR", path.toLocal8Bit());
  return path;
}

}  // namespace nvr::client::test
