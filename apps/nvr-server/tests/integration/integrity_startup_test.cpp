// 제품 무결성(PRD R21.7 · R21.8)을 실제 서버로 본다. 빌드 폴더의 nvr-server 와 같은 폴더의 DLL · kcrypto.dll.hmac 을 임시
// 설치 폴더로 복사하고 가짜 LGPL DLL(avutil-*.dll · libavutil.so.*)과 리소스 파일을 더해 nvr-sign 개발 키로 서명한다.
//   자체 파일 1바이트 변조 → 시동 거부(server.integrity_failed). LGPL 1바이트 변조 → certified 거부 · standard 시동(감사
//   integrity.third_party_modified 1건 · configuration "modified"). POST /integrity/verify 재인증(틀리면 401) · 운영 중 변조 →
//   ok=false · 관리 쓰기 503 mgmt_readonly · GET 은 그대로.
// 데이터 · 설정 폴더는 설치 폴더 밖에 둔다(설치 폴더의 매니페스트에 없는 파일은 그 자체로 변조다).
#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <map>

#include "server_env.h"

using namespace itest;

namespace {

constexpr const char* kAuditorPw = "Aud1t!passw0rd";
const char* const kResource = "share/defaults.json";
#ifdef _WIN32
const char* const kFakeLgpl = "avutil-99.dll";
#else
const char* const kFakeLgpl = "libavutil.so.99";
#endif

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

// nvr-server 가 쓰는 공유 라이브러리만 — FFmpeg(내보내기 하위 프로세스 몫) · 시험 전용 라이브러리는 뺀다.
bool installable(const fs::path& p) {
  const std::string n = lower(nvr::test::utf8Path(p.filename()));
  const bool lib = p.extension() == ".dll" || p.extension() == ".hmac" || n.find(".so") != std::string::npos;
  for (const char* skip : {"av", "sw", "postproc", "gtest", "gmock", "kcrypto_testhooks"})
    if (n.rfind(skip, 0) == 0) return false;
  return lib;
}

void flipByte(const fs::path& p, std::streamoff at) {
  std::fstream f(p, std::ios::binary | std::ios::in | std::ios::out);
  ASSERT_TRUE(f) << p;
  f.seekg(at);
  char c = 0;
  ASSERT_TRUE(f.get(c)) << p;
  f.seekp(at);
  f.put(static_cast<char>(c ^ 0x01));
}

bool hasEvent(const std::vector<json>& lines, const std::string& event) {
  for (const auto& l : lines)
    if (l.value("event", "") == event) return true;
  return false;
}

class IntegrityStartup : public ::testing::Test {
 protected:
  void SetUp() override {
    const fs::path bin = fs::path(NVR_SERVER_EXE).parent_path();
    install_ = tmp_.path() / "install";
    srv_ = tmp_.path() / "srv";
    fs::create_directories(install_ / "share");
    fs::create_directories(srv_);
    exe_ = install_ / fs::path(NVR_SERVER_EXE).filename();
    fs::copy_file(NVR_SERVER_EXE, exe_);
    for (const auto& e : fs::directory_iterator(bin))
      if (e.is_regular_file() && installable(e.path())) fs::copy_file(e.path(), install_ / e.path().filename());
    std::ofstream(install_ / kFakeLgpl, std::ios::binary) << "가짜 LGPL 공유 라이브러리 — 서버는 불러오지 않는다\n";
    std::ofstream(install_ / kResource, std::ios::binary) << R"({"resource": "기본 설정 자리"})" << "\n";

    api_port_ = nvr::test::allocatePort();
    json cfg = {{"data_dir", "data"},
                {"bind", "127.0.0.1"},
                {"api_port", api_port_},
                {"media_port", nvr::test::allocatePort()},
                {"peer_port", nvr::test::allocatePort()},
                {"log", {{"dir", "data/logs"}, {"level", "info"}}},
                {"password_iterations", 1000},
                {"bootstrap_admin_password", kAdminPw},
                {"bootstrap", {{"admin_username", kAdminUser}}}};
    cfg.update(testKeyStoreConfig());
    std::ofstream(configFile(), std::ios::binary) << cfg.dump(2);
    // REST 는 TLS 로만 열린다 — ServerProcess 와 같은 길로 시험 인증서를 넣는다.
    const auto& tc = testCert();
    ASSERT_EQ(runOnce({"--import-cert", nvr::test::utf8Path(tc.cert), "--key", nvr::test::utf8Path(tc.key)},
                      {{"NVR_TEST_ASSUME_LOCAL_ADMIN", "1"}},
                      "import-cert.out"),
              0);
  }

