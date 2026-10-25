// 설정 MAC(PRD R21.8) — 새 DB 봉인 · 자기 쓰기(upsert · exec) 뒤 대조 통과 · 다른 연결의 직접 고침 탐지 ·
// 설정 파일 1바이트 변경 · 기록 삭제 · 다른 키.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>
#include <sqlite3.h>

#include <algorithm>
#include <atomic>
#include <fstream>
#include <mutex>

#include "db/database.h"
#include "integrity/config_mac.h"
#include "nvrstore/keys.h"
#include "support/test_support.h"

using namespace nvr::server;
using integrity::ConfigMacGuard;
using integrity::ConfigMacResult;
namespace fs = std::filesystem;

namespace {

constexpr const char* kRecordKey = "config_mac/v1";

std::vector<uint8_t> randomKey() {
  std::vector<uint8_t> k(32);
  EXPECT_EQ(kc_random(k.data(), k.size()), KC_OK);
  return k;
}

bool has(const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); }

class ConfigMac : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    key_ = randomKey();
    db_ = db::Database::open(dbPath());
  }

  fs::path dbPath() const { return tmp_.path() / "nvr.db"; }

  // 서버 밖 연결(sqlite3 CLI 와 같다)로 SQL 을 실행한다.
  void externalExec(const std::string& sql) {
    sqlite3* raw = nullptr;
    const auto u8 = dbPath().u8string();
    ASSERT_EQ(sqlite3_open(std::string(u8.begin(), u8.end()).c_str(), &raw), SQLITE_OK);
    sqlite3_busy_timeout(raw, 5000);
    char* err = nullptr;
    const int rc = sqlite3_exec(raw, sql.c_str(), nullptr, nullptr, &err);
    const std::string msg = err ? err : "";
    sqlite3_free(err);
    sqlite3_close(raw);
    ASSERT_EQ(rc, SQLITE_OK) << msg;
  }

  // 감시 스레드가 부른 on_tamper 결과를 모은다.
  struct Tampers {
    std::mutex mu;
    std::vector<ConfigMacResult> got;
    size_t count() {
      std::lock_guard lk(mu);
      return got.size();
    }
    ConfigMacResult first() {
      std::lock_guard lk(mu);
      return got.at(0);
    }
  };
  void startWatching(ConfigMacGuard& g, Tampers& t) {
    g.start([&t](const ConfigMacResult& r) {
      std::lock_guard lk(t.mu);
      t.got.push_back(r);
    });
  }

  nvr::test::TempDir tmp_;
  std::vector<uint8_t> key_;
  std::unique_ptr<db::Database> db_;
};

}  // namespace

TEST_F(ConfigMac, FreshDatabaseIsSealed) {
  ConfigMacGuard g(*db_, key_, {});
  const auto r = g.startupCheck();
  EXPECT_TRUE(r.ok);
  EXPECT_TRUE(r.fresh_sealed);
  EXPECT_FALSE(db_->localGet(kRecordKey).empty());
  EXPECT_TRUE(g.verifyAll().ok);
  // 두 번째 시동은 봉인하지 않고 대조만 한다.
  ConfigMacGuard again(*db_, key_, {});
  const auto r2 = again.startupCheck();
  EXPECT_TRUE(r2.ok);
  EXPECT_FALSE(r2.fresh_sealed);
}

TEST_F(ConfigMac, OwnWritesKeepRecordCurrent) {
  Tampers t;
  {
    ConfigMacGuard g(*db_, key_, {});
    ASSERT_TRUE(g.startupCheck().ok);
    startWatching(g, t);
    // upsert(구독 콜백이 곧바로 갱신)
    db_->upsert("users", {{"id", "u1"}, {"username", "alice"}});
    db_->upsert("settings", {{"key", "security_policy"}, {"value", R"({"min_length":12})"}});
    EXPECT_TRUE(g.verifyAll().ok);
    // exec(통지 없음 — 감시 주기가 반영)
    db_->exec("UPDATE settings SET value=? WHERE key=?", {R"({"min_length":14})", "security_policy"});
    EXPECT_TRUE(nvr::test::waitUntil([&] { return g.verifyAll().ok; }));
    // 멈추기 직전의 자기 쓰기도 stop 이 남긴다.
    db_->exec("UPDATE users SET display_name=? WHERE id=?", {"앨리스", "u1"});
    g.stop();
    EXPECT_TRUE(g.verifyAll().ok);
  }
  EXPECT_EQ(t.count(), 0u);
  // 재시작(같은 DB 를 다시 연다)
  db_.reset();
  db_ = db::Database::open(dbPath());
  ConfigMacGuard g2(*db_, key_, {});
  const auto r = g2.startupCheck();
  EXPECT_TRUE(r.ok) << (r.mismatched.empty() ? "" : r.mismatched[0]);
  EXPECT_FALSE(r.fresh_sealed);
}

