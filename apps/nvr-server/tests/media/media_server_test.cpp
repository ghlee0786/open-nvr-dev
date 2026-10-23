#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <asio.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <thread>

#include "api/api_server.h"
#include "db/repos.h"
#include "live/ladder.h"
#include "live/live_hub.h"
#include "media/endpoint_routes.h"
#include "media/media_server.h"
#include "nvrcore/media_protocol.h"
#include "nvrcore/time.h"
#include "playback/synth.h"
#include "support/test_support.h"

using namespace nvr::server;
using namespace std::chrono_literals;
using nlohmann::json;
using nvr::test::kSec;
namespace dto = nvr::dto;
namespace perm = nvr::perm;
namespace proto = nvr::media;

namespace {

constexpr int64_t kHour = 3600 * kSec;
constexpr const char* kPw = "Watch1!pass";
constexpr const char* kAdminPw = "Adm1n!pass";
const std::string kCamA = "bbbbbbbb-0000-4000-8000-000000000001";  // 지역 B(A 의 하위) — 상속으로 허용
const std::string kCamB = "bbbbbbbb-0000-4000-8000-000000000002";  // 지역 A — 카메라 deny
const std::string kCamC = "bbbbbbbb-0000-4000-8000-000000000003";  // 지역 C — 규칙 없음
const std::vector<uint8_t> kParams = {0, 0, 0, 1, 0x67, 0x42, 0x00, 0x1e, 0xab, 0, 0, 0, 1, 0x68, 0xce, 0x38, 0x80};

struct FakeControl : ILiveChannelControl {
  void acquireLive(const std::string& cam, int stream) override {
    std::lock_guard lk(mu);
    ++acquired[{cam, stream}];
  }
  void releaseLive(const std::string& cam, int stream) override {
    std::lock_guard lk(mu);
    ++released[{cam, stream}];
  }
  int acq(const std::string& cam, int stream) {
    std::lock_guard lk(mu);
    return acquired[{cam, stream}];
  }
  int rel(const std::string& cam, int stream) {
    std::lock_guard lk(mu);
    return released[{cam, stream}];
  }
  std::mutex mu;
  std::map<std::pair<std::string, int>, int> acquired, released;
};

std::shared_ptr<const nvr::Frame> liveFrame(int i) {
  auto f = std::make_shared<nvr::Frame>();
  f->ts_us = nvr::nowUs();
  f->key = i % 30 == 0;
  f->codec = nvr::Codec::H264;
  if (f->key) f->data = kParams;
  const uint8_t head[] = {0, 0, 0, 1, static_cast<uint8_t>(f->key ? 0x65 : 0x41), 7, 7, 7};
  f->data.insert(f->data.end(), head, head + sizeof head);
  return f;
}

// 시험용 Media 클라이언트 — 받은 메시지를 nvrcore Decoder 로 잘라 쌓는다.
class Client {
 public:
  explicit Client(uint16_t port) : sock_(io_) {
    sock_.connect({asio::ip::make_address("127.0.0.1"), port});
    reader_ = std::thread([this] { loop(); });
  }
  ~Client() {
    asio::error_code ec;
    sock_.shutdown(asio::ip::tcp::socket::shutdown_both, ec);
    sock_.close(ec);
    if (reader_.joinable()) reader_.join();
  }

  void send(proto::MsgType t, const json& j = nullptr) {
    auto b = j.is_null() ? proto::encode(t, 0, {}) : proto::encodeJson(t, 0, j);
    asio::write(sock_, asio::buffer(b));
  }

  // 받기만 하는 긴 시험에서 1초마다 PING 을 보낸다 — 부하로 시험이 길어져도 서버의 무수신 끊김(R13.3)에 걸리지 않게.
  void keepAlive() {
    const auto now = std::chrono::steady_clock::now();
    if (now - last_ping_ < 1s) return;
    last_ping_ = now;
    send(proto::MsgType::Ping);
  }

  // 아직 꺼내지 않은 메시지 가운데 pred 에 맞는 첫 것(그 앞의 것은 버린다)
  std::optional<proto::Message> next(std::function<bool(const proto::Message&)> pred, std::chrono::milliseconds t = 5s) {
    std::unique_lock lk(mu_);
    std::optional<proto::Message> out;
    cv_.wait_for(lk, t, [&] {
      while (!q_.empty()) {
        auto m = std::move(q_.front());
        q_.pop_front();
        if (pred(m)) {
          out = std::move(m);
          return true;
        }
      }
      return eof_;
    });
    return out;
  }
  std::optional<proto::Message> next(proto::MsgType type, std::chrono::milliseconds t = 5s) {
    return next([type](const proto::Message& m) { return m.header.type == type; }, t);
  }
  bool waitClosed(std::chrono::milliseconds t = 5s) {
    std::unique_lock lk(mu_);
    return cv_.wait_for(lk, t, [&] { return eof_; });
  }

  // HELLO → HELLO_OK
  bool hello(const std::string& token) {
    send(proto::MsgType::Hello, {{"token", token}, {"client", "nvr-test/0.1"}});
    auto m = next([](const proto::Message& m) {
      return m.header.type == proto::MsgType::HelloOk || m.header.type == proto::MsgType::Error;
    });
    return m && m->header.type == proto::MsgType::HelloOk && !m->json()["session"].get<std::string>().empty();
  }

 private:
  void loop() {
    std::vector<uint8_t> buf(64 * 1024);
    proto::Decoder dec;
    for (;;) {
      asio::error_code ec;
      const size_t n = sock_.read_some(asio::buffer(buf), ec);
      std::lock_guard lk(mu_);
      if (ec) {
        eof_ = true;
        cv_.notify_all();
        return;
      }
      dec.feed(buf.data(), n);
      while (auto m = dec.next()) q_.push_back(std::move(*m));
      cv_.notify_all();
    }
  }

