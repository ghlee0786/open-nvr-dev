#include <gtest/gtest.h>
#include <sqlite3.h>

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

}  // namespace
