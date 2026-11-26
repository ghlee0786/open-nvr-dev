// nvr-server --import-node-cert(PRD R17.4 · R21.5): 노드 간 신뢰 앵커(클러스터 CA)를 바꾸므로 로컬 콘솔의 OS 관리자만 하고, 성공 · 실패 ·
// 거부를 감사 tls.import 에 지문으로 남긴다(인증서 · 키 원문 없음).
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

std::string readFile(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}

class ImportNodeCertTest : public ::testing::Test {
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

  app::CertCommand command(const std::string& node) {
    app::CertCommand c;
    c.node = true;
    c.import_chain = pki_.nodes.at(node).cert;
    c.import_key = pki_.nodes.at(node).key;
    c.cluster_ca = pki_.ca_cert;
    return c;
  }
  json audits() {
    auto o = app::openKeys(cfg_);
    auth::AuditLog audit(*o.db, integrity::loadAuditKey(*o.keys));
    auth::AuditQuery q;
    q.action = "tls.import";
    json rows = audit.list(q);
    for (auto& r : rows) {
      if (!r["detail"].is_string()) continue;  // nvr.db 감사 표는 {result, reason, detail} 을 detail 열에 싣는다
      const json d = json::parse(r["detail"].get<std::string>(), nullptr, false);
      r["result"] = d.value("result", "ok");
      r["reason"] = d.value("reason", "");
      r["detail"] = d.value("detail", json());
    }
    return rows;
  }
  fs::path active() const { return cfg_.data_dir / "tls" / "node" / "active.pem"; }
  // 인증서 본문 · 키의 base64 줄이 감사에 들어가지 않았는가
  static void expectNoPem(const json& row) {
    EXPECT_EQ(row.dump().find("BEGIN"), std::string::npos) << row.dump();
    EXPECT_EQ(row.dump().find("MII"), std::string::npos) << row.dump();
  }

  nvr::test::TempDir dir_;
  tpki::Pki pki_ = tpki::makePki(dir_.path() / "pki", {"node-a", "node-b"});
  app::Config cfg_;
};

}  // namespace

TEST_F(ImportNodeCertTest, NonLocalAdminIsRefusedAndAudited) {
  assumeAdmin("");
  if (integrity::checkLocalAdmin().ok) GTEST_SKIP() << "시험이 로컬 관리자로 돈다";
  EXPECT_EQ(app::runCertCommand(cfg_, command("node-a")), 1);
  EXPECT_FALSE(fs::exists(active()));
  EXPECT_FALSE(fs::exists(cfg_.data_dir / "tls" / "node" / "ca.pem"));
  const auto rows = audits();
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0]["result"], "denied");
  EXPECT_EQ(rows[0]["reason"], integrity::checkLocalAdmin().how);
  EXPECT_EQ(rows[0]["detail"]["local"], true);
  EXPECT_FALSE(rows[0]["username"].get<std::string>().empty());  // OS 사용자
}

TEST_F(ImportNodeCertTest, SuccessAndFailureAreAuditedWithFingerprintsOnly) {
  if (!nvr::Edition::current().isDev()) GTEST_SKIP() << "NVR_TEST_ASSUME_LOCAL_ADMIN 은 개발 판만 따른다";
  ASSERT_EQ(app::runCertCommand(cfg_, command("node-a")), 0);
  ASSERT_TRUE(fs::exists(active()));
  auto rows = audits();
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0]["result"], "ok");
  EXPECT_EQ(rows[0]["target"], "node-a");
  EXPECT_EQ(rows[0]["detail"]["kind"], "node");
  EXPECT_EQ(rows[0]["detail"]["local_admin"], "test_assume");
  EXPECT_EQ(rows[0]["detail"]["sha256"], nvr::hexEncode(nvr::tls::CertStore::describe(readFile(pki_.nodes["node-a"].cert)).sha256));
  EXPECT_EQ(rows[0]["detail"]["ca_sha256"], nvr::hexEncode(nvr::tls::CertStore::describe(readFile(pki_.ca_cert)).sha256));
  expectNoPem(rows[0]);

  // 다른 노드의 인증서 — 바꾸지 않고 실패를 남긴다.
  const auto before = readFile(active());
  EXPECT_EQ(app::runCertCommand(cfg_, command("node-b")), 1);
  EXPECT_EQ(readFile(active()), before);
  auto missing = command("node-a");
  missing.cluster_ca = dir_.path() / "none.pem";
  EXPECT_EQ(app::runCertCommand(cfg_, missing), 1);
  rows = audits();
  ASSERT_EQ(rows.size(), 3u);
  int failed = 0;
  for (const auto& r : rows) {
    if (r["result"] == "failed") ++failed;
    expectNoPem(r);
  }
  EXPECT_EQ(failed, 2);
}

// REST 서버 인증서 넣기(--gen-cert)는 노드 인증서 감사(tls.import kind node)를 남기지 않는다. 권한 · 감사는 E1(배정 6 N6)의
// 틀 그대로 — 로컬 관리자만, 감사 tls.self_signed kind server(카드 H 재기반 때 이 시험을 E1 계약에 맞춤).
TEST_F(ImportNodeCertTest, ServerCertificateCommandIsUnchanged) {
  if (!nvr::Edition::current().isDev()) GTEST_SKIP() << "NVR_TEST_ASSUME_LOCAL_ADMIN 은 개발 판만 따른다";
  assumeAdmin("1");
  EXPECT_EQ(app::runCertCommand(cfg_, app::CertCommand{}), 0);
  EXPECT_TRUE(audits().empty());  // tls.import 행 없음
}
