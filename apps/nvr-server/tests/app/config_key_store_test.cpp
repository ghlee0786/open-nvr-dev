// 설정의 키 저장소 · 시험 모드(PRD R1.5 · R14, 작업 목록 A1): key_store{provider, test_passphrase} · test_mode ·
// time.ntp_servers 를 읽고, 운영 빌드는 시험 모드 구성을 거부한다. 운영 빌드 쪽 판정은 어느 빌드에서든
// testModeRefusal(cfg, false) 로 직접 본다.
#include <gtest/gtest.h>

#include <fstream>

#include <nlohmann/json.hpp>

#include "app/config.h"
#include "app/keys_platform.h"
#include "support/test_support.h"

namespace fs = std::filesystem;
using nlohmann::json;
using namespace nvr::server::app;

namespace {

Config load(const nvr::test::TempDir& dir, json extra) {
  json j = {{"data_dir", "data"}};
  j.update(extra);
  const fs::path f = dir.path() / "nvr-server.json";
  std::ofstream(f, std::ios::binary) << j.dump();
  return loadConfig(f);
}

}  // namespace

TEST(ConfigKeyStore, ReadsKeyStoreTestModeAndNtpServers) {
  nvr::test::TempDir dir;
  const Config c = load(dir, {{"test_mode", true},
                              {"key_store", {{"provider", "test-passphrase"}, {"test_passphrase", "시험"}}},
                              {"time", {{"ntp_servers", {"ntp1.example", "ntp2.example:123"}}}}});
  EXPECT_TRUE(c.test_mode);
  EXPECT_EQ(c.key_store.provider, "test-passphrase");
  ASSERT_TRUE(c.key_store.test_passphrase);
  EXPECT_EQ(*c.key_store.test_passphrase, "시험");
  EXPECT_EQ(c.time.ntp_servers, (std::vector<std::string>{"ntp1.example", "ntp2.example:123"}));
}

TEST(ConfigKeyStore, DefaultsToPlatformProviderAndIgnoresOldPassphraseKeys) {
  nvr::test::TempDir dir;
  // 1판의 kek_passphrase · kek_iterations 는 읽지 않는다.
  const Config c = load(dir, {{"kek_passphrase", "옛 패스프레이즈"}, {"kek_iterations", 1000}});
  EXPECT_FALSE(c.test_mode);
  EXPECT_EQ(c.key_store.provider, platformKwkProvider());
  EXPECT_FALSE(c.key_store.test_passphrase);
  EXPECT_TRUE(c.time.ntp_servers.empty());
  EXPECT_FALSE(testModeRefusal(c, false));
  EXPECT_FALSE(testModeRefusal(c, true));
}

TEST(ConfigKeyStore, TestModeWithPassphraseDefaultsToTestProvider) {
  nvr::test::TempDir dir;
  const Config c = load(dir, {{"test_mode", true}, {"key_store", {{"test_passphrase", "시험"}}}});
  EXPECT_EQ(c.key_store.provider, kTestPassphraseProvider);
}

TEST(ConfigKeyStore, RejectsProviderOfAnotherPlatform) {
  nvr::test::TempDir dir;
  const std::string other = std::string(platformKwkProvider()) == "dpapi-machine" ? "systemd-creds" : "dpapi-machine";
  EXPECT_THROW(load(dir, {{"key_store", {{"provider", other}}}}), std::runtime_error);
  EXPECT_THROW(load(dir, {{"key_store", {{"provider", "tpm"}}}}), std::runtime_error);
}

TEST(ConfigKeyStore, ProductionBuildRefusesTestPassphrase) {
  // 운영 구성 + test_passphrase → 시작 거부(운영 빌드 판정).
  Config c;
  c.key_store.provider = platformKwkProvider();
  c.key_store.test_passphrase = "시험";
  EXPECT_TRUE(testModeRefusal(c, false));
  c.test_mode = true;
  EXPECT_TRUE(testModeRefusal(c, false));
  c.key_store.provider = kTestPassphraseProvider;
  EXPECT_TRUE(testModeRefusal(c, false));

  Config only_mode;
  only_mode.key_store.provider = platformKwkProvider();
  only_mode.test_mode = true;
  EXPECT_TRUE(testModeRefusal(only_mode, false));

  Config only_provider;
  only_provider.key_store.provider = kTestPassphraseProvider;
  EXPECT_TRUE(testModeRefusal(only_provider, false));
}

TEST(ConfigKeyStore, DevBuildNeedsTestModeForTestPassphrase) {
  Config c;
  c.key_store.provider = kTestPassphraseProvider;
  c.key_store.test_passphrase = "시험";
  EXPECT_TRUE(testModeRefusal(c, true));  // 운영 구성(test_mode 없음) + test_passphrase
  c.test_mode = true;
  EXPECT_FALSE(testModeRefusal(c, true));
  c.key_store.test_passphrase = "";
  EXPECT_TRUE(testModeRefusal(c, true));  // 패스프레이즈 없는 test-passphrase 공급자
  c.key_store.test_passphrase.reset();
  EXPECT_TRUE(testModeRefusal(c, true));

  Config platform;
  platform.key_store.provider = platformKwkProvider();
  platform.test_mode = true;  // 시험 모드만 켜고 플랫폼 공급자를 쓰는 것은 개발 빌드에서 받는다
  EXPECT_FALSE(testModeRefusal(platform, true));
}

TEST(ConfigKeyStore, BuildFlagMatchesCompileDefinition) {
#ifdef NVR_INSECURE_DEV
  EXPECT_TRUE(insecureDevBuild());
#else
  EXPECT_FALSE(insecureDevBuild());
#endif
}

// 사이트(관제센터) 이름 — site.name(PRD R12.2 로그인 응답의 site.name). 없으면 빈 문자열.
TEST(ConfigSite, ReadsSiteNameAndDefaultsToEmpty) {
  nvr::test::TempDir dir;
  EXPECT_EQ(load(dir, {{"site", {{"name", "관제센터 A"}}}}).site.name, "관제센터 A");
  EXPECT_EQ(load(dir, json::object()).site.name, "");
}

// 볼륨 목록(R2.6 spare · R22.13 --setup 할당): role spare 는 spare_volumes 로, 나머지는 volumes 로 가고 max_use_pct 는 volumes 와
// 같은 순서로 읽는다(spare 의 값은 넣지 않음 — applyFirstStartSettings 가 volumes[i] 와 짝지어 쓴다).
TEST(ConfigVolumes, SpareVolumesAndMaxUsePctKeepTheRecordOrder) {
  nvr::test::TempDir dir;
  const Config c = load(dir, {{"volumes", json::array({json{{"path", "a"}, {"max_use_pct", 80}},
                                                       json{{"path", "s"}, {"role", "spare"}, {"max_use_pct", 70}},
                                                       "b"})}});
  EXPECT_EQ(c.volumes, (std::vector<fs::path>{dir.path() / "a", dir.path() / "b"}));
  EXPECT_EQ(c.spare_volumes, (std::vector<fs::path>{dir.path() / "s"}));
  EXPECT_EQ(c.volume_max_use_pct, (std::vector<int>{80, 0}));
}
