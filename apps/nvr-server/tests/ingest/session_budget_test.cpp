// N3 카메라 세션 예산(PRD R20.2 · R3.3) — 수집 쪽: 카메라가 세션을 거절하면(SETUP 453) 그때 열린 세션 수를
// rtsp_cache.observed_max_sessions 로 남기고, 라이브 단계 대신 녹화 채널을 팬아웃한다. 녹화 채널이 막히면 라이브
// 단계를 닫아 세션을 내준다. 설정 검사(checkSessionBudget)도 여기서 본다.
#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <mutex>
#include <thread>

#include <asio.hpp>

#include "../record/record_env.h"
#include "ingest/camera_session_manager.h"
#include "ingest/session_budget.h"
#include "live/ladder.h"
#include "nvrcore/encoding.h"
#include "rtsp/rtsp_message.h"

using namespace rectest;
using namespace std::chrono_literals;
using nlohmann::json;
using nvr::server::ingest::CameraSessionManager;
using nvr::server::ingest::IngestOptions;
using asio::ip::tcp;

namespace {

const std::string kSdp =
    "v=0\r\no=- 0 0 IN IP4 127.0.0.1\r\ns=x\r\nt=0 0\r\nm=video 0 RTP/AVP 96\r\na=control:trackID=0\r\n"
    "a=rtpmap:96 H264/90000\r\na=fmtp:96 packetization-mode=1; sprop-parameter-sets=Z0LAH4xoBQBbsBAeEQjU,aM48gA==\r\n";

std::string interleaved(bool marker, uint16_t seq, uint32_t ts, const std::vector<uint8_t>& pl) {
  std::string rtp = {static_cast<char>(0x80),     static_cast<char>((marker ? 0x80 : 0) | 96),
                     static_cast<char>(seq >> 8), static_cast<char>(seq & 0xFF),
                     static_cast<char>(ts >> 24), static_cast<char>(ts >> 16),
                     static_cast<char>(ts >> 8),  static_cast<char>(ts),
                     0, 0, 0, 1};
  rtp.append(pl.begin(), pl.end());
  std::string head = {'$', 0, static_cast<char>(rtp.size() >> 8), static_cast<char>(rtp.size() & 0xFF)};
  return head + rtp;
}

std::string response(const nvr::server::rtsp::RtspMessage& req, const std::string& status,
                     const std::string& headers = {}, const std::string& body = {}) {
  std::string r = "RTSP/1.0 " + status + "\r\nCSeq: " + std::to_string(req.cseq()) + "\r\n" + headers;
  if (!body.empty()) r += "Content-Type: application/sdp\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
  return r + "\r\n" + body;
}

// 세션을 max_sessions 개까지만 받는 가짜 카메라. 그 뒤의 SETUP 은 453 으로 거절한다. 세션은 TEARDOWN · 연결 끊김으로
// 돌려받는다. PLAY 한 연결에는 30fps H.264(1초 GOP)를 계속 보내고, 프레임 페이로드의 마지막 바이트에 경로 표지
// (/main 0xA0 · /sub 0xB0 · /mid 0xC0)를 넣어 어느 프로파일의 프레임인지 알 수 있게 한다.
class LimitedCamera {
 public:
  explicit LimitedCamera(int max_sessions) : max_(max_sessions) {
    acc_.open(tcp::v4());
    acc_.bind({asio::ip::make_address_v4("127.0.0.1"), 0});
    acc_.listen();
    accept();
    tick();
    th_ = std::thread([this] { io_.run(); });
  }
  ~LimitedCamera() {
    io_.stop();
    th_.join();
  }
  std::string url(const std::string& path) const {
    return "rtsp://127.0.0.1:" + std::to_string(acc_.local_endpoint().port()) + "/" + path;
  }
  int rejected() {
    std::lock_guard lk(mu_);
    return rejected_;
  }
  int sessions() {
    std::lock_guard lk(mu_);
    return sessions_;
  }

 private:
  struct Conn {
    Conn(tcp::socket s, int i) : sock(std::move(s)), index(i) {}
    tcp::socket sock;
    int index;
    nvr::server::rtsp::StreamParser parser;
    bool session = false, playing = false;
    uint8_t tag = 0;
    uint32_t frame = 0;
    uint16_t seq = 0;
  };

  static uint8_t tagOf(const std::string& uri) {
    if (uri.find("/main") != std::string::npos) return 0xA0;
    if (uri.find("/sub") != std::string::npos) return 0xB0;
    return 0xC0;
  }

