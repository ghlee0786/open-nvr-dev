// 카메라 구간 전송 규칙(V10): 인증 구성(product.profile=certified)은 평문 RTSP · HTTP ONVIF 카메라 등록을
// 400 camera_transport_insecure 로 거부하고, 일반 구성은 받되 감사 camera.insecure_transport 를 남긴다.
// tls_trust · tls_fingerprint 검사와 감사 camera.tls_trust 도 본다.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include "api/api_server.h"
#include "api/core_routes.h"
#include "app/config.h"
#include "db/repos.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;

namespace {

constexpr const char* kAdminPw = "Adm1n!pass";

struct Reply {
  int status = 0;
  json body;
  std::string code() const { return body.is_object() && body.contains("error") ? body["error"].value("code", "") : ""; }
};

class CameraTransportTest : public ::testing::TestWithParam<bool> {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    db_ = db::Database::open(dir_.path() / "nvr.db");
    auth::AuthOptions opts;
    opts.password_iterations = 1000;
    opts.background = false;
    auth_ = std::make_unique<auth::AuthService>(*db_, opts);
    perms_ = std::make_unique<auth::PermissionEvaluator>(*db_);
    audit_ = std::make_unique<auth::AuditLog>(*db_, std::vector<uint8_t>(32, 0x42));
    auth_->bootstrapAdmin(kAdminPw);
    cfg_.product.profile = certified() ? "certified" : "standard";
    ctx_.db = db_.get();
    ctx_.auth = auth_.get();
    ctx_.perms = perms_.get();
    ctx_.audit = audit_.get();
    ctx_.config = &cfg_;
    api_ = std::make_unique<api::ApiServer>(*auth_);
    api::registerCoreRoutes(*api_, ctx_);
    ASSERT_TRUE(api_->start("127.0.0.1", nvr::test::allocatePort()));
    auto r = call("POST", "/api/v1/auth/login", {}, {{"user", "admin"}, {"password", kAdminPw}});
    ASSERT_EQ(r.status, 200) << r.body.dump();
    admin_ = r.body.value("token", "");
  }
  void TearDown() override {
    if (api_) api_->stop();
  }
  bool certified() const { return GetParam(); }

  Reply call(const std::string& method, const std::string& path, const std::string& token, const json& body) {
    httplib::Client cli("127.0.0.1", api_->port());
    cli.set_read_timeout(15);
    httplib::Headers h;
    if (!token.empty()) h.emplace("Authorization", "Bearer " + token);
    httplib::Result r = method == "POST" ? cli.Post(path, h, body.dump(), "application/json")
                                         : cli.Put(path, h, body.dump(), "application/json");
    Reply out;
    if (!r) return out;
    out.status = r->status;
    out.body = json::parse(r->body, nullptr, false);
    return out;
  }
  size_t audits(const std::string& action) {
    auth::AuditQuery q;
    q.action = action;
    return audit_->list(q).size();
  }

  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::AuthService> auth_;
  std::unique_ptr<auth::PermissionEvaluator> perms_;
  std::unique_ptr<auth::AuditLog> audit_;
  app::Config cfg_;
  api::RouteContext ctx_;
  std::unique_ptr<api::ApiServer> api_;
  std::string admin_;
};

json profile(const std::string& uri) { return json::array({{{"token", "p0"}, {"rtsp_uri", uri}}}); }

}  // namespace