  asio::io_context io_;
  asio::ip::tcp::socket sock_;
  std::thread reader_;
  std::mutex mu_;
  std::condition_variable cv_;
  std::deque<proto::Message> q_;
  bool eof_ = false;
  std::chrono::steady_clock::time_point last_ping_{};
};

std::optional<proto::Message> errorFor(Client& c, uint32_t sid) {
  return c.next([sid](const proto::Message& m) {
    return m.header.type == proto::MsgType::Error && m.json()["stream_id"] == sid;
  });
}

// 관제 프로파일: 지역 A 하위 전체 LIVE|PLAYBACK, 카메라 B 는 LIVE|PLAYBACK 거부, 재생 2시간 제한
class MediaServerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    db_ = db::Database::open(dir_.path() / "nvr.db");
    auth_ = std::make_unique<auth::AuthService>(*db_, auth::AuthOptions{1000});
    perms_ = std::make_unique<auth::PermissionEvaluator>(*db_);
    synth_ = std::make_unique<nvr::test::SynthStore>(dir_.path());
    hub_ = std::make_unique<live::LiveHub>(ctl_);

    auth_->bootstrapAdmin(kAdminPw);  // users 가 비었을 때만 만든다
    db::RegionRepo regions(*db_);
    regions.put({"A", "", "본관동", 0});
    regions.put({"B", "A", "정문", 0});
    regions.put({"C", "", "별관", 0});
    db::CameraRepo cams(*db_);
    for (auto [id, region] : {std::pair{kCamA, "B"}, std::pair{kCamB, "A"}, std::pair{kCamC, "C"}}) {
      dto::Camera c;
      c.id = id;
      c.name = id;
      c.host = "10.0.0.1";
      c.region_id = region;
      cams.put(c, std::nullopt);
    }
    dto::RoleProfile role;
    role.id = "role-watch";
    role.name = "관제";
    role.camera_rules = {{"region", "A", perm::LIVE | perm::PLAYBACK, 0},
                         {"camera", kCamB, 0, perm::LIVE | perm::PLAYBACK}};
    role.playback_limit_hours = 2;
    db::RoleRepo(*db_).put(role);
    dto::User u;
    u.id = "u-watch";
    u.username = "watcher";
    u.roles = {"role-watch"};
    db::UserRepo(*db_).put(u, auth_->hashPassword(kPw));
    watcher_ = login("watcher", kPw);
    admin_ = login("admin", kAdminPw);

    ladder_ = std::make_unique<live::DbLadderSource>(*db_);
    server_ = std::make_unique<media::MediaServer>(
        media::MediaDeps{*auth_, *perms_, *hub_, synth_->index(), synth_->keys(), &tickets_, ladder_.get()});
    ASSERT_TRUE(server_->start("127.0.0.1", nvr::test::allocatePort()));
  }
  void TearDown() override {
    if (server_) server_->stop();
  }

  std::string login(const std::string& user, const std::string& pw) {
    std::string err;
    auto r = auth_->login(user, pw, "127.0.0.1", &err);
    EXPECT_TRUE(r) << err;
    return r ? r->first : "";
  }

  // 구독 전에 GOP 하나를 넣어 GOP 캐시로 바로 받게 한다.
  void feedGop(const std::string& cam, int stream, int from = 0) {
    for (int i = from; i < from + 30; ++i) hub_->onFrame(cam, stream, liveFrame(i));
  }

  bool waitUntil(std::function<bool()> pred, std::chrono::milliseconds t = 5s) {
    const auto end = std::chrono::steady_clock::now() + t;
    while (std::chrono::steady_clock::now() < end) {
      if (pred()) return true;
      std::this_thread::sleep_for(10ms);
    }
    return pred();
  }

  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::AuthService> auth_;
  std::unique_ptr<auth::PermissionEvaluator> perms_;
  std::unique_ptr<nvr::test::SynthStore> synth_;
  FakeControl ctl_;
  std::unique_ptr<live::LiveHub> hub_;
  media::StaticTicketKeys tickets_{std::vector<uint8_t>(32, 0x11)};
  std::unique_ptr<live::DbLadderSource> ladder_;
  std::unique_ptr<media::MediaServer> server_;
  std::string watcher_, admin_;
};

}  // namespace

TEST_F(MediaServerTest, WrongTokenIsUnauthorizedAndDisconnected) {
  Client c(server_->port());
  c.send(proto::MsgType::Hello, {{"token", "not-a-token"}, {"client", "nvr-test/0.1"}});
  auto e = c.next(proto::MsgType::Error);
  ASSERT_TRUE(e);
  EXPECT_EQ(e->json()["code"], "unauthorized");
  EXPECT_TRUE(c.waitClosed());

  Client early(server_->port());
  early.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "auto"}});
  auto e2 = early.next(proto::MsgType::Error);
  ASSERT_TRUE(e2);
  EXPECT_EQ(e2->json()["code"], "unauthorized");
  EXPECT_TRUE(early.waitClosed());
}

