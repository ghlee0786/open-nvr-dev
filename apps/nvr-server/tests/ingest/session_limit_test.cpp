// 카메라 세션 한도 실측(PRD R20.2 ②): 카메라가 SETUP 을 453 · 503 으로 거절하거나 TCP 연결을 거부하면, 그때 같은 카메라에
// 열려 있던 세션 수로 rtsp_cache.observed_max_sessions 를 남긴다. 열린 세션이 없으면(첫 세션부터 거절) 남기지 않는다.
// 가짜 카메라는 동시에 limit 개까지만 PLAY 를 받고 그 뒤 SETUP 에 거절 상태를 준다. 살아 있는(자리 잡은 뒤 프레임을 받는)
// 세션만 세고, 503 · 연결 거부는 연속될 때만 반영하며, 동시에 더 많이 받으면 올린다(리뷰 dc0b F1).
#include <gtest/gtest.h>

#include <atomic>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <asio.hpp>

#include "../record/record_env.h"
#include "ingest/camera_session_manager.h"
#include "ingest/recording_gap.h"
#include "ingest/recording_handover.h"
#include "nvrcore/time.h"
#include "rtsp/rtsp_message.h"

using namespace rectest;
using namespace std::chrono_literals;
using asio::ip::tcp;
using nlohmann::json;
using nvr::server::ingest::CameraSessionManager;
using nvr::server::ingest::IngestOptions;
using nvr::server::ingest::RecordingGapMeter;
using nvr::server::ingest::RecordingHandover;
using nvr::server::rtsp::RtspMessage;
using nvr::server::rtsp::StreamParser;

namespace {

std::string rtpPacket(uint16_t seq, uint32_t ts, bool marker, const std::vector<uint8_t>& nal) {
  std::string p = {static_cast<char>(0x80), static_cast<char>((marker ? 0x80 : 0) | 96), static_cast<char>(seq >> 8),
                   static_cast<char>(seq & 0xFF), static_cast<char>(ts >> 24), static_cast<char>(ts >> 16),
                   static_cast<char>(ts >> 8), static_cast<char>(ts), 0, 0, 0, 1};
  p.append(nal.begin(), nal.end());
  return std::string{'$', 0, static_cast<char>(p.size() >> 8), static_cast<char>(p.size() & 0xFF)} + p;
}

class LimitedCamera {
 public:
  LimitedCamera(int limit, std::string refuse_status) : limit_(limit), refuse_(std::move(refuse_status)) {
    acc_.open(tcp::v4());
    acc_.bind({asio::ip::make_address_v4("127.0.0.1"), 0});
    acc_.listen();
    th_ = std::thread([this] { acceptLoop(); });
  }
  ~LimitedCamera() {
    stopping_ = true;
    {
      asio::io_context io;
      tcp::socket s(io);
      std::error_code ec;
      s.connect(acc_.local_endpoint(), ec);  // 막힌 accept 를 깨운다
    }
    th_.join();
    for (auto& t : conns_) t.join();
  }
  std::string url() const { return "rtsp://127.0.0.1:" + std::to_string(acc_.local_endpoint().port()) + "/s"; }
  int refused() const { return refused_; }
  // 멈춤 흉내: 열린 연결은 그대로(FIN 없음) 두고 프레임만 끊으며, 그동안 새 요청에는 453
  void freeze(bool on) { frozen_ = on; }
  // 마지막으로 받은 연결 하나만 끊는다(그 채널이 다시 붙으며 거절을 받게)
  void kickLast() {
    std::lock_guard lk(socks_mu_);
    for (auto it = socks_.rbegin(); it != socks_.rend(); ++it)
      if (auto sp = it->lock()) {
        std::error_code ec;
        sp->shutdown(tcp::socket::shutdown_both, ec);
        return;
      }
  }
  // 재부팅 흉내: 열린 연결을 모두 끊고 boot 동안 모든 요청에 503
  void reboot(std::chrono::milliseconds boot) {
    booting_until_ = std::chrono::steady_clock::now() + boot;
    std::lock_guard lk(socks_mu_);
    for (auto& w : socks_)
      if (auto s = w.lock()) {
        std::error_code ec;
        s->shutdown(tcp::socket::shutdown_both, ec);
      }
  }

