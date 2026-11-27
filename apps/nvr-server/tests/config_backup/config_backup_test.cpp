// 설정 백업 · 복원(V7): 백업 → 설정 바꿈 → 복원 = 원래 설정 · 틀린 비밀번호 · 1바이트 변조 · 판 불일치 거부 ·
// 카메라 자격 증명 재봉인 · nvr-server.json(같은 노드 replace 만) · REST(재인증 · 감사 · perm_epoch).
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <fstream>
#include <functional>

#include "api/api_server.h"
#include "api/core_routes.h"
#include "auth/grant.h"
#include "config_backup/config_backup.h"
#include "db/repos.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;
namespace dto = nvr::dto;

namespace {

constexpr const char* kAdminPw = "Adm1n!pass";
constexpr const char* kBackupPw = "Backup#2026xy";
constexpr uint32_t kIter = 1000;  // 시험은 반복 수를 줄인다(형식은 같다)

// 시험용 ISecretBox — 노드 KEK 대신 aad 를 앞에 붙인 평문(감쌌는지 · aad 가 맞는지만 본다). salt 로 노드를 가른다.
struct FakeSecretBox : ISecretBox {
  explicit FakeSecretBox(std::string node) : node(std::move(node)) {}
  std::vector<uint8_t> seal(std::string_view aad, std::span<const uint8_t> plain) override {
    std::string head = node + "|" + std::string(aad) + "#";
    std::vector<uint8_t> out(head.begin(), head.end());
    out.insert(out.end(), plain.begin(), plain.end());
    return out;
  }
  std::optional<std::vector<uint8_t>> open(std::string_view aad, std::span<const uint8_t> sealed) override {
    const std::string head = node + "|" + std::string(aad) + "#";
    if (sealed.size() < head.size() || !std::equal(head.begin(), head.end(), sealed.begin())) return std::nullopt;
    return std::vector<uint8_t>(sealed.begin() + head.size(), sealed.end());
  }
  std::string node;
};

std::string readFile(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}
void writeFile(const std::filesystem::path& p, const std::string& s) {
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  out << s;
}

class ConfigBackupTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    db_ = db::Database::open(dir_.path() / "nvr.db");
    auth::AuthOptions ao;
    ao.password_iterations = 1000;
    ao.background = false;
    auth_ = std::make_unique<auth::AuthService>(*db_, ao);
    auth_->bootstrapAdmin(kAdminPw);
    config_file_ = dir_.path() / "nvr-server.json";
    writeFile(config_file_, R"({"node":{"id":"node-1"},"live_linger_s":30})");

    db::RegionRepo(*db_).put({"R1", "", "본관", 0});
    for (const char* id : {"cam-1", "cam-2"}) {
      dto::Camera c;
      c.id = id;
      c.name = id;
      c.host = "10.0.0.1";
      c.region_id = "R1";
      const std::string pw = std::string("pw-") + id;
      db::CameraRepo(*db_).put(c, secrets_.seal("nvr-cred|" + c.id, {reinterpret_cast<const uint8_t*>(pw.data()), pw.size()}));
    }
    db::SettingsRepo(*db_).put("netfilter", {{"mode", "off"}, {"entries", json::array()}});
  }

  config_backup::ConfigBackup backup(ISecretBox* secrets = nullptr, std::string node = "node-1",
                                     std::vector<uint8_t> node_key = std::vector<uint8_t>(32, 0x5a)) {
    config_backup::Options o;
    o.node_id = std::move(node);
    o.node_mac_key = std::move(node_key);
    o.config_file = config_file_;
    o.iterations = kIter;
    o.reseal_config = [this] {
      ++resealed_;
      if (block_rollback_) {  // 되돌릴 자리를 막는다(다른 프로그램이 파일을 쥔 것처럼)
        std::filesystem::remove(config_file_);
        std::filesystem::create_directories(config_file_ / "x");
      }
      if (reseal_fails_) throw std::runtime_error("봉인 실패");
    };
    return config_backup::ConfigBackup(*db_, secrets ? secrets : &secrets_, o);
  }

  // 설정 테이블 전체(perm_epoch 는 노드 상태라 뺀다)
  json configTables() {
    json out = json::object();
    for (const auto& t : db::Database::configTables()) {
      auto rows = db_->query("SELECT * FROM \"" + t + "\" ORDER BY 1, 2");
      json kept = json::array();
      for (auto& r : rows)
        if (!(t == "settings" && r.value("key", "") == "perm_epoch")) kept.push_back(r);
      out[t] = kept;
    }
    return out;
  }

  std::string cameraPassword(const std::string& id, ISecretBox& box) {
    auto enc = db::CameraRepo(*db_).passwordEnc(id);
    if (!enc) return "";
    auto plain = box.open("nvr-cred|" + id, *enc);
    return plain ? std::string(plain->begin(), plain->end()) : "<열리지 않음>";
  }

  void mutateConfig() {
    dto::Camera c = *db::CameraRepo(*db_).get("cam-1");
    c.name = "바뀐 이름";
    const std::string pw = "changed";
    db::CameraRepo(*db_).put(c, secrets_.seal("nvr-cred|cam-1", {reinterpret_cast<const uint8_t*>(pw.data()), pw.size()}));
    db::CameraRepo(*db_).remove("cam-2");
    dto::Camera n;
    n.id = "cam-new";
    n.name = "새 카메라";
    n.host = "10.0.0.9";
    db::CameraRepo(*db_).put(n, std::nullopt);
    db::RegionRepo(*db_).put({"R2", "", "별관", 0});
    db::SettingsRepo(*db_).put("netfilter", {{"mode", "deny"}, {"entries", {{{"cidr", "10.9.0.0/16"}, {"label", ""}}}}});
    auto pol = auth_->policy();
    pol.mgmt_idle_s = 120;
    auth_->setPolicy(pol);
    writeFile(config_file_, R"({"node":{"id":"node-1"},"live_linger_s":60})");
  }

  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::AuthService> auth_;
  FakeSecretBox secrets_{"node-1"};
  std::filesystem::path config_file_;
  int resealed_ = 0;
  bool reseal_fails_ = false;
  bool block_rollback_ = false;
};

