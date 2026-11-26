// 옛 nvr.db audit 표 → audit.db 이전(U-015 ⓐ1, PRD R8.11 「1판 nvr.db audit 표 이전」)
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "auth/audit_log.h"
#include "auth/audit_migrate.h"
#include "nvrcore/encoding.h"
#include "nvrcore/time.h"
#include "db/database.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;

namespace {

const std::vector<uint8_t> kKey(32, 0x42);

class AuditMigrateTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);  // 체인(HMAC)이 암호 모듈을 쓴다
    db_ = db::Database::open(dir_.path() / "nvr.db");
    audit_ = open();
  }
  std::unique_ptr<auth::AuditLog> open() {
    auth::AuditOptions o;
    o.node_id = "node-a";
    o.background = false;
    o.now_us = [this] { return clock_; };
    return auth::AuditLog::open(dir_.path() / "audit.db", kKey, o);
  }
  // 1판 서버처럼 옛 표에 쓴다: 문자열 detail · legacyWrite 의 {result, reason, detail} · detail 없음을 섞는다.
  void legacyRows(int n) {
    auth::AuditLog legacy(*db_, kKey);
    for (int i = 0; i < n; ++i) {
      if (i % 3 == 0) {
        legacy.write("u1", "kim", "camera.update", "cam-" + std::to_string(i), "renamed", "10.0.0.1");
      } else {
        auth::AuditEvent e;
        e.action = i % 3 == 1 ? "auth.login" : "export.create";
        e.username = "park";
        e.target = "t" + std::to_string(i);
        if (i % 3 == 1) {
          e.result = "denied";
          e.reason = "bad_password";
        } else {
          e.detail = {{"files", i}};
        }
        legacy.write(e);
      }
    }
  }
  json all() {
    auth::AuditQuery q;
    q.sort = "seq";
    q.order = "asc";
    q.limit = 100000;
    return audit_->list(q);
  }
  std::vector<json> legacyTable() { return db_->query("SELECT * FROM audit ORDER BY id"); }

  int64_t clock_ = nvr::nowUs();  // 옛 행은 실제 시각으로 쓰인다 — 감사 로그 시계도 거기서 시작
  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::AuditLog> audit_;
};

TEST_F(AuditMigrateTest, CopiesLegacyRowsThenMigrateRow) {
  legacyRows(7);
  const auto old = legacyTable();
  const auto r = auth::migrateLegacyAudit(*db_, kKey, *audit_);
  EXPECT_TRUE(r.migrated);
  EXPECT_FALSE(r.delta);
  EXPECT_EQ(r.rows, 7);
  EXPECT_TRUE(r.legacy_chain_ok);

  const json rows = all();
  ASSERT_EQ(rows.size(), 8u);
  for (size_t i = 0; i < 7; ++i) {
    SCOPED_TRACE(i);
    EXPECT_EQ(rows[i]["seq"], i + 1);
    EXPECT_EQ(rows[i]["detail"]["legacy_id"], old[i]["id"]);  // 옛 id 순서 그대로
    EXPECT_EQ(rows[i]["ts_us"], old[i]["ts_us"]);              // 원래 시각
    EXPECT_EQ(rows[i]["action"], old[i]["action"]);
    EXPECT_EQ(rows[i]["category"], auth::auditCategoryOf(old[i]["action"].get<std::string>()));
  }
  // 옛 detail 형식별로 result · reason · detail 을 꺼냈다
  EXPECT_EQ(rows[0]["result"], "ok");
  EXPECT_EQ(rows[0]["reason"], "renamed");
  EXPECT_EQ(rows[0]["ip"], "10.0.0.1");
  EXPECT_EQ(rows[1]["result"], "denied");
  EXPECT_EQ(rows[1]["reason"], "bad_password");
  EXPECT_EQ(rows[2]["detail"]["files"], 2);

  const json& m = rows[7];
  EXPECT_EQ(m["action"], "audit.migrate");
  EXPECT_EQ(m["category"], "audit");
  EXPECT_EQ(m["result"], "ok");
  EXPECT_EQ(m["detail"]["legacy_rows"], 7);
  EXPECT_EQ(m["detail"]["legacy_first_id"], old.front()["id"]);
  EXPECT_EQ(m["detail"]["legacy_last_id"], old.back()["id"]);
  const auto head = nvr::base64Decode(old.back()["chain"]["$b64"].get<std::string>());
  ASSERT_TRUE(head);
  EXPECT_EQ(m["detail"]["legacy_head"], nvr::hexEncode(*head));  // 옛 체인의 마지막 chain 이 새 체인 안에 들어갔다
  EXPECT_EQ(m["detail"]["legacy_chain_ok"], true);
  EXPECT_FALSE(m["detail"].contains("delta"));

  EXPECT_TRUE(audit_->verify()["ok"].get<bool>());
  EXPECT_EQ(legacyTable(), old);  // 옛 표는 읽기만 했다
}

TEST_F(AuditMigrateTest, SecondRunChangesNothing) {
  legacyRows(4);
  ASSERT_TRUE(auth::migrateLegacyAudit(*db_, kKey, *audit_).migrated);
  const json before = all();
  // 다시 열어(다음 시동) 다시 돌려도 행 · 체인 꼬리가 그대로다
  audit_.reset();
  audit_ = open();
  const auto r = auth::migrateLegacyAudit(*db_, kKey, *audit_);
  EXPECT_FALSE(r.migrated);
  EXPECT_EQ(r.rows, 0);
  EXPECT_EQ(all(), before);
}

