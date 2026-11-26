// 카메라 시계가 틀려도 녹화는 서버 시계 기준(PRD R2.4 · 1단계 후속 완료 기준 3 「시계가 틀린 시험 카메라(±1일 · NTP=0)의 녹화가
// 서버 시계 기준 날짜 · DEK 로 저장」). 가짜 RTSP 카메라가 H.264 를 실시간 속도로 보내며 1초마다 RTCP SR 의 NTP 를 서버 시각 +
// 오프셋(±1일 · +23시간)이나 0 으로 싣는다. 실제 수집(CameraSessionManager → RtspClient)과 Recorder 로 녹화한 뒤
// 파일 · 세그먼트 시각이 서버 시계로 잰 녹화 구간 안이고, 파일 경로의 날짜 · DEK 의 날짜가 서버 기준 오늘인지 본다.
#include <gtest/gtest.h>

#include <atomic>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <asio.hpp>

#include "../record/record_env.h"
#include "ingest/camera_session_manager.h"
#include "nvrcore/time.h"
#include "record/recorder.h"
#include "rtsp/rtsp_message.h"

using namespace rectest;
using namespace std::chrono_literals;
using asio::ip::tcp;
using nvr::server::ingest::CameraSessionManager;
using nvr::server::ingest::IngestOptions;
using nvr::server::record::Recorder;
using nvr::server::record::RecorderOptions;
using nvr::server::rtsp::RtspMessage;
using nvr::server::rtsp::StreamParser;

