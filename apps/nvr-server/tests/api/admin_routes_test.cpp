// E1 새 관리 REST — 라우트별 권한(403) · 재인증(401 reauth_required) · 감사 행 · 키(상태 · KEK 교체 · 키 백업) ·
// TLS(CSR → 서명 → 올리기 → activate 왕복 · 자체 서명) · 저장 볼륨 · 이벤트 저장 대상 · 묶음 media-endpoints ·
// GET /events/{id} · GET /users/{id}/effective · 암호 모듈 상태.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>
#include <openssl/pem.h>
#include <openssl/x509v3.h>

#include <fstream>
#include <limits>
#include <optional>
#include <tuple>

#include "api/alarms.h"
#include "api/api_server.h"
#include "api/core_routes.h"
#include "db/repos.h"
#include "media/ticket.h"
#include "nvrcore/encoding.h"
#include "nvrcore/time.h"
#include "nvrstore/keys.h"
#include "nvrstore/recindex.h"
#include "record/paths.h"
#include "record/recorder.h"
#include "nvrtls/cert_store.h"
#include "nvrtls/test_pki.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

constexpr const char* kAdminPw = "Adm1n!pass";
constexpr const char* kPw = "User1!pass";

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

// 서버의 KekTlsKeyWrap 과 같이 TLS 개인 키를 KEK 로 감싼다.
class KekWrap : public nvr::tls::IKeyWrap {
 public:
  explicit KekWrap(nvr::store::KeyStore& ks) : ks_(ks) {}
  std::vector<uint8_t> wrap(std::span<const uint8_t> plain) override { return ks_.wrap("nvr-tls-key/2/t/server", plain); }
  kcrypto::SecretBytes unwrap(std::span<const uint8_t> wrapped) override {
    auto p = ks_.unwrap("nvr-tls-key/2/t/server", wrapped);
    if (!p) throw std::runtime_error("unwrap");
    return kcrypto::SecretBytes(p->data(), p->size());
  }

 private:
  nvr::store::KeyStore& ks_;
};

std::string slurp(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// 시험 CA 로 CSR 에 서명한다(SAN 은 san — 예: "IP:127.0.0.1"). 끝 인증서 + CA 인증서 PEM.
std::string signCsr(const std::string& csr_pem, const nvr::tls::testing::Pki& pki, const std::string& san) {
  const std::string ca_pem = slurp(pki.ca_cert), key_pem = slurp(pki.ca_key);
  BIO* b = BIO_new_mem_buf(ca_pem.data(), static_cast<int>(ca_pem.size()));
  X509* ca = PEM_read_bio_X509(b, nullptr, nullptr, nullptr);
  BIO_free(b);
  b = BIO_new_mem_buf(key_pem.data(), static_cast<int>(key_pem.size()));
  EVP_PKEY* ca_key = PEM_read_bio_PrivateKey(b, nullptr, nullptr, nullptr);
  BIO_free(b);
  b = BIO_new_mem_buf(csr_pem.data(), static_cast<int>(csr_pem.size()));
  X509_REQ* req = PEM_read_bio_X509_REQ(b, nullptr, nullptr, nullptr);
  BIO_free(b);
  EXPECT_TRUE(ca && ca_key && req);
  X509* c = X509_new();
  X509_set_version(c, 2);
  ASN1_INTEGER_set(X509_get_serialNumber(c), 7);
  X509_set_subject_name(c, X509_REQ_get_subject_name(req));
  X509_set_issuer_name(c, X509_get_subject_name(ca));
  X509_gmtime_adj(X509_getm_notBefore(c), -3600);
  X509_gmtime_adj(X509_getm_notAfter(c), 30L * 86400);
  X509_set_pubkey(c, X509_REQ_get0_pubkey(req));
  X509V3_CTX ctx;
  X509V3_set_ctx(&ctx, ca, c, nullptr, nullptr, 0);
  for (const auto& [nid, value] : std::vector<std::pair<int, std::string>>{
           {NID_subject_alt_name, san}, {NID_basic_constraints, "CA:FALSE"}, {NID_ext_key_usage, "serverAuth"}}) {
    X509_EXTENSION* ext = X509V3_EXT_conf_nid(nullptr, &ctx, nid, value.c_str());
    X509_add_ext(c, ext, -1);
    X509_EXTENSION_free(ext);
  }
  X509_sign(c, ca_key, EVP_sha256());
  b = BIO_new(BIO_s_mem());
  PEM_write_bio_X509(b, c);
  char* data = nullptr;
  const long n = BIO_get_mem_data(b, &data);
  std::string out(data, static_cast<size_t>(n));
  BIO_free(b);
  X509_free(c);
  X509_REQ_free(req);
  EVP_PKEY_free(ca_key);
  X509_free(ca);
  return out + ca_pem;
}

class AdminRoutesTest : public ::testing::Test {
 protected:
  void SetUp() override {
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
    addUser("u-mon", "monitor1", "role-monitor");
    addUser("u-aud", "auditor1", "role-auditor");
    for (const char* id : {"cam-1", "cam-2"}) {
      nvr::dto::Camera c;
      c.id = id;
      c.name = id;
      c.host = "10.0.0.1";
      db::CameraRepo(*db_).put(c, std::nullopt);
    }

    keys_ = nvr::store::KeyStore::open(dir_.path() / "data", kwk_, nvr::Uuid::generate().str());
    wrap_ = std::make_unique<KekWrap>(*keys_);
    certs_ = std::make_unique<nvr::tls::CertStore>(dir_.path() / "tls", *wrap_);
    index_ = nvr::store::RecIndex::open(dir_.path() / "recindex.db");
    fs::create_directories(dir_.path() / "vol1");
    vol_id_ = index_->ensureVolume(dir_.path() / "vol1", "record");
    tickets_ = std::make_unique<media::StaticTicketKeys>(std::vector<uint8_t>(32, 0x17));

    ctx_.db = db_.get();
    ctx_.auth = auth_.get();
    ctx_.perms = perms_.get();
    ctx_.audit = audit_.get();
    ctx_.keys = keys_.get();
    ctx_.certs = certs_.get();
    ctx_.recindex = index_.get();
    ctx_.events = &index_->events();
    ctx_.tickets = tickets_.get();
    ctx_.media_url = "tls://127.0.0.1:7081";
    ctx_.node_id = "node-a";
    api_ = std::make_unique<api::ApiServer>(*auth_);
    api::registerCoreRoutes(*api_, ctx_);
    ASSERT_TRUE(api_->start("127.0.0.1", nvr::test::allocatePort()));
    admin_ = login("admin", kAdminPw);
    ASSERT_FALSE(admin_.empty());
  }
  void TearDown() override {
    if (api_) api_->stop();
  }

  void addUser(const std::string& id, const std::string& name, const std::string& role) {
    nvr::dto::User u;
    u.id = id;
    u.username = name;
    u.roles = {role};
    db::UserRepo(*db_).put(u, auth_->hashPassword(kPw));
  }
  std::string login(const std::string& user, const std::string& pw) {
    std::string err;
    auto r = auth_->login(user, pw, "127.0.0.1", &err);
    EXPECT_TRUE(r) << err;
    return r ? r->first : "";
  }

  std::pair<int, json> call(const std::string& method, const std::string& path, const std::string& token,
                            const json& body = nullptr) {
    httplib::Client cli("127.0.0.1", api_->port());
    cli.set_read_timeout(60);
    httplib::Headers h;
    if (!token.empty()) h.emplace("Authorization", "Bearer " + token);
    const std::string b = body.is_null() ? "" : body.dump();
    httplib::Result r = method == "GET"   ? cli.Get(path, h)
                        : method == "PUT" ? cli.Put(path, h, b, "application/json")
                                          : cli.Post(path, h, b, "application/json");
    if (!r) return {0, nullptr};
    return {r->status, json::parse(r->body, nullptr, false)};
  }

  // 그 action 의 감사 행(최근 차례)
  std::vector<json> audits(const std::string& action) {
    auth::AuditQuery q;
    q.action = action;
    q.sort = "seq";
    q.limit = 100;
    const json rows = audit_->list(q);
    return std::vector<json>(rows.begin(), rows.end());
  }

  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::AuthService> auth_;
  std::unique_ptr<auth::PermissionEvaluator> perms_;
  std::unique_ptr<auth::AuditLog> audit_;
  MemoryKwk kwk_;
  std::unique_ptr<nvr::store::KeyStore> keys_;
  std::unique_ptr<KekWrap> wrap_;
  std::unique_ptr<nvr::tls::CertStore> certs_;
  std::unique_ptr<nvr::store::RecIndex> index_;
  int64_t vol_id_ = 0;
  std::unique_ptr<media::StaticTicketKeys> tickets_;
  api::RouteContext ctx_;
  std::unique_ptr<api::ApiServer> api_;
  std::string admin_;
};

}  // namespace

