#include <gtest/gtest.h>

#include "db/column_class.h"
#include "db/database.h"
#include "support/test_support.h"

using nlohmann::json;
using nvr::server::db::ColumnClass;
using nvr::server::db::Database;
using nvr::server::db::columnClass;
using nvr::server::db::maskSecrets;

// spare 23: 복제 표의 열은 모두 공개 · 비밀로 분류돼 있다 — 새 열을 더하고 db/column_class.cpp 에 분류를 두지 않으면 여기서 실패한다
// (분류 안 된 열은 maskSecrets 가 가리지만, 공개 열이 가려지는 것도 막으려고 빠짐없이 둔다).
TEST(ColumnClass, EveryReplicatedColumnIsClassified) {
  nvr::test::TempDir dir;
  auto db = Database::open(dir.path() / "nvr.db");
  int seen = 0;
  for (const auto& t : Database::replicatedTables())
    for (const auto& c : db->query("SELECT name FROM pragma_table_info(?)", {t})) {
      const std::string col = c["name"];
      EXPECT_TRUE(columnClass(t, col).has_value()) << t << "." << col << " — db/column_class.cpp 에 공개/비밀 분류를 더한다";
      ++seen;
    }
  EXPECT_GT(seen, 50);
}

TEST(ColumnClass, MaskSecretsHidesSecretsSecuritySettingsAndUnknownColumns) {
  json user = {{"id", "u1"}, {"username", "kim"}, {"password_hash", "pbkdf2$..."}, {"new_token", "t0k"}};
  EXPECT_TRUE(maskSecrets("users", user));
  EXPECT_EQ(user["username"], "kim");
  EXPECT_TRUE(user["password_hash"].is_null());
  EXPECT_TRUE(user["new_token"].is_null());  // 분류 안 된 열은 가린다

  json cam = {{"id", "c1"}, {"host", "10.0.0.5"}, {"password_enc", {{"$b64", "AAEC"}}}, {"rtsp_cache", {{"record", {{"nonce", "n"}}}}}};
  EXPECT_TRUE(maskSecrets("cameras", cam));
  EXPECT_EQ(cam["host"], "10.0.0.5");
  EXPECT_TRUE(cam["password_enc"].is_null());
  EXPECT_TRUE(cam["rtsp_cache"].is_null());

  json sec = {{"key", "security_policy"}, {"value", "{\"lockout\":5}"}};
  EXPECT_TRUE(maskSecrets("settings", sec));
  EXPECT_TRUE(sec["value"].is_null());
  // 공개 설정 키(허용 목록) 밖의 키는 값을 가린다 — 모르는 키 · 앞으로 생길 비밀 설정 키가 새지 않게
  json unknown = {{"key", "webhook.secret"}, {"value", "s3cr3t"}};
  EXPECT_TRUE(maskSecrets("settings", unknown));
  EXPECT_TRUE(unknown["value"].is_null());
  EXPECT_EQ(unknown["key"], "webhook.secret");  // 키 이름은 공개
  json nokey = {{"value", "x"}};
  EXPECT_TRUE(maskSecrets("settings", nokey));

  // 대장 행: json 은 그 행 표의 분류로 다시 가린다(문자열로 와도)
  json conflict = {{"id", 1}, {"table", "users"}, {"op", "upsert"}, {"json", json{{"id", "u1"}, {"username", "kim"}, {"password_hash", "h"}}.dump()}};
  EXPECT_TRUE(maskSecrets("repl_conflicts", conflict));
  EXPECT_EQ(conflict["json"]["username"], "kim");
  EXPECT_TRUE(conflict["json"]["password_hash"].is_null());
  json harmless = {{"id", 2}, {"table", "regions"}, {"op", "upsert"}, {"json", {{"id", "r1"}, {"name", "본관"}}}};
  EXPECT_FALSE(maskSecrets("repl_conflicts", harmless));

  EXPECT_FALSE(columnClass("no_such_table", "id").has_value());
  EXPECT_EQ(columnClass("sessions", "token_hash"), ColumnClass::Secret);
  EXPECT_EQ(columnClass("sessions", "ip"), ColumnClass::Public);
}