 private:
  void acceptLoop() {
    while (!stopping_) {
      std::error_code ec;
      auto s = std::make_shared<tcp::socket>(io_);
      acc_.accept(*s, ec);
      if (ec || stopping_) return;
      {
        std::lock_guard lk(socks_mu_);
        socks_.push_back(s);
      }
      conns_.emplace_back([this, s] { session(*s); });
    }
  }

  void session(tcp::socket& s) {
    std::mutex wmu;
    std::atomic<bool> done{false};
    std::thread streamer;
    bool playing = false;
    StreamParser parser;
    for (;;) {
      auto buf = parser.prepare(4096);
      std::error_code ec;
      const size_t n = s.read_some(asio::buffer(buf.data(), buf.size()), ec);
      if (ec || stopping_) break;
      parser.commit(n);
      for (auto item = parser.next(); item != StreamParser::Item::NeedMore; item = parser.next()) {
        if (item != StreamParser::Item::Message) continue;
        const RtspMessage& m = parser.message();
        std::string status = "200 OK", h, body;
        if (std::chrono::steady_clock::now() < booting_until_.load()) {
          status = "503 Service Unavailable";
        } else if (frozen_) {
          status = "453 Not Enough Bandwidth";
          ++refused_;
        } else if (m.method == "DESCRIBE") {
          body = "v=0\r\no=- 0 0 IN IP4 127.0.0.1\r\ns=x\r\nt=0 0\r\nm=video 0 RTP/AVP 96\r\na=control:trackID=0\r\n"
                 "a=rtpmap:96 H264/90000\r\na=fmtp:96 packetization-mode=1\r\n";
          h = "Content-Type: application/sdp\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
        } else if (m.method == "SETUP") {
          if (active_ >= limit_) {
            status = refuse_;
            ++refused_;
          } else {
            h = "Session: s" + std::to_string(n) + ";timeout=60\r\nTransport: RTP/AVP/TCP;unicast;interleaved=0-1\r\n";
          }
        } else if (m.method != "OPTIONS") {
          h = "Session: s\r\n";
        }
        if (m.method == "PLAY" && !playing && status == "200 OK") {
          playing = true;
          ++active_;
        }
        std::lock_guard lk(wmu);
        asio::write(s, asio::buffer("RTSP/1.0 " + status + "\r\nCSeq: " + std::to_string(m.cseq()) + "\r\n" + h + "\r\n" + body), ec);
      }
      if (playing && !streamer.joinable()) streamer = std::thread([&] { stream(s, wmu, done); });
    }
    done = true;
    if (streamer.joinable()) streamer.join();
    if (playing) --active_;
  }

