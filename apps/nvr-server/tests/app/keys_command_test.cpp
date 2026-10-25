// nvr-server keys <하위 명령>(PRD R1.5): 인자 검사와 로컬 관리자 확인. 실제 키 연산은 nvrstore 시험(keys_test)이 본다.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include "app/keys_platform.h"
#include "app/server.h"
#include "support/test_support.h"

using namespace nvr::server::app;

TEST(KeysCommand, BadArgumentsAreUsageErrors) {
  nvr::test::TempDir dir;
  Config cfg;
  cfg.data_dir = dir.path() / "data";
  cfg.key_store.provider = platformKwkProvider();
  EXPECT_EQ(runKeysCommand(cfg, {}), 2);
  EXPECT_EQ(runKeysCommand(cfg, {"format"}), 2);
  EXPECT_EQ(runKeysCommand(cfg, {"init", "--to", "x"}), 2);          // init 은 인자를 받지 않는다
  EXPECT_EQ(runKeysCommand(cfg, {"rotate-kwk"}), 2);                  // --to 필요
  EXPECT_EQ(runKeysCommand(cfg, {"escrow-export", "--out"}), 2);      // 값 없음
  EXPECT_EQ(runKeysCommand(cfg, {"restore", "--escrow", "e"}), 2);    // --backup 필요
  EXPECT_EQ(runKeysCommand(cfg, {"backup", "--passphrase", "p"}), 2);  // 패스프레이즈는 명령줄로 받지 않는다
  // 인자 오류는 키를 열기 전에 끝난다.
  EXPECT_FALSE(std::filesystem::exists(cfg.data_dir / "keys"));
}

TEST(KeysCommand, NonAdminIsRefusedOutsideTestMode) {
  std::string why;
  if (localAdminConsole(&why)) GTEST_SKIP() << "관리자 콘솔에서 도는 시험 — 거부 경로를 볼 수 없다";
  EXPECT_FALSE(why.empty());
  nvr::test::TempDir dir;
  Config cfg;
  cfg.data_dir = dir.path() / "data";
  cfg.key_store.provider = platformKwkProvider();
  EXPECT_EQ(runKeysCommand(cfg, {"init"}), 1);
  EXPECT_FALSE(std::filesystem::exists(cfg.data_dir / "keys" / "keys.db"));
}

#ifdef NVR_INSECURE_DEV
TEST(KeysCommand, TestModeInitSkipsAdminCheckAndCreatesKeyStore) {
  ASSERT_EQ(kc_init(), KC_OK);
  nvr::test::TempDir dir;
  Config cfg;
  cfg.data_dir = dir.path() / "data";
  cfg.test_mode = true;
  cfg.key_store.provider = kTestPassphraseProvider;
  cfg.key_store.test_passphrase = "시험 패스프레이즈";
  EXPECT_EQ(runKeysCommand(cfg, {"init"}), 0);
  EXPECT_TRUE(std::filesystem::exists(cfg.data_dir / "keys" / "keys.db"));
  // 다시 열어도 같은 키 저장소(같은 공급자 · 패스프레이즈)다.
  EXPECT_EQ(runKeysCommand(cfg, {"backup", "--dir", nvr::test::utf8Path(dir.path() / "bk"), "--retention-days", "1"}), 0);
}
#endif