TEST_F(AdminRoutesTest, EveryNewRouteNeedsItsPermission) {
  const auto mon = login("monitor1", kPw);
  const json pw{{"password", kPw}, {"reason", "시험"}};
  const std::vector<std::pair<std::string, std::string>> routes = {
      {"GET", "/api/v1/system/crypto"},          {"POST", "/api/v1/system/crypto/selftest"},
      {"POST", "/api/v1/system/crypto/reinit"},  {"GET", "/api/v1/keys"},
      {"PUT", "/api/v1/keys/kek"},               {"POST", "/api/v1/keys/backup"},
      {"GET", "/api/v1/system/tls"},             {"POST", "/api/v1/system/tls/csr"},
      {"PUT", "/api/v1/system/tls/certificate"}, {"POST", "/api/v1/system/tls/activate"},
      {"POST", "/api/v1/system/tls/self-signed"}, {"GET", "/api/v1/storage/volumes"},
      {"PUT", "/api/v1/storage/volumes/1"},      {"GET", "/api/v1/storage/event-targets"},
      {"PUT", "/api/v1/storage/event-targets"},  {"GET", "/api/v1/users/u-aud/effective"}};
  for (const auto& [m, path] : routes) {
    auto [st, body] = call(m, path, mon, pw);
    EXPECT_EQ(st, 403) << m << " " << path << " " << body.dump();
    EXPECT_EQ(body["error"]["code"], "forbidden") << path;
  }
  // 거부는 access.denied 로 남는다(ApiServer)
  EXPECT_GE(audits("access.denied").size(), routes.size());
  // 로그인 없이는 401
  EXPECT_EQ(call("GET", "/api/v1/keys", "").first, 401);
}

TEST_F(AdminRoutesTest, ReauthRoutesRejectWrongPasswordAndAuditDenied) {
  const json bad{{"password", "wrong!Pass1"}, {"reason", "시험"}, {"subject", "nvr"}, {"san", {"IP:127.0.0.1"}},
                 {"chain_pem", "x"}};
  const std::vector<std::tuple<std::string, std::string, std::string>> routes = {
      {"POST", "/api/v1/system/crypto/selftest", "crypto.selftest"},
      {"POST", "/api/v1/system/crypto/reinit", "crypto.reinit"},
      {"PUT", "/api/v1/keys/kek", "crypto.kek_rotate"},
      {"POST", "/api/v1/keys/backup", "crypto.key_backup"},
      {"POST", "/api/v1/system/tls/csr", "tls.csr"},
      {"PUT", "/api/v1/system/tls/certificate", "tls.import"},
      {"POST", "/api/v1/system/tls/activate", "tls.activate"},
      {"POST", "/api/v1/system/tls/self-signed", "tls.self_signed"}};
  for (const auto& [m, path, action] : routes) {
    auto [st, body] = call(m, path, admin_, bad);
    EXPECT_EQ(st, 401) << path << " " << body.dump();
    EXPECT_EQ(body["error"]["code"], "reauth_required") << path;
    EXPECT_EQ(body["error"]["details"]["reason"], "password") << path;
    const auto rows = audits(action);
    ASSERT_FALSE(rows.empty()) << action;
    EXPECT_EQ(rows[0]["result"], "denied") << action;
    // 실패 계수가 로그인과 같아 다섯 번째에 잠기지 않게 사이에 한 번 맞춘다
    EXPECT_EQ(call("POST", "/api/v1/system/crypto/selftest", admin_, {{"password", kAdminPw}}).first, 200);
  }
  // 재인증이 없는 조회 라우트는 비밀번호 없이 된다
  EXPECT_EQ(call("GET", "/api/v1/keys", admin_).first, 200);
  EXPECT_EQ(call("GET", "/api/v1/system/tls", admin_).first, 200);
}