  void stream(tcp::socket& s, std::mutex& wmu, std::atomic<bool>& done) {
    const auto ps = h264ParamSets();  // 00 00 00 01 SPS 00 00 00 01 PPS
    std::vector<std::vector<uint8_t>> nals;
    for (size_t i = 4, j; i < ps.size(); i = j + 4) {
      for (j = i; j + 4 <= ps.size() && !(ps[j] == 0 && ps[j + 1] == 0 && ps[j + 2] == 0 && ps[j + 3] == 1); ++j) {}
      if (j + 4 > ps.size()) j = ps.size();
      nals.emplace_back(ps.begin() + i, ps.begin() + j);
    }
    const auto start = std::chrono::steady_clock::now();
    uint16_t seq = 0;
    for (uint32_t i = 0; !done && !stopping_; ++i) {
      std::this_thread::sleep_until(start + i * 33'333us);
      if (frozen_) continue;  // 연결은 살아 있고 프레임만 오지 않는다
      std::string out;
      if (i % 30 == 0) {
        for (const auto& nal : nals) out += rtpPacket(seq++, i * 3000, false, nal);
        out += rtpPacket(seq++, i * 3000, true, {0x65, 0x88, 0x84, 0x00, static_cast<uint8_t>(i)});
      } else {
        out += rtpPacket(seq++, i * 3000, true, {0x41, 0x9A, 0x02, static_cast<uint8_t>(i)});
      }
      std::error_code ec;
      std::lock_guard lk(wmu);
      asio::write(s, asio::buffer(out), ec);
      if (ec) return;
    }
  }

  const int limit_;
  const std::string refuse_;
  std::atomic<int> active_{0}, refused_{0};
  std::atomic<std::chrono::steady_clock::time_point> booting_until_{};
  std::atomic<bool> frozen_{false};
  std::mutex socks_mu_;
  std::vector<std::weak_ptr<tcp::socket>> socks_;
  asio::io_context io_;
  tcp::acceptor acc_{io_};
  std::atomic<bool> stopping_{false};
  std::thread th_;
  std::vector<std::thread> conns_;
};

json channel(CameraSessionManager& m, const std::string& cam, const char* ch) {
  return m.diagnostics(cam)["channels"][ch];
}

json observed(Env& env, const std::string& cam) {
  const auto c = db::CameraRepo(*env.nvrdb).get(cam);
  return c && c->rtsp_cache.is_object() ? c->rtsp_cache.value("observed_max_sessions", json()) : json();
}

// 재연결 백오프를 1/4 로(PRD 1·2·4·8 초 → 0.25·0.5·1·2 초)
IngestOptions fastOpts() {
  IngestOptions o{nullptr, 1, {}};
  o.backoff_scale = 0.25;
  return o;
}

// 닫힌 포트(연결 거부)
std::string closedPortUrl() {
  asio::io_context io;
  tcp::acceptor a(io, {asio::ip::make_address_v4("127.0.0.1"), 0});
  const auto port = a.local_endpoint().port();
  a.close();
  return "rtsp://127.0.0.1:" + std::to_string(port) + "/s";
}

}  // namespace

// 녹화 채널(세션 1)이 받는 중에 라이브 서브(세션 2)의 SETUP 이 453 · 503 → 실측 한도 1. 녹화는 그대로 받는다.
class SessionLimit : public ::testing::TestWithParam<const char*> {};

TEST_P(SessionLimit, RejectedSecondSessionRecordsObservedLimit) {
  LimitedCamera camera(1, GetParam());
  Env env;
  const auto cam = env.addCamera(camera.url(), camera.url());
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), fastOpts());
  mgr.setRecordingAllowed(true);
  mgr.start();
  ASSERT_TRUE(waitUntil([&] { return channel(mgr, cam, "record")["state"] == "streaming"; }, 30s))
      << channel(mgr, cam, "record").dump(1);
  EXPECT_TRUE(observed(env, cam).is_null());
  mgr.acquireLive(cam, 1);
  ASSERT_TRUE(waitUntil([&] { return observed(env, cam) == 1; }, 60s)) << observed(env, cam) << channel(mgr, cam, "live").dump(1);
  EXPECT_GE(camera.refused(), 1);
  EXPECT_EQ(channel(mgr, cam, "record")["state"], "streaming");
  mgr.releaseLive(cam, 1);
  mgr.stop();
}

INSTANTIATE_TEST_SUITE_P(Statuses, SessionLimit, ::testing::Values("453 Not Enough Bandwidth", "503 Service Unavailable"),
                         [](const auto& info) { return std::string(info.param).substr(0, 3) == "453" ? "S453" : "S503"; });

// 같은 카메라의 다른 주소(라이브 서브)가 TCP 연결을 거부해도 열린 세션 수로 남긴다.
TEST(SessionLimitRefused, RefusedConnectionWithOpenSessionRecordsObservedLimit) {
  LimitedCamera camera(4, "453 Not Enough Bandwidth");
  Env env;
  const auto cam = env.addCamera(camera.url(), closedPortUrl());
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), fastOpts());
  mgr.setRecordingAllowed(true);
  mgr.start();
  ASSERT_TRUE(waitUntil([&] { return channel(mgr, cam, "record")["state"] == "streaming"; }, 30s));
  mgr.acquireLive(cam, 1);
  ASSERT_TRUE(waitUntil([&] { return observed(env, cam) == 1; }, 60s)) << channel(mgr, cam, "live").dump(1);
  mgr.releaseLive(cam, 1);
  mgr.stop();
}

