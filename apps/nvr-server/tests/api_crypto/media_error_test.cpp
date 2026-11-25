// 암호 모듈 ERROR 에서의 Media HELLO(PRD R12.3 · R15): 토큰 해시 · 티켓 서명을 계산할 수 없어도 프로세스가 끝나지 않고
// crypto_error 로 답하며, 모듈이 돌아오면 다시 붙는다.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>
#include <kcrypto/kcrypto_test.h>

#include "../media/media_env.h"

using namespace mediatest;

namespace {

class MediaCryptoErrorTest : public MediaServerTest {
 protected:
  void SetUp() override {
    kc_test_inject_failure(KC_INJECT_NONE);
    MediaServerTest::SetUp();
  }
  void TearDown() override {
    MediaServerTest::TearDown();
    kc_test_inject_failure(KC_INJECT_NONE);
    kc_init();  // 다음 시험이 APPROVED 에서 시작하게
  }

  json helloReply(const json& hello) {
    Client c(server_->port());
    c.send(proto::MsgType::Hello, hello);
    auto m = c.next([](const proto::Message& m) {
      return m.header.type == proto::MsgType::HelloOk || m.header.type == proto::MsgType::Error;
    });
    if (!m) return {{"code", "no_reply"}};
    return m->header.type == proto::MsgType::Error ? m->json() : json{{"code", "ok"}};
  }
};

}  // namespace

TEST_F(MediaCryptoErrorTest, HelloInErrorIsRefusedAndServerSurvives) {
  Client open(server_->port());
  ASSERT_TRUE(open.hello(watcher_));  // 이미 붙은 연결도 함께 산다
  const std::string ticket =
      media::issueTicket({"u-watch", kCamA, perm::LIVE, 0, 0, nvr::nowUs() + 60 * kSec, sessionOf(watcher_)}, tickets_.current());

  kc_test_inject_failure(KC_INJECT_SELFTEST_KAT);
  EXPECT_NE(kc_selftest(), KC_OK);
  ASSERT_EQ(kc_get_state(), KC_STATE_ERROR);
  // 같은 IP 의 HELLO 실패 차단(분당 10회)에 세지 않는다 — 클라이언트 잘못이 아니다.
  for (int i = 0; i < 12; ++i) {
    const auto e = helloReply({{"proto", 1}, {"token", watcher_}, {"client", "t"}});
    ASSERT_EQ(e["code"], "crypto_error") << i << " " << e.dump();
    EXPECT_EQ(e["fatal"], true);
  }
  EXPECT_NE(helloReply({{"proto", 1}, {"ticket", ticket}, {"client", "t"}})["code"], "ok");

  kc_test_inject_failure(KC_INJECT_NONE);
  ASSERT_EQ(kc_init(), KC_OK);
  EXPECT_EQ(helloReply({{"proto", 1}, {"token", watcher_}, {"client", "t"}})["code"], "ok");
  open.send(proto::MsgType::Ping);
  EXPECT_TRUE(open.next(proto::MsgType::Pong));
}
