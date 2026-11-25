// 각본대로 답하는 가짜 RTSP 서버로 시험 카메라에서 만들기 어려운 경로를 본다:
// keepalive(GET_PARAMETER 미지원 → OPTIONS), RTP 무수신 timeout, 선제 Digest 의 nonce 만료 재시도,
// SETUP 파이프라이닝(R3.4-2), fast_start 런타임 검사(R3.4-1).
#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "nvrcore/time.h"

#include <asio.hpp>

#include "nvrcore/encoding.h"
#include "rtsp/rtsp_client.h"
#include "rtsp/rtsp_message.h"

using namespace nvr::server::rtsp;
using namespace std::chrono_literals;
using asio::ip::tcp;

namespace {

struct Reply {
  std::string text;
  bool close = false;  // 보낸 뒤 연결을 닫는다
  int delay_ms = 0;    // 늦게 답한다. 그동안 온 요청은 로그에 " early" 를 달고, 그 응답은 이 응답 뒤로 미룬다(CSeq 순서).
  std::string after;   // 응답 뒤에 이어 보낼 바이트(인터리브 RTP 등)
};

std::string response(const RtspMessage& req, const std::string& status, const std::string& headers = {},
                     const std::string& body = {}) {
  std::string r = "RTSP/1.0 " + status + "\r\nCSeq: " + std::to_string(req.cseq()) + "\r\n" + headers;
  if (!body.empty()) r += "Content-Type: application/sdp\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
  return r + "\r\n" + body;
}

const std::string kSdp =
    "v=0\r\no=- 0 0 IN IP4 127.0.0.1\r\ns=x\r\nt=0 0\r\nm=video 0 RTP/AVP 96\r\na=control:trackID=0\r\n"
    "a=rtpmap:96 H264/90000\r\na=fmtp:96 packetization-mode=1; sprop-parameter-sets=Z0LAH4xoBQBbsBAeEQjU,aM48gA==\r\n";
// 비디오 + 오디오(G.711 µ-law)
const std::string kSdpAv = kSdp + "m=audio 0 RTP/AVP 0\r\na=control:trackID=1\r\na=rtpmap:0 PCMU/8000\r\n";

std::vector<uint8_t> unb64(const char* s) { return *nvr::base64Decode(s); }

// '$' 채널 길이 + RTP(PT · 마커 · seq · ts) + 페이로드
std::string interleaved(uint8_t ch, uint8_t pt, bool marker, uint16_t seq, uint32_t ts, const std::vector<uint8_t>& pl) {
  std::string rtp = {static_cast<char>(0x80),      static_cast<char>((marker ? 0x80 : 0) | pt),
                     static_cast<char>(seq >> 8),  static_cast<char>(seq & 0xFF),
                     static_cast<char>(ts >> 24),  static_cast<char>(ts >> 16),
                     static_cast<char>(ts >> 8),   static_cast<char>(ts),
                     0, 0, 0, 1};
  rtp.append(pl.begin(), pl.end());
  std::string head = {'$', static_cast<char>(ch), static_cast<char>(rtp.size() >> 8), static_cast<char>(rtp.size() & 0xFF)};
  return head + rtp;
}

// H.264 1초 GOP 하나 + 다음 키프레임(30fps, 대역 내 SPS · PPS). 끝에 오디오(채널 2) 패킷 하나.
std::string h264Gop() {
  std::string out;
  uint16_t seq = 0;
  for (uint32_t i = 0; i <= 30; ++i) {
    const uint32_t ts = i * 3000;
    if (i % 30 == 0) {
      out += interleaved(0, 96, false, seq++, ts, unb64("Z0LAH4xoBQBbsBAeEQjU"));
      out += interleaved(0, 96, false, seq++, ts, unb64("aM48gA=="));
      out += interleaved(0, 96, true, seq++, ts, {0x65, 0x88, 0x84, 0x00, 0x10});
    } else {
      out += interleaved(0, 96, true, seq++, ts, {0x41, 0x9A, 0x02, 0x04});
    }
  }
  return out + interleaved(2, 0, true, 0, 160, std::vector<uint8_t>(160, 0xFF));
}

// 자기 io 스레드에서 도는 가짜 서버. 받은 요청을 "<연결 번호> <메서드> [nonce=…] [session=…]" 로 남긴다.
class FakeServer {
 public:
  using Responder = std::function<Reply(const RtspMessage&, int conn)>;
  explicit FakeServer(Responder r) : respond_(std::move(r)) {
    acc_.open(tcp::v4());
    acc_.bind({asio::ip::make_address_v4("127.0.0.1"), 0});
    acc_.listen();
    accept();
    th_ = std::thread([this] { io_.run(); });
  }
  ~FakeServer() {
    io_.stop();
    th_.join();
  }
  std::string url() const { return "rtsp://127.0.0.1:" + std::to_string(acc_.local_endpoint().port()) + "/s"; }
  std::vector<std::string> log() {
    std::lock_guard lk(mu_);
    return log_;
  }

