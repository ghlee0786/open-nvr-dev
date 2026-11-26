// Media 세션 상태 가드(PRD R8.5 · R8.6 · R13, 작업 목록 U2): 잠긴 세션 · 비밀번호 변경 대기 · 금지 이름 변경 대기 토큰의
// HELLO 거부, 열린 연결의 세션 잠금(화면 잠금은 FRAME 멈춤 · 조작 잠금은 라이브 유지 · 재생 거부)과 풀린 뒤 다시 받기.
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>

#include "media/endpoint_routes.h"
#include "media_env.h"

using namespace mediatest;

namespace {

class MediaSessionGuardTest : public MediaServerTest {
 protected:
  auth::AuthOptions authOptions() override {
    auth::AuthOptions o{1000};
    o.now_us = [this] { return nvr::nowUs() + skew_us_.load(); };
    o.certified = certified_;
    return o;
  }

  // HELLO 를 보내고 ERROR 를 받으면 그 JSON, HELLO_OK 면 null.
  static json helloError(Client& c, const std::string& token) {
    c.send(proto::MsgType::Hello, {{"proto", 1}, {"token", token}, {"client", "nvr-test/0.1"}});
    auto m = c.next([](const proto::Message& m) {
      return m.header.type == proto::MsgType::HelloOk || m.header.type == proto::MsgType::Error;
    });
    if (!m) return {{"code", "no_reply"}};
    return m->header.type == proto::MsgType::Error ? m->json() : json();
  }

  // 라이브를 열고 첫 FRAME 까지 받는다.
  void openLive(Client& c, uint32_t sid) {
    feedGop(kCamA, 1);
    c.send(proto::MsgType::OpenLive, {{"stream_id", sid}, {"camera", kCamA}, {"stream", "sub"}});
    ASSERT_TRUE(frameOf(c, sid, 5s));
  }

  static std::optional<proto::Message> frameOf(Client& c, uint32_t sid, std::chrono::milliseconds t) {
    return c.next(
        [sid](const proto::Message& m) { return m.header.type == proto::MsgType::Frame && m.header.stream_id == sid; },
        t);
  }

  static std::optional<proto::Message> sessionLocked(Client& c) {
    return c.next([](const proto::Message& m) {
      return m.header.type == proto::MsgType::Error && m.json()["code"] == "session_locked";
    });
  }

  // GOP 를 거듭 넣으며 sid 의 FRAME 을 기다린다(잠금이 풀린 알림이 Media 에 닿을 때까지).
  bool framesResume(Client& c, uint32_t sid) {
    for (int i = 0; i < 25; ++i) {
      feedGop(kCamA, 1, 1000 + i * 30);
      if (frameOf(c, sid, 200ms)) return true;
    }
    return false;
  }

  std::atomic<int64_t> skew_us_{0};
  bool certified_ = false;
};

// 미디어 티켓(R19.6 의 sid)도 그 티켓을 받은 세션의 잠금 · 종료를 따른다. 티켓은 REST 로 받는다.
class MediaTicketGuardTest : public MediaSessionGuardTest {
 protected:
  void SetUp() override {
    MediaSessionGuardTest::SetUp();
    api_ = std::make_unique<api::ApiServer>(*auth_);
    media::registerEndpointRoutes(*api_, *perms_, tickets_,
                                  {"tcp://127.0.0.1:" + std::to_string(server_->port()), "node-1", {},
                                   [this] { return auth_->permEpoch(); }});
    ASSERT_TRUE(api_->start("127.0.0.1", nvr::test::allocatePort()));
  }
  void TearDown() override {
    if (api_) api_->stop();
    MediaSessionGuardTest::TearDown();
  }
  std::string ticketFor(const std::string& token, const std::string& mode) {
    httplib::Client http("127.0.0.1", api_->port());
    auto r = http.Get("/api/v1/cameras/" + kCamA + "/media-endpoint?mode=" + mode,
                      httplib::Headers{{"Authorization", "Bearer " + token}});
    EXPECT_TRUE(r && r->status == 200) << (r ? r->body : "연결 실패");
    return r && r->status == 200 ? json::parse(r->body)["ticket"].get<std::string>() : "";
  }
  static json ticketHello(Client& c, const std::string& ticket) {
    c.send(proto::MsgType::Hello, {{"proto", 1}, {"ticket", ticket}, {"client", "nvr-test/0.1"}});
    auto m = c.next([](const proto::Message& m) {
      return m.header.type == proto::MsgType::HelloOk || m.header.type == proto::MsgType::Error;
    });
    if (!m) return {{"code", "no_reply"}};
    return m->header.type == proto::MsgType::Error ? m->json() : json();
  }
  void setLockMode(const std::string& mode) {
    auto pol = auth_->policy();
    pol.lock_mode = mode;
    auth_->setPolicy(pol);
  }

