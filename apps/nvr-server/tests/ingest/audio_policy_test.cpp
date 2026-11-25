// N6 녹음 · 청취 정책(PRD R8.10 · R15) — 수집 쪽: audio_policy 로 오디오 SETUP 을 정하고, live_only 의 오디오는
// 녹화기에 넘기지 않는다. 옛 recording.record_audio 는 시작 때 지운다(true 면 disabled + 감사).
#include <gtest/gtest.h>

#include <map>
#include <mutex>
#include <thread>

#include <asio.hpp>

#include "../record/record_env.h"
#include "auth/audit_log.h"
#include "ingest/audio_policy.h"
#include "ingest/camera_session_manager.h"
#include "nvrcore/encoding.h"
#include "rtsp/rtsp_message.h"

using namespace rectest;
using namespace std::chrono_literals;
using nlohmann::json;
using nvr::server::ingest::CameraSessionManager;
using nvr::server::ingest::IngestOptions;
using asio::ip::tcp;

namespace {

// 비디오(H.264) + 오디오(G.711 µ-law) SDP
const std::string kSdpAv =
    "v=0\r\no=- 0 0 IN IP4 127.0.0.1\r\ns=x\r\nt=0 0\r\nm=video 0 RTP/AVP 96\r\na=control:trackID=0\r\n"
    "a=rtpmap:96 H264/90000\r\na=fmtp:96 packetization-mode=1; sprop-parameter-sets=Z0LAH4xoBQBbsBAeEQjU,aM48gA==\r\n"
    "m=audio 0 RTP/AVP 0\r\na=control:trackID=1\r\na=rtpmap:0 PCMU/8000\r\n";

std::string interleaved(uint8_t ch, uint8_t pt, bool marker, uint16_t seq, uint32_t ts, const std::vector<uint8_t>& pl) {
  std::string rtp = {static_cast<char>(0x80),     static_cast<char>((marker ? 0x80 : 0) | pt),
                     static_cast<char>(seq >> 8), static_cast<char>(seq & 0xFF),
                     static_cast<char>(ts >> 24), static_cast<char>(ts >> 16),
                     static_cast<char>(ts >> 8),  static_cast<char>(ts),
                     0, 0, 0, 1};
  rtp.append(pl.begin(), pl.end());
  std::string head = {'$', static_cast<char>(ch), static_cast<char>(rtp.size() >> 8), static_cast<char>(rtp.size() & 0xFF)};
  return head + rtp;
}

// H.264 1초 GOP(대역 내 SPS · PPS + IDR, 30fps) + 다음 키프레임, 프레임마다 오디오(채널 2) 패킷 하나
std::string avGop() {
  const auto sps = *nvr::base64Decode("Z0LAH4xoBQBbsBAeEQjU"), pps = *nvr::base64Decode("aM48gA==");
  std::string out;
  uint16_t seq = 0, aseq = 0;
  for (uint32_t i = 0; i <= 30; ++i) {
    const uint32_t ts = i * 3000;
    if (i % 30 == 0) {
      out += interleaved(0, 96, false, seq++, ts, sps);
      out += interleaved(0, 96, false, seq++, ts, pps);
      out += interleaved(0, 96, true, seq++, ts, {0x65, 0x88, 0x84, 0x00, 0x10});
    } else {
      out += interleaved(0, 96, true, seq++, ts, {0x41, 0x9A, 0x02, 0x04});
    }
    out += interleaved(2, 0, true, aseq++, i * 267, std::vector<uint8_t>(160, 0xFF));
  }
  return out;
}

std::string response(const nvr::server::rtsp::RtspMessage& req, const std::string& status,
                     const std::string& headers = {}, const std::string& body = {}) {
  std::string r = "RTSP/1.0 " + status + "\r\nCSeq: " + std::to_string(req.cseq()) + "\r\n" + headers;
  if (!body.empty()) r += "Content-Type: application/sdp\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
  return r + "\r\n" + body;
}

// 오디오가 있는 가짜 카메라. 받은 요청을 "<연결 번호> <메서드>[ audio]" 로 남긴다. PLAY 뒤에는 GOP 하나를 보낸다.
class FakeAvCamera {
 public:
  FakeAvCamera() {
    acc_.open(tcp::v4());
    acc_.bind({asio::ip::make_address_v4("127.0.0.1"), 0});
    acc_.listen();
    accept();
    th_ = std::thread([this] { io_.run(); });
  }
  ~FakeAvCamera() {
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
    Conn(tcp::socket s, int i) : sock(std::move(s)), index(i) {}
    tcp::socket sock;
    int index;
    nvr::server::rtsp::StreamParser parser;
  };

  void accept() {
    acc_.async_accept([this](std::error_code ec, tcp::socket s) {
      if (ec) return;
      read(std::make_shared<Conn>(std::move(s), conns_++));
      accept();
    });
  }