 private:
  struct Conn {
    explicit Conn(tcp::socket s, int i) : sock(std::move(s)), index(i) {}
    tcp::socket sock;
    int index;
    StreamParser parser;
    bool delaying = false;
    std::vector<Reply> queued;
  };

  void accept() {
    acc_.async_accept([this](std::error_code ec, tcp::socket s) {
      if (ec) return;
      auto c = std::make_shared<Conn>(std::move(s), conns_++);
      read(c);
      accept();
    });
  }

  void read(std::shared_ptr<Conn> c) {
    auto buf = c->parser.prepare(4096);
    c->sock.async_read_some(asio::buffer(buf.data(), buf.size()), [this, c](std::error_code ec, size_t n) {
      if (ec) return;
      c->parser.commit(n);
      for (;;) {
        auto item = c->parser.next();
        if (item == StreamParser::Item::NeedMore || item == StreamParser::Item::Error) break;
        if (item != StreamParser::Item::Message) continue;
        const RtspMessage& m = c->parser.message();
        std::string line = std::to_string(c->index) + " " + m.method;
        if (m.uri.find("trackID=1") != std::string::npos) line += " audio";
        std::string auth = m.header("Authorization");
        if (size_t p = auth.find("nonce=\""); p != std::string::npos)
          line += " nonce=" + auth.substr(p + 7, auth.find('"', p + 7) - p - 7);
        if (!m.header("Session").empty()) line += " session=" + m.header("Session");
        if (c->delaying) line += " early";
        {
          std::lock_guard lk(mu_);
          log_.push_back(line);
        }
        Reply r = respond_(m, c->index);
        if (r.close) {
          std::error_code wec;
          asio::write(c->sock, asio::buffer(r.text), wec);
          c->sock.close(wec);
          return;
        }
        send(c, std::move(r));
      }
      read(c);
    });
  }

  void send(const std::shared_ptr<Conn>& c, Reply r) {
    if (c->delaying) {
      c->queued.push_back(std::move(r));
      return;
    }
    if (r.delay_ms > 0) {
      c->delaying = true;
      auto t = std::make_shared<asio::steady_timer>(io_, std::chrono::milliseconds(r.delay_ms));
      r.delay_ms = 0;
      t->async_wait([this, c, t, r = std::move(r)](std::error_code) mutable {
        c->delaying = false;
        send(c, std::move(r));
        auto q = std::move(c->queued);
        c->queued.clear();
        for (auto& x : q) send(c, std::move(x));
      });
      return;
    }
    std::error_code wec;
    asio::write(c->sock, asio::buffer(r.text + r.after), wec);
  }

  Responder respond_;
  asio::io_context io_;
  tcp::acceptor acc_{io_};
  std::thread th_;
  int conns_ = 0;
  std::mutex mu_;
  std::vector<std::string> log_;
};

// 인증 없이 끝까지 성공하는 기본 각본. RTP 는 보내지 않는다.
Reply basicScript(const RtspMessage& m, const std::string& session_timeout) {
  if (m.method == "OPTIONS")
    return {response(m, "200 OK", "Public: OPTIONS, DESCRIBE, SETUP, PLAY, GET_PARAMETER, TEARDOWN\r\n")};
  if (m.method == "DESCRIBE") return {response(m, "200 OK", {}, kSdp)};
  if (m.method == "SETUP")
    return {response(m, "200 OK",
                     "Session: abc;timeout=" + session_timeout + "\r\nTransport: RTP/AVP/TCP;unicast;interleaved=0-1\r\n")};
  return {response(m, "200 OK", "Session: abc\r\n")};
}

struct Client {
  asio::io_context io;
  asio::executor_work_guard<asio::io_context::executor_type> work = asio::make_work_guard(io);
  std::mutex mu;
  std::condition_variable cv;
  std::vector<StageEvent> stages;
  std::optional<std::pair<std::string, std::string>> closed;
  int video_frames = 0, audio_frames = 0;
  std::unique_ptr<RtspClient> client;
  std::thread th;

