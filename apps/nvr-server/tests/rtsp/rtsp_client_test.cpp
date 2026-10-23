// 시험 카메라(mediamtx + ffmpeg)에 실제로 붙는 RtspClient 시험
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <condition_variable>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <asio.hpp>

#include "nvrcore/nal.h"
#include "nvrcore/time.h"
#include "rtsp/rtsp_client.h"
#include "support/test_support.h"

using namespace nvr::server::rtsp;
using namespace std::chrono_literals;

namespace {

// 콜백이 io 스레드에서 오므로 잠가서 모은다.
struct Events {
  std::mutex mu;
  std::condition_variable cv;
  std::vector<StageEvent> stages;
  std::vector<nvr::Frame> frames;
  std::vector<nvr::StreamParams> infos;
  std::optional<std::pair<std::string, std::string>> closed;

  void attach(RtspClient& c) {
    c.on_stage = [this](const StageEvent& e) { add([&] { stages.push_back(e); }); };
    c.on_stream_info = [this](const nvr::StreamParams& p) { add([&] { infos.push_back(p); }); };
    c.on_frame = [this](nvr::Frame&& f) { add([&] { frames.push_back(std::move(f)); }); };
    c.on_closed = [this](const std::string& cls, const std::string& detail) {
      add([&] { closed.emplace(cls, detail); });
    };
  }
  template <class F>
  void add(F&& f) {
    {
      std::lock_guard lk(mu);
      f();
    }
    cv.notify_all();
  }
  template <class P>
  bool waitFor(P pred, std::chrono::milliseconds timeout) {
    std::unique_lock lk(mu);
    return cv.wait_for(lk, timeout, pred);
  }
  bool hasStage(Stage s) {
    for (const auto& e : stages)
      if (e.stage == s) return true;
    return false;
  }
  std::vector<std::string> names() {
    std::lock_guard lk(mu);
    std::vector<std::string> out;
    for (const auto& e : stages) out.push_back(stageName(e.stage));
    return out;
  }
  std::string dump() {
    std::lock_guard lk(mu);
    std::string s;
    for (const auto& e : stages)
      s += std::string("\n  ") + stageName(e.stage) + " ok=" + (e.ok ? "1" : "0") + (e.skipped ? " skipped" : "") +
           " t_ms=" + std::to_string(e.t_us / 1000) + " " + e.detail + (e.failure_class.empty() ? "" : " [" + e.failure_class + "]");
    if (closed) s += "\n  closed: " + closed->first + " " + closed->second;
    return s;
  }
  const StageEvent* find(Stage s) {
    for (const auto& e : stages)
      if (e.stage == s) return &e;
    return nullptr;
  }
};

// io_context 를 도는 스레드. RtspClient 보다 먼저 만들고 나중에 없앤다.
struct IoThread {
  asio::io_context io;
  asio::executor_work_guard<asio::io_context::executor_type> work = asio::make_work_guard(io);
  std::thread th{[this] { io.run(); }};
  ~IoThread() {
    work.reset();
    io.stop();
    th.join();
  }
};

// STREAMING 에 들어가 frames 개를 받을 때까지(또는 닫힐 때까지) 기다린다.
bool streaming(Events& ev, size_t frames = 1, std::chrono::milliseconds timeout = 20s) {
  if (!ev.waitFor([&] { return ev.closed.has_value() || ev.frames.size() >= frames; }, timeout)) return false;
  std::lock_guard lk(ev.mu);
  return !ev.closed && ev.hasStage(Stage::Streaming);
}

const std::vector<std::string> kFullOrder = {"RESOLVE", "TCP_CONNECT", "OPTIONS",   "DESCRIBE",       "AUTH",
                                             "SETUP",   "PLAY",        "FIRST_RTP", "FIRST_KEYFRAME", "STREAMING"};

}  // namespace

class RtspClientCodec : public ::testing::TestWithParam<nvr::Codec> {};