  void read(std::shared_ptr<Conn> c) {
    auto buf = c->parser.prepare(4096);
    c->sock.async_read_some(asio::buffer(buf.data(), buf.size()), [this, c](std::error_code ec, size_t n) {
      if (ec) return;
      c->parser.commit(n);
      using Item = nvr::server::rtsp::StreamParser::Item;
      for (;;) {
        auto item = c->parser.next();
        if (item == Item::NeedMore || item == Item::Error) break;
        if (item != Item::Message) continue;
        const auto& m = c->parser.message();
        const bool audio = m.uri.find("trackID=1") != std::string::npos;
        {
          std::lock_guard lk(mu_);
          log_.push_back(std::to_string(c->index) + " " + m.method + (audio ? " audio" : ""));
        }
        std::string out;
        if (m.method == "OPTIONS")
          out = response(m, "200 OK", "Public: OPTIONS, DESCRIBE, SETUP, PLAY, TEARDOWN\r\n");
        else if (m.method == "DESCRIBE")
          out = response(m, "200 OK", {}, kSdpAv);
        else if (m.method == "SETUP")
          out = response(m, "200 OK",
                         std::string("Session: abc;timeout=60\r\nTransport: RTP/AVP/TCP;unicast;interleaved=") +
                             (audio ? "2-3" : "0-1") + "\r\n");
        else if (m.method == "PLAY")
          out = response(m, "200 OK", "Session: abc\r\n") + avGop();
        else
          out = response(m, "200 OK", "Session: abc\r\n");
        std::error_code wec;
        asio::write(c->sock, asio::buffer(out), wec);
      }
      read(c);
    });
  }

  asio::io_context io_;
  tcp::acceptor acc_{io_};
  std::thread th_;
  int conns_ = 0;
  std::mutex mu_;
  std::vector<std::string> log_;
};

// 트랙별 프레임 수(stream 0)
struct TrackSink : nvr::server::IFrameSink {
  std::mutex mu;
  int video = 0, audio = 0;
  void onStreamInfo(const std::string&, int, const nvr::StreamParams&) override {}
  void onFrame(const std::string&, int stream, std::shared_ptr<const nvr::Frame> f) override {
    if (stream != 0) return;
    std::lock_guard lk(mu);
    ++(f->track == nvr::Track::Audio ? audio : video);
  }
  std::pair<int, int> counts() {
    std::lock_guard lk(mu);
    return {video, audio};
  }
};

int count(const std::vector<std::string>& log, const std::string& part) {
  int n = 0;
  for (const auto& l : log) n += l.find(part) != std::string::npos;
  return n;
}

}  // namespace

// disabled(기본) 카메라는 SDP 에 오디오가 있어도 비디오만 SETUP 한다 — 오디오 프레임이 생기지 않는다.
TEST(IngestAudioPolicy, DisabledCameraSetsUpVideoOnly) {
  FakeAvCamera cam_srv;
  Env env;
  const auto cam = env.addCamera(cam_srv.url(), cam_srv.url());
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), IngestOptions{nullptr, 1, {}});
  TrackSink rec, live;
  mgr.addSink(&rec, true);
  mgr.addSink(&live);
  mgr.setRecordingAllowed(true);
  mgr.start();
  ASSERT_TRUE(waitUntil([&] { return live.counts().first >= 30; }, 20s)) << mgr.diagnostics(cam).dump(1);
  mgr.stop();
  const auto log = cam_srv.log();
  EXPECT_EQ(count(log, "0 SETUP"), 1) << json(log).dump();
  EXPECT_EQ(count(log, "SETUP audio"), 0) << json(log).dump();
  EXPECT_EQ(live.counts().second, 0);
  EXPECT_EQ(rec.counts().second, 0);
}

// live_only: 오디오도 SETUP 해 청취(LiveHub 쪽 sink)는 받지만, 녹화기(records sink)에는 오디오가 가지 않는다.
// live_and_record 면 녹화기도 받는다.
TEST(IngestAudioPolicy, LiveOnlyKeepsAudioAwayFromRecorder) {
  for (const std::string policy : {"live_only", "live_and_record"}) {
    FakeAvCamera cam_srv;
    Env env;
    const auto cam = env.addCamera(cam_srv.url(), cam_srv.url(), [&](nvr::dto::Camera& c) {
      c.site_type = "non_public";
      c.audio_policy = policy;
      c.audio_basis = {{"ground", "consent"}, {"doc_ref", "D-1"}, {"reason", "시험"}};
    });
    CameraSessionManager mgr(*env.nvrdb, env.index.get(), IngestOptions{nullptr, 1, {}});
    TrackSink rec, live;
    mgr.addSink(&rec, true);
    mgr.addSink(&live);
    mgr.setRecordingAllowed(true);
    mgr.start();
    ASSERT_TRUE(waitUntil([&] { return live.counts().second >= 20 && rec.counts().first >= 30; }, 20s))
        << policy << " " << mgr.diagnostics(cam).dump(1);
    mgr.stop();
    const auto log = cam_srv.log();
    EXPECT_EQ(count(log, "0 SETUP audio"), 1) << json(log).dump();
    if (policy == "live_only")
      EXPECT_EQ(rec.counts().second, 0);
    else
      EXPECT_GE(rec.counts().second, 20);
  }
}