  explicit Client(RtspOptions o) {
    client = std::make_unique<RtspClient>(io, std::move(o));
    client->on_stage = [this](const StageEvent& e) {
      std::lock_guard lk(mu);
      stages.push_back(e);
      cv.notify_all();
    };
    client->on_closed = [this](const std::string& cls, const std::string& d) {
      std::lock_guard lk(mu);
      closed.emplace(cls, d);
      cv.notify_all();
    };
    client->on_frame = [this](nvr::Frame&& f) {
      std::lock_guard lk(mu);
      ++(f.track == nvr::Track::Audio ? audio_frames : video_frames);
      cv.notify_all();
    };
    client->start();
    th = std::thread([this] { io.run(); });
  }
  ~Client() {
    client.reset();
    work.reset();
    io.stop();
    th.join();
  }
  bool waitStage(Stage s, std::chrono::milliseconds t) {
    std::unique_lock lk(mu);
    return cv.wait_for(lk, t, [&] {
      for (const auto& e : stages)
        if (e.stage == s) return true;
      return closed.has_value();
    }) && !closed;
  }
  int count(Stage s) {
    std::lock_guard lk(mu);
    int n = 0;
    for (const auto& e : stages) n += e.stage == s;
    return n;
  }
  bool waitFrames(int video, int audio, std::chrono::milliseconds t) {
    std::unique_lock lk(mu);
    return cv.wait_for(lk, t, [&] { return closed || (video_frames >= video && audio_frames >= audio); }) && !closed;
  }
  bool waitClosed(std::chrono::milliseconds t) {
    std::unique_lock lk(mu);
    return cv.wait_for(lk, t, [&] { return closed.has_value(); });
  }
  std::vector<StageEvent> snapshot() {
    std::lock_guard lk(mu);
    return stages;
  }
};

// 오디오가 있는 카메라. SETUP 응답은 setup_delay_ms 만큼 늦게, PLAY 에는 play(conn) 상태로 답하고 200 이면 GOP 를 잇는다.
Reply avScript(const RtspMessage& m, int conn, int setup_delay_ms, const std::function<std::string(int)>& play) {
  if (m.method == "OPTIONS") return {response(m, "200 OK", "Public: OPTIONS, DESCRIBE, SETUP, PLAY, TEARDOWN\r\n")};
  if (m.method == "DESCRIBE") return {response(m, "200 OK", {}, kSdpAv)};
  if (m.method == "SETUP") {
    const bool audio = m.uri.find("trackID=1") != std::string::npos;
    Reply r{response(m, "200 OK",
                     std::string("Session: abc;timeout=60\r\nTransport: RTP/AVP/TCP;unicast;interleaved=") +
                         (audio ? "2-3" : "0-1") + "\r\n")};
    r.delay_ms = setup_delay_ms;
    return r;
  }
  if (m.method == "PLAY") {
    const std::string status = play(conn);
    Reply r{response(m, status, "Session: abc\r\n")};
    if (status.starts_with("200")) r.after = h264Gop();
    return r;
  }
  return {response(m, "200 OK", "Session: abc\r\n")};
}

const StageEvent* findDetail(const std::vector<StageEvent>& st, Stage s, const std::string& part) {
  for (const auto& e : st)
    if (e.stage == s && e.detail.find(part) != std::string::npos) return &e;
  return nullptr;
}

nlohmann::json h264Cache(const std::string& url, int gop_ms) {
  return {{"auth", nullptr},
          {"sdp", kSdp},
          {"controls", {{"base", url}, {"aggregate", url}, {"video", url + "/trackID=0"}}},
          {"session_timeout", 60},
          {"transport", "tcp"},
          {"setup_pipelining", true},
          {"inband_ps", true},
          {"codec", "h264"},
          {"gop_ms", gop_ms}};
}

}  // namespace

TEST(RtspClientFake, KeepaliveFallsBackToOptionsWhenGetParameterUnsupported) {
  FakeServer server([](const RtspMessage& m, int) -> Reply {
    if (m.method == "GET_PARAMETER") return {response(m, "501 Not Implemented")};
    return basicScript(m, "2");  // timeout 2초 → 1초마다 keepalive
  });
  RtspOptions o;
  o.url = server.url();
  o.rtp_timeout_ms = 20000;
  Client c(o);
  ASSERT_TRUE(c.waitStage(Stage::Play, 10s));
  auto deadline = std::chrono::steady_clock::now() + 10s;
  std::vector<std::string> after_play;
  while (std::chrono::steady_clock::now() < deadline) {
    after_play.clear();
    bool seen_play = false;
    for (const auto& l : server.log()) {
      if (seen_play) after_play.push_back(l);
      seen_play = seen_play || l.find(" PLAY") != std::string::npos;
    }
    if (after_play.size() >= 3) break;
    std::this_thread::sleep_for(50ms);
  }
  ASSERT_GE(after_play.size(), 3u);
  EXPECT_EQ(after_play[0], "0 GET_PARAMETER session=abc");
  EXPECT_EQ(after_play[1], "0 OPTIONS session=abc");  // 501 을 받자마자
  EXPECT_EQ(after_play[2], "0 OPTIONS session=abc");  // 그 뒤로는 OPTIONS 만
}

TEST(RtspClientFake, NoRtpClosesWithTimeout) {
  FakeServer server([](const RtspMessage& m, int) { return basicScript(m, "60"); });
  RtspOptions o;
  o.url = server.url();
  o.rtp_timeout_ms = 800;
  Client c(o);
  std::unique_lock lk(c.mu);
  ASSERT_TRUE(c.cv.wait_for(lk, 10s, [&] { return c.closed.has_value(); }));
  EXPECT_EQ(c.closed->first, "timeout");
  EXPECT_EQ(c.stages.back().stage, Stage::Failed);
  EXPECT_EQ(c.stages.back().failure_class, "timeout");
}