TEST_P(RtspClientCodec, StagesFirstKeyframeTimestampsAndFps) {
  const nvr::Codec codec = GetParam();
  nvr::test::TestCameraOptions co;
  co.codec = codec;
  nvr::test::TestCamera cam(co);

  Events ev;
  IoThread io;
  RtspOptions o;
  o.url = cam.mainUrl();
  RtspClient client(io.io, o);
  ev.attach(client);
  client.start();
  // 약 2초(60 프레임). 병렬 ctest 로 CPU 가 바쁘면 소프트웨어 인코더(libkvazaar)가 늦어지므로 넉넉히 기다린다.
  ASSERT_TRUE(streaming(ev, 61, 45s)) << ev.dump() << "\n  frames=" << ev.frames.size();
  client.stop();

  std::lock_guard lk(ev.mu);
  std::vector<std::string> names;
  for (const auto& e : ev.stages) {
    names.push_back(stageName(e.stage));
    EXPECT_TRUE(e.ok) << stageName(e.stage) << " " << e.detail;
  }
  EXPECT_EQ(names, kFullOrder);
  EXPECT_TRUE(ev.find(Stage::Auth)->skipped);  // 인증 없는 카메라
  for (size_t i = 1; i < ev.stages.size(); ++i) EXPECT_GE(ev.stages[i].t_us, ev.stages[i - 1].t_us);

  // 첫 프레임은 키프레임이고 파라미터셋을 담는다.
  const auto& first = ev.frames.front();
  EXPECT_TRUE(first.key);
  EXPECT_EQ(first.codec, codec);
  EXPECT_EQ(first.track, nvr::Track::Video);
  EXPECT_TRUE(nvr::nal::hasParamSets(codec, first.data));
  nvr::nal::ParamSets ps;
  nvr::nal::collectParamSets(codec, first.data, ps);
  auto wh = nvr::nal::spsResolution(codec, ps.sps);
  ASSERT_TRUE(wh);
  EXPECT_EQ(*wh, std::make_pair(1280, 720));

  ASSERT_FALSE(ev.infos.empty());
  EXPECT_EQ(ev.infos[0].codec, codec);
  EXPECT_EQ(ev.infos[0].width, 1280);
  EXPECT_EQ(ev.infos[0].height, 720);
  EXPECT_TRUE(nvr::nal::hasParamSets(codec, ev.infos[0].extradata));

  // ts 는 서버 UTC 기준(R2.4)이고 단조 증가, 간격으로 잰 fps 는 약 30. 새 세션의 첫 프레임만 DISCONTINUITY.
  EXPECT_LT(std::llabs(first.ts_us - nvr::nowUs()), 60'000'000);
  EXPECT_TRUE(first.discontinuity);
  EXPECT_FALSE(first.clock_unsynced);
  for (const auto& f : ev.frames) EXPECT_GT(f.rx_us, 0);  // 마지막 RTP 패킷 수신 시각(monotonicUs)
  for (size_t i = 1; i < ev.frames.size(); ++i) {
    EXPECT_GT(ev.frames[i].ts_us, ev.frames[i - 1].ts_us) << "frame " << i;
    EXPECT_FALSE(ev.frames[i].discontinuity) << "frame " << i;
  }
  const double span_s = (ev.frames.back().ts_us - first.ts_us) / 1e6;
  const double fps = (ev.frames.size() - 1) / span_s;
  EXPECT_NEAR(fps, 30.0, 2.0);
  // 30 프레임마다 키프레임(-g 30)
  int keys = 0;
  for (const auto& f : ev.frames) keys += f.key;
  EXPECT_GE(keys, 2);

  // stats 는 도착 기준이라 부하에 따라 흔들린다 — 값이 채워졌는지만 본다.
  auto st = client.stats();
  EXPECT_GT(st.fps, 0.0);
  EXPECT_GT(st.bitrate_kbps, 0.0);
  EXPECT_EQ(st.lost, 0u);
}

INSTANTIATE_TEST_SUITE_P(Codecs, RtspClientCodec, ::testing::Values(nvr::Codec::H264, nvr::Codec::H265),
                         [](const auto& info) { return std::string(nvr::codecName(info.param)); });

// PRD R18 회귀 시험: AU 의 마지막 RTP 패킷 수신(rx_us) → 프레임 콜백까지의 지연. p99 가 5 ms 를 넘으면 실패.
class RtspClientLatency : public ::testing::TestWithParam<nvr::Codec> {};

