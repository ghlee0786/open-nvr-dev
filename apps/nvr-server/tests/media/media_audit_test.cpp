// Media 감사(V4 · V2): 관리프로그램 연결 · 끊김(client.connect · client.disconnect — 세션 · IP · 사유)과 받아들이지 않은
// 세션 토큰의 HELLO(auth.token_reuse — 같은 IP · 토큰 60초 묶음), 자체시험(V8 media 항목).
#include <gtest/gtest.h>

#include "auth/audit_log.h"
#include "auth/auth_service.h"
#include "media/selftest.h"
#include "media_env.h"

using namespace mediatest;

namespace {

class MediaAuditTest : public MediaServerTest {
 protected:
  void configure(media::MediaDeps& deps) override {
    auth::AuditOptions o;
    o.background = false;
    audit_ = auth::AuditLog::open(dir_.path() / "audit.db", std::vector<uint8_t>(32, 0x42), o);
    deps.audit = audit_.get();
    deps.token_reject_reason = [this](const std::string& h) { return h == revoked_hash_ ? std::string("revoked") : ""; };
  }

  nlohmann::json rows(const std::string& action, size_t n) {
    auth::AuditQuery q;
    q.action = action;
    q.sort = "seq";
    q.order = "asc";
    nlohmann::json out;
    waitUntil([&] { return (out = audit_->list(q)).size() >= n; }, 10s);
    return out;
  }

  std::unique_ptr<auth::AuditLog> audit_;
  std::string revoked_hash_;
};

}  // namespace

// U-054 K9 ①(PRD 1455 열람 대장): 재생을 열면 카메라마다 playback.view(category view · 행위자) — detail {camera, from_us, speed,
// via}. via 는 OPEN_PLAYBACK 의 via(normal · instant_replay · alarm), 없으면 normal, 그 밖이면 400.
TEST_F(MediaAuditTest, OpenPlaybackWritesPlaybackViewPerCamera) {
  const int64_t t0 = nvr::dayStartUs("20261020") + 9 * kHour;
  synth_->write(kCamA, t0, 12);
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  c.send(proto::MsgType::OpenPlayback, {{"stream_id", 3}, {"cameras", {kCamA}}, {"start_us", t0 + 2 * kSec}, {"speed", 4.0}});
  const auto v = rows("playback.view", 1);
  ASSERT_EQ(v.size(), 1u);
  EXPECT_EQ(v[0]["category"], "view");
  EXPECT_EQ(v[0]["username"], "admin");
  EXPECT_EQ(v[0]["target"], kCamA);
  EXPECT_EQ(v[0]["detail"]["camera"], kCamA);
  EXPECT_EQ(v[0]["detail"]["from_us"], t0 + 2 * kSec);
  EXPECT_EQ(v[0]["detail"]["speed"], 4.0);
  EXPECT_EQ(v[0]["detail"]["via"], "normal");

  c.send(proto::MsgType::OpenPlayback,
         {{"stream_id", 5}, {"cameras", {kCamA}}, {"start_us", t0 + 4 * kSec}, {"speed", 1.0}, {"via", "instant_replay"}});
  const auto v2 = rows("playback.view", 2);
  ASSERT_EQ(v2.size(), 2u);
  EXPECT_EQ(v2[1]["detail"]["via"], "instant_replay");

  c.send(proto::MsgType::OpenPlayback,
         {{"stream_id", 7}, {"cameras", {kCamA}}, {"start_us", t0 + 4 * kSec}, {"speed", 1.0}, {"via", "secret"}});
  auto err = c.next([](const proto::Message& m) { return m.header.type == proto::MsgType::Error && m.json()["stream_id"] == 7; });
  ASSERT_TRUE(err);
  EXPECT_EQ(err->json()["code"], "bad_request");
  EXPECT_EQ(rows("playback.view", 2).size(), 2u);
}