TEST(RtspClientFake, DescribeNotFound) {
  FakeServer server([](const RtspMessage& m, int) -> Reply {
    if (m.method == "DESCRIBE") return {response(m, "404 Not Found")};
    return basicScript(m, "60");
  });
  RtspOptions o;
  o.url = server.url();
  Client c(o);
  std::unique_lock lk(c.mu);
  ASSERT_TRUE(c.cv.wait_for(lk, 10s, [&] { return c.closed.has_value(); }));
  EXPECT_EQ(c.closed->first, "not_found");
  ASSERT_GE(c.stages.size(), 2u);
  EXPECT_EQ(c.stages[c.stages.size() - 2].stage, Stage::Describe);
  EXPECT_FALSE(c.stages[c.stages.size() - 2].ok);
}

// 인증된 요청에 401 stale=true(nonce 만료)가 오면 새 nonce 로 한 번 더 한다(자격 증명 오류로 보지 않는다).
TEST(RtspClientFake, StaleNonceRetriesOnce) {
  FakeServer server([](const RtspMessage& m, int) -> Reply {
    const std::string auth = m.header("Authorization");
    auto challenge = [&](const std::string& nonce, bool stale) {
      return Reply{response(m, "401 Unauthorized",
                            "WWW-Authenticate: Digest realm=\"fake\", nonce=\"" + nonce + "\"" +
                                (stale ? ", stale=true" : "") + "\r\n")};
    };
    if (m.method == "TEARDOWN") return {response(m, "200 OK")};
    if (auth.empty()) return challenge("a", false);
    if (auth.find("nonce=\"a\"") != std::string::npos) return challenge("b", true);
    return basicScript(m, "60");
  });
  RtspOptions o;
  o.url = server.url();
  o.username = "u";
  o.password = "p";
  o.rtp_timeout_ms = 20000;
  Client c(o);
  ASSERT_TRUE(c.waitStage(Stage::Play, 10s));
  EXPECT_EQ(server.log(), (std::vector<std::string>{"0 OPTIONS", "0 DESCRIBE nonce=a", "0 DESCRIBE nonce=b",
                                                    "0 SETUP nonce=b", "0 PLAY nonce=b session=abc"}));
}

// DB 에서 온 캐시의 모양이 틀려도(null 등) io 스레드가 죽지 않고 캐시 없이 연결한다.
TEST(RtspClientFake, MalformedCacheIsIgnored) {
  FakeServer server([](const RtspMessage& m, int) { return basicScript(m, "60"); });
  RtspOptions o;
  o.url = server.url();
  o.username = "u";
  o.password = "p";
  o.fast_start = true;
  o.rtp_timeout_ms = 20000;
  o.cache = {{"auth", {{"scheme", nullptr}}}, {"sdp", nullptr}, {"controls", {{"base", nullptr}}}};
  Client c(o);
  ASSERT_TRUE(c.waitStage(Stage::Play, 10s));
  EXPECT_EQ(server.log().front(), "0 OPTIONS");
}

// 캐시의 nonce 로 선제 Digest → 401 이면 새 challenge 로 한 번 더. close 면 서버가 401 뒤 연결을 닫고(mediamtx 처럼)
// nonce 도 연결마다 다르다 → 새 연결에서 challenge 부터 다시 받는다.
class RtspClientStaleNonce : public ::testing::TestWithParam<bool> {};

TEST_P(RtspClientStaleNonce, RetriesOnce) {
  const bool close = GetParam();
  FakeServer server([close](const RtspMessage& m, int conn) -> Reply {
    if (m.method == "TEARDOWN") return {response(m, "200 OK")};
    const std::string nonce = "n" + std::to_string(conn);
    const std::string auth = m.header("Authorization");
    if (auth.find("nonce=\"" + nonce + "\"") == std::string::npos) {
      Reply r{response(m, "401 Unauthorized", "WWW-Authenticate: Digest realm=\"fake\", nonce=\"" + nonce + "\"\r\n")};
      r.close = close && !auth.empty();
      return r;
    }
    return basicScript(m, "60");
  });
  RtspOptions o;
  o.url = server.url();
  o.username = "u";
  o.password = "p";
  o.rtp_timeout_ms = 20000;
  o.cache = {{"auth", {{"scheme", "digest"}, {"realm", "fake"}, {"nonce", "old"}, {"opaque", ""}, {"algorithm", "MD5"}}},
             {"sdp", kSdp}};
  Client c(o);
  ASSERT_TRUE(c.waitStage(Stage::Play, 10s));
  std::vector<std::string> expected;
  if (close)
    expected = {"0 DESCRIBE nonce=old", "0 DESCRIBE nonce=n0", "1 DESCRIBE", "1 DESCRIBE nonce=n1", "1 SETUP nonce=n1",
                "1 PLAY nonce=n1 session=abc"};
  else
    expected = {"0 DESCRIBE nonce=old", "0 DESCRIBE nonce=n0", "0 SETUP nonce=n0", "0 PLAY nonce=n0 session=abc"};
  auto log = server.log();
  // close 일 때 닫힌 연결에 보낸 두 번째 DESCRIBE 는 서버에 닿지 않을 수 있다.
  if (close && log.size() == expected.size() - 1) expected.erase(expected.begin() + 1);
  EXPECT_EQ(log, expected);
  EXPECT_EQ(c.count(Stage::TcpConnect), close ? 2 : 1);
  EXPECT_EQ(c.count(Stage::Options), 1);  // 캐시 → 건너뜀
}