namespace {

constexpr int64_t kNoNtp = INT64_MIN;  // SR 의 NTP 를 0 으로
constexpr int64_t kDayUs = 86'400'000'000;
// 세그먼트 · 파일 끝(end_us)은 마지막 프레임 시각 + 프레임 길이라 멈춘 뒤 잰 서버 시각보다 한 프레임 안쪽만큼 늦을 수 있다
// (실측 8~17 ms) — 카메라 시계 오차(±1일)와 견주면 1초 여유로도 판정은 그대로다.
constexpr int64_t kEndSlackUs = 1'000'000;

void put32(std::string& s, uint32_t v) {
  for (int sh = 24; sh >= 0; sh -= 8) s.push_back(static_cast<char>(v >> sh));
}

std::string interleaved(uint8_t ch, const std::string& pkt) {
  return std::string{'$', static_cast<char>(ch), static_cast<char>(pkt.size() >> 8), static_cast<char>(pkt.size() & 0xFF)} +
         pkt;
}

std::string rtp(uint16_t seq, uint32_t ts, bool marker, const std::vector<uint8_t>& nal) {
  std::string p = {static_cast<char>(0x80), static_cast<char>((marker ? 0x80 : 0) | 96), static_cast<char>(seq >> 8),
                   static_cast<char>(seq & 0xFF)};
  put32(p, ts);
  put32(p, 0x11223344);
  p.append(nal.begin(), nal.end());
  return interleaved(0, p);
}

// RTCP SR(V=2 · PT=200 · length=6): NTP 는 unix_us 를 NTP 64비트로(1900 기준), kNoNtp 면 0
std::string senderReport(int64_t unix_us, uint32_t rtp_ts) {
  std::string p = {static_cast<char>(0x80), static_cast<char>(200), 0, 6};
  put32(p, 0x11223344);
  uint64_t ntp = 0;
  if (unix_us != kNoNtp) {
    const uint64_t sec = static_cast<uint64_t>(unix_us / 1'000'000) + 2'208'988'800ULL;
    const uint64_t frac = (static_cast<uint64_t>(unix_us % 1'000'000) << 32) / 1'000'000;
    ntp = (sec << 32) | frac;
  }
  put32(p, static_cast<uint32_t>(ntp >> 32));
  put32(p, static_cast<uint32_t>(ntp));
  put32(p, rtp_ts);
  put32(p, 0);
  put32(p, 0);
  return interleaved(1, p);
}

// 평문 RTSP 가짜 카메라 — PLAY 뒤 30 fps(1초 GOP)로 보내고 1초마다 SR 을 싣는다. 시각 오프셋은 SR 에만 쓴다(RTP 는 상대 값).
class SkewedCamera {
 public:
  explicit SkewedCamera(int64_t ntp_offset_us) : offset_(ntp_offset_us) {
    acc_.open(tcp::v4());
    acc_.bind({asio::ip::make_address_v4("127.0.0.1"), 0});
    acc_.listen();
    th_ = std::thread([this] { acceptLoop(); });
  }
  ~SkewedCamera() {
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

 private:
  void acceptLoop() {
    while (!stopping_) {
      std::error_code ec;
      auto s = std::make_shared<tcp::socket>(io_);
      acc_.accept(*s, ec);
      if (ec || stopping_) return;
      conns_.emplace_back([this, s] { session(s); });
    }
  }

  void send(tcp::socket& s, std::mutex& mu, const std::string& out, std::error_code& ec) {
    std::lock_guard lk(mu);
    asio::write(s, asio::buffer(out), ec);
  }

  void session(std::shared_ptr<tcp::socket> s) {
    std::mutex wmu;
    std::atomic<bool> done{false};
    std::thread streamer;
    StreamParser parser;
    for (;;) {
      auto buf = parser.prepare(4096);
      std::error_code ec;
      const size_t n = s->read_some(asio::buffer(buf.data(), buf.size()), ec);
      if (ec || stopping_) break;
      parser.commit(n);
      bool play = false;
      for (auto item = parser.next(); item != StreamParser::Item::NeedMore; item = parser.next()) {
        if (item == StreamParser::Item::Error) break;
        if (item != StreamParser::Item::Message) continue;
        const RtspMessage& m = parser.message();
        std::string h = "RTSP/1.0 200 OK\r\nCSeq: " + std::to_string(m.cseq()) + "\r\n", body;
        if (m.method == "OPTIONS") h += "Public: OPTIONS, DESCRIBE, SETUP, PLAY, GET_PARAMETER, TEARDOWN\r\n";
        if (m.method == "DESCRIBE") {
          body = "v=0\r\no=- 0 0 IN IP4 127.0.0.1\r\ns=x\r\nt=0 0\r\nm=video 0 RTP/AVP 96\r\na=control:trackID=0\r\n"
                 "a=rtpmap:96 H264/90000\r\na=fmtp:96 packetization-mode=1\r\n";
          h += "Content-Type: application/sdp\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
        }
        if (m.method == "SETUP") h += "Session: abc;timeout=60\r\nTransport: RTP/AVP/TCP;unicast;interleaved=0-1\r\n";
        else if (m.method != "OPTIONS" && m.method != "DESCRIBE") h += "Session: abc\r\n";
        send(*s, wmu, h + "\r\n" + body, ec);
        play = play || m.method == "PLAY";
      }
      if (play && !streamer.joinable()) streamer = std::thread([&] { stream(*s, wmu, done); });
    }
    done = true;
    if (streamer.joinable()) streamer.join();
  }

  void stream(tcp::socket& s, std::mutex& wmu, std::atomic<bool>& done) {
    // 파라미터셋은 record_env 의 실제 1280x720 SPS · PPS(인밴드로)
    const auto ps = h264ParamSets();
    std::vector<std::vector<uint8_t>> sps_pps;
    for (size_t i = 4, j; i < ps.size(); i = j + 4) {
      for (j = i; j + 4 <= ps.size() && !(ps[j] == 0 && ps[j + 1] == 0 && ps[j + 2] == 0 && ps[j + 3] == 1); ++j) {}
      if (j + 4 > ps.size()) j = ps.size();
      sps_pps.emplace_back(ps.begin() + i, ps.begin() + j);
    }
    const auto start = std::chrono::steady_clock::now();
    uint16_t seq = 0;
    for (uint32_t i = 0; !done && !stopping_; ++i) {
      std::this_thread::sleep_until(start + i * 33'333us);
      const uint32_t ts = i * 3000;
      std::string out;
      if (i % 30 == 0) {
        out += senderReport(offset_ == kNoNtp ? kNoNtp : nvr::nowUs() + offset_, ts);
        for (const auto& nal : sps_pps) out += rtp(seq++, ts, false, nal);
        out += rtp(seq++, ts, true, {0x65, 0x88, 0x84, 0x00, static_cast<uint8_t>(i)});
      } else {
        out += rtp(seq++, ts, true, {0x41, 0x9A, 0x02, static_cast<uint8_t>(i)});
      }
      std::error_code ec;
      send(s, wmu, out, ec);
      if (ec) return;
    }
  }

  int64_t offset_;
  asio::io_context io_;
  tcp::acceptor acc_{io_};
  std::atomic<bool> stopping_{false};
  std::thread th_;
  std::vector<std::thread> conns_;
};

}  // namespace

class CameraClock : public ::testing::TestWithParam<int64_t> {};

TEST_P(CameraClock, RecordingUsesServerClockForDayAndDek) {
  const int64_t offset = GetParam();
  SkewedCamera camera(offset);
  Env env;
  const auto cam = env.addCamera(camera.url(), camera.url());

  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), IngestOptions{nullptr, 1, {}});
  mgr.addSink(&rec);
  rec.start();
  const int64_t t_begin = nvr::nowUs();
  mgr.setRecordingAllowed(true);
  mgr.start();
  // 세그먼트(4초)가 둘 넘게 닫힐 만큼 — SR 을 여러 번 받는다
  ASSERT_TRUE(waitUntil([&] { return env.index->segments(cam, 0, 0, INT64_MAX).size() >= 2; }, 30s))
      << mgr.diagnostics(cam).dump(1);
  const nlohmann::json stats = mgr.diagnostics(cam)["channels"]["record"]["stats"];
  mgr.stop();
  rec.stop();
  const int64_t t_end = nvr::nowUs();

