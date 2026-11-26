// 자체시험(V8): SelfTestRegistry 가 등록된 항목을 차례로 돌려 {ok, items} 를 내고 system.selftest 를 남긴다.
// 한 항목만 실패시키면(시험 제공자) ok:false · 그 항목의 감사 행 · 나머지 항목은 통과. 식별 정보(V5)도 함께 본다.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "auth/audit_log.h"
#include "auth/auth_service.h"
#include "db/database.h"
#include "integrity/identity.h"
#include "nvrtls/test_pki.h"
#include "nvrtls/tls_provider.h"
#include "selftest/builtin.h"
#include "selftest/registry.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;

namespace {

class SelfTestTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    db_ = db::Database::open(dir_.path() / "nvr.db");
    auth::AuthOptions ao;
    ao.password_iterations = 1000;
    ao.background = false;
    auth_ = std::make_unique<auth::AuthService>(*db_, ao);
    auth::AuditOptions o;
    o.node_id = "node-a";
    o.background = false;
    audit_ = auth::AuditLog::open(dir_.path() / "audit.db", std::vector<uint8_t>(32, 0x42), o);
  }

  json rows(const std::string& action) {
    auth::AuditQuery q;
    q.action = action;
    q.sort = "seq";
    q.order = "asc";
    return audit_->list(q);
  }

  // 실제 제공자 셋과 결과를 정해 둔 시험 제공자 하나
  void addAll(selftest::SelfTestRegistry& reg, bool media_ok) {
    reg.add(selftest::kcryptoSelfTest());
    reg.add(selftest::authSelfTest(*db_, *auth_));
    reg.add(selftest::auditSelfTest(*audit_));
    reg.add(selftest::makeSelfTest("media", [media_ok] {
      return selftest::SelfTestResult{media_ok, media_ok ? "열림" : "수신 소켓이 닫혔다(시험)"};
    }));
    reg.add(selftest::tlsSelfTest(nullptr));
  }

  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::AuthService> auth_;
  std::unique_ptr<auth::AuditLog> audit_;
};

TEST_F(SelfTestTest, AllPassRecordsOneRow) {
  selftest::SelfTestRegistry reg(audit_.get());
  addAll(reg, true);
  int failures = 0;
  reg.on_failure = [&](const json&) { ++failures; };
  const json r = reg.run("startup");
  EXPECT_TRUE(r["ok"].get<bool>()) << r.dump(2);
  ASSERT_EQ(r["items"].size(), 5u);
  std::vector<std::string> names;
  for (const auto& i : r["items"]) {
    names.push_back(i["name"]);
    EXPECT_TRUE(i["ok"].get<bool>()) << i.dump();
    EXPECT_FALSE(i["detail"].get<std::string>().empty());
  }
  EXPECT_EQ(names, (std::vector<std::string>{"kcrypto", "auth", "audit", "media", "tls"}));
  EXPECT_EQ(r["trigger"], "startup");
  EXPECT_EQ(failures, 0);
  const auto audit_rows = rows("system.selftest");
  ASSERT_EQ(audit_rows.size(), 1u);
  EXPECT_EQ(audit_rows[0]["target"], "all");
  EXPECT_EQ(audit_rows[0]["result"], "ok");
  EXPECT_EQ(audit_rows[0]["category"], "security");
  EXPECT_EQ(reg.last(), r);
}

TEST_F(SelfTestTest, OneFailingItemFailsReportAuditsItAndOthersPass) {
  selftest::SelfTestRegistry reg(audit_.get());
  addAll(reg, false);
  reg.add(selftest::makeSelfTest("record", []() -> selftest::SelfTestResult { throw std::runtime_error("볼륨 없음"); }));
  json seen;
  reg.on_failure = [&](const json& r) { seen = r; };
  const json r = reg.run("manual", {"u-1", "auditor", "10.0.0.7"});
  EXPECT_FALSE(r["ok"].get<bool>());
  for (const auto& i : r["items"]) {
    const bool should_fail = i["name"] == "media" || i["name"] == "record";
    EXPECT_EQ(i["ok"].get<bool>(), !should_fail) << i.dump();
  }
  EXPECT_EQ(seen, r);
  const auto audit_rows = rows("system.selftest");
  ASSERT_EQ(audit_rows.size(), 2u);  // 실패한 항목마다 한 행
  EXPECT_EQ(audit_rows[0]["target"], "media");
  EXPECT_EQ(audit_rows[0]["result"], "failed");
  EXPECT_EQ(audit_rows[0]["reason"], "수신 소켓이 닫혔다(시험)");
  EXPECT_EQ(audit_rows[0]["username"], "auditor");
  EXPECT_EQ(audit_rows[0]["ip"], "10.0.0.7");
  EXPECT_EQ(audit_rows[0]["detail"]["trigger"], "manual");
  EXPECT_EQ(audit_rows[1]["target"], "record");
  EXPECT_NE(audit_rows[1]["reason"].get<std::string>().find("볼륨 없음"), std::string::npos);
}