TEST_F(MediaAuditTest, ConnectAndDisconnectAreAuditedWithSessionIpAndReason) {
  std::string session;
  {
    Client c(server_->port());
    c.send(proto::MsgType::Hello, {{"proto", 1}, {"token", watcher_}, {"client", "nvr-test/0.1"}});
    auto ok = c.next([](const proto::Message& m) { return m.header.type == proto::MsgType::HelloOk; });
    ASSERT_TRUE(ok);
    session = ok->json()["session"].get<std::string>();
    const auto connected = rows("client.connect", 1);
    ASSERT_EQ(connected.size(), 1u);
    EXPECT_EQ(connected[0]["target"], session);
    EXPECT_EQ(connected[0]["username"], "watcher");
    EXPECT_EQ(connected[0]["user_id"], "u-watch");
    EXPECT_EQ(connected[0]["ip"], "127.0.0.1");
    EXPECT_EQ(connected[0]["category"], "auth");
    EXPECT_EQ(connected[0]["detail"]["auth"], "token");
    EXPECT_TRUE(rows("client.disconnect", 0).empty());
  }  // 클라이언트가 닫는다
  const auto gone = rows("client.disconnect", 1);
  ASSERT_EQ(gone.size(), 1u);
  EXPECT_EQ(gone[0]["target"], session);
  EXPECT_EQ(gone[0]["reason"], "peer_closed");
  EXPECT_EQ(gone[0]["ip"], "127.0.0.1");

  // 서버가 멈추며 끊은 연결은 사유 server_stop
  Client c2(server_->port());
  ASSERT_TRUE(c2.hello(admin_));
  ASSERT_EQ(rows("client.connect", 2).size(), 2u);
  server_->stop();
  const auto stopped = rows("client.disconnect", 2);
  ASSERT_EQ(stopped.size(), 2u);
  EXPECT_EQ(stopped[1]["reason"], "server_stop");
  EXPECT_EQ(stopped[1]["username"], "admin");
}

TEST_F(MediaAuditTest, RejectedTokenHelloIsAuditedAsTokenReuseAndBundled) {
  const std::string token = login("watcher", kPw);
  revoked_hash_ = auth::AuthService::tokenHash(token);
  auth_->logout(token);
  for (int i = 0; i < 3; ++i) {
    Client c(server_->port());
    EXPECT_FALSE(c.hello(token));
  }
  {
    Client c(server_->port());
    EXPECT_FALSE(c.hello("not-a-session-token"));
  }
  const auto r = rows("auth.token_reuse", 2);
  ASSERT_EQ(r.size(), 2u);  // 폐기 토큰 세 번은 한 행(60초 묶음), 모르는 토큰은 따로
  EXPECT_EQ(r[0]["reason"], "revoked");
  EXPECT_EQ(r[0]["result"], "denied");
  EXPECT_EQ(r[0]["ip"], "127.0.0.1");
  EXPECT_EQ(r[0]["detail"]["token_hash"], revoked_hash_.substr(0, 8));
  EXPECT_EQ(r[0]["detail"]["ip"], "127.0.0.1");
  EXPECT_EQ(r[0]["detail"]["reason"], "revoked");
  EXPECT_EQ(r[0]["detail"]["count"], 1);
  EXPECT_EQ(r[1]["reason"], "unknown");
  EXPECT_EQ(r[1]["detail"]["token_hash"], auth::AuthService::tokenHash("not-a-session-token").substr(0, 8));
  EXPECT_TRUE(rows("client.connect", 0).empty());  // 인증되지 않은 연결은 연결 행이 없다
}

TEST_F(MediaAuditTest, SelfTestReportsListeningSocketAndConnections) {
  auto provider = media::makeSelfTestProvider(*server_);
  EXPECT_EQ(provider->name(), "media");
  auto r = provider->run();
  EXPECT_TRUE(r.ok) << r.detail;
  EXPECT_NE(r.detail.find(std::to_string(server_->port())), std::string::npos);
  server_->stop();
  EXPECT_FALSE(provider->run().ok);
}
