// Media 권한 회수 · 주기 재검증(PRD R8.8 · R13.6, 작업 목록 M5). 클라이언트는 SSE 를 받지 않는다 — 끊는 것은 서버다.
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>

#include "auth/audit_log.h"
#include "media_env.h"

using namespace mediatest;

namespace {

const std::string kCamD = "bbbbbbbb-0000-4000-8000-000000000004";  // 지역 B — kCamA 와 같은 규칙으로 허용

class MediaRevokeTest : public MediaServerTest {
 protected:
  void configure(media::MediaDeps& deps) override {
    auth::AuditOptions o;
    o.background = false;
    audit_ = auth::AuditLog::open(dir_.path() / "audit.db", std::vector<uint8_t>(32, 0x42), o);
    deps.audit = audit_.get();
    deps.now_us = [this] { return nvr::nowUs() + skew_us_.load(); };
    deps.revalidate_ms = revalidate_ms_;
    deps.no_revoke_notify = no_notify_;
    dto::Camera c;
    c.id = kCamD;
    c.name = kCamD;
    c.host = "10.0.0.1";
    c.region_id = "B";
    db::CameraRepo(*db_).put(c, std::nullopt);
  }

  // 권한 쓰기 라우트(api/routes_users.cpp permWrite)와 같은 순서: 같은 트랜잭션에서 perm_epoch 증가 → 커밋 뒤 알림.
  template <class Fn>
  void permWrite(const std::vector<std::string>& users, Fn&& fn) {
    db_->transaction([&](db::Database&) {
      fn();
      auth_->bumpPermEpoch();
    });
    auth_->notifyPrincipalChanged(users);
  }

  void setWatchRules(std::vector<dto::CameraRule> rules) {
    auto role = db::RoleRepo(*db_).get("role-watch");
    ASSERT_TRUE(role);
    role->camera_rules = std::move(rules);
    permWrite({"u-watch"}, [&] { db::RoleRepo(*db_).put(*role); });
  }

  // 라이브를 열고 첫 FRAME 까지 받는다.
  void openLive(Client& c, uint32_t sid, const std::string& cam) {
    feedGop(cam, 1);
    c.send(proto::MsgType::OpenLive, {{"stream_id", sid}, {"camera", cam}, {"stream", "sub"}});
    auto f = c.next([sid](const proto::Message& m) {
      return (m.header.type == proto::MsgType::Frame && m.header.stream_id == sid) ||
             m.header.type == proto::MsgType::Error;
    });
    ASSERT_TRUE(f);
    ASSERT_EQ(f->header.type, proto::MsgType::Frame) << f->json().dump();
  }

  static std::optional<proto::Message> revoked(Client& c, std::chrono::milliseconds t = 10s) {
    return c.next(
        [](const proto::Message& m) { return m.header.type == proto::MsgType::Error && m.json()["code"] == "revoked"; },
        t);
  }

  nlohmann::json auditRows(size_t n) {
    auth::AuditQuery q;
    q.action = "perm.revoke";
    nlohmann::json rows;
    waitUntil([&] { return (rows = audit_->list(q)).size() >= n; }, 10s);
    return rows;
  }

  std::unique_ptr<auth::AuditLog> audit_;
  std::atomic<int64_t> skew_us_{0};
  int revalidate_ms_ = 0;  // 0 이면 정책의 300초 — 이 fixture 는 알림 경로만 본다
  bool no_notify_ = false;
};

// 알림 경로를 끄고 재검증 주기만 짧게 — 알림을 놓쳐도 주기 재검증이 상한임을 본다.
class MediaRevalidateTest : public MediaRevokeTest {
 protected:
  MediaRevalidateTest() {
    revalidate_ms_ = 200;
    no_notify_ = true;
  }
};

}  // namespace

TEST_F(MediaRevokeTest, LiveRemovalRevokesOnlyThatStreamWithinOneSecond) {
  Client c(server_->port());
  ASSERT_TRUE(c.hello(watcher_));
  openLive(c, 1, kCamA);
  openLive(c, 2, kCamD);

  const auto t0 = std::chrono::steady_clock::now();
  setWatchRules({{"region", "A", perm::LIVE | perm::PLAYBACK, 0},
                 {"camera", kCamB, 0, perm::LIVE | perm::PLAYBACK},
                 {"camera", kCamA, 0, perm::LIVE}});
  auto e = revoked(c);
  ASSERT_TRUE(e);
  EXPECT_LT(c.lastRxAt() - t0, 1s);
  auto j = e->json();
  EXPECT_EQ(j["stream_id"], 1);
  EXPECT_EQ(j["fatal"], false);
  EXPECT_EQ(j["details"]["reason"], "perm_changed");
  EXPECT_TRUE(waitUntil([&] { return ctl_.rel(kCamA, 1) == 1; }, 10s));  // 채널 구독을 놓았다

  // 다른 스트림 · 연결은 살아 있다.
  feedGop(kCamD, 1, 30);
  EXPECT_TRUE(c.next([](const proto::Message& m) {
    return m.header.type == proto::MsgType::Frame && m.header.stream_id == 2;
  }, 10s));
  // 잃은 권한으로는 다시 열 수 없다(연결의 권한 스냅숏도 새로 읽었다).
  c.send(proto::MsgType::OpenLive, {{"stream_id", 3}, {"camera", kCamA}, {"stream", "sub"}});
  auto again = errorFor(c, 3);
  ASSERT_TRUE(again);
  EXPECT_EQ(again->json()["code"], "forbidden");

  auto rows = auditRows(1);
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0]["target"], "u-watch");
  EXPECT_EQ(rows[0]["reason"], "perm_changed");
  EXPECT_EQ(rows[0]["category"], "perm");
  EXPECT_EQ(rows[0]["detail"]["camera"], kCamA);
  EXPECT_EQ(rows[0]["detail"]["stream_id"], 1);
}

