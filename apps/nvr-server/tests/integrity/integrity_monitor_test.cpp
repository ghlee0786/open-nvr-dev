// IntegrityMonitor(PRD R21.7 · R21.8) — 가짜 설치 폴더(실제 exe · dll · kcrypto.dll.hmac · LGPL 이름의 DLL)를 nvr-sign
// 개발 키로 서명하고 Mode::Dev 로 본다: own 변조 → 시동 거부, lgpl 변조 → certified 거부 · standard Modified(감사 1건 ·
// configuration "modified"), 운영 중 verifyNow · 주기 검사 · 설정 MAC 실패 → writesAllowed=false, 매니페스트 없음.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <fstream>

#include "auth/audit_log.h"
#include "db/database.h"
#include "integrity/config_mac.h"
#include "integrity/integrity_monitor.h"
#include "support/test_support.h"

using namespace nvr::server;
using integrity::IntegrityMonitor;
using nlohmann::json;
using nvr::integrity::Profile;
using nvr::integrity::Verdict;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

const char* const kOwnExe = "nvr-server.exe";
const char* const kOwnDll = "kcrypto.dll";
const char* const kLgplDll = "avutil-60.dll";  // nvr-sign 의 기본 lgpl 규칙(avutil*)

void flipByte(const fs::path& p, std::streamoff at = 100) {
  std::fstream f(p, std::ios::binary | std::ios::in | std::ios::out);
  ASSERT_TRUE(f) << p;
  f.seekg(at);
  char c = 0;
  ASSERT_TRUE(f.get(c)) << p;
  f.seekp(at);
  f.put(static_cast<char>(c ^ 0x01));
}

class Monitor : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK) << kc_last_error();
    dir_ = tmp_.path() / "install";
    fs::create_directories(dir_);
    // 실제 PE 파일을 제품 파일 자리에 둔다.
    fs::copy_file(NVR_SIGN_EXE, dir_ / kOwnExe);
    fs::copy_file(NVR_TEST_DLL_FILE, dir_ / kOwnDll);
    fs::copy_file(NVR_TEST_DLL_FILE, dir_ / kLgplDll);
    std::ofstream(dir_ / "kcrypto.dll.hmac", std::ios::binary) << std::string(64, '0');
    std::vector<uint8_t> key(32);
    ASSERT_EQ(kc_random(key.data(), key.size()), KC_OK);
    auth::AuditOptions ao;
    ao.node_id = "node-test";
    audit_ = auth::AuditLog::open(tmp_.path() / "audit.db", key, ao);
  }

  void sign() {
    nvr::test::Process p(fs::path(NVR_SIGN_EXE),
                         {"--dir", nvr::test::utf8Path(dir_), "--key", NVR_DEV_SIGNING_KEY, "--channel", "dev"},
                         tmp_.path() / "sign.out");
    ASSERT_EQ(p.wait(60000), 0);
  }

  std::unique_ptr<IntegrityMonitor> monitor(Profile profile, integrity::ConfigMacGuard* config = nullptr,
                                            std::chrono::milliseconds period = 24h, bool require_manifest = true) {
    IntegrityMonitor::Options o;
    o.install_dir = dir_;
    o.mode = nvr::integrity::Mode::Dev;
    o.require_manifest = require_manifest;
    o.profile = profile;
    o.period = period;
    return std::make_unique<IntegrityMonitor>(o, config, audit_.get());
  }

  std::vector<json> rows(const std::string& action) {
    auth::AuditQuery q;
    q.action = action;
    const json j = audit_->list(q);
    return j.is_array() ? j.get<std::vector<json>>() : std::vector<json>{};
  }

  nvr::test::TempDir tmp_;
  fs::path dir_;
  std::unique_ptr<auth::AuditLog> audit_;
};

}  // namespace

TEST_F(Monitor, CleanInstallPasses) {
  sign();
  auto m = monitor(Profile::Certified);
  EXPECT_EQ(m->startupCheck(), Verdict::Pass);
  const auto s = m->status();
  EXPECT_TRUE(s.ok);
  EXPECT_EQ(s.configuration, "evaluated");
  EXPECT_TRUE(m->writesAllowed());
  EXPECT_EQ(rows("integrity.check").size(), 1u);
  const json j = integrity::toJson(s);
  EXPECT_EQ(j["profile"], "certified");
  EXPECT_TRUE(j["product"]["signature_ok"].get<bool>());
  EXPECT_TRUE(j["product"]["issues"].empty());
  EXPECT_GT(j["checked_us"].get<int64_t>(), 0);
}

TEST_F(Monitor, OwnTamperRefusesAtStartupInBothProfiles) {
  sign();
  flipByte(dir_ / kOwnExe);
  EXPECT_EQ(monitor(Profile::Standard)->startupCheck(), Verdict::Refuse);
  EXPECT_EQ(monitor(Profile::Certified)->startupCheck(), Verdict::Refuse);
  EXPECT_EQ(rows("integrity.failed").size(), 2u);
}