TEST_F(AdminRoutesTest, CryptoStatusSelftestAndReinitConflict) {
  auto [st, c] = call("GET", "/api/v1/system/crypto", admin_);
  ASSERT_EQ(st, 200) << c.dump();
  EXPECT_EQ(c["state"], "APPROVED");
  EXPECT_EQ(c["module"]["name"], "kcrypto");
  EXPECT_EQ(c["module_info"].get<std::string>().rfind("kcrypto ", 0), 0u);
  EXPECT_EQ(c["selftest"]["tests"].size(), 15u);  // R1.2 의 15항목
  EXPECT_TRUE(c["selftest"]["ok"].get<bool>());
  EXPECT_TRUE(c["since_us"].is_number());

  std::tie(st, c) = call("POST", "/api/v1/system/crypto/selftest", admin_, {{"password", kAdminPw}});
  ASSERT_EQ(st, 200) << c.dump();
  EXPECT_TRUE(c["ok"].get<bool>());
  EXPECT_EQ(c["tests"].size(), 15u);
  auto rows = audits("crypto.selftest");
  ASSERT_FALSE(rows.empty());
  EXPECT_EQ(rows[0]["result"], "ok");

  // 이미 APPROVED 면 재초기화는 409 conflict, reason 이 없으면 400
  std::tie(st, c) = call("POST", "/api/v1/system/crypto/reinit", admin_, {{"password", kAdminPw}});
  EXPECT_EQ(st, 400);
  EXPECT_EQ(c["error"]["details"]["field"], "reason");
  std::tie(st, c) = call("POST", "/api/v1/system/crypto/reinit", admin_, {{"password", kAdminPw}, {"reason", "점검"}});
  EXPECT_EQ(st, 409);
  EXPECT_EQ(c["error"]["code"], "conflict");
  EXPECT_EQ(c["error"]["details"]["current"], "APPROVED");
}

TEST_F(AdminRoutesTest, KeysStatusBackupAndKekRotation) {
  // DEK 몇 개(교체 때 다시 감쌀 행)
  nvr::store::KeyRing ring(*keys_);
  ring.getOrCreate(nvr::store::DekScope::Rec, "cam-1", "20261027", 1);
  ring.getOrCreate(nvr::store::DekScope::Rec, "cam-2", "20261027", 1);

  auto [st, k] = call("GET", "/api/v1/keys", admin_);
  ASSERT_EQ(st, 200) << k.dump();
  EXPECT_EQ(k["kwk_provider"], "systemd-creds");
  ASSERT_EQ(k["kek"].size(), 1u);
  EXPECT_EQ(k["kek"][0]["state"], "active");
  EXPECT_TRUE(k["kek"][0]["escrowed_us"].is_null());
  EXPECT_EQ(k["dek"]["active"], 2);
  EXPECT_EQ(k["dek"]["shredded"], 0);
  EXPECT_TRUE(k["backups"].empty());
  EXPECT_EQ(k.dump().find("wrapped"), std::string::npos);  // 키 값 · 감싼 값은 내보내지 않는다

  // 키 백업
  json b;
  std::tie(st, b) = call("POST", "/api/v1/keys/backup", admin_, {{"password", kAdminPw}});
  ASSERT_EQ(st, 200) << b.dump();
  const std::string name = b["name"];
  EXPECT_TRUE(name.starts_with("keys-") && name.ends_with(".nkb")) << name;
  EXPECT_TRUE(fs::exists(keys_->keysDir() / "backup" / name));
  EXPECT_GE(b["expires_us"].get<int64_t>(), b["created_us"].get<int64_t>());
  {
    // U-054 K7 — 응답의 sha256 은 만든 백업 파일의 SHA-256(소문자 hex) — 백업 마법사 2단계가 보여 준다
    std::ifstream in(keys_->keysDir() / "backup" / name, std::ios::binary);
    const std::string body((std::istreambuf_iterator<char>(in)), {});
    uint8_t h[32];
    ASSERT_EQ(kc_sha256(reinterpret_cast<const uint8_t*>(body.data()), body.size(), h), KC_OK);
    EXPECT_EQ(b.value("sha256", ""), nvr::hexEncode(h)) << b.dump();
  }
  auto rows = audits("crypto.key_backup");
  ASSERT_FALSE(rows.empty());
  EXPECT_EQ(rows[0]["result"], "ok");
  std::tie(st, k) = call("GET", "/api/v1/keys", admin_);
  ASSERT_EQ(k["backups"].size(), 1u);
  EXPECT_EQ(k["backups"][0]["name"], name);

  // KEK 교체 — 에스크로가 없어 escrow_required 에서 멈춘다(옛 KEK 는 retiring)
  const std::string old_kek = keys_->kekId();
  json r;
  std::tie(st, r) = call("PUT", "/api/v1/keys/kek", admin_, {{"password", kAdminPw}});
  EXPECT_EQ(st, 400);  // reason 필수
  std::tie(st, r) = call("PUT", "/api/v1/keys/kek", admin_, {{"password", kAdminPw}, {"reason", "정기 교체"}});
  ASSERT_EQ(st, 200) << r.dump();
  EXPECT_EQ(r["state"], "escrow_required");
  EXPECT_FALSE(r["job"].get<std::string>().empty());
  EXPECT_EQ(r["done_rows"], r["total_rows"]);
  EXPECT_GE(r["total_rows"].get<int64_t>(), 2);
  EXPECT_NE(keys_->kekId(), old_kek);
  std::tie(st, k) = call("GET", "/api/v1/keys", admin_);
  ASSERT_EQ(k["kek"].size(), 2u);
  EXPECT_EQ(k["kek"][0]["state"], "retiring");
  EXPECT_EQ(k["kek"][1]["state"], "active");
  rows = audits("crypto.kek_rotate");
  ASSERT_GE(rows.size(), 2u);  // 시작 · (배치) · 끝
  EXPECT_EQ(rows[0]["detail"]["step"], "end");
  EXPECT_EQ(rows.back()["detail"]["step"], "start");
  EXPECT_EQ(rows[0]["reason"], "정기 교체");

  // 로컬 콘솔에서 에스크로를 내보낸 뒤 다시 부르면 끝난다(옛 KEK retired)
  keys_->exportEscrow(dir_.path() / "escrow", "recovery passphrase for escrow test", 1000);
  std::tie(st, r) = call("PUT", "/api/v1/keys/kek", admin_, {{"password", kAdminPw}, {"reason", "마무리"}});
  ASSERT_EQ(st, 200) << r.dump();
  EXPECT_EQ(r["state"], "done");
  std::tie(st, k) = call("GET", "/api/v1/keys", admin_);
  EXPECT_EQ(k["kek"][0]["state"], "retired");
  EXPECT_FALSE(k["kek"][1]["escrowed_us"].is_null());
  // 교체 뒤에도 DEK 를 풀 수 있다
  nvr::store::KeyRing ring2(*keys_);
  EXPECT_TRUE(ring2.byId(ring.getOrCreate(nvr::store::DekScope::Rec, "cam-1", "20261027", 1).key_id));
}