  std::unique_ptr<api::ApiServer> api_;
};

class MediaRenameGuardTest : public MediaSessionGuardTest {
 protected:
  MediaRenameGuardTest() { certified_ = true; }  // 고정 이름 admin 에 must_rename 이 걸린다
};

}  // namespace

// 유휴 잠금(업무 세션 기본 10분)된 세션 토큰의 HELLO 는 session_locked 로 닫히고, 잠금을 풀면 다시 붙는다.
TEST_F(MediaSessionGuardTest, IdleLockedSessionHelloIsRefusedUntilUnlocked) {
  skew_us_ = 11 * 60 * kSec;
  {
    Client c(server_->port());
    auto e = helloError(c, watcher_);
    EXPECT_EQ(e["code"], "session_locked") << e.dump();
    EXPECT_EQ(e["fatal"], true);
    EXPECT_TRUE(c.waitClosed());
  }
  ASSERT_TRUE(auth_->unlock(watcher_, kPw));
  Client c(server_->port());
  EXPECT_TRUE(c.hello(watcher_));
}

// 비밀번호 변경 대기 세션의 HELLO 는 password_change_required 로 닫히고, 바꾼 뒤에는 붙는다.
TEST_F(MediaSessionGuardTest, MustChangePasswordHelloIsRefusedUntilChanged) {
  auth_->setPassword("u-watch", kPw, /*must_change=*/true);
  {
    Client c(server_->port());
    auto e = helloError(c, watcher_);
    EXPECT_EQ(e["code"], "password_change_required") << e.dump();
    EXPECT_EQ(e["fatal"], true);
    EXPECT_TRUE(c.waitClosed());
  }
  auto p = auth_->validate(watcher_);
  ASSERT_TRUE(p);
  ASSERT_TRUE(auth_->changePassword("u-watch", kPw, "Gr8!Tulip#xq", p->session_id));
  Client c(server_->port());
  EXPECT_TRUE(c.hello(watcher_));
}

// 인증 구성의 금지 이름 계정(must_rename)은 HELLO 가 rename_required 로 닫힌다.
TEST_F(MediaRenameGuardTest, ReservedNameAccountHelloIsRefused) {
  Client c(server_->port());
  auto e = helloError(c, admin_);
  EXPECT_EQ(e["code"], "rename_required") << e.dump();
  EXPECT_EQ(e["fatal"], true);
  EXPECT_TRUE(c.waitClosed());
}

// 화면 잠금: 열린 연결에 ERROR{session_locked}(연결 유지) 뒤 FRAME 이 멈추고 새 OPEN 은 거부, 풀리면 라이브가 다시 온다.
TEST_F(MediaSessionGuardTest, ScreenLockStopsFramesAndUnlockResumes) {
  Client c(server_->port());
  ASSERT_TRUE(c.hello(watcher_));
  openLive(c, 1);

  ASSERT_TRUE(auth_->lock(watcher_));
  auto e = sessionLocked(c);
  ASSERT_TRUE(e);
  EXPECT_EQ(e->json()["fatal"], false);
  EXPECT_EQ(e->json()["details"]["lock_mode"], "screen");

  feedGop(kCamA, 1, 30);
  EXPECT_FALSE(frameOf(c, 1, 800ms));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 2}, {"camera", kCamA}, {"stream", "sub"}});
  auto open = errorFor(c, 2);
  ASSERT_TRUE(open);
  EXPECT_EQ(open->json()["code"], "session_locked");
  c.send(proto::MsgType::OpenPlayback, {{"stream_id", 3}, {"cameras", {kCamA}}, {"start_us", nvr::nowUs()}});
  auto pb = errorFor(c, 3);
  ASSERT_TRUE(pb);
  EXPECT_EQ(pb->json()["code"], "session_locked");

  ASSERT_TRUE(auth_->unlock(watcher_, kPw));
  EXPECT_TRUE(framesResume(c, 1));
  EXPECT_FALSE(c.waitClosed(0ms));
}

