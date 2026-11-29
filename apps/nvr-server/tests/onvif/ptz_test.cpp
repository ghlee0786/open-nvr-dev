// PTZ 제어 REST(PRD R12.2 `/cameras/{id}/ptz` · R15 「PTZ 제한 · 기록」 · S22 P2): PTZ 권한 · 30초 제어 세션 ·
// ptz_priority 잠김(높은 쪽이 곧바로 가져가고, 같거나 낮으면 409 conflict{controller}) · 허용 프리셋 · 범위를 못 내려보내는
// 카메라의 이동 거부 · 감사 ptz.session · ptz.preset · ptz.limit_violation · 조작 잠금 423. 카메라는 가짜 SOAP 서버다(실 장비 아님).
#include <gtest/gtest.h>
#include <httplib.h>
#include <kcrypto/kcrypto.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <span>
#include <thread>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <vector>

#include "api/api_server.h"
#include "auth/audit_log.h"
#include "auth/auth.h"
#include "auth/permissions.h"
#include "db/repos.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "onvif/onvif_manager.h"
#include "onvif/ptz.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;
namespace dto = nvr::dto;

namespace {

constexpr const char* kAdminPw = "Adm1n!pass";
constexpr const char* kUserPw = "User1!pass";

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

// 가짜 PTZ 서비스 — 받은 동작(tptz:ContinuousMove 등)과 본문을 차례로 남기고 빈 응답으로 답한다. fail 이면 Fault.
class FakePtz {
 public:
  FakePtz() {
    svr_.Post(".*", [this](const httplib::Request& req, httplib::Response& res) {
      std::string op;
      for (const char* name : {"ContinuousMove", "Stop", "GotoPreset", "GotoHomePosition", "GetConfiguration", "SetConfiguration",
                               "GetConfigurationOptions", "GetProfile"})
        if (req.body.find(std::string(":") + name + ">") != std::string::npos) op = name;
      {
        std::lock_guard lk(mu_);
        ops_.push_back({op, req.body});
      }
      if (fail_) {
        res.status = 500;
        res.set_content("<?xml version=\"1.0\"?><env:Envelope xmlns:env=\"http://www.w3.org/2003/05/soap-envelope\"><env:Body>"
                        "<env:Fault><env:Code><env:Value>env:Receiver</env:Value><env:Subcode><env:Value>ter:Action</env:Value><env:Subcode>"
                        "<env:Value>" + fault_subcode + "</env:Value></env:Subcode></env:Subcode></env:Code><env:Reason><env:Text>busy</env:Text>"
                        "</env:Reason></env:Fault></env:Body></env:Envelope>",
                        "application/soap+xml");
        return;
      }
      std::string inner, pre = "tptz";
      {
        std::lock_guard lk(mu_);
        // 요청한 설정 token(GetConfiguration · GetConfigurationOptions)
        auto tok = [&] {
          for (const char* t : {"<tptz:PTZConfigurationToken>", "<tptz:ConfigurationToken>"})
            if (auto i = req.body.find(t); i != std::string::npos) {
              i += std::string(t).size();
              return req.body.substr(i, req.body.find('<', i) - i);
            }
          return std::string();
        };
        if (op == "GetProfile") {
          pre = "trt";
          inner = "<trt:Profile token=\"prof1\"><tt:Name>prof1</tt:Name>" +
                  (profile_ptz.empty() ? std::string() : "<tt:PTZConfiguration token=\"" + profile_ptz + "\"/>") + "</trt:Profile>";
        } else if (op == "GetConfiguration") {
          const std::string t = tok();
          inner = "<tptz:PTZConfiguration token=\"" + t + "\" MoveRamp=\"2\"><tt:Name>" + t +
                  "</tt:Name><tt:UseCount>2</tt:UseCount><tt:NodeToken>PTZNode_1</tt:NodeToken>"
                  "<tt:DefaultAbsolutePantTiltPositionSpace>http://www.onvif.org/ver10/tptz/PanTiltSpaces/PositionGenericSpace"
                  "</tt:DefaultAbsolutePantTiltPositionSpace>"
                  "<tt:DefaultPTZSpeed><tt:PanTilt x=\"0.7\" y=\"0.7\"/><tt:Zoom x=\"0.4\"/></tt:DefaultPTZSpeed>"
                  "<tt:DefaultPTZTimeout>PT7S</tt:DefaultPTZTimeout>"
                  "<tt:PanTiltLimits><tt:Range><tt:URI>http://www.onvif.org/ver10/tptz/PanTiltSpaces/PositionGenericSpace</tt:URI>"
                  "<tt:XRange><tt:Min>-1</tt:Min><tt:Max>1</tt:Max></tt:XRange><tt:YRange><tt:Min>-1</tt:Min><tt:Max>1</tt:Max>"
                  "</tt:YRange></tt:Range></tt:PanTiltLimits>"
                  "<tt:ZoomLimits><tt:Range><tt:URI>http://www.onvif.org/ver10/tptz/ZoomSpaces/PositionGenericSpace</tt:URI>"
                  "<tt:XRange><tt:Min>0</tt:Min><tt:Max>0.8</tt:Max></tt:XRange></tt:Range></tt:ZoomLimits></tptz:PTZConfiguration>";
        } else if (op == "GetConfigurationOptions") {
          inner = "<tptz:PTZConfigurationOptions><tt:Spaces><tt:AbsolutePanTiltPositionSpace><tt:URI>"
                  "http://www.onvif.org/ver10/tptz/PanTiltSpaces/PositionGenericSpace</tt:URI><tt:XRange><tt:Min>-1</tt:Min>"
                  "<tt:Max>1</tt:Max></tt:XRange><tt:YRange><tt:Min>-1</tt:Min><tt:Max>1</tt:Max></tt:YRange>"
                  "</tt:AbsolutePanTiltPositionSpace>" +
                  (degrees ? "<tt:AbsolutePanTiltPositionSpace><tt:URI>"
                             "http://www.onvif.org/ver10/tptz/PanTiltSpaces/SphericalPositionSpaceDegrees</tt:URI>"
                             "<tt:XRange><tt:Min>-180</tt:Min><tt:Max>180</tt:Max></tt:XRange><tt:YRange><tt:Min>" +
                                 tilt_lo + "</tt:Min><tt:Max>" + tilt_hi + "</tt:Max></tt:YRange></tt:AbsolutePanTiltPositionSpace>"
                           : std::string()) +
                  "</tt:Spaces></tptz:PTZConfigurationOptions>";
        }
      }
      res.set_content("<?xml version=\"1.0\"?><env:Envelope xmlns:env=\"http://www.w3.org/2003/05/soap-envelope\" "
                      "xmlns:tptz=\"http://www.onvif.org/ver20/ptz/wsdl\" xmlns:trt=\"http://www.onvif.org/ver10/media/wsdl\" "
                      "xmlns:tt=\"http://www.onvif.org/ver10/schema\"><env:Body><" + pre + ":" + op + "Response>" + inner + "</" +
                          pre + ":" + op + "Response></env:Body></env:Envelope>",
                      "application/soap+xml");
    });
    port_ = nvr::test::allocatePort();
    th_ = std::thread([this] { svr_.listen("127.0.0.1", port_); });
    svr_.wait_until_ready();
  }
  ~FakePtz() {
    svr_.stop();
    th_.join();
  }
  std::string url() const { return "http://127.0.0.1:" + std::to_string(port_) + "/onvif/ptz_service"; }
  size_t count() {
    std::lock_guard lk(mu_);
    return ops_.size();
  }
  std::pair<std::string, std::string> last() {
    std::lock_guard lk(mu_);
    return ops_.empty() ? std::pair<std::string, std::string>{} : ops_.back();
  }
  // 그 동작을 받은 횟수 · 마지막 본문
  size_t countOf(const std::string& op) {
    std::lock_guard lk(mu_);
    return static_cast<size_t>(std::count_if(ops_.begin(), ops_.end(), [&](const auto& o) { return o.first == op; }));
  }
  std::string bodyOf(const std::string& op) {
    std::lock_guard lk(mu_);
    for (auto it = ops_.rbegin(); it != ops_.rend(); ++it)
      if (it->first == op) return it->second;
    return {};
  }
  std::atomic<bool> fail_{false};
  std::string fault_subcode = "ter:NoPTZProfile";  // fail_ 때 Fault 의 안쪽 Subcode(요청이 없을 때 바꾼다)
  // 장치 설정(요청이 없을 때 바꾼다): 녹화 프로파일에 묶인 PTZ 설정 token(비면 묶이지 않음) · 도 단위 공간을 알리는지 · 그 틸트 범위
  std::string profile_ptz = "PTZConfig_1";
  bool degrees = true;
  std::string tilt_lo = "-90", tilt_hi = "90";

