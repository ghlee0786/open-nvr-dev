// 카메라 자격 증명 보호 · 검색 범위(PRD R15 · 작업 목록 N5): settings.camera_subnets 와 GET/PUT /system/camera-subnets,
// 조사 · 등록 대상이 대역 밖 · 루프백이면 400 out_of_camera_subnet, 카메라 주소를 바꾸면 저장된 비밀번호(password_enc) 폐기.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <asio.hpp>

#include <future>

#include "api/api_server.h"
#include "api/core_routes.h"
#include "db/repos.h"
#include "onvif/camera_scope.h"
#include "onvif/onvif_manager.h"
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

class CameraScopeTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    db_ = db::Database::open(dir_.path() / "nvr.db");
    auth::AuthOptions opts;
    opts.password_iterations = 1000;
    opts.background = false;
    auth_ = std::make_unique<auth::AuthService>(*db_, opts);
    perms_ = std::make_unique<auth::PermissionEvaluator>(*db_);
    auth::AuditOptions ao;  // 분류(category)가 있는 audit.db
    ao.node_id = "node-1";
    ao.background = false;
    audit_ = auth::AuditLog::open(dir_.path() / "audit.db", std::vector<uint8_t>(32, 0x42), ao);
    auth_->bootstrapAdmin(kAdminPw);
    scope_ = std::make_unique<onvif::CameraScope>(*db_);
    onvif_ = std::make_unique<onvif::OnvifManager>(*db_, &secrets_);
    onvif_->setSecurity(false, audit_.get());
    onvif_->setCameraScope(scope_.get());
    ctx_.db = db_.get();
    ctx_.auth = auth_.get();
    ctx_.perms = perms_.get();
    ctx_.audit = audit_.get();
    ctx_.secrets = &secrets_;
    ctx_.camera_scope = scope_.get();
    api_ = std::make_unique<api::ApiServer>(*auth_);
    api::registerCoreRoutes(*api_, ctx_);
    onvif::registerRoutes(*api_, *onvif_);
    ASSERT_TRUE(api_->start("127.0.0.1", nvr::test::allocatePort()));
    auto r = call("POST", "/api/v1/auth/login", {{"user", "admin"}, {"password", kAdminPw}});
    ASSERT_EQ(r.status, 200) << r.body.dump();
    admin_ = r.body.value("token", "");
  }
  void TearDown() override {
    if (api_) api_->stop();
  }

  Reply call(const std::string& method, const std::string& path, const json& body = nullptr) {
    httplib::Client cli("127.0.0.1", api_->port());
    cli.set_read_timeout(30);
    httplib::Headers h;
    if (!admin_.empty()) h.emplace("Authorization", "Bearer " + admin_);
    httplib::Result r = method == "GET"    ? cli.Get(path, h)
                        : method == "POST" ? cli.Post(path, h, body.dump(), "application/json")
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
  FakeSecretBox secrets_;
  std::unique_ptr<auth::AuthService> auth_;
  std::unique_ptr<auth::PermissionEvaluator> perms_;
  std::unique_ptr<auth::AuditLog> audit_;
  std::unique_ptr<onvif::CameraScope> scope_;
  std::unique_ptr<onvif::OnvifManager> onvif_;
  api::RouteContext ctx_;
  std::unique_ptr<api::ApiServer> api_;
  std::string admin_;
};

}  // namespace

TEST(CameraScopeRules, ParseRejectsBadValues) {
  for (const json& bad : {json{{"subnets", json::array({"0.0.0.0/0"})}}, json{{"subnets", json::array({"not-a-cidr"})}},
                          json{{"ports", json::array({0})}}, json{{"ports", json::array({70000})}}, json{{"x", 1}},
                          json::array()})
    EXPECT_THROW(onvif::parseCameraSubnets(bad), std::invalid_argument) << bad.dump();
  auto s = onvif::parseCameraSubnets({{"subnets", json::array({"10.20.1.7/16", "10.20.0.0/16"})}, {"ports", json::array({8899})}});
  EXPECT_EQ(s.subnets, std::vector<std::string>{"10.20.0.0/16"});  // 정규형 · 겹친 것은 하나
  EXPECT_EQ(s.ports, std::vector<int>{8899});
}

