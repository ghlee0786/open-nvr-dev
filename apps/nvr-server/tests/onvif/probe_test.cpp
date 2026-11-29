#include <gtest/gtest.h>

#include <map>
#include <mutex>
#include <set>
#include <httplib.h>
#include <kcrypto/kcrypto.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <regex>
#include <thread>

#include <asio.hpp>
#include <pugixml.hpp>

#include "api/api_server.h"
#include "auth/auth.h"
#include "auth/audit_log.h"
#include "db/repos.h"
#include "ingest/camera_auth.h"
#include "nvrcore/encoding.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "onvif/camera_scope.h"
#include "onvif/nics.h"
#include "onvif/onvif_manager.h"
#include "onvif/parsers.h"
#include "onvif/probe.h"
#include "onvif/soap.h"
#include "samples.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;
namespace dto = nvr::dto;

namespace {

constexpr const char* kUser = "onvif";
constexpr const char* kPass = "Cam3ra!pw";

std::string fault(const std::string& subcode, const std::string& reason) {
  return "<?xml version=\"1.0\"?><env:Envelope xmlns:env=\"http://www.w3.org/2003/05/soap-envelope\" "
         "xmlns:ter=\"http://www.onvif.org/ver10/error\"><env:Body><env:Fault><env:Code><env:Value>env:Sender</env:Value>"
         "<env:Subcode><env:Value>" +
         subcode + "</env:Value></env:Subcode></env:Code><env:Reason><env:Text xml:lang=\"en\">" + reason +
         "</env:Text></env:Reason></env:Fault></env:Body></env:Envelope>";
}

// "2026-10-23T08:15:30.123Z" → µs(초 단위까지만 본다)
int64_t parseCreated(const std::string& s) {
  int y = 0, mo = 0, d = 0, h = 0, mi = 0, sec = 0;
  if (std::sscanf(s.c_str(), "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &sec) != 6) return 0;
  using namespace std::chrono;
  auto tp = sys_days(year_month_day{year(y), month(static_cast<unsigned>(mo)), day(static_cast<unsigned>(d))}) +
            hours(h) + minutes(mi) + seconds(sec);
  return duration_cast<microseconds>(tp.time_since_epoch()).count();
}

// 가짜 ONVIF 장치: data/<vendor>/<접두사>_<동작>.xml 로 답하고 요청 수를 센다. 샘플에 든 카메라 쪽 주소(192.168.x.x)는
// 이 장치의 주소(http://127.0.0.1:<포트> · rtsp://<rtsp_host>)로 바꿔 답한다 — 카메라가 닿은 주소와 다른 호스트를 알리면
// 조사가 그 URI 를 거부하므로(R15). rewrite 가 false 면 샘플 그대로(다른 호스트를 알리는 장치)다. GetSystemDateAndTime 말고는
// WS-Security PasswordDigest 를 검사하고(틀리면 Hikvision 처럼 400 NotAuthorized), Created 가 장치 시각(샘플 시각부터
// 흐르는 시계)과 1분 넘게 다르면 거절한다 — time_offset_ms 가 Created 에 반영됐는지 본다.
class FakeDevice {
 public:
  explicit FakeDevice(std::string vendor, std::string rtsp_host = "127.0.0.1", bool rewrite = true)
      : vendor_(std::move(vendor)), rtsp_host_(std::move(rtsp_host)), rewrite_(rewrite) {
    clock_base_us_ = onvif::parseSystemDateAndTime(onvif_test::sample(vendor_ + "/tds_GetSystemDateAndTime.xml")).value();
    started_us_ = nvr::nowUs();
    svr_.Post(".*", [this](const httplib::Request& req, httplib::Response& res) { handle(req, res); });
    port_ = nvr::test::allocatePort();
    th_ = std::thread([this] { svr_.listen("127.0.0.1", port_); });
    svr_.wait_until_ready();
  }
  ~FakeDevice() {
    svr_.stop();
    th_.join();
  }
  std::string url() const { return "http://127.0.0.1:" + std::to_string(port_) + "/onvif/device_service"; }
  uint16_t port() const { return port_; }
  int requests() const { return requests_.load(); }
  int wssHeaders() const { return wss_.load(); }  // WS-Security UsernameToken 이 실린 요청 수
  // 카메라 계정(kUser)이 실린 요청 수 — 자격 증명이 장치로 나갔는지
  int credentialRequests() const { return credential_requests_.load(); }
  // 이 동작(예 "tds:GetNetworkInterfaces")은 권한 오류로 답한다 — 사용자 등급 계정처럼. 시작 전에만 부른다.
  void deny(std::string op) { denied_.insert(std::move(op)); }
  // 카메라 계정을 바꾼다(기본 kUser · kPass). 시작 전에만 부른다.
  void setAccount(std::string user, std::string pass) {
    user_ = std::move(user);
    pass_ = std::move(pass);
  }
  // 이 동작은 구현하지 않은 것처럼(ActionNotSupported Fault) 답한다. 시작 전에만 부른다.
  void unsupport(std::string op) { unsupported_.insert(std::move(op)); }
  // 인증을 통과한 마지막 요청 본문(동작 이름별, 예 "tds:SetNTP") — 카메라에 무엇을 보냈는지
  std::string lastBody(const std::string& op) {
    std::lock_guard lk(mu_);
    auto it = bodies_.find(op);
    return it == bodies_.end() ? std::string() : it->second;
  }

 private:
  void handle(const httplib::Request& req, httplib::Response& res) {
    ++requests_;
    pugi::xml_document doc;
    auto bad = [&] {
      res.status = 400;
      res.set_content(fault("ter:NotAuthorized", "Sender not Authorized"), "application/soap+xml");
    };
    if (!doc.load_string(req.body.c_str())) return bad();
    auto env = doc.document_element();
    if (env.child("s:Header").child("wsse:Security").child("wsse:UsernameToken")) ++wss_;
    auto op = env.child("s:Body").first_child();
    std::string name = op.name();  // 예 "tr2:GetProfiles"
    auto colon = name.find(':');
    std::string file = vendor_ + "/" + name.substr(0, colon) + "_" + name.substr(colon + 1) + ".xml";
    if (std::string(env.child("s:Header").child("wsse:Security").child("wsse:UsernameToken").child_value("wsse:Username")) ==
        kUser)
      ++credential_requests_;
    if (name != "tds:GetSystemDateAndTime") {
      auto tok = env.child("s:Header").child("wsse:Security").child("wsse:UsernameToken");
      auto nonce = nvr::base64Decode(tok.child_value("wsse:Nonce"));
      std::string created = tok.child_value("wsu:Created");
      if (!nonce || std::string(tok.child_value("wsse:Username")) != user_ ||
          onvif::passwordDigest(*nonce, created, pass_) != tok.child_value("wsse:Password"))
        return bad();
      int64_t device_now = clock_base_us_ + (nvr::nowUs() - started_us_);
      if (std::llabs(parseCreated(created) - device_now) > 60'000'000) return bad();
    }
    if (denied_.count(name)) return bad();
    {
      std::lock_guard lk(mu_);
      bodies_[name] = req.body;
    }
    std::string body = unsupported_.count(name) ? std::string() : onvif_test::sample(file);
    if (body.empty()) {
      res.status = 500;
      res.set_content(fault("ter:ActionNotSupported", "Optional Action Not Implemented"), "application/soap+xml");
      return;
    }
    if (rewrite_) {
      static const std::regex http_host(R"(http://192\.168\.\d+\.\d+(:\d+)?)"), rtsp_host(R"(rtsp://192\.168\.\d+\.\d+)"),
          rtsp_host_port(R"(rtsp://192\.168\.\d+\.\d+(:\d+)?)");
      body = std::regex_replace(body, http_host, "http://127.0.0.1:" + std::to_string(port_));
      // rtsp_host 에 포트가 있으면(가짜 RTSP 서버) 샘플의 포트까지 바꾼다
      body = std::regex_replace(body, rtsp_host_.find(':') == std::string::npos ? rtsp_host : rtsp_host_port, "rtsp://" + rtsp_host_);
    }
    res.set_content(body, "application/soap+xml; charset=utf-8");
  }

  std::string user_ = kUser, pass_ = kPass;
  std::string vendor_, rtsp_host_;
  std::set<std::string> denied_, unsupported_;
  std::mutex mu_;
  std::map<std::string, std::string> bodies_;
  bool rewrite_ = true;
  int64_t clock_base_us_ = 0, started_us_ = 0;
  httplib::Server svr_;
  std::thread th_;
  uint16_t port_ = 0;
  std::atomic<int> requests_{0}, wss_{0}, credential_requests_{0};
};

// 가짜 RTSP 서버 — 요청마다 401 과 정해 둔 WWW-Authenticate 들로 답한다(빈 목록이면 200 + SDP). 받은 요청 중
// Authorization 이 실린 수를 센다 — 조사가 RTSP 에 자격 증명을 보내지 않는지 본다.
class FakeRtspAuth {
 public:
  explicit FakeRtspAuth(std::vector<std::string> challenges) : challenges_(std::move(challenges)), acc_(io_) {
    port_ = nvr::test::allocatePort();
    acc_.open(asio::ip::tcp::v4());
    acc_.set_option(asio::socket_base::reuse_address(true));
    acc_.bind({asio::ip::make_address("127.0.0.1"), port_});
    acc_.listen();
    accept();
    th_ = std::thread([this] { io_.run(); });
  }
  ~FakeRtspAuth() {
    io_.stop();
    th_.join();
  }
  std::string host() const { return "127.0.0.1:" + std::to_string(port_); }
  int requests() const { return requests_; }
  int withAuth() const { return with_auth_; }

 private:
  struct Conn {
    explicit Conn(asio::io_context& io) : sock(io) {}
    asio::ip::tcp::socket sock;
    asio::streambuf buf;
  };
  void accept() {
    auto c = std::make_shared<Conn>(io_);
    acc_.async_accept(c->sock, [this, c](std::error_code e) {
      if (e) return;
      read(c);
      accept();
    });
  }
  void read(std::shared_ptr<Conn> c) {
    asio::async_read_until(c->sock, c->buf, "\r\n\r\n", [this, c](std::error_code e, size_t n) {
      if (e) return;
      std::string req(asio::buffers_begin(c->buf.data()), asio::buffers_begin(c->buf.data()) + n);
      c->buf.consume(n);
      ++requests_;
      if (req.find("\nAuthorization:") != std::string::npos) ++with_auth_;
      std::string cseq = "1";
      if (auto p = req.find("CSeq:"); p != std::string::npos) cseq = req.substr(p + 5, req.find('\r', p) - p - 5);
      std::string reply;
      if (req.rfind("OPTIONS", 0) == 0) {
        reply = "RTSP/1.0 200 OK\r\nCSeq:" + cseq + "\r\nPublic: OPTIONS, DESCRIBE, SETUP, PLAY, TEARDOWN\r\n\r\n";
      } else if (!challenges_.empty()) {
        reply = "RTSP/1.0 401 Unauthorized\r\nCSeq:" + cseq + "\r\n";
        for (const auto& ch : challenges_) reply += "WWW-Authenticate: " + ch + "\r\n";
        reply += "\r\n";
      } else {
        const std::string sdp = "v=0\r\no=- 0 0 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\nm=video 0 RTP/AVP 96\r\n"
                                "a=rtpmap:96 H264/90000\r\na=control:trackID=1\r\n";
        reply = "RTSP/1.0 200 OK\r\nCSeq:" + cseq + "\r\nContent-Type: application/sdp\r\nContent-Length: " +
                std::to_string(sdp.size()) + "\r\n\r\n" + sdp;
      }
      auto out = std::make_shared<std::string>(std::move(reply));
      asio::async_write(c->sock, asio::buffer(*out), [this, c, out](std::error_code e, size_t) {
        if (!e) read(c);
      });
    });
  }
  std::vector<std::string> challenges_;
  asio::io_context io_;
  asio::ip::tcp::acceptor acc_;
  std::thread th_;
  uint16_t port_ = 0;
  std::atomic<int> requests_{0}, with_auth_{0};
};

// 시험용 ISecretBox — aad 를 앞에 붙인 평문
struct FakeSecretBox : ISecretBox {
  std::vector<uint8_t> seal(std::string_view aad, std::span<const uint8_t> plain) override {
    std::vector<uint8_t> out(aad.begin(), aad.end());
    out.push_back('#');
    out.insert(out.end(), plain.begin(), plain.end());
    return out;
  }
  std::optional<std::vector<uint8_t>> open(std::string_view aad, std::span<const uint8_t> sealed) override {
    if (sealed.size() <= aad.size() || !std::equal(aad.begin(), aad.end(), sealed.begin())) return std::nullopt;
    return std::vector<uint8_t>(sealed.begin() + aad.size() + 1, sealed.end());
  }
};

template <class F>
bool waitUntil(F f, int ms) {
  auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (std::chrono::steady_clock::now() < end) {
    if (f()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return f();
}

class OnvifProbeTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    db_ = db::Database::open(dir_.path() / "nvr.db");
  }

  // onvif_url 이 비면 host:http_port 로 장치 주소를 만든다.
  std::string addCamera(const std::string& name, const std::string& onvif_url, int http_port = 80,
                        const std::string& password = kPass) {
    dto::Camera c;
    c.id = nvr::Uuid::generate().str();
    c.name = name;
    c.host = "127.0.0.1";
    c.http_port = http_port;
    c.onvif_url = onvif_url;
    c.username = kUser;
    std::span<const uint8_t> plain(reinterpret_cast<const uint8_t*>(password.data()), password.size());
    db::CameraRepo(*db_).put(c, secrets_.seal("nvr-cred|" + c.id, plain));
    return c.id;
  }

  static auth::AuditOptions auditOptions() {
    auth::AuditOptions o;
    o.node_id = "node-1";
    o.background = false;
    return o;
  }

  dto::Camera camera(const std::string& id) { return db::CameraRepo(*db_).get(id).value(); }

  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_;
  FakeSecretBox secrets_;
};

}  // namespace

TEST(OnvifSelectProfiles, Rules) {
  auto p = [](std::string tok, std::string codec, int w, int h) {
    dto::MediaProfile m;
    m.token = std::move(tok);
    m.codec = std::move(codec);
    m.width = w;
    m.height = h;
    return m;
  };
  // 해상도가 같으면 H.265 가 H.264 보다 먼저(순서와 무관)
  EXPECT_EQ(onvif::selectProfiles({p("a", "h264", 1920, 1080), p("b", "h265", 1920, 1080), p("c", "h264", 640, 360)}),
            std::make_pair(std::string("b"), std::string("c")));
  // 라이브 = 너비 ≤ 1280 중 최대
  EXPECT_EQ(onvif::selectProfiles({p("s", "h264", 640, 480), p("m", "h264", 3840, 2160), p("t", "h264", 1280, 720)}),
            std::make_pair(std::string("m"), std::string("t")));
  // 1280 이하가 없으면 라이브 = 녹화
  EXPECT_EQ(onvif::selectProfiles({p("x", "h264", 1920, 1080), p("y", "h264", 2560, 1440)}),
            std::make_pair(std::string("y"), std::string("y")));
  EXPECT_EQ(onvif::selectProfiles({}), std::make_pair(std::string(), std::string()));
}

// 실 카메라 TRUEN TX-P5236N20R 의 GetProfiles(2026-10-26 현장 시험에서 받은 그대로) — 1024×768 은 5fps 프로파일뿐이라
// 해상도만 보면 라이브가 5fps 가 됐다. 라이브는 10fps 이상 중 최대(720×480 30fps), 녹화는 1920×1080 30fps.
TEST(OnvifSelectProfiles, TruenLowFpsProfileIsNotLive) {
  auto profiles = onvif::parseMedia1Profiles(onvif_test::sample("truen/trt_GetProfiles.xml"));
  ASSERT_TRUE(profiles);
  ASSERT_EQ(profiles->size(), 8u);
  EXPECT_EQ((*profiles)[4].profile.token, "4_PROFILE_WITH_AUDIO");
  EXPECT_EQ((*profiles)[4].profile.width, 1024);
  EXPECT_EQ((*profiles)[4].profile.fps, 5);
  std::vector<dto::MediaProfile> plain;
  for (const auto& pi : *profiles) plain.push_back(pi.profile);
  EXPECT_EQ(onvif::selectProfiles(plain), std::make_pair(std::string("0_PROFILE_WITH_AUDIO"), std::string("1_PROFILE_WITH_AUDIO")));
}

TEST(OnvifSelectProfiles, LiveFpsFloor) {
  auto p = [](std::string tok, int w, int h, double fps) {
    dto::MediaProfile m;
    m.token = std::move(tok);
    m.codec = "h264";
    m.width = w;
    m.height = h;
    m.fps = fps;
    return m;
  };
  // 10fps 미만 프로파일만 있으면 그중 최대를 쓴다(라이브가 없는 것보다 낫다)
  EXPECT_EQ(onvif::selectProfiles({p("m", 1920, 1080, 25), p("a", 1280, 720, 5), p("b", 640, 360, 6)}).second, "a");
  // fps 를 모르는(0) 프로파일은 하한을 넘는 것으로 본다
  EXPECT_EQ(onvif::selectProfiles({p("m", 1920, 1080, 25), p("a", 1280, 720, 5), p("u", 640, 360, 0)}).second, "u");
  // 해상도 · 코덱이 같으면 fps 높은 것(녹화도)
  EXPECT_EQ(onvif::selectProfiles({p("lo", 1920, 1080, 15), p("hi", 1920, 1080, 30)}).first, "hi");
}

TEST_F(OnvifProbeTest, ProbeCameraStoresResultsAndSelectsProfiles) {
  FakeDevice dev("hikvision");
  auto id = addCamera("lobby", dev.url());
  onvif::OnvifManager mgr(*db_, &secrets_);
  auto result = mgr.probeCamera(id);
  EXPECT_EQ(result["probe_state"], "ok") << result["steps"].dump();
  ASSERT_EQ(result["steps"].size(), 10u);
  for (const auto& s : result["steps"]) EXPECT_EQ(s["status"], "ok") << s.dump();

  auto c = camera(id);
  EXPECT_EQ(c.vendor, "HIKVISION");
  EXPECT_EQ(c.model, "DS-2DE4A425IWG-E");
  EXPECT_EQ(c.firmware, "V5.7.3 build 220112");
  EXPECT_EQ(c.serial, "DS-2DE4A425IWG-E20220301AAWRJ12345678");
  EXPECT_EQ(c.hardware_id, "88");
  EXPECT_EQ(c.mac, "44:19:b6:12:34:56");
  EXPECT_EQ(c.onvif_profiles, (std::vector<std::string>{"S", "T", "G", "M"}));
  std::string base = "http://127.0.0.1:" + std::to_string(dev.port());
  EXPECT_EQ(c.services["device"], dev.url());
  EXPECT_EQ(c.services["media2"], base + "/onvif/Media2");
  EXPECT_EQ(c.services["ptz"], base + "/onvif/PTZ");
  EXPECT_EQ(c.probe_state, "ok");
  EXPECT_GT(c.probed_us, 0);

  // 프로파일 자동 선택: 녹화 = 2560x1440 H.265, 라이브 = 너비 ≤ 1280 중 최대(1280x720)
  ASSERT_EQ(c.media_profiles.size(), 3u);
  EXPECT_EQ(c.record_profile, "Profile_1");
  EXPECT_EQ(c.live_profile, "Profile_3");
  EXPECT_EQ(c.media_profiles[0].codec, "h265");
  EXPECT_EQ(c.media_profiles[0].rtsp_uri,
            "rtsp://127.0.0.1:554/Streaming/Channels/101?transportmode=unicast&profile=Profile_1");
  EXPECT_EQ(c.media_profiles[0].snapshot_uri, base + "/onvif-http/snapshot?Profile_1");

  // 카메라 시각(샘플의 UTC)과의 차이
  int64_t cam_us = onvif::parseSystemDateAndTime(onvif_test::sample("hikvision/tds_GetSystemDateAndTime.xml")).value();
  EXPECT_NEAR(static_cast<double>(c.time_offset_ms), static_cast<double>((cam_us - nvr::nowUs()) / 1000), 60000.0);

  const auto& caps = c.capabilities;
  EXPECT_EQ(caps["device"]["hostname"], "IPDome-Lobby");
  EXPECT_EQ(caps["media"]["api"], "media2");
  EXPECT_EQ(caps["encoder_options"].size(), 2u);
  EXPECT_EQ(caps["ptz"]["supported"], true);
  EXPECT_EQ(caps["ptz"]["presets"].size(), 2u);
  EXPECT_EQ(caps["imaging"]["video_source"], "VideoSource_1");
  EXPECT_EQ(caps["imaging"]["options"]["ir_cut_modes"].size(), 3u);
  EXPECT_EQ(caps["events"]["motion"], true);
  EXPECT_EQ(caps["events"]["tamper"], true);
  EXPECT_EQ(caps["events"]["io"], true);
  EXPECT_EQ(caps["events"]["ws_pullpoint"], true);  // 3단계 Events GetServiceCapabilities(R5.4)
  EXPECT_EQ(caps["events"]["max_pullpoints"], 10);
  EXPECT_EQ(caps["io"]["relay_outputs"].size(), 1u);
  EXPECT_EQ(caps["audio"]["supported"], true);
  EXPECT_EQ(caps["recording"]["edge_backfill"], true);

  auto prog = mgr.probeProgress(id);
  EXPECT_EQ(prog["state"], "done");
  EXPECT_EQ(prog["probe_state"], "ok");
}

TEST_F(OnvifProbeTest, WrongPasswordFailsWithStepFlags) {
  FakeDevice dev("dahua");
  auto id = addCamera("door", dev.url(), 80, "wrong-password");
  onvif::OnvifManager mgr(*db_, &secrets_);
  auto r = mgr.probeCamera(id);
  EXPECT_EQ(r["probe_state"], "failed");
  EXPECT_EQ(r["steps"][0]["status"], "ok");  // GetSystemDateAndTime 은 인증 없이
  EXPECT_EQ(r["steps"][1]["status"], "failed");
  EXPECT_EQ(r["steps"][3]["status"], "failed");
  EXPECT_EQ(camera(id).probe_state, "failed");
}

// 조사는 인증 실패(WS-Security · HTTP Digest 모두 거절)를 받으면 그 카메라에서 멈춘다 — 틀린 비밀번호 조사 한 번이 자격 증명을
// 실은 요청을 2번 넘게 보내지 않는다(실 카메라 계정 잠금 방지 — 모의 카메라는 5회 · 실 카메라는 3~5회에 잠근다, U-053 #27).
// 결과는 auth_failed, 나머지 단계는 부르지 않고 failed.
TEST_F(OnvifProbeTest, WrongPasswordStopsAfterFirstAuthFailure) {
  FakeDevice dev("dahua");
  auto id = addCamera("door", dev.url(), 80, "wrong-password");
  onvif::OnvifManager mgr(*db_, &secrets_);
  auto r = mgr.probeCamera(id);
  EXPECT_LE(dev.credentialRequests(), 2) << r.dump();
  EXPECT_TRUE(r.value("auth_failed", false)) << r.dump();
  EXPECT_EQ(r["steps"][1]["status"], "failed");
  for (int i = 2; i < 10; ++i) EXPECT_EQ(r["steps"][i]["status"], "failed") << "단계 " << i + 1;
  EXPECT_EQ(r["probe_state"], "failed");
}

// GOP 권고 적용(setCameraGov · POST /discovery/encoder)도 첫 인증 거절에서 멈춘다 — GetServices 가 거절되면 GetCapabilities ·
// 인코더 호출을 같은 계정으로 더 부르지 않는다(R5.2 조사 인증 상한 · 자격 증명 ≤ 2).
TEST_F(OnvifProbeTest, EncoderGovStopsAfterFirstAuthFailure) {
  FakeDevice dev("hikvision");
  EXPECT_EQ(onvif::setCameraGov({dev.url(), kUser, "wrong-password", {}}, "Profile_1", 25), "auth");
  EXPECT_LE(dev.credentialRequests(), 2);
  EXPECT_TRUE(dev.lastBody("tr2:SetVideoEncoderConfiguration").empty());
}

// GOP 적용(POST /discovery/encoder)도 등록된 카메라의 인증 잠금을 함께 센다(R3.4-5 · 리뷰 2fe2 MINOR) — 그 장치에 틀린 비밀번호로
// 되풀이해 적용하면 거절 3번 뒤로는 카메라에 보내지 않고 502 auth_locked.
TEST_F(OnvifProbeTest, EncoderRouteRepeatedWrongPasswordStopsAtCameraAuthLimit) {
  constexpr const char* kAdminPw = "Adm1n!pass";
  auth::AuthService auth(*db_, auth::AuthOptions{1000});
  auth.bootstrapAdmin(kAdminPw);
  auto audit = auth::AuditLog::open(dir_.path() / "audit.db", std::vector<uint8_t>(32, 0x42), auditOptions());
  onvif::OnvifManager mgr(*db_, &secrets_);
  mgr.setSecurity(false, audit.get());
  FakeDevice dev("hikvision");
  addCamera("door", dev.url());
  api::ApiServer api(auth);
  onvif::registerRoutes(api, mgr);
  ASSERT_TRUE(api.start("127.0.0.1", nvr::test::allocatePort()));
  auto admin = auth.login("admin", kAdminPw, "127.0.0.1", nullptr);
  ASSERT_TRUE(admin);
  const json in{{"host", "127.0.0.1"}, {"port", dev.port()}, {"username", kUser}, {"password", "wrong-password"},
                {"profile", "Profile_1"}, {"gov", 25}};
  for (int i = 0; i < 4; ++i) {
    httplib::Client cli("127.0.0.1", api.port());
    cli.set_read_timeout(60);
    auto r = cli.Post("/api/v1/discovery/encoder", {{"Authorization", "Bearer " + admin->first}}, in.dump(), "application/json");
    ASSERT_TRUE(r);
    EXPECT_EQ(r->status, 502) << i;
    // 세 번은 카메라가 거부(auth), 네 번째는 잠금으로 보내지 않음(auth_locked — 리뷰 ed49 MINOR ②)
    EXPECT_EQ(json::parse(r->body)["error"]["details"]["reason"], i < 3 ? "auth" : "auth_locked") << r->body;
  }
  EXPECT_EQ(dev.credentialRequests(), 3);
  api.stop();
}

// GOP 적용은 요청에 실린 계정을 쓰지만 잠금은 등록된 카메라 것이다 — 잠금 때문에 보내지 않았으면 「계정 거부」(auth)가 아니라
// reason auth_locked(남은 시간 retry_ms)로 따로 알린다(리뷰 ed49 MINOR ②).
TEST_F(OnvifProbeTest, EncoderRouteReportsCameraAuthLockSeparately) {
  constexpr const char* kAdminPw = "Adm1n!pass";
  auth::AuthService auth(*db_, auth::AuthOptions{1000});
  auth.bootstrapAdmin(kAdminPw);
  auto audit = auth::AuditLog::open(dir_.path() / "audit.db", std::vector<uint8_t>(32, 0x42), auditOptions());
  onvif::OnvifManager mgr(*db_, &secrets_);
  mgr.setSecurity(false, audit.get());
  FakeDevice dev("hikvision");
  const auto cam = addCamera("door", dev.url());
  auto& lock = nvr::server::ingest::CameraAuthLock::shared();
  for (int i = 0; i < 3; ++i) lock.rejected(cam, 60'000);  // 수집 · PullPoint 가 저장 계정으로 세 번 거절받아 잠갔다
  api::ApiServer api(auth);
  onvif::registerRoutes(api, mgr);
  ASSERT_TRUE(api.start("127.0.0.1", nvr::test::allocatePort()));
  auto admin = auth.login("admin", kAdminPw, "127.0.0.1", nullptr);
  ASSERT_TRUE(admin);
  const json in{{"host", "127.0.0.1"}, {"port", dev.port()}, {"username", kUser}, {"password", kPass},
                {"profile", "Profile_1"}, {"gov", 25}};
  httplib::Client cli("127.0.0.1", api.port());
  cli.set_read_timeout(60);
  auto r = cli.Post("/api/v1/discovery/encoder", {{"Authorization", "Bearer " + admin->first}}, in.dump(), "application/json");
  ASSERT_TRUE(r);
  EXPECT_EQ(r->status, 502);
  const auto out = json::parse(r->body);
  EXPECT_EQ(out["error"]["details"]["reason"], "auth_locked") << r->body;
  EXPECT_GT(out["error"]["details"].value("retry_ms", int64_t{0}), 0) << r->body;
  EXPECT_EQ(dev.credentialRequests(), 0);
  lock.reset(cam);
  api.stop();
}

TEST_F(OnvifProbeTest, RestartDoesNotProbeAgainAndStartupProbesOnlyUnprobed) {
  FakeDevice hik("hikvision"), dahua("dahua"), no_url("axis");
  std::string a, b, c;
  {
    a = addCamera("probed", hik.url());
    onvif::OnvifManager mgr(*db_, &secrets_);
    EXPECT_EQ(mgr.probeCamera(a)["probe_state"], "ok");
    b = addCamera("unprobed", dahua.url());
    c = addCamera("no-onvif-url", "", no_url.port());  // onvif_url 이 없으면 시작 때 조사하지 않는다
  }
  int hik_before = hik.requests();
  ASSERT_GT(hik_before, 0);
  EXPECT_EQ(dahua.requests(), 0);

  // 재시작: DB 를 닫았다 다시 연다.
  db_.reset();
  db_ = db::Database::open(dir_.path() / "nvr.db");
  {
    onvif::OnvifManager mgr(*db_, &secrets_);
    // 이 시험은 요청 수로 "다시 조사하지 않음" 을 본다 — PullPoint 구독(요청을 더 보낸다)은 Standby 로 끈다.
    mgr.setLeaseHolder([] { return false; });
    mgr.startupCheck();
    ASSERT_TRUE(waitUntil([&] { return mgr.probeProgress(b)["state"] == "done"; }, 60000));
    EXPECT_EQ(mgr.probeProgress(a)["state"], "done");  // DB 의 probe_state 로 답한다
    EXPECT_EQ(mgr.probeProgress(c)["state"], "idle");
  }
  EXPECT_EQ(hik.requests(), hik_before);
  EXPECT_GT(dahua.requests(), 0);
  EXPECT_EQ(no_url.requests(), 0);

  auto cb = camera(b);
  EXPECT_EQ(cb.probe_state, "ok");  // Media1 만 있는 Dahua 형 — PTZ 는 건너뜀(skipped)
  EXPECT_EQ(cb.vendor, "Dahua");
  EXPECT_EQ(cb.mac, "3c:ef:8c:a1:b2:c3");
  EXPECT_EQ(cb.capabilities["media"]["api"], "media");
  EXPECT_FALSE(cb.capabilities["events"].contains("ws_pullpoint"));  // GetServiceCapabilities 가 없으면 두지 않는다
  EXPECT_EQ(cb.record_profile, "MediaProfile00000");
  EXPECT_EQ(cb.live_profile, "MediaProfile00001");
  EXPECT_EQ(cb.onvif_profiles, std::vector<std::string>{"S"});
  EXPECT_TRUE(camera(c).probe_state.empty());

  // 한 번 더 재시작해도 아무도 다시 조사하지 않는다.
  int dahua_before = dahua.requests();
  db_.reset();
  db_ = db::Database::open(dir_.path() / "nvr.db");
  {
    onvif::OnvifManager mgr(*db_, &secrets_);
    mgr.setLeaseHolder([] { return false; });
    mgr.startupCheck();
  }
  EXPECT_EQ(hik.requests(), hik_before);
  EXPECT_EQ(dahua.requests(), dahua_before);
}

// 인증 구성(PRD R5.2 · R17.4): 등록 전 조사도, onvif_url 이 비어 http://host:port 가 되는 등록된 카메라도 평문으로는 아무것도
// 보내지 않는다.
TEST_F(OnvifProbeTest, CertifiedSendsNothingToPlainHttpDevices) {
  constexpr const char* kAdminPw = "Adm1n!pass";
  auth::AuthService auth(*db_, auth::AuthOptions{1000});
  auth.bootstrapAdmin(kAdminPw);
  onvif::OnvifManager mgr(*db_, &secrets_);
  FakeDevice standard("axis"), certified("axis");
  api::ApiServer api(auth);
  onvif::registerRoutes(api, mgr);
  ASSERT_TRUE(api.start("127.0.0.1", nvr::test::allocatePort()));
  auto login = auth.login("admin", kAdminPw, "127.0.0.1", nullptr);
  ASSERT_TRUE(login);
  auto probe = [&](const FakeDevice& d) {
    httplib::Client cli("127.0.0.1", api.port());
    cli.set_read_timeout(60);
    const json body{{"host", "127.0.0.1"}, {"port", d.port()}, {"username", kUser}, {"password", kPass}};
    auto r = cli.Post("/api/v1/discovery/probe", {{"Authorization", "Bearer " + login->first}}, body.dump(), "application/json");
    return r ? r->status : 0;
  };
  EXPECT_EQ(probe(standard), 200);
  EXPECT_GT(standard.wssHeaders(), 0);  // 일반 구성은 싣는다(시험 장치가 세는 것을 확인)
  mgr.setSecurity(true, nullptr);
  probe(certified);
  EXPECT_EQ(certified.requests(), 0);
  EXPECT_EQ(certified.wssHeaders(), 0);
  const auto id = addCamera("빈 주소", "", certified.port());
  EXPECT_FALSE(mgr.measureTimeOffset(id));
  EXPECT_EQ(certified.requests(), 0);
  api.stop();
}

TEST_F(OnvifProbeTest, RestRoutes) {
  constexpr const char* kAdminPw = "Adm1n!pass";
  auth::AuthService auth(*db_, auth::AuthOptions{1000});
  auth.bootstrapAdmin(kAdminPw);
  onvif::OnvifManager mgr(*db_, &secrets_);
  FakeDevice axis("axis"), hik("hikvision");
  auto id = addCamera("cam", hik.url());
  {
    api::ApiServer api(auth);
    onvif::registerRoutes(api, mgr);
    ASSERT_TRUE(api.start("127.0.0.1", nvr::test::allocatePort()));
    httplib::Client cli("127.0.0.1", api.port());
    cli.set_read_timeout(60);
    auto login = auth.login("admin", kAdminPw, "127.0.0.1", nullptr);  // 로그인 라우트는 core 라우트 몫이라 직접 연다
    ASSERT_TRUE(login);
    httplib::Headers h{{"Authorization", "Bearer " + login->first}};
    auto get = [&](const std::string& path) {
      auto r = cli.Get(path, h);
      return std::make_pair(r ? r->status : 0, r ? json::parse(r->body, nullptr, false) : json());
    };
    auto post = [&](const std::string& path, const json& body) {
      auto r = cli.Post(path, h, body.dump(), "application/json");
      return std::make_pair(r ? r->status : 0, r ? json::parse(r->body, nullptr, false) : json());
    };

    // 등록 전 조사 — 결과만 돌려주고 저장하지 않는다.
    size_t cams_before = db::CameraRepo(*db_).list().size();
    auto [ps, pr] = post("/api/v1/discovery/probe",
                         {{"host", "127.0.0.1"}, {"port", axis.port()}, {"username", kUser}, {"password", kPass}});
    ASSERT_EQ(ps, 200) << pr.dump();
    EXPECT_EQ(pr["vendor"], "AXIS");
    EXPECT_EQ(pr["record_profile"], "profile_1_h265");  // 1920x1080 둘 — H.265 먼저
    EXPECT_EQ(pr["live_profile"], "profile_1_h265");    // 너비 1280 이하가 없다
    EXPECT_EQ(pr["onvif_profiles"], json::parse(R"(["S","T","G","M"])"));
    EXPECT_EQ(db::CameraRepo(*db_).list().size(), cams_before);
    EXPECT_EQ(post("/api/v1/discovery/probe", json::object()).first, 400);

    // 등록된 카메라 재조사 → 진행 폴링
    auto [s1, b1] = post("/api/v1/cameras/" + id + "/probe", json::object());
    EXPECT_EQ(s1, 202) << b1.dump();
    ASSERT_TRUE(waitUntil([&] { return get("/api/v1/cameras/" + id + "/probe").second["state"] == "done"; }, 60000));
    auto [s2, b2] = get("/api/v1/cameras/" + id + "/probe");
    EXPECT_EQ(s2, 200);
    EXPECT_EQ(b2["probe_state"], "ok");
    EXPECT_EQ(b2["steps"].size(), 10u);
    EXPECT_EQ(camera(id).record_profile, "Profile_1");
    EXPECT_EQ(get("/api/v1/cameras/" + nvr::Uuid::generate().str() + "/probe").first, 404);

    // WS-Discovery 검색 작업
    auto [s3, b3] = post("/api/v1/discovery/scan", {{"timeout_ms", 500}});
    ASSERT_EQ(s3, 202);
    std::string scan = b3["scan_id"];
    ASSERT_TRUE(waitUntil([&] { return get("/api/v1/discovery/" + scan).second["state"] == "done"; }, 10000));
    EXPECT_TRUE(get("/api/v1/discovery/" + scan).second["devices"].is_array());
    EXPECT_EQ(get("/api/v1/discovery/no-such-scan").first, 404);

    // 기본 비밀번호 의심(S8-05): 넣은 계정이 제조사 기본 계정이고 카메라가 받았을 때만 true — 비밀번호는 응답에 없다
    EXPECT_FALSE(pr.value("default_password", true));  // 보통 계정
    {
      FakeDevice dflt("axis");
      dflt.setAccount("admin", "meinsm");
      auto [ds, dr] = post("/api/v1/discovery/probe",
                           {{"host", "127.0.0.1"}, {"port", dflt.port()}, {"username", "admin"}, {"password", "meinsm"}});
      ASSERT_EQ(ds, 200) << dr.dump();
      EXPECT_TRUE(dr.value("default_password", false)) << dr.dump();
      EXPECT_EQ(dr.dump().find("meinsm"), std::string::npos);
      EXPECT_FALSE(dr.contains("password"));
    }
    // 기본 계정을 넣었어도 카메라가 거절하면(다른 비밀번호) false
    auto [ws, wr] = post("/api/v1/discovery/probe",
                         {{"host", "127.0.0.1"}, {"port", axis.port()}, {"username", "admin"}, {"password", "admin"}});
    EXPECT_EQ(ws, 200);
    EXPECT_FALSE(wr.value("default_password", true)) << wr.dump();

    // 검색 위치(S8-03): 서버 NIC · 카메라 대역, 없는 NIC 으로 검색하면 400, 있는 NIC 은 그 NIC 으로 검색
    auto [ns, nb] = get("/api/v1/system/nics");
    ASSERT_EQ(ns, 200) << nb.dump();
    ASSERT_TRUE(nb["nics"].is_array());
    EXPECT_TRUE(nb["camera_subnets"].is_array());
    for (const auto& n : nb["nics"]) {
      EXPECT_FALSE(n.value("name", "").empty()) << n.dump();
      EXPECT_NE(n.value("cidr", "").find('/'), std::string::npos) << n.dump();
    }
    EXPECT_EQ(post("/api/v1/discovery/scan", {{"timeout_ms", 500}, {"nic", "없는 NIC"}}).first, 400);
    if (!nb["nics"].empty()) {
      auto [s4, b4] = post("/api/v1/discovery/scan", {{"timeout_ms", 500}, {"nic", nb["nics"][0]["name"]}});
      ASSERT_EQ(s4, 202) << b4.dump();
      const std::string scan2 = b4["scan_id"];
      ASSERT_TRUE(waitUntil([&] { return get("/api/v1/discovery/" + scan2).second["state"] == "done"; }, 10000));
    }

    // 토큰 없이는 401
    EXPECT_EQ(cli.Get("/api/v1/cameras/" + id + "/probe")->status, 401);
    EXPECT_EQ(cli.Get("/api/v1/system/nics")->status, 401);
    api.stop();
  }
}

// R15: GetStreamUri 가 등록한 카메라와 다른 호스트를 알리면(고정 XML) 그 URI 를 거부한다 — 조용히 고쳐 쓰지 않고,
// 저장하지 않으므로 RTSP 자격 증명이 그 호스트로 나가지 않는다. 같은 호스트의 서비스 주소는 받는다.
TEST_F(OnvifProbeTest, StreamUriOnOtherHostIsRejected) {
  FakeDevice dev("hikvision", "10.9.9.9");
  auto id = addCamera("lobby", dev.url());
  onvif::OnvifManager mgr(*db_, &secrets_);
  auto audit = auth::AuditLog::open(dir_.path() / "audit.db", std::vector<uint8_t>(32, 0x42), auditOptions());
  mgr.setSecurity(false, audit.get());
  auto r = mgr.probeCamera(id);
  const json rows = audit->list([] { auth::AuditQuery q; q.action = "camera.uri_rejected"; return q; }());
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0]["category"], "config") << rows[0].dump();  // R8.11 표
  EXPECT_EQ(r["probe_state"], "failed");
  ASSERT_TRUE(r.contains("uri_rejected")) << r.dump();
  ASSERT_FALSE(r["uri_rejected"].empty());
  for (const auto& u : r["uri_rejected"]) {
    EXPECT_EQ(u["kind"], "stream_uri");
    EXPECT_EQ(u["uri"].get<std::string>().rfind("rtsp://10.9.9.9", 0), 0u) << u.dump();
  }
  EXPECT_EQ(r["steps"][3]["status"], "failed");
  EXPECT_EQ(r["steps"][3]["error"].get<std::string>().rfind("host_mismatch", 0), 0u) << r["steps"][3].dump();

  auto c = camera(id);
  ASSERT_FALSE(c.media_profiles.empty());
  for (const auto& p : c.media_profiles) EXPECT_TRUE(p.rtsp_uri.empty()) << p.rtsp_uri;
  EXPECT_EQ(c.services["media2"], "http://127.0.0.1:" + std::to_string(dev.port()) + "/onvif/Media2");
}

// 서비스 주소(GetServices XAddr)가 다른 호스트면 그 주소도 쓰지 않는다(샘플 그대로 — 192.168.1.64 를 알린다).
TEST_F(OnvifProbeTest, XAddrOnOtherHostIsRejected) {
  FakeDevice dev("hikvision", "", false);
  auto r = onvif::probeDevice({dev.url(), kUser, kPass, {}});
  ASSERT_TRUE(r.contains("uri_rejected")) << r.dump();
  bool media2 = false;
  for (const auto& u : r["uri_rejected"]) media2 = media2 || u["kind"] == "xaddr.media2";
  EXPECT_TRUE(media2) << r["uri_rejected"].dump();
  EXPECT_FALSE(r["services"].contains("media2"));
  EXPECT_EQ(r["services"]["device"], dev.url());  // 우리가 닿은 주소는 그대로
  EXPECT_EQ(r["steps"][2]["status"], "failed");
  EXPECT_EQ(r["steps"][2]["error"].get<std::string>().rfind("host_mismatch", 0), 0u);
  for (const auto& p : r["media_profiles"]) EXPECT_EQ(p.value("rtsp_uri", "").find("192.168."), std::string::npos);
}

// R15 장치 지문: 인증 없이 얻은 EPR 이 저장값과 다르면 자격 증명을 하나도 보내지 않고 identity_mismatch 로 멈춘다.
// identity_state=device_mismatch 가 되면 관리자가 확인할 때까지 다시 조사해도 자격 증명을 보내지 않는다.
TEST_F(OnvifProbeTest, ChangedEprGetsNoCredentials) {
  FakeDevice dev("hikvision");
  auto id = addCamera("lobby", dev.url());
  db::CameraRepo(*db_).updateFields(id, {{"endpoint_ref", "urn:uuid:old"}});
  onvif::OnvifManager mgr(*db_, &secrets_);
  mgr.setEprLookup([](const dto::Camera&) { return std::optional<std::string>("urn:uuid:new"); });
  std::vector<dto::Event> events;
  mgr.setEventSink([&](const dto::Event& e) { events.push_back(e); });
  auto audit = auth::AuditLog::open(dir_.path() / "audit.db", std::vector<uint8_t>(32, 0x42), auditOptions());
  mgr.setSecurity(false, audit.get());
  auto r = mgr.probeCamera(id);
  ASSERT_EQ(events.size(), 1u);  // R15 ③: 관리자가 볼 이벤트
  EXPECT_EQ(events[0].type, "camera.identity_mismatch");
  EXPECT_EQ(events[0].camera_id, id);
  EXPECT_EQ(events[0].severity, 3);
  EXPECT_EQ(events[0].data["field"], "endpoint_ref");
  ASSERT_TRUE(r.contains("identity_mismatch")) << r.dump();
  EXPECT_EQ(r["identity_mismatch"]["field"], "endpoint_ref");
  EXPECT_EQ(r["identity_mismatch"]["got"], "urn:uuid:new");
  EXPECT_EQ(dev.credentialRequests(), 0);
  EXPECT_EQ(r["steps"][1]["status"], "failed");
  auto c = camera(id);
  EXPECT_EQ(c.identity_state, "device_mismatch");
  EXPECT_TRUE(c.vendor.empty());  // 바뀐 장치의 결과는 저장하지 않는다
  EXPECT_EQ(c.endpoint_ref, "urn:uuid:old");
  EXPECT_EQ(mgr.probeProgress(id)["error"], "identity_mismatch");
  mgr.probeCamera(id);
  EXPECT_EQ(events.size(), 1u);  // ok 에서 바뀔 때만

  // EPR 이 다시 맞아도 identity_state 가 device_mismatch 인 동안은 계정 없이만 부른다.
  mgr.setEprLookup([](const dto::Camera&) { return std::optional<std::string>("urn:uuid:old"); });
  mgr.probeCamera(id);
  EXPECT_EQ(dev.credentialRequests(), 0);
  EXPECT_GT(dev.requests(), 1);
}

// 인증 뒤 대조: 시리얼이 저장값과 다르면 거기서 멈추고 결과를 저장하지 않는다. 답이 없는 EPR 조회(nullopt)는 대조하지 않는다.
TEST_F(OnvifProbeTest, ChangedSerialStopsProbe) {
  FakeDevice dev("hikvision");
  auto id = addCamera("lobby", dev.url());
  db::CameraRepo(*db_).updateFields(id, {{"endpoint_ref", "urn:uuid:x"}, {"serial", "OTHER-SERIAL"}});
  onvif::OnvifManager mgr(*db_, &secrets_);
  mgr.setEprLookup([](const dto::Camera&) { return std::optional<std::string>(); });
  auto r = mgr.probeCamera(id);
  ASSERT_TRUE(r.contains("identity_mismatch")) << r.dump();
  EXPECT_EQ(r["identity_mismatch"]["field"], "serial");
  EXPECT_EQ(r["steps"][1]["status"], "ok");
  EXPECT_EQ(r["steps"][3]["status"], "failed");  // 미디어 단계는 부르지 않았다
  auto c = camera(id);
  EXPECT_EQ(c.identity_state, "device_mismatch");
  EXPECT_EQ(c.serial, "OTHER-SERIAL");
  EXPECT_TRUE(c.media_profiles.empty());
}

// 정확성 리뷰 J2: GetNetworkInterfaces 가 막혀(사용자 등급 · 일시 오류) MAC 을 못 받아도 저장된 장치 지문을 지우지 않는다 —
// 지우면 그 뒤로 R15 ③ 대조가 조용히 꺼진다.
TEST_F(OnvifProbeTest, EmptyProbeValueKeepsStoredFingerprint) {
  FakeDevice dev("hikvision");
  dev.deny("tds:GetNetworkInterfaces");
  auto id = addCamera("lobby", dev.url());
  db::CameraRepo(*db_).updateFields(id, {{"mac", "00:11:22:33:44:55"}});
  onvif::OnvifManager mgr(*db_, &secrets_);
  auto r = mgr.probeCamera(id);
  ASSERT_FALSE(r.contains("identity_mismatch")) << r.dump();
  auto c = camera(id);
  EXPECT_EQ(c.mac, "00:11:22:33:44:55");
  EXPECT_EQ(c.identity_state, "ok");
}

// 보안 재리뷰 ①(DNS 재바인딩): ONVIF 호출도 이름 host 는 미리 풀어 모든 주소를 검사하고, 그 주소로만 붙는다.
TEST_F(OnvifProbeTest, SoapNameHostResolvedAddressesAreChecked) {
  FakeDevice dev("hikvision");
  const std::string url = "http://localhost:" + std::to_string(dev.port()) + "/onvif/device_service";
  onvif::SoapClient deny(kUser, kPass);
  onvif::SoapSecurity s;
  s.check_address = [](const std::string& ip) -> std::optional<std::string> { return "대역 밖이다: " + ip; };
  deny.setSecurity(s);
  auto r = deny.call(url, "<tds:GetSystemDateAndTime/>", false);
  EXPECT_FALSE(r.ok);
  EXPECT_EQ(r.error.rfind("address_rejected", 0), 0u) << r.error;
  EXPECT_EQ(dev.requests(), 0);

  onvif::SoapClient allow(kUser, kPass);
  s.check_address = [](const std::string&) -> std::optional<std::string> { return std::nullopt; };
  allow.setSecurity(s);
  r = allow.call(url, "<tds:GetSystemDateAndTime/>", false);
  EXPECT_TRUE(r.ok) << r.error;
  EXPECT_EQ(dev.requests(), 1);
}

// 보안 재리뷰 R1: 등록 전 조사(POST /discovery/probe)의 SOAP 호출도 이름을 연결 때 다시 풀어 검사한다 — 라우트의 한 번 검사
// 뒤 이름이 루프백(· 169.254.169.254)으로 바뀐 재바인딩을 흉내: localhost 는 지금 127.0.0.1 로 풀리고 대역 검사는
// 루프백을 늘 거부한다(개발 판 allow_loopback 없음). 장치에 요청이 하나도 가지 않아야 한다.
TEST_F(OnvifProbeTest, RegistrationProbeRechecksNameHostAtConnect) {
  FakeDevice dev("hikvision");
  onvif::CameraScope scope(*db_);
  onvif::OnvifManager mgr(*db_, &secrets_);
  mgr.setCameraScope(&scope);
  const std::string url = "http://localhost:" + std::to_string(dev.port()) + "/onvif/device_service";
  auto r = onvif::probeDevice({url, kUser, kPass, mgr.probeSecurity()});
  EXPECT_EQ(dev.requests(), 0) << r.dump();
  EXPECT_EQ(dev.credentialRequests(), 0);
  EXPECT_NE(r.dump().find("address_rejected"), std::string::npos) << r.dump();
}

// 사용자 결정 U-006: 장치 주소가 카메라 host 밖이면 조사는 계정 없이 하고, 허용 목록(credential_hosts)에 그 호스트가 있으면 싣는다.
TEST_F(OnvifProbeTest, ProbeSendsCredentialsOnlyToAllowlistedOtherHost) {
  FakeDevice dev("hikvision");
  auto id = addCamera("lobby", dev.url());
  db::CameraRepo(*db_).updateFields(id, {{"host", "10.9.9.9"}});  // 장치 주소(127.0.0.1)와 다른 host
  onvif::OnvifManager mgr(*db_, &secrets_);
  mgr.probeCamera(id);
  EXPECT_EQ(dev.credentialRequests(), 0);
  db::CameraRepo(*db_).updateFields(id, {{"credential_hosts", json::array({"127.0.0.1"})}});
  mgr.probeCamera(id);
  EXPECT_GT(dev.credentialRequests(), 0);
}

TEST(OnvifNics, Ipv4CidrAndVendorDefaults) {
  EXPECT_EQ(onvif::ipv4Cidr("192.168.10.37", 24), "192.168.10.0/24");
  EXPECT_EQ(onvif::ipv4Cidr("10.1.2.3", 8), "10.0.0.0/8");
  EXPECT_EQ(onvif::ipv4Cidr("10.1.2.3", 33), "");
  EXPECT_EQ(onvif::ipv4Cidr("fe80::1", 64), "");
  EXPECT_TRUE(onvif::isVendorDefaultCredential("admin", "12345"));
  EXPECT_TRUE(onvif::isVendorDefaultCredential("root", "pass"));
  EXPECT_FALSE(onvif::isVendorDefaultCredential("admin", "Cam3ra!pw"));
  EXPECT_FALSE(onvif::isVendorDefaultCredential("ADMIN", "12345"));
}

// S9-1 읽기: 조사가 카메라 시각 방식(GetSystemDateAndTime DateTimeType)을 capabilities.device.date_time_type 에 싣는다
// (S9-04 시각 권고의 「NTP 없음 · NTP 어긋남」).
TEST_F(OnvifProbeTest, ProbeReadsCameraDateTimeType) {
  FakeDevice hik("hikvision"), axis("axis");
  auto r = onvif::probeDevice({hik.url(), kUser, kPass});
  EXPECT_EQ(r["capabilities"]["device"]["date_time_type"], "Manual") << r["capabilities"].dump();
  r = onvif::probeDevice({axis.url(), kUser, kPass});
  EXPECT_EQ(r["capabilities"]["device"]["date_time_type"], "NTP");
}

// S9-1 쓰기: POST /discovery/ntp — camera.manage 만 · SetNTP(수동 1개, DHCP 끔) → SetSystemDateAndTime(NTP) → 다시 잰
// 오차를 돌려준다. 성공 · 실패 모두 감사. 카메라 응답(Fault 글)은 그대로 내보내지 않고 사유 코드만.
TEST_F(OnvifProbeTest, NtpRouteSetsCameraNtpWithManagePermissionAndAudit) {
  constexpr const char* kAdminPw = "Adm1n!pass";
  constexpr const char* kMonPw = "Mon1tor!pass";
  auth::AuthService auth(*db_, auth::AuthOptions{1000});
  auth.bootstrapAdmin(kAdminPw);
  dto::User mon;
  mon.id = "u-mon";
  mon.username = "monitor1";
  mon.roles = {"role-monitor"};
  db::UserRepo(*db_).put(mon, auth.hashPassword(kMonPw));
  auto audit = auth::AuditLog::open(dir_.path() / "audit.db", std::vector<uint8_t>(32, 0x42), auditOptions());
  onvif::OnvifManager mgr(*db_, &secrets_);
  mgr.setSecurity(false, audit.get());
  FakeDevice hik("hikvision");
  api::ApiServer api(auth);
  onvif::registerRoutes(api, mgr);
  ASSERT_TRUE(api.start("127.0.0.1", nvr::test::allocatePort()));
  auto admin = auth.login("admin", kAdminPw, "127.0.0.1", nullptr);
  auto monitor = auth.login("monitor1", kMonPw, "127.0.0.1", nullptr);
  ASSERT_TRUE(admin && monitor);
  auto post = [&](const std::string& token, const json& body) {
    httplib::Client cli("127.0.0.1", api.port());
    cli.set_read_timeout(60);
    auto r = cli.Post("/api/v1/discovery/ntp", {{"Authorization", "Bearer " + token}}, body.dump(), "application/json");
    return std::make_pair(r ? r->status : 0, r ? json::parse(r->body, nullptr, false) : json());
  };
  const json in{{"host", "127.0.0.1"}, {"port", hik.port()}, {"username", kUser}, {"password", kPass},
                {"ntp_server", "10.0.0.10"}};

  EXPECT_EQ(post(monitor->first, in).first, 403);  // 관제요원 — camera.manage 없음
  EXPECT_TRUE(hik.lastBody("tds:SetNTP").empty());

  auto [st, out] = post(admin->first, in);
  ASSERT_EQ(st, 200) << out.dump();
  EXPECT_EQ(out["ntp_server"], "10.0.0.10");
  // 설정 뒤 카메라가 다시 보고한 값 그대로다(PRD R12.2 "시각을 다시 재어"). 이 가짜 장치는 Set 뒤에도 같은 응답 파일로 답한다.
  EXPECT_EQ(out["date_time_type"],
            onvif::parseDateTimeSettings(onvif_test::sample("hikvision/tds_GetSystemDateAndTime.xml")).type);
  EXPECT_FALSE(out["date_time_type"].get<std::string>().empty());
  EXPECT_TRUE(out["offset_ms"].is_number());
  const std::string ntp = hik.lastBody("tds:SetNTP");
  EXPECT_NE(ntp.find("<tds:FromDHCP>false</tds:FromDHCP>"), std::string::npos) << ntp;
  EXPECT_NE(ntp.find("<tt:Type>IPv4</tt:Type>"), std::string::npos) << ntp;
  EXPECT_NE(ntp.find("<tt:IPv4Address>10.0.0.10</tt:IPv4Address>"), std::string::npos) << ntp;
  const std::string dt = hik.lastBody("tds:SetSystemDateAndTime");
  EXPECT_NE(dt.find("<tds:DateTimeType>NTP</tds:DateTimeType>"), std::string::npos) << dt;

  // 이름도 받는다(DNS) — 반영하는 카메라(dahua 샘플: GetNTP 가 그 이름을 보고)는 200
  FakeDevice dahua("dahua");
  json named = in;
  named["port"] = dahua.port();
  named["ntp_server"] = "ntp.example.org";
  EXPECT_EQ(post(admin->first, named).first, 200);
  EXPECT_NE(dahua.lastBody("tds:SetNTP").find("<tt:DNSname>ntp.example.org</tt:DNSname>"), std::string::npos);
  EXPECT_FALSE(dahua.lastBody("tds:SetSystemDateAndTime").empty());

  // spare 18 — SetNTP 를 Fault 없이 받고 무시하는 카메라(real-66 의 DNS 항목). Set 뒤 GetNTP 로 다시 읽어 다르면
  // 502 camera_failed{reason:"not_applied"} 이고 시각 방식(SetSystemDateAndTime)은 바꾸지 않는다. 값 끝 줄바꿈은 무시한다.
  FakeDevice ignoring("hikvision");  // GetNTP 는 언제나 10.0.0.10
  json ignored = in;
  ignored["port"] = ignoring.port();
  ignored["ntp_server"] = "ntp.example.org";
  auto [ns, nout] = post(admin->first, ignored);
  EXPECT_EQ(ns, 502) << nout.dump();
  EXPECT_EQ(nout["error"]["code"], "camera_failed") << nout.dump();
  EXPECT_EQ(nout["error"]["details"]["reason"], "not_applied") << nout.dump();
  EXPECT_FALSE(ignoring.lastBody("tds:SetNTP").empty());
  EXPECT_TRUE(ignoring.lastBody("tds:SetSystemDateAndTime").empty());
  EXPECT_EQ(out["verified"], true);  // 위 성공은 GetNTP 로 확인했다

  // GetNTP 를 구현하지 않은 카메라(ActionNotSupported) — 확인 못 함: 200 verified:false · 시각 방식은 바꾼다(기능 퇴행 없음)
  FakeDevice no_get("hikvision");
  no_get.unsupport("tds:GetNTP");
  json unverified = in;
  unverified["port"] = no_get.port();
  auto [us, uout] = post(admin->first, unverified);
  EXPECT_EQ(us, 200) << uout.dump();
  EXPECT_EQ(uout["verified"], false) << uout.dump();
  EXPECT_FALSE(no_get.lastBody("tds:SetSystemDateAndTime").empty());

  // 형식이 틀린 주소는 카메라에 보내지 않고 400
  for (const char* bad : {"", "10.0.0.10<x>", "a b", "-bad.example"}) {
    json b = in;
    b["ntp_server"] = bad;
    EXPECT_EQ(post(admin->first, b).first, 400) << bad;
  }

  // 카메라 인증 실패 — 502 camera_failed{reason:"auth"}, 카메라의 Fault 글은 내보내지 않는다
  json wrong = in;
  wrong["password"] = "wrong";
  auto [ws, wout] = post(admin->first, wrong);
  EXPECT_EQ(ws, 502);
  EXPECT_EQ(wout["error"]["code"], "camera_failed") << wout.dump();
  EXPECT_EQ(wout["error"]["details"]["reason"], "auth");
  EXPECT_EQ(wout.dump().find("Sender not Authorized"), std::string::npos) << wout.dump();

  // 지원하지 않는 카메라(axis 샘플에 SetNTP 응답 없음 → ActionNotSupported) — reason rejected
  FakeDevice axis("axis");
  json other = in;
  other["port"] = axis.port();
  auto [rs, rout] = post(admin->first, other);
  EXPECT_EQ(rs, 502);
  EXPECT_EQ(rout["error"]["details"]["reason"], "rejected");
  EXPECT_EQ(rout.dump().find("Optional Action Not Implemented"), std::string::npos) << rout.dump();

  auth::AuditQuery q;
  q.action = "discovery.ntp";
  auto rows = audit->list(q);
  std::multiset<std::string> results;
  size_t unverified_rows = 0;
  for (const auto& r : rows) {
    results.insert(r["result"].get<std::string>() + "/" + (r["reason"].is_string() ? r["reason"].get<std::string>() : ""));
    if (r["result"] == "ok" && r["detail"].is_object() && !r["detail"].value("verified", true)) ++unverified_rows;
  }
  EXPECT_EQ(results, (std::multiset<std::string>{"ok/", "ok/", "ok/", "failed/not_applied", "failed/auth", "failed/rejected"}))
      << rows.dump();
  EXPECT_EQ(unverified_rows, 1u) << rows.dump();  // 감사에도 확인 못 함을 남긴다
  api.stop();
}

// S9-2: POST /discovery/encoder — 조사 화면의 GOP 권고 적용 · 되돌리기(camera.manage). 카메라의 인코더 설정을 읽어 GovLength 만
// 바꿔 그대로 돌려보낸다 — Media2(GetVideoEncoderConfigurations → SetVideoEncoderConfiguration, GovLength 속성) ·
// Media1(GetProfile → SetVideoEncoderConfiguration ForcePersistence, 코덱 하위 GovLength). 응답의 스키마 접두사가 달라도(sch)
// 네임스페이스로 옮긴다. 실패는 502 camera_failed{reason} 만, 성공 · 실패 모두 감사.
TEST_F(OnvifProbeTest, EncoderRouteSetsGovLengthOnMedia2AndMedia1) {
  constexpr const char* kAdminPw = "Adm1n!pass";
  constexpr const char* kMonPw = "Mon1tor!pass";
  auth::AuthService auth(*db_, auth::AuthOptions{1000});
  auth.bootstrapAdmin(kAdminPw);
  dto::User mon;
  mon.id = "u-mon";
  mon.username = "monitor1";
  mon.roles = {"role-monitor"};
  db::UserRepo(*db_).put(mon, auth.hashPassword(kMonPw));
  auto audit = auth::AuditLog::open(dir_.path() / "audit.db", std::vector<uint8_t>(32, 0x42), auditOptions());
  onvif::OnvifManager mgr(*db_, &secrets_);
  mgr.setSecurity(false, audit.get());
  FakeDevice hik("hikvision"), dahua("dahua");
  api::ApiServer api(auth);
  onvif::registerRoutes(api, mgr);
  ASSERT_TRUE(api.start("127.0.0.1", nvr::test::allocatePort()));
  auto admin = auth.login("admin", kAdminPw, "127.0.0.1", nullptr);
  auto monitor = auth.login("monitor1", kMonPw, "127.0.0.1", nullptr);
  ASSERT_TRUE(admin && monitor);
  auto post = [&](const std::string& token, const json& body) {
    httplib::Client cli("127.0.0.1", api.port());
    cli.set_read_timeout(60);
    auto r = cli.Post("/api/v1/discovery/encoder", {{"Authorization", "Bearer " + token}}, body.dump(), "application/json");
    return std::make_pair(r ? r->status : 0, r ? json::parse(r->body, nullptr, false) : json());
  };
  const json in{{"host", "127.0.0.1"}, {"port", hik.port()}, {"username", kUser}, {"password", kPass},
                {"profile", "Profile_1"}, {"gov", 25}};

  // R3.4-1 ① — Set 이 성공하면 그 장치로 등록된 카메라의 rtsp_cache sdp 를 지운다(다음 연결은 DESCRIBE 로 새 SDP).
  // 다른 장치(같은 호스트 · 다른 포트)의 캐시는 그대로다.
  const json cache{{"record", {{"sdp", "v=0"}, {"inband_ps", true}}}, {"live", {{"sdp", "v=0"}}}};
  const auto hik_cam = addCamera("hik", hik.url()), dahua_cam = addCamera("dahua", dahua.url());
  for (const auto& id : {hik_cam, dahua_cam}) db::CameraRepo(*db_).updateFields(id, {{"rtsp_cache", cache}});

  EXPECT_EQ(post(monitor->first, in).first, 403);
  EXPECT_TRUE(hik.lastBody("tr2:SetVideoEncoderConfiguration").empty());

  // Media2 — 프로파일의 인코더 설정을 읽어 GovLength 속성만 바꿔 보낸다
  auto [st, out] = post(admin->first, in);
  ASSERT_EQ(st, 200) << out.dump();
  EXPECT_EQ(out["profile"], "Profile_1");
  EXPECT_EQ(out["gov"], 25);
  EXPECT_NE(hik.lastBody("tr2:GetVideoEncoderConfigurations").find("<tr2:ProfileToken>Profile_1</tr2:ProfileToken>"),
            std::string::npos);
  const std::string set2 = hik.lastBody("tr2:SetVideoEncoderConfiguration");
  EXPECT_NE(set2.find("<tr2:Configuration "), std::string::npos) << set2;
  EXPECT_NE(set2.find("GovLength=\"25\""), std::string::npos) << set2;
  EXPECT_NE(set2.find("token=\"VideoEncoderToken_1\""), std::string::npos) << set2;
  EXPECT_NE(set2.find("<tt:Encoding>H265</tt:Encoding>"), std::string::npos) << set2;  // 나머지는 그대로
  EXPECT_NE(set2.find("<tt:BitrateLimit>4096</tt:BitrateLimit>"), std::string::npos) << set2;
  EXPECT_FALSE(camera(hik_cam).rtsp_cache["record"].contains("sdp"));
  EXPECT_FALSE(camera(hik_cam).rtsp_cache["live"].contains("sdp"));
  EXPECT_EQ(camera(hik_cam).rtsp_cache["record"]["inband_ps"], true);  // sdp 만 지운다
  EXPECT_TRUE(camera(dahua_cam).rtsp_cache["record"].contains("sdp"));

  // Media1(GetServices 에 media2 없음) — 코덱 하위 GovLength 를 바꾸고 ForcePersistence. sch: 접두사는 tt: 로
  json m1 = in;
  m1["port"] = dahua.port();
  m1["profile"] = "MediaProfile00000";
  m1["gov"] = 20;
  auto [s1, o1] = post(admin->first, m1);
  ASSERT_EQ(s1, 200) << o1.dump();
  EXPECT_EQ(o1["gov"], 20);
  const std::string set1 = dahua.lastBody("trt:SetVideoEncoderConfiguration");
  EXPECT_NE(set1.find("<trt:Configuration token=\"00000\">"), std::string::npos) << set1;
  EXPECT_NE(set1.find("<tt:H264><tt:GovLength>20</tt:GovLength><tt:H264Profile>High</tt:H264Profile></tt:H264>"),
            std::string::npos)
      << set1;
  EXPECT_NE(set1.find("<trt:ForcePersistence>true</trt:ForcePersistence>"), std::string::npos) << set1;
  EXPECT_FALSE(camera(dahua_cam).rtsp_cache["record"].contains("sdp"));
  EXPECT_EQ(set1.find("sch:"), std::string::npos) << set1;

  // 값 검사 — 카메라에 보내지 않고 400
  for (const json& bad : {json{{"gov", 0}}, json{{"gov", 1001}}, json{{"gov", "25"}}, json{{"profile", ""}}}) {
    json b = in;
    b.update(bad);
    EXPECT_EQ(post(admin->first, b).first, 400) << bad.dump();
  }

  // 카메라 인증 실패 — 사유 코드만
  json wrong = in;
  wrong["password"] = "wrong";
  auto [ws, wout] = post(admin->first, wrong);
  EXPECT_EQ(ws, 502);
  EXPECT_EQ(wout["error"]["code"], "camera_failed") << wout.dump();
  EXPECT_EQ(wout["error"]["details"]["reason"], "auth");
  EXPECT_EQ(wout.dump().find("Sender not Authorized"), std::string::npos) << wout.dump();

  auth::AuditQuery q;
  q.action = "discovery.encoder";
  auto rows = audit->list(q);
  std::multiset<std::string> results;
  for (const auto& r : rows)
    results.insert(r["result"].get<std::string>() + "/" + (r["reason"].is_string() ? r["reason"].get<std::string>() : ""));
  EXPECT_EQ(results, (std::multiset<std::string>{"ok/", "ok/", "failed/auth"})) << rows.dump();
  api.stop();
}

// U-054 K6(총괄 · PRD 3189 E2E-S9-01) — 조사 결과의 단계마다 걸린 ms(steps[].ms — 부르지 않은 단계는 없음)와 전체 elapsed_ms.
TEST_F(OnvifProbeTest, ProbeStepsCarryMsAndElapsed) {
  FakeDevice dev("hikvision");
  auto id = addCamera("lobby", dev.url());
  onvif::OnvifManager mgr(*db_, &secrets_);
  auto r = mgr.probeCamera(id);
  ASSERT_EQ(r["steps"].size(), 10u);
  int64_t sum = 0;
  for (const auto& s : r["steps"]) {
    ASSERT_TRUE(s.contains("ms") && s["ms"].is_number_integer()) << s.dump();
    EXPECT_GE(s["ms"].get<int64_t>(), 0);
    sum += s["ms"].get<int64_t>();
  }
  ASSERT_TRUE(r["elapsed_ms"].is_number_integer()) << r.dump();
  EXPECT_GE(r["elapsed_ms"].get<int64_t>(), sum);

  FakeDevice bad("dahua");
  auto door = addCamera("door", bad.url(), 80, "wrong-password");
  auto f = mgr.probeCamera(door);
  EXPECT_TRUE(f["steps"][1].contains("ms")) << f["steps"][1].dump();  // 부른 단계(장치)는 ms
  for (int i = 2; i < 10; ++i) EXPECT_FALSE(f["steps"][i].contains("ms")) << "단계 " << i + 1 << " 는 부르지 않았다";
}

// U-054 K6 — 4단계(미디어)에서 녹화 프로파일 RTSP 주소에 자격 증명 없이 DESCRIBE 해 카메라가 내놓는 인증 방식을 본다:
// Digest 가 있으면 rtsp_auth "digest", Basic 뿐이면 "basic" + basic_only true(카메라별로 허용해야 영상을 받는다, R15),
// 인증 없이 받으면 "none", 401 인데 Basic · Digest 가 아닌 방식만 내놓으면 "other"(리뷰 7254 MINOR — 받을 수 없는 인증).
// RTSP 에는 자격 증명을 보내지 않는다(계정 잠금 횟수에 들지 않음). RTSP 에 닿지 못하면 둘 다 없다.
TEST_F(OnvifProbeTest, ProbeReadsRtspAuthWithoutSendingCredentials) {
  onvif::OnvifManager mgr(*db_, &secrets_);
  const std::vector<std::pair<std::vector<std::string>, std::string>> cases = {
      {{"Basic realm=\"cam\""}, "basic"},
      {{"Digest realm=\"cam\", nonce=\"abc\", algorithm=MD5", "Basic realm=\"cam\""}, "digest"},
      {{}, "none"},
      {{"Negotiate"}, "other"},
  };
  for (const auto& [challenges, want] : cases) {
    FakeRtspAuth rtsp(challenges);
    FakeDevice dev("hikvision", rtsp.host());
    auto r = mgr.probeCamera(addCamera("cam-" + want, dev.url()));
    EXPECT_EQ(r["steps"][3]["status"], "ok") << r["steps"][3].dump();
    EXPECT_EQ(r.value("rtsp_auth", ""), want) << r.dump();
    EXPECT_EQ(r.value("basic_only", false), want == "basic") << want;
    EXPECT_GE(rtsp.requests(), 1) << want;
    EXPECT_EQ(rtsp.withAuth(), 0) << want << " — RTSP 에 자격 증명을 보냈다";
  }
  FakeDevice nowhere("hikvision");  // rtsp://127.0.0.1:554 — 닿지 않는다
  auto r = mgr.probeCamera(addCamera("nowhere", nowhere.url()));
  EXPECT_FALSE(r.contains("rtsp_auth")) << r.dump();
  EXPECT_FALSE(r.contains("basic_only")) << r.dump();
}

// U-054 K6 — 등록 카메라가 카메라당 인증 잠금(R3.4-5 — 수집 · PullPoint · GOP 적용이 합쳐 센다) 중이면 조사 결과에 풀리는
// 시각 locked_until(ISO 8601, 서버 현지 시각 + 오프셋)을 싣는다. 잠기지 않았으면 없다.
TEST_F(OnvifProbeTest, ProbeCarriesLockedUntilWhileCameraAuthIsLocked) {
  FakeDevice dev("hikvision");
  auto id = addCamera("locked", dev.url());
  onvif::OnvifManager mgr(*db_, &secrets_);
  EXPECT_FALSE(mgr.probeCamera(id).contains("locked_until"));
  auto& lock = ingest::CameraAuthLock::shared();
  for (int i = 0; i < ingest::kAuthFailLimit; ++i) {
    ASSERT_TRUE(lock.tryBegin(id));
    lock.finish(id, true, 60'000);
  }
  ASSERT_GT(lock.remainingMs(id), 0);
  const int64_t before_us = nvr::nowUs();
  auto r = mgr.probeCamera(id);
  lock.reset(id);
  ASSERT_TRUE(r["locked_until"].is_string()) << r.dump();
  const std::string t = r["locked_until"];
  std::smatch m;
  ASSERT_TRUE(std::regex_match(t, m, std::regex(R"((\d{4})-(\d{2})-(\d{2})T(\d{2}):(\d{2}):(\d{2})([+-])(\d{2}):(\d{2}))"))) << t;
  // 값 단언(리뷰 7254 MINOR): 현지 시각 + 오프셋을 UTC 초로 되돌려 「지금 이후 · 잠금 60초(kAuthLockMs 안쪽) 안」 인지 본다
  auto n = [&](int i) { return std::stoi(m[i].str()); };
  const auto day = std::chrono::sys_days(std::chrono::year(n(1)) / n(2) / n(3));
  const int offset_s = (m[7] == "-" ? -1 : 1) * (n(8) * 3600 + n(9) * 60);
  const int64_t until_s = day.time_since_epoch().count() * 86400LL + n(4) * 3600 + n(5) * 60 + n(6) - offset_s;
  EXPECT_GT(until_s, before_us / 1'000'000) << t;
  EXPECT_LE(until_s, before_us / 1'000'000 + 60 + 1) << t;
  EXPECT_LE(60'000, ingest::kAuthLockMs);
}