TEST_P(RtspClientLatency, RxToCallbackP99Under5ms) {
  const nvr::Codec codec = GetParam();
  nvr::test::TestCameraOptions co;
  co.codec = codec;
  nvr::test::TestCamera cam(co);

  std::mutex mu;
  std::condition_variable cv;
  std::vector<int64_t> lat_us;
  bool first_key = false;
  std::optional<std::string> closed;
  IoThread io;
  RtspOptions o;
  o.url = cam.mainUrl();
  RtspClient client(io.io, o);
  client.on_shared_frame = [&](std::shared_ptr<const nvr::Frame> f, int64_t rx_us) {
    const int64_t now = monotonicUs();  // 콜백에 들어온 즉시
    std::lock_guard lk(mu);
    if (lat_us.empty()) first_key = f->key && nvr::nal::hasParamSets(codec, f->data);
    lat_us.push_back(now - rx_us);
    cv.notify_all();
  };
  client.on_closed = [&](const std::string& cls, const std::string& d) {
    std::lock_guard lk(mu);
    closed = cls + " " + d;
    cv.notify_all();
  };
  client.start();
  constexpr size_t kFrames = 120;  // 약 4초
  {
    std::unique_lock lk(mu);
    ASSERT_TRUE(cv.wait_for(lk, 45s, [&] { return closed || lat_us.size() >= kFrames; }));
    ASSERT_FALSE(closed) << *closed;
  }
  client.stop();

  std::lock_guard lk(mu);
  EXPECT_TRUE(first_key);
  std::vector<int64_t> v = lat_us;
  std::sort(v.begin(), v.end());
  auto pct = [&](double p) { return v[std::min(v.size() - 1, static_cast<size_t>(p * v.size()))]; };
  const int64_t p50 = pct(0.50), p95 = pct(0.95), p99 = pct(0.99), mx = v.back();
  std::printf("[지연] %s 마지막 RTP 수신 → 프레임 콜백: n=%zu p50=%lld p95=%lld p99=%lld max=%lld us\n",
              nvr::codecName(codec), v.size(), static_cast<long long>(p50), static_cast<long long>(p95),
              static_cast<long long>(p99), static_cast<long long>(mx));
  RecordProperty("rx_to_callback_p50_us", static_cast<int>(p50));
  RecordProperty("rx_to_callback_p99_us", static_cast<int>(p99));
  EXPECT_GE(v.front(), 0);
  EXPECT_LE(p99, 5000) << "p99 " << p99 << " us 가 5 ms 를 넘었다";
}

INSTANTIATE_TEST_SUITE_P(Codecs, RtspClientLatency, ::testing::Values(nvr::Codec::H264, nvr::Codec::H265),
                         [](const auto& info) { return std::string(nvr::codecName(info.param)); });

TEST(RtspClientAuth, CredentialsAndFastReconnectCache) {
  nvr::test::TestCameraOptions co;
  co.user = "nvr";
  co.password = "secret1";
  nvr::test::TestCamera cam(co);

  IoThread io;
  RtspOptions o;
  o.url = cam.mainUrl();
  o.username = co.user;
  o.password = co.password;

  nlohmann::json cache;
  {
    Events ev;
    RtspClient client(io.io, o);
    ev.attach(client);
    client.start();
    ASSERT_TRUE(streaming(ev)) << ev.dump();
    client.stop();
    EXPECT_EQ(ev.names(), kFullOrder);
    std::lock_guard lk(ev.mu);
    EXPECT_EQ(ev.find(Stage::Describe)->detail, "AUTH_CHALLENGE");
    EXPECT_TRUE(ev.find(Stage::Auth)->ok);
    EXPECT_FALSE(ev.find(Stage::Auth)->skipped);
    cache = client.cache();
  }
  ASSERT_TRUE(cache.is_object()) << cache.dump();
  for (const char* k : {"auth", "sdp", "controls", "session_timeout", "transport", "setup_pipelining", "inband_ps", "codec"})
    EXPECT_TRUE(cache.contains(k)) << k << " " << cache.dump();
  EXPECT_EQ(cache["auth"]["scheme"], "basic");
  EXPECT_EQ(cache["transport"], "tcp");
  EXPECT_EQ(cache["setup_pipelining"], true);
  EXPECT_GT(cache["session_timeout"].get<int>(), 0);

  // 캐시로 다시: OPTIONS 생략 + 선제 Authorization → DESCRIBE 한 번(401 없음)
  {
    Events ev;
    RtspOptions o2 = o;
    o2.cache = cache;
    RtspClient client(io.io, o2);
    ev.attach(client);
    client.start();
    ASSERT_TRUE(streaming(ev)) << ev.dump();
    client.stop();
    EXPECT_EQ(ev.names(), kFullOrder) << ev.dump();
    std::lock_guard lk(ev.mu);
    EXPECT_TRUE(ev.find(Stage::Options)->skipped);
    int describes = 0;
    for (const auto& e : ev.stages)
      if (e.stage == Stage::Describe) {
        ++describes;
        EXPECT_NE(e.detail, "AUTH_CHALLENGE");
        EXPECT_FALSE(e.skipped);
      }
    EXPECT_EQ(describes, 1);
    EXPECT_TRUE(ev.find(Stage::Auth)->ok);
  }

  // fast_start: 캐시 SDP 로 DESCRIBE 도 건너뛰고 SETUP 부터
  {
    Events ev;
    RtspOptions o3 = o;
    o3.cache = cache;
    o3.fast_start = true;
    RtspClient client(io.io, o3);
    ev.attach(client);
    client.start();
    ASSERT_TRUE(streaming(ev)) << ev.dump();
    client.stop();
    std::lock_guard lk(ev.mu);
    EXPECT_TRUE(ev.find(Stage::Options)->skipped);
    EXPECT_TRUE(ev.find(Stage::Describe)->skipped);
    EXPECT_TRUE(ev.find(Stage::Setup)->ok);
  }

  // fast_start 인데 캐시의 control 이 낡았다 → SETUP 4xx → 일반 경로로 되돌아가 성공
  {
    Events ev;
    RtspOptions o4 = o;
    o4.cache = cache;
    o4.cache["controls"]["video"] = "rtsp://127.0.0.1:" + std::to_string(cam.rtspPort()) + "/gone/trackID=0";
    o4.fast_start = true;
    RtspClient client(io.io, o4);
    ev.attach(client);
    client.start();
    ASSERT_TRUE(streaming(ev)) << ev.dump();
    client.stop();
    std::lock_guard lk(ev.mu);
    const StageEvent* setup = ev.find(Stage::Setup);
    ASSERT_NE(setup, nullptr);
    EXPECT_FALSE(setup->ok) << ev.dump();
    int describes = 0;
    for (const auto& e : ev.stages) describes += e.stage == Stage::Describe && !e.skipped;
    EXPECT_EQ(describes, 1) << ev.dump();
  }
}