INSTANTIATE_TEST_SUITE_P(Close, RtspClientStaleNonce, ::testing::Bool(),
                         [](const auto& info) { return info.param ? std::string("closes") : std::string("keeps"); });

// mediamtx 처럼 틀린 Authorization 에는 WWW-Authenticate 없는 401 을 주고 연결을 닫는 서버. 캐시 nonce 로 다시 연결해도
// "지원하는 인증 방식이 없다" 로 멈추지 않고 새 연결에서 challenge 부터 다시 받는다.
TEST(RtspClientFake, RejectedPreemptiveWithoutChallengeStartsOver) {
  FakeServer server([](const RtspMessage& m, int conn) -> Reply {
    if (m.method == "TEARDOWN") return {response(m, "200 OK")};
    const std::string nonce = "n" + std::to_string(conn);
    const std::string auth = m.header("Authorization");
    if (auth.empty())
      return {response(m, "401 Unauthorized", "WWW-Authenticate: Digest realm=\"fake\", nonce=\"" + nonce + "\"\r\n")};
    if (auth.find("nonce=\"" + nonce + "\"") == std::string::npos) return {response(m, "401 Unauthorized"), true};
    return basicScript(m, "60");
  });
  RtspOptions o;
  o.url = server.url();
  o.username = "u";
  o.password = "p";
  o.rtp_timeout_ms = 20000;
  o.cache = {{"auth", {{"scheme", "digest"}, {"realm", "fake"}, {"nonce", "old"}, {"opaque", ""}, {"algorithm", "MD5"}}},
             {"sdp", kSdp}};
  Client c(o);
  ASSERT_TRUE(c.waitStage(Stage::Play, 10s));
  auto log = server.log();
  ASSERT_FALSE(log.empty());
  EXPECT_EQ(log.front(), "0 DESCRIBE nonce=old");
  EXPECT_EQ(log.back(), "1 PLAY nonce=n1 session=abc");
}

// 오디오 SETUP 은 비디오 SETUP 응답(Session)을 받은 뒤에, 그 Session 을 달고 나간다. PLAY 는 오디오 SETUP 응답을 기다리지
// 않고 연달아 나간다(R3.4-2). SETUP 응답을 늦춰 그사이 온 요청을 " early" 로 본다.
TEST(RtspClientFake, AudioSetupWaitsForVideoSessionThenPipelinesPlay) {
  FakeServer server([](const RtspMessage& m, int conn) {
    return avScript(m, conn, 300, [](int) { return std::string("200 OK"); });
  });
  RtspOptions o;
  o.url = server.url();
  o.want_audio = true;
  o.rtp_timeout_ms = 20000;
  Client c(o);
  ASSERT_TRUE(c.waitFrames(1, 1, 10s));
  EXPECT_EQ(server.log(), (std::vector<std::string>{"0 OPTIONS", "0 DESCRIBE", "0 SETUP", "0 SETUP audio session=abc",
                                                    "0 PLAY session=abc early"}));
  auto st = c.snapshot();
  const StageEvent* audio = findDetail(st, Stage::Setup, "audio");
  ASSERT_TRUE(audio);
  EXPECT_TRUE(audio->ok);
  EXPECT_NE(audio->detail.find("pipelined"), std::string::npos) << audio->detail;
}

TEST(RtspClientFake, AudioSetupFailureStillPlaysVideo) {
  FakeServer server([](const RtspMessage& m, int conn) {
    if (m.method == "SETUP" && m.uri.find("trackID=1") != std::string::npos) return Reply{response(m, "404 Not Found")};
    return avScript(m, conn, 0, [](int) { return std::string("200 OK"); });
  });
  RtspOptions o;
  o.url = server.url();
  o.want_audio = true;
  o.rtp_timeout_ms = 20000;
  Client c(o);
  ASSERT_TRUE(c.waitFrames(31, 0, 10s));
  ASSERT_TRUE(c.waitStage(Stage::Streaming, 1s));
  auto st = c.snapshot();
  const StageEvent* audio = findDetail(st, Stage::Setup, "audio 404");
  ASSERT_TRUE(audio);
  EXPECT_FALSE(audio->ok);
  EXPECT_TRUE(audio->failure_class.empty());  // 경고일 뿐 실패가 아니다
  std::lock_guard lk(c.mu);
  EXPECT_EQ(c.audio_frames, 0);
}