TEST_F(ConfigBackupTest, BackupChangeRestoreGivesOriginalConfig) {
  const json original = configTables();
  const std::string original_file = readFile(config_file_);
  auto b = backup();
  const auto created = b.create(kBackupPw);
  EXPECT_EQ(created.filename.rfind("nvr-config-node-1-", 0), 0u) << created.filename;
  EXPECT_EQ(created.filename.substr(created.filename.size() - 4), ".ncb");
  EXPECT_EQ(created.sha256.size(), 64u);
  // 자격 증명은 평문으로 들어가지 않는다(암호문 전체가 봉해지고, 안에서도 봉투다).
  const std::string bytes(created.bytes.begin(), created.bytes.end());
  EXPECT_EQ(bytes.find("pw-cam-1"), std::string::npos);
  EXPECT_EQ(bytes.rfind("NVRCFGB", 0), 0u);

  mutateConfig();
  ASSERT_NE(configTables(), original);

  const auto r = b.restore(created.bytes, kBackupPw, "replace");
  EXPECT_EQ(r.sha256, created.sha256);
  EXPECT_EQ(r.source_node, "node-1");
  EXPECT_TRUE(r.config_file_restored);
  EXPECT_EQ(resealed_, 1);
  EXPECT_EQ(configTables(), original);
  EXPECT_EQ(readFile(config_file_), original_file);
  EXPECT_EQ(cameraPassword("cam-1", secrets_), "pw-cam-1");
  EXPECT_EQ(cameraPassword("cam-2", secrets_), "pw-cam-2");
}

// S17 — E-map 지도(maps)는 설정이라 설정 백업 · 복원에 남는다(configTables 에 maps, 리뷰2 4536 조건).
TEST_F(ConfigBackupTest, MapsSurviveBackupAndRestore) {
  db_->upsert("maps", {{"id", "region-1"},
                       {"cameras", R"([{"camera":"cam-1","dir_deg":90,"fov_deg":60,"range":0.2}])"},
                       {"hotspots", "[]"},
                       {"updated_us", 1}});
  auto b = backup();
  const auto created = b.create(kBackupPw);
  db_->remove("maps", {{"id", "region-1"}});
  ASSERT_TRUE(db_->query("SELECT 1 AS x FROM maps").empty());
  b.restore(created.bytes, kBackupPw, "replace");
  const auto rows = db_->query("SELECT * FROM maps");
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0]["id"], "region-1");
  EXPECT_EQ(json::parse(rows[0]["cameras"].get<std::string>())[0]["dir_deg"], 90);
}

// S19 — 이벤트 규칙(event_rules)도 설정이라 설정 백업 · 복원에 남는다(PRD R21.8 "이벤트 규칙").
TEST_F(ConfigBackupTest, EventRulesSurviveBackupAndRestore) {
  db_->upsert("event_rules", {{"id", "rule-1"},
                              {"name", "끊김"},
                              {"triggers_json", R"([{"type":"camera.offline","source":"server"}])"},
                              {"actions_json", R"([{"type":"audit"}])"},
                              {"updated_us", 1}});
  auto b = backup();
  const auto created = b.create(kBackupPw);
  db_->remove("event_rules", {{"id", "rule-1"}});
  ASSERT_TRUE(db_->query("SELECT 1 AS x FROM event_rules").empty());
  b.restore(created.bytes, kBackupPw, "replace");
  const auto rows = db_->query("SELECT * FROM event_rules");
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0]["name"], "끊김");
}

// 설정 백업(R21.8)은 설정 표만 — 복제 대상(R7.4)이어도 세션 · 비밀번호 이력은 백업 · 복원하지 않는다(H2 C1).
// 복원(replace) 뒤에도 그 사이 생긴 세션은 남고, 백업 때 있던 세션이 되살아나지 않는다.
TEST_F(ConfigBackupTest, SessionsAndPasswordHistoryStayOutOfBackup) {
  auto session = [](const char* id) {
    return json{{"session_id", id}, {"token_hash", std::string("t-") + id}, {"user_id", "u1"}, {"kind", "work"},
                {"created_us", 1}, {"absolute_until_us", 2}};
  };
  db_->upsert("sessions", session("s-old"));
  db_->upsert("password_history", {{"user_id", "u1"}, {"hash", "old-hash"}, {"created_us", 1}});
  auto b = backup();
  const auto created = b.create(kBackupPw);
  db_->remove("sessions", {{"session_id", "s-old"}});
  db_->upsert("sessions", session("s-new"));
  db_->remove("password_history", {{"user_id", "u1"}, {"created_us", 1}});
  // 세션이 많이 생겨도 백업 크기는 그대로다(설정 표만 담는다 — 암호문 길이 = 평문 길이 + 고정 머리 · 태그)
  for (int i = 0; i < 50; ++i) db_->upsert("sessions", session(("s-more-" + std::to_string(i)).c_str()));
  EXPECT_EQ(b.create(kBackupPw).bytes.size(), created.bytes.size());
  for (int i = 0; i < 50; ++i) db_->remove("sessions", {{"session_id", "s-more-" + std::to_string(i)}});
  b.restore(created.bytes, kBackupPw, "replace");
  auto ids = [&](const char* sql) {
    std::vector<std::string> out;
    for (const auto& r : db_->query(sql)) out.push_back(r.begin().value().get<std::string>());
    return out;
  };
  EXPECT_EQ(ids("SELECT session_id FROM sessions"), std::vector<std::string>{"s-new"});
  EXPECT_TRUE(ids("SELECT hash FROM password_history WHERE hash = 'old-hash'").empty());  // 백업 때 행이 되살아나지 않음
}