TEST_F(SelfTestTest, SameNameReplacesProviderAndPeriodicRunIsDaily) {
  selftest::SelfTestRegistry reg(audit_.get());
  reg.add(selftest::makeSelfTest("netfilter", [] { return selftest::SelfTestResult{false, "옛"}; }));
  reg.add(selftest::makeSelfTest("netfilter", [] { return selftest::SelfTestResult{true, "새"}; }));
  EXPECT_EQ(reg.names(), (std::vector<std::string>{"netfilter"}));
  reg.start(std::chrono::milliseconds(50));
  ASSERT_TRUE(nvr::test::waitUntil([&] { return !reg.last().is_null(); }, std::chrono::seconds(10)));
  reg.stop();
  EXPECT_EQ(reg.last()["trigger"], "daily");
  EXPECT_EQ(reg.last()["items"][0]["detail"], "새");
}

// 화면이 열릴 때 읽는 결과(spare 10): 계기(startup · daily · manual)마다 마지막 결과와 전체의 마지막. 아직 없으면 null.
TEST_F(SelfTestTest, ResultsKeepLastPerTrigger) {
  selftest::SelfTestRegistry reg(audit_.get());
  bool ok = true;
  reg.add(selftest::makeSelfTest("record", [&ok] { return selftest::SelfTestResult{ok, ok ? "통과" : "실패"}; }));
  json r = reg.results();
  EXPECT_TRUE(r["last"].is_null());
  EXPECT_TRUE(r["startup"].is_null());
  EXPECT_TRUE(r["daily"].is_null());
  EXPECT_TRUE(r["manual"].is_null());

  const json startup = reg.run("startup");
  ok = false;
  const json manual = reg.run("manual");
  r = reg.results();
  EXPECT_EQ(r["startup"], startup);
  EXPECT_EQ(r["manual"], manual);
  EXPECT_TRUE(r["daily"].is_null());
  EXPECT_EQ(r["last"], manual);
  EXPECT_FALSE(r["last"]["ok"].get<bool>());
  EXPECT_TRUE(r["startup"]["ok"].get<bool>());  // 뒤 실행이 시동 결과를 덮지 않는다
  EXPECT_EQ(rows("system.selftest").size(), 2u);  // 읽기는 감사를 남기지 않는다(실행 둘만)
}

TEST_F(SelfTestTest, TlsProviderChecksCertificateKeyPair) {
  const auto pki = nvr::tls::testing::makePki(dir_.path() / "pki");
  auto r = selftest::tlsSelfTest(nvr::tls::TlsProvider::create(nvr::tls::testing::loadConfig(pki.server)))->run();
  EXPECT_TRUE(r.ok) << r.detail;
}

TEST_F(SelfTestTest, IdentityHasBinaryHashesAndOpenSslVersion) {
  const json& id = integrity::productIdentity();
  EXPECT_FALSE(id["version"].get<std::string>().empty());
  ASSERT_GE(id["binaries"].size(), 2u) << id.dump(2);  // 시험 실행 파일 · kcrypto 공유 라이브러리
  for (const auto& b : id["binaries"]) {
    ASSERT_TRUE(b["sha256"].is_string()) << b.dump();
    EXPECT_EQ(b["sha256"].get<std::string>().size(), 64u);
    EXPECT_FALSE(b["version"].get<std::string>().empty());
  }
  EXPECT_NE(id["binaries"][1]["name"].get<std::string>().find("kcrypto"), std::string::npos);
  EXPECT_FALSE(id["openssl"]["version_text"].get<std::string>().empty());
  EXPECT_GT(id["openssl"]["version_num"].get<uint64_t>(), 0u);
  EXPECT_TRUE(id.contains("manifest_sha256"));
  EXPECT_EQ(&integrity::productIdentity(), &id);  // 한 번만 계산한다
  const json pub = integrity::publicIdentity();
  EXPECT_EQ(pub.size(), 2u);
  EXPECT_EQ(pub["version"], id["version"]);
}

}  // namespace
