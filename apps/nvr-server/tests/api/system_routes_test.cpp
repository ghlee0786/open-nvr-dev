// V4 감사 조회(정렬 · 여러 값 · match · q · 잘못된 값 400) · V5 GET /system/version(로그인 전 · 뒤) ·
// V8 POST /system/selftest(권한 · 한 항목 실패 → ok:false · 감사 · 나머지 통과) · GET /system/selftest(마지막 결과 읽기).
#include <atomic>
#include <chrono>
#include <filesystem>
#include <future>
#include <thread>

#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include "api/api_server.h"
#include "api/core_routes.h"
#include "api/volume_space.h"
#include "app/config.h"
#include "db/repos.h"
#include "nvrstore/recindex.h"
#include "selftest/builtin.h"
#include "selftest/registry.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;

namespace {

constexpr const char* kAdminPw = "Adm1n!pass";
constexpr const char* kPw = "Audit1!pass";

class SystemRoutesTest : public ::testing::Test {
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
    addUser("u-aud", "auditor1", "role-auditor");
    addUser("u-mon", "monitor1", "role-monitor");

    selftests_ = std::make_unique<selftest::SelfTestRegistry>(audit_.get());
    selftests_->add(selftest::kcryptoSelfTest());
    selftests_->add(selftest::auditSelfTest(*audit_));
    selftests_->add(selftest::makeSelfTest("record", [this] {
      ++record_runs_;
      return selftest::SelfTestResult{record_ok_, record_ok_ ? "볼륨 1개 쓰기 가능" : "볼륨에 쓸 수 없다(시험)"};
    }));
    ctx_.db = db_.get();
    ctx_.auth = auth_.get();
    ctx_.perms = perms_.get();
    ctx_.audit = audit_.get();
    ctx_.selftest = selftests_.get();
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

  std::pair<int, json> call(const std::string& method, const std::string& path, const std::string& token = {}) {
    httplib::Client cli("127.0.0.1", api_->port());
    cli.set_read_timeout(30);
    httplib::Headers h;
    if (!token.empty()) h.emplace("Authorization", "Bearer " + token);
    auto r = method == "GET" ? cli.Get(path, h) : cli.Post(path, h, "", "application/json");
    if (!r) return {0, nullptr};
    return {r->status, json::parse(r->body, nullptr, false)};
  }

  void put(const std::string& action, const std::string& user, const std::string& result, const std::string& target,
           const std::string& reason = {}) {
    auth::AuditEvent e;
    e.action = action;
    e.username = user;
    e.user_id = "id-" + user;
    e.result = result;
    e.target = target;
    e.reason = reason;
    ASSERT_TRUE(audit_->write(e));
  }
  // 응답 행 가운데 감사 조회 자신(audit.view)을 뺀 action · username 차례
  static std::vector<std::string> seen(const json& rows, const char* key) {
    std::vector<std::string> out;
    for (const auto& r : rows)
      if (r["action"] != "audit.view") out.push_back(r[key].get<std::string>());
    return out;
  }

  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::AuthService> auth_;
  std::unique_ptr<auth::PermissionEvaluator> perms_;
  std::unique_ptr<auth::AuditLog> audit_;
  std::unique_ptr<selftest::SelfTestRegistry> selftests_;
  std::atomic<bool> record_ok_{true};
  std::atomic<int> record_runs_{0};  // 자체시험 항목이 실제로 돈 횟수
  api::RouteContext ctx_;
  std::unique_ptr<api::ApiServer> api_;
  std::string admin_;
};

}  // namespace