TEST_F(ConfigBackupTest, MergeKeepsRowsNotInBackupAndConfigFile) {
  auto b = backup();
  const auto created = b.create(kBackupPw);
  mutateConfig();
  const auto r = b.restore(created.bytes, kBackupPw, "merge");
  EXPECT_FALSE(r.config_file_restored);
  EXPECT_TRUE(db::CameraRepo(*db_).get("cam-new"));  // 백업에 없는 행은 남는다
  EXPECT_EQ(db::CameraRepo(*db_).get("cam-1")->name, "cam-1");
  EXPECT_TRUE(db::CameraRepo(*db_).get("cam-2"));
  EXPECT_EQ(db::SettingsRepo(*db_).get("netfilter")->at("mode"), "off");
  EXPECT_NE(readFile(config_file_).find("\"live_linger_s\":60"), std::string::npos);  // mutateConfig 가 쓴 그대로
}

TEST_F(ConfigBackupTest, OtherNodeRewrapsCredentialsWithItsKekAndKeepsItsConfigFile) {
  const auto created = backup().create(kBackupPw);
  // 다른 노드(다른 KEK) — 자격 증명은 그 노드의 봉투로 다시 감싼다. nvr-server.json 은 노드마다 달라 두지 않는다.
  FakeSecretBox other("node-2");
  auto b2 = backup(&other, "node-2");
  mutateConfig();
  const auto r = b2.restore(created.bytes, kBackupPw, "replace");
  EXPECT_FALSE(r.config_file_restored);
  EXPECT_EQ(cameraPassword("cam-1", other), "pw-cam-1");
  EXPECT_EQ(cameraPassword("cam-1", secrets_), "<열리지 않음>");
}

TEST_F(ConfigBackupTest, RejectsWrongPasswordTamperAndVersion) {
  auto b = backup();
  const auto created = b.create(kBackupPw);
  mutateConfig();
  const json changed = configTables();
  auto reason = [&](std::vector<uint8_t> file, std::string_view pw) -> std::string {
    try {
      b.restore(file, pw, "replace");
    } catch (const config_backup::BackupError& e) {
      return e.reason();
    }
    return "restored";
  };
  EXPECT_EQ(reason(created.bytes, "Wrong#2026pass"), "auth_failed");
  // 머리(시각) · 암호문 가운데 · 태그 마지막 바이트 — 어느 1바이트든 바뀌면 거부
  for (size_t at : {size_t{30}, created.bytes.size() / 2, created.bytes.size() - 33}) {
    auto t = created.bytes;
    t[at] ^= 0x01;
    EXPECT_EQ(reason(t, kBackupPw), "auth_failed") << "offset " << at;
  }
  // 끝 32바이트(노드 키 MAC)가 바뀌거나, 비밀번호는 맞지만 다른 노드 키로 만든 파일이면 node_mac(결정 E)
  auto m = created.bytes;
  m.back() ^= 0x01;
  EXPECT_EQ(reason(m, kBackupPw), "node_mac");
  EXPECT_EQ(reason(backup(nullptr, "node-1", std::vector<uint8_t>(32, 0x77)).create(kBackupPw).bytes, kBackupPw),
            "node_mac");
  auto v = created.bytes;
  v[9] = 3;  // 형식 판(지금은 2)
  EXPECT_EQ(reason(v, kBackupPw), "unsupported_version");
  EXPECT_EQ(reason({created.bytes.begin(), created.bytes.begin() + 20}, kBackupPw), "bad_format");
  EXPECT_EQ(configTables(), changed);  // 실패한 복원은 아무것도 바꾸지 않는다
  EXPECT_THROW(b.restore(created.bytes, kBackupPw, "overwrite"), std::invalid_argument);
}

