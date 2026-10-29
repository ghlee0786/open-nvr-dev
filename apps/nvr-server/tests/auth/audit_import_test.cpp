// 옛 nvr.db audit 표 → audit.db 옮겨 적기(importLegacy): 옛 행이 원래 시각 · 계정 · 행위로 새 체인 뒤에 들어가고, 옛 체인
// 검증 결과와 범위가 audit.migrate 로 남고, 다시 부르면 그 뒤에 쓴 옛 행만 옮긴다.
#if defined(_MSC_VER)
#pragma warning(disable : 4996)  // 옛 API(AuditLog(Database&, key))로 옛 표를 만든다
#elif defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif

#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include "auth/audit_log.h"
#include "db/database.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;

namespace {

const std::vector<uint8_t> kKey(32, 0x42);

class AuditImportTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    nvrdb_ = db::Database::open(dir_.path() / "nvr.db");
  }
  std::unique_ptr<auth::AuditLog> open() {
    auth::AuditOptions o;
    o.node_id = "node-a";
    o.background = false;
    return auth::AuditLog::open(dir_.path() / "audit.db", kKey, o);
  }
  void legacyWrite(const std::string& action, const std::string& target, const std::string& detail) {
    auth::AuditLog legacy(*nvrdb_, kKey);
    legacy.write("u-kim", "kim", action, target, detail, "10.0.0.5");
  }
  json rows(auth::AuditLog& log, const std::string& action = "") {
    auth::AuditQuery q;
    q.action = action;
    q.sort = "seq";
    q.order = "asc";
    return log.list(q);
  }

  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> nvrdb_;
};

}  // namespace

TEST_F(AuditImportTest, LegacyRowsMoveBehindTheChainOnceAndThenIncrementally) {
  legacyWrite("camera.update", "cam-1", R"({"name":["a","b"]})");
  legacyWrite("auth.login", "kim", "invalid_credentials");
  {
    // 옛 생성자의 AuditEvent 행 — result · reason 을 detail 의 {result, reason, detail} 로 싣는다.
    auth::AuditLog legacy(*nvrdb_, kKey);
    auth::AuditEvent e;
    e.action = "perm.denied";
    e.username = "kim";
    e.target = "u-lee";
    e.result = "denied";
    e.reason = "sod_conflict";
    e.detail = {{"roles", {"role-auditor"}}};
    legacy.write(e);
  }
  const auto legacy_count = nvrdb_->query("SELECT COUNT(*) AS n FROM audit")[0]["n"].get<int64_t>();
  ASSERT_EQ(legacy_count, 3);

  auto log = open();
  ASSERT_TRUE(log->write([] {
    auth::AuditEvent e;
    e.action = "audit.start";
    return e;
  }()));
  const json moved = log->importLegacy(*nvrdb_);
  ASSERT_FALSE(moved.is_null());
  EXPECT_EQ(moved["rows"], 3);
  EXPECT_EQ(moved["from_id"], 1);
  EXPECT_EQ(moved["to_id"], 3);
  EXPECT_EQ(moved["from_seq"], 2);
  EXPECT_EQ(moved["to_seq"], 4);
  EXPECT_TRUE(moved["legacy_chain_ok"]);

  const json all = rows(*log);
  ASSERT_EQ(all.size(), 5u);  // audit.start · 옛 3행 · audit.migrate
  EXPECT_EQ(all[1]["action"], "camera.update");
  EXPECT_EQ(all[1]["username"], "kim");
  EXPECT_EQ(all[1]["ip"], "10.0.0.5");
  EXPECT_EQ(all[1]["category"], "config");
  EXPECT_EQ(all[1]["detail"]["name"], json::array({"a", "b"}));
  EXPECT_EQ(all[1]["detail"]["legacy"]["id"], 1);
  EXPECT_EQ(all[1]["detail"]["legacy"]["chain"].get<std::string>().size(), 64u);
  EXPECT_EQ(all[2]["reason"], "invalid_credentials");  // 옛 호출부의 거부 코드 문자열
  EXPECT_EQ(all[2]["category"], "auth");
  EXPECT_EQ(all[3]["result"], "denied");
  EXPECT_EQ(all[3]["reason"], "sod_conflict");
  EXPECT_EQ(all[3]["detail"]["roles"], json::array({"role-auditor"}));
  EXPECT_EQ(all[4]["action"], "audit.migrate");
  EXPECT_EQ(all[4]["target"], "nvr.db");
  EXPECT_EQ(all[4]["result"], "ok");
  EXPECT_EQ(all[4]["detail"]["to_id"], 3);
  EXPECT_TRUE(log->verify()["ok"].get<bool>());

  // 다시 불러도 옮길 것이 없다(시동마다 부른다).
  EXPECT_TRUE(log->importLegacy(*nvrdb_).is_null());
  log.reset();
  log = open();
  EXPECT_TRUE(log->importLegacy(*nvrdb_).is_null());

  // 서버가 멈춘 동안 콘솔 명령이 옛 표에 쓴 행은 다음 시동에 이어 옮긴다 — 옛 체인도 이어서 검증한다.
  legacyWrite("netfilter.change", "netfilter", R"({"before":[],"after":["10.0.0.0/8"]})");
  const json next = log->importLegacy(*nvrdb_);
  ASSERT_FALSE(next.is_null());
  EXPECT_EQ(next["rows"], 1);
  EXPECT_EQ(next["from_id"], 4);
  EXPECT_TRUE(next["legacy_chain_ok"]);
  EXPECT_EQ(rows(*log, "netfilter.change").size(), 1u);
  EXPECT_EQ(rows(*log, "audit.migrate").size(), 2u);
  EXPECT_TRUE(log->verify()["ok"].get<bool>());
  // 옛 표는 지우지 않는다.
  EXPECT_EQ(nvrdb_->query("SELECT COUNT(*) AS n FROM audit")[0]["n"].get<int64_t>(), 4);
}

TEST_F(AuditImportTest, TamperedLegacyChainIsMovedButMarkedFailed) {
  for (int i = 0; i < 3; ++i) legacyWrite("camera.update", "cam-" + std::to_string(i), "");
  nvrdb_->exec("UPDATE audit SET target='cam-x' WHERE id=2");
  auto log = open();
  const json moved = log->importLegacy(*nvrdb_);
  ASSERT_FALSE(moved.is_null());
  EXPECT_FALSE(moved["legacy_chain_ok"]);
  EXPECT_EQ(moved["first_bad_id"], 2);
  const json m = rows(*log, "audit.migrate");
  ASSERT_EQ(m.size(), 1u);
  EXPECT_EQ(m[0]["result"], "failed");
  EXPECT_EQ(m[0]["reason"], "first_bad_id=2");
  EXPECT_EQ(rows(*log, "camera.update").size(), 3u);
  EXPECT_TRUE(log->verify()["ok"].get<bool>());  // 새 체인은 옮겨 적은 그대로 이어진다
}

TEST_F(AuditImportTest, NothingToMoveFromAnEmptyLegacyTable) {
  auto log = open();
  EXPECT_TRUE(log->importLegacy(*nvrdb_).is_null());
  EXPECT_TRUE(rows(*log).empty());
}