TEST_F(AdminRoutesTest, TlsCsrSignUploadActivateRoundTrip) {
  // CSR — 개인 키는 서버 안(pending.pem, 감싼 키)에만
  auto [st, c] = call("POST", "/api/v1/system/tls/csr", admin_,
                      {{"password", kAdminPw}, {"subject", "CN=nvr-a"}, {"san", {"IP:127.0.0.1"}}, {"key", "ecdsa-p256"}});
  ASSERT_EQ(st, 200) << c.dump();
  const std::string csr = c["csr_pem"];
  EXPECT_NE(csr.find("BEGIN CERTIFICATE REQUEST"), std::string::npos);
  EXPECT_EQ(slurp(dir_.path() / "tls" / "pending.pem").find("PRIVATE KEY"), std::string::npos);
  std::tie(st, c) = call("POST", "/api/v1/system/tls/csr", admin_,
                         {{"password", kAdminPw}, {"subject", "nvr-a"}, {"key", "rsa-3072"}});
  EXPECT_EQ(st, 400);
  EXPECT_EQ(c["error"]["code"], "unsupported");

  // 대기 인증서가 없으면 activate 는 409
  std::tie(st, c) = call("POST", "/api/v1/system/tls/activate", admin_, {{"password", kAdminPw}});
  EXPECT_EQ(st, 409);

  // 접속 이름(127.0.0.1)이 SAN 에 없는 인증서는 대기로 두지 않는다
  const auto pki = nvr::tls::testing::makePki(dir_.path() / "pki");
  std::tie(st, c) = call("PUT", "/api/v1/system/tls/certificate", admin_,
                         {{"password", kAdminPw}, {"chain_pem", signCsr(csr, pki, "DNS:other.example")}});
  EXPECT_EQ(st, 400) << c.dump();
  EXPECT_FALSE(certs_->staged());

  // 서명받은 체인 올리기 → staged
  std::tie(st, c) = call("PUT", "/api/v1/system/tls/certificate", admin_,
                         {{"password", kAdminPw}, {"chain_pem", signCsr(csr, pki, "IP:127.0.0.1")}});
  ASSERT_EQ(st, 200) << c.dump();
  const std::string sha = c["staged"]["sha256"];
  EXPECT_FALSE(c["staged"]["self_signed"].get<bool>());
  EXPECT_EQ(c["staged"]["san"], json::array({"IP:127.0.0.1"}));
  json t;
  std::tie(st, t) = call("GET", "/api/v1/system/tls", admin_);
  ASSERT_EQ(st, 200);
  EXPECT_EQ(t["min_version"], "TLSv1.2");
  EXPECT_FALSE(t["suites"].empty());
  EXPECT_EQ(t["nodes"][0]["node_id"], "node-a");
  EXPECT_TRUE(t["nodes"][0]["cert"].is_null());
  EXPECT_EQ(t["nodes"][0]["staged"]["sha256"], sha);

  // activate → active, 서버가 쓸 수 있는 설정이 된다
  std::tie(st, c) = call("POST", "/api/v1/system/tls/activate", admin_, {{"password", kAdminPw}});
  ASSERT_EQ(st, 200) << c.dump();
  EXPECT_EQ(c["active"]["sha256"], sha);
  std::tie(st, t) = call("GET", "/api/v1/system/tls", admin_);
  EXPECT_EQ(t["nodes"][0]["cert"]["sha256"], sha);
  EXPECT_FALSE(t["nodes"][0].contains("staged"));
  EXPECT_NO_THROW(nvr::tls::TlsProvider::create(certs_->loadActive()));

  for (const char* action : {"tls.csr", "tls.import", "tls.activate"}) {
    const auto rows = audits(action);
    ASSERT_FALSE(rows.empty()) << action;
    EXPECT_EQ(rows[0]["result"], "ok") << action;
  }
  EXPECT_EQ(audits("tls.import")[1]["result"], "failed");  // SAN 이 맞지 않던 것

  // 다른 노드의 인증서는 다루지 않는다
  std::tie(st, c) = call("POST", "/api/v1/system/tls/activate", admin_, {{"password", kAdminPw}, {"node_id", "node-b"}});
  EXPECT_EQ(st, 404);
}

TEST_F(AdminRoutesTest, TlsSelfSignedStagesWithWarningFlag) {
  auto [st, c] = call("POST", "/api/v1/system/tls/self-signed", admin_,
                      {{"password", kAdminPw}, {"san", {"IP:127.0.0.1"}}, {"days", 900}});
  EXPECT_EQ(st, 400);
  EXPECT_EQ(c["error"]["details"]["field"], "days");
  std::tie(st, c) = call("POST", "/api/v1/system/tls/self-signed", admin_,
                         {{"password", kAdminPw}, {"san", {"IP:127.0.0.1"}}, {"days", 30}});
  ASSERT_EQ(st, 200) << c.dump();
  EXPECT_TRUE(c["staged"]["self_signed"].get<bool>());
  EXPECT_TRUE(certs_->staged());
  const auto rows = audits("tls.self_signed");
  ASSERT_FALSE(rows.empty());
  EXPECT_EQ(rows[0]["result"], "ok");
}