TEST(CameraScopeRules, CheckHostAndPort) {
  nvr::test::TempDir dir;
  auto db = db::Database::open(dir.path() / "nvr.db");
  onvif::CameraScope scope(*db, {false, {"10.20.0.1"}});
  // 대역이 비면 멀티캐스트 검색만 — 조사 · 등록은 거부(Q35)
  EXPECT_TRUE(scope.check("10.20.0.5", 80));
  onvif::saveCameraSubnets(*db, onvif::parseCameraSubnets({{"subnets", json::array({"10.20.0.0/16"})}}));
  EXPECT_FALSE(scope.check("10.20.0.5", 80));
  EXPECT_FALSE(scope.check("10.20.0.5", 0));  // 0 이면 포트는 보지 않는다
  EXPECT_TRUE(scope.check("10.20.0.5", 8899));  // 허용 밖 포트
  EXPECT_TRUE(scope.check("10.30.0.5", 80));    // 대역 밖
  EXPECT_TRUE(scope.check("10.20.0.1", 80));    // 서버 자신의 주소
  for (const char* h : {"127.0.0.1", "::1", "169.254.1.1", "224.0.0.251", "0.0.0.0", "255.255.255.255", "::ffff:127.0.0.1"})
    EXPECT_TRUE(scope.check(h, 80)) << h;
  EXPECT_FALSE(scope.checkUrl("http://user:pw@10.20.3.4:8080/onvif/device_service"));
  EXPECT_TRUE(scope.checkUrl("http://127.0.0.1:8080/onvif/device_service"));
  onvif::saveCameraSubnets(*db, onvif::parseCameraSubnets({{"subnets", json::array({"10.20.0.0/16"})}, {"ports", json::array({8899})}}));
  EXPECT_FALSE(scope.check("10.20.0.5", 8899));
  // 개발 판 시험 설정(allow_loopback)은 루프백만 연다
  onvif::CameraScope dev(*db, {true, {}});
  EXPECT_FALSE(dev.check("127.0.0.1", 12345));
  EXPECT_TRUE(dev.check("169.254.1.1", 80));
}

TEST_F(CameraScopeTest, SubnetsRouteAndProbeOutsideIsRejected) {
  // 대역이 비면 조사 대상이 어디든 400
  auto r = call("POST", "/api/v1/discovery/probe", {{"host", "10.20.0.5"}});
  EXPECT_EQ(r.status, 400);
  EXPECT_EQ(r.code(), "out_of_camera_subnet");

  EXPECT_EQ(call("PUT", "/api/v1/system/camera-subnets", {{"subnets", json::array({"0.0.0.0/0"})}}).status, 400);
  auto put = call("PUT", "/api/v1/system/camera-subnets", {{"subnets", json::array({"10.20.0.0/16"})}});
  ASSERT_EQ(put.status, 200) << put.body.dump();
  EXPECT_EQ(call("GET", "/api/v1/system/camera-subnets").body["subnets"], json::array({"10.20.0.0/16"}));
  EXPECT_EQ(audits("camera_subnets.change"), 1u);

  // 루프백 · 대역 밖 · onvif_url 로 돌려 대는 것 모두 400(SSRF)
  for (const json& body : {json{{"host", "127.0.0.1"}, {"port", 80}}, json{{"host", "192.168.77.5"}},
                           json{{"onvif_url", "http://127.0.0.1:7443/api/v1/system/health"}},
                           json{{"host", "10.20.0.5"}, {"port", 22}}}) {
    auto d = call("POST", "/api/v1/discovery/probe", body);
    EXPECT_EQ(d.status, 400) << body.dump();
    EXPECT_EQ(d.code(), "out_of_camera_subnet") << body.dump();
  }
  EXPECT_GE(audits("discovery.probe"), 4u);
}

TEST_F(CameraScopeTest, RegistrationOutsideSubnetIsRejected) {
  ASSERT_EQ(call("PUT", "/api/v1/system/camera-subnets", {{"subnets", json::array({"10.20.0.0/16"})}}).status, 200);
  for (const json& body : {json{{"name", "a"}, {"host", "127.0.0.1"}}, json{{"name", "b"}, {"host", "10.30.0.1"}},
                           json{{"name", "c"}, {"host", "10.20.0.1"}, {"onvif_url", "http://169.254.0.1/onvif/device_service"}}}) {
    auto r = call("POST", "/api/v1/cameras", body);
    EXPECT_EQ(r.status, 400) << body.dump();
    EXPECT_EQ(r.code(), "out_of_camera_subnet") << body.dump();
  }
  auto ok = call("POST", "/api/v1/cameras", {{"name", "d"}, {"host", "10.20.0.2"}});
  ASSERT_EQ(ok.status, 201) << ok.body.dump();
  // 주소를 대역 밖으로 바꾸는 것도 막는다
  auto put = call("PUT", "/api/v1/cameras/" + ok.body["id"].get<std::string>(), {{"host", "127.0.0.1"}});
  EXPECT_EQ(put.status, 400);
  EXPECT_EQ(put.code(), "out_of_camera_subnet");
}