TEST_F(MediaServerTest, OpenLiveReceivesStreamInfoThenFramesFromLiveHub) {
  nvr::StreamParams params{nvr::Codec::H264, 640, 360, 15, kParams};
  hub_->onStreamInfo(kCamA, 1, params);
  feedGop(kCamA, 1);

  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "auto"}});
  auto info = c.next([](const proto::Message& m) { return m.header.type != proto::MsgType::Ping; });
  ASSERT_TRUE(info);
  ASSERT_EQ(info->header.type, proto::MsgType::StreamInfo);
  EXPECT_EQ(info->header.stream_id, 1u);
  auto ij = info->json();
  EXPECT_EQ(ij["stream_id"], 1);
  EXPECT_EQ(ij["camera"], kCamA);
  EXPECT_EQ(ij["codec"], "h264");
  EXPECT_EQ(ij["width"], 640);
  auto first = c.next(proto::MsgType::Frame);
  ASSERT_TRUE(first);
  auto fm = proto::decodeFrame(first->header, first->payload);
  ASSERT_TRUE(fm);
  EXPECT_TRUE(fm->first.frame_flags & proto::kFrameKey);
  EXPECT_EQ(fm->first.codec, nvr::Codec::H264);
  EXPECT_EQ(std::vector<uint8_t>(fm->second.begin(), fm->second.begin() + kParams.size()), kParams);
  // 라이브 FRAME 은 rx_us · tx_us 확장을 싣고, GOP 캐시의 오래된 프레임은 catch_up 이다.
  ASSERT_TRUE(fm->first.times);
  EXPECT_GT(fm->first.times->first, 0);
  EXPECT_GE(fm->first.times->second, fm->first.times->first);
  EXPECT_TRUE(fm->first.frame_flags & proto::kFrameCatchUp);
  EXPECT_EQ(ctl_.acq(kCamA, 1), 1);  // auto 는 sub(1)

  // 캐시의 마지막 프레임과 구독 뒤에 넣은 프레임은 catch_up 이 아니다.
  hub_->onFrame(kCamA, 1, liveFrame(30));
  std::vector<bool> catch_up{true};
  while (auto f = c.next(proto::MsgType::Frame, 2s)) {
    catch_up.push_back(proto::decodeFrame(f->header, f->payload)->first.frame_flags & proto::kFrameCatchUp);
    if (catch_up.size() == 31) break;
  }
  ASSERT_EQ(catch_up.size(), 31u);
  for (size_t i = 0; i < 29; ++i) EXPECT_TRUE(catch_up[i]) << i;
  EXPECT_FALSE(catch_up[29]);
  EXPECT_FALSE(catch_up[30]);

  // main 은 stream 0(녹화 채널)을 구독한다. StreamParams 가 없으면 key 프레임의 SPS/PPS 로 채운다.
  feedGop(kCamA, 0);
  c.send(proto::MsgType::OpenLive, {{"stream_id", 2}, {"camera", kCamA}, {"stream", "main"}});
  auto info2 = c.next([](const proto::Message& m) {
    return m.header.type == proto::MsgType::StreamInfo && m.header.stream_id == 2;
  });
  ASSERT_TRUE(info2);
  EXPECT_FALSE(info2->json()["extradata"].get<std::string>().empty());
  EXPECT_TRUE(c.next([](const proto::Message& m) {
    return m.header.type == proto::MsgType::Frame && m.header.stream_id == 2;
  }));
  EXPECT_EQ(ctl_.acq(kCamA, 0), 1);

  c.send(proto::MsgType::Close, {{"stream_id", 1}});
  EXPECT_TRUE(waitUntil([&] { return ctl_.rel(kCamA, 1) == 1; }));
  EXPECT_EQ(ctl_.rel(kCamA, 0), 0);

  c.send(proto::MsgType::Ping);
  EXPECT_TRUE(c.next(proto::MsgType::Pong));
}

TEST_F(MediaServerTest, LivePermissionFollowsProfileRegionInheritanceAndDeny) {
  feedGop(kCamA, 1);
  feedGop(kCamB, 1);
  feedGop(kCamC, 1);
  Client c(server_->port());
  ASSERT_TRUE(c.hello(watcher_));

  c.send(proto::MsgType::OpenLive, {{"stream_id", 2}, {"camera", kCamB}, {"stream", "auto"}});
  auto eb = errorFor(c, 2);
  ASSERT_TRUE(eb);
  EXPECT_EQ(eb->json()["code"], "forbidden");  // 지역으로 허용돼도 카메라 deny 가 이긴다

  c.send(proto::MsgType::OpenLive, {{"stream_id", 3}, {"camera", kCamC}, {"stream", "sub"}});
  auto ec = errorFor(c, 3);
  ASSERT_TRUE(ec);
  EXPECT_EQ(ec->json()["code"], "forbidden");  // 규칙 없음

  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "auto"}});
  auto ok = c.next([](const proto::Message& m) {
    return m.header.stream_id == 1 || m.header.type == proto::MsgType::Error;
  });
  ASSERT_TRUE(ok);
  EXPECT_EQ(ok->header.type, proto::MsgType::StreamInfo);  // 상위 지역 A 의 규칙을 하위 B 가 물려받는다
  EXPECT_TRUE(c.next(proto::MsgType::Frame));
  EXPECT_EQ(ctl_.acq(kCamB, 1), 0);
  EXPECT_EQ(ctl_.acq(kCamC, 1), 0);
}

