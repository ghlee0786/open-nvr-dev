// 클라이언트 시험 공용 main — 오프스크린 QApplication 위에서 GoogleTest 를 돈다.
#include <QApplication>
#include <gtest/gtest.h>

#include "common/media_types.h"

int main(int argc, char** argv) {
  // GPU · 실제 모니터 없이 돌아야 한다(ctest 는 ENVIRONMENT 로도 넣지만 직접 실행 · 목록 조회 때를 위해).
  if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
  ::testing::InitGoogleTest(&argc, argv);
  QApplication app(argc, argv);
  QApplication::setApplicationName(QStringLiteral("nvr-client-test"));
  QApplication::setOrganizationName(QStringLiteral("nvr-client"));
  nvr::client::registerMetaTypes();
  return RUN_ALL_TESTS();
}