TEST_P(CameraTransportTest, PlainTransportRejectedOnlyWhenCertified) {
  const json plain_rtsp = {{"name", "a"}, {"host", "10.0.0.1"}, {"media_profiles", profile("rtsp://10.0.0.1/s")}};
  const json plain_onvif = {{"name", "b"}, {"host", "10.0.0.2"}, {"onvif_url", "http://10.0.0.2/onvif/device_service"}};
  for (const json& body : {plain_rtsp, plain_onvif}) {
    auto r = call("POST", "/api/v1/cameras", admin_, body);
    if (certified()) {
      EXPECT_EQ(r.status, 400) << body.dump();
      EXPECT_EQ(r.code(), "camera_transport_insecure");
    } else {
      EXPECT_EQ(r.status, 201) << r.body.dump();
    }
  }
  EXPECT_EQ(audits("camera.insecure_transport"), certified() ? 0u : 2u);

  // 암호 전송은 두 구성 모두 받는다.
  auto ok = call("POST", "/api/v1/cameras", admin_,
                 {{"name", "c"},
                  {"host", "10.0.0.3"},
                  {"onvif_url", "https://10.0.0.3/onvif/device_service"},
                  {"media_profiles", profile("rtsps://10.0.0.3:322/s")}});
  ASSERT_EQ(ok.status, 201) << ok.body.dump();
  EXPECT_EQ(ok.body["tls_trust"], "tofu");
  // 인증 구성에서 나중에 평문 주소로 바꾸는 것도 막는다.
  auto put = call("PUT", "/api/v1/cameras/" + ok.body["id"].get<std::string>(), admin_,
                  {{"media_profiles", profile("rtsp://10.0.0.3/s")}});
  EXPECT_EQ(put.status, certified() ? 400 : 200);
}

TEST_P(CameraTransportTest, TlsTrustFieldsAreChecked) {
  for (const json& bad : {json{{"tls_trust", "none"}}, json{{"tls_trust", "pinned"}}, json{{"tls_fingerprint", "zz"}},
                          json{{"tls_trust", "ca"}, {"tls_ca_pem", "not a pem"}}}) {
    json b = bad;
    b["name"] = "x";
    b["host"] = "10.0.0.9";
    auto r = call("POST", "/api/v1/cameras", admin_, b);
    EXPECT_EQ(r.status, 400) << b.dump();
    EXPECT_EQ(r.code(), "bad_request") << b.dump();
  }
  // "AB:CD…" 꼴 지문은 소문자 hex 로 고쳐 저장하고, 신뢰 규칙 변경은 감사한다.
  std::string colon;
  for (int i = 0; i < 32; ++i) colon += (i ? ":" : "") + std::string("AB");
  auto r = call("POST", "/api/v1/cameras", admin_,
                {{"name", "p"}, {"host", "10.0.0.10"}, {"tls_trust", "pinned"}, {"tls_fingerprint", colon}});
  ASSERT_EQ(r.status, 201) << r.body.dump();
  std::string ab;
  for (int i = 0; i < 32; ++i) ab += "ab";
  EXPECT_EQ(r.body["tls_fingerprint"], ab);
  EXPECT_EQ(db::CameraRepo(*db_).get(r.body["id"])->tls_fingerprint, ab);
  EXPECT_EQ(audits("camera.tls_trust"), 1u);
}

// 새 카메라의 보존 일수(--setup RetentionDays → settings.recording_defaults): 요청에 retention_days 가 없을 때만 기본값을 쓴다.
TEST_P(CameraTransportTest, NewCameraTakesTheDefaultRetentionDays) {
  db::SettingsRepo(*db_).put("recording_defaults", {{"retention_days", 45}});
  const json base = {{"host", "10.0.0.20"}, {"onvif_url", "https://10.0.0.20/onvif/device_service"}};
  json a = base;
  a["name"] = "d";
  auto r = call("POST", "/api/v1/cameras", admin_, a);
  ASSERT_EQ(r.status, 201) << r.body.dump();
  EXPECT_EQ(db::CameraRepo(*db_).get(r.body["id"])->recording.retention_days, 45);
  json b = base;
  b["name"] = "e";
  b["host"] = "10.0.0.21";
  b["onvif_url"] = "https://10.0.0.21/onvif/device_service";
  b["recording"] = {{"retention_days", 7}};
  r = call("POST", "/api/v1/cameras", admin_, b);
  ASSERT_EQ(r.status, 201) << r.body.dump();
  EXPECT_EQ(db::CameraRepo(*db_).get(r.body["id"])->recording.retention_days, 7);
}

INSTANTIATE_TEST_SUITE_P(Profiles, CameraTransportTest, ::testing::Values(false, true),
                         [](const auto& info) { return info.param ? std::string("Certified") : std::string("Standard"); });