  void TearDown() override {
    if (proc_) proc_->kill();
  }

  fs::path configFile() const { return srv_ / "nvr-server.json"; }

  void sign() {
    const fs::path sign_exe = fs::path(NVR_SERVER_EXE).parent_path() /
                              ("nvr-sign" + fs::path(NVR_SERVER_EXE).extension().string());
    ASSERT_TRUE(fs::exists(sign_exe)) << "nvr-sign 이 빌드 폴더에 없다: " << sign_exe;
    const fs::path key = fs::path(NVR_SOURCE_DIR) / "apps/nvr-sign/testdata/dev_signing_key.hex";
    nvr::test::Process p(sign_exe, {"--dir", nvr::test::utf8Path(install_), "--key", nvr::test::utf8Path(key), "--channel", "dev"},
                         tmp_.path() / "sign.out");
    ASSERT_EQ(p.wait(60000), 0);
  }

  // 설치 폴더의 nvr-server 를 한 번 돌려 종료 코드를 돌려준다(끝나지 않으면 -1).
  int runOnce(std::vector<std::string> args, const std::map<std::string, std::string>& env, const std::string& out) {
    args.insert(args.begin(), {"--config", nvr::test::utf8Path(configFile())});
    nvr::test::Process p(exe_, args, tmp_.path() / out, env);
    const auto rc = p.wait(60000);
    return rc ? *rc : -1;
  }

  int setProfile(const std::string& profile) {
    return runOnce({"--set-profile", profile}, {{"NVR_TEST_ASSUME_LOCAL_ADMIN", "1"}}, "set-profile-" + profile + ".out");
  }

  void start() {
    proc_ = std::make_unique<nvr::test::Process>(exe_, std::vector<std::string>{"--config", nvr::test::utf8Path(configFile())},
                                                 tmp_.path() / "server.out");
    const bool up = waitUntil(
        [&] { return !proc_->running() || http(api_port_, "GET", "/api/v1/system/health").status == 401; }, 60s);
    ASSERT_TRUE(up && proc_->running()) << output();
  }

  void kill() {
    if (proc_) proc_->kill();
    proc_.reset();
  }

  std::string login(const std::string& user, const std::string& password) {
    auto r = http(api_port_, "POST", "/api/v1/auth/login", {}, {{"user", user}, {"password", password}});
    return r.status == 200 ? r.body.value("token", "") : "";
  }

  std::vector<json> logLines() const {
    std::ifstream in(srv_ / "data" / "logs" / "nvr-server.jsonl");
    std::vector<json> out;
    std::string line;
    while (std::getline(in, line)) {
      auto j = json::parse(line, nullptr, false);
      if (!j.is_discarded()) out.push_back(std::move(j));
    }
    return out;
  }