 private:
  httplib::Server svr_;
  uint16_t port_ = 0;
  std::thread th_;
  std::mutex mu_;
  std::vector<std::pair<std::string, std::string>> ops_;
};

class PtzTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    db_ = db::Database::open(dir_.path() / "nvr.db");
    auth_ = std::make_unique<auth::AuthService>(*db_, auth::AuthOptions{1000});
    auth_->bootstrapAdmin(kAdminPw);
    auth::AuditOptions ao;
    ao.node_id = "node-1";
    ao.background = false;
    audit_ = auth::AuditLog::open(dir_.path() / "audit.db", std::vector<uint8_t>(32, 0x42), ao);
    mgr_ = std::make_unique<onvif::OnvifManager>(*db_, &secrets_);
    mgr_->setSecurity(false, audit_.get());
    perms_ = std::make_unique<auth::PermissionEvaluator>(*db_);
    role("role-chief", "상황실장", nvr::perm::ALL, 80);
    role("role-viewer", "보기만", nvr::perm::LIVE, 50);
    api_ = std::make_unique<api::ApiServer>(*auth_);
    onvif::PtzOptions o;
    o.now_us = [this] { return clock_.load(); };
    o.active = [this] { return active_.load(); };
    ptz_ctl_ = onvif::registerPtzRoutes(*api_, *mgr_, *perms_, o);
    ASSERT_TRUE(api_->start("127.0.0.1", nvr::test::allocatePort()));
    cam_ = addCamera(ptz_.url());
  }

  void role(const std::string& id, const std::string& name, uint32_t allow, int priority) {
    dto::RoleProfile r;
    r.id = id;
    r.name = name;
    r.camera_rules = {{"all", "", allow, 0}};
    r.ptz_priority = priority;
    db::RoleRepo(*db_).put(r);
  }
  std::string user(const std::string& name, const std::string& role_id) { return user(name, std::vector<std::string>{role_id}); }
  std::string user(const std::string& name, const std::vector<std::string>& roles) {
    dto::User u;
    u.id = "u-" + name;
    u.username = name;
    u.roles = roles;
    db::UserRepo(*db_).put(u, auth_->hashPassword(kUserPw));
    auto s = auth_->login(name, kUserPw, "127.0.0.1", nullptr);
    EXPECT_TRUE(s);
    return s ? s->first : "";
  }
  std::string admin() {
    auto s = auth_->login("admin", kAdminPw, "127.0.0.1", nullptr);
    return s ? s->first : "";
  }
  std::string addCamera(const std::string& ptz_url) {
    dto::Camera c;
    c.id = nvr::Uuid::generate().str();
    c.name = "PTZ 정문";
    c.host = "127.0.0.1";
    c.username = "onvif";
    c.record_profile = "prof1";
    if (!ptz_url.empty()) {
      c.services = {{"ptz", ptz_url}};
      c.capabilities = {{"ptz", {{"supported", true},
                                 {"presets", json::array({json{{"token", "1"}, {"name", "정문"}},
                                                          json{{"token", "2"}, {"name", "주차장"}}})}}}};
    }
    const std::string pw = "Cam3ra!pw";
    std::span<const uint8_t> plain(reinterpret_cast<const uint8_t*>(pw.data()), pw.size());
    db::CameraRepo(*db_).put(c, secrets_.seal("nvr-cred|" + c.id, plain));
    return c.id;
  }
  struct Reply {
    int status = 0;
    json body;
    std::string code() const { return body.is_object() && body.contains("error") ? body["error"].value("code", "") : ""; }
  };
  Reply call(const std::string& method, const std::string& token, const json& in = nullptr, const std::string& cam = {}) {
    httplib::Client cli("127.0.0.1", api_->port());
    cli.set_read_timeout(30);
    const std::string path = "/api/v1/cameras/" + (cam.empty() ? cam_ : cam) + "/ptz";
    httplib::Headers h{{"Authorization", "Bearer " + token}};
    auto r = method == "GET" ? cli.Get(path, h) : cli.Post(path, h, in.dump(), "application/json");
    return {r ? r->status : 0, r ? json::parse(r->body, nullptr, false) : json()};
  }
  std::vector<json> audits(const std::string& action) {
    auth::AuditQuery q;
    q.action = action;
    std::vector<json> out;
    for (auto r : audit_->list(q)) {
      if (r["detail"].is_string()) r["detail"] = json::parse(r["detail"].get<std::string>(), nullptr, false);
      out.push_back(r);
    }
    return out;
  }
  void setLimits(const json& limits) { db::CameraRepo(*db_).updateFields(cam_, {{"ptz_limits", limits}}); }

  std::atomic<int64_t> clock_{1'000'000'000'000};
  std::atomic<bool> active_{true};
  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::AuthService> auth_;
  std::unique_ptr<auth::AuditLog> audit_;
  std::unique_ptr<onvif::OnvifManager> mgr_;
  std::unique_ptr<auth::PermissionEvaluator> perms_;
  std::unique_ptr<api::ApiServer> api_;
  std::shared_ptr<onvif::PtzControl> ptz_ctl_;
  FakeSecretBox secrets_;
  FakePtz ptz_;
  std::string cam_;
};

}  // namespace