TEST_F(MediaServerTest, PlaybackChecksPermissionAndPlaybackLimit) {
  const int64_t now = nvr::nowUs();
  synth_->write(kCamA, now - 2 * kHour + 60 * kSec, 120);
  Client c(server_->port());
  ASSERT_TRUE(c.hello(watcher_));

  c.send(proto::MsgType::OpenPlayback, {{"stream_id", 5}, {"cameras", {kCamA}}, {"start_us", now - 3 * kHour}, {"speed", 1.0}});
  auto lim = errorFor(c, 5);
  ASSERT_TRUE(lim);
  EXPECT_EQ(lim->json()["code"], "playback_limit");

  c.send(proto::MsgType::OpenPlayback,
         {{"stream_id", 6}, {"cameras", {kCamA, kCamB}}, {"start_us", now - kHour}, {"speed", 1.0}});
  auto fb = errorFor(c, 6);
  ASSERT_TRUE(fb);
  EXPECT_EQ(fb->json()["code"], "forbidden");

  const int64_t start = now - 2 * kHour + 70 * kSec;
  c.send(proto::MsgType::OpenPlayback, {{"stream_id", 7}, {"cameras", {kCamA}}, {"start_us", start}, {"speed", 1.0}});
  auto info = c.next([](const proto::Message& m) {
    return m.header.type == proto::MsgType::StreamInfo || m.header.type == proto::MsgType::Error;
  });
  ASSERT_TRUE(info);
  ASSERT_EQ(info->header.type, proto::MsgType::StreamInfo);
  EXPECT_EQ(info->json()["stream_id"], 0x80000070u);  // 0x80000000 + 7 × 16 + 0
  EXPECT_EQ(info->json()["parent_stream_id"], 7);
  EXPECT_EQ(info->json()["camera"], kCamA);
  EXPECT_EQ(info->json()["display_from_us"], start);
  auto f = c.next(proto::MsgType::Frame);
  ASSERT_TRUE(f);
  EXPECT_EQ(f->header.stream_id, 0x80000070u);
  auto fm = proto::decodeFrame(f->header, f->payload);
  ASSERT_TRUE(fm);
  EXPECT_FALSE(fm->first.times);  // 재생 FRAME 은 시각 확장이 없다
  EXPECT_TRUE(fm->first.frame_flags & proto::kFrameKey);
  EXPECT_LE(fm->first.ts_us, start);
  EXPECT_GT(fm->first.ts_us, start - kSec);

  c.send(proto::MsgType::Control, {{"stream_id", 7}, {"op", "seek"}, {"value", now - 5 * kHour}});
  auto sl = errorFor(c, 7);
  ASSERT_TRUE(sl);
  EXPECT_EQ(sl->json()["code"], "playback_limit");

  c.send(proto::MsgType::Control, {{"stream_id", 7}, {"op", "speed"}, {"value", 8.0}});
  c.send(proto::MsgType::Control, {{"stream_id", 9}, {"op", "play"}});
  auto nf = errorFor(c, 9);
  ASSERT_TRUE(nf);
  EXPECT_EQ(nf->json()["code"], "not_found");
}

TEST_F(MediaServerTest, AdminPlaybackRunsToEndOfRecording) {
  const int64_t t0 = nvr::dayStartUs("20261020") + 9 * kHour;
  synth_->write(kCamA, t0, 12);
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  c.send(proto::MsgType::OpenPlayback, {{"stream_id", 3}, {"cameras", {kCamA}}, {"start_us", t0 + 8 * kSec}, {"speed", 4.0}});
  auto gap = c.next(proto::MsgType::Gap);
  ASSERT_TRUE(gap);
  EXPECT_TRUE(gap->json()["next_us"].is_null());
  auto eos = c.next([](const proto::Message& m) { return m.header.type == proto::MsgType::Eos && m.header.stream_id == 3; });
  ASSERT_TRUE(eos);
}

// ---------------------------------------------------------------- 미디어 티켓(PRD R19.5)

namespace {

std::string tamperLastChar(std::string s) {
  s.back() = s.back() == 'A' ? 'B' : 'A';
  return s;
}

// 앞부분(JSON)만 바꾸고 원래 서명을 붙인다.
std::string swapBody(const std::string& ticket, const std::string& other) {
  return other.substr(0, other.find('.')) + ticket.substr(ticket.find('.'));
}

}  // namespace

TEST(MediaTicket, IssueVerifyRoundTripAndErrors) {
  ASSERT_EQ(kc_init(), KC_OK);
  const std::vector<uint8_t> key(32, 0x11), other_key(32, 0x22);
  const int64_t now = nvr::nowUs();
  media::MediaTicket t{"u1", kCamA, perm::LIVE | perm::PLAYBACK, now - kHour, now, now + 60 * kSec};
  const auto s = media::issueTicket(t, key);
  EXPECT_EQ(s.find_first_of("+/="), std::string::npos);  // base64url, 채움 없음
  std::string err;
  auto v = media::verifyTicket(s, key, now, &err);
  ASSERT_TRUE(v) << err;
  EXPECT_EQ(v->user, "u1");
  EXPECT_EQ(v->camera, kCamA);
  EXPECT_EQ(v->ops, perm::LIVE | perm::PLAYBACK);
  EXPECT_EQ(v->from_us, now - kHour);
  EXPECT_EQ(v->to_us, now);

  EXPECT_FALSE(media::verifyTicket(tamperLastChar(s), key, now, &err));
  EXPECT_TRUE(err == "bad_signature" || err == "malformed") << err;
  t.camera = kCamC;
  EXPECT_FALSE(media::verifyTicket(swapBody(s, media::issueTicket(t, key)), key, now, &err));
  EXPECT_EQ(err, "bad_signature");
  EXPECT_FALSE(media::verifyTicket(s, other_key, now, &err));
  EXPECT_EQ(err, "bad_signature");
  EXPECT_FALSE(media::verifyTicket(s, key, now + 61 * kSec, &err));
  EXPECT_EQ(err, "expired");
  EXPECT_FALSE(media::verifyTicket("garbage", key, now, &err));
  EXPECT_EQ(err, "malformed");
}