TEST_F(SystemRoutesTest, AuditQuerySortsOrsAndRejectsBadValues) {
  put("auth.login", "kim", "ok", "u-kim");
  put("camera.update", "lee", "ok", "Cam-North", "이름 변경");
  put("auth.lockout", "park", "failed", "u-park", "bad_password");
  put("export.create", "kim", "ok", "cam-2");
  const auto aud = login("auditor1", kPw);

  auto [st, rows] = call("GET", "/api/v1/audit?action=auth.login,auth.lockout,export.create&sort=user&order=asc", aud);
  ASSERT_EQ(st, 200) << rows.dump();
  EXPECT_EQ(seen(rows, "username"), (std::vector<std::string>{"kim", "kim", "park"}));
  EXPECT_EQ(seen(rows, "action"), (std::vector<std::string>{"auth.login", "export.create", "auth.lockout"}));

  std::tie(st, rows) = call("GET", "/api/v1/audit?user=lee&result=failed&match=any&sort=seq&order=asc", aud);
  ASSERT_EQ(st, 200);
  EXPECT_EQ(seen(rows, "action"), (std::vector<std::string>{"camera.update", "auth.lockout"}));
  std::tie(st, rows) = call("GET", "/api/v1/audit?user=lee&result=failed", aud);  // 기본 match=all
  EXPECT_TRUE(seen(rows, "action").empty());

  std::tie(st, rows) = call("GET", "/api/v1/audit?q=cam-&sort=action&order=desc", aud);
  ASSERT_EQ(st, 200);
  EXPECT_EQ(seen(rows, "action"), (std::vector<std::string>{"export.create", "camera.update"}));

  for (const char* bad : {"sort=ip", "order=up", "match=some", "sort="}) {
    std::tie(st, rows) = call("GET", std::string("/api/v1/audit?") + bad, aud);
    EXPECT_EQ(st, 400) << bad;
    EXPECT_EQ(rows["error"]["code"], "bad_request") << bad;
    std::tie(st, rows) = call("GET", std::string("/api/v1/audit/export?") + bad, aud);
    EXPECT_EQ(st, 400) << bad;
  }
  // 조회 감사의 대상에 정렬 · 조건이 남는다
  auth::AuditQuery q;
  q.action = "audit.view";
  q.q = "\"match\":\"any\"";
  EXPECT_EQ(audit_->list(q).size(), 1u);
}

// health volumes[] 는 볼륨 공간 캐시만 읽는다(t17t bbdf MINOR 1 · 총괄): 공간을 재는 작업 스레드가 끊긴 볼륨에 막혀 있어도 health 는
// 곧바로 답하고 그 볼륨의 바이트 값 · 잰 시각(measured_us)은 null. 재고 나면 캐시 값이 나온다.
TEST_F(SystemRoutesTest, HealthVolumesReadSpaceCacheWithoutWaiting) {
  using namespace std::chrono_literals;
  auto index = nvr::store::RecIndex::open(dir_.path() / "recindex.db");
  const auto vol = dir_.path() / "vol";
  std::filesystem::create_directories(vol);
  index->ensureVolume(vol, "record");
  auto gate = std::make_shared<std::promise<void>>();
  auto calls = std::make_shared<std::atomic<int>>(0);
  api::VolumeSpace cache(20ms, [opened = gate->get_future().share(), calls](const std::filesystem::path&) {
    ++*calls;
    opened.wait();  // 끊긴 네트워크 볼륨
    return std::optional<api::VolumeSpace::Space>(api::VolumeSpace::Space{1000, 250});
  });
  ctx_.recindex = index.get();
  ctx_.volume_space = &cache;
  cache.setVolumes({vol});
  for (int i = 0; i < 500 && *calls == 0; ++i) std::this_thread::sleep_for(10ms);
  ASSERT_GE(*calls, 1);

  const auto t0 = std::chrono::steady_clock::now();
  auto [st, h] = call("GET", "/api/v1/system/health", admin_);
  EXPECT_LT(std::chrono::steady_clock::now() - t0, 2s);
  ASSERT_EQ(st, 200) << h.dump();
  ASSERT_EQ(h["volumes"].size(), 1u) << h.dump();
  EXPECT_TRUE(h["volumes"][0]["total_bytes"].is_null()) << h.dump();
  EXPECT_TRUE(h["volumes"][0]["free_bytes"].is_null()) << h.dump();
  EXPECT_TRUE(h["volumes"][0]["measured_us"].is_null()) << h.dump();

  gate->set_value();
  json v;
  for (int i = 0; i < 500; ++i) {
    v = call("GET", "/api/v1/system/health", admin_).second["volumes"][0];
    if (v["total_bytes"].is_number_integer()) break;
    std::this_thread::sleep_for(10ms);
  }
  EXPECT_EQ(v["total_bytes"], 1000) << v.dump();
  EXPECT_EQ(v["free_bytes"], 250) << v.dump();
  ASSERT_TRUE(v["measured_us"].is_number_integer()) << v.dump();
  EXPECT_GT(v["measured_us"].get<int64_t>(), 0);
  EXPECT_EQ(v.size(), 6u) << v.dump();
  ctx_.volume_space = nullptr;
  ctx_.recindex = nullptr;
}