TEST_F(PtzTest, PermissionCapabilitiesAndPresets) {
  EXPECT_EQ(call("GET", user("viewer1", "role-viewer")).status, 403);  // PTZ 비트 없음
  const auto op = user("operator1", "role-operator");
  auto g = call("GET", op);
  ASSERT_EQ(g.status, 200) << g.body.dump();
  EXPECT_EQ(g.body["supported"], true);
  EXPECT_EQ(g.body["presets"].size(), 2u);
  EXPECT_TRUE(g.body["controller"].is_null());
  EXPECT_EQ(g.body["locked"], false);
  EXPECT_EQ(call("GET", op, nullptr, "no-such-camera").status, 404);

  // 허용 프리셋만 보이고, 밖의 프리셋 이동은 403 · 감사 ptz.limit_violation(카메라에 보내지 않음)
  setLimits({{"pan", {-180, 180}}, {"tilt", {-90, 90}}, {"home_return_s", 0}, {"presets", json::array({"1"})}});
  EXPECT_EQ(call("GET", op).body["presets"], json::parse(R"([{"token":"1","name":"정문"}])"));
  auto denied = call("POST", op, {{"action", "preset"}, {"preset", "2"}});
  EXPECT_EQ(denied.status, 403);
  EXPECT_EQ(denied.body["error"]["details"]["reason"], "preset_not_allowed");
  EXPECT_EQ(ptz_.count(), 0u);
  ASSERT_EQ(audits("ptz.limit_violation").size(), 1u);
  EXPECT_EQ(audits("ptz.limit_violation")[0]["result"], "denied");
  auto ok = call("POST", op, {{"action", "preset"}, {"preset", "1"}});
  ASSERT_EQ(ok.status, 200) << ok.body.dump();
  EXPECT_EQ(ptz_.last().first, "GotoPreset");
  EXPECT_NE(ptz_.last().second.find("<tptz:PresetToken>1</tptz:PresetToken>"), std::string::npos);
  EXPECT_NE(ptz_.last().second.find("<tptz:ProfileToken>prof1</tptz:ProfileToken>"), std::string::npos);
  ASSERT_EQ(audits("ptz.preset").size(), 1u);
  EXPECT_EQ(audits("ptz.preset")[0]["detail"]["preset"], "1");

  // 범위를 제한했는데 카메라에 내려보내지 못하면(P3 전) 프리셋 · 홈 · 멈춤만 — 이동 · 줌은 403 move_not_allowed
  setLimits({{"pan", {-90, 90}}, {"tilt", {-90, 90}}, {"home_return_s", 0}, {"presets", nullptr}});
  const size_t before = ptz_.count();
  for (const json& in : {json{{"action", "move"}, {"pan", 0.5}}, json{{"action", "zoom"}, {"zoom", 0.5}}}) {
    auto x = call("POST", op, in);
    EXPECT_EQ(x.status, 403) << in.dump();
    EXPECT_EQ(x.body["error"]["details"]["reason"], "move_not_allowed");
  }
  EXPECT_EQ(ptz_.count(), before);
  // 리뷰2 M2 — 범위 제한 · 프리셋 좁힘 카메라에서 카메라 자체 홈(GotoHomePosition)은 허용 밖 자리일 수 있다: home_preset 이
  // 있으면 그 프리셋으로, 없으면 403 home_not_allowed(+ 감사). 멈춤은 움직임을 만들지 않아 받는다.
  auto home = call("POST", op, {{"action", "home"}});
  EXPECT_EQ(home.status, 403);
  EXPECT_EQ(home.body["error"]["details"]["reason"], "home_not_allowed");
  EXPECT_EQ(ptz_.count(), before);
  EXPECT_EQ(audits("ptz.limit_violation").size(), 4u);  // 프리셋 · 이동 · 줌 · 홈
  setLimits({{"pan", {-180, 180}}, {"tilt", {-90, 90}}, {"home_return_s", 0}, {"presets", json::array({"1"})}});
  EXPECT_EQ(call("POST", op, {{"action", "home"}}).status, 403);  // 프리셋만 좁혀도
  setLimits({{"pan", {-90, 90}}, {"tilt", {-90, 90}}, {"home_return_s", 0}, {"presets", json::array({"1"})}, {"home_preset", "2"}});
  ASSERT_EQ(call("POST", op, {{"action", "home"}}).status, 200);  // 관리자가 정한 홈 프리셋 — 허용 목록과 상관없이
  EXPECT_EQ(ptz_.last().first, "GotoPreset");
  EXPECT_NE(ptz_.last().second.find("<tptz:PresetToken>2</tptz:PresetToken>"), std::string::npos);
  setLimits(nullptr);  // 제한 없음 — 카메라 홈
  ASSERT_EQ(call("POST", op, {{"action", "home"}}).status, 200);
  EXPECT_EQ(ptz_.last().first, "GotoHomePosition");
  EXPECT_EQ(call("POST", op, {{"action", "stop"}}).status, 200);
  EXPECT_EQ(ptz_.last().first, "Stop");
}