TEST_F(AdminRoutesTest, StorageVolumesAndEventTargets) {
  auto [st, v] = call("GET", "/api/v1/storage/volumes", admin_);
  ASSERT_EQ(st, 200) << v.dump();
  ASSERT_EQ(v["items"].size(), 1u);
  EXPECT_EQ(v["items"][0]["id"], vol_id_);
  EXPECT_EQ(v["items"][0]["role"], "record");
  EXPECT_EQ(v["items"][0]["state"], "active");
  EXPECT_TRUE(v["items"][0]["free_bytes"].is_number());

  const std::string path = "/api/v1/storage/volumes/" + std::to_string(vol_id_);
  std::tie(st, v) = call("PUT", path, admin_, {{"max_use_pct", 90}, {"reserve_gb", 5}});
  ASSERT_EQ(st, 200) << v.dump();
  EXPECT_EQ(v["max_use_pct"], 90);
  EXPECT_EQ(v["reserve_gb"], 5);
  EXPECT_EQ(index_->volumes()[0].max_use_pct, 90);
  // 이 설정 때문에 지워질 녹화를 알려 준다(녹화가 없으니 0)
  EXPECT_EQ(v["will_delete"], (json{{"files", 0}, {"bytes", 0}})) << v.dump();
  EXPECT_EQ(call("PUT", path, admin_, {{"max_use_pct", 120}}).first, 400);
  // 여유 공간은 용량의 절반까지 — 오입력 한 번으로 보존 기간 안의 녹화를 지우지 못하게 한다.
  const auto half_gb = static_cast<int64_t>(std::filesystem::space(dir_.path()).capacity / 2 / (1ull << 30));
  for (int64_t bad : {half_gb + 1, int64_t{4294967296} + 5}) {
    std::tie(st, v) = call("PUT", path, admin_, {{"reserve_gb", bad}});
    EXPECT_EQ(st, 400) << v.dump();
    EXPECT_EQ(v["error"]["details"]["field"], "reserve_gb");
  }
  EXPECT_EQ(index_->volumes()[0].reserve_gb, 5);
  std::tie(st, v) = call("PUT", path, admin_, {{"role", "spare"}});
  EXPECT_EQ(st, 400);
  EXPECT_EQ(v["error"]["code"], "unsupported");
  EXPECT_EQ(call("PUT", "/api/v1/storage/volumes/999", admin_, {{"max_use_pct", 90}}).first, 404);
  auto rows = audits("storage.volume_update");
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0]["detail"]["after"]["max_use_pct"], 90);
  EXPECT_EQ(rows[0]["detail"]["will_delete"], (json{{"files", 0}, {"bytes", 0}}));

  // 용량을 읽지 못하는 볼륨은 얼마나 지울지 알 수 없으므로 바꾸지 않는다.
  const auto gone = index_->ensureVolume(dir_.path() / "gone", "spare");
  std::filesystem::remove_all(dir_.path() / "gone");
  std::tie(st, v) = call("PUT", "/api/v1/storage/volumes/" + std::to_string(gone), admin_, {{"reserve_gb", 1}});
  EXPECT_EQ(st, 409) << v.dump();
  EXPECT_EQ(v["error"]["code"], "conflict");
  EXPECT_EQ(audits("storage.volume_update").size(), 1u);

  // 저장된 값이 이미 상한을 넘는 작은 디스크: reserve_gb 를 바꾸지 않는 요청은 막지 않고 넘은 상태를 알린다.
  EXPECT_EQ(rows[0]["detail"]["reserve_over_limit"], false);
  const int over = static_cast<int>(half_gb + 10);
  ASSERT_TRUE(index_->setVolumeLimits(vol_id_, 90, over));
  for (const json& req : {json{{"max_use_pct", 91}}, json{{"max_use_pct", 92}, {"reserve_gb", over}}}) {
    std::tie(st, v) = call("PUT", path, admin_, req);
    EXPECT_EQ(st, 200) << v.dump();
    EXPECT_EQ(v["reserve_gb"], over);
    EXPECT_EQ(v["reserve_over_limit"], true) << v.dump();
  }
  EXPECT_EQ(audits("storage.volume_update").size(), 3u);
  EXPECT_EQ(audits("storage.volume_update")[0]["detail"]["reserve_over_limit"], true);
  EXPECT_EQ(call("PUT", path, admin_, {{"reserve_gb", over + 1}}).first, 400);
  std::tie(st, v) = call("PUT", path, admin_, {{"reserve_gb", 1}});
  EXPECT_EQ(st, 200) << v.dump();
  EXPECT_EQ(v["reserve_over_limit"], false);
  // 용량을 모르는 볼륨도 reserve_gb 를 바꾸지 않는 요청은 받는다(지워질 양은 알 수 없음).
  std::tie(st, v) = call("PUT", "/api/v1/storage/volumes/" + std::to_string(gone), admin_, {{"max_use_pct", 80}});
  EXPECT_EQ(st, 200) << v.dump();
  EXPECT_TRUE(v["will_delete"].is_null());
  EXPECT_TRUE(v["reserve_over_limit"].is_null());

  json t;
  std::tie(st, t) = call("PUT", "/api/v1/storage/event-targets", admin_,
                         {{"items", {{{"id", "evt-local-1"}, {"kind", "local"}, {"config", {{"volume", vol_id_}}}},
                                     {{"id", "evt-none"}, {"kind", "none"}}}}});
  ASSERT_EQ(st, 200) << t.dump();
  std::tie(st, t) = call("GET", "/api/v1/storage/event-targets", admin_);
  ASSERT_EQ(t["items"].size(), 2u);
  EXPECT_EQ(t["items"][0]["id"], "evt-local-1");
  // U-054 K3 ⑫ — 이 판은 이벤트 저장 대상으로 보내지 않는다(전송기 없음). 「정상」 으로 보이지 않게 state 는 inactive.
  for (const auto& item : t["items"]) EXPECT_EQ(item["state"], "inactive") << item.dump();
  // U-054 K7 — 업로드 대기 수 pending(전송기가 없어 늘 0 — 카메라 설정 「▲ 업로드 대기 n」 이 뜨지 않는다)
  for (const auto& item : t["items"]) EXPECT_EQ(item.value("pending", -1), 0) << item.dump();
  EXPECT_EQ(t["items"][0]["config"]["volume"], vol_id_);
  // 목록 전체를 바꾼다 — 빠진 것은 지운다
  std::tie(st, t) = call("PUT", "/api/v1/storage/event-targets", admin_,
                         {{"items", {{{"id", "evt-none"}, {"kind", "none"}}}}});
  ASSERT_EQ(st, 200);
  EXPECT_EQ(t["items"].size(), 1u);
  std::tie(st, t) = call("PUT", "/api/v1/storage/event-targets", admin_, {{"items", {{{"id", "x"}, {"kind", "ftp"}}}}});
  EXPECT_EQ(st, 400);
  EXPECT_EQ(audits("storage.event_targets").size(), 2u);
}