TEST(RtspClientAuth, WrongPasswordFailsWithAuth) {
  nvr::test::TestCameraOptions co;
  co.user = "nvr";
  co.password = "secret1";
  nvr::test::TestCamera cam(co);

  Events ev;
  IoThread io;
  RtspOptions o;
  o.url = cam.mainUrl();
  o.username = "nvr";
  o.password = "wrong";
  RtspClient client(io.io, o);
  ev.attach(client);
  client.start();
  // mediamtx 는 틀린 자격 증명에 약 2초 뒤 401 을 준다.
  ASSERT_TRUE(ev.waitFor([&] { return ev.closed.has_value(); }, 30s)) << ev.dump();
  std::lock_guard lk(ev.mu);
  EXPECT_EQ(ev.closed->first, "auth");
  const StageEvent* failed = ev.find(Stage::Failed);
  ASSERT_NE(failed, nullptr);
  EXPECT_EQ(failed->failure_class, "auth");
  EXPECT_FALSE(failed->ok);
  EXPECT_EQ(ev.stages.back().stage, Stage::Failed);
  EXPECT_FALSE(ev.hasStage(Stage::Streaming));
  EXPECT_TRUE(ev.frames.empty());
}

TEST(RtspClientClose, PublisherStopClosesSession) {
  nvr::test::TestCamera cam(nvr::test::TestCameraOptions{});
  Events ev;
  IoThread io;
  RtspOptions o;
  o.url = cam.mainUrl();
  o.rtp_timeout_ms = 3000;
  RtspClient client(io.io, o);
  ev.attach(client);
  client.start();
  ASSERT_TRUE(streaming(ev)) << ev.dump();
  cam.stopPublishers();
  ASSERT_TRUE(ev.waitFor([&] { return ev.closed.has_value(); }, 20s)) << ev.dump();
  std::lock_guard lk(ev.mu);
  EXPECT_TRUE(ev.closed->first == "network" || ev.closed->first == "timeout") << ev.closed->first;
  EXPECT_EQ(ev.stages.back().stage, Stage::Failed);
}