TEST_F(PtzTest, PrioritySessionAndConflict) {
  const auto op = user("operator1", "role-operator");  // 우선순위 50
  const auto chief = user("chief1", "role-chief");     // 80
  const auto adm = admin();                            // 50
  auto mv = call("POST", op, {{"action", "move"}, {"pan", 0.5}, {"tilt", -0.25}});
  ASSERT_EQ(mv.status, 200) << mv.body.dump();
  EXPECT_EQ(ptz_.last().first, "ContinuousMove");
  EXPECT_NE(ptz_.last().second.find("x=\"0.500\" y=\"-0.250\""), std::string::npos) << ptz_.last().second;
  ASSERT_EQ(audits("ptz.session").size(), 1u);  // 제어 시작
  EXPECT_EQ(audits("ptz.session")[0]["username"], "operator1");

  // 제어자 표시 — 같은 우선순위(admin 50)는 잠김, 높은 쪽(chief 80)은 안 잠김
  auto seen = call("GET", adm);
  EXPECT_EQ(seen.body["controller"], json({{"user", "operator1"}, {"priority", 50}}));
  EXPECT_EQ(seen.body["locked"], true);
  EXPECT_EQ(call("GET", chief).body["locked"], false);

  // 같은 우선순위는 먼저 쥔 쪽 — 409 conflict{controller}, 카메라에 보내지 않고 감사 denied
  const size_t sent = ptz_.count();
  auto busy = call("POST", adm, {{"action", "move"}, {"pan", 0.1}});
  EXPECT_EQ(busy.status, 409);
  EXPECT_EQ(busy.code(), "conflict");
  EXPECT_EQ(busy.body["error"]["details"]["controller"]["user"], "operator1");
  EXPECT_EQ(ptz_.count(), sent);
  // 높은 우선순위는 곧바로 가져간다
  ASSERT_EQ(call("POST", chief, {{"action", "stop"}}).status, 200);
  EXPECT_EQ(call("POST", op, {{"action", "move"}, {"pan", 0.1}}).status, 409);
  bool preempted = false;
  for (const auto& r : audits("ptz.session"))
    if (r["username"] == "chief1" && r["detail"].value("preempted", "") == "operator1") preempted = true;
  EXPECT_TRUE(preempted);
  bool denied = false;
  for (const auto& r : audits("ptz.session")) denied = denied || r["result"] == "denied";
  EXPECT_TRUE(denied);

  // 마지막 조작 뒤 30초가 지나면 놓는다 — 낮은 쪽도 다시 잡는다
  clock_ += 29'000'000;
  EXPECT_EQ(call("POST", op, {{"action", "stop"}}).status, 409);
  clock_ += 2'000'000;
  EXPECT_EQ(call("POST", op, {{"action", "zoom"}, {"zoom", -1}}).status, 200);
  EXPECT_NE(ptz_.last().second.find("<tt:Zoom x=\"-1.000\"/>"), std::string::npos) << ptz_.last().second;

  // 세션 끝 감사(설계 표 「제어 시작 · 끝」) — 빼앗긴 쪽(preempted) · 30초 지나 놓은 쪽(timeout)
  auto ended = [&](const std::string& who, const std::string& why) {
    for (const auto& r : audits("ptz.session"))
      if (r["username"] == who && r["detail"].value("event", "") == "end" && r["detail"].value("reason", "") == why) return true;
    return false;
  };
  EXPECT_TRUE(ended("operator1", "preempted"));
  EXPECT_TRUE(ended("chief1", "timeout"));
}

