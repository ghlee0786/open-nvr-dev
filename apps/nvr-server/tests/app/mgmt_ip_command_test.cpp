// nvr-server admin mgmt-ip(PRD R8.7 관리 단말 IP 로컬 복구, 작업 목록 U3): 인자 검사 · OS 관리자 아님 거부 · 추가 뒤
// 그 IP 의 관리 로그인 · 감사 mgmt_ip.recover · 설정 MAC 재봉인.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <cstdlib>
#include <fstream>

#include "app/mgmt_ip_command.h"
#include "auth/audit_log.h"
#include "auth/auth_service.h"
#include "db/database.h"
#include "integrity/audit_key.h"
#include "integrity/config_mac.h"
#include "integrity/reseal_command.h"
#include "nvrcore/edition.h"
#include "nvrcore/uuid.h"
#include "nvrstore/keys.h"
#include "support/test_kwk.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;

namespace {

constexpr const char* kAdminPw = "Adm1n!pass";
constexpr const char* kTerminal = "10.1.2.3";

void setEnv(const char* name, const char* value) {
#ifdef _WIN32
  _putenv_s(name, value ? value : "");
#else
  if (value)
    setenv(name, value, 1);
  else
    unsetenv(name);
#endif
}

class MgmtIpCommandTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    db_ = db::Database::open(dir_.path() / "nvr.db");
    keys_ = nvr::test::openTestKeyStore(dir_.path(), nvr::Uuid::generate().str());
    cfg_.data_dir = dir_.path();
    cfg_.config_file = dir_.path() / "nvr-server.json";
    std::ofstream(cfg_.config_file) << "{}";
    auth::AuthOptions o{1000};
    o.background = false;
    auth_ = std::make_unique<auth::AuthService>(*db_, o);
    auth_->bootstrapAdmin(kAdminPw);  // role-sysadmin — 관리 단말 목록을 본다
    integrity::ConfigMacGuard(*db_, integrity::loadConfigMacKey(*keys_), cfg_.config_file).resealAll();
  }
  void TearDown() override {
    setEnv("SSH_CONNECTION", nullptr);
    setEnv("NVR_TEST_ASSUME_LOCAL_ADMIN", nullptr);
  }

  int run(std::vector<std::string> args) { return app::runMgmtIpCommand(cfg_, *db_, *keys_, args); }
  auth::LoginResult loginFrom(const std::string& ip) {
    return auth_->login(auth::LoginAttempt{"admin", kAdminPw, ip});
  }
  json auditRows(const std::string& action) {
    auth::AuditLog audit(*db_, integrity::loadAuditKey(*keys_));
    auth::AuditQuery q;
    q.action = action;
    json rows = audit.list(q);
    // nvr.db 감사 표(서버 · 로컬 CLI 가 쓰는 표)는 result · reason · detail 을 detail 열의 {result, reason, detail} 로 싣는다.
    for (auto& r : rows) {
      if (!r["detail"].is_string()) continue;
      json d = json::parse(r["detail"].get<std::string>(), nullptr, false);
      if (!d.is_object()) continue;
      r["result"] = d.value("result", "ok");
      r["reason"] = d.value("reason", "");
      r["detail"] = d.value("detail", json());
    }
    return rows;
  }

  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<nvr::store::KeyStore> keys_;
  app::Config cfg_;
  std::unique_ptr<auth::AuthService> auth_;
};

}  // namespace

TEST_F(MgmtIpCommandTest, BadArgumentsAreUsageErrors) {
  EXPECT_EQ(run({}), 2);
  EXPECT_EQ(run({"clear"}), 2);
  EXPECT_EQ(run({"list", "x"}), 2);
  EXPECT_EQ(run({"add"}), 2);
  EXPECT_EQ(run({"add", kTerminal, "--label"}), 2);         // 값 없음
  EXPECT_EQ(run({"remove", kTerminal, "--label", "x"}), 2);  // remove 는 선택을 받지 않는다
  EXPECT_EQ(run({"add", kTerminal, "--passphrase", "p"}), 2);  // KEK 패스프레이즈를 받지 않는다
}