// ---- REST
class ConfigBackupRestTest : public ConfigBackupTest {
 protected:
  void SetUp() override {
    ConfigBackupTest::SetUp();
    perms_ = std::make_unique<auth::PermissionEvaluator>(*db_);
    auth::AuditOptions o;
    o.node_id = "node-1";
    o.background = false;
    audit_ = auth::AuditLog::open(dir_.path() / "audit.db", std::vector<uint8_t>(32, 0x42), o);
    service_ = std::make_unique<config_backup::ConfigBackup>(backup());
    api_ = std::make_unique<api::ApiServer>(*auth_);
    ctx_.db = db_.get();
    ctx_.auth = auth_.get();
    ctx_.perms = perms_.get();
    ctx_.audit = audit_.get();
    ctx_.secrets = &secrets_;
    ctx_.config_backup = service_.get();
    api::registerCoreRoutes(*api_, ctx_);
    ASSERT_TRUE(api_->start("127.0.0.1", nvr::test::allocatePort()));
    std::string err;
    auto r = auth_->login("admin", kAdminPw, "127.0.0.1", &err);
    ASSERT_TRUE(r) << err;
    token_ = r->first;
  }
  void TearDown() override {
    if (api_) api_->stop();
  }
  httplib::Headers auth() const { return {{"Authorization", "Bearer " + token_}}; }
  httplib::Result restore(const std::string& file, const std::string& pw, const std::string& current,
                          const std::string& dry_run = {}) {
    httplib::Client cli("127.0.0.1", api_->port());
    cli.set_read_timeout(30);
    httplib::UploadFormDataItems items = {{"file", file, "x.ncb", "application/octet-stream"},
                                          {"password", pw, "", ""},
                                          {"mode", "replace", "", ""},
                                          {"current_password", current, "", ""}};
    if (!dry_run.empty()) items.push_back({"dry_run", dry_run, "", ""});
    return cli.Post("/api/v1/system/config-restore", auth(), items);
  }
  json rows(const std::string& action) {
    auth::AuditQuery q;
    q.action = action;
    return audit_->list(q);
  }

  std::unique_ptr<auth::PermissionEvaluator> perms_;
  std::unique_ptr<auth::AuditLog> audit_;
  std::unique_ptr<config_backup::ConfigBackup> service_;
  std::unique_ptr<api::ApiServer> api_;
  api::RouteContext ctx_;
  std::string token_;
};

TEST_F(ConfigBackupRestTest, BackupAndRestoreOverRest) {
  httplib::Client cli("127.0.0.1", api_->port());
  cli.set_read_timeout(30);
  // 백업 비밀번호는 R8.5 조합 규칙
  auto weak = cli.Post("/api/v1/system/config-backup", auth(), json{{"password", "short"}}.dump(), "application/json");
  ASSERT_TRUE(weak);
  EXPECT_EQ(weak->status, 400);
  EXPECT_EQ(json::parse(weak->body)["error"]["code"], "weak_password");

  const json original = configTables();
  auto b = cli.Post("/api/v1/system/config-backup", auth(), json{{"password", kBackupPw}}.dump(), "application/json");
  ASSERT_TRUE(b);
  ASSERT_EQ(b->status, 200) << b->body;
  EXPECT_NE(b->get_header_value("Content-Disposition").find("nvr-config-node-1-"), std::string::npos);
  const std::string file = b->body;
  mutateConfig();

  auto r = restore(file, "Wrong#2026pass", kAdminPw);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->status, 400);
  EXPECT_EQ(json::parse(r->body)["error"]["details"]["reason"], "auth_failed");
  std::string tampered = file;
  tampered[tampered.size() / 2] ^= 0x01;
  r = restore(tampered, kBackupPw, kAdminPw);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->status, 400);
  r = restore(file, kBackupPw, "Not#theAdmin1");  // 재인증 실패
  ASSERT_TRUE(r);
  EXPECT_EQ(r->status, 401);
  EXPECT_EQ(json::parse(r->body)["error"]["code"], "reauth_required");

  const int64_t epoch = auth_->permEpoch();
  r = restore(file, kBackupPw, kAdminPw);
  ASSERT_TRUE(r);
  ASSERT_EQ(r->status, 200) << r->body;
  EXPECT_EQ(configTables(), original);
  EXPECT_EQ(auth_->permEpoch(), epoch + 1);

  const auto backups = rows("config.backup");
  ASSERT_EQ(backups.size(), 2u);  // 거부 1 · 성공 1
  std::string backup_sha;
  for (const auto& row : backups)
    if (row["result"] == "ok") backup_sha = row["detail"]["sha256"];
  EXPECT_EQ(backup_sha.size(), 64u);
  int ok = 0, failed = 0, denied = 0;
  for (const auto& row : rows("config.restore")) {
    if (row["result"] == "ok") {
      ++ok;
      EXPECT_EQ(row["detail"]["sha256"], backup_sha);
    }
    if (row["result"] == "failed") {
      ++failed;
      EXPECT_EQ(row["detail"]["sha256"].get<std::string>().size(), 64u);
    }
    if (row["result"] == "denied") ++denied;
  }
  EXPECT_EQ(ok, 1);
  EXPECT_EQ(failed, 2);
  EXPECT_EQ(denied, 1);
}

// S21: 북마크 · 잠금 의도는 설정 백업 밖(R21.8 내용 목록) — replace 복원이 백업 뒤 만든 북마크 · 잠금을 지우지 않는다.
TEST_F(ConfigBackupRestTest, RestoreKeepsBookmarksAndHolds) {
  const auto file = backup().create(kBackupPw).bytes;
  db_->upsert("bookmarks", {{"id", "bm1"}, {"camera_id", "c1"}, {"start_us", 1}, {"end_us", 2}, {"locked", 1}});
  db_->upsert("retention_holds", {{"id", "h1"}, {"camera_id", "c1"}, {"from_us", 1}, {"to_us", 2}, {"source", "legal"}});
  auto r = restore(std::string(file.begin(), file.end()), kBackupPw, kAdminPw);
  ASSERT_TRUE(r);
  ASSERT_EQ(r->status, 200) << r->body;
  EXPECT_FALSE(db_->query("SELECT 1 FROM bookmarks WHERE id='bm1'").empty());
  EXPECT_FALSE(db_->query("SELECT 1 FROM retention_holds WHERE id='h1'").empty());
  EXPECT_FALSE(json::parse(r->body)["counts"].contains("bookmarks"));
}