// 리뷰2 M1 — 우선순위는 그 카메라에 PTZ 를 준 프로파일만 센다(R8.3 재생 하한과 같은 결합). PTZ 를 주지 않는 높은 프로파일
// (보기만 · 90)을 함께 가진 사용자는 낮은 PTZ 프로파일(30)의 값이라 중간(chief 80)을 가져가지 못한다.
TEST_F(PtzTest, PriorityCountsOnlyProfilesGrantingPtzOnThatCamera) {
  role("role-low-ptz", "정문 관제", nvr::perm::LIVE | nvr::perm::PTZ, 30);
  role("role-high-live", "비상 지휘", nvr::perm::LIVE, 90);
  const auto chief = user("chief1", "role-chief");  // 80
  const auto both = user("dual1", std::vector<std::string>{"role-low-ptz", "role-high-live"});
  ASSERT_EQ(call("POST", chief, {{"action", "stop"}}).status, 200);
  EXPECT_EQ(call("GET", both).body["locked"], true);
  auto x = call("POST", both, {{"action", "stop"}});
  EXPECT_EQ(x.status, 409);
  EXPECT_EQ(x.body["error"]["details"]["controller"]["user"], "chief1");
  clock_ += 31'000'000;  // chief 가 놓은 뒤에는 30 으로 잡는다
  ASSERT_EQ(call("POST", both, {{"action", "stop"}}).status, 200);
  EXPECT_EQ(call("GET", chief).body["controller"], json({{"user", "dual1"}, {"priority", 30}}));
}

TEST_F(PtzTest, BadRequestsUnsupportedCameraFailureAndOperationLock) {
  const auto op = user("operator1", "role-operator");
  for (const json& in : {json{{"action", "spin"}}, json{{"action", "move"}, {"pan", 2}}, json{{"action", "move"}, {"tilt", "x"}},
                         json{{"action", "zoom"}, {"zoom", -1.5}}, json{{"action", "preset"}}, json{{"action", "preset"}, {"preset", ""}}}) {
    auto x = call("POST", op, in);
    EXPECT_EQ(x.status, 400) << in.dump();
    EXPECT_EQ(x.code(), "bad_request") << in.dump();
  }
  EXPECT_EQ(ptz_.count(), 0u);

  const auto plain = addCamera("");  // PTZ 서비스 없는 카메라
  EXPECT_EQ(call("GET", op, nullptr, plain).body["supported"], false);
  auto un = call("POST", op, {{"action", "stop"}}, plain);
  EXPECT_EQ(un.status, 400);
  EXPECT_EQ(un.code(), "unsupported");

  ptz_.fail_ = true;  // 카메라 Fault → 502 camera_failed(카메라 글은 내보내지 않음)
  auto bad = call("POST", op, {{"action", "stop"}});
  EXPECT_EQ(bad.status, 502);
  EXPECT_EQ(bad.code(), "camera_failed");
  EXPECT_EQ(bad.body.dump().find("busy"), std::string::npos);
  ptz_.fail_ = false;

  // 조작 잠금(관제석) 세션은 PTZ 를 못 한다(423) — 조회는 된다
  auto pol = auth_->policy();
  pol.lock_mode = "operation";
  auth_->setPolicy(pol);
  const auto locked = user("operator2", "role-operator");
  ASSERT_TRUE(auth_->lock(locked));
  EXPECT_EQ(call("POST", locked, {{"action", "stop"}}).status, 423);
  EXPECT_EQ(call("GET", locked).status, 200);
}

// U-046 실카메라 PTZ(총괄 23:46): real-66 에서 이동 · 멈춤이 502 camera_failed 였는데 서버 로그에 아무것도 없어 까닭을 몰랐다 —
// 카메라 서비스 SOAP 이 실패하면 서버 로그에 한 줄(onvif.call_failed: 카메라 · 서비스 · 동작 · 까닭 · HTTP 상태 · Fault code/subcode/
// reason). 응답에는 여전히 카메라 글을 내보내지 않는다.
TEST_F(PtzTest, CameraFailureIsLoggedWithFaultDetail) {
  nvr::log::init(dir_.path(), "info", "ptz.jsonl");
  auto lines = [&] {
    nvr::log::get()->flush();
    std::ifstream in(dir_.path() / "ptz.jsonl");
    std::vector<json> out;
    for (std::string l; std::getline(in, l);)
      if (auto j = json::parse(l, nullptr, false); j.is_object() && j.value("event", "") == "onvif.call_failed") out.push_back(j);
    return out;
  };
  const auto op = user("operator1", "role-operator");
  ASSERT_EQ(call("POST", op, {{"action", "move"}, {"pan", 0.5}}).status, 200);
  EXPECT_TRUE(lines().empty());  // 성공은 남기지 않는다

  ptz_.fail_ = true;
  auto bad = call("POST", op, {{"action", "move"}, {"pan", 0.5}});
  EXPECT_EQ(bad.status, 502);
  EXPECT_EQ(bad.body.dump().find("busy"), std::string::npos);
  auto got = lines();
  ASSERT_EQ(got.size(), 1u);
  EXPECT_EQ(got[0]["level"], "warn");
  EXPECT_EQ(got[0]["camera_id"], cam_);
  EXPECT_EQ(got[0]["service"], "ptz");
  EXPECT_EQ(got[0]["op"], "ContinuousMove");
  EXPECT_EQ(got[0]["reason"], "fault");
  EXPECT_EQ(got[0]["http_status"], 500);
  EXPECT_EQ(got[0]["fault_code"], "env:Receiver");
  EXPECT_EQ(got[0]["fault_subcode"], "ter:NoPTZProfile");
  EXPECT_EQ(got[0]["fault_reason"], "busy");
  ASSERT_EQ(call("POST", op, {{"action", "stop"}}).status, 502);
  ASSERT_EQ(lines().size(), 2u);
  EXPECT_EQ(lines()[1]["op"], "Stop");
  ptz_.fail_ = false;

  // 닿지 않는 카메라 — 까닭 unreachable · HTTP 상태 0 · 연결 오류 글
  const auto gone = addCamera("http://127.0.0.1:" + std::to_string(nvr::test::allocatePort()) + "/onvif/ptz_service");
  EXPECT_EQ(call("POST", op, {{"action", "stop"}}, gone).status, 502);
  got = lines();
  ASSERT_EQ(got.size(), 3u);
  EXPECT_EQ(got[2]["camera_id"], gone);
  EXPECT_EQ(got[2]["reason"], "unreachable");
  EXPECT_EQ(got[2]["http_status"], 0);
  EXPECT_FALSE(got[2].value("error", "").empty());
  nvr::log::get()->flush();
  nvr::log::get()->sinks().clear();
}