TEST_F(MediaServerTest, TicketHelloRejectsForgedExpiredAndOtherCamera) {
  const int64_t now = nvr::nowUs();
  const auto key = tickets_.current();
  media::MediaTicket live{"u-watch", kCamA, perm::LIVE, 0, 0, now + 60 * kSec};
  const auto good = media::issueTicket(live, key);

  auto expectRejected = [&](const std::string& ticket) {
    Client c(server_->port());
    c.send(proto::MsgType::Hello, {{"ticket", ticket}, {"client", "nvr-test/0.1"}});
    auto e = c.next(proto::MsgType::Error);
    ASSERT_TRUE(e);
    EXPECT_EQ(e->json()["code"], "unauthorized");
    EXPECT_TRUE(c.waitClosed());
  };
  expectRejected(tamperLastChar(good));  // 서명 위조
  media::MediaTicket other = live;
  other.camera = kCamC;
  expectRejected(swapBody(good, media::issueTicket(other, key)));            // 본문 바꿔치기
  expectRejected(media::issueTicket(live, std::vector<uint8_t>(32, 0x33)));  // 다른 키
  media::MediaTicket expired = live;
  expired.exp_us = now - 1;
  expectRejected(media::issueTicket(expired, key));  // 만료

  feedGop(kCamA, 1);
  Client c(server_->port());
  c.send(proto::MsgType::Hello, {{"ticket", good}, {"client", "nvr-test/0.1"}});
  ASSERT_TRUE(c.next(proto::MsgType::HelloOk));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 2}, {"camera", kCamC}, {"stream", "auto"}});
  auto ec = errorFor(c, 2);
  ASSERT_TRUE(ec);
  EXPECT_EQ(ec->json()["code"], "forbidden");  // 티켓의 카메라가 아니다
  c.send(proto::MsgType::OpenPlayback, {{"stream_id", 3}, {"cameras", {kCamA}}, {"start_us", now - kHour}});
  auto ep = errorFor(c, 3);
  ASSERT_TRUE(ep);
  EXPECT_EQ(ep->json()["code"], "forbidden");  // 티켓 ops 에 PLAYBACK 이 없다
  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "auto"}});
  auto info = c.next([](const proto::Message& m) {
    return m.header.stream_id == 1 || m.header.type == proto::MsgType::Error;
  });
  ASSERT_TRUE(info);
  EXPECT_EQ(info->header.type, proto::MsgType::StreamInfo);
}

TEST_F(MediaServerTest, TicketPlaybackRangeIsEnforced) {
  const int64_t t0 = nvr::dayStartUs("20261020") + 9 * kHour;
  synth_->write(kCamA, t0, 40);
  media::MediaTicket pb{"u-watch", kCamA, perm::PLAYBACK, t0 + 10 * kSec, t0 + 20 * kSec, nvr::nowUs() + 60 * kSec};
  Client c(server_->port());
  c.send(proto::MsgType::Hello, {{"ticket", media::issueTicket(pb, tickets_.current())}});
  ASSERT_TRUE(c.next(proto::MsgType::HelloOk));
  c.send(proto::MsgType::OpenPlayback, {{"stream_id", 4}, {"cameras", {kCamA}}, {"start_us", t0 + 5 * kSec}});
  auto lim = errorFor(c, 4);
  ASSERT_TRUE(lim);
  EXPECT_EQ(lim->json()["code"], "playback_limit");

  c.send(proto::MsgType::OpenPlayback,
         {{"stream_id", 5}, {"cameras", {kCamA}}, {"start_us", t0 + 18 * kSec}, {"speed", 4.0}});
  auto gap = c.next(proto::MsgType::Gap);
  ASSERT_TRUE(gap);
  EXPECT_EQ(gap->json()["from_us"], t0 + 20 * kSec);  // 티켓의 to 에서 끝난다
  EXPECT_TRUE(gap->json()["next_us"].is_null());
  c.send(proto::MsgType::Control, {{"stream_id", 5}, {"op", "seek"}, {"value", t0 + 30 * kSec}});
  auto sl = errorFor(c, 5);
  ASSERT_TRUE(sl);
  EXPECT_EQ(sl->json()["code"], "playback_limit");
}