TEST_F(AdminRoutesTest, MediaEndpointsBatchChecksEachCamera) {
  const auto mon = login("monitor1", kPw);  // LIVE · PTZ · EVENT
  auto [st, r] = call("POST", "/api/v1/media-endpoints", mon, {{"mode", "live"}, {"cameras", {"cam-1", "cam-2", "nope"}}});
  ASSERT_EQ(st, 200) << r.dump();
  ASSERT_EQ(r["items"].size(), 3u);
  for (int i = 0; i < 2; ++i) {
    EXPECT_EQ(r["items"][i]["endpoints"][0]["url"], "tls://127.0.0.1:7081");
    const auto t = media::verifyTicket(r["items"][i]["ticket"].get<std::string>(), std::vector<uint8_t>(32, 0x17),
                                       nvr::nowUs());
    ASSERT_TRUE(t);
    EXPECT_EQ(t->camera, r["items"][i]["camera"].get<std::string>());
    EXPECT_EQ(t->ops, nvr::perm::LIVE);
    EXPECT_FALSE(t->session.empty());
  }
  EXPECT_EQ(r["items"][2]["error"]["code"], "forbidden");  // 없는 카메라

  std::tie(st, r) = call("POST", "/api/v1/media-endpoints", mon, {{"mode", "playback"}, {"cameras", {"cam-1"}}});
  ASSERT_EQ(st, 200);
  EXPECT_EQ(r["items"][0]["error"]["code"], "forbidden");  // 관제요원은 재생 권한이 없다

  std::tie(st, r) = call("POST", "/api/v1/media-endpoints", admin_,
                         {{"mode", "playback"}, {"cameras", {"cam-1"}}, {"from_us", 100}, {"to_us", 200}});
  ASSERT_EQ(st, 200);
  EXPECT_EQ(r["items"][0]["endpoints"][0]["from_us"], 100);

  std::vector<std::string> many(65, "cam-1");
  EXPECT_EQ(call("POST", "/api/v1/media-endpoints", admin_, {{"mode", "live"}, {"cameras", many}}).first, 400);
  EXPECT_EQ(call("POST", "/api/v1/media-endpoints", admin_, {{"mode", "x"}, {"cameras", {"cam-1"}}}).first, 400);
}

// U-054 K4 ⑩: 알람에 묶인 이벤트는 data.alarm_id · alarm_state · alarm_owner 를 싣는다(클라이언트 S7 · 라이브가 조치 메모 ·
// [알람 열기] 로 가는 길) — 알람을 연 이벤트뿐 아니라 같은 알람에 묶인 다음 이벤트도. 알람이 아닌 이벤트(severity 1)는 싣지 않는다.
TEST_F(AdminRoutesTest, EventByIdCarriesItsAlarm) {
  api::AlarmStore alarms(*db_);
  ctx_.alarms = &alarms;
  const int64_t t = nvr::nowUs();
  auto ev = [&](int severity, int64_t at) {
    nvr::dto::Event e;
    e.id = nvr::Uuid::generate().str();
    e.camera_id = "cam-1";
    e.type = "motion";
    e.severity = severity;
    e.start_us = e.end_us = at;
    index_->events().insert(e);
    alarms.onEvent(e);
    return e.id;
  };
  const auto first = ev(2, t), second = ev(3, t + 10'000'000), quiet = ev(1, t + 20'000'000);
  const auto open = alarms.list({}, 0, INT64_MAX);
  ASSERT_EQ(open.size(), 1u);
  const std::string alarm_id = open[0]["id"];
  ASSERT_TRUE(alarms.transition(alarm_id, "open", "", "claimed", "guard", "", 0));
  for (const auto& id : {first, second}) {
    auto [st, e] = call("GET", "/api/v1/events/" + id, admin_);
    ASSERT_EQ(st, 200) << e.dump();
    EXPECT_EQ(e["data"].value("alarm_id", ""), alarm_id) << e.dump();
    EXPECT_EQ(e["data"].value("alarm_state", ""), "claimed") << e.dump();
    EXPECT_EQ(e["data"].value("alarm_owner", ""), "guard") << e.dump();
  }
  auto [st, e] = call("GET", "/api/v1/events/" + quiet, admin_);
  ASSERT_EQ(st, 200);
  EXPECT_FALSE(e["data"].is_object() && e["data"].contains("alarm_id")) << e.dump();
  ctx_.alarms = nullptr;
}

TEST_F(AdminRoutesTest, EventByIdNeedsEventPermission) {
  nvr::dto::Event ev;
  ev.id = nvr::Uuid::generate().str();
  ev.camera_id = "cam-1";
  ev.type = "motion";
  ev.severity = 2;
  ev.start_us = nvr::nowUs();
  index_->events().insert(ev);

  const auto mon = login("monitor1", kPw), aud = login("auditor1", kPw);
  auto [st, e] = call("GET", "/api/v1/events/" + ev.id, mon);
  ASSERT_EQ(st, 200) << e.dump();
  EXPECT_EQ(e["id"], ev.id);
  EXPECT_EQ(e["camera_id"], "cam-1");
  std::tie(st, e) = call("GET", "/api/v1/events/" + ev.id, aud);
  EXPECT_EQ(st, 403);
  EXPECT_EQ(call("GET", "/api/v1/events/" + nvr::Uuid::generate().str(), mon).first, 404);
  EXPECT_EQ(call("GET", "/api/v1/events/not-a-uuid", mon).first, 404);
}

