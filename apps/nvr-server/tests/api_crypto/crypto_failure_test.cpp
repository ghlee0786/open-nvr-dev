// 암호 모듈 실패 주입(kcrypto_testhooks) → 수동 재시험이 ERROR 로 보냄 → REST 가 503 crypto_error{state} → 모듈이 다시
// APPROVED 가 되면(kc_init) 관리 REST · DEK 발급(녹화의 전제)이 돌아온다.
//
// ERROR 에서는 토큰 해시(kc_sha256) · 재인증(kc_pbkdf2)부터 거부되어 POST /system/crypto/reinit 도 인증 단계에서
// crypto_error 다 — 복귀는 서버의 자동 kc_init(R1.2) · 로컬 콘솔 몫이고, 이 시험은 그 자리를 kc_init 직접 호출로 둔다.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>
#include <kcrypto/kcrypto_test.h>

#include "api/api_server.h"
#include "api/core_routes.h"
#include "db/repos.h"
#include "nvrcore/uuid.h"
#include "nvrstore/keys.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;

namespace {

constexpr const char* kAdminPw = "Adm1n!pass";

class MemoryKwk : public nvr::store::IKwkProvider {
 public:
  std::string name() const override { return "systemd-creds"; }
  kcrypto::SecretBytes create(const nvr::store::KwkScope&, std::string& kdf) override {
    kdf.clear();
    kc_random(kwk_.data(), kwk_.size());
    return kcrypto::SecretBytes(kwk_.data(), kwk_.size());
  }
  kcrypto::SecretBytes load(const nvr::store::KwkScope&, const std::string&) override {
    return kcrypto::SecretBytes(kwk_.data(), kwk_.size());
  }
  void destroy(const nvr::store::KwkScope&) override {}

 private:
  std::vector<uint8_t> kwk_ = std::vector<uint8_t>(32);
};

class CryptoFailureTest : public ::testing::Test {
 protected:
  void SetUp() override {
    kc_test_inject_failure(KC_INJECT_NONE);
    ASSERT_EQ(kc_init(), KC_OK);
    db_ = db::Database::open(dir_.path() / "nvr.db");
    auth::AuthOptions opts;
    opts.password_iterations = 1000;
    opts.background = false;
    auth_ = std::make_unique<auth::AuthService>(*db_, opts);
    perms_ = std::make_unique<auth::PermissionEvaluator>(*db_);
    auth::AuditOptions ao;
    ao.node_id = "node-a";
    ao.background = false;
    audit_ = auth::AuditLog::open(dir_.path() / "audit.db", std::vector<uint8_t>(32, 0x42), ao);
    auth_->bootstrapAdmin(kAdminPw);
    keys_ = nvr::store::KeyStore::open(dir_.path() / "data", kwk_, nvr::Uuid::generate().str());
    ctx_.db = db_.get();
    ctx_.auth = auth_.get();
    ctx_.perms = perms_.get();
    ctx_.audit = audit_.get();
    ctx_.keys = keys_.get();
    api_ = std::make_unique<api::ApiServer>(*auth_);
    api::registerCoreRoutes(*api_, ctx_);
    ASSERT_TRUE(api_->start("127.0.0.1", nvr::test::allocatePort()));
    std::string err;
    auto r = auth_->login("admin", kAdminPw, "127.0.0.1", &err);
    ASSERT_TRUE(r) << err;
    admin_ = r->first;
  }
  void TearDown() override {
    if (api_) api_->stop();
    kc_test_inject_failure(KC_INJECT_NONE);
    kc_init();  // 다음 시험이 APPROVED 에서 시작하게
  }