// 열린 세션이 없을 때의 거절(첫 세션부터 453 · 카메라가 꺼져 연결 거부)은 한도를 0 으로 남기지 않는다.
TEST(SessionLimitRefused, FirstSessionRejectedRecordsNothing) {
  LimitedCamera camera(0, "453 Not Enough Bandwidth");
  Env env;
  const auto cam = env.addCamera(camera.url(), camera.url());
  const auto off = env.addCamera(closedPortUrl(), closedPortUrl());
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), fastOpts());
  mgr.setRecordingAllowed(true);
  mgr.start();
  auto failed = [&](const std::string& id) { return channel(mgr, id, "record")["state"] == "backoff"; };  // 한 번 실패해 쉰다
  ASSERT_TRUE(waitUntil([&] { return camera.refused() >= 1 && failed(cam) && failed(off); }, 30s))
      << channel(mgr, cam, "record").dump(1) << channel(mgr, off, "record").dump(1);
  mgr.stop();
  EXPECT_TRUE(observed(env, cam).is_null());
  EXPECT_TRUE(observed(env, off).is_null());
}

// 재부팅 흉내: 두 채널이 받다가 카메라가 모든 연결을 끊고 잠깐 503 → 다시 붙는다. 그동안의 거절은 살아 있는 세션이 없어
// 실측하지 않는다(정상 카메라의 한도가 1 로 굳지 않는다).
TEST(SessionLimitRefused, RebootDoesNotLowerLimit) {
  LimitedCamera camera(4, "453 Not Enough Bandwidth");
  Env env;
  const auto cam = env.addCamera(camera.url(), camera.url());
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), fastOpts());
  mgr.setRecordingAllowed(true);
  mgr.start();
  mgr.acquireLive(cam, 1);
  auto both = [&] {
    return channel(mgr, cam, "record")["state"] == "streaming" && channel(mgr, cam, "live")["state"] == "streaming";
  };
  ASSERT_TRUE(waitUntil(both, 30s));
  std::this_thread::sleep_for(6s);  // 둘 다 자리 잡음
  camera.reboot(3s);
  ASSERT_TRUE(waitUntil([&] { return channel(mgr, cam, "record")["state"] != "streaming"; }, 10s));
  ASSERT_TRUE(waitUntil(both, 60s)) << channel(mgr, cam, "record").dump(1);
  EXPECT_TRUE(observed(env, cam).is_null()) << observed(env, cam);
  mgr.releaseLive(cam, 1);
  mgr.stop();
}

// 낮아진 실측 한도(1)라도 같은 카메라에서 동시에 2 세션을 받으면 2 로 올린다.
TEST(SessionLimitRefused, ConcurrentSessionsRaiseObservedLimit) {
  LimitedCamera camera(4, "453 Not Enough Bandwidth");
  Env env;
  const auto cam = env.addCamera(camera.url(), camera.url());
  db::CameraRepo(*env.nvrdb).updateFields(cam, {{"rtsp_cache", {{"observed_max_sessions", 1}}}});
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), fastOpts());
  mgr.setRecordingAllowed(true);
  mgr.start();
  ASSERT_TRUE(waitUntil([&] { return channel(mgr, cam, "record")["state"] == "streaming"; }, 30s));
  mgr.acquireLive(cam, 1);
  ASSERT_TRUE(waitUntil([&] { return observed(env, cam) == 2; }, 30s)) << observed(env, cam) << channel(mgr, cam, "live").dump(1);
  mgr.releaseLive(cam, 1);
  mgr.stop();
}