// 설정 파일을 쓸 수 없으면 DB 를 바꾸기 전에 멈춘다 — 설정은 그대로이고 실패가 감사에 남는다.
TEST_F(ConfigBackupRestTest, UnwritableConfigFileChangesNothingAndIsAudited) {
  httplib::Client cli("127.0.0.1", api_->port());
  cli.set_read_timeout(30);
  auto b = cli.Post("/api/v1/system/config-backup", auth(), json{{"password", kBackupPw}}.dump(), "application/json");
  ASSERT_TRUE(b && b->status == 200);
  mutateConfig();
  const json changed = configTables();
  const int64_t epoch = auth_->permEpoch();
  auto tmp = config_file_;
  tmp += ".restore.tmp";
  std::filesystem::create_directories(tmp / "x");  // 임시 파일 자리를 막는다
  auto r = restore(b->body, kBackupPw, kAdminPw);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->status, 500) << r->body;
  EXPECT_EQ(configTables(), changed);
  EXPECT_EQ(auth_->permEpoch(), epoch);
  const auto rs = rows("config.restore");
  ASSERT_EQ(rs.size(), 1u);
  EXPECT_EQ(rs[0]["result"], "failed");
  EXPECT_EQ(rs[0]["detail"]["sha256"].get<std::string>().size(), 64u);
}

// DB 는 되돌렸는데 설정 파일만 바꾸지 못했으면: 권한은 이미 바뀌었으므로 perm_epoch 를 올려 세션을 다시 평가하고, 부분 실패를
// 응답과 감사에 남긴다.
TEST_F(ConfigBackupRestTest, ConfigFileFailureAfterCommitStillReevaluatesAndIsAudited) {
  httplib::Client cli("127.0.0.1", api_->port());
  cli.set_read_timeout(30);
  const json original = configTables();
  auto b = cli.Post("/api/v1/system/config-backup", auth(), json{{"password", kBackupPw}}.dump(), "application/json");
  ASSERT_TRUE(b && b->status == 200);
  mutateConfig();
  const int64_t epoch = auth_->permEpoch();
  std::filesystem::remove(config_file_);
  std::filesystem::create_directories(config_file_ / "x");  // 이름 바꾸기가 실패하게
  auto r = restore(b->body, kBackupPw, kAdminPw);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->status, 500) << r->body;
  EXPECT_EQ(json::parse(r->body)["error"]["details"]["tables_restored"], true) << r->body;
  EXPECT_EQ(configTables(), original);
  EXPECT_EQ(auth_->permEpoch(), epoch + 1);
  const auto rs = rows("config.restore");
  ASSERT_EQ(rs.size(), 1u);
  EXPECT_EQ(rs[0]["result"], "failed");
  EXPECT_EQ(rs[0]["reason"], "config_file");
  EXPECT_EQ(rs[0]["detail"]["sha256"].get<std::string>().size(), 64u);
  auto tmp = config_file_;
  tmp += ".restore.tmp";
  EXPECT_FALSE(std::filesystem::exists(tmp));  // 남의 설정이 든 임시 파일을 두지 않는다
}

// 설정 파일은 바꿨는데 재봉인(설정 MAC)만 실패하면 옛 파일로 되돌린다 — 봉인과 다른 파일이 남으면 다음 시동이 거부된다.
// 기록 · 응답도 파일의 실제 상태와 같다.
TEST_F(ConfigBackupRestTest, ResealFailureRollsConfigFileBack) {
  httplib::Client cli("127.0.0.1", api_->port());
  cli.set_read_timeout(30);
  const json original = configTables();
  auto b = cli.Post("/api/v1/system/config-backup", auth(), json{{"password", kBackupPw}}.dump(), "application/json");
  ASSERT_TRUE(b && b->status == 200);
  mutateConfig();
  const std::string file_before = readFile(config_file_);
  const int64_t epoch = auth_->permEpoch();
  reseal_fails_ = true;
  auto r = restore(b->body, kBackupPw, kAdminPw);
  ASSERT_TRUE(r);
  EXPECT_EQ(resealed_, 1);
  EXPECT_EQ(r->status, 500) << r->body;
  const auto err = json::parse(r->body)["error"]["details"];
  EXPECT_EQ(err["reason"], "config_reseal");
  EXPECT_EQ(err["tables_restored"], true);
  EXPECT_EQ(configTables(), original);
  EXPECT_EQ(readFile(config_file_), file_before);  // 봉인과 같은 옛 파일
  EXPECT_EQ(auth_->permEpoch(), epoch + 1);
  const auto rs = rows("config.restore");
  ASSERT_EQ(rs.size(), 1u);
  EXPECT_EQ(rs[0]["result"], "failed");
  EXPECT_EQ(rs[0]["reason"], "config_reseal");
  EXPECT_EQ(rs[0]["detail"]["config_file_restored"], false);
  for (const char* left : {".restore.tmp", ".restore.old"}) {
    auto p = config_file_;
    p += left;
    EXPECT_FALSE(std::filesystem::exists(p)) << left;
  }

  // 원인이 없어지면 다시 복원해 끝까지 간다.
  reseal_fails_ = false;
  r = restore(b->body, kBackupPw, kAdminPw);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->status, 200) << r->body;
  EXPECT_NE(readFile(config_file_), file_before);
}

