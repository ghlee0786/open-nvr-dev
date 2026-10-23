// 각본대로 답하는 가짜 RTSP 서버로 시험 카메라에서 만들기 어려운 경로를 본다:
// keepalive(GET_PARAMETER 미지원 → OPTIONS), RTP 무수신 timeout, 선제 Digest 의 nonce 만료 재시도.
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

#include <asio.hpp>

#include "rtsp/rtsp_client.h"
#include "rtsp/rtsp_message.h"

using namespace nvr::server::rtsp;
using namespace std::chrono_literals;
using asio::ip::tcp;

namespace {

struct Reply {
  std::string text;
  bool close = false;  // 보낸 뒤 연결을 닫는다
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
        std::string auth = m.header("Authorization");
        if (size_t p = auth.find("nonce=\""); p != std::string::npos)
          line += " nonce=" + auth.substr(p + 7, auth.find('"', p + 7) - p - 7);
        if (!m.header("Session").empty()) line += " session=" + m.header("Session");
        {
          std::lock_guard lk(mu_);
          log_.push_back(line);
        }
        Reply r = respond_(m, c->index);
        std::error_code wec;
        asio::write(c->sock, asio::buffer(r.text), wec);
        if (r.close) {
          c->sock.close(wec);
          return;
        }
      }
      read(c);
    });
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
};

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