// 카메라 host · onvif_url · http_port 를 바꾸면 저장된 비밀번호를 폐기하고(새 비밀번호를 같이 주면 그것) camera.credential 을 남긴다.
TEST_F(CameraScopeTest, AddressChangeClearsStoredPassword) {
  ASSERT_EQ(call("PUT", "/api/v1/system/camera-subnets", {{"subnets", json::array({"10.20.0.0/16"})}}).status, 200);
  auto c = call("POST", "/api/v1/cameras", {{"name", "cam"}, {"host", "10.20.0.2"}, {"username", "u"}, {"password", "Cam!pw1"}});
  ASSERT_EQ(c.status, 201) << c.body.dump();
  const std::string id = c.body["id"];
  db::CameraRepo repo(*db_);
  ASSERT_TRUE(repo.passwordEnc(id));

  // 주소와 무관한 변경은 비밀번호를 둔다
  ASSERT_EQ(call("PUT", "/api/v1/cameras/" + id, {{"name", "cam2"}}).status, 200);
  EXPECT_TRUE(repo.passwordEnc(id));
  EXPECT_EQ(audits("camera.credential"), 0u);

  // 주소를 바꾸면 비운다
  ASSERT_EQ(call("PUT", "/api/v1/cameras/" + id, {{"host", "10.20.0.3"}}).status, 200);
  EXPECT_FALSE(repo.passwordEnc(id));
  EXPECT_EQ(audits("camera.credential"), 1u);

  // 새 비밀번호와 함께 바꾸면 그것을 저장한다
  ASSERT_EQ(call("PUT", "/api/v1/cameras/" + id, {{"http_port", 8080}, {"password", "New!pw22"}}).status, 200);
  auto enc = repo.passwordEnc(id);
  ASSERT_TRUE(enc);
  auto plain = secrets_.open("nvr-cred|" + id, *enc);
  ASSERT_TRUE(plain);
  EXPECT_EQ(std::string(plain->begin(), plain->end()), "New!pw22");
  EXPECT_EQ(audits("camera.credential"), 2u);  // 비밀번호 변경도 남긴다(R8.11)

  // 비밀번호만 바꿔도 남긴다. 값은 싣지 않고, 분류는 config 다.
  ASSERT_EQ(call("PUT", "/api/v1/cameras/" + id, {{"password", "Next!pw33"}}).status, 200);
  auth::AuditQuery q;
  q.action = "camera.credential";
  const json rows = audit_->list(q);
  ASSERT_EQ(rows.size(), 3u);
  for (const auto& r : rows) {
    EXPECT_EQ(r["category"], "config") << r.dump();
    EXPECT_EQ(r["target"], id);
    for (const char* pw : {"Cam!pw1", "New!pw22", "Next!pw33"}) EXPECT_EQ(r.dump().find(pw), std::string::npos);
  }
}

// TLS 지문 불일치(identity_state=mismatch)는 관리자가 지문 · 신뢰 규칙을 고치면 풀린다 — 풀리지 않으면 자격 증명을 보내지 못해
// 다시 붙지 못한다(R3.3 「고치면 곧바로 다시 연다」). 장치 지문은 그대로 두어 다음 조사가 다시 대조한다.
TEST_F(CameraScopeTest, FixingTlsTrustClearsIdentityMismatch) {
  ASSERT_EQ(call("PUT", "/api/v1/system/camera-subnets", {{"subnets", json::array({"10.20.0.0/16"})}}).status, 200);
  auto c = call("POST", "/api/v1/cameras", {{"name", "cam"}, {"host", "10.20.0.2"}});
  ASSERT_EQ(c.status, 201);
  const std::string id = c.body["id"];
  db::CameraRepo repo(*db_);
  repo.updateFields(id, {{"identity_state", "mismatch"}, {"serial", "S1"}, {"tls_fingerprint", std::string(64, 'a')}});
  ASSERT_EQ(call("PUT", "/api/v1/cameras/" + id, {{"name", "다른 변경"}}).status, 200);
  EXPECT_EQ(repo.get(id)->identity_state, "mismatch");
  ASSERT_EQ(call("PUT", "/api/v1/cameras/" + id, {{"tls_fingerprint", std::string(64, 'b')}}).status, 200);
  EXPECT_EQ(repo.get(id)->identity_state, "ok");
  EXPECT_EQ(repo.get(id)->serial, "S1");
}