// 되돌리기까지 실패하면 봉인과 맞는 옛 파일의 사본(.restore.old)을 지우지 않는다 — 관리자가 되돌릴 수 있는 유일한 원본이다.
// 응답 · 감사는 파일이 봉인되지 않은 채 바뀌어 있음을 알린다.
TEST_F(ConfigBackupRestTest, FailedRollbackKeepsSealedCopyOfOldFile) {
  httplib::Client cli("127.0.0.1", api_->port());
  cli.set_read_timeout(30);
  auto b = cli.Post("/api/v1/system/config-backup", auth(), json{{"password", kBackupPw}}.dump(), "application/json");
  ASSERT_TRUE(b && b->status == 200);
  mutateConfig();
  const std::string sealed = readFile(config_file_);
  reseal_fails_ = block_rollback_ = true;
  auto r = restore(b->body, kBackupPw, kAdminPw);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->status, 500) << r->body;
  const auto err = json::parse(r->body)["error"];
  EXPECT_EQ(err["details"]["reason"], "config_reseal");
  EXPECT_EQ(err["details"]["config_file_restored"], true);
  auto keep = config_file_;
  keep += ".restore.old";
  ASSERT_TRUE(std::filesystem::exists(keep));
  EXPECT_EQ(readFile(keep), sealed);
  const auto rs = rows("config.restore");
  ASSERT_EQ(rs.size(), 1u);
  EXPECT_EQ(rs[0]["detail"]["config_file_restored"], true);
  EXPECT_EQ(rs[0]["result"], "failed");
}

}  // namespace

// ---- 복원의 직무 분리 · 부여 상한 · 자기 변경 · 마지막 보유자(PRD R8.4 · R21.8, 결정 E) — 어기면 아무것도 바꾸지 않고
// 거절하며 config.restore denied · perm.denied 를 남긴다. 성공하면 바뀐 계정 · 프로파일을 감사와 응답에 싣는다.
class ConfigRestorePolicyTest : public ConfigBackupRestTest {
 protected:
  // 지금 DB 로 백업을 만들고(서버 API 로는 만들 수 없는 상태도 시험이 DB 에 직접 넣는다) undo 로 되돌린 뒤 복원한다.
  std::pair<int, json> restoreAfter(const std::function<void()>& before_backup, const std::function<void()>& undo,
                                    const std::string& current = kAdminPw, const std::string& dry_run = {}) {
    before_backup();
    const auto file = backup().create(kBackupPw).bytes;
    file_ = std::string(file.begin(), file.end());
    undo();
    changed_ = configTables();
    auto r = restore(file_, kBackupPw, current, dry_run);
    EXPECT_TRUE(r);
    return {r ? r->status : 0, r ? json::parse(r->body, nullptr, false) : json()};
  }
  void putUser(const std::string& id, const std::vector<std::string>& roles) {
    dto::User u;
    u.id = id;
    u.username = id;
    u.roles = roles;
    db::UserRepo(*db_).put(u, auth_->hashPassword("Some#pass2026"));
  }
  void expectDenied(const std::pair<int, json>& r, int status, const std::string& code) {
    EXPECT_EQ(r.first, status) << r.second.dump();
    EXPECT_EQ(r.second["error"]["code"], code) << r.second.dump();
    EXPECT_EQ(configTables(), changed_);  // 되돌렸다
    bool restore_denied = false, perm_denied = false;
    for (const auto& row : rows("config.restore"))
      if (row["result"] == "denied" && row["reason"] == code) restore_denied = true;
    for (const auto& row : rows("perm.denied"))
      if (row["reason"] == code) perm_denied = true;
    EXPECT_TRUE(restore_denied);
    EXPECT_TRUE(perm_denied);
  }
  json changed_;
  std::string file_;  // 마지막 restoreAfter 의 백업 파일
};

TEST_F(ConfigRestorePolicyTest, AuditorWithOtherPermissionsIsSodConflict) {
  const auto r = restoreAfter([&] { putUser("mixed", {auth::kAuditorRole, "role-monitor"}); },
                              [&] { db::UserRepo(*db_).remove("mixed"); });
  expectDenied(r, 409, "sod_conflict");
}

TEST_F(ConfigRestorePolicyTest, ProfileBeyondActorsPermissionsIsRefused) {
  dto::RoleProfile extra;
  extra.id = "role-audit-copy";
  extra.name = "감사 복제";
  extra.global = {"audit.view"};  // 관리자(시스템관리자)는 audit.view 가 없다
  const auto r = restoreAfter([&] { db::RoleRepo(*db_).put(extra); }, [&] { db::RoleRepo(*db_).remove(extra.id); });
  expectDenied(r, 403, "grant_exceeds_actor");
}

TEST_F(ConfigRestorePolicyTest, ChangingOwnAccountIsSelfChange) {
  const auto admin = *db::UserRepo(*db_).findByUsername("admin");
  // 백업 뒤 자기 비밀번호를 바꿨다 — 복원이 옛 비밀번호(해시)로 되돌리면 자기 변경이다.
  const auto r = restoreAfter([] {}, [&] { auth_->setPassword(admin.id, "Newer#pass2026", false); }, "Newer#pass2026");
  expectDenied(r, 403, "self_change");
}

TEST_F(ConfigRestorePolicyTest, RemovingLastAuditorIsLastHolder) {
  // 백업에는 감사자가 없고, 그 뒤 감사자를 만들었다 — replace 복원이 마지막 감사자를 지우게 된다.
  const auto r = restoreAfter([] {}, [&] { putUser("auditor1", {auth::kAuditorRole}); });
  expectDenied(r, 409, "last_holder");
}

