// nvr-server cluster force-active(PRD R7.2 · R8.11): 로컬 콘솔의 OS 관리자만 강제 승격을 요청하고, 거부는 감사에 남으며, 요청에는 명령을
// 친 OS 사용자가 실린다(적용하는 서버가 감사에 옮긴다).
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <cstdlib>
#include <fstream>

#include "app/force_active_command.h"
#include "app/node_keys.h"
#include "auth/audit_log.h"
#include "cluster/force_active.h"
#include "db/database.h"
#include "integrity/audit_key.h"
#include "integrity/reseal_command.h"
#include "nvrcore/edition.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

void assumeAdmin(const char* v) {
#ifdef _WIN32
  _putenv_s("NVR_TEST_ASSUME_LOCAL_ADMIN", v);
#else
  setenv("NVR_TEST_ASSUME_LOCAL_ADMIN", v, 1);
#endif
}

class ForceActiveCommandTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    json cfg = {{"data_dir", "data"}, {"bind", "127.0.0.1"}, {"node", {{"id", "node-a"}, {"name", "node-a"}}},
                {"bootstrap", {{"admin_username", "ops.admin"}}}};
#ifdef NVR_INSECURE_DEV
    cfg["test_mode"] = true;
    cfg["key_store"] = {{"provider", "test-passphrase"}, {"test_passphrase", "시험 패스프레이즈"}};
#endif
    const auto file = dir_.path() / "nvr-server.json";
    std::ofstream(file, std::ios::binary) << cfg.dump();
    cfg_ = app::loadConfig(file);
    fs::create_directories(cfg_.data_dir);
    app::openKeys(cfg_);  // 한 번 뜬 노드처럼 nvr.db · 키를 만든다
  }
  void TearDown() override { assumeAdmin(""); }

  std::string request() { return db::Database::open(cfg_.data_dir / "nvr.db")->localGet(cluster::kForceKey); }
  std::vector<json> audits() {
    auto o = app::openKeys(cfg_);
    auth::AuditLog audit(*o.db, integrity::loadAuditKey(*o.keys));
    auth::AuditQuery q;
    q.action = "cluster.force_active";
    std::vector<json> out;
    for (auto r : audit.list(q)) {
      if (r["detail"].is_string()) {
        const json d = json::parse(r["detail"].get<std::string>(), nullptr, false);
        r["result"] = d.value("result", "ok");
        r["reason"] = d.value("reason", "");
      }
      out.push_back(r);
    }
    return out;
  }

  nvr::test::TempDir dir_;
  app::Config cfg_;
};

}  // namespace

TEST_F(ForceActiveCommandTest, NonLocalAdminIsRefusedAndAudited) {
  assumeAdmin("");
  if (integrity::checkLocalAdmin().ok) GTEST_SKIP() << "시험이 로컬 콘솔의 관리자로 돈다 — 거부 경로를 볼 수 없다";
  EXPECT_EQ(app::runForceActiveCommand(cfg_, ""), 2);  // 인자 오류가 먼저
  EXPECT_EQ(app::runForceActiveCommand(cfg_, "B · 증인 동시 장애"), 1);
  EXPECT_EQ(request(), "");  // 요청 · epoch 를 남기지 않는다
  EXPECT_EQ(db::Database::open(cfg_.data_dir / "nvr.db")->epoch(), 0);
  const auto rows = audits();
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0]["result"], "denied");
  EXPECT_EQ(rows[0]["reason"], integrity::checkLocalAdmin().how);
  EXPECT_EQ(rows[0]["target"], "node-a");
  EXPECT_FALSE(rows[0]["username"].get<std::string>().empty());
}

TEST_F(ForceActiveCommandTest, RequestCarriesWhoAskedForIt) {
  if (!nvr::Edition::current().isDev()) GTEST_SKIP() << "NVR_TEST_ASSUME_LOCAL_ADMIN 은 개발 판만 따른다";
  assumeAdmin("1");
  ASSERT_EQ(app::runForceActiveCommand(cfg_, "B · 증인 동시 장애"), 0);
  const json f = json::parse(request());
  EXPECT_EQ(f["epoch"], 1);
  EXPECT_EQ(f["reason"], "B · 증인 동시 장애");
  EXPECT_FALSE(f.value("os_user", "").empty()) << f.dump();
  EXPECT_EQ(f.value("local_admin", ""), "test_assume");
  EXPECT_TRUE(audits().empty());  // 성공은 요청을 적용하는 서버가 남긴다
}