TEST_F(AuditMigrateTest, EmptyLegacyTableWritesNothing) {
  const auto r = auth::migrateLegacyAudit(*db_, kKey, *audit_);
  EXPECT_FALSE(r.migrated);
  EXPECT_TRUE(all().empty());
}

TEST_F(AuditMigrateTest, DeltaRowsAreAppended) {
  legacyRows(3);
  ASSERT_TRUE(auth::migrateLegacyAudit(*db_, kKey, *audit_).migrated);
  auth::AuditEvent now;
  now.action = "audit.start";
  ASSERT_TRUE(audit_->write(now));  // 이전 뒤 새 경로로 쓴 행
  legacyRows(2);                    // 옛 판으로 되돌렸던 동안 옛 표에 쌓인 행
  const auto old = legacyTable();

  const auto r = auth::migrateLegacyAudit(*db_, kKey, *audit_);
  EXPECT_TRUE(r.migrated);
  EXPECT_TRUE(r.delta);
  EXPECT_EQ(r.rows, 2);
  const json rows = all();
  ASSERT_EQ(rows.size(), 3u + 1 + 1 + 2 + 1);
  EXPECT_EQ(rows[4]["action"], "audit.start");
  EXPECT_EQ(rows[5]["detail"]["legacy_id"], old[3]["id"]);
  EXPECT_EQ(rows[6]["detail"]["legacy_id"], old[4]["id"]);
  const json& m = rows[7];
  EXPECT_EQ(m["action"], "audit.migrate");
  EXPECT_EQ(m["detail"]["delta"], true);
  EXPECT_EQ(m["detail"]["legacy_first_id"], old[3]["id"]);
  EXPECT_EQ(m["detail"]["legacy_last_id"], old[4]["id"]);
  EXPECT_TRUE(audit_->verify()["ok"].get<bool>());
}

// 리뷰 F1: audit.migrate 행이 보관 정리로 지워져도 다시 옮기지 않는다(진행값은 audit_meta).
TEST_F(AuditMigrateTest, PurgedMigrateRowDoesNotRemigrate) {
  struct Sink : auth::IAuditCheckpointSink {
    bool send(const auth::AuditCheckpoint&, std::string*) override { return true; }
  };
  legacyRows(3);
  ASSERT_TRUE(auth::migrateLegacyAudit(*db_, kKey, *audit_).migrated);
  audit_->setCheckpointSink("peer", std::make_shared<Sink>());
  ASSERT_TRUE(audit_->checkpoint());          // 노드 밖으로 보낸 체크포인트(옮긴 행 · 표지 행 뒤)
  clock_ += int64_t{800} * 86'400'000'000;    // 보관 기간(730일) 지남
  ASSERT_GE(audit_->purge(), 5);              // 옛 행 3 + audit.migrate + audit.checkpoint
  auth::AuditQuery q;
  q.action = "audit.migrate";
  ASSERT_TRUE(audit_->list(q).empty());       // 표지 행이 정리로 지워졌다
  const json before = all();

  audit_.reset();
  audit_ = open();  // 다음 시동
  const auto r = auth::migrateLegacyAudit(*db_, kKey, *audit_);
  EXPECT_FALSE(r.migrated);
  EXPECT_EQ(r.rows, 0);
  EXPECT_EQ(all(), before);  // 옛 표 전체를 다시 옮기지 않았다
  EXPECT_TRUE(audit_->verify()["ok"].get<bool>());
}

TEST_F(AuditMigrateTest, FailureLeavesAuditDbUntouched) {
  legacyRows(6);
  const auto old = legacyTable();
  EXPECT_THROW(auth::migrateLegacyAudit(*db_, kKey, *audit_,
                                        [](size_t i) {
                                          if (i == 3) throw std::runtime_error("주입: 넷째 행에서 실패");
                                        }),
               std::runtime_error);
  EXPECT_TRUE(all().empty());     // 앞 세 행도 되돌렸다
  EXPECT_EQ(legacyTable(), old);  // nvr.db 그대로

  // 같은 객체로 다음 시도가 처음부터 이어진다(캐시에 되돌린 꼬리가 남지 않음)
  const auto r = auth::migrateLegacyAudit(*db_, kKey, *audit_);
  EXPECT_EQ(r.rows, 6);
  const json rows = all();
  ASSERT_EQ(rows.size(), 7u);
  EXPECT_EQ(rows[0]["seq"], 1);
  EXPECT_TRUE(audit_->verify()["ok"].get<bool>());
}

TEST_F(AuditMigrateTest, BrokenLegacyChainIsMigratedAndFlagged) {
  legacyRows(5);
  const auto old = legacyTable();
  const int64_t bad = old[2]["id"].get<int64_t>();
  db_->exec("UPDATE audit SET target='바뀜' WHERE id=?", {bad});

  const auto r = auth::migrateLegacyAudit(*db_, kKey, *audit_);
  EXPECT_TRUE(r.migrated);
  EXPECT_FALSE(r.legacy_chain_ok);
  EXPECT_EQ(r.first_bad_id, bad);
  const json rows = all();
  ASSERT_EQ(rows.size(), 6u);  // 멈추지 않고 모두 옮겼다
  EXPECT_EQ(rows[2]["target"], "바뀜");
  const json& m = rows[5];
  EXPECT_EQ(m["action"], "audit.migrate");
  EXPECT_EQ(m["result"], "failed");
  EXPECT_EQ(m["reason"], "legacy_chain_broken");
  EXPECT_EQ(m["detail"]["legacy_chain_ok"], false);
  EXPECT_EQ(m["detail"]["first_bad_id"], bad);
  EXPECT_TRUE(audit_->verify()["ok"].get<bool>());  // 새 체인은 온전하다
}

}  // namespace