TEST_F(ConfigRestorePolicyTest, SuccessfulRestoreAuditsChangedAccountsAndProfiles) {
  dto::RoleProfile watch;
  watch.id = "role-watch";
  watch.name = "관제 보조";
  watch.global = {"system.config"};
  const auto r = restoreAfter([] {}, [&] {
    putUser("newcomer", {"role-monitor"});
    db::RoleRepo(*db_).put(watch);
  });
  ASSERT_EQ(r.first, 200) << r.second.dump();
  const auto& users = r.second["changes"]["users"];
  ASSERT_EQ(users.size(), 1u);
  EXPECT_EQ(users[0]["id"], "newcomer");
  EXPECT_EQ(users[0]["change"], "removed");
  const auto& roles = r.second["changes"]["roles"];
  ASSERT_EQ(roles.size(), 1u);
  EXPECT_EQ(roles[0]["id"], "role-watch");
  EXPECT_EQ(roles[0]["change"], "removed");
  bool audited = false;
  for (const auto& row : rows("config.restore"))
    if (row["result"] == "ok") audited = row["detail"]["changes"] == r.second["changes"];
  EXPECT_TRUE(audited);
}

// 비밀번호는 맞지만 이 노드 키로 만들지 않은 파일(관리자가 직접 만든 파일)은 400 node_mac
TEST_F(ConfigRestorePolicyTest, BackupMadeWithAnotherNodeKeyIsRefused) {
  const auto file = backup(nullptr, "node-1", std::vector<uint8_t>(32, 0x77)).create(kBackupPw).bytes;
  const auto before = configTables();
  auto r = restore(std::string(file.begin(), file.end()), kBackupPw, kAdminPw);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->status, 400);
  EXPECT_EQ(json::parse(r->body)["error"]["details"]["reason"], "node_mac");
  EXPECT_EQ(configTables(), before);
}

// 다른 계정의 비밀번호가 옛 해시로 돌아가면 다음 로그인 때 바꾸게 하고(must_change) 세션을 끊고 auth.password_reset 을
// 남긴다 — REST 비밀번호 초기화와 같게(결정 E 리뷰 E1).
TEST_F(ConfigRestorePolicyTest, RevertedPasswordOfAnotherAccountMustBeChanged) {
  const auto r = restoreAfter([&] { putUser("op1", {"role-monitor"}); },
                              [&] { auth_->setPassword("op1", "Newer#pass2026", false); });
  ASSERT_EQ(r.first, 200) << r.second.dump();
  EXPECT_TRUE(db::UserRepo(*db_).get("op1")->must_change_password);
  bool reset = false;
  for (const auto& row : rows("auth.password_reset"))
    if (row["detail"]["user"] == "op1" && row["reason"] == "config_restore") reset = true;
  EXPECT_TRUE(reset);
  bool listed = false;
  for (const auto& u : r.second["changes"]["users"])
    if (u["id"] == "op1" && u.value("password", false)) listed = true;
  EXPECT_TRUE(listed);
}

// 계정 관리 권한(user.manage)이 없는 설정 관리자는 다른 계정을 켜거나 바꾸는 복원을 할 수 없다(결정 E 리뷰 E1).
TEST_F(ConfigRestorePolicyTest, ActorWithoutUserManageCannotChangeOtherAccounts) {
  dto::RoleProfile cfg;
  cfg.id = "role-cfg";
  cfg.name = "설정 관리";
  cfg.global = {"system.config"};
  constexpr const char* kCfgPw = "Config#pass2026";
  const auto r = restoreAfter(
      [&] {
        db::RoleRepo(*db_).put(cfg);
        putUser("cfgadmin", {"role-cfg"});
        auth_->setPassword("cfgadmin", kCfgPw, false);
        putUser("op1", {"role-cfg"});  // 행위자가 줄 수 있는 할당 — user.manage 가 없다는 것만으로 막혀야 한다
      },
      [&] {
        auto u = *db::UserRepo(*db_).get("op1");
        u.enabled = false;
        db::UserRepo(*db_).put(u, std::nullopt);
        std::string err;
        auto t = auth_->login("cfgadmin", kCfgPw, "127.0.0.1", &err);
        ASSERT_TRUE(t) << err;
        token_ = t->first;
      },
      kCfgPw);
  expectDenied(r, 403, "grant_exceeds_actor");
  EXPECT_FALSE(db::UserRepo(*db_).get("op1")->enabled);
}

// 설정 파일은 허용 목록의 키만 백업 값으로 되돌리고, 로컬 콘솔 전용 값(product.profile 등) · 보안 값(password_iterations ·
// onvif · time)은 지금 값으로 남겨 결과에 적는다(결정 E 리뷰 E2 · I · E 리뷰 MINOR ②).
TEST_F(ConfigBackupTest, RestoreOnlyRevertsAllowedConfigKeys) {
  writeFile(config_file_, R"({"node":{"id":"node-1"},"live_linger_s":30,"password_iterations":600000,"time":{"ntp_servers":["a"]}})");
  auto b = backup();
  const auto created = b.create(kBackupPw);
  writeFile(config_file_,
            R"({"node":{"id":"node-1"},"live_linger_s":60,"product":{"profile":"certified"},"password_iterations":900000,)"
            R"("time":{"ntp_servers":["b"]},"onvif":{"discovery":false}})");
  const auto r = b.restore(created.bytes, kBackupPw, "replace");
  EXPECT_TRUE(r.config_file_restored);
  EXPECT_EQ(r.config_local_kept, (std::vector<std::string>{"onvif", "password_iterations", "product", "time"}));
  const auto j = json::parse(readFile(config_file_));
  EXPECT_EQ(j["live_linger_s"], 30);                 // 허용 목록 — 백업 값
  EXPECT_EQ(j["product"]["profile"], "certified");  // --set-profile 로만 바꾼다
  EXPECT_EQ(j["password_iterations"], 900000);      // 보안 값은 과거로 돌아가지 않는다
  EXPECT_EQ(j["time"]["ntp_servers"], json::array({"b"}));
  EXPECT_EQ(j["onvif"]["discovery"], false);
}

