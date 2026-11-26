// 시험 지원의 포트 할당(support/qt_test_util.h listenLocal) — 가짜 서버의 listen() 기본은 nvr::test::allocatePort 가
// 고른 포트 슬롯 블록 포트이고, 닫아도(close · '죽은 포트') 그 포트가 다른 할당으로 다시 나오지 않으며, restart 는 같은 포트로 다시 연다.
#include <QTcpServer>
#include <QTcpSocket>
#include <gtest/gtest.h>

#include "support/fake_http_server.h"
#include "support/fake_media_server.h"
#include "support/qt_test_util.h"
#include "support/test_support.h"

using nvr::client::test::FakeHttpServer;
using nvr::client::test::FakeMediaServer;
using nvr::client::test::listenLocal;
using nvr::client::test::waitUntil;

namespace {

constexpr int kWaitMs = 10000;

// 포트 슬롯(계약 1: 슬롯 N = [20000 + 400N, +400), N < 50)의 시험 프로세스 블록 구역(오프셋 [100,400)) 안인가 —
// OS 임의 포트(49152 이상)가 아니다. support/port_slot.h 의 상수를 쓰지 않는 것은 그 이름공간 'slots' 가 Qt 의
// slots 매크로와 부딪쳐 Qt 시험에서는 include 할 수 없기 때문이다.
bool inSlotBlock(quint16 port) {
  const int off = port - 20000;
  return off >= 0 && off < 400 * 50 && off % 400 >= 100;
}

// GET /ping 한 번 — 상태 줄(연결 실패면 빈 값)
QByteArray ping(quint16 port) {
  QTcpSocket s;
  s.connectToHost(QHostAddress::LocalHost, port);
  if (!waitUntil([&] { return s.state() == QAbstractSocket::ConnectedState || s.error() != QAbstractSocket::UnknownSocketError; },
                 kWaitMs) ||
      s.state() != QAbstractSocket::ConnectedState)
    return {};
  s.write("GET /ping HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
  if (!waitUntil([&] { return s.canReadLine(); }, kWaitMs)) return {};
  return s.readLine().trimmed();
}

}  // namespace

TEST(FakeServerPort, ClosedPortIsNotReallocatedAndRestartReopensIt) {
  FakeHttpServer http;
  http.setPlain();  // 포트만 보는 시험 — ping 은 날 소켓이다
  http.route("GET", "/ping", [](const FakeHttpServer::Request&) { return FakeHttpServer::Response::json(200, {{"ok", true}}); });
  ASSERT_TRUE(http.listen());
  const quint16 port = http.port();
  ASSERT_NE(port, 0);
  EXPECT_TRUE(inSlotBlock(port)) << port;
  EXPECT_EQ(ping(port), "HTTP/1.1 200 Fake");

  http.close();  // 노드 장애 · '죽은 포트'
  EXPECT_FALSE(http.isListening());
  EXPECT_TRUE(ping(port).isEmpty());
  // 닫은 포트는 같은 프로세스의 다음 할당에 나오지 않는다 — 다른 가짜 서버가 그 자리를 차지해 '죽은 포트' 가 살아나지 않는다
  for (int i = 0; i < 20; ++i) EXPECT_NE(nvr::test::allocatePort(), port);
  FakeHttpServer other;
  ASSERT_TRUE(other.listen());
  EXPECT_NE(other.port(), port);

  ASSERT_TRUE(http.restart());
  EXPECT_EQ(http.port(), port);
  EXPECT_EQ(ping(port), "HTTP/1.1 200 Fake");
}

TEST(FakeServerPort, MediaAndHttpServersGetDistinctPorts) {
  FakeHttpServer http;
  FakeMediaServer a, b;
  ASSERT_TRUE(http.listen());
  ASSERT_TRUE(a.listen());
  ASSERT_TRUE(b.listen());
  EXPECT_NE(a.port(), 0);
  EXPECT_TRUE(inSlotBlock(http.port())) << http.port();
  EXPECT_TRUE(inSlotBlock(a.port())) << a.port();
  EXPECT_TRUE(inSlotBlock(b.port())) << b.port();
  EXPECT_NE(a.port(), b.port());
  EXPECT_NE(a.port(), http.port());
  EXPECT_NE(b.port(), http.port());
  EXPECT_EQ(a.url(), QStringLiteral("tls://127.0.0.1:%1").arg(a.port()));
}

TEST(FakeServerPort, ExplicitPortIsUsedAsIs) {
  QTcpServer first;
  ASSERT_TRUE(listenLocal(first));
  const quint16 port = first.serverPort();
  ASSERT_NE(port, 0);
  QTcpServer busy;
  EXPECT_FALSE(listenLocal(busy, port));  // 정한 포트는 다른 포트로 바꾸지 않는다
  first.close();
  QTcpServer again;
  ASSERT_TRUE(listenLocal(again, port));
  EXPECT_EQ(again.serverPort(), port);
}
