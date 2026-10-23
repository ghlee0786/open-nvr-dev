#pragma once
// 클라이언트 시험 도구(계약 1). #include "support/qt_test_util.h"
#include <functional>

#include <QString>

namespace nvr::client::test {

// 이벤트 루프를 돌리며 pred 가 참이 될 때까지 기다린다(QTest::qWaitFor). 시간이 지나면 false.
bool waitFor(std::function<bool()> pred, int timeout_ms = 5000);
// 새 임시 폴더를 만들어 NVR_CLIENT_DATA_DIR 로 두고 그 경로를 돌려준다. 폴더는 프로세스가 끝날 때 지운다.
QString tempDataDir();

}  // namespace nvr::client::test