// TestCamera 는 TCP 전용이라, UDP 시험은 RTP/RTCP UDP 리스너를 연 mediamtx 를 직접 띄운다.
TEST(RtspClientUdp, StreamsOverUdp) {
  namespace t = nvr::test;
  // TestCamera 와 같이: 부하로 기동이 늦을 수 있어 단계마다 60초까지 기다리고, 실패하면 새 포트로 처음부터(모두 3번).
  t::TempDir dir;
  const std::string enc = t::pickEncoder(nvr::Codec::H264);
  std::unique_ptr<t::Process> server, publisher;
  std::string url, why;
  for (int attempt = 0; attempt < 3 && !publisher; ++attempt) {
    publisher.reset();
    server.reset();
    const uint16_t port = t::allocatePort();
    const uint16_t rtp = static_cast<uint16_t>(t::allocatePort() & ~1u);  // RTP 짝수 · RTCP 그다음
    url = "rtsp://127.0.0.1:" + std::to_string(port) + "/main";
    const auto log = dir.path() / ("mediamtx-" + std::to_string(port) + ".log");
    auto yml = dir.path() / ("mediamtx-" + std::to_string(port) + ".yml");
    std::ofstream(yml) << "logLevel: info\nlogDestinations: [stdout]\napi: false\nmetrics: false\npprof: false\n"
                          "playback: false\nrtmp: false\nhls: false\nwebrtc: false\nsrt: false\nmoq: false\n"
                          "rtsp: true\nrtspTransports: [udp, tcp]\nrtspEncryption: \"no\"\n"
                       << "rtspAddress: 127.0.0.1:" << port << "\nrtpAddress: 127.0.0.1:" << rtp
                       << "\nrtcpAddress: 127.0.0.1:" << rtp + 1 << "\npaths:\n  main:\n";
    server = std::make_unique<t::Process>(t::mediamtxExe(), std::vector<std::string>{t::utf8Path(yml)}, log);
    int st = 0;
    t::waitUntil([&] { return !server->running() || (st = t::rtspDescribe(url, {}, {}, 1000).status) != 0; }, 60s);
    if (st == 0) {
      why += "\n[포트 " + std::to_string(port) + "] UDP 를 연 mediamtx 를 띄우지 못했다";
      continue;
    }
    std::vector<std::string> args = {"-hide_banner", "-nostdin", "-loglevel", "warning", "-re", "-f", "lavfi", "-i",
                                     "testsrc=size=1280x720:rate=30", "-c:v", enc};
    for (auto& a : t::encoderArgs(enc, 30)) args.push_back(a);
    for (const char* a : {"-f", "rtsp", "-rtsp_transport", "tcp"}) args.emplace_back(a);
    args.push_back(url);
    publisher = std::make_unique<t::Process>(t::ffmpegExe(), args, dir.path() / ("ffmpeg-" + std::to_string(port) + ".log"));
    t::waitUntil([&] {
      return !server->running() || !publisher->running() || (st = t::rtspDescribe(url, {}, {}, 1000).status) == 200;
    }, 60s);
    if (st != 200) {
      why += "\n[포트 " + std::to_string(port) + "] 게시가 준비되지 않았다";
      publisher.reset();
    }
  }
  ASSERT_TRUE(publisher) << "UDP 시험 카메라를 3번 띄워 보았지만 준비되지 않았다:" << why;

  Events ev;
  IoThread io;
  RtspOptions o;
  o.url = url;
  o.tcp = false;
  RtspClient client(io.io, o);
  ev.attach(client);
  client.start();
  ASSERT_TRUE(streaming(ev, 31)) << ev.dump();
  client.stop();
  EXPECT_EQ(ev.names(), kFullOrder);
  std::lock_guard lk(ev.mu);
  EXPECT_NE(ev.find(Stage::Setup)->detail.find("server_port"), std::string::npos) << ev.find(Stage::Setup)->detail;
  EXPECT_TRUE(ev.frames.front().key);
  for (size_t i = 1; i < ev.frames.size(); ++i) EXPECT_GT(ev.frames[i].ts_us, ev.frames[i - 1].ts_us);
  EXPECT_EQ(client.cache()["transport"], "udp");
}

TEST(RtspClientClose, StopGivesNoCallbacksAndConnectFailureIsNetwork) {
  IoThread io;
  // 아무도 듣지 않는 포트 → TCP_CONNECT 실패(network)
  {
    Events ev;
    RtspOptions o;
    o.url = "rtsp://127.0.0.1:" + std::to_string(nvr::test::allocatePort()) + "/main";
    RtspClient client(io.io, o);
    ev.attach(client);
    client.start();
    ASSERT_TRUE(ev.waitFor([&] { return ev.closed.has_value(); }, 15s)) << ev.dump();
    std::lock_guard lk(ev.mu);
    EXPECT_EQ(ev.closed->first, "network");
    const StageEvent* tcp = ev.find(Stage::TcpConnect);
    ASSERT_NE(tcp, nullptr);
    EXPECT_FALSE(tcp->ok);
  }
  // stop 뒤로는 on_closed 를 부르지 않는다.
  {
    Events ev;
    RtspOptions o;
    o.url = "rtsp://127.0.0.1:" + std::to_string(nvr::test::allocatePort()) + "/main";
    RtspClient client(io.io, o);
    ev.attach(client);
    client.start();
    client.stop();
    std::this_thread::sleep_for(500ms);
    std::lock_guard lk(ev.mu);
    EXPECT_FALSE(ev.closed.has_value());
  }
}