// FIN 없는 멈춤(카메라가 얼어 프레임만 끊김): 녹화 채널은 RTP 무수신 5초 전이라 아직 online 이지만 프레임이 1.5초 넘게
// 오지 않는다. 그동안 다시 붙는 라이브 채널이 453 을 받아도 살아 있는 세션이 아니므로 실측하지 않는다(리뷰 dc0b MINOR 1 —
// 모든 연결을 끊는 재부팅 시험은 고치기 전 판도 통과했다).
TEST(SessionLimitRefused, FrozenStreamsWithoutFinDoNotLowerLimit) {
  LimitedCamera camera(4, "453 Not Enough Bandwidth");
  Env env;
  const auto cam = env.addCamera(camera.url(), camera.url());
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), fastOpts());
  mgr.setRecordingAllowed(true);
  mgr.start();
  ASSERT_TRUE(waitUntil([&] { return channel(mgr, cam, "record")["state"] == "streaming"; }, 30s));
  mgr.acquireLive(cam, 1);  // 녹화 다음에 붙으므로 마지막 연결이 라이브다
  ASSERT_TRUE(waitUntil([&] { return channel(mgr, cam, "live")["state"] == "streaming"; }, 30s));
  std::this_thread::sleep_for(6s);  // 둘 다 자리 잡음
  camera.freeze(true);
  std::this_thread::sleep_for(2500ms);  // 녹화 채널: 프레임 끊긴 지 1.5초 넘음 · RTP 무수신 5초 전(아직 online)
  ASSERT_EQ(channel(mgr, cam, "record")["state"], "streaming");
  const int before = camera.refused();
  camera.kickLast();
  ASSERT_TRUE(waitUntil([&] { return camera.refused() > before; }, 10s)) << channel(mgr, cam, "live").dump(1);
  std::this_thread::sleep_for(500ms);  // onClosed → 저장까지
  EXPECT_TRUE(observed(env, cam).is_null()) << observed(env, cam);
  camera.freeze(false);
  mgr.releaseLive(cam, 1);
  mgr.stop();
  EXPECT_TRUE(observed(env, cam).is_null()) << observed(env, cam);
}

// 피어 노드 세션(R20.2 모든 노드의 합, 리뷰 dc0b MINOR 2): 장애 조치 겹침으로 옛 노드가 한 세션을 쥔 채 이 노드의 첫 세션이
// 453 이면, 이 노드에 열린 세션은 없어도 피어 1 로 실측 1 을 남긴다. 피어 세션은 sessionCounts 의 상대편 값이다.
TEST(SessionLimitPeers, PeerSessionsCountWhenLocalFirstSessionIsRejected) {
  LimitedCamera camera(0, "453 Not Enough Bandwidth");
  Env env;
  const auto cam = env.addCamera(camera.url(), camera.url());
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), fastOpts());
  std::atomic<int64_t> asked_age{0};  // 수집 io 스레드가 쓴다
  mgr.setPeerSessions([&](const std::string& id, int64_t max_age_us) {
    asked_age = max_age_us;
    return id == cam ? 1 : 0;
  });
  mgr.setRecordingAllowed(true);
  mgr.start();
  ASSERT_TRUE(waitUntil([&] { return observed(env, cam) == 1; }, 30s)) << channel(mgr, cam, "record").dump(1);
  EXPECT_EQ(asked_age, 60'000'000);  // 끊긴 노드의 세션도 Session timeout 동안 센다
  mgr.stop();
}

