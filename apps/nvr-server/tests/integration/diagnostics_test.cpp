// 진단 패키지(PRD R22.3 · 작업 목록 O14)를 실제 서버로 본다: 비밀을 심은 뒤 내려받은 패키지를 풀어 제외 패턴
// (diag::excludeRules — 서버가 쓰는 표 그대로)에 맞는 경로가 0건이고 알려진 비밀 바이트가 0건인지, 권한 없음 403 ·
// 사유 없음 400 · 감사 1건, 비밀번호를 건 패키지를 같은 형식으로 풀 수 있는지.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <fstream>
#include <map>
#include <sstream>

#include "app/diag_package.h"
#include "server_env.h"

using namespace itest;
namespace diag = nvr::server::app::diag;

namespace {

constexpr const char* kUserPw = "Us3r!passw0rd";
constexpr const char* kCamPw = "C4mS3cret-diag-77";
constexpr const char* kPackagePw = "Pkg!pass-diag-31";

struct Raw {
  int status = 0;
  std::string body, content_type;
};

// 패키지는 JSON 이 아니므로 http() 대신 본문을 그대로 받는다.
Raw postRaw(uint16_t port, const std::string& path, const std::string& token, const json& body) {
  std::ifstream in(testCert().cert, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  const std::string ca = ss.str();
  httplib::SSLClient cli("127.0.0.1", port);
  cli.load_ca_cert_store(ca.data(), ca.size());
  cli.set_connection_timeout(5);
  cli.set_read_timeout(60);
  auto r = cli.Post(path, {{"Authorization", "Bearer " + token}}, body.dump(), "application/json");
  Raw out;
  if (!r) return out;
  out.status = r->status;
  out.body = r->body;
  out.content_type = r->get_header_value("Content-Type");
  return out;
}

class Diagnostics : public ::testing::Test {
 protected:
  void SetUp() override {
    // 시험 쪽에서도 패키지 해시 · 복호화에 kcrypto 를 쓴다.
    ASSERT_EQ(kc_init(), KC_OK);
    srv_ =std::make_unique<ServerProcess>(tmp_.path() / "srv");
    ASSERT_NO_THROW(srv_->start());
    admin_ = srv_->login(kAdminUser, kAdminPw);
    ASSERT_FALSE(admin_.empty()) << srv_->output();
    const uint16_t port = srv_->apiPort();

    // 비밀 심기: 비밀번호가 든 RTSP · ONVIF 주소와 카메라 비밀번호, 발급된 미디어 티켓.
    // 카드 I(R15): 계정이 든 주소는 400 으로 거절하고 응답에 비밀을 싣지 않는다 — 비밀은 요청으로 서버를 지나간다.
    const std::string port_part = "127.0.0.1:" + std::to_string(nvr::test::allocatePort()) + "/main";
    auto rejected = http(port, "POST", "/api/v1/cameras", admin_,
                         {{"name", "진단 카메라"},
                          {"host", "127.0.0.1"},
                          {"media_profiles", {{{"token", "main"}, {"rtsp_uri", "rtsp://cam:" + std::string(kCamPw) + "@" + port_part}}}}});
    ASSERT_EQ(rejected.status, 400) << rejected.body.dump();
    EXPECT_EQ(rejected.body.dump().find(kCamPw), std::string::npos) << rejected.body.dump();
    const std::string rtsp = "rtsp://" + port_part;
    auto cam = http(port, "POST", "/api/v1/cameras", admin_,
                    {{"name", "진단 카메라"},
                     {"host", "127.0.0.1"},
                     {"username", "cam"},
                     {"password", kCamPw},
                     {"model", "DX-1000"},
                     {"firmware", "1.2.3"},
                     {"media_profiles", {{{"token", "main"}, {"rtsp_uri", rtsp}}}},
                     {"record_profile", "main"},
                     {"live_profile", "main"}});
    ASSERT_EQ(cam.status, 201) << cam.body.dump();
    cam_id_ = cam.body["id"];
    auto ep = http(port, "GET", "/api/v1/cameras/" + cam_id_ + "/media-endpoint?mode=live", admin_);
    ASSERT_EQ(ep.status, 200) << ep.body.dump();
    ticket_ = ep.body.value("ticket", "");
    ASSERT_FALSE(ticket_.empty());

    // 관리자는 직무 분리로 감사를 볼 수 없다 — 감사는 감사자 계정으로 본다.
    ASSERT_EQ(http(port, "POST", "/api/v1/users", admin_,
                   {{"username", "auditor-diag"}, {"password", kUserPw}, {"roles", {"role-auditor"}}})
                  .status,
              201);
    auditor_ = srv_->login("auditor-diag", kUserPw);
    ASSERT_FALSE(auditor_.empty());
  }

  std::vector<std::string> secrets() const {
    return {kAdminPw, kUserPw, kCamPw, kTestPassphrase, admin_, auditor_, ticket_, kPackagePw};
  }

  // 감사 행(최근 것부터) 가운데 action 이 맞는 것
  std::vector<json> auditRows(const std::string& action) {
    auto r = http(srv_->apiPort(), "GET", "/api/v1/audit?action=" + action, auditor_);
    EXPECT_EQ(r.status, 200) << r.body.dump();
    std::vector<json> out;
    if (r.body.is_array())
      for (const auto& row : r.body)
        if (row.value("action", "") == action) out.push_back(row);
    return out;
  }

  // 감사 조회(GET /audit)는 사유 · 결과 · 상세를 행의 detail 문자열 {"detail","reason","result"} 에 담아 준다.
  static json auditFields(const json& row) {
    return row["detail"].is_string() ? json::parse(row["detail"].get<std::string>(), nullptr, false) : json::object();
  }

  // 풀린 패키지 검사: 제외 패턴 0건 · 비밀 0건 · manifest 의 해시가 항목과 맞다.
  void expectClean(const std::vector<diag::Entry>& entries) {
    ASSERT_FALSE(entries.empty());
    EXPECT_EQ(entries.front().path, "manifest.json");
    std::map<std::string, const diag::Entry*> by_path;
    for (const auto& e : entries) {
      by_path[e.path] = &e;
      const auto* rule = diag::excludedBy(e.path);
      EXPECT_EQ(rule, nullptr) << e.path << " ← " << (rule ? rule->pattern : "");
      for (const auto& s : secrets()) EXPECT_EQ(e.data.find(s), std::string::npos) << e.path << " 에 비밀이 있다";
    }
    for (const char* p : {"status/health.json", "status/doctor.json", "status/selftest.json", "config.json",
                          "cameras.json", "logs/nvr-server.jsonl"})
      EXPECT_TRUE(by_path.count(p)) << p;

    const auto manifest = json::parse(entries.front().data);
    EXPECT_EQ(manifest["files"].size(), entries.size() - 1);
    for (const auto& f : manifest["files"]) {
      const auto it = by_path.find(f["path"].get<std::string>());
      ASSERT_NE(it, by_path.end()) << f.dump();
      EXPECT_EQ(f["sha256"], diag::sha256Hex(it->second->data)) << f.dump();
      EXPECT_EQ(f["size"], it->second->data.size());
    }

    // 카메라 목록은 주소 · 모델 · 펌웨어를 담고 자격 증명은 없다(비밀번호는 위에서 보았다).
    if (by_path.count("cameras.json")) {
      const auto cams = json::parse(by_path["cameras.json"]->data);
      ASSERT_EQ(cams.size(), 1u);
      EXPECT_EQ(cams[0]["id"], cam_id_);
      EXPECT_EQ(cams[0]["model"], "DX-1000");
      EXPECT_EQ(cams[0]["firmware"], "1.2.3");
      EXPECT_FALSE(cams[0].contains("username"));
      EXPECT_FALSE(cams[0].contains("password"));
      EXPECT_EQ(cams[0]["media_profiles"][0]["rtsp_uri"].get<std::string>().find('@'), std::string::npos);
    }
    if (by_path.count("status/health.json"))
      EXPECT_EQ(json::parse(by_path["status/health.json"]->data)["cameras"], 1);
  }

  nvr::test::TempDir tmp_;
  std::unique_ptr<ServerProcess> srv_;
  std::string admin_, auditor_, cam_id_, ticket_;
};

}  // namespace

TEST_F(Diagnostics, PackageHasNoExcludedPathsOrSecretsAndIsAuditedOnce) {
  const uint16_t port = srv_->apiPort();

  // 사유 없음 · 빈 사유 → 400
  EXPECT_EQ(http(port, "POST", "/api/v1/system/diagnostics", admin_, json::object()).status, 400);
  EXPECT_EQ(http(port, "POST", "/api/v1/system/diagnostics", admin_, {{"reason", "  "}}).status, 400);
  // system.config 권한 없음 → 403
  ASSERT_EQ(http(port, "POST", "/api/v1/users", admin_,
                 {{"username", "mon-diag"}, {"password", kUserPw}, {"roles", {"role-monitor"}}})
                .status,
            201);
  const auto monitor = srv_->login("mon-diag", kUserPw);
  ASSERT_FALSE(monitor.empty());
  const auto denied = http(port, "POST", "/api/v1/system/diagnostics", monitor, {{"reason", "장애 분석"}});
  EXPECT_EQ(denied.status, 403);
  EXPECT_EQ(denied.code(), "forbidden");

  const auto r = postRaw(port, "/api/v1/system/diagnostics", admin_, {{"reason", "장애 분석 #42"}});
  ASSERT_EQ(r.status, 200) << r.body;
  EXPECT_EQ(r.content_type, "application/zip");
  const auto entries = diag::readZip(r.body);
  ASSERT_TRUE(entries.has_value()) << "zip 을 풀지 못했다";
  expectClean(*entries);
  for (const auto& s : secrets()) EXPECT_EQ(r.body.find(s), std::string::npos);

  // 감사 1건 — 사유 · 파일 수 · 패키지 해시
  const auto rows = auditRows("system.diagnostics");
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0]["username"], kAdminUser);
  const json f = auditFields(rows[0]);
  EXPECT_EQ(f["reason"], "장애 분석 #42") << rows[0].dump();
  EXPECT_EQ(f["result"], "ok");
  EXPECT_EQ(f["detail"]["files"], entries->size());
  EXPECT_EQ(f["detail"]["sha256"], diag::sha256Hex(r.body));
  EXPECT_EQ(f["detail"]["encrypted"], false);
}

TEST_F(Diagnostics, PasswordProtectedPackageOpensOnlyWithThePassword) {
  const auto r = postRaw(srv_->apiPort(), "/api/v1/system/diagnostics", admin_,
                         {{"reason", "제조사 지원 요청"}, {"password", kPackagePw}});
  ASSERT_EQ(r.status, 200) << r.body;
  EXPECT_EQ(r.content_type, "application/octet-stream");
  ASSERT_EQ(r.body.substr(0, diag::kEncryptedMagic.size()), diag::kEncryptedMagic);
  EXPECT_FALSE(diag::decrypt(r.body, "틀린 비밀번호").has_value());
  const auto zip = diag::decrypt(r.body, kPackagePw);
  ASSERT_TRUE(zip.has_value());
  const auto entries = diag::readZip(*zip);
  ASSERT_TRUE(entries.has_value());
  expectClean(*entries);

  const auto rows = auditRows("system.diagnostics");
  ASSERT_EQ(rows.size(), 1u);
  const json f = auditFields(rows[0]);
  EXPECT_EQ(f["detail"]["encrypted"], true) << rows[0].dump();
  EXPECT_EQ(f["detail"]["sha256"], diag::sha256Hex(r.body));
}
