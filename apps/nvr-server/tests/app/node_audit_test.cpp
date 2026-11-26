// 노드 감사 로그 열기(U-015 ⓐ1 · 리뷰 F2): audit.db 를 열 수 없으면 인증 구성은 거부(nullptr), 표준 구성은 옛 nvr.db 표로.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <filesystem>
#include <vector>

#include "app/node_audit.h"
#include "support/test_support.h"

using namespace nvr::server;

namespace {

const std::vector<uint8_t> kKey(32, 0x42);

class NodeAuditTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    db_ = db::Database::open(dir_.path() / "nvr.db");
    // audit.db 자리에 폴더 — SQLite 가 열지 못한다(디스크 · 권한 사고 흉내)
    std::filesystem::create_directories(dir_.path() / "audit.db");
  }
  int64_t legacyRows() { return db_->query("SELECT COUNT(*) AS n FROM audit")[0]["n"].get<int64_t>(); }

  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_;
};

TEST_F(NodeAuditTest, CertifiedRefusesWhenAuditDbCannotOpen) {
  EXPECT_EQ(app::openNodeAudit(dir_.path(), *db_, kKey, "node-a", true, false), nullptr);
  EXPECT_EQ(legacyRows(), 0);
}

TEST_F(NodeAuditTest, StandardFallsBackToLegacyTable) {
  auto audit = app::openNodeAudit(dir_.path(), *db_, kKey, "node-a", false, false);
  ASSERT_NE(audit, nullptr);
  auth::AuditEvent e;
  e.action = "audit.start";
  ASSERT_TRUE(audit->write(e));
  EXPECT_EQ(legacyRows(), 1);  // 감사를 잃지 않고 옛 표에 이어 쓴다
}

TEST_F(NodeAuditTest, OpensAuditDbWhenItCan) {
  std::filesystem::remove(dir_.path() / "audit.db");
  auto audit = app::openNodeAudit(dir_.path(), *db_, kKey, "node-a", true, false);
  ASSERT_NE(audit, nullptr);
  auth::AuditEvent e;
  e.action = "audit.start";
  ASSERT_TRUE(audit->write(e));
  EXPECT_EQ(legacyRows(), 0);
  EXPECT_TRUE(std::filesystem::is_regular_file(dir_.path() / "audit.db"));
  EXPECT_GT(audit->capacity().max_bytes, 0);
}

}  // namespace