// 이 노드 1 + 살아 있는 피어 2 가 동시에 받으면 한도는 3 이상 — 실측 1 을 3 으로 올린다. sessionCounts 는 받는 채널 수.
TEST(SessionLimitPeers, PeerSessionsRaiseObservedLimitAndSessionCounts) {
  LimitedCamera camera(4, "453 Not Enough Bandwidth");
  Env env;
  const auto cam = env.addCamera(camera.url(), camera.url());
  db::CameraRepo(*env.nvrdb).updateFields(cam, {{"rtsp_cache", {{"observed_max_sessions", 1}}}});
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), fastOpts());
  mgr.setPeerSessions([&](const std::string& id, int64_t max_age_us) {
    return id == cam && max_age_us <= 3'000'000 ? 2 : 0;  // 올리기는 살아 있는 피어(3초 안)만 묻는다
  });
  EXPECT_EQ(mgr.sessionCounts(), json::object());
  EXPECT_EQ(mgr.channelCounts(), json({{"cameras", 0}, {"live_relay", 0}}));
  EXPECT_EQ(mgr.rxBytes(), 0);
  mgr.setRecordingAllowed(true);
  mgr.start();
  ASSERT_TRUE(waitUntil([&] { return observed(env, cam) == 3; }, 30s)) << observed(env, cam);
  EXPECT_EQ(mgr.sessionCounts(), json({{cam, 1}}));
  EXPECT_EQ(mgr.channelCounts(), json({{"cameras", 1}, {"live_relay", 0}}));  // 이중화 화면의 노드 녹화 수(S14a)
  EXPECT_TRUE(waitUntil([&] { return mgr.rxBytes() > 0; }, 10s));          // 노드 부하 rx_mbps 의 계수기(S14b)
  mgr.stop();
}

namespace {
size_t events(Env& env, const std::string& cam, const std::string& type) {
  store::EventIndex::Query q;
  q.cameras = {cam};
  q.types = {type};
  return env.index->events().search(q).first.size();
}
}  // namespace

// H5-3(PRD R20.2 우선순위 「녹화(주) > … > 라이브 단계」 · R7.6 예외): 녹화 채널이 세션 한도로 거절되면 이 노드의 라이브 단계를
// 곧바로 비우고(시청자는 녹화 채널 팬아웃으로 — setLivePreempt) 1초 간격으로 다시 시도한다 — 전환 뒤 새 Active 의 녹화가
// 그 노드의 라이브 시청 때문에 막히지 않게.
TEST(SessionLimitRecord, RecordRejectedPreemptsLiveStage) {
  LimitedCamera camera(1, "453 Not Enough Bandwidth");
  Env env;
  const auto cam = env.addCamera(camera.url(), camera.url());
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), fastOpts());
  std::mutex mu;
  std::vector<int> preempted;
  mgr.setLivePreempt([&](const std::string& id, int stream) {
    {
      std::lock_guard lk(mu);
      if (id == cam) preempted.push_back(stream);
    }
    mgr.releaseLive(id, stream);  // LiveHub 가 시청자를 녹화 채널로 옮기면 그 stream 의 마지막 release 가 온다
  });
  mgr.setRecordingAllowed(false);
  mgr.start();
  mgr.acquireLive(cam, 1);
  ASSERT_TRUE(waitUntil([&] { return channel(mgr, cam, "live")["state"] == "streaming"; }, 30s)) << channel(mgr, cam, "live").dump(1);
  mgr.setRecordingAllowed(true);  // 이 노드가 녹화를 맡는다 — 카메라 세션 하나는 라이브가 쓰고 있다
  ASSERT_TRUE(waitUntil([&] { return channel(mgr, cam, "record")["state"] == "streaming"; }, 20s)) << channel(mgr, cam, "record").dump(1);
  EXPECT_EQ(channel(mgr, cam, "live")["state"], "idle");  // 머무름(linger 30초) 없이 닫혔다
  {
    std::lock_guard lk(mu);
    EXPECT_EQ(preempted, std::vector<int>{1});
  }
  mgr.stop();
}