// 연달아 보낸 PLAY 가 거절되면 새 연결에서 차례로(응답마다 기다림) 다시 하고, 캐시에 setup_pipelining=false 를 남긴다.
// 그 캐시로 붙는 다음 연결은 처음부터 차례로 보낸다.
TEST(RtspClientFake, PipelinedPlayFailureFallsBackToSequential) {
  FakeServer server([](const RtspMessage& m, int conn) {
    return avScript(m, conn, conn == 0 ? 0 : 200,
                    [](int cn) { return std::string(cn == 0 ? "455 Method Not Valid in This State" : "200 OK"); });
  });
  RtspOptions o;
  o.url = server.url();
  o.want_audio = true;
  o.rtp_timeout_ms = 20000;
  nlohmann::json cache;
  {
    Client c(o);
    ASSERT_TRUE(c.waitFrames(31, 1, 10s));
    EXPECT_EQ(server.log(), (std::vector<std::string>{"0 OPTIONS", "0 DESCRIBE", "0 SETUP", "0 SETUP audio session=abc",
                                                      "0 PLAY session=abc", "1 SETUP", "1 SETUP audio session=abc",
                                                      "1 PLAY session=abc"}));
    EXPECT_TRUE(findDetail(c.snapshot(), Stage::Play, "455"));
    cache = c.client->cache();
  }
  EXPECT_EQ(cache["setup_pipelining"], false);
  EXPECT_EQ(cache["inband_ps"], true);
  EXPECT_EQ(cache["gop_ms"], 1000);
  EXPECT_EQ(cache["codec"], "h264");
  EXPECT_EQ(cache["controls"]["audio"], server.url() + "/trackID=1");

  const size_t before = server.log().size();
  o.cache = cache;
  Client c2(o);
  ASSERT_TRUE(c2.waitFrames(1, 1, 10s));
  auto log = server.log();
  log.erase(log.begin(), log.begin() + static_cast<std::ptrdiff_t>(before));
  std::erase_if(log, [](const std::string& l) { return l.find("TEARDOWN") != std::string::npos; });
  EXPECT_EQ(log, (std::vector<std::string>{"2 DESCRIBE", "2 SETUP", "2 SETUP audio session=abc", "2 PLAY session=abc"}));
}

TEST(RtspClientFake, ChannelWithoutAudioSetsUpOnce) {
  for (const bool want_audio : {true, false}) {
    // 오디오를 원하면 비디오만 있는 카메라, 원하지 않으면 오디오도 있는 카메라
    FakeServer server([want_audio](const RtspMessage& m, int conn) {
      if (want_audio) return basicScript(m, "60");
      return avScript(m, conn, 0, [](int) { return std::string("200 OK"); });
    });
    RtspOptions o;
    o.url = server.url();
    o.want_audio = want_audio;
    o.rtp_timeout_ms = 20000;
    Client c(o);
    ASSERT_TRUE(c.waitStage(Stage::Play, 10s));
    int setups = 0;
    for (const auto& l : server.log()) setups += l.find(" SETUP") != std::string::npos;
    EXPECT_EQ(setups, 1) << "want_audio=" << want_audio;
  }
}

// 캐시는 H.264 인데 카메라가 H.265 로 바뀌었다 → 첫 RTP 의 NAL 헤더로 곧바로 stale_cache(R3.4-1).
TEST(RtspClientFake, FastStartWithStaleCodecFailsAsStaleCache) {
  FakeServer server([](const RtspMessage& m, int) -> Reply {
    Reply r = basicScript(m, "60");
    if (m.method == "PLAY") r.after = interleaved(0, 96, false, 0, 0, {0x40, 0x01, 0x0C, 0x01, 0xFF, 0xFF});  // H.265 VPS
    return r;
  });
  RtspOptions o;
  o.url = server.url();
  o.fast_start = true;
  o.cache = h264Cache(server.url(), 1000);
  o.rtp_timeout_ms = 20000;
  Client c(o);
  ASSERT_TRUE(c.waitClosed(10s));
  EXPECT_EQ(c.closed->first, "stale_cache") << c.closed->second;
  EXPECT_TRUE(findDetail(c.snapshot(), Stage::FirstRtp, "NAL"));
  EXPECT_EQ(server.log(), (std::vector<std::string>{"0 SETUP", "0 PLAY session=abc"}));  // DESCRIBE 없이
}

