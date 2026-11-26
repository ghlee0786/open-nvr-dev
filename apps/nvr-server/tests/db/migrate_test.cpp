#include <gtest/gtest.h>
#include <sqlite3.h>

#include <algorithm>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "db/database.h"
#include "db/migrate.h"
#include "support/test_support.h"

using nvr::server::db::applyMigrations;
using nvr::server::db::builtinMigrations;
using nvr::server::db::Database;
using nvr::server::db::Migration;

namespace {

struct SqliteCloser {
  void operator()(sqlite3* db) const { sqlite3_close_v2(db); }
};
using SqlitePtr = std::unique_ptr<sqlite3, SqliteCloser>;

class MigrateTest : public ::testing::Test {
 protected:
  nvr::test::TempDir dir_;

  SqlitePtr raw(const char* name = "raw.db") {
    sqlite3* db = nullptr;
    const auto u8 = (dir_.path() / name).u8string();
    EXPECT_EQ(sqlite3_open(std::string(u8.begin(), u8.end()).c_str(), &db), SQLITE_OK);
    return SqlitePtr(db);
  }

  static std::vector<int64_t> ints(sqlite3* db, const char* sql) {
    sqlite3_stmt* st = nullptr;
    EXPECT_EQ(sqlite3_prepare_v2(db, sql, -1, &st, nullptr), SQLITE_OK) << sqlite3_errmsg(db);
    std::vector<int64_t> out;
    while (sqlite3_step(st) == SQLITE_ROW) out.push_back(sqlite3_column_int64(st, 0));
    sqlite3_finalize(st);
    return out;
  }
  static std::vector<int64_t> applied(sqlite3* db) { return ints(db, "SELECT id FROM schema_migrations ORDER BY id"); }
  static bool hasTable(sqlite3* db, const std::string& name) {
    const std::string sql = "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='" + name + "'";
    return ints(db, sql.c_str()) == std::vector<int64_t>{1};
  }
};

std::vector<int64_t> ids(std::span<const Migration> list) {
  std::vector<int64_t> out;
  for (const auto& m : list) out.push_back(m.id);
  return out;
}

TEST_F(MigrateTest, EmptyDatabaseAppliesEveryBuiltinMigration) {
  const auto builtin = builtinMigrations();
  ASSERT_FALSE(builtin.empty());
  EXPECT_EQ(builtin[0].id, 1);
  EXPECT_EQ(builtin[0].name, "0001_base");
  EXPECT_NE(builtin[0].sql.find("CREATE TABLE cameras"), std::string_view::npos);

  auto db = Database::open(dir_.path() / "nvr.db");
  std::vector<int64_t> got;
  for (const auto& r : db->query("SELECT id FROM schema_migrations ORDER BY id")) got.push_back(r["id"].get<int64_t>());
  EXPECT_EQ(got, ids(builtin));
  EXPECT_EQ(db->query("PRAGMA user_version")[0]["user_version"], 1);
}

TEST_F(MigrateTest, ReopeningChangesNothing) {
  auto first = Database::open(dir_.path() / "nvr.db");
  const auto before = first->query("SELECT id, applied_us FROM schema_migrations ORDER BY id");
  first.reset();
  auto second = Database::open(dir_.path() / "nvr.db");
  EXPECT_EQ(second->query("SELECT id, applied_us FROM schema_migrations ORDER BY id"), before);

  // 원시 연결로도 다시 적용할 것이 없다.
  second.reset();
  auto db = raw("nvr.db");
  EXPECT_TRUE(applyMigrations(db.get(), builtinMigrations()).empty());
}

TEST_F(MigrateTest, DatabaseWithOnlyFirstMigrationGetsTheRest) {
  auto db = raw();
  const Migration first[] = {{1, "0001_a", "CREATE TABLE a(x INTEGER);"}};
  EXPECT_EQ(applyMigrations(db.get(), first), std::vector<int>{1});

  const Migration all[] = {{3, "0003_c", "CREATE TABLE c(x INTEGER);"},
                           {1, "0001_a", "CREATE TABLE a(x INTEGER);"},
                           {2, "0002_b", "CREATE TABLE b(x INTEGER);"}};
  EXPECT_EQ(applyMigrations(db.get(), all), (std::vector<int>{2, 3}));  // 번호 오름차순으로 적용한다
  EXPECT_EQ(applied(db.get()), (std::vector<int64_t>{1, 2, 3}));
  EXPECT_TRUE(hasTable(db.get(), "b"));
  EXPECT_TRUE(hasTable(db.get(), "c"));
  EXPECT_TRUE(applyMigrations(db.get(), all).empty());
}

TEST_F(MigrateTest, MissingNumberInTheMiddleIsStillApplied) {
  // 다른 갈래의 0003 이 먼저 합쳐져 적용된 뒤 0002 가 들어온 경우 — 가장 높은 번호가 아니라 집합으로 비교한다.
  auto db = raw();
  const Migration early[] = {{1, "0001_a", "CREATE TABLE a(x INTEGER);"}, {3, "0003_c", "CREATE TABLE c(x INTEGER);"}};
  EXPECT_EQ(applyMigrations(db.get(), early), (std::vector<int>{1, 3}));

  const Migration later[] = {{1, "0001_a", "CREATE TABLE a(x INTEGER);"},
                             {2, "0002_b", "CREATE TABLE b(x INTEGER);"},
                             {3, "0003_c", "CREATE TABLE c(x INTEGER);"}};
  EXPECT_EQ(applyMigrations(db.get(), later), std::vector<int>{2});
  EXPECT_EQ(applied(db.get()), (std::vector<int64_t>{1, 2, 3}));
  EXPECT_TRUE(hasTable(db.get(), "b"));
}

// 0511 부터는 번호가 판이다(PRD R7.4 스키마 판 = 가장 큰 번호) — 이미 적용된 가장 큰 번호보다 작은 새 번호(0511 이상)가
// 나타나면 시작하지 않는다(판이 거꾸로 섞인 실행 파일). 0510 이하는 위처럼 집합으로 채운다(이미 나간 판).
TEST_F(MigrateTest, NewNumberBelowAppliedMaxFailsToStart) {
  auto db = raw();
  const Migration first[] = {{1, "0001_a", "CREATE TABLE a(x INTEGER);"}, {600, "0600_c", "CREATE TABLE c(x INTEGER);"}};
  EXPECT_EQ(applyMigrations(db.get(), first), (std::vector<int>{1, 600}));

  const Migration later[] = {{1, "0001_a", "CREATE TABLE a(x INTEGER);"},
                             {520, "0520_b", "CREATE TABLE b(x INTEGER);"},
                             {600, "0600_c", "CREATE TABLE c(x INTEGER);"}};
  try {
    applyMigrations(db.get(), later);
    ADD_FAILURE() << "0520 은 적용된 0600 보다 작다 — 시작 실패여야 한다";
  } catch (const std::runtime_error& e) {
    EXPECT_NE(std::string(e.what()).find("0520_b"), std::string::npos) << e.what();
  }
  EXPECT_EQ(applied(db.get()), (std::vector<int64_t>{1, 600}));  // 아무것도 적용하지 않았다
  EXPECT_FALSE(hasTable(db.get(), "b"));

  // 0510 이하의 빠진 번호는 그대로 채운다(집합 규칙 — 이미 나간 판)
  const Migration legacy[] = {{1, "0001_a", "CREATE TABLE a(x INTEGER);"},
                              {202, "0202_d", "CREATE TABLE d(x INTEGER);"},
                              {600, "0600_c", "CREATE TABLE c(x INTEGER);"}};
  EXPECT_EQ(applyMigrations(db.get(), legacy), std::vector<int>{202});
}

TEST_F(MigrateTest, InstalledDatabaseWithUserVersionKeepsBaseAsApplied) {
  // 번호 표가 생기기 전 판이 만든 DB — 기본 스키마와 user_version=1 만 있다.
  {
    auto db = raw("nvr.db");
    const std::string base(builtinMigrations()[0].sql);
    ASSERT_EQ(sqlite3_exec(db.get(), base.c_str(), nullptr, nullptr, nullptr), SQLITE_OK);
    ASSERT_EQ(ints(db.get(), "PRAGMA user_version"), std::vector<int64_t>{1});
    ASSERT_FALSE(hasTable(db.get(), "schema_migrations"));
    ASSERT_EQ(sqlite3_exec(db.get(), "INSERT INTO regions(id, name) VALUES('r1', '본관동')", nullptr, nullptr, nullptr),
              SQLITE_OK);
  }
  // 0001 을 다시 돌리면 CREATE TABLE 이 실패한다 — 적용됨으로 표시돼야 열린다.
  auto db = Database::open(dir_.path() / "nvr.db");
  std::vector<int64_t> got;
  for (const auto& r : db->query("SELECT id FROM schema_migrations ORDER BY id")) got.push_back(r["id"].get<int64_t>());
  EXPECT_EQ(got, ids(builtinMigrations()));
  EXPECT_EQ(db->query("SELECT name FROM regions WHERE id='r1'")[0]["name"], "본관동");
}

TEST_F(MigrateTest, FailedMigrationIsRolledBackAndNotRecorded) {
  auto db = raw();
  const Migration list[] = {{1, "0001_a", "CREATE TABLE a(x INTEGER);"},
                            {2, "0002_bad", "CREATE TABLE b(x INTEGER); INSERT INTO nowhere VALUES(1);"}};
  EXPECT_THROW(applyMigrations(db.get(), list), std::runtime_error);
  EXPECT_EQ(applied(db.get()), std::vector<int64_t>{1});
  EXPECT_FALSE(hasTable(db.get(), "b"));

  const Migration dup[] = {{4, "0004_x", "SELECT 1;"}, {4, "0004_y", "SELECT 1;"}};
  EXPECT_THROW(applyMigrations(db.get(), dup), std::runtime_error);
}

// 0301_camera_security: 이미 있는 카메라 행에 보안 열이 기본값(public · disabled · Basic 끔 · ok)으로 붙는다(R5.3 · R8.10).
TEST_F(MigrateTest, CameraSecurityColumnsGetDefaultsOnExistingRows) {
  std::vector<Migration> before, all;
  for (const auto& m : builtinMigrations()) {
    all.push_back(m);
    if (m.id < 301) before.push_back(m);
  }
  ASSERT_LT(before.size(), all.size()) << "0301_camera_security 가 내장되지 않았다";
  auto db = raw("nvr.db");
  applyMigrations(db.get(), before);
  ASSERT_EQ(sqlite3_exec(db.get(),
                         "INSERT INTO cameras(id, name, host, recording) "
                         "VALUES('c1', '정문', '10.0.0.1', '{\"mode\":\"continuous\",\"record_audio\":true}')",
                         nullptr, nullptr, nullptr),
            SQLITE_OK);
  const auto done = applyMigrations(db.get(), all);
  EXPECT_NE(std::find(done.begin(), done.end(), 301), done.end());
  db.reset();

  auto opened = Database::open(dir_.path() / "nvr.db");
  const auto row = opened->query(
      "SELECT site_type, audio_policy, audio_basis, max_sessions, allow_basic_auth, identity_state, recording "
      "FROM cameras WHERE id='c1'")[0];
  EXPECT_EQ(row["site_type"], "public");
  EXPECT_EQ(row["audio_policy"], "disabled");
  EXPECT_TRUE(row["audio_basis"].is_null());
  EXPECT_TRUE(row["max_sessions"].is_null());
  EXPECT_EQ(row["allow_basic_auth"], 0);
  EXPECT_EQ(row["identity_state"], "ok");
  // record_audio 는 JSON 안이라 마이그레이션이 건드리지 않는다(시작 때 ingest::retireRecordAudio 가 지운다).
  EXPECT_NE(row["recording"].get<std::string>().find("record_audio"), std::string::npos);
}

}  // namespace