// 지워졌다가 복원으로 다시 생긴 다른 계정도 옛 비밀번호 해시를 가져오므로 다음 로그인 때 바꾸게 한다(I · E 리뷰 MINOR ①).
TEST_F(ConfigRestorePolicyTest, RecreatedAccountWithOldPasswordMustChangeIt) {
  const auto r = restoreAfter([&] { putUser("op1", {"role-monitor"}); }, [&] { db::UserRepo(*db_).remove("op1"); });
  ASSERT_EQ(r.first, 200) << r.second.dump();
  EXPECT_TRUE(db::UserRepo(*db_).get("op1")->must_change_password);
  bool reset = false;
  for (const auto& row : rows("auth.password_reset"))
    if (row["detail"]["user"] == "op1") reset = true;
  EXPECT_TRUE(reset);
}

// spare 13 — dry_run: 같은 재인증 · R8.4 검사를 거쳐 바뀔 계정 · 프로파일(changes) · 수(counts)만 돌려주고 아무것도 바꾸지 않는다
// (테이블 · oplog · perm_epoch · 설정 파일 그대로, config.restore ok 감사 없음). 뒤이은 실제 복원의 changes 와 같다.
TEST_F(ConfigRestorePolicyTest, DryRunReportsChangesWithoutApplying) {
  dto::RoleProfile watch;
  watch.id = "role-watch";
  watch.name = "관제 보조";
  watch.global = {"system.config"};
  int64_t seq = 0, epoch = 0;
  const auto r = restoreAfter([] {}, [&] {
    putUser("newcomer", {"role-monitor"});
    db::RoleRepo(*db_).put(watch);
    writeFile(config_file_, R"({"node":{"id":"node-1"},"live_linger_s":45})");
    seq = db_->lastSeq();
    epoch = auth_->permEpoch();
  }, kAdminPw, "true");
  ASSERT_EQ(r.first, 200) << r.second.dump();
  EXPECT_EQ(r.second["dry_run"], true);
  ASSERT_EQ(r.second["changes"]["users"].size(), 1u);
  EXPECT_EQ(r.second["changes"]["users"][0]["id"], "newcomer");
  EXPECT_EQ(r.second["changes"]["users"][0]["change"], "removed");
  EXPECT_EQ(r.second["changes"]["roles"][0]["id"], "role-watch");
  EXPECT_GE(r.second["counts"]["users"]["removed"].get<int>(), 1);
  EXPECT_EQ(r.second["config_file_restored"], true);  // 실제 복원이면 되돌릴 것
  EXPECT_EQ(configTables(), changed_);
  EXPECT_EQ(db_->lastSeq(), seq);
  EXPECT_EQ(auth_->permEpoch(), epoch);
  EXPECT_NE(readFile(config_file_).find("45"), std::string::npos);  // 설정 파일 그대로
  EXPECT_TRUE(rows("config.restore").empty());
  const auto pv = rows("config.restore.preview");  // 미리보기도 책임 추적 — counts 만, 계정 변경 목록 없음
  ASSERT_EQ(pv.size(), 1u);
  EXPECT_EQ(pv[0]["result"], "ok");
  EXPECT_EQ(pv[0]["detail"]["counts"], r.second["counts"]);
  EXPECT_FALSE(pv[0]["detail"].contains("changes"));
  EXPECT_FALSE(std::filesystem::exists(config_file_.string() + ".restore.old"));

  auto real = restore(file_, kBackupPw, kAdminPw);
  ASSERT_TRUE(real);
  ASSERT_EQ(real->status, 200) << real->body;
  EXPECT_EQ(json::parse(real->body)["changes"], r.second["changes"]);
  EXPECT_NE(readFile(config_file_).find("30"), std::string::npos);  // 실제 복원은 되돌린다
}

// dry_run 도 R8.4 위반이면 같은 오류이고(무엇 때문인지 details.changes), 시도는 감사에 남는다(detail dry_run). 잘못된 값은 400.
TEST_F(ConfigRestorePolicyTest, DryRunPolicyViolationShowsChangesAndIsAudited) {
  const auto r = restoreAfter([&] { putUser("mixed", {auth::kAuditorRole, "role-monitor"}); },
                              [&] { db::UserRepo(*db_).remove("mixed"); }, kAdminPw, "true");
  expectDenied(r, 409, "sod_conflict");
  EXPECT_TRUE(r.second["error"]["details"]["changes"].is_object()) << r.second.dump();
  bool flagged = false;
  for (const auto& row : rows("config.restore")) flagged |= row["detail"].value("dry_run", false);
  EXPECT_TRUE(flagged);
  auto bad = restore(file_, kBackupPw, kAdminPw, "yes");
  ASSERT_TRUE(bad);
  EXPECT_EQ(bad->status, 400);
}