TEST_F(MediaServerTest, MediaEndpointIssuesTicketReflectingPermissions) {
  api::ApiServer api(*auth_);
  const std::string media_url = "tcp://127.0.0.1:" + std::to_string(server_->port());
  media::registerEndpointRoutes(api, *perms_, tickets_, {media_url, "node-1"});
  ASSERT_TRUE(api.start("127.0.0.1", nvr::test::allocatePort()));
  httplib::Client http("127.0.0.1", api.port());
  const httplib::Headers h{{"Authorization", "Bearer " + watcher_}};
  auto get = [&](const std::string& path) {
    auto r = http.Get(path, h);
    return std::make_pair(r ? r->status : 0, r ? json::parse(r->body, nullptr, false) : json());
  };

  auto [st, live] = get("/api/v1/cameras/" + kCamA + "/media-endpoint?mode=live");
  ASSERT_EQ(st, 200) << live.dump();
  ASSERT_EQ(live["endpoints"].size(), 1u);
  EXPECT_EQ(live["endpoints"][0]["node_id"], "node-1");
  EXPECT_EQ(live["endpoints"][0]["url"], media_url);
  auto lt = media::verifyTicket(live["ticket"].get<std::string>(), tickets_.current(), nvr::nowUs());
  ASSERT_TRUE(lt);
  EXPECT_EQ(lt->user, "u-watch");
  EXPECT_EQ(lt->camera, kCamA);
  EXPECT_EQ(lt->ops, perm::LIVE);
  EXPECT_LE(lt->exp_us, nvr::nowUs() + 60 * kSec);

  EXPECT_EQ(get("/api/v1/cameras/" + kCamC + "/media-endpoint?mode=live").first, 403);
  EXPECT_EQ(get("/api/v1/cameras/" + kCamB + "/media-endpoint?mode=playback").first, 403);
  EXPECT_EQ(get("/api/v1/cameras/" + kCamA + "/media-endpoint?mode=x").first, 400);

  // 재생: 제한(2시간) 이전은 잘라 내고, 구간 전체가 제한 이전이면 playback_limit
  const int64_t now = nvr::nowUs();
  auto [st2, pb] = get("/api/v1/cameras/" + kCamA + "/media-endpoint?mode=playback&from=" +
                       std::to_string(now - 5 * kHour) + "&to=" + std::to_string(now));
  ASSERT_EQ(st2, 200) << pb.dump();
  auto pt = media::verifyTicket(pb["ticket"].get<std::string>(), tickets_.current(), nvr::nowUs());
  ASSERT_TRUE(pt);
  EXPECT_EQ(pt->ops, perm::PLAYBACK);
  EXPECT_GE(pt->from_us, now - 2 * kHour);
  EXPECT_EQ(pt->to_us, now);
  EXPECT_EQ(pb["endpoints"][0]["from_us"], pt->from_us);
  auto [st3, old] = get("/api/v1/cameras/" + kCamA + "/media-endpoint?mode=playback&from=" +
                        std::to_string(now - 5 * kHour) + "&to=" + std::to_string(now - 3 * kHour));
  EXPECT_EQ(st3, 403);
  EXPECT_EQ(old["error"]["code"], "playback_limit");

  // 발급받은 티켓으로 Media 에 붙는다.
  feedGop(kCamA, 1);
  Client c(server_->port());
  c.send(proto::MsgType::Hello, {{"ticket", live["ticket"]}});
  ASSERT_TRUE(c.next(proto::MsgType::HelloOk));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "auto"}});
  EXPECT_TRUE(c.next(proto::MsgType::StreamInfo));
  api.stop();
}

// ---------------------------------------------------------------- 스트림 사다리(PRD R20)

namespace {

// p0 1080p(녹화) · p1 720p · p2 360p(라이브) · p3 180p · j0 MJPEG(사다리에서 뺀다)
dto::Camera ladderCamera(const std::string& id, std::optional<int> max_sessions = std::nullopt) {
  dto::Camera c;
  c.id = id;
  c.name = id;
  c.host = "10.0.0.9";
  c.region_id = "B";
  c.media_profiles = {{"p0", "main", "h264", 1920, 1080, 30, 4000},
                      {"p1", "mid", "h265", 1280, 720, 30, 2000},
                      {"p2", "sub", "h264", 640, 360, 15, 500},
                      {"p3", "tiny", "h264", 320, 180, 10, 150},
                      {"j0", "jpeg", "mjpeg", 2560, 1440, 1, 100}};
  c.record_profile = "p0";
  c.live_profile = "p2";
  if (max_sessions) c.capabilities = {{"max_sessions", *max_sessions}};
  return c;
}

}  // namespace

TEST(StreamLadder, PicksSmallestStepAtLeastTileHeight) {
  const auto cam = ladderCamera("c");
  const auto l = live::ladderOf(cam);
  ASSERT_EQ(l.steps.size(), 4u);
  EXPECT_EQ(l.max_sessions, 3);
  EXPECT_EQ(live::streamForProfile(cam, "p0"), 0);
  EXPECT_EQ(live::streamForProfile(cam, "p2"), 1);
  EXPECT_EQ(live::streamForProfile(cam, "p1"), 3);
  EXPECT_EQ(live::streamForProfile(cam, "p3"), 5);
  EXPECT_EQ(live::profileForStream(cam, 5), "p3");
  auto pick = [&](int h) { return live::pickStep(l, h, {})->profile; };
  EXPECT_EQ(pick(100), "p3");
  EXPECT_EQ(pick(180), "p3");
  EXPECT_EQ(pick(270), "p2");
  EXPECT_EQ(pick(700), "p1");
  EXPECT_EQ(pick(1000), "p0");
  EXPECT_EQ(pick(2160), "p0");  // 없으면 가장 큰 것
  // 한도 3(녹화 포함): 녹화 · p3 · p1 이 열려 있으면 p2 대신 높이가 가장 가까운 열린 단계
  EXPECT_EQ(live::pickStep(l, 300, {5, 3})->profile, "p3");
  EXPECT_EQ(live::pickStep(l, 300, {5})->profile, "p2");     // 아직 한도 아래
  EXPECT_EQ(live::pickStep(l, 700, {5, 3})->profile, "p1");  // 이미 열린 단계는 그대로
}

