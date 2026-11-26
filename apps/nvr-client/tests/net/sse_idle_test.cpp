// S16 · PRD R7.7(1084) · SSE(1728) — 서버는 2초마다 ": keepalive" 를 보내고, 클라이언트는 5초 동안 아무것도 못 받으면
// 끊김으로 본다(연결이 열린 채 조용히 멈춘 서버 · 중간 장비에서 알람이 안 오는데 화면은 정상처럼 보이는 것을 막는다).
#include <QElapsedTimer>
#include <QSignalSpy>
#include <QTest>
#include <gtest/gtest.h>

#include "net/sse_client.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"

using namespace nvr::client;
using test::FakeHttpServer;
using test::waitFor;
using Response = FakeHttpServer::Response;

namespace {

struct SseIdle : ::testing::Test {
  FakeHttpServer server;
  net::SseClient sse;

  void SetUp() override {
    test::tempDataDir();
    ASSERT_TRUE(server.listen());
    server.route("GET", "/api/v1/events/stream", [](const auto&) { return Response::sseStream(); });
    sse.setBaseUrl(server.url());
  }
};

}  // namespace

// 연결을 연 채 침묵 → 5초 남짓에 끊김 · 그 뒤 다시 연결한다
TEST_F(SseIdle, SilentOpenStreamIsDisconnectedAfterFiveSeconds) {
  server.setSseKeepalive(false);
  QSignalSpy connected(&sse, &net::SseClient::connected), lost(&sse, &net::SseClient::disconnected);
  sse.start();
  ASSERT_TRUE(waitFor([&] { return connected.count() == 1; }, 10000));
  QElapsedTimer t;
  t.start();
  ASSERT_TRUE(waitFor([&] { return lost.count() == 1; }, 10000)) << "조용한 스트림을 끊김으로 보지 않았다";
  EXPECT_GE(t.elapsed(), 4500);
  EXPECT_LE(t.elapsed(), 7500);
  EXPECT_TRUE(lost.at(0).at(0).toString().contains(QStringLiteral("5초"))) << lost.at(0).at(0).toString().toStdString();
  EXPECT_FALSE(sse.isConnected());
  // 다시 연결(1초 백오프)
  EXPECT_TRUE(waitFor([&] { return connected.count() == 2; }, 10000));
  sse.stop();
}

// keepalive 가 오는 동안은(이벤트가 없어도) 끊지 않는다
TEST_F(SseIdle, KeepaliveKeepsStreamOpen) {
  QSignalSpy connected(&sse, &net::SseClient::connected), lost(&sse, &net::SseClient::disconnected);
  sse.start();
  ASSERT_TRUE(waitFor([&] { return connected.count() == 1; }, 10000));
  QTest::qWait(7500);
  EXPECT_EQ(lost.count(), 0);
  EXPECT_TRUE(sse.isConnected());
  sse.stop();
}