// U-046 실카메라 PTZ ③(총괄 00:19 · 00:20): real-66 은 홈 위치가 정해지지 않아 GotoHomePosition 을 400 Fault
// SOAP-ENV:Sender / ter:NoHomePosition 으로 거절했다 — 일반 fault 와 갈라 502 camera_failed{reason:no_home_position}
// (상태 · 코드는 그대로, 클라가 「홈 위치가 설정돼 있지 않다」 를 띄운다). 다른 Fault 는 그대로 fault.
TEST_F(PtzTest, NoHomePositionFaultIsTold) {
  const auto op = user("operator1", "role-operator");
  ptz_.fault_subcode = "ter:NoHomePosition";
  ptz_.fail_ = true;
  auto home = call("POST", op, {{"action", "home"}});
  EXPECT_EQ(home.status, 502);
  EXPECT_EQ(home.code(), "camera_failed");
  EXPECT_EQ(home.body["error"]["details"]["reason"], "no_home_position") << home.body.dump();
  EXPECT_EQ(ptz_.last().first, "GotoHomePosition");
  ptz_.fail_ = false;
  ptz_.fault_subcode = "ter:NoPTZProfile";
  ptz_.fail_ = true;
  auto other = call("POST", op, {{"action", "home"}});
  EXPECT_EQ(other.status, 502);
  EXPECT_EQ(other.body["error"]["details"]["reason"], "fault");
  ptz_.fail_ = false;
}

// S22 P3a — 홈 복귀: 마지막 조작 뒤 ptz_limits.home_return_s 가 지나면 한 번 홈으로 보낸다. home_preset 이 있으면
// GotoPreset(그 프리셋), 없으면 제한 없는 카메라만 GotoHomePosition(범위 · 프리셋을 좁힌 카메라는 보내지 않는다 — 리뷰2 M2 와
// 같은 규칙). 0 이면 안 함. 감사 ptz.preset{home_return:true}(시스템). 서버는 1초마다 returnHome 을 부른다.
TEST_F(PtzTest, HomeReturnAfterIdle) {
  const auto op = user("operator1", "role-operator");
  setLimits({{"pan", {-90, 90}}, {"tilt", {-90, 90}}, {"home_return_s", 120}, {"presets", nullptr}, {"home_preset", "1"}});
  ASSERT_EQ(call("POST", op, {{"action", "preset"}, {"preset", "2"}}).status, 200);
  const size_t after_op = ptz_.count();
  clock_ += 119'000'000;
  ptz_ctl_->returnHome();
  EXPECT_EQ(ptz_.count(), after_op);  // 아직
  clock_ += 1'000'000;
  ptz_ctl_->returnHome();
  ASSERT_EQ(ptz_.count(), after_op + 1);
  EXPECT_EQ(ptz_.last().first, "GotoPreset");
  EXPECT_NE(ptz_.last().second.find("<tptz:PresetToken>1</tptz:PresetToken>"), std::string::npos);
  bool audited = false;
  for (const auto& r : audits("ptz.preset")) audited = audited || r["detail"].value("home_return", false);
  EXPECT_TRUE(audited);
  clock_ += 600'000'000;
  ptz_ctl_->returnHome();
  EXPECT_EQ(ptz_.count(), after_op + 1);  // 조작마다 한 번

  // 제한 없는 카메라 · home_preset 없음 → 카메라 홈
  setLimits({{"pan", {-180, 180}}, {"tilt", {-90, 90}}, {"home_return_s", 10}, {"presets", nullptr}});
  ASSERT_EQ(call("POST", op, {{"action", "stop"}}).status, 200);
  clock_ += 10'000'000;
  ptz_ctl_->returnHome();
  EXPECT_EQ(ptz_.last().first, "GotoHomePosition");

  // 범위 제한 · home_preset 없음 → 보내지 않는다 · 0(안 함) → 보내지 않는다
  for (const json& lim : {json{{"pan", {-90, 90}}, {"tilt", {-90, 90}}, {"home_return_s", 10}, {"presets", nullptr}},
                          json{{"pan", {-180, 180}}, {"tilt", {-90, 90}}, {"home_return_s", 0}, {"presets", nullptr}}}) {
    setLimits(lim);
    ASSERT_EQ(call("POST", op, {{"action", "stop"}}).status, 200);
    const size_t n = ptz_.count();
    clock_ += 3600'000'000;
    ptz_ctl_->returnHome();
    EXPECT_EQ(ptz_.count(), n) << lim.dump();
  }
}

