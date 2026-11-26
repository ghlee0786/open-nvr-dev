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
