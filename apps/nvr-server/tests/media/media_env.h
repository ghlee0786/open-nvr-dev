#pragma once
// Media 서버 시험 공용: 시험 클라이언트 · 가짜 채널 제어 · 권한 프로파일을 갖춘 서버 fixture.
// 기능 시험(media_server_test.cpp)과 성능 기준 시험(media_perf_test.cpp)이 함께 쓴다.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <asio.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

#include "api/api_server.h"
#include "db/repos.h"
#include "live/ladder.h"
#include "live/live_hub.h"
#include "media/media_server.h"
#include "nvrcore/media_protocol.h"
#include "nvrcore/time.h"
#include "playback/synth.h"
#include "support/test_support.h"

namespace mediatest {

using namespace nvr::server;
using namespace std::chrono_literals;
using nlohmann::json;
using nvr::test::kSec;
namespace dto = nvr::dto;
namespace perm = nvr::perm;
namespace proto = nvr::media;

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

inline std::shared_ptr<const nvr::Frame> liveFrame(int i) {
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

inline std::optional<proto::Message> errorFor(Client& c, uint32_t sid) {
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

  // 관리자로 kCamA 의 sub 라이브를 열고 허브에 5 ms 마다 프레임을 넣으며, 받은 FRAME 의 (rx_us, tx_us) 를 n 개 모은다.
  // 다른 빌드와 겹쳐 송신이 300 ms 넘게 밀리면 서버가 다음 IDR 까지 버린다(정상 동작). 그래서 n 장만 넣고 끝내지 않고
  // 표본 n 개가 모일 때까지(최대 60초) 계속 넣는다. 모자라면 모은 만큼 돌려준다.
  std::vector<std::pair<int64_t, int64_t>> collectLiveTimes(size_t n) {
    std::vector<std::pair<int64_t, int64_t>> out;
    Client c(server_->port());
    if (!c.hello(admin_)) {
      ADD_FAILURE() << "HELLO 실패";
      return out;
    }
    c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "sub"}});
    if (!waitUntil([&] { return ctl_.acq(kCamA, 1) == 1; })) {
      ADD_FAILURE() << "라이브 채널을 잡지 않았다";
      return out;
    }
    std::atomic<bool> enough{false};
    std::thread feeder([&] {
      const auto end = std::chrono::steady_clock::now() + 60s;
      for (int i = 0; !enough && std::chrono::steady_clock::now() < end; ++i) {
        hub_->onFrame(kCamA, 1, liveFrame(i));
        std::this_thread::sleep_for(5ms);
      }
    });
    while (out.size() < n) {
      c.keepAlive();
      auto f = c.next(proto::MsgType::Frame, 5s);
      if (!f) break;
      auto d = proto::decodeFrame(f->header, f->payload);
      if (!d || !d->first.times) {
        ADD_FAILURE() << "라이브 FRAME 에 rx_us · tx_us 가 없다";
        break;
      }
      EXPECT_FALSE(d->first.frame_flags & proto::kFrameCatchUp);
      out.push_back(*d->first.times);
    }
    enough = true;
    feeder.join();
    return out;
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

}  // namespace mediatest