// P3a 재리뷰2 MINOR — 전환으로 Standby 가 된 옛 Active 가 홈 명령을 보내 새 Active 의 조작자를 끊지 않게: 홈 복귀는 Active
// 일 때만 돌고, Active 를 벗어나면 조작 표를 비운다(다시 Active 가 되어도 옛 조작으로 홈을 보내지 않는다).
TEST_F(PtzTest, HomeReturnOnlyWhileActive) {
  const auto op = user("operator1", "role-operator");
  setLimits({{"pan", {-180, 180}}, {"tilt", {-90, 90}}, {"home_return_s", 10}, {"presets", nullptr}});
  ASSERT_EQ(call("POST", op, {{"action", "stop"}}).status, 200);
  const size_t n = ptz_.count();
  active_ = false;
  clock_ += 60'000'000;
  ptz_ctl_->returnHome();
  EXPECT_EQ(ptz_.count(), n);  // Standby — 보내지 않는다
  active_ = true;
  ptz_ctl_->returnHome();
  EXPECT_EQ(ptz_.count(), n);  // 표를 비웠다 — 옛 조작으로 보내지 않는다
}

// S22 P3b — 범위 내려보내기(리뷰 t17t F1 · F2): 범위를 제한한 카메라에 이동 · 줌이 오면, 아직 그 범위를 내려보내지 않았을 때 먼저
// ① 녹화 프로파일(GetProfile)에 묶인 PTZ 설정 token ② GetConfigurationOptions 의 도 단위 공간(SphericalPositionSpaceDegrees)과
// 그 범위 ③ GetConfiguration 으로 받은 설정을 그대로 두고 PanTiltLimits 만 그 공간 · 범위(도, 카메라 범위로 자름)로 바꿔
// SetConfiguration(ForcePersistence)을 보내고, 성공하면 capabilities.ptz.limits_applied 에 남겨 이동을 받는다. 범위가 바뀌면 다시.
// 프로파일에 묶인 설정 · 도 단위 공간을 모르면 보내지 않고 403(프리셋 · 멈춤만). 실패하면 403 · limits_applied 지움.
class PtzPushTest : public PtzTest {
 protected:
  void prepare() {
    db::CameraRepo(*db_).updateFields(
        cam_, {{"services", {{"ptz", ptz_.url()}, {"media", ptz_.url()}}},
               {"capabilities", {{"ptz", {{"supported", true},
                                          {"configurations", json::array({json{{"token", "PTZConfig_1"}}, json{{"token", "PTZConfig_2"}}})},
                                          {"presets", json::array()}}}}}});
  }
};

TEST_F(PtzPushTest, RangeIsPushedToCameraThenMoveAllowed) {
  prepare();
  const auto op = user("operator1", "role-operator");
  setLimits({{"pan", {-90, 90}}, {"tilt", {-45, 45}}, {"home_return_s", 0}, {"presets", nullptr}});
  auto mv = call("POST", op, {{"action", "move"}, {"pan", 0.5}});
  ASSERT_EQ(mv.status, 200) << mv.body.dump();
  EXPECT_EQ(ptz_.last().first, "ContinuousMove");
  ASSERT_EQ(ptz_.countOf("SetConfiguration"), 1u);
  const std::string set = ptz_.bodyOf("SetConfiguration");
  EXPECT_NE(set.find("token=\"PTZConfig_1\""), std::string::npos) << set;
  // 받은 설정은 그대로(F1) — 이름 · 개수 · 노드 · 기본 공간 · 속도 · 시간 · 줌 범위 · 속성
  for (const char* kept : {"<tt:UseCount>2</tt:UseCount>", "<tt:NodeToken>PTZNode_1</tt:NodeToken>",
                           "<tt:DefaultPTZSpeed><tt:PanTilt x=\"0.7\" y=\"0.7\"", "<tt:Zoom x=\"0.4\"",
                           "<tt:DefaultPTZTimeout>PT7S</tt:DefaultPTZTimeout>", "<tt:Max>0.8</tt:Max>",
                           "PanTiltSpaces/PositionGenericSpace</tt:DefaultAbsolutePantTiltPositionSpace>", "MoveRamp=\"2\""})
    EXPECT_NE(set.find(kept), std::string::npos) << kept << "\n" << set;
  // PanTiltLimits 만 도 단위 공간 · 범위로 바뀜(하나만)
  EXPECT_NE(set.find("PanTiltSpaces/SphericalPositionSpaceDegrees</tt:URI><tt:XRange><tt:Min>-90.0000</tt:Min><tt:Max>90.0000</tt:Max>"
                     "</tt:XRange><tt:YRange><tt:Min>-45.0000</tt:Min><tt:Max>45.0000</tt:Max></tt:YRange>"),
            std::string::npos)
      << set;
  auto occurrences = [&](const std::string& what) {
    size_t n = 0;
    for (auto i = set.find(what); i != std::string::npos; i = set.find(what, i + 1)) ++n;
    return n;
  };
  EXPECT_EQ(occurrences("<tt:PanTiltLimits>"), 1u) << set;  // 옛 일반 공간 범위는 바뀌었다
  EXPECT_EQ(set.find("PanTiltSpaces/PositionGenericSpace</tt:URI>"), std::string::npos) << set;
  EXPECT_NE(set.find("<tptz:ForcePersistence>true</tptz:ForcePersistence>"), std::string::npos) << set;
  EXPECT_EQ(db::CameraRepo(*db_).get(cam_)->capabilities["ptz"]["limits_applied"],
            json({{"pan", {-90, 90}}, {"tilt", {-45, 45}}}));
  EXPECT_EQ(call("POST", op, {{"action", "zoom"}, {"zoom", 0.5}}).status, 200);
  EXPECT_EQ(ptz_.countOf("SetConfiguration"), 1u);  // 이미 내려보냈다

  setLimits({{"pan", {-60, 60}}, {"tilt", {-45, 45}}, {"home_return_s", 0}, {"presets", nullptr}});
  ASSERT_EQ(call("POST", op, {{"action", "move"}, {"pan", 0.5}}).status, 200);  // 범위가 바뀌면 다시
  EXPECT_EQ(ptz_.countOf("SetConfiguration"), 2u);
  EXPECT_NE(ptz_.bodyOf("SetConfiguration").find("<tt:Min>-60.0000</tt:Min>"), std::string::npos);

  setLimits({{"pan", {-30, 30}}, {"tilt", {-45, 45}}, {"home_return_s", 0}, {"presets", nullptr}});
  ptz_.fail_ = true;  // 실패하면 막고 기록을 지운다
  auto blocked = call("POST", op, {{"action", "move"}, {"pan", 0.5}});
  EXPECT_EQ(blocked.status, 403);
  EXPECT_EQ(blocked.body["error"]["details"]["reason"], "move_not_allowed");
  EXPECT_FALSE(db::CameraRepo(*db_).get(cam_)->capabilities["ptz"].contains("limits_applied"));
  ptz_.fail_ = false;
}

