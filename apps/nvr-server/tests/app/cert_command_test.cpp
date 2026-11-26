// nvr-server --gen-cert · --import-cert(PRD R17.4 · R8.11): REST 서버 인증서를 바꾸므로 로컬 콘솔의 OS 관리자만 하고, 성공 · 실패 · 거부를
// 감사(tls.self_signed · tls.import, 활성은 tls.activate)에 지문으로 남긴다. 개발 판 첫 실행의 자동 생성은 사람이 친 명령이 아니라
// 관리자 확인 없이 하고 감사만 남긴다.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <cstdlib>
#include <fstream>

#include "app/node_keys.h"
#include "app/server.h"
#include "auth/audit_log.h"
#include "integrity/audit_key.h"
#include "integrity/reseal_command.h"
#include "nvrcore/edition.h"
#include "nvrcore/encoding.h"
#include "nvrtls/cert_store.h"
#include "nvrtls/test_pki.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;
namespace fs = std::filesystem;
namespace tpki = nvr::tls::testing;

namespace {

void assumeAdmin(const char* v) {
#ifdef _WIN32
  _putenv_s("NVR_TEST_ASSUME_LOCAL_ADMIN", v);
#else
  setenv("NVR_TEST_ASSUME_LOCAL_ADMIN", v, 1);
#endif
}

std::string readAll(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}

class CertCommandTest : public ::testing::Test {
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
    assumeAdmin("1");
  }
  void TearDown() override { assumeAdmin(""); }

  app::CertCommand importCommand() {
    app::CertCommand c;
    c.import_chain = pki_.server.cert;
    c.import_key = pki_.server.key;
    return c;
  }
  // 오래된 것부터, tls.* 만
  std::vector<json> audits() {
    auto o = app::openKeys(cfg_);
    auth::AuditLog audit(*o.db, integrity::loadAuditKey(*o.keys));
    std::vector<json> out;
    for (auto r : audit.list(auth::AuditQuery{})) {
      if (r["action"].get<std::string>().rfind("tls.", 0) != 0) continue;
      if (r["detail"].is_string()) {  // nvr.db 감사 표는 {result, reason, detail} 을 detail 열에 싣는다
        const json d = json::parse(r["detail"].get<std::string>(), nullptr, false);
        r["result"] = d.value("result", "ok");
        r["reason"] = d.value("reason", "");
        r["detail"] = d.value("detail", json());
      }
      EXPECT_EQ(r.dump().find("BEGIN"), std::string::npos) << r.dump();  // 인증서 · 키 원문 없음
      EXPECT_EQ(r.dump().find("MII"), std::string::npos) << r.dump();
      out.insert(out.begin(), r);
    }
    return out;
  }
  fs::path active() const { return cfg_.data_dir / "tls" / "active.pem"; }

  nvr::test::TempDir dir_;
  tpki::Pki pki_ = tpki::makePki(dir_.path() / "pki");
  app::Config cfg_;
};

}  // namespace

TEST_F(CertCommandTest, NonLocalAdminIsRefusedAndAudited) {
  assumeAdmin("");
  if (integrity::checkLocalAdmin().ok) GTEST_SKIP() << "시험이 로컬 관리자로 돈다";
  EXPECT_EQ(app::runCertCommand(cfg_, app::CertCommand{}), 1);
  EXPECT_EQ(app::runCertCommand(cfg_, importCommand()), 1);
  EXPECT_FALSE(fs::exists(active()));
  const auto rows = audits();
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_EQ(rows[0]["action"], "tls.self_signed");
  EXPECT_EQ(rows[1]["action"], "tls.import");
  for (const auto& r : rows) {
    EXPECT_EQ(r["result"], "denied");
    EXPECT_EQ(r["reason"], integrity::checkLocalAdmin().how);
    EXPECT_EQ(r["detail"]["kind"], "server");
    EXPECT_FALSE(r["username"].get<std::string>().empty());  // OS 사용자
  }
}

TEST_F(CertCommandTest, SuccessAndFailureAreAuditedWithFingerprintsOnly) {
  if (!nvr::Edition::current().isDev()) GTEST_SKIP() << "NVR_TEST_ASSUME_LOCAL_ADMIN 은 개발 판만 따른다";
  ASSERT_EQ(app::runCertCommand(cfg_, importCommand()), 0);
  auto rows = audits();
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_EQ(rows[0]["action"], "tls.import");
  EXPECT_EQ(rows[1]["action"], "tls.activate");
  const auto sha = nvr::hexEncode(nvr::tls::CertStore::describe(readAll(pki_.server.cert)).sha256);
  for (const auto& r : rows) {
    EXPECT_EQ(r["result"], "ok");
    EXPECT_EQ(r["target"], "node-a");
    EXPECT_EQ(r["detail"]["sha256"], sha);
    EXPECT_EQ(r["detail"]["local_admin"], "test_assume");
  }
  ASSERT_EQ(app::runCertCommand(cfg_, app::CertCommand{}), 0);
  rows = audits();
  ASSERT_EQ(rows.size(), 4u);
  EXPECT_EQ(rows[2]["action"], "tls.self_signed");
  EXPECT_EQ(rows[3]["action"], "tls.activate");

  const auto before = readAll(active());
  auto missing = importCommand();
  missing.import_chain = dir_.path() / "none.pem";
  EXPECT_EQ(app::runCertCommand(cfg_, missing), 1);
  EXPECT_EQ(readAll(active()), before);
  rows = audits();
  ASSERT_EQ(rows.size(), 5u);
  EXPECT_EQ(rows[4]["action"], "tls.import");
  EXPECT_EQ(rows[4]["result"], "failed");
}

TEST_F(CertCommandTest, AutomaticFirstRunNeedsNoAdminButIsAudited) {
  assumeAdmin("");
  app::CertCommand c;
  c.automatic = true;
  EXPECT_EQ(app::runCertCommand(cfg_, c), 0);
  EXPECT_TRUE(fs::exists(active()));
  const auto rows = audits();
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_EQ(rows[0]["action"], "tls.self_signed");
  EXPECT_EQ(rows[0]["detail"]["automatic"], true);
  EXPECT_TRUE(rows[0]["username"].is_null() || rows[0]["username"] == "") << rows[0].dump();  // 시스템
}