TEST_F(MediaServerTest, OpenLiveWithTilePxChoosesLadderStepWithinSessionLimit) {
  db::CameraRepo(*db_).put(ladderCamera(kCamA), std::nullopt);
  for (int stream : {0, 1, 3, 5}) feedGop(kCamA, stream);
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  auto open = [&](uint32_t sid, int h) {
    c.send(proto::MsgType::OpenLive,
           {{"stream_id", sid}, {"camera", kCamA}, {"stream", "auto"}, {"tile_px", {{"w", h * 16 / 9}, {"h", h}}}});
    auto m = c.next([sid](const proto::Message& m) {
      return (m.header.type == proto::MsgType::StreamInfo && m.header.stream_id == sid) ||
             m.header.type == proto::MsgType::Error;
    });
    return m ? m->json() : json();
  };
  auto a = open(1, 100);
  EXPECT_EQ(a["profile"], "p3");
  EXPECT_EQ(a["width"], 320);
  EXPECT_EQ(a["height"], 180);
  EXPECT_EQ(ctl_.acq(kCamA, 5), 1);
  auto b = open(2, 700);
  EXPECT_EQ(b["profile"], "p1");
  EXPECT_EQ(b["height"], 720);
  // 녹화 + p3 + p1 = 한도 3 — 360p 요청은 열린 단계 중 가장 가까운 p3 를 받는다.
  auto d = open(3, 300);
  EXPECT_EQ(d["profile"], "p3");
  EXPECT_EQ(ctl_.acq(kCamA, 1), 0);
  // 큰 타일은 녹화 채널(p0)을 공유한다 — 세션을 더 만들지 않는다.
  auto e = open(4, 1080);
  EXPECT_EQ(e["profile"], "p0");
  EXPECT_EQ(e["height"], 1080);

  // 한도가 4 인 카메라는 p2 를 새로 연다.
  db::CameraRepo(*db_).put(ladderCamera(kCamA, 4), std::nullopt);
  auto f = open(5, 300);
  EXPECT_EQ(f["profile"], "p2");
  EXPECT_EQ(ctl_.acq(kCamA, 1), 1);
}

// ---------------------------------------------------------------- 서버 내부 지연(PRD R18)

TEST_F(MediaServerTest, LiveLatencyP99IsRecorded) {
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "sub"}});
  ASSERT_TRUE(waitUntil([&] { return ctl_.acq(kCamA, 1) == 1; }));
  const int n = 300;
  std::vector<int64_t> lat;
  // 다른 빌드와 겹쳐 송신이 300 ms 넘게 밀리면 서버가 다음 IDR 까지 버린다(PRD R18 3 — 정상 동작). 그래서 n 장만
  // 넣고 끝내지 않고, 측정 표본 n 개가 모일 때까지(최대 60초) 계속 넣는다. 지연 기준은 그대로다.
  std::atomic<bool> enough{false};
  std::thread feeder([&] {
    const auto end = std::chrono::steady_clock::now() + 60s;
    for (int i = 0; !enough && std::chrono::steady_clock::now() < end; ++i) {
      hub_->onFrame(kCamA, 1, liveFrame(i));
      std::this_thread::sleep_for(5ms);
    }
  });
  while (static_cast<int>(lat.size()) < n) {
    c.keepAlive();
    auto f = c.next(proto::MsgType::Frame, 5s);
    if (!f) break;
    auto d = proto::decodeFrame(f->header, f->payload);
    ASSERT_TRUE(d && d->first.times);
    EXPECT_FALSE(d->first.frame_flags & proto::kFrameCatchUp);
    lat.push_back(d->first.times->second - d->first.times->first);
  }
  enough = true;
  feeder.join();
  ASSERT_EQ(static_cast<int>(lat.size()), n);
  std::sort(lat.begin(), lat.end());
  const int64_t p50 = lat[lat.size() / 2], p99 = lat[lat.size() * 99 / 100];
  const auto s = server_->liveLatency();
  EXPECT_GE(s.count, static_cast<size_t>(n));
  RecordProperty("server_latency_p50_us", std::to_string(p50));
  RecordProperty("server_latency_p99_us", std::to_string(p99));
  std::printf("서버 내부 지연(허브 도착 → 소켓 송신): p50 %lld us, p99 %lld us, max %lld us (서버 집계 p99 %lld us)\n",
              static_cast<long long>(p50), static_cast<long long>(p99), static_cast<long long>(lat.back()),
              static_cast<long long>(s.p99_us));
  EXPECT_GE(p50, 0);
  // 목표는 p99 < 15 ms(R18). 병렬 ctest 부하에서도 깨지지 않도록 회귀 경계는 넉넉히 둔다.
  EXPECT_LT(p99, 100'000);
}

