// 설정 MAC(PRD R21.8)을 실제 서버로 본다: 서버 밖에서 보호 테이블을 고치면 재시작이 거부되고(server.config_integrity_failed ·
// 감사 integrity.failed), --reseal-config(로컬 관리자) 뒤에는 다시 뜬다(감사 config.reseal). 운영 중 고침은 감시 스레드가
// 알린다. 관리자 권한 없는 --reseal-config 는 거부된다.
#include <gtest/gtest.h>
#include <sqlite3.h>

#include <cstdlib>
#include <map>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "server_env.h"

using namespace itest;

namespace {

constexpr const char* kAuditorPw = "Aud1t!passw0rd";

// 이 시험 프로세스가 로컬 관리자로 돌면 --reseal-config 가 우회 변수 없이도 통과하므로 거부 단언을 건너뛴다.
bool runningAsLocalAdmin() {
#ifdef _WIN32
  bool elevated = false;
  HANDLE token = nullptr;
  if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
    TOKEN_ELEVATION el{};
    DWORD n = 0;
    elevated = GetTokenInformation(token, TokenElevation, &el, sizeof(el), &n) && el.TokenIsElevated;
    CloseHandle(token);
  }
  return elevated && GetSystemMetrics(SM_REMOTESESSION) == 0;
#else
  return geteuid() == 0 && !std::getenv("SSH_CONNECTION") && !std::getenv("SSH_TTY");
#endif
}

// 서버 밖 연결(sqlite3 CLI 와 같다)로 nvr.db 를 고친다.
void tamper(const fs::path& db_path, const std::string& sql) {
  sqlite3* db = nullptr;
  ASSERT_EQ(sqlite3_open(nvr::test::utf8Path(db_path).c_str(), &db), SQLITE_OK);
  sqlite3_busy_timeout(db, 10000);
  char* err = nullptr;
  const int rc = sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &err);
  const std::string msg = err ? err : "";
  sqlite3_free(err);
  sqlite3_close(db);
  ASSERT_EQ(rc, SQLITE_OK) << msg;
}

bool hasEvent(const std::vector<json>& lines, const std::string& event) {
  for (const auto& l : lines)
    if (l.value("event", "") == event) return true;
  return false;
}

class ConfigMacServer : public ::testing::Test {
 protected:
  void SetUp() override {
    srv_ = std::make_unique<ServerProcess>(tmp_.path() / "srv");
    ASSERT_NO_THROW(srv_->start());
    const auto admin = srv_->login(kAdminUser, kAdminPw);
    ASSERT_FALSE(admin.empty()) << srv_->output();
    // 감사 조회는 감사자만 한다(직무 분리).
    auto r = http(srv_->apiPort(), "POST", "/api/v1/users", admin,
                  {{"username", "auditor1"}, {"password", kAuditorPw}, {"roles", json::array({"role-auditor"})}});
    ASSERT_EQ(r.status, 201) << r.body.dump();
  }

  fs::path configFile() const { return tmp_.path() / "srv" / "nvr-server.json"; }

  // nvr-server 를 인자와 함께 한 번 돌려 종료 코드를 돌려준다.
  int runOnce(std::vector<std::string> args, const std::map<std::string, std::string>& env, const std::string& out) {
    args.insert(args.begin(), {"--config", nvr::test::utf8Path(configFile())});
    nvr::test::Process p(fs::path(NVR_SERVER_EXE), args, tmp_.path() / out, env);
    const auto rc = p.wait(120000);
    return rc ? *rc : -1;
  }

  std::vector<json> auditRows(const std::string& action) {
    const auto token = srv_->login("auditor1", kAuditorPw);
    EXPECT_FALSE(token.empty());
    auto r = http(srv_->apiPort(), "GET", "/api/v1/audit?action=" + action, token);
    EXPECT_EQ(r.status, 200) << r.body.dump();
    return r.body.is_array() ? r.body.get<std::vector<json>>() : std::vector<json>{};
  }

  nvr::test::TempDir tmp_;
  std::unique_ptr<ServerProcess> srv_;
};

}  // namespace

TEST_F(ConfigMacServer, OfflineEditRefusesStartUntilReseal) {
  srv_->kill();
  tamper(srv_->dataDir() / "nvr.db", "UPDATE users SET display_name='고친 이름' WHERE username='ops.admin'");

  // 재시작 거부 — 종료 코드 ≠ 0 · 로그 server.config_integrity_failed(바뀐 대상에 table:users)
  EXPECT_NE(runOnce({}, {}, "restart-refused.out"), 0);
  bool users_listed = false;
  for (const auto& l : srv_->logLines())
    if (l.value("event", "") == "server.config_integrity_failed")
      for (const auto& m : l.value("mismatched", json::array())) users_listed = users_listed || m == "table:users";
  EXPECT_TRUE(users_listed);

  // 우회 변수 없이는 거부(관리자로 도는 시험 환경이면 건너뛴다)
  const bool admin = runningAsLocalAdmin();
  if (!admin) {
    EXPECT_EQ(runOnce({"--reseal-config"}, {{"NVR_TEST_ASSUME_LOCAL_ADMIN", ""}}, "reseal-denied.out"), 1);
    EXPECT_TRUE(hasEvent(srv_->logLines(), "integrity.reseal_denied"));
    EXPECT_NE(runOnce({}, {}, "restart-still-refused.out"), 0);
  }

  ASSERT_EQ(runOnce({"--reseal-config"}, {{"NVR_TEST_ASSUME_LOCAL_ADMIN", "1"}}, "reseal.out"), 0);
  ASSERT_NO_THROW(srv_->start());

  EXPECT_FALSE(auditRows("integrity.failed").empty());
  const auto reseals = auditRows("config.reseal");
  EXPECT_GE(reseals.size(), admin ? 1u : 2u);  // 거부 · 성공 둘 다 남는다
}

TEST_F(ConfigMacServer, OnlineEditIsReported) {
  tamper(srv_->dataDir() / "nvr.db", "UPDATE users SET display_name='고친 이름' WHERE username='ops.admin'");
  EXPECT_TRUE(nvr::test::waitUntil([&] { return hasEvent(srv_->logLines(), "integrity.failed"); }));
  EXPECT_TRUE(nvr::test::waitUntil([&] { return !auditRows("integrity.failed").empty(); }));
}

TEST_F(ConfigMacServer, NormalWritesSurviveRestart) {
  // 서버 자신의 쓰기(사용자 · 카메라)는 기록에 반영돼 재시작이 통과한다 — 강제 종료여도.
  const auto admin = srv_->login(kAdminUser, kAdminPw);
  // 카메라 등록 대상은 카메라 대역 안이어야 한다(R15)
  ASSERT_EQ(http(srv_->apiPort(), "PUT", "/api/v1/system/camera-subnets", admin, {{"subnets", nlohmann::json::array({"10.0.0.0/8"})}}).status, 200);
  auto cam = http(srv_->apiPort(), "POST", "/api/v1/cameras", admin, {{"name", "cam1"}, {"host", "10.0.0.1"}});
  EXPECT_EQ(cam.status, 201) << cam.body.dump();
  srv_->kill();
  ASSERT_NO_THROW(srv_->start());
  EXPECT_FALSE(hasEvent(srv_->logLines(), "server.config_integrity_failed"));
}