TEST_F(ConfigMac, ExternalEditIsDetectedAndRecordKept) {
  ConfigMacGuard g(*db_, key_, {});
  ASSERT_TRUE(g.startupCheck().ok);
  Tampers t;
  startWatching(g, t);
  db_->upsert("users", {{"id", "u1"}, {"username", "alice"}});
  ASSERT_TRUE(g.verifyAll().ok);
  const std::string sealed = db_->localGet(kRecordKey);

  externalExec("UPDATE users SET username='mallory' WHERE id='u1'");
  ASSERT_TRUE(nvr::test::waitUntil([&] { return t.count() > 0; }));
  const auto r = t.first();
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(has(r.mismatched, "table:users"));
  EXPECT_FALSE(g.lastResult().ok);
  // 탐지 뒤의 자기 쓰기로도 기록을 덮어쓰지 않는다(다시 봉인은 --reseal-config 뿐).
  db_->upsert("settings", {{"key", "x"}, {"value", "1"}});
  db_->exec("UPDATE settings SET value='2' WHERE key='x'");
  g.stop();
  EXPECT_EQ(db_->localGet(kRecordKey), sealed);
  EXPECT_EQ(t.count(), 1u);  // 한 번만 알린다
  EXPECT_TRUE(has(g.verifyAll().mismatched, "table:users"));

  // 다시 봉인하면 통과한다.
  g.resealAll();
  EXPECT_TRUE(g.verifyAll().ok);
}

TEST_F(ConfigMac, ConfigFileByteChangeIsDetected) {
  const fs::path file = tmp_.path() / "nvr-server.json";
  std::ofstream(file, std::ios::binary) << R"({"data_dir":"data"})";
  ConfigMacGuard g(*db_, key_, file);
  ASSERT_TRUE(g.startupCheck().fresh_sealed);
  ASSERT_TRUE(g.verifyAll().ok);
  Tampers t;
  startWatching(g, t);

  std::ofstream(file, std::ios::binary) << R"({"data_dir":"datb"})";
  const auto r = g.verifyAll();
  EXPECT_FALSE(r.ok);
  ASSERT_EQ(r.mismatched.size(), 1u);
  EXPECT_EQ(r.mismatched[0], "file:nvr-server.json");
  // 운영 중 감시도 파일을 본다.
  ASSERT_TRUE(nvr::test::waitUntil([&] { return t.count() > 0; }));
  EXPECT_TRUE(has(t.first().mismatched, "file:nvr-server.json"));
}

TEST_F(ConfigMac, MissingRecordWithUsersFails) {
  {
    ConfigMacGuard g(*db_, key_, {});
    ASSERT_TRUE(g.startupCheck().ok);
  }
  db_->upsert("users", {{"id", "u1"}, {"username", "alice"}});
  db_->exec("DELETE FROM cluster_state WHERE key=?", {kRecordKey});
  ConfigMacGuard g(*db_, key_, {});
  const auto r = g.startupCheck();
  EXPECT_FALSE(r.ok);
  EXPECT_FALSE(r.fresh_sealed);
  EXPECT_EQ(r.mismatched, std::vector<std::string>{"record:missing"});
  EXPECT_TRUE(db_->localGet(kRecordKey).empty());  // 봉인하지 않는다
}

TEST_F(ConfigMac, OtherKeyDoesNotMatch) {
  const fs::path file = tmp_.path() / "nvr-server.json";
  std::ofstream(file, std::ios::binary) << "{}";
  ConfigMacGuard g(*db_, key_, file);
  ASSERT_TRUE(g.startupCheck().ok);
  ConfigMacGuard other(*db_, randomKey(), file);
  const auto r = other.startupCheck();
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(has(r.mismatched, "file:nvr-server.json"));
  for (const auto& t : integrity::protectedTables()) EXPECT_TRUE(has(r.mismatched, "table:" + t)) << t;
}

TEST_F(ConfigMac, KeyComesFromKeyStoreNodeKey) {
  fs::create_directories(tmp_.path() / "keys");
  auto ks = nvr::store::KeyStore::openOrCreate(tmp_.path() / "keys" / "kek.bin", "시험 패스프레이즈", 1000);
  const auto k1 = integrity::loadConfigMacKey(*ks);
  const auto k2 = integrity::loadConfigMacKey(*ks);
  EXPECT_EQ(k1.size(), 32u);
  EXPECT_EQ(k1, k2);
  ConfigMacGuard g(*db_, k1, {});
  EXPECT_TRUE(g.startupCheck().ok);
}