TEST_F(MediaRevokeTest, DisabledAccountClosesTokenAndTicketConnections) {
  Client tok(server_->port());
  ASSERT_TRUE(tok.hello(watcher_));
  openLive(tok, 1, kCamA);

  // HELLO 티켓으로 붙은 연결도 그 세션의 계정 상태로 끊는다.
  media::MediaTicket t{"u-watch", kCamA, perm::LIVE, 0, 0, nvr::nowUs() + 60 * kSec, sessionOf(watcher_)};
  Client tkt(server_->port());
  tkt.send(proto::MsgType::Hello, {{"proto", 1}, {"ticket", media::issueTicket(t, std::vector<uint8_t>(32, 0x11))}});
  ASSERT_TRUE(tkt.next(proto::MsgType::HelloOk));
  openLive(tkt, 1, kCamA);

  // PUT /users 의 비활성화와 같은 순서: 권한 쓰기 → 알림 → 세션 정리
  auto u = db::UserRepo(*db_).get("u-watch");
  ASSERT_TRUE(u);
  u->enabled = false;
  permWrite({"u-watch"}, [&] { db::UserRepo(*db_).put(*u, std::nullopt); });
  auth_->dropSessions("u-watch");

  for (Client* c : {&tok, &tkt}) {
    auto e = revoked(*c);
    ASSERT_TRUE(e);
    EXPECT_EQ(e->json()["fatal"], true);
    EXPECT_EQ(e->json()["details"]["reason"], "account_disabled");
    EXPECT_TRUE(c->waitClosed(10s));
  }
  auto rows = auditRows(2);
  ASSERT_GE(rows.size(), 2u);
  for (const auto& r : rows) {
    EXPECT_EQ(r["target"], "u-watch");
    EXPECT_EQ(r["reason"], "account_disabled");
  }
}

// HELLO 티켓 연결도 권한을 잃은 뒤에는 (티켓이 살아 있어도) 티켓 없는 OPEN 이 지금 권한으로 거부된다.
TEST_F(MediaRevokeTest, TicketConnectionCannotReopenAfterRevocation) {
  auto ticketHello = [&](Client& c, uint32_t ops, int64_t from, int64_t to) {
    media::MediaTicket t{"u-watch", kCamA, ops, from, to, nvr::nowUs() + 60 * kSec, sessionOf(watcher_)};
    c.send(proto::MsgType::Hello, {{"proto", 1}, {"ticket", media::issueTicket(t, std::vector<uint8_t>(32, 0x11))}});
    return c.next(proto::MsgType::HelloOk).has_value();
  };
  Client live(server_->port()), pb(server_->port());
  ASSERT_TRUE(ticketHello(live, perm::LIVE, 0, 0));
  ASSERT_TRUE(ticketHello(pb, perm::PLAYBACK, nvr::nowUs() - kHour, nvr::nowUs()));
  openLive(live, 1, kCamA);
  setWatchRules({{"region", "A", perm::LIVE | perm::PLAYBACK, 0}, {"camera", kCamA, 0, perm::LIVE | perm::PLAYBACK}});
  auth_->notifyPrincipalChanged({"u-watch"});
  auto e = revoked(live);
  ASSERT_TRUE(e);
  EXPECT_EQ(e->json()["details"]["reason"], "perm_changed");

  live.send(proto::MsgType::OpenLive, {{"stream_id", 2}, {"camera", kCamA}, {"stream", "sub"}});
  auto again = errorFor(live, 2);
  ASSERT_TRUE(again);
  EXPECT_EQ(again->json()["code"], "forbidden");
  pb.send(proto::MsgType::OpenPlayback, {{"stream_id", 3}, {"cameras", {kCamA}}, {"start_us", nvr::nowUs() - 60 * kSec}});
  auto p = errorFor(pb, 3);
  ASSERT_TRUE(p);
  EXPECT_EQ(p->json()["code"], "forbidden");
}