  void release(Conn& c) {
    if (!c.session) return;
    c.session = c.playing = false;
    std::lock_guard lk(mu_);
    --sessions_;
  }

  void accept() {
    acc_.async_accept([this](std::error_code ec, tcp::socket s) {
      if (ec) return;
      auto c = std::make_shared<Conn>(std::move(s), conns_++);
      live_.push_back(c);
      read(c);
      accept();
    });
  }

  void read(std::shared_ptr<Conn> c) {
    auto buf = c->parser.prepare(4096);
    c->sock.async_read_some(asio::buffer(buf.data(), buf.size()), [this, c](std::error_code ec, size_t n) {
      if (ec) return close(*c);
      c->parser.commit(n);
      using Item = nvr::server::rtsp::StreamParser::Item;
      for (;;) {
        auto item = c->parser.next();
        if (item == Item::NeedMore || item == Item::Error) break;
        if (item != Item::Message) continue;
        const auto& m = c->parser.message();
        const std::string sid = "Session: s" + std::to_string(c->index);
        std::string out;
        if (m.method == "OPTIONS") {
          out = response(m, "200 OK", "Public: OPTIONS, DESCRIBE, SETUP, PLAY, GET_PARAMETER, TEARDOWN\r\n");
        } else if (m.method == "DESCRIBE") {
          out = response(m, "200 OK", {}, kSdp);
        } else if (m.method == "SETUP") {
          std::lock_guard lk(mu_);
          if (!c->session && sessions_ >= max_) {
            ++rejected_;
            out = response(m, "453 Not Enough Bandwidth");
          } else {
            if (!c->session) ++sessions_;
            c->session = true;
            c->tag = tagOf(m.uri);
            out = response(m, "200 OK", sid + ";timeout=60\r\nTransport: RTP/AVP/TCP;unicast;interleaved=0-1\r\n");
          }
        } else if (m.method == "PLAY") {
          c->playing = c->session;
          out = response(m, "200 OK", sid + "\r\n");
        } else if (m.method == "TEARDOWN") {
          release(*c);
          out = response(m, "200 OK", sid + "\r\n");
        } else {
          out = response(m, "200 OK", sid + "\r\n");
        }
        std::error_code wec;
        asio::write(c->sock, asio::buffer(out), wec);
      }
      read(c);
    });
  }

  void close(Conn& c) {
    release(c);
    std::error_code ec;
    c.sock.close(ec);
  }

  // 100 ms 마다 PLAY 중인 연결에 프레임 3개(30fps)
  void tick() {
    timer_.expires_after(100ms);
    timer_.async_wait([this](std::error_code ec) {
      if (ec) return;
      static const auto sps = *nvr::base64Decode("Z0LAH4xoBQBbsBAeEQjU"), pps = *nvr::base64Decode("aM48gA==");
      for (auto it = live_.begin(); it != live_.end();) {
        auto c = it->lock();
        if (!c || !c->sock.is_open()) {
          it = live_.erase(it);
          continue;
        }
        ++it;
        if (!c->playing) continue;
        std::string out;
        for (int k = 0; k < 3; ++k, ++c->frame) {
          const uint32_t ts = c->frame * 3000;
          if (c->frame % 30 == 0) {
            out += interleaved(false, c->seq++, ts, sps);
            out += interleaved(false, c->seq++, ts, pps);
            out += interleaved(true, c->seq++, ts, {0x65, 0x88, 0x84, 0x00, c->tag});
          } else {
            out += interleaved(true, c->seq++, ts, {0x41, 0x9A, 0x02, c->tag});
          }
        }
        std::error_code wec;
        asio::write(c->sock, asio::buffer(out), wec);
      }
      tick();
    });
  }