// 조작 잠금(관제석): 열린 라이브는 계속 오고 재생 OPEN 만 거부한다.
TEST_F(MediaSessionGuardTest, OperationLockKeepsLiveAndRefusesPlayback) {
  auto pol = auth_->policy();
  pol.lock_mode = "operation";
  auth_->setPolicy(pol);
  Client c(server_->port());
  ASSERT_TRUE(c.hello(watcher_));
  openLive(c, 1);

  ASSERT_TRUE(auth_->lock(watcher_));
  auto e = sessionLocked(c);
  ASSERT_TRUE(e);
  EXPECT_EQ(e->json()["details"]["lock_mode"], "operation");
  EXPECT_TRUE(framesResume(c, 1));
  c.send(proto::MsgType::OpenPlayback, {{"stream_id", 3}, {"cameras", {kCamA}}, {"start_us", nvr::nowUs()}});
  auto pb = errorFor(c, 3);
  ASSERT_TRUE(pb);
  EXPECT_EQ(pb->json()["code"], "session_locked");
}

// 결정 N(R8.6 관제 유지): 조작 잠금 중에도 새 연결의 HELLO 와 라이브 OPEN 은 받고, 재생 OPEN 은 거부한다.
TEST_F(MediaSessionGuardTest, OperationLockedSessionOpensNewLiveButNotPlayback) {
  auto pol = auth_->policy();
  pol.lock_mode = "operation";
  auth_->setPolicy(pol);
  ASSERT_TRUE(auth_->lock(watcher_));
  Client c(server_->port());
  ASSERT_TRUE(c.hello(watcher_));
  openLive(c, 1);
  c.send(proto::MsgType::OpenPlayback, {{"stream_id", 3}, {"cameras", {kCamA}}, {"start_us", nvr::nowUs()}});
  auto pb = errorFor(c, 3);
  ASSERT_TRUE(pb);
  EXPECT_EQ(pb->json()["code"], "session_locked");
  EXPECT_FALSE(c.waitClosed(0ms));
}

// 결정 N: 조작 잠금 중 받은 라이브 티켓으로는 붙는다(재생 티켓은 아래 시험처럼 닫힌다).
TEST_F(MediaTicketGuardTest, LiveTicketTakenDuringOperationLockConnects) {
  setLockMode("operation");
  ASSERT_TRUE(auth_->lock(watcher_));
  const auto live = ticketFor(watcher_, "live");
  Client c(server_->port());
  EXPECT_TRUE(ticketHello(c, live).is_null());
  openLive(c, 1);
}

// 잠그기 전에 받은 티켓은 잠근 뒤 HELLO 에서 막히고, 풀면 그 티켓으로 붙는다.
TEST_F(MediaTicketGuardTest, TicketIssuedBeforeLockIsRefusedWhileLocked) {
  const auto live = ticketFor(watcher_, "live");
  ASSERT_TRUE(auth_->lock(watcher_));
  {
    Client c(server_->port());
    auto e = ticketHello(c, live);
    EXPECT_EQ(e["code"], "session_locked") << e.dump();
    EXPECT_EQ(e["fatal"], true);
    EXPECT_TRUE(c.waitClosed());
  }
  ASSERT_TRUE(auth_->unlock(watcher_, kPw));
  Client c(server_->port());
  EXPECT_TRUE(ticketHello(c, live).is_null());
}