  std::string output() const {
    std::ifstream in(tmp_.path() / "server.out", std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  }

  std::vector<json> auditRows(const std::string& action) {
    const auto token = login("auditor1", kAuditorPw);
    EXPECT_FALSE(token.empty());
    auto r = http(api_port_, "GET", "/api/v1/audit?action=" + action, token);
    EXPECT_EQ(r.status, 200) << r.body.dump();
    return r.body.is_array() ? r.body.get<std::vector<json>>() : std::vector<json>{};
  }

  nvr::test::TempDir tmp_;
  fs::path install_, srv_, exe_;
  uint16_t api_port_ = 0;
  std::unique_ptr<nvr::test::Process> proc_;
};

}  // namespace

TEST_F(IntegrityStartup, OwnFileTamperRefusesStart) {
  sign();
  ASSERT_NO_FATAL_FAILURE(start());
  const auto admin = login(kAdminUser, kAdminPw);
  ASSERT_FALSE(admin.empty());
  auto st = http(api_port_, "GET", "/api/v1/integrity/status", admin);
  ASSERT_EQ(st.status, 200) << st.body.dump();
  EXPECT_TRUE(st.body["ok"].get<bool>()) << st.body.dump();
  EXPECT_EQ(st.body["configuration"], "evaluated");
  EXPECT_EQ(st.body["profile"], "standard");
  kill();

  flipByte(install_ / kResource, 3);
  EXPECT_NE(runOnce({}, {}, "refused.out"), 0);
  EXPECT_TRUE(hasEvent(logLines(), "server.integrity_failed"));
}

TEST_F(IntegrityStartup, LgplTamperProfilesVerifyAndRuntimeRestriction) {
  sign();
  ASSERT_NO_FATAL_FAILURE(start());
  {
    const auto admin = login(kAdminUser, kAdminPw);
    ASSERT_FALSE(admin.empty());
    // 감사 조회는 감사자만 한다(직무 분리).
    auto r = http(api_port_, "POST", "/api/v1/users", admin,
                  {{"username", "auditor1"}, {"password", kAuditorPw}, {"roles", json::array({"role-auditor"})}});
    ASSERT_EQ(r.status, 201) << r.body.dump();
  }
  kill();

  // LGPL 1바이트 변조 — 인증 구성은 시동 거부
  flipByte(install_ / kFakeLgpl, 1);
  ASSERT_EQ(setProfile("certified"), 0);
  EXPECT_NE(runOnce({}, {}, "certified.out"), 0);
  EXPECT_TRUE(hasEvent(logLines(), "server.integrity_failed"));

  // 일반 구성은 경고 · 감사 뒤 시동
  ASSERT_EQ(setProfile("standard"), 0);
  ASSERT_NO_FATAL_FAILURE(start());
  EXPECT_TRUE(hasEvent(logLines(), "integrity.third_party_modified"));
  const auto modified = auditRows("integrity.third_party_modified");
  ASSERT_EQ(modified.size(), 1u);
  EXPECT_NE(modified[0].dump().find(kFakeLgpl), std::string::npos) << modified[0].dump();
  EXPECT_FALSE(auditRows("config.profile").empty());

  const auto admin = login(kAdminUser, kAdminPw);
  ASSERT_FALSE(admin.empty());
  auto st = http(api_port_, "GET", "/api/v1/integrity/status", admin);
  ASSERT_EQ(st.status, 200) << st.body.dump();
  EXPECT_EQ(st.body["configuration"], "modified");
  EXPECT_TRUE(st.body["ok"].get<bool>());

  // 재인증 — 틀린 비밀번호 401, 맞으면 200
  auto bad = http(api_port_, "POST", "/api/v1/integrity/verify", admin, {{"password", "틀린비밀번호1!"}});
  EXPECT_EQ(bad.status, 401) << bad.body.dump();
  EXPECT_EQ(bad.code(), "reauth_required");
  EXPECT_EQ(bad.body["error"]["details"]["reason"], "password") << bad.body.dump();
  auto good = http(api_port_, "POST", "/api/v1/integrity/verify", admin, {{"password", kAdminPw}});
  ASSERT_EQ(good.status, 200) << good.body.dump();
  EXPECT_TRUE(good.body["ok"].get<bool>()) << good.body.dump();
  EXPECT_TRUE(good.body["config"]["ok"].get<bool>());
  EXPECT_FALSE(good.body["product"]["ok"].get<bool>());  // LGPL 이 다르다

  // 관리 쓰기는 아직 된다
  auto policy = http(api_port_, "GET", "/api/v1/system/security-policy", admin);
  ASSERT_EQ(policy.status, 200) << policy.body.dump();
  auto put = http(api_port_, "PUT", "/api/v1/system/security-policy", admin, policy.body);
  EXPECT_EQ(put.status, 200) << put.body.dump();

  // 운영 중 자체 파일 변조 → 검증 실패 · 관리 쓰기 503 mgmt_readonly · 조회 · 감사 · 무결성 라우트는 그대로
  flipByte(install_ / kResource, 3);
  auto failed = http(api_port_, "POST", "/api/v1/integrity/verify", admin, {{"password", kAdminPw}});
  ASSERT_EQ(failed.status, 200) << failed.body.dump();
  EXPECT_FALSE(failed.body["ok"].get<bool>()) << failed.body.dump();
  bool own_listed = false;
  for (const auto& i : failed.body["product"]["issues"])
    own_listed = own_listed || (i.value("path", "") == kResource && i.value("scope", "") == "own");
  EXPECT_TRUE(own_listed) << failed.body.dump();

  put = http(api_port_, "PUT", "/api/v1/system/security-policy", admin, policy.body);
  EXPECT_EQ(put.status, 503) << put.body.dump();
  EXPECT_EQ(put.code(), "mgmt_readonly");
  EXPECT_EQ(http(api_port_, "GET", "/api/v1/system/security-policy", admin).status, 200);
  EXPECT_EQ(http(api_port_, "GET", "/api/v1/cameras", admin).status, 200);
  st = http(api_port_, "GET", "/api/v1/integrity/status", admin);
  ASSERT_EQ(st.status, 200);
  EXPECT_FALSE(st.body["ok"].get<bool>());
  EXPECT_FALSE(auditRows("integrity.failed").empty());
  EXPECT_FALSE(auditRows("integrity.check").empty());
  // 서버(녹화 · 라이브)는 멈추지 않는다
  EXPECT_TRUE(proc_->running());
  EXPECT_TRUE(hasEvent(logLines(), "integrity.failed"));
}