// 로컬 콘솔의 OS 관리자가 아니면 바꾸지 않고 거부를 감사에 남긴다. Windows 는 승격되지 않은(또는 콘솔 세션이 아닌) 시험 프로세스
// 자신으로 본다.
TEST_F(MgmtIpCommandTest, NonLocalAdminIsRefusedAndAudited) {
  setEnv("NVR_TEST_ASSUME_LOCAL_ADMIN", nullptr);
#ifdef _WIN32
  if (integrity::checkLocalAdmin().ok) GTEST_SKIP() << "시험이 로컬 콘솔의 관리자로 돈다 — 거부 경로를 볼 수 없다";
#else
  setEnv("SSH_CONNECTION", "192.0.2.1 50000 192.0.2.2 22");  // root 여도 원격 세션이면 거부(아니면 not_admin)
#endif
  EXPECT_EQ(run({"add", kTerminal}), 1);
  EXPECT_FALSE(auth::AuthService::mgmtTerminalAllows(auth_->mgmtTerminals(), kTerminal, false));
  auto rows = auditRows("mgmt_ip.recover");
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0]["result"], "denied");
  EXPECT_EQ(rows[0]["reason"], integrity::checkLocalAdmin().how) << rows[0].dump();
  EXPECT_EQ(rows[0]["target"], kTerminal);
  EXPECT_FALSE(rows[0]["username"].get<std::string>().empty());  // OS 사용자
}

// 관리 단말 밖에서 거부되던 관리자가 로컬 복구로 IP 를 더한 뒤 그 IP 에서 로그인한다. 감사 mgmt_ip.recover · 재봉인.
TEST_F(MgmtIpCommandTest, AddLetsAdminLogInFromThatIpAndAudits) {
  if (!nvr::Edition::current().isDev()) GTEST_SKIP() << "NVR_TEST_ASSUME_LOCAL_ADMIN 은 개발 판만 따른다";
  setEnv("NVR_TEST_ASSUME_LOCAL_ADMIN", "1");
  EXPECT_EQ(loginFrom(kTerminal).error, "mgmt_ip_not_registered");

  EXPECT_EQ(run({"add", "10.0.0.0/8"}), 1);  // 단일 호스트만
  EXPECT_EQ(run({"add", kTerminal, "--label", "복구 단말"}), 0);
  auto r = loginFrom(kTerminal);
  EXPECT_TRUE(r) << r.error;
  EXPECT_EQ(run({"list"}), 0);

  auto rows = auditRows("mgmt_ip.recover");
  ASSERT_EQ(rows.size(), 2u);
  const json& ok = rows[0]["result"] == "ok" ? rows[0] : rows[1];
  const json& bad = rows[0]["result"] == "ok" ? rows[1] : rows[0];
  EXPECT_EQ(ok["result"], "ok");
  EXPECT_EQ(ok["target"], kTerminal);
  EXPECT_EQ(auth::auditCategoryOf("mgmt_ip.recover"), "perm");
  EXPECT_FALSE(ok["username"].get<std::string>().empty());
  EXPECT_EQ(ok["detail"]["local_admin"], "test_assume");
  EXPECT_EQ(ok["detail"]["resealed"], true);
  EXPECT_EQ(bad["result"], "denied");
  EXPECT_EQ(bad["reason"], "single_host_only");
  // 바꾸기 전에 봉인과 맞았으므로 다시 봉인했다 — 다음 시동의 설정 MAC 검사가 통과한다.
  EXPECT_TRUE(integrity::ConfigMacGuard(*db_, integrity::loadConfigMacKey(*keys_), cfg_.config_file).verifyAll().ok);

  EXPECT_EQ(run({"remove", kTerminal}), 0);
  EXPECT_EQ(loginFrom(kTerminal).error, "mgmt_ip_not_registered");
  ASSERT_EQ(auditRows("mgmt_ip.remove").size(), 1u);
}