// 첫 키프레임이 max(2초, 2 × 캐시 GOP) 안에 오지 않으면 stale_cache.
TEST(RtspClientFake, FastStartWithoutKeyframeHitsDeadline) {
  FakeServer server([](const RtspMessage& m, int) -> Reply {
    Reply r = basicScript(m, "60");
    if (m.method == "PLAY") r.after = interleaved(0, 96, true, 0, 0, {0x41, 0x9A, 0x02, 0x04});  // P 슬라이스만
    return r;
  });
  RtspOptions o;
  o.url = server.url();
  o.fast_start = true;
  o.cache = h264Cache(server.url(), 1500);
  o.rtp_timeout_ms = 20000;
  Client c(o);
  ASSERT_TRUE(c.waitStage(Stage::Play, 10s));
  const auto play_at = std::chrono::steady_clock::now();
  ASSERT_TRUE(c.waitClosed(20s));
  EXPECT_GE(std::chrono::steady_clock::now() - play_at, 2900ms);
  EXPECT_EQ(c.closed->first, "stale_cache");
  EXPECT_NE(c.closed->second.find("3000 ms"), std::string::npos) << c.closed->second;
}

// R15 카메라 자격 증명 보호: Basic 과 Digest 를 함께 제시하면 Basic 을 허용해도 Digest 로 붙는다.
// Basic 만 제시하는 카메라는 allow_basic_auth 가 꺼져 있으면(기본) Authorization 을 하나도 보내지 않고 basic_only 로 끝난다.
TEST(RtspClientFake, DigestPreferredAndBasicOnlyNeedsAllowBasic) {
  auto script = [](bool offer_digest, std::shared_ptr<std::vector<std::string>> auths) {
    return [offer_digest, auths](const RtspMessage& m, int) -> Reply {
      if (m.method == "TEARDOWN") return {response(m, "200 OK")};
      const std::string auth = m.header("Authorization");
      if (!auth.empty()) auths->push_back(auth);
      if (auth.empty() && m.method != "OPTIONS")
        return {response(m, "401 Unauthorized",
                         "WWW-Authenticate: Basic realm=\"fake\"\r\n" +
                             std::string(offer_digest ? "WWW-Authenticate: Digest realm=\"fake\", nonce=\"n\"\r\n" : ""))};
      return basicScript(m, "60");
    };
  };
  for (bool allow_basic : {false, true}) {
    auto auths = std::make_shared<std::vector<std::string>>();
    FakeServer server(script(true, auths));
    RtspOptions o;
    o.url = server.url();
    o.username = "u";
    o.password = "p";
    o.rtp_timeout_ms = 20000;
    o.auth_policy.basic = allow_basic;
    Client c(o);
    ASSERT_TRUE(c.waitStage(Stage::Play, 10s)) << allow_basic;
    ASSERT_FALSE(auths->empty());
    for (const auto& a : *auths) EXPECT_EQ(a.rfind("Digest ", 0), 0u) << a;
  }
  {
    auto auths = std::make_shared<std::vector<std::string>>();
    FakeServer server(script(false, auths));
    RtspOptions o;
    o.url = server.url();
    o.username = "u";
    o.password = "p";
    Client c(o);
    ASSERT_TRUE(c.waitClosed(10s));
    std::lock_guard lk(c.mu);
    EXPECT_EQ(c.closed->first, "basic_only") << c.closed->second;
    EXPECT_TRUE(auths->empty());  // 비밀번호(base64)가 나가지 않았다
  }
  {
    auto auths = std::make_shared<std::vector<std::string>>();
    FakeServer server(script(false, auths));
    RtspOptions o;
    o.url = server.url();
    o.username = "u";
    o.password = "p";
    o.rtp_timeout_ms = 20000;
    o.auth_policy.basic = true;  // 관리자가 allow_basic_auth 를 켰다
    Client c(o);
    ASSERT_TRUE(c.waitStage(Stage::Play, 10s));
    ASSERT_FALSE(auths->empty());
    EXPECT_EQ(auths->front(), "Basic " + nvr::base64Encode("u:p"));
  }
}

// 정확성 재리뷰 N1: 캐시 nonce 가 stale=true(만료)로 거절되면 다시 쓸 수 있는 서버라 auth.reuse 를 끄지 않는다.
// STREAMING 을 알린 뒤에 캐시를 저장한다 — 이번 연결이 쓴 캐시(controls 가 있다)를 기다려 읽는다.
nlohmann::json savedCache(RtspClient& client) {
  nlohmann::json c;
  const auto until = std::chrono::steady_clock::now() + 5s;
  while (!(c = client.cache()).contains("controls") && std::chrono::steady_clock::now() < until)
    std::this_thread::sleep_for(10ms);
  return c;
}

