#include <gtest/gtest.h>
#include <httplib.h>
#include <kcrypto/kcrypto.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

#include <pugixml.hpp>

#include "api/api_server.h"
#include "auth/auth.h"
#include "db/repos.h"
#include "nvrcore/encoding.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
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

// 가짜 ONVIF 장치: data/<vendor>/<접두사>_<동작>.xml 로 답하고 요청 수를 센다. GetSystemDateAndTime 말고는
// WS-Security PasswordDigest 를 검사하고(틀리면 Hikvision 처럼 400 NotAuthorized), Created 가 장치 시각(샘플 시각부터
// 흐르는 시계)과 1분 넘게 다르면 거절한다 — time_offset_ms 가 Created 에 반영됐는지 본다.
class FakeDevice {
 public:
  explicit FakeDevice(std::string vendor) : vendor_(std::move(vendor)) {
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
    if (name != "tds:GetSystemDateAndTime") {
      auto tok = env.child("s:Header").child("wsse:Security").child("wsse:UsernameToken");
      auto nonce = nvr::base64Decode(tok.child_value("wsse:Nonce"));
      std::string created = tok.child_value("wsu:Created");
      if (!nonce || std::string(tok.child_value("wsse:Username")) != kUser ||
          onvif::passwordDigest(*nonce, created, kPass) != tok.child_value("wsse:Password"))
        return bad();
      int64_t device_now = clock_base_us_ + (nvr::nowUs() - started_us_);
      if (std::llabs(parseCreated(created) - device_now) > 60'000'000) return bad();
    }
    std::string body = onvif_test::sample(file);
    if (body.empty()) {
      res.status = 500;
      res.set_content(fault("ter:ActionNotSupported", "Optional Action Not Implemented"), "application/soap+xml");
      return;
    }
    res.set_content(body, "application/soap+xml; charset=utf-8");
  }

  std::string vendor_;
  int64_t clock_base_us_ = 0, started_us_ = 0;
  httplib::Server svr_;
  std::thread th_;
  uint16_t port_ = 0;
  std::atomic<int> requests_{0}, wss_{0};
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
  EXPECT_EQ(c.services["media2"], base + "/onvif/Media2");  // 카메라가 알린 192.168.1.64 대신 닿은 주소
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

    // 토큰 없이는 401
    EXPECT_EQ(cli.Get("/api/v1/cameras/" + id + "/probe")->status, 401);
    api.stop();
  }
}