  const int max_;
  asio::io_context io_;
  tcp::acceptor acc_{io_};
  asio::steady_timer timer_{io_};
  std::thread th_;
  int conns_ = 0;
  std::vector<std::weak_ptr<Conn>> live_;
  std::mutex mu_;
  int sessions_ = 0, rejected_ = 0;
};

// stream 별 비디오 프레임 수와, 그 stream 으로 받은 마지막 프레임의 경로 표지
struct TagSink : nvr::server::IFrameSink {
  std::mutex mu;
  std::map<int, int> frames;
  std::map<int, uint8_t> tags;
  void onStreamInfo(const std::string&, int, const nvr::StreamParams&) override {}
  void onFrame(const std::string&, int stream, std::shared_ptr<const nvr::Frame> f) override {
    if (f->track != nvr::Track::Video || f->data.empty()) return;
    std::lock_guard lk(mu);
    ++frames[stream];
    tags[stream] = f->data.back();
  }
  // stream 으로 표지 tag 의 프레임이 n 개 넘게 왔다(표지가 바뀌면 다시 센다)
  bool got(int stream, uint8_t tag, int n) {
    std::lock_guard lk(mu);
    return tags.count(stream) && tags[stream] == tag && frames[stream] >= n;
  }
  int count(int stream) {
    std::lock_guard lk(mu);
    return frames[stream];
  }
  void reset(int stream) {
    std::lock_guard lk(mu);
    frames[stream] = 0;
  }
};

IngestOptions fastOptions() {
  IngestOptions o;
  o.live_linger_s = 1;
  o.backoff_scale = 0.05;
  return o;
}

json channel(CameraSessionManager& m, const std::string& cam, const char* ch) {
  return m.diagnostics(cam)["channels"][ch];
}

// main · sub 에 셋째 프로파일 mid(media_profiles[2] → stream 4)를 더한 카메라
std::string addThreeProfileCamera(Env& env, LimitedCamera& srv) {
  return env.addCamera(srv.url("main"), srv.url("sub"), [&](nvr::dto::Camera& c) {
    nvr::dto::MediaProfile mid;
    mid.token = "mid";
    mid.rtsp_uri = srv.url("mid");
    c.media_profiles.push_back(mid);
  });
}

int observedMax(Env& env, const std::string& id) {
  auto cam = db::CameraRepo(*env.nvrdb).get(id);
  return cam ? cam->rtsp_cache.value("observed_max_sessions", 0) : -1;
}

}  // namespace

// 녹화 + 라이브 서브가 열린 카메라가 셋째 세션(사다리의 다른 단계)의 SETUP 을 453 으로 거절하면: 그 단계는 다시
// 시도하지 않고 녹화 채널을 팬아웃하며, observed_max_sessions=2 를 남긴다. 시청자가 떠나면 팬아웃도 풀린다.
TEST(IngestSessionBudget, ThirdSessionRejectedFansOutRecordChannelAndRecordsObservedLimit) {
  LimitedCamera srv(2);
  Env env;
  const auto cam = addThreeProfileCamera(env, srv);
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), fastOptions());
  TagSink sink;
  mgr.addSink(&sink);
  mgr.setRecordingAllowed(true);
  mgr.start();
  ASSERT_TRUE(waitUntil([&] { return sink.got(0, 0xA0, 5); }, 20s)) << mgr.diagnostics(cam).dump(1);
  mgr.acquireLive(cam, 1);
  ASSERT_TRUE(waitUntil([&] { return sink.got(1, 0xB0, 5); }, 20s)) << mgr.diagnostics(cam).dump(1);
  EXPECT_EQ(mgr.sessionCounts()[cam], 2);

  mgr.acquireLive(cam, 4);
  // stream 4 의 시청자는 main(0xA0) 프레임을 받는다.
  ASSERT_TRUE(waitUntil([&] { return sink.got(4, 0xA0, 30); }, 20s)) << mgr.diagnostics(cam).dump(1);
  EXPECT_EQ(srv.rejected(), 1);  // 거절된 단계를 되풀이해 시도하지 않는다
  EXPECT_EQ(srv.sessions(), 2);
  EXPECT_EQ(observedMax(env, cam), 2);
  EXPECT_EQ(channel(mgr, cam, "live4")["state"], "idle");
  EXPECT_EQ(channel(mgr, cam, "live4")["fanout"], true);
  EXPECT_EQ(mgr.sessionCounts()[cam], 2);
  EXPECT_TRUE(sink.got(1, 0xB0, 5));  // 라이브 서브는 그대로
  // 실측 한도가 사다리 · 설정 검사의 한도가 된다.
  EXPECT_EQ(nvr::server::live::effectiveMaxSessions(*db::CameraRepo(*env.nvrdb).get(cam)), 2);

  // 마지막 시청자가 떠나고 linger(1초)가 지나면 팬아웃이 풀리고 stream 4 로 더 보내지 않는다.
  mgr.releaseLive(cam, 4);
  ASSERT_TRUE(waitUntil([&] { return !channel(mgr, cam, "live4").contains("fanout"); }, 10s));
  const int n = sink.count(4);
  std::this_thread::sleep_for(500ms);
  EXPECT_EQ(sink.count(4), n);
  EXPECT_TRUE(waitUntil([&] { return channel(mgr, cam, "record")["state"] == "streaming"; }, 1s));
  mgr.stop();
}