TEST_F(SystemRoutesTest, VersionIsPublicBeforeLoginAndDetailedAfter) {
  auto [st, pub] = call("GET", "/api/v1/system/version");
  ASSERT_EQ(st, 200);
  EXPECT_EQ(pub.size(), 2u) << pub.dump();
  EXPECT_TRUE(pub.contains("product"));
  EXPECT_TRUE(pub.contains("version"));
  std::tie(st, pub) = call("GET", "/api/v1/system/version", "not-a-token");
  EXPECT_EQ(pub.size(), 2u);

  auto [st2, full] = call("GET", "/api/v1/system/version", login("monitor1", kPw));  // 로그인만 요구
  ASSERT_EQ(st2, 200);
  EXPECT_EQ(full["version"], pub["version"]);
  ASSERT_TRUE(full["binaries"].is_array());
  ASSERT_GE(full["binaries"].size(), 1u);
  EXPECT_EQ(full["binaries"][0]["sha256"].get<std::string>().size(), 64u);
  EXPECT_FALSE(full["openssl"]["version_text"].get<std::string>().empty());
  EXPECT_TRUE(full["openssl"]["version_num"].is_number());
  EXPECT_TRUE(full.contains("manifest_sha256"));
}

TEST_F(SystemRoutesTest, SelfTestNeedsPermissionAndReportsFailingItem) {
  auto [st, body] = call("POST", "/api/v1/system/selftest", login("monitor1", kPw));
  EXPECT_EQ(st, 403);
  EXPECT_EQ(body["error"]["code"], "forbidden");

  std::tie(st, body) = call("POST", "/api/v1/system/selftest", login("auditor1", kPw));  // audit.view 로 된다
  ASSERT_EQ(st, 200) << body.dump();
  EXPECT_TRUE(body["ok"].get<bool>()) << body.dump();
  EXPECT_EQ(body["trigger"], "manual");

  record_ok_ = false;  // 시험 훅 — 한 항목만 실패
  std::tie(st, body) = call("POST", "/api/v1/system/selftest", admin_);
  ASSERT_EQ(st, 200);
  EXPECT_FALSE(body["ok"].get<bool>());
  ASSERT_EQ(body["items"].size(), 3u);
  for (const auto& i : body["items"]) EXPECT_EQ(i["ok"].get<bool>(), i["name"] != "record") << i.dump();

  auth::AuditQuery q;
  q.action = "system.selftest";
  q.sort = "seq";
  q.order = "asc";
  const auto rows = audit_->list(q);
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_EQ(rows[0]["target"], "all");
  EXPECT_EQ(rows[0]["username"], "auditor1");
  EXPECT_EQ(rows[1]["target"], "record");
  EXPECT_EQ(rows[1]["result"], "failed");
  EXPECT_EQ(rows[1]["username"], "admin");
  EXPECT_EQ(rows[1]["reason"], "볼륨에 쓸 수 없다(시험)");
}

// U-019 — 로그인 응답에 설정의 사이트(관제센터) 이름(site.name)이 실린다. 설정이 없으면 빈 이름.
TEST_F(SystemRoutesTest, LoginResponseCarriesSiteName) {
  auto loginBody = [this] {
    httplib::Client cli("127.0.0.1", api_->port());
    cli.set_read_timeout(30);
    const json in = {{"user", "monitor1"}, {"password", kPw}, {"force", true}};
    auto r = cli.Post("/api/v1/auth/login", in.dump(), "application/json");
    EXPECT_TRUE(r);
    EXPECT_EQ(r ? r->status : 0, 200);
    return r ? json::parse(r->body, nullptr, false) : json();
  };
  auto j = loginBody();
  ASSERT_TRUE(j.contains("site")) << j.dump();
  EXPECT_EQ(j["site"]["name"], "");

  app::Config cfg;
  cfg.site.name = "관제센터 A";
  ctx_.config = &cfg;
  j = loginBody();
  EXPECT_EQ(j["site"]["name"], "관제센터 A");
  ctx_.config = nullptr;
}

// 화면을 열 때(spare 10): 시동 · 일간 · 마지막 결과를 읽기만 한다 — 항목을 돌리지 않고 감사도 남기지 않는다.
TEST_F(SystemRoutesTest, SelfTestResultsAreReadWithoutRunningOrAuditing) {
  auto [st, body] = call("GET", "/api/v1/system/selftest", login("monitor1", kPw));
  EXPECT_EQ(st, 403);
  EXPECT_EQ(body["error"]["code"], "forbidden");

  const std::string auditor = login("auditor1", kPw);
  std::tie(st, body) = call("GET", "/api/v1/system/selftest", auditor);  // audit.view 로 된다
  ASSERT_EQ(st, 200) << body.dump();
  EXPECT_TRUE(body["last"].is_null()) << body.dump();
  EXPECT_TRUE(body["startup"].is_null());

  const json startup = selftests_->run("startup");  // 서버 시동이 하는 실행
  const int runs = record_runs_;
  auth::AuditQuery q;
  q.action = "system.selftest";
  const size_t audited = audit_->list(q).size();

  std::tie(st, body) = call("GET", "/api/v1/system/selftest", admin_);  // system.config 로 된다
  ASSERT_EQ(st, 200) << body.dump();
  EXPECT_EQ(body["startup"], startup);
  EXPECT_EQ(body["last"], startup);
  EXPECT_TRUE(body["daily"].is_null());
  EXPECT_TRUE(body["manual"].is_null());
  EXPECT_EQ(record_runs_, runs);                  // 읽기는 돌리지 않는다
  EXPECT_EQ(audit_->list(q).size(), audited);     // 읽기는 감사를 남기지 않는다

  record_ok_ = false;
  std::tie(st, body) = call("POST", "/api/v1/system/selftest", admin_);
  ASSERT_EQ(st, 200);
  std::tie(st, body) = call("GET", "/api/v1/system/selftest", auditor);
  ASSERT_EQ(st, 200);
  EXPECT_EQ(body["last"]["trigger"], "manual");
  EXPECT_FALSE(body["last"]["ok"].get<bool>());
  EXPECT_EQ(body["manual"], body["last"]);
  EXPECT_EQ(body["startup"], startup);  // 시동 결과는 그대로
}