// GET /events/{id}/snapshot(R12.2 · R8.9): EVENT 권한 · 이벤트 미디어 창(PLAYBACK 이 있으면 재생 하한, 없으면 프로파일의
// event_media_hours, 기본 24) · 스냅샷 없음 404 no_snapshot · 본 것은 snapshot.view 감사(같은 사용자 · 카메라 1분 묶음).
TEST_F(AdminRoutesTest, EventSnapshotNeedsEventPermissionWindowAndIsAudited) {
  auto event = [&](const std::string& cam, int64_t start_us) {
    nvr::dto::Event ev;
    ev.id = nvr::Uuid::generate().str();
    ev.camera_id = cam;
    ev.type = "motion";
    ev.severity = 2;
    ev.start_us = start_us;
    index_->events().insert(ev);
    return ev.id;
  };
  const int64_t now = nvr::nowUs(), hour = 3'600'000'000;
  const auto fresh = event("cam-1", now), old = event("cam-1", now - 25 * hour), none = event("cam-2", now),
             sys = event("", now);
  const std::string jpeg = "ÿØÿàsnapshotÿÙ";
  ctx_.event_snapshots = [&](const nvr::dto::Event& ev) -> std::optional<api::RouteContext::EventSnapshot> {
    if (ev.id == none) return std::nullopt;
    return api::RouteContext::EventSnapshot{std::vector<uint8_t>(jpeg.begin(), jpeg.end()), "image/jpeg"};
  };
  auto get = [&](const std::string& id, const std::string& token) {
    httplib::Client cli("127.0.0.1", api_->port());
    httplib::Headers h{{"Authorization", "Bearer " + token}};
    auto r = cli.Get("/api/v1/events/" + id + "/snapshot", h);
    EXPECT_TRUE(r);
    if (r && r->status == 200) EXPECT_EQ(r->get_header_value("Cache-Control"), "no-store");  // 복호화 이미지는 캐시 금지
    return r ? std::make_tuple(r->status, r->body, r->get_header_value("Content-Type")) : std::make_tuple(0, std::string(), std::string());
  };
  auto code = [](const std::string& body, const char* key) { return json::parse(body, nullptr, false)["error"]["details"].value(key, ""); };
  const auto mon = login("monitor1", kPw), aud = login("auditor1", kPw);

  // 관제요원(EVENT, PLAYBACK 없음): 24시간 안은 보고 감사 1행 — 1분 안에 다시 봐도 행은 묶인다
  auto [st, body, type] = get(fresh, mon);
  ASSERT_EQ(st, 200) << body;
  EXPECT_EQ(body, jpeg);
  EXPECT_EQ(type, "image/jpeg");
  std::tie(st, body, type) = get(fresh, mon);
  EXPECT_EQ(st, 200);
  auto rows = audits("snapshot.view");
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0]["username"], "monitor1");
  EXPECT_EQ(rows[0]["target"], "cam-1");
  EXPECT_NE(rows[0].dump().find(fresh), std::string::npos) << rows[0].dump();
  // 25시간 전 이벤트: event_media_hours(24) 밖 → 403 outside_window, 재생 하한 무제한인 관리자는 본다
  std::tie(st, body, type) = get(old, mon);
  EXPECT_EQ(st, 403);
  EXPECT_EQ(code(body, "reason"), "outside_window");
  std::tie(st, body, type) = get(old, admin_);
  EXPECT_EQ(st, 200) << body;
  // EVENT 없음 → 403 · 스냅샷 없음 · 시스템 이벤트 → 404 no_snapshot · 없는 이벤트 404 — 감사는 본 것만
  std::tie(st, body, type) = get(fresh, aud);
  EXPECT_EQ(st, 403);
  std::tie(st, body, type) = get(none, mon);
  EXPECT_EQ(st, 404);
  EXPECT_EQ(code(body, "reason"), "no_snapshot");
  std::tie(st, body, type) = get(sys, admin_);
  EXPECT_EQ(st, 404);
  std::tie(st, body, type) = get(nvr::Uuid::generate().str(), mon);
  EXPECT_EQ(st, 404);
  rows = audits("snapshot.view");
  EXPECT_EQ(rows.size(), 2u);  // 관제요원 cam-1 1행 + 관리자 cam-1 1행

  // 창은 EVENT 를 준 프로파일의 event_media_hours(가장 긴 값, 0 이면 무제한) — 48 이면 25시간 전도 안이다
  auto pm = auth_->validate(mon);
  ASSERT_TRUE(pm);
  ASSERT_EQ(pm->profiles.size(), 1u);
  EXPECT_EQ(perms_->eventMediaFloorUs(*pm, "cam-1", now), now - 24 * hour);  // 기본 24
  pm->profiles[0].event_media_hours = 48;
  EXPECT_EQ(perms_->eventMediaFloorUs(*pm, "cam-1", now), now - 48 * hour);
  pm->profiles[0].event_media_hours = 0;
  EXPECT_EQ(perms_->eventMediaFloorUs(*pm, "cam-1", now), std::numeric_limits<int64_t>::min());
  auto pa = auth_->validate(aud);
  ASSERT_TRUE(pa);
  EXPECT_EQ(perms_->eventMediaFloorUs(*pa, "cam-1", now), std::numeric_limits<int64_t>::max());  // EVENT 없음
}

TEST_F(AdminRoutesTest, EffectivePermissionsShowBitsAndRules) {
  auto [st, e] = call("GET", "/api/v1/users/u-mon/effective?camera=cam-1", admin_);
  ASSERT_EQ(st, 200) << e.dump();
  EXPECT_EQ(e["user"], "u-mon");
  EXPECT_TRUE(e["enabled"].get<bool>());
  ASSERT_EQ(e["items"].size(), 1u);
  EXPECT_EQ(e["items"][0]["perms"], nvr::perm::LIVE | nvr::perm::PTZ | nvr::perm::EVENT);
  ASSERT_FALSE(e["items"][0]["rules"].empty());
  EXPECT_EQ(e["items"][0]["rules"][0]["role"], "role-monitor");

  std::tie(st, e) = call("GET", "/api/v1/users/u-mon/effective", admin_);
  ASSERT_EQ(st, 200);
  EXPECT_EQ(e["items"].size(), 2u);
  EXPECT_EQ(call("GET", "/api/v1/users/nobody/effective", admin_).first, 404);
  EXPECT_EQ(call("GET", "/api/v1/users/u-mon/effective?camera=nope", admin_).first, 404);
}