// 한도가 풀리지 않으면 재시도 창(카메라 Session timeout, 기본 60초 — 시험은 3초) 동안은 늘지 않는 1초 간격, 지나면 보통 백오프로
// 돌아가고 이벤트 camera.record_session_limit 를 한 번 남긴다.
TEST(SessionLimitRecord, RecordRetriesEverySecondThenAlarmsOnce) {
  LimitedCamera camera(0, "453 Not Enough Bandwidth");
  Env env;
  const auto cam = env.addCamera(camera.url(), camera.url());
  auto o = fastOpts();
  o.session_limit_retry_window_ms = 3000;
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), o);
  mgr.setRecordingAllowed(true);
  mgr.start();
  ASSERT_TRUE(waitUntil([&] { return channel(mgr, cam, "record")["attempts"].size() >= 7; }, 20s)) << channel(mgr, cam, "record").dump(1);
  const json a = channel(mgr, cam, "record")["attempts"];
  // 보통 백오프(1/4 — 0.25 · 0.5 · 1 · 2 · 4초)라면 6번째 → 7번째는 3초 넘게 쉰다. 1초(1/4 → 0.25초) 그대로다.
  EXPECT_LT(a[6]["started_us"].get<int64_t>() - a[5]["started_us"].get<int64_t>(), 1'500'000) << a.dump();
  EXPECT_EQ(events(env, cam, "camera.record_session_limit"), 0u);
  ASSERT_TRUE(waitUntil([&] { return events(env, cam, "camera.record_session_limit") == 1; }, 20s));
  const size_t n = channel(mgr, cam, "record")["attempts"].size();
  ASSERT_TRUE(waitUntil([&] { return channel(mgr, cam, "record")["attempts"].size() >= n + 2; }, 20s));
  EXPECT_EQ(events(env, cam, "camera.record_session_limit"), 1u);
  mgr.stop();
}

// H5-4: 녹화 채널(stream 0)이 세션 한도로 거절돼 붙지 못한 카메라 — 하트비트 record_blocked. 붙으면 빠진다.
TEST(SessionLimitRecord, RecordBlockedListsCamerasRefusedBySessionLimit) {
  LimitedCamera camera(0, "453 Not Enough Bandwidth");
  Env env;
  const auto cam = env.addCamera(camera.url(), camera.url());
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), fastOpts());
  EXPECT_TRUE(mgr.recordBlocked().empty());
  mgr.setRecordingAllowed(true);
  mgr.start();
  ASSERT_TRUE(waitUntil([&] { return mgr.recordBlocked().count(cam) > 0; }, 20s)) << channel(mgr, cam, "record").dump(1);
  EXPECT_TRUE(mgr.recordingDigest().empty());
  mgr.stop();

  LimitedCamera open(2, "453 Not Enough Bandwidth");
  Env env2;
  const auto cam2 = env2.addCamera(open.url(), open.url());
  CameraSessionManager ok(*env2.nvrdb, env2.index.get(), fastOpts());
  ok.setRecordingAllowed(true);
  ok.start();
  ASSERT_TRUE(waitUntil([&] { return ok.recordingDigest().count(cam2) > 0; }, 30s)) << channel(ok, cam2, "record").dump(1);
  EXPECT_TRUE(ok.recordBlocked().empty());
  ok.stop();
}