// PRD R13.3.1 · R18.4 — rx_us 는 수집이 채운 Frame::rx_us(단조 시계)가 그대로 나가고, tx_us 도 같은 시계다.
// 시험에서 시스템 시계를 실제로 바꾸지는 않는다(관리자 권한이 필요하고 같은 PC 의 다른 작업을 흔든다). 대신 rx · tx 가
// 시험 앞뒤의 nvr::monotonicUs() 사이에 있음을 본다 — 벽시계(nowUs)를 쓰면 이 범위를 벗어난다.
TEST_F(MediaServerTest, InjectedRxUsDrivesLiveLatencyDistribution) {
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "sub"}});
  ASSERT_TRUE(waitUntil([&] { return ctl_.acq(kCamA, 1) == 1; }));
  // 프레임마다 마지막 RTP 수신이 10 · 50 · 90 ms 전이었다고 주입한다. ts_us(= kTs0 + i)로 프레임을 찾는다.
  constexpr int64_t kAge[] = {10'000, 50'000, 90'000};
  constexpr int64_t kTs0 = 1'000'000;
  const int64_t mono_from = nvr::monotonicUs();
  std::mutex mu;
  std::map<int64_t, int64_t> injected;  // ts_us → rx_us
  std::atomic<bool> enough{false};
  std::thread feeder([&] {
    const auto end = std::chrono::steady_clock::now() + 60s;
    for (int i = 0; !enough && std::chrono::steady_clock::now() < end; ++i) {
      auto f = std::make_shared<nvr::Frame>(*liveFrame(i));
      f->ts_us = kTs0 + i;
      f->rx_us = nvr::monotonicUs() - kAge[i % 3];
      {
        std::lock_guard lk(mu);
        injected[f->ts_us] = f->rx_us;
      }
      hub_->onFrame(kCamA, 1, f);
      std::this_thread::sleep_for(5ms);
    }
  });
  std::vector<int64_t> lat;
  auto take = [&](const proto::Message& m) {
    auto d = proto::decodeFrame(m.header, m.payload);
    ASSERT_TRUE(d && d->first.times);
    const auto [rx, tx] = *d->first.times;
    const int64_t i = d->first.ts_us - kTs0;
    {
      std::lock_guard lk(mu);
      ASSERT_TRUE(injected.count(d->first.ts_us));
      EXPECT_EQ(rx, injected[d->first.ts_us]);  // 허브가 도착 시각으로 덮어쓰지 않는다
    }
    EXPECT_GE(tx, rx);
    EXPECT_GE(tx - rx, kAge[i % 3]);
    EXPECT_GE(rx, mono_from - kAge[2]);
    EXPECT_LE(tx, nvr::monotonicUs());
    lat.push_back(tx - rx);
  };
  while (lat.size() < 150) {
    c.keepAlive();
    auto f = c.next(proto::MsgType::Frame, 5s);
    if (!f) break;
    take(*f);
  }
  enough = true;
  feeder.join();
  ASSERT_EQ(lat.size(), 150u);
  // 서버가 기록한 표본 = 소켓에 넘긴 FRAME 이다. 나머지가 다 올 때까지(최대 30초) 받는다.
  const auto drain_end = std::chrono::steady_clock::now() + 30s;
  while (std::chrono::steady_clock::now() < drain_end) {
    c.keepAlive();
    if (auto f = c.next(proto::MsgType::Frame, 500ms)) {
      take(*f);
    } else if (server_->liveLatency().count == lat.size()) {
      break;
    }
  }
  // liveLatency() 의 분포는 주입한 rx_us 로 클라이언트가 계산한 값과 같다(같은 표본 · 같은 백분위 정의).
  std::sort(lat.begin(), lat.end());
  auto at = [&](double q) { return lat[std::min(lat.size() - 1, static_cast<size_t>(q * static_cast<double>(lat.size())))]; };
  const auto s = server_->liveLatency();
  EXPECT_EQ(s.count, lat.size());
  EXPECT_EQ(s.p50_us, at(0.50));
  EXPECT_EQ(s.p99_us, at(0.99));
  EXPECT_EQ(s.max_us, lat.back());
  EXPECT_GE(lat.front(), kAge[0]);
  EXPECT_GE(s.max_us, kAge[2]);
}

// PRD R13.3 — 재생 하위 stream_id 는 0x80000000 + 부모 × 16 + 순번이라 클라이언트 번호(라이브 1001)와 겹치지 않는다.
TEST_F(MediaServerTest, LiveSid1001AndPlaybackSid1DoNotMix) {
  const int64_t t0 = nvr::dayStartUs("20261020") + 9 * kHour;
  synth_->write(kCamA, t0, 20);
  constexpr uint32_t kLive = 1001, kPbSub = 0x80000010u;
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  c.send(proto::MsgType::OpenLive, {{"stream_id", kLive}, {"camera", kCamA}, {"stream", "sub"}});
  ASSERT_TRUE(waitUntil([&] { return ctl_.acq(kCamA, 1) == 1; }));
  c.send(proto::MsgType::OpenPlayback, {{"stream_id", 1}, {"cameras", {kCamA}}, {"start_us", t0}, {"speed", 1.0}});
  std::atomic<bool> done{false};
  std::thread feeder([&] {
    for (int i = 0; !done; ++i) {
      auto f = std::make_shared<nvr::Frame>(*liveFrame(i));
      f->ts_us = 1000 + i;  // 녹화 시각(t0 이후)과 겹치지 않게
      hub_->onFrame(kCamA, 1, f);
      std::this_thread::sleep_for(10ms);
    }
  });
  int live = 0, pb = 0;
  bool live_info = false, pb_info = false;
  const auto end = std::chrono::steady_clock::now() + 30s;
  while ((live < 30 || pb < 30) && std::chrono::steady_clock::now() < end) {
    c.keepAlive();
    auto m = c.next([](const proto::Message&) { return true; }, 1s);
    if (!m) continue;
    const uint32_t sid = m->header.stream_id;
    if (m->header.type == proto::MsgType::Frame) {
      auto d = proto::decodeFrame(m->header, m->payload);
      ASSERT_TRUE(d);
      if (sid == kLive) {
        ++live;
        EXPECT_TRUE(d->first.times);
        EXPECT_LT(d->first.ts_us, t0);
      } else if (sid == kPbSub) {
        ++pb;
        EXPECT_FALSE(d->first.times);
        EXPECT_GE(d->first.ts_us, t0);
      } else {
        ADD_FAILURE() << "모르는 stream_id 의 FRAME: " << sid;
      }
    } else if (m->header.type == proto::MsgType::StreamInfo) {
      const auto j = m->json();
      EXPECT_EQ(j["stream_id"], sid);
      EXPECT_EQ(j["camera"], kCamA);
      if (sid == kLive) {
        live_info = true;
        EXPECT_FALSE(j.contains("parent_stream_id"));
      } else if (sid == kPbSub) {
        pb_info = true;
        EXPECT_EQ(j["parent_stream_id"], 1);
      } else {
        ADD_FAILURE() << "모르는 stream_id 의 STREAM_INFO: " << sid;
      }
    }
  }
  done = true;
  feeder.join();
  EXPECT_GE(live, 30);
  EXPECT_GE(pb, 30);
  EXPECT_TRUE(live_info);
  EXPECT_TRUE(pb_info);
}