// 티켓의 구간보다 지금 재생 하한이 늦어졌으면 티켓 없는 OPEN 은 하한으로 본다.
TEST_F(MediaRevokeTest, TicketConnectionPlaybackFollowsCurrentFloor) {
  media::MediaTicket t{"u-watch", kCamA, perm::PLAYBACK, nvr::nowUs() - 5 * kHour, nvr::nowUs(),
                       nvr::nowUs() + 60 * kSec, sessionOf(watcher_)};
  Client c(server_->port());
  c.send(proto::MsgType::Hello, {{"proto", 1}, {"ticket", media::issueTicket(t, std::vector<uint8_t>(32, 0x11))}});
  ASSERT_TRUE(c.next(proto::MsgType::HelloOk));
  c.send(proto::MsgType::OpenPlayback, {{"stream_id", 3}, {"cameras", {kCamA}}, {"start_us", nvr::nowUs() - 4 * kHour}});
  auto p = errorFor(c, 3);
  ASSERT_TRUE(p);
  EXPECT_EQ(p->json()["code"], "playback_limit");  // 프로파일의 재생 제한은 2시간
}

TEST_F(MediaRevokeTest, EndedSessionClosesConnection) {
  Client c(server_->port());
  ASSERT_TRUE(c.hello(watcher_));
  openLive(c, 1, kCamA);
  auth_->logout(watcher_);  // SessionState::ended 알림
  auto e = revoked(c);
  ASSERT_TRUE(e);
  EXPECT_EQ(e->json()["fatal"], true);
  EXPECT_EQ(e->json()["details"]["reason"], "token_revoked");
  EXPECT_TRUE(c.waitClosed(10s));
}

TEST_F(MediaRevokeTest, CameraMovedToForbiddenRegionIsRevoked) {
  Client c(server_->port());
  ASSERT_TRUE(c.hello(watcher_));
  openLive(c, 1, kCamA);
  auto cam = db::CameraRepo(*db_).get(kCamA);
  ASSERT_TRUE(cam);
  cam->region_id = "C";  // 규칙 없는 지역
  permWrite(auth_->activeUsers(), [&] { db::CameraRepo(*db_).put(*cam, std::nullopt); });
  auto e = revoked(c);
  ASSERT_TRUE(e);
  EXPECT_EQ(e->json()["stream_id"], 1);
  EXPECT_EQ(e->json()["fatal"], false);
}

TEST_F(MediaRevalidateTest, RevalidationRevokesWithoutNotification) {
  Client c(server_->port());
  ASSERT_TRUE(c.hello(watcher_));
  openLive(c, 1, kCamA);
  openLive(c, 2, kCamD);
  setWatchRules({{"region", "A", perm::LIVE | perm::PLAYBACK, 0},
                 {"camera", kCamB, 0, perm::LIVE | perm::PLAYBACK},
                 {"camera", kCamA, 0, perm::LIVE}});
  auto e = revoked(c);
  ASSERT_TRUE(e);
  EXPECT_EQ(e->json()["stream_id"], 1);
  EXPECT_EQ(e->json()["fatal"], false);

  // 알림도 세션 정리도 없이 계정만 비활성 — 주기 재검증이 세션을 다시 보고 연결을 끊는다.
  auto u = db::UserRepo(*db_).get("u-watch");
  ASSERT_TRUE(u);
  u->enabled = false;
  db::UserRepo(*db_).put(*u, std::nullopt);
  auto fatal = revoked(c);
  ASSERT_TRUE(fatal);
  EXPECT_EQ(fatal->json()["fatal"], true);
  EXPECT_EQ(fatal->json()["details"]["reason"], "account_disabled");
  EXPECT_TRUE(c.waitClosed(10s));
}

TEST_F(MediaRevalidateTest, PlaybackOutsideLimitWindowClosesOnRevalidation) {
  const int64_t now = nvr::nowUs();
  synth_->write(kCamA, now - 2 * kHour + 60 * kSec, 120);
  Client c(server_->port());
  ASSERT_TRUE(c.hello(watcher_));
  const int64_t start = now - 2 * kHour + 70 * kSec;
  c.send(proto::MsgType::OpenPlayback, {{"stream_id", 7}, {"cameras", {kCamA}}, {"start_us", start}, {"speed", 1.0}});
  auto f = c.next([](const proto::Message& m) {
    return m.header.type == proto::MsgType::Frame || m.header.type == proto::MsgType::Error;
  });
  ASSERT_TRUE(f);
  ASSERT_EQ(f->header.type, proto::MsgType::Frame) << f->json().dump();

  // 1시간이 지난 것으로 — 재생 하한(지금 − 2시간)이 재생 위치를 넘는다.
  skew_us_ = kHour;
  auto e = revoked(c);
  ASSERT_TRUE(e);
  auto j = e->json();
  EXPECT_EQ(j["stream_id"], 7);
  EXPECT_EQ(j["fatal"], false);
  EXPECT_EQ(j["details"]["reason"], "playback_limit");
  EXPECT_GT(j["details"]["allowed_from_us"].get<int64_t>(), start);
  auto rows = auditRows(1);
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0]["reason"], "playback_limit");
}