  // 받아들인 SR(+23시간)만 카메라 시계 진단에 쓰이고, 24시간 넘게 틀린 SR · NTP 0 은 버린다(R2.4)
  if (offset == 23LL * 3600 * 1'000'000) {
    ASSERT_TRUE(stats.contains("clock_skew_ms")) << stats.dump();
    EXPECT_NEAR(stats["clock_skew_ms"].get<double>(), offset / 1000.0, 5000.0);
  } else {
    EXPECT_FALSE(stats.contains("clock_skew_ms")) << stats.dump();
  }

  const auto segs = env.index->segments(cam, 0, 0, INT64_MAX);
  ASSERT_GE(segs.size(), 2u);
  for (const auto& s : segs) {  // 세그먼트 시각은 서버 시계로 잰 녹화 구간 안
    EXPECT_GE(s.start_us, t_begin);
    EXPECT_LE(s.end_us, t_end + kEndSlackUs);
  }
  const auto files = env.index->files();
  ASSERT_GE(files.size(), 1u);
  for (const auto& f : files) {
    SCOPED_TRACE("file " + std::to_string(f.id));
    EXPECT_GE(f.start_us, t_begin);
    EXPECT_LE(f.end_us, t_end + kEndSlackUs);
    // 날짜 경계를 넘는 실행이면 서버 기준 두 날 가운데 하나 — 카메라 날짜(±1일)는 아니다
    const std::string day = nvr::dayOf(f.start_us);
    EXPECT_TRUE(day == nvr::dayOf(t_begin) || day == nvr::dayOf(t_end)) << day;
    if (offset != kNoNtp && std::llabs(offset) > kDayUs)
      EXPECT_NE(day, nvr::dayOf(t_begin + offset)) << "카메라 시계 날짜로 저장됨";
    EXPECT_EQ(f.day, day);
    EXPECT_EQ(fromUtf8(f.path), store::recFilePath(env.vol, cam, day, f.id));
    const auto key = env.keys->byId(f.key_id);
    ASSERT_TRUE(key);
    EXPECT_EQ(key->camera_id, cam);
    EXPECT_EQ(key->day, day);
    verifyFile(env, f);
  }
}

INSTANTIATE_TEST_SUITE_P(Skews, CameraClock,
                         ::testing::Values(kDayUs + 60'000'000, -(kDayUs + 60'000'000), 23LL * 3600 * 1'000'000, kNoNtp),
                         [](const auto& info) {
                           return info.param == kNoNtp ? std::string("NtpZero")
                                  : info.param > kDayUs ? std::string("PlusOneDay")
                                  : info.param < 0      ? std::string("MinusOneDay")
                                                        : std::string("PlusTwentyThreeHours");
                         });