// 옛 record_audio: 키를 지우고, true 였던 카메라는 disabled + 감사 audio.policy(record_audio_removed).
TEST(IngestAudioPolicy, RetireRecordAudioDisablesAndAudits) {
  Env env;
  const auto on = env.addCamera("rtsp://127.0.0.1:1/a", "rtsp://127.0.0.1:1/a");
  const auto off = env.addCamera("rtsp://127.0.0.1:1/b", "rtsp://127.0.0.1:1/b");
  const auto none = env.addCamera("rtsp://127.0.0.1:1/c", "rtsp://127.0.0.1:1/c");
  env.nvrdb->exec("UPDATE cameras SET recording='{\"mode\":\"event\",\"record_audio\":true}', "
                  "site_type='non_public', audio_policy='live_and_record' WHERE id=?",
                  {on});
  env.nvrdb->exec("UPDATE cameras SET recording='{\"mode\":\"event\",\"record_audio\":false}' WHERE id=?", {off});
  const auto none_before = env.nvrdb->query("SELECT recording, updated_us FROM cameras WHERE id=?", {none})[0];

  nvr::server::auth::AuditLog audit(*env.nvrdb, std::vector<uint8_t>(32, 0x42));
  nvr::server::ingest::retireRecordAudio(*env.nvrdb, &audit);

  for (const auto& id : {on, off}) {
    const auto row = env.nvrdb->query("SELECT recording FROM cameras WHERE id=?", {id})[0];
    const auto rec = json::parse(row["recording"].get<std::string>());
    EXPECT_FALSE(rec.contains("record_audio")) << id;
    EXPECT_EQ(rec["mode"], "event") << id;
  }
  EXPECT_EQ(db::CameraRepo(*env.nvrdb).get(on)->audio_policy, "disabled");
  EXPECT_EQ(db::CameraRepo(*env.nvrdb).get(off)->audio_policy, "disabled");
  EXPECT_EQ(env.nvrdb->query("SELECT recording, updated_us FROM cameras WHERE id=?", {none})[0], none_before);

  const auto rows = audit.list(0, 0, "", "audio.policy", 10);
  ASSERT_EQ(rows.size(), 1u) << rows.dump(1);
  EXPECT_EQ(rows[0]["target"], on);
  const auto detail = json::parse(rows[0]["detail"].get<std::string>());
  EXPECT_EQ(detail["reason"], "record_audio_removed");
  EXPECT_EQ(detail["detail"]["before"]["audio_policy"], "live_and_record");
  EXPECT_EQ(detail["detail"]["after"]["audio_policy"], "disabled");

  // 두 번째 시작에는 할 일이 없다.
  nvr::server::ingest::retireRecordAudio(*env.nvrdb, &audit);
  EXPECT_EQ(audit.list(0, 0, "", "audio.policy", 10).size(), 1u);
}

// 카드 I: 자격 증명 주소 호스트 비교 · host 바꿈(정확성 재리뷰 n1 — IPv6 → IPv4 에 괄호를 남기지 않는다).
TEST(CameraUriHosts, ReplaceAndCompareHosts) {
  using nvr::server::ingest::replaceCameraHost;
  using nvr::server::ingest::sameCameraHost;
  EXPECT_EQ(replaceCameraHost("http://[fd00::5]:80/onvif", "fd00::5", "10.0.0.1"), "http://10.0.0.1:80/onvif");
  EXPECT_EQ(replaceCameraHost("rtsp://10.0.0.1/s1", "10.0.0.1", "fd00::5"), "rtsp://[fd00::5]/s1");
  EXPECT_EQ(replaceCameraHost("rtsp://[fd00::5]:554/s1", "[fd00::5]", "fd00::6"), "rtsp://[fd00::6]:554/s1");
  EXPECT_EQ(replaceCameraHost("rtsp://203.0.113.7/s1", "10.0.0.1", "10.0.0.2"), "rtsp://203.0.113.7/s1");
  EXPECT_TRUE(sameCameraHost("rtsp://Cam.Local:554/s1", "cam.local"));
  EXPECT_FALSE(sameCameraHost("rtsp://u:p@10.0.0.1/s1", "10.0.0.1"));
  EXPECT_FALSE(sameCameraHost("rtsp://fd00::5/s1", "fd00::5"));
}

// 통합에서 드러남: 계정이 든 주소를 거절하는 400 문구가 비밀번호를 되돌려 주지 않는다.
TEST(CameraUriHosts, RejectionMessageMasksUserinfo) {
  nvr::dto::Camera c;
  c.host = "10.0.0.1";
  nvr::dto::MediaProfile m;
  m.rtsp_uri = "rtsp://cam:S3cret-pw@10.0.0.1:554/s1";
  c.media_profiles = {m};
  auto e = nvr::server::ingest::checkCameraUriHosts(c);
  ASSERT_TRUE(e);
  EXPECT_EQ(e->message.find("S3cret-pw"), std::string::npos) << e->message;
  EXPECT_NE(e->message.find("rtsp://***@10.0.0.1:554/s1"), std::string::npos) << e->message;
}
