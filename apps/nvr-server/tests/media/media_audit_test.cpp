// Media 감사(V4 · V2): 관리프로그램 연결 · 끊김(client.connect · client.disconnect — 세션 · IP · 사유)과 받아들이지 않은
// 세션 토큰의 HELLO(auth.token_reuse — 같은 IP · 토큰 60초 묶음), 자체시험(V8 media 항목). 시청 기록(U5 — live.view 는
// 카메라별 세션 단위 시작 · 종료, playback.view 는 스트림마다 시작 · 종료, 감사 저장소가 가득 차면 재생은 audit_full).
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
    o.max_bytes = max_bytes_;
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
  int64_t max_bytes_ = int64_t{1024} << 20;
};

// 감사 저장소를 작게 잡는다(가득 참 시험).
class MediaAuditFullTest : public MediaAuditTest {
 protected:
  void SetUp() override {
    max_bytes_ = 128 << 10;
    MediaAuditTest::SetUp();
  }
};

}  // namespace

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

TEST_F(MediaAuditTest, LiveViewIsOneStartAndEndPerCameraAndConnection) {
  feedGop(kCamA, 1);
  feedGop(kCamA, 0);
  Client c(server_->port());
  ASSERT_TRUE(c.hello(watcher_));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "sub"}});
  ASSERT_TRUE(c.next(proto::MsgType::StreamInfo));
  const auto start = rows("live.view", 1);
  ASSERT_EQ(start.size(), 1u);
  EXPECT_EQ(start[0]["target"], kCamA);
  EXPECT_EQ(start[0]["username"], "watcher");
  EXPECT_EQ(start[0]["ip"], "127.0.0.1");
  EXPECT_EQ(start[0]["category"], "view");
  EXPECT_EQ(start[0]["detail"]["phase"], "start");
  EXPECT_EQ(start[0]["detail"]["stream"], "sub");

  // 같은 연결에서 같은 카메라를 더 열거나(main) 하나를 닫아도 시청은 이어진다 — 행이 늘지 않는다.
  c.send(proto::MsgType::OpenLive, {{"stream_id", 2}, {"camera", kCamA}, {"stream", "main"}});
  ASSERT_TRUE(c.next([](const proto::Message& m) {
    return m.header.type == proto::MsgType::StreamInfo && m.header.stream_id == 2;
  }));
  c.send(proto::MsgType::Close, {{"stream_id", 1}});
  c.send(proto::MsgType::Ping);
  ASSERT_TRUE(c.next(proto::MsgType::Pong));
  EXPECT_EQ(rows("live.view", 0).size(), 1u);

  // 마지막 스트림을 닫으면 끝 행
  c.send(proto::MsgType::Close, {{"stream_id", 2}});
  const auto both = rows("live.view", 2);
  ASSERT_EQ(both.size(), 2u);
  EXPECT_EQ(both[1]["detail"]["phase"], "end");
  EXPECT_EQ(both[1]["detail"]["start_us"], start[0]["detail"]["start_us"]);
  EXPECT_GE(both[1]["detail"]["end_us"].get<int64_t>(), both[1]["detail"]["start_us"].get<int64_t>());

  // prefetch 는 시청이 아니다 — play 로 보이기 시작할 때 시작 행, 연결이 끊기면 끝 행
  c.send(proto::MsgType::OpenLive, {{"stream_id", 3}, {"camera", kCamA}, {"stream", "sub"}, {"prefetch", true}});
  ASSERT_TRUE(c.next([](const proto::Message& m) {
    return m.header.type == proto::MsgType::StreamInfo && m.header.stream_id == 3;
  }));
  EXPECT_EQ(rows("live.view", 0).size(), 2u);
  c.send(proto::MsgType::Control, {{"stream_id", 3}, {"op", "play"}});
  ASSERT_EQ(rows("live.view", 3).size(), 3u);
  EXPECT_EQ(rows("live.view", 3)[2]["detail"]["phase"], "start");
}

TEST_F(MediaAuditTest, LiveViewEndsWhenTheConnectionCloses) {
  feedGop(kCamA, 1);
  {
    Client c(server_->port());
    ASSERT_TRUE(c.hello(watcher_));
    c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "sub"}});
    ASSERT_TRUE(c.next(proto::MsgType::StreamInfo));
    ASSERT_EQ(rows("live.view", 1).size(), 1u);
  }
  const auto r = rows("live.view", 2);
  ASSERT_EQ(r.size(), 2u);
  EXPECT_EQ(r[1]["detail"]["phase"], "end");
  // 끝 행은 연결 끊김 행보다 앞이다.
  const auto gone = rows("client.disconnect", 1);
  ASSERT_EQ(gone.size(), 1u);
  EXPECT_LT(r[1]["seq"].get<int64_t>(), gone[0]["seq"].get<int64_t>());
}

TEST_F(MediaAuditTest, PlaybackViewHasStartAndEndWithRangeAndSpeed) {
  const int64_t start = nvr::nowUs() - kHour;
  Client c(server_->port());
  ASSERT_TRUE(c.hello(watcher_));
  c.send(proto::MsgType::OpenPlayback, {{"stream_id", 4}, {"cameras", {kCamA}}, {"start_us", start}, {"speed", 2.0}});
  const auto open = rows("playback.view", 1);
  ASSERT_EQ(open.size(), 1u);
  EXPECT_EQ(open[0]["target"], kCamA);
  EXPECT_EQ(open[0]["username"], "watcher");
  EXPECT_EQ(open[0]["category"], "view");
  EXPECT_EQ(open[0]["detail"]["phase"], "start");
  EXPECT_EQ(open[0]["detail"]["from_us"], start);
  EXPECT_EQ(open[0]["detail"]["speed"], 2.0);
  c.send(proto::MsgType::Close, {{"stream_id", 4}});
  const auto r = rows("playback.view", 2);
  ASSERT_EQ(r.size(), 2u);
  EXPECT_EQ(r[1]["detail"]["phase"], "end");
  EXPECT_EQ(r[1]["detail"]["from_us"], start);
  EXPECT_GE(r[1]["detail"]["to_us"].get<int64_t>(), start);
}

TEST_F(MediaAuditFullTest, FullAuditRefusesPlaybackButKeepsLive) {
  auth::AuditEvent big;
  big.action = "camera.update";
  big.detail = {{"blob", std::string(2000, 'x')}};
  for (int i = 0; i < 500 && !audit_->auditFull(); ++i) ASSERT_TRUE(audit_->write(big));
  ASSERT_TRUE(audit_->auditFull());

  feedGop(kCamA, 1);
  Client c(server_->port());
  ASSERT_TRUE(c.hello(watcher_));
  c.send(proto::MsgType::OpenPlayback,
         {{"stream_id", 5}, {"cameras", {kCamA}}, {"start_us", nvr::nowUs() - kHour}, {"speed", 1.0}});
  auto err = errorFor(c, 5);
  ASSERT_TRUE(err);
  EXPECT_EQ(err->json()["code"], "audit_full");
  EXPECT_TRUE(rows("playback.view", 0).empty());

  c.send(proto::MsgType::OpenLive, {{"stream_id", 6}, {"camera", kCamA}, {"stream", "sub"}});
  ASSERT_TRUE(c.next([](const proto::Message& m) {
    return m.header.type == proto::MsgType::StreamInfo && m.header.stream_id == 6;
  }));
  EXPECT_EQ(rows("live.view", 1).size(), 1u);  // 라이브 시청 기록은 예약 영역에
}