// F2 — 틸트 0~90 돔은 카메라 범위로 자르고, 녹화 프로파일이 둘째 설정에 묶였으면 그 설정에 쓴다. 묶인 설정 · 도 단위 공간을
// 모르면 보내지 않고 403.
TEST_F(PtzPushTest, DomeRangeBoundConfigurationAndUnknownStaysBlocked) {
  prepare();
  ptz_.profile_ptz = "PTZConfig_2";
  ptz_.tilt_lo = "0";
  const auto op = user("operator1", "role-operator");
  setLimits({{"pan", {-90, 90}}, {"tilt", {-10, 45}}, {"home_return_s", 0}, {"presets", nullptr}});
  ASSERT_EQ(call("POST", op, {{"action", "move"}, {"pan", 0.5}}).status, 200);
  const std::string set = ptz_.bodyOf("SetConfiguration");
  EXPECT_NE(set.find("token=\"PTZConfig_2\""), std::string::npos) << set;
  EXPECT_NE(set.find("<tt:YRange><tt:Min>0.0000</tt:Min><tt:Max>45.0000</tt:Max></tt:YRange>"), std::string::npos) << set;
  EXPECT_NE(ptz_.bodyOf("GetConfigurationOptions").find("PTZConfig_2"), std::string::npos);

  for (int k = 0; k < 2; ++k) {
    if (k == 0) ptz_.degrees = false;  // 일반 공간만 — 도를 모른다
    if (k == 1) {
      ptz_.degrees = true;
      ptz_.profile_ptz.clear();  // 프로파일에 묶인 설정을 모른다
    }
    setLimits({{"pan", {-80 + k, 80}}, {"tilt", {0, 45}}, {"home_return_s", 0}, {"presets", nullptr}});
    const size_t sets = ptz_.countOf("SetConfiguration");
    auto x = call("POST", op, {{"action", "move"}, {"pan", 0.5}});
    EXPECT_EQ(x.status, 403) << k;
    EXPECT_EQ(x.body["error"]["details"]["reason"], "move_not_allowed") << k;
    EXPECT_EQ(ptz_.countOf("SetConfiguration"), sets) << k;
    EXPECT_EQ(call("POST", op, {{"action", "stop"}}).status, 200) << k;  // 멈춤은 된다
  }
}

// 사용자 규칙(실 카메라 PTZ 설정 변경은 승인 뒤 — 총괄 S22 P3b 판단): 실 카메라 시험 스크립트(scripts/real-camera-*)는 카메라
// 설정을 바꾸는 길을 갖지 않는다 — ptz_limits 저장(범위 제한 카메라의 첫 이동이 SetConfiguration 을 보낸다) · 서버 PTZ 라우트 ·
// 카메라 설정 쓰기(SetConfiguration · SetPreset · RemovePreset). 카메라에 직접 하는 작은 이동 · 원위치(T-10)는 된다.
TEST(PtzRealCameraGuard, RealCameraScriptsNeverWritePtzSettings) {
  namespace fs = std::filesystem;
  const std::regex forbidden(R"(ptz_limits|SetConfiguration|SetPreset|RemovePreset|/ptz["'\s?])");
  int scanned = 0;
  for (const auto& e : fs::directory_iterator(fs::path(NVR_SOURCE_DIR) / "scripts")) {
    const auto name = e.path().filename().string();
    if (name.rfind("real-camera-", 0) != 0) continue;
    std::ifstream in(e.path(), std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string text = ss.str();
    ++scanned;
    std::smatch m;
    EXPECT_FALSE(std::regex_search(text, m, forbidden)) << name << " 에 실 카메라 PTZ 설정을 바꾸는 길: " << m.str();
  }
  EXPECT_GE(scanned, 2);  // real-camera-smoke · real-camera-crash
}