TEST(RtspClientFake, StalePreemptiveKeepsNonceReuse) {
  FakeServer server([](const RtspMessage& m, int conn) -> Reply {
    if (m.method == "TEARDOWN") return {response(m, "200 OK")};
    const std::string auth = m.header("Authorization");
    if (auth.find("nonce=\"n\"") == std::string::npos)
      return {response(m, "401 Unauthorized",
                       std::string("WWW-Authenticate: Digest realm=\"fake\", nonce=\"n\"") +
                           (auth.empty() ? "" : ", stale=true") + "\r\n")};
    return avScript(m, conn, 0, [](int) { return std::string("200 OK"); });
  });
  RtspOptions o;
  o.url = server.url();
  o.username = "u";
  o.password = "p";
  o.rtp_timeout_ms = 20000;
  o.cache = {{"auth", {{"scheme", "digest"}, {"realm", "fake"}, {"nonce", "old"}, {"opaque", ""}, {"algorithm", "MD5"}}},
             {"sdp", kSdp}};
  Client c(o);
  ASSERT_TRUE(c.waitStage(Stage::Streaming, 10s));
  EXPECT_EQ(server.log().front(), "0 DESCRIBE nonce=old");
  const auto cache = savedCache(*c.client);
  ASSERT_TRUE(cache.contains("controls")) << cache.dump();
  EXPECT_TRUE(cache["auth"].value("reuse", true)) << cache.dump();
}

// N1: auth.reuse=false 는 끈 지 오래면(하루) 선제 인증을 한 번 다시 시도한다 — 최근에 끈 것은 건너뛴다.
TEST(RtspClientFake, DisabledNonceReuseIsRetriedLater) {
  for (const bool old : {false, true}) {
    FakeServer server([](const RtspMessage& m, int conn) -> Reply {
      if (m.method == "TEARDOWN") return {response(m, "200 OK")};
      if (m.header("Authorization").find("nonce=\"old\"") == std::string::npos &&
          m.header("Authorization").find("nonce=\"n\"") == std::string::npos)
        return {response(m, "401 Unauthorized", "WWW-Authenticate: Digest realm=\"fake\", nonce=\"n\"\r\n")};
      return avScript(m, conn, 0, [](int) { return std::string("200 OK"); });
    });
    RtspOptions o;
    o.url = server.url();
    o.username = "u";
    o.password = "p";
    o.rtp_timeout_ms = 20000;
    const int64_t off = old ? nvr::nowUs() - 25LL * 3600 * 1'000'000 : nvr::nowUs();
    o.cache = {{"auth", {{"scheme", "digest"}, {"realm", "fake"}, {"nonce", "old"}, {"opaque", ""}, {"algorithm", "MD5"},
                         {"reuse", false}, {"reuse_off_us", off}}},
               {"sdp", kSdp}};
    Client c(o);
    ASSERT_TRUE(c.waitStage(Stage::Streaming, 10s)) << old;
    EXPECT_EQ(server.log().front(), old ? "0 DESCRIBE nonce=old" : "0 DESCRIBE") << old;
    // 다시 시도해 받아들여졌으면 reuse 가 돌아오고, 건너뛴 것은 끈 때를 그대로 둔다.
    const auto saved = savedCache(*c.client);
    ASSERT_TRUE(saved.contains("controls")) << saved.dump();
    const auto a = saved["auth"];
    if (old) {
      EXPECT_TRUE(a.value("reuse", true)) << a.dump();
    } else {
      EXPECT_FALSE(a.value("reuse", true)) << a.dump();
      EXPECT_EQ(a.value("reuse_off_us", int64_t{0}), off);
    }
  }
}

// 보안 재리뷰 ①(DNS 재바인딩): host 가 이름이면 풀린 주소마다 check_address 를 지나야 연결한다 — 거부면 요청을 하나도 보내지
// 않고 address_rejected 로 끝나고, 허용이면 그 풀이 결과로 붙는다.
TEST(RtspClientFake, NameHostResolvedAddressesAreChecked) {
  FakeServer server([](const RtspMessage& m, int) { return basicScript(m, "60"); });
  const std::string url = "rtsp://localhost" + server.url().substr(server.url().find(':', 7));
  {
    RtspOptions o;
    o.url = url;
    o.rtp_timeout_ms = 20000;
    o.check_address = [](const std::string& ip) -> std::optional<std::string> { return "대역 밖이다: " + ip; };
    Client c(o);
    ASSERT_TRUE(c.waitClosed(10s));
    std::lock_guard lk(c.mu);
    EXPECT_EQ(c.closed->first, "address_rejected") << c.closed->second;
    EXPECT_TRUE(server.log().empty());
  }
  {
    RtspOptions o;
    o.url = url;
    o.rtp_timeout_ms = 20000;
    int checked = 0;
    o.check_address = [&checked](const std::string&) -> std::optional<std::string> {
      ++checked;
      return std::nullopt;
    };
    Client c(o);
    ASSERT_TRUE(c.waitStage(Stage::Play, 10s));
    EXPECT_GE(checked, 1);
  }
  {  // IP 리터럴은 다시 풀지 않으므로 묻지 않는다(등록 때 대역 검사를 지났다)
    RtspOptions o;
    o.url = server.url();
    o.rtp_timeout_ms = 20000;
    o.check_address = [](const std::string&) -> std::optional<std::string> { return "부르지 않아야 한다"; };
    Client c(o);
    ASSERT_TRUE(c.waitStage(Stage::Play, 10s));
  }
}
