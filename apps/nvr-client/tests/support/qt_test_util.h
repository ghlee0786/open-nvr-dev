#pragma once
// 클라이언트 시험 도구(계약 1). #include "support/qt_test_util.h"
#include <functional>

#include <QString>

class QTcpServer;

namespace nvr::client::test {

// 이벤트 루프를 돌리며 pred 가 참이 될 때까지 기다린다(QTest::qWaitFor). 시간이 지나면 false.
bool waitFor(std::function<bool()> pred, int timeout_ms = 5000);
// 조건 대기(시험 공통 규칙의 이름) — waitFor 와 같다. 조건이 맞으면 바로 돌아오므로 상한은 부하를 생각해 넉넉히
// (10초 이상) 준다. 고정 QTest::qWait 뒤에 "일어났다" 를 단언하지 말고 이것으로 그 조건을 기다린다.
bool waitUntil(std::function<bool()> pred, int timeout_ms);
// server 가 127.0.0.1:port 에서 듣게 한다. port 0 이면 OS 임의 포트가 아니라 nvr::test::allocatePort 가 고른
// 포트 슬롯 블록 포트에 bind 한다 — 닫은 뒤에도(close · '죽은 포트' 시험 · 같은 포트로 restart) 그 포트를 다른 시험 ·
// 프로세스의 임의 포트가 가져가지 않는다. 고른 포트를 그새 다른 것이 잡았으면 다음 포트로 몇 번 다시 한다.
bool listenLocal(QTcpServer& server, quint16 port = 0);
// 새 임시 폴더를 만들어 NVR_CLIENT_DATA_DIR 로 두고 그 경로를 돌려준다. 폴더는 프로세스가 끝날 때 지운다.
QString tempDataDir();

}  // namespace nvr::client::test