// 서버가 모든 주소로 열어(bind 0.0.0.0) 자기 주소를 설정에서 알 수 없어도, 이 PC 의 주소는 대역 안이어도 거부한다.
TEST(CameraScopeRules, OwnInterfaceAddressIsRejectedWithoutConfiguration) {
  asio::io_context io;
  asio::ip::udp::socket s(io, asio::ip::udp::v4());
  asio::error_code ec;
  s.connect({asio::ip::make_address("192.0.2.1"), 9}, ec);  // 보내지 않는다 — 경로가 고른 자기 주소만 본다
  if (ec) GTEST_SKIP() << "바깥 경로가 없는 PC";
  const std::string self = s.local_endpoint().address().to_string();
  nvr::test::TempDir dir;
  auto db = db::Database::open(dir.path() / "nvr.db");
  onvif::CameraScope scope(*db, {false, {"0.0.0.0"}});
  onvif::saveCameraSubnets(*db, onvif::parseCameraSubnets({{"subnets", json::array({self + "/24", "10.20.0.0/16"})}}));
  const auto why = scope.check(self, 80);
  ASSERT_TRUE(why) << self;
  EXPECT_NE(why->find("서버 자신"), std::string::npos) << *why;
  EXPECT_FALSE(scope.check("10.20.0.5", 80));
}

// 동시 조사 상한을 넘으면 429 + retry_after_s, 감사 denied.
TEST_F(CameraScopeTest, ConcurrentProbesPerUserAreLimited) {
  ASSERT_EQ(call("PUT", "/api/v1/system/camera-subnets", {{"subnets", json::array({"10.20.0.0/16"})}}).status, 200);
  // 응답하지 않는 장치(시험 전용 루프백 — 대역 검사를 잠시 끈다)에 조사 둘을 걸어 둔다.
  onvif_->setCameraScope(nullptr);
  asio::io_context io;
  asio::ip::tcp::acceptor hole(io, {asio::ip::make_address("127.0.0.1"), 0});
  const json body{{"host", "127.0.0.1"}, {"port", hole.local_endpoint().port()}};
  std::vector<std::future<Reply>> held;
  for (int i = 0; i < 2; ++i)
    held.push_back(std::async(std::launch::async, [&] { return call("POST", "/api/v1/discovery/probe", body); }));
  std::vector<asio::ip::tcp::socket> conns;
  for (int i = 0; i < 2; ++i) conns.push_back(hole.accept());  // 둘 다 장치까지 갔다
  auto r = call("POST", "/api/v1/discovery/probe", body);
  EXPECT_EQ(r.status, 429) << r.body.dump();
  EXPECT_EQ(r.code(), "rate_limited");
  EXPECT_GE(r.body["error"]["details"].value("retry_after_s", 0), 1);
  auth::AuditQuery q;
  q.action = "discovery.probe";
  bool denied = false;
  for (const auto& row : audit_->list(q)) denied = denied || row.dump().find("rate_limited") != std::string::npos;
  EXPECT_TRUE(denied);
  conns.clear();  // 끊어 조사를 끝낸다
  hole.close();
  for (auto& f : held) EXPECT_EQ(f.get().status, 200);
  EXPECT_NE(call("POST", "/api/v1/discovery/probe", body).status, 429);  // 자리가 풀렸다
}

// 관리자가 지문 불일치를 확인(identity_state mismatch → ok)하면 저장된 장치 지문을 비워 다음 조사가 새로 배운다.
TEST_F(CameraScopeTest, ConfirmingIdentityClearsFingerprint) {
  ASSERT_EQ(call("PUT", "/api/v1/system/camera-subnets", {{"subnets", json::array({"10.20.0.0/16"})}}).status, 200);
  auto c = call("POST", "/api/v1/cameras", {{"name", "cam"}, {"host", "10.20.0.2"}});
  ASSERT_EQ(c.status, 201);
  const std::string id = c.body["id"];
  db::CameraRepo repo(*db_);
  repo.updateFields(id, {{"identity_state", "mismatch"}, {"endpoint_ref", "urn:uuid:old"}, {"serial", "S1"}, {"mac", "aa"}});
  ASSERT_EQ(call("PUT", "/api/v1/cameras/" + id, {{"identity_state", "ok"}}).status, 200);
  auto got = repo.get(id);
  EXPECT_EQ(got->identity_state, "ok");
  EXPECT_TRUE(got->endpoint_ref.empty());
  EXPECT_TRUE(got->serial.empty());
  EXPECT_TRUE(got->mac.empty());
}
