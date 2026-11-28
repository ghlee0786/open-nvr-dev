// nvr-server --migrate · --upgrade-precheck(PRD R22.12 업그레이드 1 · 5, R22.6) — 설치판이 부르는 업그레이드 명령.
#include <gtest/gtest.h>

#include <sstream>

#include <nlohmann/json.hpp>
#include <sqlite3.h>

#include "app/upgrade_commands.h"
#include "db/database.h"
#include "support/test_support.h"

namespace fs = std::filesystem;
using nlohmann::json;
using namespace nvr::server;

namespace {

void sql(const fs::path& db_path, const std::string& q) {
  sqlite3* db = nullptr;
  const auto u8 = db_path.u8string();
  ASSERT_EQ(sqlite3_open(std::string(u8.begin(), u8.end()).c_str(), &db), SQLITE_OK);
  char* err = nullptr;
  const int rc = sqlite3_exec(db, q.c_str(), nullptr, nullptr, &err);
  const std::string msg = err ? err : "";
  sqlite3_free(err);
  sqlite3_close(db);
  ASSERT_EQ(rc, SQLITE_OK) << msg;
}

json runJson(int (*fn)(const app::Config&, std::ostream&), const app::Config& cfg, int* rc) {
  std::ostringstream os;
  *rc = fn(cfg, os);
  return json::parse(os.str(), nullptr, false);
}

app::Config cfgAt(const fs::path& dir) {
  app::Config c;
  c.data_dir = dir;
  return c;
}

}  // namespace

// --migrate: 이미 이 판의 스키마면 0 이고 {from, to} 가 같다. 실행 파일보다 새 스키마(되돌린 판으로 덮어 깐 경우)는 손대지 않고 1.
// nvr.db 가 없으면 1(업그레이드에서만 부른다).
TEST(UpgradeCommands, MigrateReportsFromToAndRefusesNewerSchemaOrMissingDb) {
  nvr::test::TempDir tmp;
  const auto cfg = cfgAt(tmp.path());
  int rc = -1;
  json j = runJson(app::runMigrateCommand, cfg, &rc);
  EXPECT_EQ(rc, 1);
  EXPECT_EQ(j["reason"], "no_database");

  db::Database::open(tmp.path() / "nvr.db");
  j = runJson(app::runMigrateCommand, cfg, &rc);
  EXPECT_EQ(rc, 0) << j;
  EXPECT_EQ(j["from"], db::Database::schemaVersion());
  EXPECT_EQ(j["to"], db::Database::schemaVersion());

  sql(tmp.path() / "nvr.db", "INSERT INTO schema_migrations(id, applied_us) VALUES(9999, 0)");
  j = runJson(app::runMigrateCommand, cfg, &rc);
  EXPECT_EQ(rc, 1);
  EXPECT_EQ(j["reason"], "newer_schema");
  EXPECT_EQ(j["from"], 9999);
}

// 판정(순수 함수): 단일 · 증인 · Standby 는 진행, 이중화 Active 는 멈춤(먼저 수동 전환), 새 판보다 새 스키마(낮은 판으로 덮어 깔기)는
// 멈춤. 이중화 member 인데 마지막 상태 기록이 없으면(이 기록을 남기기 전 판) 진행하되 경고를 단다.
TEST(UpgradeCommands, PrecheckDecision) {
  const int64_t v = db::Database::schemaVersion();
  auto check = [&](app::PrecheckFacts f) { return app::upgradePrecheck(f); };
  EXPECT_TRUE(check({"member", false, "", v, v}).ok);           // 단일
  EXPECT_TRUE(check({"witness", true, "", v, v}).ok);           // 증인
  EXPECT_TRUE(check({"member", true, "standby", v, v}).ok);     // 이중화 Standby
  const auto active = check({"member", true, "active", v, v});  // 이중화 Active
  EXPECT_FALSE(active.ok);
  EXPECT_EQ(active.reason, "active_node");
  EXPECT_NE(active.message.find("수동 전환"), std::string::npos);
  const auto unknown = check({"member", true, "", v, v});
  EXPECT_TRUE(unknown.ok);
  EXPECT_EQ(unknown.reason, "state_unknown");
  const auto newer = check({"member", false, "", v + 1, v});
  EXPECT_FALSE(newer.ok);
  EXPECT_EQ(newer.reason, "newer_schema");
}

// --upgrade-precheck 는 도는 옛 서버의 nvr.db 를 읽기만 한다(이전 · 시드 없음): 스키마 번호와 로컬 값 cluster.last_state 를 본다.
TEST(UpgradeCommands, PrecheckReadsTheRunningNodeStateWithoutMigrating) {
  nvr::test::TempDir tmp;
  auto cfg = cfgAt(tmp.path());
  cfg.cluster.peers = {"https://peer:7444"};
  cfg.cluster.peer_ids = {"node-b"};
  {
    auto db = db::Database::open(tmp.path() / "nvr.db");
    db->localSet("cluster.last_state", R"({"state":"active","epoch":7})");
  }
  int rc = -1;
  json j = runJson(app::runUpgradePrecheckCommand, cfg, &rc);
  EXPECT_EQ(rc, 1) << j;
  EXPECT_EQ(j["reason"], "active_node");

  {
    auto db = db::Database::open(tmp.path() / "nvr.db");
    db->localSet("cluster.last_state", R"({"state":"standby","epoch":8})");
  }
  j = runJson(app::runUpgradePrecheckCommand, cfg, &rc);
  EXPECT_EQ(rc, 0) << j;

  // 새 설치(nvr.db 없음)는 확인할 것이 없다
  nvr::test::TempDir fresh;
  j = runJson(app::runUpgradePrecheckCommand, cfgAt(fresh.path()), &rc);
  EXPECT_EQ(rc, 0) << j;
  EXPECT_FALSE(fs::exists(fresh.path() / "nvr.db"));  // 읽기만 — 만들지 않는다
}