TEST_F(SystemRoutesTest, SelfTestResultsAre404WithoutRegistry) {
  ctx_.selftest = nullptr;
  api_->stop();
  api_ = std::make_unique<api::ApiServer>(*auth_);
  api::registerCoreRoutes(*api_, ctx_);
  ASSERT_TRUE(api_->start("127.0.0.1", nvr::test::allocatePort()));
  EXPECT_EQ(call("GET", "/api/v1/system/selftest", admin_).first, 404);
}

// 총괄(U-046) — health 의 카메라 상태 수(PRD REST 표 /system/health). camera_states 는 상태마다 수이고 합이 cameras 다.
// 수집 관리자가 없으면(시험 구성) 켜진 카메라는 연결을 열지 않은 것(idle), 끈 카메라는 disabled.
TEST_F(SystemRoutesTest, HealthCountsCamerasByState) {
  for (const auto& [id, enabled] : std::vector<std::pair<std::string, bool>>{{"cam-a", true}, {"cam-b", true}, {"cam-c", false}}) {
    nvr::dto::Camera c;
    c.id = id;
    c.name = id;
    c.host = "10.0.0.1";
    c.enabled = enabled;
    db::CameraRepo(*db_).put(c, std::nullopt);
  }
  auto [st, h] = call("GET", "/api/v1/system/health", admin_);
  ASSERT_EQ(st, 200) << h.dump();
  EXPECT_EQ(h["cameras"], 3);
  EXPECT_EQ(h["camera_states"],
            (json{{"online", 0}, {"offline", 0}, {"auth_failed", 0}, {"unsupported", 0}, {"idle", 2}, {"disabled", 1}}))
      << h.dump();
}

// U-054 K3 ⑨(총괄) — health 의 CPU · 메모리(PRD REST 표 /system/health). cpu{percent} 는 노드 부하 표본(NodeLoadMeter — 첫 표본 ·
// 부하 측정기가 없으면 null), memory{total_bytes, used_bytes, percent} 는 이 기계 물리 메모리. gpu · net 은 PRD 에 없어 내지 않는다.
TEST_F(SystemRoutesTest, HealthCarriesCpuAndMemory) {
  auto [st, h] = call("GET", "/api/v1/system/health", admin_);
  ASSERT_EQ(st, 200) << h.dump();
  EXPECT_TRUE(h.contains("cpu") && h["cpu"].is_null()) << h.dump();  // 부하 측정기 없음
  ASSERT_TRUE(h["memory"].is_object()) << h.dump();
  const auto total = h["memory"]["total_bytes"].get<int64_t>(), used = h["memory"]["used_bytes"].get<int64_t>();
  EXPECT_GT(total, 0);
  EXPECT_GT(used, 0);
  EXPECT_LE(used, total);
  const double pct = h["memory"]["percent"].get<double>();
  EXPECT_GT(pct, 0.0);
  EXPECT_LE(pct, 100.0);
  EXPECT_FALSE(h.contains("gpu"));
  EXPECT_FALSE(h.contains("net"));

  ctx_.node_load = [] { return json{{"cpu_pct", 12.5}, {"rx_mbps", 3.0}}; };
  std::tie(st, h) = call("GET", "/api/v1/system/health", admin_);
  EXPECT_EQ(h["cpu"], (json{{"percent", 12.5}})) << h.dump();
  ctx_.node_load = [] { return json::object(); };  // 첫 표본 — 아직 cpu_pct 가 없다
  std::tie(st, h) = call("GET", "/api/v1/system/health", admin_);
  EXPECT_TRUE(h["cpu"].is_null()) << h.dump();
}