// 교체한 디스크 받아들이기(PRD R2.6 · R12.5): 권한 · 사유 · 재인증 · 감사 ok/denied · 응답의 lost/lost_files ·
// 이미 쓰는 볼륨 409. 녹화가 있었던 볼륨인데 표식 · 파일이 없다 = 교체한 디스크.
TEST_F(AdminRoutesTest, StorageVolumeAcceptOverRest) {
  nvr::store::FileRow f;
  f.camera_id = "cam-1";
  f.volume_id = vol_id_;
  f.path = record::utf8Path(dir_.path() / "vol1" / "rec" / "cam-1" / "20261001" / "0000000000000001.nvb");
  f.key_id = 1;
  f.day = "20261001";
  f.start_us = 1'000'000;
  f.end_us = 5'000'000;
  f.state = "closed";
  const int64_t fid = index_->createFile(f);
  nvr::store::SegmentRow seg;
  seg.camera_id = "cam-1";
  seg.file_id = fid;
  seg.start_us = 1'000'000;
  seg.end_us = 5'000'000;
  seg.offset = 4096;
  seg.length = 100;
  seg.frames = 120;
  seg.kind = 1;
  index_->addSegment(seg);
  nvr::store::KeyRing ring(*keys_);
  record::Recorder rec(*db_, *index_, ring, record::RecorderOptions{{dir_.path() / "vol1"}, nvr::Uuid::generate()});
  rec.start();
  ASSERT_EQ(index_->volumes()[0].state, "offline");
  ctx_.recorder = &rec;

  const std::string path = "/api/v1/storage/volumes/" + std::to_string(vol_id_) + "/accept";
  EXPECT_EQ(call("POST", path, login("monitor1", kPw), {{"password", kPw}, {"reason", "디스크 교체"}}).first, 403);
  auto [st, v] = call("POST", path, admin_, {{"password", kAdminPw}});
  EXPECT_EQ(st, 400) << v.dump();
  std::tie(st, v) = call("POST", path, admin_, {{"password", "Wrong#2026pass"}, {"reason", "디스크 교체"}});
  EXPECT_EQ(st, 401) << v.dump();
  EXPECT_EQ(index_->volumes()[0].state, "offline");
  EXPECT_EQ(index_->segmentsOfFile(fid).size(), 1u);

  std::tie(st, v) = call("POST", path, admin_, {{"password", kAdminPw}, {"reason", "디스크 교체"}});
  ASSERT_EQ(st, 200) << v.dump();
  EXPECT_EQ(v["state"], "active");
  EXPECT_EQ(v["lost"], 1);
  EXPECT_EQ(v["lost_files"], json::array({fid}));
  EXPECT_EQ(v["kept_locked"], 0);
  EXPECT_TRUE(index_->segmentsOfFile(fid).empty());
  EXPECT_TRUE(index_->fileById(fid));  // 행은 남긴다

  std::tie(st, v) = call("POST", path, admin_, {{"password", kAdminPw}, {"reason", "다시"}});
  EXPECT_EQ(st, 409) << v.dump();
  rec.stop();
  ctx_.recorder = nullptr;

  int ok = 0, denied = 0;
  for (const auto& row : audits("storage.volume_accept")) {
    if (row["result"] == "ok") {
      ++ok;
      EXPECT_EQ(row["detail"]["reason"], "디스크 교체");
      EXPECT_EQ(row["detail"]["lost"]["reason"], "missing_after_volume_replace");
      EXPECT_EQ(row["detail"]["lost"]["files"], json::array({fid}));
      EXPECT_EQ(row["detail"]["lost"]["count"], 1);
    }
    if (row["result"] == "denied") ++denied;
  }
  EXPECT_EQ(ok, 1);
  EXPECT_EQ(denied, 2);  // 재인증 실패 · 이미 쓰는 볼륨
}

// S5 R7b — POST /storage/volumes/{id}/drain · undrain(PRD R12.5): reason 필요, 받을 볼륨이 없으면 409 no_target_volume, 있으면
// 202 {state, open_files}(열린 파일이 없으면 바로 drained) · 감사 storage.volume_drain, undrain 은 active · 감사 storage.volume_undrain.
TEST_F(AdminRoutesTest, StorageVolumeDrainAndUndrain) {
  nvr::store::KeyRing ring(*keys_);
  const auto node = nvr::Uuid::generate();
  const std::string base = "/api/v1/storage/volumes/" + std::to_string(vol_id_);
  auto state = [&] {
    for (const auto& v : index_->volumes())
      if (v.id == vol_id_) return v.state;
    return std::string();
  };
  {
    record::Recorder rec(*db_, *index_, ring, record::RecorderOptions{{dir_.path() / "vol1"}, node});
    rec.start();
    ctx_.recorder = &rec;
    rec.onChannelDown("cam-1", 0);
    {
      // U-054 K7 — 녹화기가 아는 카메라(볼륨이 online 이어야 녹화기가 카메라를 받는다 — 채널 내려감 하나로 알린다)는 녹화 상태가 시작된 시각 recording_state_since_us(µs)를 recording_state 곁에 싣는다
      // (recording_state 는 문자열 그대로 — 알람 콘솔이 문자열로 읽는다)
      auto [cst, cam] = call("GET", "/api/v1/cameras/cam-1", admin_);
      ASSERT_EQ(cst, 200) << cam.dump();
      ASSERT_TRUE(cam["recording_state"].is_string()) << cam.dump();
      ASSERT_TRUE(cam["recording_state_since_us"].is_number_integer()) << cam.dump();
      EXPECT_GT(cam["recording_state_since_us"].get<int64_t>(), 0);
      EXPECT_LE(cam["recording_state_since_us"].get<int64_t>(), nvr::nowUs());
    }
    EXPECT_EQ(call("POST", base + "/drain", login("monitor1", kPw), {{"reason", "점검"}}).first, 403);
    auto [st, v] = call("POST", base + "/drain", admin_, json::object());
    EXPECT_EQ(st, 400) << v.dump();
    std::tie(st, v) = call("POST", base + "/drain", admin_, {{"reason", "점검"}});
    EXPECT_EQ(st, 409) << v.dump();
    EXPECT_EQ(v["error"]["code"], "no_target_volume");
    EXPECT_EQ(state(), "active");
    rec.stop();
    ctx_.recorder = nullptr;
  }
  record::Recorder rec(*db_, *index_, ring, record::RecorderOptions{{dir_.path() / "vol1", dir_.path() / "vol2"}, node});
  rec.start();
  ctx_.recorder = &rec;
  auto [st, v] = call("POST", base + "/drain", admin_, {{"reason", "점검"}});
  ASSERT_EQ(st, 202) << v.dump();
  EXPECT_EQ(v["state"], "drained");
  EXPECT_EQ(v["open_files"], 0);
  EXPECT_EQ(state(), "drained");
  std::tie(st, v) = call("POST", base + "/drain", admin_, {{"reason", "다시"}});
  EXPECT_EQ(st, 409) << v.dump();
  std::tie(st, v) = call("POST", base + "/undrain", admin_, {{"reason", "점검 끝"}});
  ASSERT_EQ(st, 200) << v.dump();
  EXPECT_EQ(v["state"], "active");
  EXPECT_EQ(state(), "active");
  std::tie(st, v) = call("POST", base + "/undrain", admin_, {{"reason", "다시"}});
  EXPECT_EQ(st, 409) << v.dump();
  rec.stop();
  ctx_.recorder = nullptr;

  int ok = 0, denied = 0;
  for (const auto& row : audits("storage.volume_drain")) {
    if (row["result"] == "ok") {
      ++ok;
      EXPECT_EQ(row["detail"]["reason"], "점검");
      EXPECT_EQ(row["detail"]["open_files"], 0);
    }
    if (row["result"] == "denied") ++denied;
  }
  EXPECT_EQ(ok, 1);
  EXPECT_EQ(denied, 2);  // 받을 볼륨 없음 · 이미 비우는 중
  EXPECT_EQ(audits("storage.volume_undrain").size(), 2u);  // ok · denied
}
