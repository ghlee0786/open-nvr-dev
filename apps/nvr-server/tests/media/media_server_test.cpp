#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <asio.hpp>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <thread>

#include "db/repos.h"
#include "live/live_hub.h"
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

    server_ = std::make_unique<media::MediaServer>(
        media::MediaDeps{*auth_, *perms_, *hub_, synth_->index(), synth_->keys()});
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
  auto fm = proto::decodeFrame(first->payload);
  ASSERT_TRUE(fm);
  EXPECT_TRUE(fm->first.frame_flags & proto::kFrameKey);
  EXPECT_EQ(fm->first.codec, nvr::Codec::H264);
  EXPECT_EQ(std::vector<uint8_t>(fm->second.begin(), fm->second.begin() + kParams.size()), kParams);
  EXPECT_EQ(ctl_.acq(kCamA, 1), 1);  // auto 는 sub(1)

  // 구독 뒤에 넣은 프레임도 이어서 온다.
  hub_->onFrame(kCamA, 1, liveFrame(30));
  int frames = 1;
  while (c.next(proto::MsgType::Frame, 2s)) {
    if (++frames == 31) break;
  }
  EXPECT_EQ(frames, 31);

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
  EXPECT_EQ(info->json()["stream_id"], 7001);
  EXPECT_EQ(info->json()["camera"], kCamA);
  EXPECT_EQ(info->json()["display_from_us"], start);
  auto f = c.next(proto::MsgType::Frame);
  ASSERT_TRUE(f);
  EXPECT_EQ(f->header.stream_id, 7001u);
  auto fm = proto::decodeFrame(f->payload);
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