// 조작 잠금은 media-endpoint 를 막지 않는다 — 잠긴 채 새로 받은 재생 티켓으로도 붙지 못한다.
TEST_F(MediaTicketGuardTest, PlaybackTicketTakenDuringOperationLockIsRefused) {
  setLockMode("operation");
  ASSERT_TRUE(auth_->lock(watcher_));
  const auto pb = ticketFor(watcher_, "playback");
  Client c(server_->port());
  auto e = ticketHello(c, pb);
  EXPECT_EQ(e["code"], "session_locked") << e.dump();
  EXPECT_TRUE(c.waitClosed());
}

// 티켓으로 붙은 연결도 그 세션이 잠기면 알림을 받고 재생 OPEN 이 거부되며, 세션이 끝나면 닫힌다.
TEST_F(MediaTicketGuardTest, TicketConnectionFollowsItsSession) {
  Client c(server_->port());
  ASSERT_TRUE(ticketHello(c, ticketFor(watcher_, "live")).is_null());
  openLive(c, 1);
  ASSERT_TRUE(auth_->lock(watcher_));
  auto e = sessionLocked(c);
  ASSERT_TRUE(e);
  EXPECT_EQ(e->json()["fatal"], false);
  c.send(proto::MsgType::OpenPlayback, {{"stream_id", 3}, {"cameras", {kCamA}}, {"start_us", nvr::nowUs()}});
  auto pb = errorFor(c, 3);
  ASSERT_TRUE(pb);
  EXPECT_EQ(pb->json()["code"], "session_locked");
  ASSERT_TRUE(auth_->unlock(watcher_, kPw));
  EXPECT_TRUE(framesResume(c, 1));

  auth_->logout(watcher_);
  auto gone = c.next([](const proto::Message& m) {
    return m.header.type == proto::MsgType::Error && m.json()["code"] == "revoked";
  });
  ASSERT_TRUE(gone);
  EXPECT_EQ(gone->json()["fatal"], true);
  EXPECT_TRUE(c.waitClosed(10s));
}

// 끝난 세션이 받아 둔 티켓은 서명 · 만료가 맞아도 쓸 수 없다.
TEST_F(MediaTicketGuardTest, TicketOfEndedSessionIsRefused) {
  const auto live = ticketFor(watcher_, "live");
  auth_->logout(watcher_);
  Client c(server_->port());
  auto e = ticketHello(c, live);
  EXPECT_EQ(e["code"], "unauthorized") << e.dump();
  EXPECT_TRUE(c.waitClosed());
}

// 결정 Q(PRD R19.5): OPEN 에 실린 티켓도 rv(발급 때 perm_epoch)를 본다 — 권한을 회수해 판이 바뀐 직후(티켓 유효 60초 안)
// 그 티켓으로는 열리지 않는다. 판이 그대로면 티켓으로 연다.
TEST_F(MediaTicketGuardTest, OpenTicketIsRejudgedAfterPermissionRevocation) {
  Client c(server_->port());
  ASSERT_TRUE(c.hello(watcher_));
  const auto live = ticketFor(watcher_, "live");
  feedGop(kCamA, 1);
  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "sub"}, {"ticket", live}});
  ASSERT_TRUE(frameOf(c, 1, 5s));  // 판이 그대로 — 티켓으로 열린다

  const auto again = ticketFor(watcher_, "live");
  // 권한 회수(권한 쓰기 라우트와 같은 순서 — 같은 트랜잭션에서 perm_epoch 증가)
  db_->transaction([&](db::Database&) {
    db::UserRepo users(*db_);
    auto u = users.get("u-watch");
    ASSERT_TRUE(u);
    u->roles.clear();
    users.put(*u, std::nullopt);
    auth_->bumpPermEpoch();
  });
  auth_->notifyPrincipalChanged({"u-watch"});  // 권한 쓰기 라우트와 같은 순서 — 커밋 뒤 접속 중인 사용자에게 알린다
  c.send(proto::MsgType::OpenLive, {{"stream_id", 2}, {"camera", kCamA}, {"stream", "sub"}, {"ticket", again}});
  auto e = errorFor(c, 2);
  ASSERT_TRUE(e) << "회수 뒤 티켓으로 열렸다";
  EXPECT_NE(e->json()["code"], "session_locked") << e->json().dump();
}