TEST_F(Monitor, LgplTamperRefusedInCertified) {
  sign();
  flipByte(dir_ / kLgplDll);
  EXPECT_EQ(monitor(Profile::Certified)->startupCheck(), Verdict::Refuse);
}

TEST_F(Monitor, LgplTamperInStandardIsModifiedAndContinues) {
  sign();
  flipByte(dir_ / kLgplDll);
  auto m = monitor(Profile::Standard);
  EXPECT_EQ(m->startupCheck(), Verdict::Modified);
  const auto audited = rows("integrity.third_party_modified");
  ASSERT_EQ(audited.size(), 1u);
  EXPECT_NE(audited[0].dump().find(kLgplDll), std::string::npos) << audited[0].dump();
  EXPECT_TRUE(rows("integrity.failed").empty());

  const auto s = m->status();
  EXPECT_TRUE(s.ok);
  EXPECT_EQ(s.configuration, "modified");
  EXPECT_TRUE(m->writesAllowed());
  const json j = integrity::toJson(s);
  ASSERT_EQ(j["product"]["issues"].size(), 1u);
  EXPECT_EQ(j["product"]["issues"][0]["path"], kLgplDll);
  EXPECT_EQ(j["product"]["issues"][0]["scope"], "lgpl");
  EXPECT_EQ(j["product"]["issues"][0]["kind"], "modified");
}

TEST_F(Monitor, RuntimeTamperRestrictsWrites) {
  sign();
  auto m = monitor(Profile::Standard);
  ASSERT_EQ(m->startupCheck(), Verdict::Pass);
  EXPECT_TRUE(m->verifyNow().ok);
  EXPECT_TRUE(m->writesAllowed());

  flipByte(dir_ / kOwnDll);
  const auto s = m->verifyNow();
  EXPECT_FALSE(s.ok);
  EXPECT_FALSE(s.product.ok);
  EXPECT_FALSE(m->writesAllowed());
  EXPECT_FALSE(m->status().ok);
  EXPECT_EQ(rows("integrity.failed").size(), 1u);
}

TEST_F(Monitor, PeriodicCheckFindsTamper) {
  sign();
  auto m = monitor(Profile::Standard, nullptr, 20ms);
  ASSERT_EQ(m->startupCheck(), Verdict::Pass);
  m->start();
  EXPECT_TRUE(nvr::test::waitUntil([&] { return !rows("integrity.check").empty() && rows("integrity.check").size() > 1; }));
  flipByte(dir_ / kOwnExe);
  EXPECT_TRUE(nvr::test::waitUntil([&] { return !m->writesAllowed(); }));
  m->stop();
  EXPECT_FALSE(rows("integrity.failed").empty());
}

TEST_F(Monitor, MissingManifest) {
  // 개발 판 — 경고 뒤 계속(unverified), 감사는 남기지 않는다
  auto dev = monitor(Profile::Standard, nullptr, 24h, false);
  EXPECT_EQ(dev->startupCheck(), Verdict::Pass);
  EXPECT_EQ(dev->status().configuration, "unverified");
  EXPECT_TRUE(dev->status().ok);
  EXPECT_TRUE(rows("integrity.check").empty());
  // 설치판 — 거부
  EXPECT_EQ(monitor(Profile::Standard)->startupCheck(), Verdict::Refuse);
}

TEST_F(Monitor, ConfigMacFailureRestrictsWrites) {
  sign();
  const fs::path cfg = tmp_.path() / "nvr-server.json";
  std::ofstream(cfg, std::ios::binary) << R"({"product":{"profile":"standard"}})";
  auto db = db::Database::open(tmp_.path() / "nvr.db");
  std::vector<uint8_t> key(32);
  ASSERT_EQ(kc_random(key.data(), key.size()), KC_OK);
  integrity::ConfigMacGuard guard(*db, key, cfg);
  ASSERT_TRUE(guard.startupCheck().ok);

  auto m = monitor(Profile::Standard, &guard);
  ASSERT_EQ(m->startupCheck(), Verdict::Pass);
  EXPECT_TRUE(m->verifyNow().ok);

  std::ofstream(cfg, std::ios::binary | std::ios::app) << " ";
  const auto s = m->verifyNow();
  EXPECT_FALSE(s.ok);
  EXPECT_FALSE(s.config.ok);
  EXPECT_EQ(s.config.mismatched, std::vector<std::string>{"file:nvr-server.json"});
  EXPECT_FALSE(m->writesAllowed());
  const json j = integrity::toJson(s);
  EXPECT_FALSE(j["config"]["ok"].get<bool>());
}

TEST_F(Monitor, ConfigTamperCallbackRestrictsWrites) {
  sign();
  auto m = monitor(Profile::Standard);
  ASSERT_EQ(m->startupCheck(), Verdict::Pass);
  m->onConfigTamper(integrity::ConfigMacResult{false, false, {"table:users"}});
  EXPECT_FALSE(m->writesAllowed());
  EXPECT_FALSE(m->status().ok);
  const auto failed = rows("integrity.failed");
  ASSERT_EQ(failed.size(), 1u);
  EXPECT_EQ(failed[0]["target"], "config");
}