// 녹화 채널이 막히면(라이브 단계 둘이 세션을 다 쓴 카메라) 라이브 단계를 닫아 세션을 내주고, 그 시청자를 녹화 채널
// 팬아웃으로 옮긴 뒤 녹화 채널을 다시 연다. 실측 한도에는 피어 노드의 세션도 더한다.
TEST(IngestSessionBudget, BlockedRecordChannelClosesLiveStepsAndMovesViewersToStream0) {
  LimitedCamera srv(2);
  Env env;
  const auto cam = addThreeProfileCamera(env, srv);
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), fastOptions());
  mgr.setPeerSessionCounts([&] { return std::map<std::string, int>{{cam, 1}}; });
  TagSink sink;
  mgr.addSink(&sink);
  mgr.start();  // 녹화는 아직 허용하지 않는다(Standby 등)
  mgr.acquireLive(cam, 1);
  mgr.acquireLive(cam, 4);
  ASSERT_TRUE(waitUntil([&] { return sink.got(1, 0xB0, 5) && sink.got(4, 0xC0, 5); }, 20s))
      << mgr.diagnostics(cam).dump(1);

  mgr.setRecordingAllowed(true);
  // 녹화 채널이 열리고, 라이브 단계 두 시청자는 main(0xA0) 프레임을 받는다.
  ASSERT_TRUE(waitUntil([&] { return sink.got(0, 0xA0, 10) && sink.got(1, 0xA0, 5) && sink.got(4, 0xA0, 5); }, 20s))
      << mgr.diagnostics(cam).dump(1);
  EXPECT_GE(srv.rejected(), 1);
  EXPECT_EQ(srv.sessions(), 1);
  EXPECT_EQ(observedMax(env, cam), 3);  // 이 노드 2 + 피어 1
  EXPECT_EQ(channel(mgr, cam, "live")["fanout"], true);
  EXPECT_EQ(channel(mgr, cam, "live4")["fanout"], true);
  EXPECT_EQ(mgr.sessionCounts()[cam], 1);
  mgr.stop();
}

// 이중 녹화를 켜는 저장: 녹화(주) 1 + 이중 녹화(부) 1 + 전이 예비 1 ≤ max_sessions(라이브 단계는 세지 않는다).
TEST(IngestSessionBudget, CheckSessionBudgetForDualRecord) {
  using nvr::server::ingest::checkSessionBudget;
  nvr::dto::Camera cam;
  cam.rtsp_cache = {{"observed_max_sessions", 2}};
  cam.capabilities = {{"max_sessions", 10}};  // 믿지 않는다
  auto next = cam.recording;
  next.dual_record = true;
  auto b = checkSessionBudget(cam, next, 0);
  EXPECT_FALSE(b.ok);
  EXPECT_EQ(b.max_sessions, 2);
  EXPECT_EQ(b.needed, 3);
  // 이중 녹화를 켜지 않는 저장은 막지 않는다.
  EXPECT_TRUE(checkSessionBudget(cam, cam.recording, 0).ok);
  // 기본 한도 3 은 이중 녹화까지 된다. 피어가 이미 2개를 열고 있으면 그 수를 센다.
  cam.rtsp_cache = nullptr;
  EXPECT_TRUE(checkSessionBudget(cam, next, 0).ok);
  b = checkSessionBudget(cam, next, 2);
  EXPECT_FALSE(b.ok);
  EXPECT_EQ(b.needed, 4);
  // 관리자 값이 실측보다 앞선다.
  cam.rtsp_cache = {{"observed_max_sessions", 2}};
  cam.max_sessions = 3;
  b = checkSessionBudget(cam, next, 0);
  EXPECT_TRUE(b.ok);
  EXPECT_EQ(b.max_sessions, 3);
  // 녹화를 끈 채 이중 녹화만 켜면 주 녹화 몫은 없다.
  cam.max_sessions = 2;
  next.mode = "off";
  EXPECT_TRUE(checkSessionBudget(cam, next, 0).ok);
}