namespace {
// 두 노드의 수집 — 같은 카메라(같은 id)를 각자의 nvr.db 에 두고 각자 연다. 하트비트 바퀴(시험 0.3초)마다 옛 노드는 새 Active 의
// recording_digest · record_blocked 를 보고(H5-1 · H5-4), 새 Active 는 옛 노드 digest 를 마지막으로 본 시각으로 공백을 잰다(H5-2).
struct HandoverRig {
  explicit HandoverRig(int limit) : camera(limit, "453 Not Enough Bandwidth") {
    auto same = [](nvr::dto::Camera& c) { c.id = "cam-h"; };
    old_env.addCamera(camera.url(), camera.url(), same);
    new_env.addCamera(camera.url(), camera.url(), same);
  }
  // 옛 노드가 녹화하다가 내려가고(넘겨주기로 쥠) 새 Active 가 녹화를 맡는다. 공백을 다 재면 detail, 양보는 yielded 에.
  std::optional<json> switchover(std::chrono::seconds timeout) {
    old_node.setRecordingAllowed(true);
    old_node.start();
    if (!waitUntil([&] { return old_node.recordingDigest().count("cam-h") > 0; }, 30s)) return std::nullopt;
    handover.begin(old_node.recordingDigest());
    old_node.setRecordingKeep(handover.keep());
    old_node.setRecordingAllowed(false);
    gap.begin("switchover", "node-a", 2, nvr::nowUs());
    new_node.setRecordingAllowed(true);
    new_node.start();
    std::optional<json> detail;
    int64_t hb = 0;
    waitUntil([&] {
      const int64_t now = nvr::nowUs();
      for (const auto& c : old_node.recordingDigest()) old_seen[c] = now;
      for (auto& y : handover.yieldBlocked(new_node.recordBlocked(), ++hb)) yielded.push_back(y);
      old_node.setRecordingKeep(handover.tick(new_node.recordingDigest(), nvr::monotonicUs()));
      if (!detail) detail = gap.tick(new_node.recordingDigest(), old_seen, nvr::nowUs());
      std::this_thread::sleep_for(300ms);
      return detail.has_value();
    }, timeout);
    return detail;
  }
  ~HandoverRig() {
    new_node.stop();
    old_node.stop();
  }
  LimitedCamera camera;
  Env old_env, new_env;
  CameraSessionManager old_node{*old_env.nvrdb, old_env.index.get(), fastOpts()};
  CameraSessionManager new_node{*new_env.nvrdb, new_env.index.get(), fastOpts()};
  RecordingHandover handover{30'000'000};
  RecordingGapMeter gap{150'000};  // 「아직 녹화 중」 = 같은 바퀴에 봄(바퀴 0.3초 — 한 바퀴 앞에 본 것은 공백)
  std::map<std::string, int64_t> old_seen;
  std::vector<json> yielded;
};
}  // namespace

// H5-4(PRD R7.5 예외 · R20.2): 한도가 겹침을 못 받는 카메라(한도 1) — 옛 노드가 넘겨주기로 녹화를 쥔 채 새 Active 의 녹화가
// 세션 한도로 막히면, 새 Active 가 record_blocked 를 두 번 연속 알린 뒤 옛 노드가 양보한다(녹화를 멈춰 세션을 돌려줌 —
// break-before-make). 굳지 않고 새 Active 가 녹화하며, 공백(H5-2)은 0 이 아닌 실측 값으로 남는다.
TEST(SessionLimitHandover, OldNodeYieldsAfterTwoBlockedHeartbeatsAndGapIsMeasured) {
  HandoverRig rig(1);
  const auto detail = rig.switchover(60s);
  ASSERT_TRUE(detail.has_value()) << channel(rig.new_node, "cam-h", "record").dump(1) << channel(rig.old_node, "cam-h", "record").dump(1);
  ASSERT_EQ(rig.yielded.size(), 1u);
  EXPECT_EQ(rig.yielded[0]["camera"], "cam-h");
  EXPECT_EQ(rig.yielded[0]["reason"], "session_limit");
  EXPECT_TRUE(rig.new_node.recordingDigest().count("cam-h"));
  EXPECT_FALSE(rig.old_node.recordingDigest().count("cam-h"));
  EXPECT_TRUE(rig.new_node.recordBlocked().empty());
  ASSERT_TRUE((*detail)["gaps"].contains("cam-h")) << detail->dump();
  EXPECT_GT((*detail)["gaps"]["cam-h"].get<int64_t>(), 0) << detail->dump();
  EXPECT_EQ((*detail)["max_gap_ms"], (*detail)["gaps"]["cam-h"]);
  EXPECT_TRUE((*detail)["unmeasured"].empty());
}

// 한도가 겹침을 받는 카메라(한도 2)는 양보하지 않는다 — make-before-break 그대로, 공백 0.
TEST(SessionLimitHandover, RoomyCameraKeepsMakeBeforeBreak) {
  HandoverRig rig(2);
  const auto detail = rig.switchover(60s);
  ASSERT_TRUE(detail.has_value()) << channel(rig.new_node, "cam-h", "record").dump(1);
  EXPECT_TRUE(rig.yielded.empty());
  EXPECT_TRUE(rig.old_node.recordingDigest().count("cam-h"));  // 겹침 30초 동안 옛 노드도 녹화
  EXPECT_EQ((*detail)["gaps"]["cam-h"], 0) << detail->dump();
}