  std::pair<int, json> call(const std::string& method, const std::string& path, const json& body = nullptr) {
    httplib::Client cli("127.0.0.1", api_->port());
    cli.set_read_timeout(60);
    httplib::Headers h{{"Authorization", "Bearer " + admin_}};
    const std::string b = body.is_null() ? "" : body.dump();
    auto r = method == "GET" ? cli.Get(path, h) : cli.Post(path, h, b, "application/json");
    if (!r) return {0, nullptr};
    return {r->status, json::parse(r->body, nullptr, false)};
  }

  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::AuthService> auth_;
  std::unique_ptr<auth::PermissionEvaluator> perms_;
  std::unique_ptr<auth::AuditLog> audit_;
  MemoryKwk kwk_;
  std::unique_ptr<nvr::store::KeyStore> keys_;
  api::RouteContext ctx_;
  std::unique_ptr<api::ApiServer> api_;
  std::string admin_;
};

}  // namespace

TEST_F(CryptoFailureTest, InjectedSelftestFailureGivesCryptoErrorUntilReinit) {
  auto [st, c] = call("GET", "/api/v1/system/crypto");
  ASSERT_EQ(st, 200) << c.dump();
  const int64_t since = c["since_us"];

  // 수동 재시험의 KAT 를 틀리게 — 200 {ok:false} 이고 모듈은 ERROR
  kc_test_inject_failure(KC_INJECT_SELFTEST_KAT);
  std::tie(st, c) = call("POST", "/api/v1/system/crypto/selftest", {{"password", kAdminPw}});
  ASSERT_EQ(st, 200) << c.dump();
  EXPECT_FALSE(c["ok"].get<bool>());
  EXPECT_EQ(c["tests"].size(), 15u);
  ASSERT_EQ(kc_get_state(), KC_STATE_ERROR);

  // ERROR 동안: 관리 REST 는 503 crypto_error{state:ERROR}, 녹화가 쓸 DEK 도 만들 수 없다
  for (const auto& [m, path] : std::vector<std::pair<std::string, std::string>>{
           {"GET", "/api/v1/system/crypto"}, {"POST", "/api/v1/keys/backup"}, {"POST", "/api/v1/system/crypto/reinit"}}) {
    std::tie(st, c) = call(m, path, {{"password", kAdminPw}, {"reason", "복구"}});
    EXPECT_EQ(st, 503) << path << " " << c.dump();
    EXPECT_EQ(c["error"]["code"], "crypto_error") << path;
    EXPECT_EQ(c["error"]["details"]["state"], "ERROR") << path;
  }
  nvr::store::KeyRing ring(*keys_);
  EXPECT_ANY_THROW(ring.getOrCreate(nvr::store::DekScope::Rec, "cam-1", "20261027", 1));

  // 재초기화가 실패하는 동안은 ERROR 그대로
  EXPECT_NE(kc_init(), KC_OK);
  EXPECT_EQ(kc_get_state(), KC_STATE_ERROR);

  // 원인이 사라진 뒤 kc_init(서버 자동 재시도 · 로컬 콘솔) → APPROVED → REST · DEK 발급이 돌아온다
  kc_test_inject_failure(KC_INJECT_NONE);
  ASSERT_EQ(kc_init(), KC_OK);
  std::tie(st, c) = call("GET", "/api/v1/system/crypto");
  ASSERT_EQ(st, 200) << c.dump();
  EXPECT_EQ(c["state"], "APPROVED");
  EXPECT_GT(c["since_us"].get<int64_t>(), since);
  EXPECT_TRUE(c["selftest"]["ok"].get<bool>());
  std::tie(st, c) = call("POST", "/api/v1/system/crypto/reinit", {{"password", kAdminPw}, {"reason", "복구"}});
  EXPECT_EQ(st, 409);
  EXPECT_EQ(c["error"]["code"], "conflict");
  const auto dek = ring.getOrCreate(nvr::store::DekScope::Rec, "cam-1", "20261027", 1);
  EXPECT_TRUE(ring.byId(dek.key_id));
  std::tie(st, c) = call("POST", "/api/v1/keys/backup", {{"password", kAdminPw}});
  EXPECT_EQ(st, 200) << c.dump();
}
