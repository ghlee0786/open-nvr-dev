// nvr-server --audit-event system.uninstall|system.reinstall(인증 기준 V4 · V12 — 설치 관리자의 제거 · 재설치 감사):
// 인자 검사와, 서버와 같은 감사 체인에 security 분류 행이 남는지 본다.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <cstdlib>

#include "app/install_audit.h"
#include "app/keys_platform.h"
#include "app/node_keys.h"
#include "app/server.h"
#include "auth/audit_log.h"
#include "app/node_audit.h"
#include "support/test_support.h"

using namespace nvr::server;
using namespace nvr::server::app;

TEST(InstallAudit, ArgumentsAreChecked) {
  EXPECT_FALSE(parseInstallAuditArgs({}));
  EXPECT_FALSE(parseInstallAuditArgs({"system.upgrade"}));
  EXPECT_FALSE(parseInstallAuditArgs({"system.uninstall", "--reason"}));
  EXPECT_FALSE(parseInstallAuditArgs({"system.uninstall", "extra"}));
  const auto a = parseInstallAuditArgs({"system.reinstall", "--reason", "keep-data"});
  ASSERT_TRUE(a);
  EXPECT_EQ(a->action, "system.reinstall");
  EXPECT_EQ(a->reason, "keep-data");
  EXPECT_TRUE(parseInstallAuditArgs({"system.uninstall"}));
}

TEST(InstallAudit, WritesSecurityRowsInServerAuditChain) {
  ASSERT_EQ(kc_init(), KC_OK);
#ifdef _WIN32
  _putenv_s("NVR_TEST_ASSUME_LOCAL_ADMIN", "1");
#else
  setenv("NVR_TEST_ASSUME_LOCAL_ADMIN", "1", 1);
#endif
  nvr::test::TempDir dir;
  Config cfg;
  cfg.data_dir = dir.path() / "data";
  // 서버 시험(tests/integration/server_env.cpp)과 같은 키 공급자 — 개발 빌드는 시험 패스프레이즈, 아니면 이 플랫폼의 공급자.
#ifdef NVR_INSECURE_DEV
  cfg.test_mode = true;
  cfg.key_store.provider = kTestPassphraseProvider;
  cfg.key_store.test_passphrase = "시험 패스프레이즈";
#else
  cfg.key_store.provider = platformKwkProvider();
#endif
  std::filesystem::create_directories(cfg.data_dir);

  {
    auto opened = openKeys(cfg);
    EXPECT_EQ(runInstallAudit(cfg, *opened.db, *opened.keys, {"system.uninstall", "purge-data"}), 0);
    EXPECT_EQ(runInstallAudit(cfg, *opened.db, *opened.keys, {"system.reinstall", ""}), 0);
  }

  auto opened = openKeys(cfg);
  const auto audit_owner = openCommandAudit(cfg, *opened.db, *opened.keys);  // 서버와 같은 audit.db(ⓐ2)
  auth::AuditLog& audit = *audit_owner;
  EXPECT_TRUE(audit.verifyChain());
  for (const char* action : {"system.uninstall", "system.reinstall"}) {
    auth::AuditQuery q;
    q.action = action;
    const auto rows = audit.list(q);
    ASSERT_EQ(rows.size(), 1u) << action << " " << rows.dump();
    EXPECT_EQ(rows[0]["target"], "nvr-server");
  }
  auth::AuditQuery q;
  q.action = "system.uninstall";
  EXPECT_NE(audit.list(q).dump().find("purge-data"), std::string::npos);
#ifdef _WIN32
  _putenv_s("NVR_TEST_ASSUME_LOCAL_ADMIN", "");
#else
  unsetenv("NVR_TEST_ASSUME_LOCAL_ADMIN");
#endif
}
