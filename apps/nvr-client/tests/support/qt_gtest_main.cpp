// 클라이언트 시험 공용 main — 오프스크린 QApplication 위에서 GoogleTest 를 돈다.
#include <QApplication>
#include <gtest/gtest.h>

#include "common/media_types.h"
#include "support/qt_test_util.h"

int main(int argc, char** argv) {
  // GPU · 실제 모니터 없이 돌아야 한다(ctest 는 ENVIRONMENT 로도 넣지만 직접 실행 · 목록 조회 때를 위해).
  if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
  ::testing::InitGoogleTest(&argc, argv);
  QApplication app(argc, argv);
  QApplication::setApplicationName(QStringLiteral("nvr-client-test"));
  QApplication::setOrganizationName(QStringLiteral("nvr-client"));
  nvr::client::registerMetaTypes();
  // 시험이 따로 정하지 않아도 클라이언트 로컬 상태(client.ini · nodes.json · layout-cache.json …)는 이 프로세스의 임시
  // 폴더로 — 사용자 폴더(%LOCALAPPDATA%)를 건드리지 않고, 동시에 도는 다른 시험 프로세스와 섞이지 않는다.
  nvr::client::test::tempDataDir();
  return RUN_ALL_TESTS();
}
