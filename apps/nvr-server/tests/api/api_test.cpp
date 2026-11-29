#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <asio.hpp>
#include <asio/ssl.hpp>

#include <atomic>
#include <map>
#include <chrono>
#include <thread>
#include <set>

#include "api/api_server.h"
#include "api/core_routes.h"
#include "api/rule_engine.h"
#include "db/repos.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "nvrtls/cert_store.h"
#include "nvrtls/tls_provider.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;
namespace dto = nvr::dto;
namespace perm = nvr::perm;

namespace {

// 이 시험 틀의 AuditLog 는 옛 표(nvr.db)에 쓴다 — 행의 detail 은 {"result","reason","detail"} 을 담은 글자다. 그 안의 detail.
json legacyDetail(const json& row) {
  if (!row["detail"].is_string()) return row["detail"];
  const auto j = json::parse(row["detail"].get<std::string>(), nullptr, false);
  return j.is_object() && j.contains("detail") ? j["detail"] : j;
}

constexpr const char* kAdminPw = "Adm1n!pass";
constexpr const char* kUserPw = "User1!pass";

// 시험용 ISecretBox — aad 를 앞에 붙인 평문(감쌌는지 · aad 가 맞는지만 본다)
struct FakeSecretBox : ISecretBox {
  std::vector<uint8_t> seal(std::string_view aad, std::span<const uint8_t> plain) override {
    std::vector<uint8_t> out(aad.begin(), aad.end());
    out.push_back('#');
    out.insert(out.end(), plain.begin(), plain.end());
    return out;
  }
  std::optional<std::vector<uint8_t>> open(std::string_view aad, std::span<const uint8_t> sealed) override {
    if (sealed.size() <= aad.size() || !std::equal(aad.begin(), aad.end(), sealed.begin())) return std::nullopt;
    return std::vector<uint8_t>(sealed.begin() + aad.size() + 1, sealed.end());
  }
};

struct Reply {
  int status = 0;
  json body;
  std::string code() const { return body.is_object() && body.contains("error") ? body["error"].value("code", "") : ""; }
};

class ApiTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    db_ = db::Database::open(dir_.path() / "nvr.db");
    auth::AuthOptions opts;
    opts.password_iterations = 1000;
    opts.background = false;
    opts.now_us = [this] { return clock_.load(); };
    auth_ = std::make_unique<auth::AuthService>(*db_, opts);
    perms_ = std::make_unique<auth::PermissionEvaluator>(*db_);
    audit_ = std::make_unique<auth::AuditLog>(*db_, std::vector<uint8_t>(32, 0x42));
    auth_->bootstrapAdmin(kAdminPw);
    api_ = std::make_unique<api::ApiServer>(*auth_);
    api::registerCoreRoutes(*api_, api::CoreDeps{*db_, *auth_, *perms_, *audit_, &secrets_, {}});
    ASSERT_TRUE(api_->start("127.0.0.1", nvr::test::allocatePort()));
    admin_ = login("admin", kAdminPw);
    ASSERT_FALSE(admin_.empty());
  }
  void TearDown() override {
    if (api_) api_->stop();
  }

  Reply call(const std::string& method, const std::string& path, const std::string& token = {},
             const json& body = nullptr, httplib::Headers headers = {}) {
    httplib::Client cli("127.0.0.1", api_->port());
    cli.set_connection_timeout(5);
    cli.set_read_timeout(15);
    if (!token.empty()) headers.emplace("Authorization", "Bearer " + token);
    std::string payload = body.is_null() ? "" : body.dump();
    httplib::Result r;
    if (method == "GET")
      r = cli.Get(path, headers);
    else if (method == "POST")
      r = cli.Post(path, headers, payload, "application/json");
    else if (method == "PUT")
      r = cli.Put(path, headers, payload, "application/json");
    else
      r = cli.Delete(path, headers);
    Reply out;
    if (!r) return out;
    out.status = r->status;
    out.body = json::parse(r->body, nullptr, false);
    return out;
  }

  std::string login(const std::string& user, const std::string& pw) {
    auto r = call("POST", "/api/v1/auth/login", {}, {{"user", user}, {"password", pw}});
    return r.status == 200 ? r.body.value("token", "") : "";
  }

  // 관리자 API 로 사용자를 만들고 로그인한다.
  std::string userWithRoles(const std::string& name, std::vector<std::string> roles) {
    auto r = call("POST", "/api/v1/users", admin_, {{"username", name}, {"password", kUserPw}, {"roles", roles}});
    EXPECT_EQ(r.status, 201) << r.body.dump();
    return login(name, kUserPw);
  }

  std::string createCamera(const std::string& name, const std::string& region = {}) {
    auto r = call("POST", "/api/v1/cameras", admin_, {{"name", name}, {"host", "10.0.0.1"}, {"region_id", region}});
    EXPECT_EQ(r.status, 201) << r.body.dump();
    return r.body.value("id", "");
  }

  std::atomic<int64_t> clock_{nvr::nowUs()};  // 세션 시각(유휴 잠금)만 이 시계로 본다
  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::AuthService> auth_;
  std::unique_ptr<auth::PermissionEvaluator> perms_;
  std::unique_ptr<auth::AuditLog> audit_;
  FakeSecretBox secrets_;
  std::unique_ptr<api::ApiServer> api_;
  std::string admin_;
};

TEST_F(ApiTest, LoginSuccessReturnsLoginResponse) {
  auto r = call("POST", "/api/v1/auth/login", {}, {{"user", "admin"}, {"password", kAdminPw}});
  ASSERT_EQ(r.status, 200);
  auto lr = r.body.get<dto::LoginResponse>();
  EXPECT_EQ(lr.token.size(), 64u);
  EXPECT_EQ(lr.user.username, "admin");
  EXPECT_EQ(lr.user.roles, std::vector<std::string>{"role-sysadmin"});
  EXPECT_FALSE(r.body["user"].contains("password"));
  std::vector<std::string> sysadmin;  // 직무 분리 — 감사 조회만 뺀 전부
  for (const auto& g : perm::kGlobalAll)
    if (g != "audit.view") sysadmin.push_back(g);
  EXPECT_EQ(lr.permissions, sysadmin);
  EXPECT_EQ(lr.session.kind, "mgmt");
  EXPECT_EQ(lr.session.idle_s, 600);
  EXPECT_EQ(lr.session.lock_mode, "screen");
  ASSERT_EQ(lr.cluster.nodes.size(), 1u);
  EXPECT_EQ(lr.cluster.nodes[0].role, "active");
  EXPECT_FALSE(lr.must_change_password);

  auto me = call("GET", "/api/v1/me", lr.token);
  ASSERT_EQ(me.status, 200);
  EXPECT_EQ(me.body["user"]["username"], "admin");
  // U-054 K3 ⑯ — 마지막 비밀번호 변경 시각(users.password_changed_us, µs). 비밀번호 화면의 「마지막 변경」 이 읽는다.
  ASSERT_TRUE(me.body["password_changed_us"].is_number_integer()) << me.body.dump();
  EXPECT_GT(me.body["password_changed_us"].get<int64_t>(), 0);
  EXPECT_LE(me.body["password_changed_us"].get<int64_t>(), nvr::nowUs());

  EXPECT_EQ(call("POST", "/api/v1/auth/logout", lr.token).status, 200);
  EXPECT_EQ(call("GET", "/api/v1/me", lr.token).status, 401);
}

TEST_F(ApiTest, LoginFailureAndLockAfterFiveFailures) {
  // 로그인 전 실패는 사유와 상관없이 401 login_failed 하나 — 남은 횟수 · 잠금 시각을 드러내지 않는다(34장 2.5.2).
  auto bad = call("POST", "/api/v1/auth/login", {}, {{"user", "admin"}, {"password", "wrong"}});
  EXPECT_EQ(bad.status, 401);
  EXPECT_EQ(bad.code(), "login_failed");
  EXPECT_FALSE(bad.body["error"].contains("details"));
  EXPECT_EQ(call("POST", "/api/v1/auth/login", {}, {{"user", "nobody"}, {"password", "x"}}).status, 401);
  for (int i = 0; i < 4; ++i) call("POST", "/api/v1/auth/login", {}, {{"user", "admin"}, {"password", "wrong"}});
  auto locked = call("POST", "/api/v1/auth/login", {}, {{"user", "admin"}, {"password", kAdminPw}});
  EXPECT_EQ(locked.status, 401);
  EXPECT_EQ(locked.code(), "login_failed");
  EXPECT_FALSE(locked.body["error"].contains("details"));
  // 잠긴 계정의 세션은 끊긴다.
  EXPECT_EQ(call("GET", "/api/v1/me", admin_).status, 401);

  std::vector<json> failed;
  for (const auto& r : audit_->list(0, 0, "admin", "auth.login", 100))
    if (r["detail"].is_string() && !r["detail"].get<std::string>().empty()) failed.push_back(r);
  ASSERT_EQ(failed.size(), 6u);  // 틀림 5(failed) + 잠김 1(denied)
  EXPECT_NE(failed[0]["detail"].get<std::string>().find("\"reason\":\"locked\""), std::string::npos);

  // 깨진 JSON 은 400
  httplib::Client cli("127.0.0.1", api_->port());
  auto r = cli.Post("/api/v1/auth/login", "{not json", "application/json");
  ASSERT_TRUE(r);
  EXPECT_EQ(r->status, 400);
  EXPECT_EQ(json::parse(r->body)["error"]["code"], "bad_request");
}

// S12 사용자 목록 읽기: 마지막 로그인(시각 · IP) · 열린 세션 수 · 잠김(시각 · 풀리는 시각 · 실패 수) · 마지막 실패 IP, 그리고
// GET /users/{id}/sessions(user.manage 만) — 토큰 · 해시는 응답에 없다.
TEST_F(ApiTest, UserListCarriesLoginLockAndOpenSessions) {
  const std::string kim_token = userWithRoles("kim", {"role-monitor"});
  ASSERT_FALSE(kim_token.empty());
  auto find = [&](const std::string& name) {
    for (const auto& u : call("GET", "/api/v1/users", admin_).body)
      if (u.value("username", "") == name) return u;
    return json();
  };
  json kim = find("kim");
  ASSERT_TRUE(kim.is_object());
  const std::string kim_id = kim["id"];
  EXPECT_GT(kim["last_login_us"].get<int64_t>(), 0);
  EXPECT_EQ(kim["last_login_ip"], "127.0.0.1");
  EXPECT_EQ(kim["open_sessions"], 1);
  EXPECT_EQ(kim["failed_count"], 0);
  EXPECT_EQ(kim["locked_until_us"], 0);
  EXPECT_FALSE(kim.contains("password"));
  EXPECT_EQ(call("GET", "/api/v1/users/" + kim_id, admin_).body["open_sessions"], 1);

  // 열린 세션 — 세션 id · 종류 · 시각 · IP · 상태만, 토큰 · 해시 없음
  auto ss = call("GET", "/api/v1/users/" + kim_id + "/sessions", admin_);
  ASSERT_EQ(ss.status, 200) << ss.body.dump();
  ASSERT_EQ(ss.body["sessions"].size(), 1u);
  const json& one = ss.body["sessions"][0];
  for (const char* k : {"session_id", "kind", "created_us", "ip", "state", "last_seen_us"}) EXPECT_TRUE(one.contains(k)) << k;
  for (const char* k : {"token", "token_hash", "resume_hash"}) EXPECT_FALSE(one.contains(k)) << k;
  EXPECT_EQ(ss.body.dump().find(kim_token), std::string::npos);
  EXPECT_EQ(ss.body.dump().find(auth::AuthService::tokenHash(kim_token)), std::string::npos);
  // user.manage 가 없으면 403 · 없는 사용자 404
  EXPECT_EQ(call("GET", "/api/v1/users/" + kim_id + "/sessions", kim_token).status, 403);
  EXPECT_EQ(call("GET", "/api/v1/users/no-such/sessions", admin_).status, 404);

  // 5번 틀리면 잠김: 잠긴 시각 · 풀리는 시각 · 마지막 실패 IP, 세션은 끊겨 0
  for (int i = 0; i < 5; ++i) call("POST", "/api/v1/auth/login", {}, {{"user", "kim"}, {"password", "틀림"}});
  kim = find("kim");
  EXPECT_GT(kim["locked_until_us"].get<int64_t>(), kim["locked_at_us"].get<int64_t>());
  EXPECT_GT(kim["locked_at_us"].get<int64_t>(), 0);
  EXPECT_EQ(kim["last_failed_ip"], "127.0.0.1");
  EXPECT_GT(kim["last_failed_us"].get<int64_t>(), 0);
  EXPECT_EQ(kim["open_sessions"], 0);
  EXPECT_TRUE(call("GET", "/api/v1/users/" + kim_id + "/sessions", admin_).body["sessions"].empty());
  // 잠금 해제 뒤에는 잠김 칸이 0
  ASSERT_EQ(call("POST", "/api/v1/users/" + kim_id + "/unlock", admin_, {{"reason", "본인 확인"}}).status, 200);
  kim = find("kim");
  EXPECT_EQ(kim["locked_until_us"], 0);
  EXPECT_EQ(kim["locked_at_us"], 0);
  // 사용자를 지우면 로그인 · 실패 기록(시각 · IP)과 잠금 행도 지운다
  ASSERT_EQ(call("DELETE", "/api/v1/users/" + kim_id, admin_).status, 200);
  EXPECT_TRUE(db_->query("SELECT 1 FROM user_login WHERE user_id=?", {kim_id}).empty());
  EXPECT_TRUE(db_->query("SELECT 1 FROM user_lockout WHERE user_id=?", {kim_id}).empty());
}

// S12 세션 강제 종료(사유 필수 · 감사 session.revoke) — 끊긴 세션의 토큰은 401. 다른 사용자의 세션 id 는 404.
// 열린 영상 스트림 목록(media-streams)은 Media 가 없는 이 구성에서 빈 목록 · 세션 키 없음.
TEST_F(ApiTest, ManagerEndsUserSessionWithReasonAndAudit) {
  const std::string kim_token = userWithRoles("kim2", {"role-monitor"});
  ASSERT_FALSE(kim_token.empty());
  std::string kim_id;
  for (const auto& u : call("GET", "/api/v1/users", admin_).body)
    if (u.value("username", "") == "kim2") kim_id = u["id"];
  ASSERT_FALSE(kim_id.empty());
  const auto ss = call("GET", "/api/v1/users/" + kim_id + "/sessions", admin_).body["sessions"];
  ASSERT_EQ(ss.size(), 1u);
  const std::string sid = ss[0]["session_id"];

  EXPECT_EQ(call("POST", "/api/v1/users/" + kim_id + "/sessions/" + sid + "/end", admin_, json::object()).status, 400);
  EXPECT_EQ(call("POST", "/api/v1/users/" + kim_id + "/sessions/" + sid + "/end", kim_token, {{"reason", "x"}}).status, 403);
  EXPECT_EQ(call("POST", "/api/v1/users/" + kim_id + "/sessions/no-such/end", admin_, {{"reason", "x"}}).status, 404);
  const auto ms = call("GET", "/api/v1/users/" + kim_id + "/media-streams", admin_);
  ASSERT_EQ(ms.status, 200) << ms.body.dump();
  EXPECT_TRUE(ms.body["streams"].is_array());

  ASSERT_EQ(call("POST", "/api/v1/users/" + kim_id + "/sessions/" + sid + "/end", admin_, {{"reason", "자리 비움 확인"}}).status, 200);
  EXPECT_EQ(call("GET", "/api/v1/me", kim_token).status, 401);
  EXPECT_TRUE(call("GET", "/api/v1/users/" + kim_id + "/sessions", admin_).body["sessions"].empty());
  const auto rows = audit_->list(0, 0, "admin", "session.revoke", 10);
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0]["target"], sid);
  EXPECT_NE(rows[0].dump().find("자리 비움 확인"), std::string::npos);
  // 이미 끝난 세션은 404
  EXPECT_EQ(call("POST", "/api/v1/users/" + kim_id + "/sessions/" + sid + "/end", admin_, {{"reason", "x"}}).status, 404);
}

// 없는 계정 · 틀린 비밀번호 · 잠김 · 비활성 · 관리 단말 IP 거부 · 업무 단말 IP 거부의 응답 본문이 바이트 단위로 같고,
// 진짜 사유는 감사 auth.login 의 reason 에만 남는다(34장 2.5.2 · TTA #7).
TEST_F(ApiTest, LoginFailuresAreIndistinguishable) {
  auto raw = [this](const std::string& user, const std::string& pw) {
    httplib::Client cli("127.0.0.1", api_->port());
    auto r = cli.Post("/api/v1/auth/login", json{{"user", user}, {"password", pw}}.dump(), "application/json");
    EXPECT_TRUE(r);
    return r ? std::to_string(r->status) + " " + r->body : std::string();
  };
  ASSERT_EQ(call("POST", "/api/v1/users", admin_, {{"username", "locked1"}, {"password", kUserPw}, {"roles", {"role-monitor"}}})
                .status,
            201);
  auto dis = call("POST", "/api/v1/users", admin_,
                  {{"username", "disabled1"}, {"password", kUserPw}, {"roles", {"role-monitor"}}, {"enabled", false}});
  ASSERT_EQ(dis.status, 201) << dis.body.dump();
  ASSERT_EQ(call("POST", "/api/v1/users", admin_, {{"username", "mgr1"}, {"password", kUserPw}, {"roles", {"role-sysadmin"}}})
                .status,
            201);
  // 업무 단말 제한 프로파일
  auto prof = call("POST", "/api/v1/roles", admin_, {{"name", "외부 금지"}, {"global", json::array()}, {"allowed_ips", {"10.9.9.9"}}});
  ASSERT_EQ(prof.status, 201) << prof.body.dump();
  ASSERT_EQ(call("POST", "/api/v1/users", admin_,
                 {{"username", "worker1"}, {"password", kUserPw}, {"roles", {prof.body["id"].get<std::string>()}}})
                .status,
            201);
  for (int i = 0; i < 5; ++i) raw("locked1", "wrong");
  auth_->setMgmtTerminals({});  // 관리 권한 계정(mgr1)은 이 IP 에서 거부된다

  const auto unknown = raw("nobody", kUserPw);
  EXPECT_EQ(unknown.rfind("401 ", 0), 0u) << unknown;
  EXPECT_NE(unknown.find("login_failed"), std::string::npos);
  EXPECT_EQ(raw("monitor9", "wrong"), unknown);
  EXPECT_EQ(raw("mgr1", "wrong"), unknown);       // 틀린 비밀번호
  EXPECT_EQ(raw("locked1", kUserPw), unknown);    // 잠김(맞는 비밀번호)
  EXPECT_EQ(raw("disabled1", kUserPw), unknown);  // 비활성
  EXPECT_EQ(raw("mgr1", kUserPw), unknown);       // 관리 단말 IP 거부
  EXPECT_EQ(raw("worker1", kUserPw), unknown);    // 업무 단말 IP 거부

  auto reasonOf = [this](const std::string& user) {
    std::set<std::string> out;
    for (const auto& row : audit_->list(0, 0, user, "auth.login", 100)) out.insert(row.dump());
    return out;
  };
  auto has = [&](const std::string& user, const std::string& reason) {
    for (const auto& s : reasonOf(user))
      if (s.find("\\\"reason\\\":\\\"" + reason + "\\\"") != std::string::npos || s.find("\"reason\":\"" + reason + "\"") != std::string::npos)
        return true;
    return false;
  };
  EXPECT_TRUE(has("nobody", "unknown_user"));
  EXPECT_TRUE(has("locked1", "locked"));
  EXPECT_TRUE(has("disabled1", "disabled"));
  EXPECT_TRUE(has("mgr1", "mgmt_ip"));
  EXPECT_TRUE(has("mgr1", "invalid_credentials"));
  EXPECT_TRUE(has("worker1", "ip_not_allowed"));
}

// 계정이 잠기면 관리 세션(user.manage · system.config)에 SSE security_alert 가 간다 — sse_test 가 스트림으로 본다.
// 여기서는 계정 이름 규칙(34장 3.4.1 ④): 금지 이름(대소문자 무시) · 길이 · 문자.
TEST_F(ApiTest, ReservedAndMalformedUsernamesAreRejected) {
  for (const char* name : {"admin", "Root", "nvr", "ADMINISTRATOR", "Open-NVR", "guest"}) {
    auto r = call("POST", "/api/v1/users", admin_, {{"username", name}, {"password", kUserPw}});
    EXPECT_EQ(r.status, 400) << name;
    EXPECT_EQ(r.code(), "reserved_username") << name;
  }
  for (const std::string name : {std::string("ab"), std::string(33, 'a'), std::string("kim park"), std::string("김철수"),
                                 std::string("a/b")}) {
    auto r = call("POST", "/api/v1/users", admin_, {{"username", name}, {"password", kUserPw}});
    EXPECT_EQ(r.status, 400) << name;
    EXPECT_EQ(r.code(), "bad_request") << name;
  }
  auto ok = call("POST", "/api/v1/users", admin_, {{"username", "kim.op-1_x"}, {"password", kUserPw}});
  ASSERT_EQ(ok.status, 201) << ok.body.dump();
  const auto id = ok.body["id"].get<std::string>();
  // 이름 바꾸기에도 같은 규칙. 다른 필드만 바꾸면 이름은 보지 않는다.
  EXPECT_EQ(call("PUT", "/api/v1/users/" + id, admin_, {{"username", "System"}}).code(), "reserved_username");
  EXPECT_EQ(call("PUT", "/api/v1/users/" + id, admin_, {{"username", "x"}}).code(), "bad_request");
  EXPECT_EQ(call("PUT", "/api/v1/users/" + id, admin_, {{"username", "kim2"}}).status, 200);
  EXPECT_EQ(call("PUT", "/api/v1/users/" + id, admin_, {{"display_name", "김"}}).status, 200);
}

// 폐기 · 만료 · 모르는 토큰으로 온 REST 요청 → 401 + 감사 auth.token_reuse(같은 IP · 토큰 60초 묶음, 34장 2.4.1 ④)
TEST_F(ApiTest, ReusedTokenIsAuditedOncePerMinute) {
  auto reuse = [this] { return audit_->list(0, 0, "", "auth.token_reuse", 100); };
  const auto old = login("admin", kAdminPw);
  ASSERT_FALSE(old.empty());
  ASSERT_EQ(call("POST", "/api/v1/auth/logout", old).status, 200);
  EXPECT_EQ(call("GET", "/api/v1/me", old).status, 401);
  auto rows = reuse();
  ASSERT_EQ(rows.size(), 1u);
  const std::string hash8 = auth::AuthService::tokenHash(old).substr(0, 8);
  EXPECT_EQ(rows[0]["target"], hash8);
  EXPECT_NE(rows[0].dump().find("revoked"), std::string::npos) << rows[0].dump();
  EXPECT_NE(rows[0].dump().find("127.0.0.1"), std::string::npos);
  // 같은 IP · 토큰은 60초 안에 행을 더 만들지 않고, 창이 지나면 묶은 횟수로 남긴다.
  EXPECT_EQ(call("GET", "/api/v1/cameras", old).status, 401);
  EXPECT_EQ(call("GET", "/api/v1/cameras", old).status, 401);
  EXPECT_EQ(reuse().size(), 1u);
  clock_ += 61 * int64_t{1000000};
  auth_->sweep();
  rows = reuse();
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_NE(rows[0].dump().find("\\\"count\\\":2"), std::string::npos) << rows[0].dump();
  // 모르는 토큰 · 토큰 없음
  EXPECT_EQ(call("GET", "/api/v1/me", std::string(64, 'b')).status, 401);
  EXPECT_EQ(call("GET", "/api/v1/me").status, 401);  // 토큰 없음은 재사용이 아니다
  rows = reuse();
  ASSERT_EQ(rows.size(), 3u);
  EXPECT_NE(rows[0].dump().find("unknown"), std::string::npos) << rows[0].dump();
  // 만료(절대 시간)
  const auto t2 = login("admin", kAdminPw);
  ASSERT_FALSE(t2.empty());
  clock_ += int64_t{43201} * 1000000;
  EXPECT_EQ(call("GET", "/api/v1/me", t2).status, 401);
  EXPECT_EQ(auth_->tokenRejectReason(auth::AuthService::tokenHash(t2)), "expired");
  EXPECT_EQ(auth_->tokenRejectReason(auth::AuthService::tokenHash(old)), "revoked");
  EXPECT_NE(reuse()[0].dump().find("expired"), std::string::npos);
}

// 요청 본문의 비밀번호는 잠금 메모리로 옮기고 원본 버퍼를 지운다(34장 2.5.1 ③).
TEST(BodySecretsTest, PasswordMovesToSecretBytesAndBufferIsZeroed) {
  ASSERT_EQ(kc_init(), KC_OK);
  std::string raw = R"({"user":"kim","password":"Xy9#kq2Lm4","old_password":"0ld!Passw","force":true})";
  auto s = auth::takeSecrets(raw, {"password", "old_password", "new_password"});
  EXPECT_EQ(std::count(raw.begin(), raw.end(), '\0'), static_cast<std::ptrdiff_t>(raw.size()));
  EXPECT_EQ(s.view("password"), "Xy9#kq2Lm4");
  EXPECT_EQ(s.view("old_password"), "0ld!Passw");
  EXPECT_EQ(s.view("new_password"), "");
  EXPECT_FALSE(s.has("new_password"));
  EXPECT_FALSE(s.rest.contains("password"));
  EXPECT_EQ(s.rest["user"], "kim");
  EXPECT_EQ(s.rest["force"], true);
  // 깨진 JSON 도 버퍼는 지운다.
  std::string broken = R"({"password":"Xy9#kq2Lm4")";
  EXPECT_THROW(auth::takeSecrets(broken, {"password"}), nlohmann::json::parse_error);
  EXPECT_EQ(std::count(broken.begin(), broken.end(), '\0'), static_cast<std::ptrdiff_t>(broken.size()));
}

TEST_F(ApiTest, MissingTokenIs401AndMissingPermissionIs403) {
  auto r = call("GET", "/api/v1/cameras");
  EXPECT_EQ(r.status, 401);
  EXPECT_EQ(r.code(), "unauthorized");
  EXPECT_EQ(call("GET", "/api/v1/cameras", std::string(64, 'a')).status, 401);
  EXPECT_EQ(call("GET", "/api/v1/nope", admin_).code(), "not_found");

  auto monitor = userWithRoles("monitor1", {"role-monitor"});
  ASSERT_FALSE(monitor.empty());
  for (auto [method, path] : std::vector<std::pair<std::string, std::string>>{{"POST", "/api/v1/cameras"},
                                                                               {"GET", "/api/v1/users"},
                                                                               {"POST", "/api/v1/regions"},
                                                                               {"POST", "/api/v1/groups"},
                                                                               {"GET", "/api/v1/roles"},
                                                                               {"GET", "/api/v1/audit"}}) {
    auto x = call(method, path, monitor, json::object());
    EXPECT_EQ(x.status, 403) << method << " " << path;
    EXPECT_EQ(x.code(), "forbidden");
  }
  // 감사자는 감사 로그만
  auto auditor = userWithRoles("auditor1", {"role-auditor"});
  EXPECT_EQ(call("GET", "/api/v1/audit", auditor).status, 200);
  EXPECT_EQ(call("GET", "/api/v1/users", auditor).status, 403);
}

// PRD R12.2 · S17 — E-map 지도 메타데이터: GET /maps(로그인만, 부채꼴은 볼 수 있는 카메라만) · PUT /maps/{id}(camera.manage,
// 지도 id = 지역 id, 부채꼴 · 핫스팟을 통째로 바꾼다). 값 검사 400 · 없는 지역 404 · 감사 map.update.
// 지역을 지우면 그 지도 행도 지우고, 지워진 지역을 가리키는 핫스팟은 응답에서 뺀다.
TEST_F(ApiTest, MapsMetadataRoundTripWithPermissionAndValidation) {
  ASSERT_EQ(call("POST", "/api/v1/regions", admin_, {{"id", "A"}, {"name", "본관동"}}).status, 201);
  ASSERT_EQ(call("POST", "/api/v1/regions", admin_, {{"id", "B"}, {"parent_id", "A"}, {"name", "1층"}}).status, 201);
  ASSERT_EQ(call("POST", "/api/v1/regions", admin_, {{"id", "F"}, {"parent_id", "A"}, {"name", "2층"}}).status, 201);
  ASSERT_EQ(call("POST", "/api/v1/regions", admin_, {{"id", "D"}, {"name", "별관"}}).status, 201);
  const auto cam_b = createCamera("cam_b", "B");
  const auto cam_x = createCamera("cam_x", "D");
  json deny_x = {{"name", "cam_x 금지"},
                 {"camera_rules", {{{"scope", "camera"}, {"target", cam_x}, {"allow", 0}, {"deny", perm::ALL}}}}};
  auto role = call("POST", "/api/v1/roles", admin_, deny_x);
  ASSERT_EQ(role.status, 201) << role.body.dump();
  const auto watcher = userWithRoles("watcher", {"role-monitor", role.body["id"].get<std::string>()});
  ASSERT_FALSE(watcher.empty());

  auto empty = call("GET", "/api/v1/maps", watcher);
  ASSERT_EQ(empty.status, 200);
  EXPECT_TRUE(empty.body.is_array() && empty.body.empty()) << empty.body.dump();

  const json plan = {{"cameras",
                      {{{"camera", cam_b}, {"dir_deg", 90}, {"fov_deg", 60}, {"range", 0.2}},
                       {{"camera", cam_x}, {"dir_deg", 180}, {"fov_deg", 90}, {"range", 0.1}}}},
                     {"hotspots",
                      {{{"region_id", "B"}, {"x", 0.1}, {"y", 0.1}, {"w", 0.3}, {"h", 0.2}},
                       {{"region_id", "F"}, {"x", 0.5}, {"y", 0.5}, {"w", 0.4}, {"h", 0.4}}}}};
  EXPECT_EQ(call("PUT", "/api/v1/maps/A", watcher, plan).status, 403);  // camera.manage 없음
  EXPECT_EQ(call("PUT", "/api/v1/maps/ZZ", admin_, plan).status, 404);  // 없는 지역
  auto put = call("PUT", "/api/v1/maps/A", admin_, plan);
  ASSERT_EQ(put.status, 200) << put.body.dump();
  EXPECT_EQ(put.body["id"], "A");
  EXPECT_EQ(put.body["cameras"].size(), 2u);

  auto all = call("GET", "/api/v1/maps", admin_);
  ASSERT_EQ(all.status, 200);
  ASSERT_EQ(all.body.size(), 1u) << all.body.dump();
  EXPECT_EQ(all.body[0]["id"], "A");
  EXPECT_EQ(all.body[0]["cameras"].size(), 2u);
  EXPECT_EQ(all.body[0]["cameras"][0]["camera"], cam_b);
  EXPECT_EQ(all.body[0]["cameras"][0]["dir_deg"], 90);
  EXPECT_EQ(all.body[0]["hotspots"].size(), 2u);
  EXPECT_TRUE(all.body[0]["updated_us"].is_number());
  EXPECT_FALSE(all.body[0].contains("image"));  // 평면도 이미지는 다음 장

  // 권한 없는 카메라(cam_x)의 부채꼴은 보이지 않는다 — 있는지도 드러내지 않는다
  auto mine = call("GET", "/api/v1/maps", watcher);
  ASSERT_EQ(mine.status, 200);
  ASSERT_EQ(mine.body.size(), 1u);
  ASSERT_EQ(mine.body[0]["cameras"].size(), 1u) << mine.body.dump();
  EXPECT_EQ(mine.body[0]["cameras"][0]["camera"], cam_b);
  EXPECT_EQ(mine.body.dump().find(cam_x), std::string::npos);

  // 값 검사 — 저장하지 않고 400
  auto bad = [&](json patch) {
    json b = plan;
    b.update(patch);
    return call("PUT", "/api/v1/maps/A", admin_, b).status;
  };
  EXPECT_EQ(bad({{"cameras", {{{"camera", "no-such-camera"}}}}}), 400);
  EXPECT_EQ(bad({{"cameras", {{{"camera", cam_b}, {"fov_deg", 0}}}}}), 400);
  EXPECT_EQ(bad({{"cameras", {{{"camera", cam_b}, {"range", 2}}}}}), 400);
  EXPECT_EQ(bad({{"cameras", {{{"camera", cam_b}}, {{"camera", cam_b}}}}}), 400);  // 같은 카메라 두 번
  EXPECT_EQ(bad({{"cameras", "x"}}), 400);
  EXPECT_EQ(bad({{"hotspots", {{{"region_id", "D"}, {"x", 0}, {"y", 0}, {"w", 0.1}, {"h", 0.1}}}}}), 400);  // 하위 아님
  EXPECT_EQ(bad({{"hotspots", {{{"region_id", "A"}, {"x", 0}, {"y", 0}, {"w", 0.1}, {"h", 0.1}}}}}), 400);  // 자기 자신
  EXPECT_EQ(bad({{"hotspots", {{{"region_id", "B"}, {"x", 0.9}, {"y", 0}, {"w", 0.3}, {"h", 0.1}}}}}), 400);  // 판 밖
  EXPECT_EQ(bad({{"hotspots", {{{"region_id", "B"}, {"x", 0}, {"y", 0}, {"w", 0}, {"h", 0.1}}}}}), 400);    // 넓이 0
  EXPECT_EQ(call("GET", "/api/v1/maps", admin_).body[0]["cameras"].size(), 2u);  // 그대로

  // 지운 지역을 가리키는 핫스팟은 빼고, 지운 지역의 지도 행도 지운다
  ASSERT_EQ(call("PUT", "/api/v1/maps/F", admin_, json::object()).status, 200);
  ASSERT_EQ(call("DELETE", "/api/v1/regions/F", admin_).status, 200);
  auto after = call("GET", "/api/v1/maps", admin_);
  ASSERT_EQ(after.body.size(), 1u) << after.body.dump();
  ASSERT_EQ(after.body[0]["hotspots"].size(), 1u) << after.body.dump();
  EXPECT_EQ(after.body[0]["hotspots"][0]["region_id"], "B");

  auth::AuditQuery q;
  q.action = "map.update";
  auto rows = audit_->list(q);
  ASSERT_EQ(rows.size(), 2u);  // A · F 저장(실패는 기록하지 않는다)
  EXPECT_EQ(rows.back()["target"], "A");
}

// 리뷰2 4536 M1 — PUT /maps 는 「요청자가 볼 수 있는 카메라 몫」 만 바꾼다. 보기 범위가 다른 두 관리자(camera.manage +
// 지역 B · 지역 D 만)가 차례로 고쳐도 서로의 부채꼴이 남고, 응답 · GET 에 남의 것이 없다. 못 보는 카메라를 주면 없는
// 카메라와 같은 400 이다(있는지 드러내지 않는다).
TEST_F(ApiTest, MapsPutKeepsConesOfCamerasTheCallerCannotSee) {
  ASSERT_EQ(call("POST", "/api/v1/regions", admin_, {{"id", "A"}, {"name", "본관동"}}).status, 201);
  ASSERT_EQ(call("POST", "/api/v1/regions", admin_, {{"id", "B"}, {"parent_id", "A"}, {"name", "1층"}}).status, 201);
  ASSERT_EQ(call("POST", "/api/v1/regions", admin_, {{"id", "D"}, {"parent_id", "A"}, {"name", "2층"}}).status, 201);
  const auto cam_b = createCamera("cam_b", "B");
  const auto cam_d = createCamera("cam_d", "D");
  auto manager = [&](const std::string& name, const std::string& region) {
    json prof = {{"name", name + " 관리"},
                 {"global", {"camera.manage"}},
                 {"camera_rules", {{{"scope", "region"}, {"target", region}, {"allow", perm::ALL}, {"deny", 0}}}}};
    auto role = call("POST", "/api/v1/roles", admin_, prof);
    EXPECT_EQ(role.status, 201) << role.body.dump();
    return userWithRoles(name, {role.body["id"].get<std::string>()});
  };
  const auto mgr_b = manager("mgr_b", "B"), mgr_d = manager("mgr_d", "D");
  ASSERT_FALSE(mgr_b.empty());
  ASSERT_FALSE(mgr_d.empty());
  auto cone = [](const std::string& cam, int dir) {
    return json{{"camera", cam}, {"dir_deg", dir}, {"fov_deg", 60}, {"range", 0.2}};
  };

  ASSERT_EQ(call("PUT", "/api/v1/maps/A", mgr_b, {{"cameras", {cone(cam_b, 10)}}}).status, 200);
  auto put_d = call("PUT", "/api/v1/maps/A", mgr_d, {{"cameras", {cone(cam_d, 20)}}});
  ASSERT_EQ(put_d.status, 200) << put_d.body.dump();
  ASSERT_EQ(put_d.body["cameras"].size(), 1u) << put_d.body.dump();  // 응답도 요청자 몫만
  EXPECT_EQ(put_d.body["cameras"][0]["camera"], cam_d);

  // 관리자(전체)에게는 둘 다 남아 있다 — mgr_d 의 PUT 이 cam_b 부채꼴을 지우지 않았다
  auto all = call("GET", "/api/v1/maps", admin_);
  ASSERT_EQ(all.body.size(), 1u);
  ASSERT_EQ(all.body[0]["cameras"].size(), 2u) << all.body.dump();

  // cameras 없이(핫스팟만) 고쳐도 응답에 남의 카메라가 없다
  auto spots = call("PUT", "/api/v1/maps/A", mgr_d, {{"hotspots", json::array()}});
  ASSERT_EQ(spots.status, 200);
  EXPECT_EQ(spots.body.dump().find(cam_b), std::string::npos) << spots.body.dump();
  EXPECT_EQ(call("GET", "/api/v1/maps", mgr_d).body.dump().find(cam_b), std::string::npos);

  // 못 보는 카메라를 주면 없는 카메라와 같은 400(저장하지 않음)
  auto foreign = call("PUT", "/api/v1/maps/A", mgr_d, {{"cameras", {cone(cam_b, 99)}}});
  auto missing = call("PUT", "/api/v1/maps/A", mgr_d, {{"cameras", {cone("no-such-camera", 99)}}});
  EXPECT_EQ(foreign.status, 400);
  EXPECT_EQ(foreign.status, missing.status);
  EXPECT_EQ(foreign.body["error"]["message"], missing.body["error"]["message"]);

  // mgr_b 가 빈 배열로 자기 몫을 지워도 cam_d 는 남는다
  ASSERT_EQ(call("PUT", "/api/v1/maps/A", mgr_b, {{"cameras", json::array()}}).status, 200);
  auto left = call("GET", "/api/v1/maps", admin_).body[0]["cameras"];
  ASSERT_EQ(left.size(), 1u) << left.dump();
  EXPECT_EQ(left[0]["camera"], cam_d);
  EXPECT_EQ(left[0]["dir_deg"], 20);
}

// PRD R12.2 · R15 · S19 첫 장 — 이벤트 규칙 저장(CRUD). 모양은 클라이언트 ruleToJson 과 같다. 권한 event.rule.manage,
// 값 검사 400(저장하지 않음) · 없는 규칙 404 · 감사 event_rule.create · update · delete. 실행(평가 · 동작)은 둘째 장.
TEST_F(ApiTest, EventRulesCrudWithValidationAndAudit) {
  ASSERT_EQ(call("POST", "/api/v1/regions", admin_, {{"id", "A"}, {"name", "본관동"}}).status, 201);
  const auto cam = createCamera("gate", "A");
  const auto monitor = userWithRoles("watcher", {"role-monitor"});
  ASSERT_FALSE(monitor.empty());

  const json rule = {
      {"name", "야간 정문 침입"},
      {"enabled", true},
      {"priority", 3},
      {"triggers",
       {{{"type", "camera.motion"}, {"source", "camera"}, {"topic", "tns1:VideoSource/MotionAlarm"}},
        {{"type", "camera.io"}, {"source", "camera"}, {"topic", "tns1:Device/Trigger/DigitalInput"}, {"input", "1"}},
        {{"type", "camera.offline"}, {"source", "server"}}}},
      {"conditions",
       {{"cameras", {{"all", false}, {"regions", {"A"}}, {"groups", json::array()}, {"cameras", {cam}}, {"include_children", true}}},
        {"schedule", {{"days", {1, 2, 3, 4, 5}}, {"from", "22:00"}, {"to", "06:00"}}},
        {"object", "person"},
        {"min_duration_s", 3},
        {"suppress_s", 60},
        {"armed", "야간 경계"}}},
      {"actions", {{{"type", "audit"}}}},
      {"sop", {"현장 확인", "경비실 연락"}}};

  EXPECT_EQ(call("GET", "/api/v1/event-rules", monitor).status, 403);
  EXPECT_EQ(call("POST", "/api/v1/event-rules", monitor, rule).status, 403);
  auto empty = call("GET", "/api/v1/event-rules", admin_);
  ASSERT_EQ(empty.status, 200);
  EXPECT_TRUE(empty.body.is_array() && empty.body.empty()) << empty.body.dump();

  auto created = call("POST", "/api/v1/event-rules", admin_, rule);
  ASSERT_EQ(created.status, 201) << created.body.dump();
  const std::string id = created.body.value("id", "");
  ASSERT_FALSE(id.empty());
  EXPECT_TRUE(created.body["updated_us"].is_number());

  auto list = call("GET", "/api/v1/event-rules", admin_);
  ASSERT_EQ(list.body.size(), 1u);
  const json& got = list.body[0];
  EXPECT_EQ(got["id"], id);
  EXPECT_EQ(got["name"], "야간 정문 침입");
  EXPECT_EQ(got["priority"], 3);
  EXPECT_EQ(got["triggers"], rule["triggers"]);      // 받은 모양 그대로 돌려준다
  EXPECT_EQ(got["conditions"], rule["conditions"]);
  EXPECT_EQ(got["actions"], rule["actions"]);
  EXPECT_EQ(got["sop"], rule["sop"]);
  EXPECT_EQ(call("GET", "/api/v1/event-rules/" + id, admin_).body["name"], "야간 정문 침입");
  EXPECT_EQ(call("GET", "/api/v1/event-rules/nope", admin_).status, 404);

  json off = rule;
  off["enabled"] = false;
  off["name"] = "야간 정문 침입(끔)";
  auto upd = call("PUT", "/api/v1/event-rules/" + id, admin_, off);
  ASSERT_EQ(upd.status, 200) << upd.body.dump();
  EXPECT_EQ(call("GET", "/api/v1/event-rules/" + id, admin_).body["enabled"], false);
  EXPECT_EQ(call("PUT", "/api/v1/event-rules/nope", admin_, off).status, 404);

  // 값 검사 — 저장하지 않고 400
  auto bad = [&](const json& patch) {
    json b = rule;
    b.merge_patch(patch);
    return call("POST", "/api/v1/event-rules", admin_, b).status;
  };
  EXPECT_EQ(bad({{"name", ""}}), 400);
  EXPECT_EQ(bad({{"priority", 4}}), 400);
  EXPECT_EQ(bad({{"triggers", json::array()}}), 400);
  EXPECT_EQ(bad({{"triggers", {{{"type", "no.such"}, {"source", "server"}}}}}), 400);
  EXPECT_EQ(bad({{"triggers", {{{"type", "camera.io"}, {"source", "camera"}, {"input", std::string(40, '1')}}}}}), 400);
  // E1 지원 목록 밖(총괄 결정) — 실행 못 하는 트리거 · 동작은 저장하지 않는다. 값이 맞아도 400
  for (const char* t : {"camera.intrusion", "camera.line", "camera.tamper", "storage.volume_failed", "auth.login_failed",
                        "webhook.received", "user.button"})
    EXPECT_EQ(bad({{"triggers", {{{"type", t}}}}}), 400) << t;
  EXPECT_EQ(bad({{"actions", {{{"type", "alarm"}}}}}), 400);
  EXPECT_EQ(bad({{"actions", {{{"type", "record"}, {"pre_s", 5}, {"post_s", 30}, {"clip", true}}}}}), 400);
  // webhook 은 E2 에서 지원 목록에 들었다 — 토큰에 제어 문자(Authorization 머리 끼워 넣기)는 400
  EXPECT_EQ(bad({{"actions", {{{"type", "webhook"}, {"url", "https://vms.example/hook"}, {"token", "a\r\nX-Evil: 1"}}}}}), 400);
  EXPECT_EQ(bad({{"actions", {{{"type", "webhook"}, {"url", "https://vms.example/hook"}, {"token", std::string(513, 't')}}}}}),
            400);
  EXPECT_EQ(bad({{"conditions", {{"cameras", {{"all", false}, {"regions", {"ZZ"}}}}}}}), 400);   // 없는 지역
  EXPECT_EQ(bad({{"conditions", {{"cameras", {{"all", false}, {"regions", json::array()}, {"cameras", json::array()}}}}}}),
            400);  // 범위가 비었다
  EXPECT_EQ(bad({{"conditions", {{"schedule", {{"days", {8}}, {"from", "22:00"}, {"to", "06:00"}}}}}}), 400);
  EXPECT_EQ(bad({{"conditions", {{"schedule", {{"days", {1}}, {"from", "25:00"}, {"to", "06:00"}}}}}}), 400);
  EXPECT_EQ(bad({{"conditions", {{"object", "cat"}}}}), 400);
  EXPECT_EQ(bad({{"actions", json::array()}}), 400);
  EXPECT_EQ(bad({{"actions", {{{"type", "launch"}}}}}), 400);
  EXPECT_EQ(bad({{"actions", {{{"type", "preset"}, {"camera", "nope"}, {"preset", "1"}}}}}), 400);
  EXPECT_EQ(bad({{"actions", {{{"type", "webhook"}, {"url", "ftp://x"}}}}}), 400);
  EXPECT_EQ(bad({{"actions", {{{"type", "webhook"}, {"url", "http://vms.example/hook"}}}}}), 400);  // https 만(총괄 결정 ②)
  EXPECT_EQ(bad({{"actions", {{{"type", "notify"}, {"channel", "fax"}}}}}), 400);
  EXPECT_EQ(call("GET", "/api/v1/event-rules", admin_).body.size(), 1u);  // 하나도 저장되지 않았다

  ASSERT_EQ(call("DELETE", "/api/v1/event-rules/" + id, admin_).status, 200);
  EXPECT_EQ(call("DELETE", "/api/v1/event-rules/" + id, admin_).status, 404);
  EXPECT_TRUE(call("GET", "/api/v1/event-rules", admin_).body.empty());

  std::multiset<std::string> actions;
  for (const char* a : {"event_rule.create", "event_rule.update", "event_rule.delete"}) {
    auth::AuditQuery q;
    q.action = a;
    for (const auto& r : audit_->list(q)) {
      EXPECT_EQ(r["target"], id);
      actions.insert(a);
    }
  }
  EXPECT_EQ(actions, (std::multiset<std::string>{"event_rule.create", "event_rule.update", "event_rule.delete"}));
}

// 리뷰 b08f F2 — 저장은 검사한 키만(type 별 허용 키로 새 객체를 만든다). 모르는 키는 사라지고, 본문 64 KiB 초과는 400,
// 규칙 1,000개 상한을 넘는 POST 는 409 다. SOP 항목은 글자 또는 {label} 만.
TEST_F(ApiTest, EventRulesStoreOnlyCheckedKeysWithSizeAndCountLimits) {
  const json rule = {{"name", "규칙"},
                     {"x_top", "버림"},
                     {"triggers", {{{"type", "camera.offline"}, {"source", "server"}, {"x_trig", 1}},
                                   {{"type", "camera.io"}, {"source", "camera"}, {"input", "2"}}}},
                     {"conditions", {{"cameras", {{"all", true}, {"x_scope", 2}}}, {"x_cond", 3}}},
                     {"actions", {{{"type", "audit"}, {"x_act", std::string(1000, 'a')}, {"x_rec", 4}}}},
                     {"sop", {"현장 확인", {{"label", "경비실 연락"}, {"done", true}, {"x_sop", 5}}}}};
  auto created = call("POST", "/api/v1/event-rules", admin_, rule);
  ASSERT_EQ(created.status, 201) << created.body.dump();
  const auto got = call("GET", "/api/v1/event-rules/" + created.body["id"].get<std::string>(), admin_).body;
  const std::string dump = got.dump();
  for (const char* k : {"x_top", "x_trig", "x_scope", "x_cond", "x_act", "x_rec", "x_sop", "done"})
    EXPECT_EQ(dump.find(k), std::string::npos) << k << " " << dump;
  EXPECT_EQ(got["triggers"][1]["input"], "2");  // 아는 키는 남는다
  EXPECT_EQ(got["sop"], json({"현장 확인", {{"label", "경비실 연락"}}}));
  EXPECT_EQ(created.body, got);                // 응답도 저장한 모양

  json big = rule;
  big["x_pad"] = std::string(70 * 1024, 'p');  // 본문 64 KiB 초과
  EXPECT_EQ(call("POST", "/api/v1/event-rules", admin_, big).status, 400);
  json bad_sop = rule;
  bad_sop["sop"] = {{{"done", true}}};  // label 없는 항목
  EXPECT_EQ(call("POST", "/api/v1/event-rules", admin_, bad_sop).status, 400);

  // 규칙 수 상한 1,000 — 999개를 더 넣어 1,000개를 채운 뒤 POST 는 409(저장하지 않음)
  db_->transaction([&](db::Database& db) {
    for (int i = 0; i < 999; ++i)
      db.upsert("event_rules", {{"id", "fill-" + std::to_string(i)}, {"name", "채움"}, {"triggers_json", "[]"},
                                {"actions_json", "[]"}, {"updated_us", 1}});
  });
  auto over = call("POST", "/api/v1/event-rules", admin_, rule);
  EXPECT_EQ(over.status, 409) << over.body.dump();
  EXPECT_EQ(db_->query("SELECT COUNT(*) AS n FROM event_rules")[0]["n"], 1000);
}

// S19 엔진 E1 — 저장된 이벤트마다 켜진 규칙을 평가한다(Active 노드만). 트리거 이름 대응(camera.motion ↔ motion ·
// camera.io ↔ input), 범위(지역 하위 포함 · 그룹 · 카메라), 스케줄(자정 넘김), 억제(같은 규칙 · 카메라 suppress_s 안).
// 발동은 감사 event_rule.fire(detail 에 동작별 결과). E1 이 실행하는 동작은 audit 하나.
TEST_F(ApiTest, RuleEngineEvaluatesAndRecordsFiring) {
  ASSERT_EQ(call("POST", "/api/v1/regions", admin_, {{"id", "A"}, {"name", "본관동"}}).status, 201);
  ASSERT_EQ(call("POST", "/api/v1/regions", admin_, {{"id", "B"}, {"parent_id", "A"}, {"name", "1층"}}).status, 201);
  ASSERT_EQ(call("POST", "/api/v1/regions", admin_, {{"id", "D"}, {"name", "별관"}}).status, 201);
  const auto cam_b = createCamera("cam_b", "B"), cam_d = createCamera("cam_d", "D");
  auto post = [&](json r) {
    auto res = call("POST", "/api/v1/event-rules", admin_, r);
    EXPECT_EQ(res.status, 201) << res.body.dump();
    return res.body.value("id", "");
  };
  const json base = {{"name", "본관 모션"},
                     {"triggers", {{{"type", "camera.motion"}, {"source", "camera"}}}},
                     {"conditions", {{"cameras", {{"all", false}, {"regions", {"A"}}, {"include_children", true}}},
                                     {"suppress_s", 60}}},
                     {"actions", {{{"type", "audit"}}}}};
  const auto motion = post(base);
  json night = base;
  night["name"] = "월요일 밤 IO";
  night["triggers"] = {{{"type", "camera.io"}, {"source", "camera"}}};
  night["conditions"] = {{"schedule", {{"days", {1}}, {"from", "22:00"}, {"to", "06:00"}}}};
  const auto io_rule = post(night);
  json off = base;
  off["name"] = "꺼진 규칙";
  off["enabled"] = false;
  post(off);

  bool active = true;
  int weekday = 2, minute = 3 * 60;  // 화요일 03:00 — 월요일 22:00~06:00 창 안
  api::RuleEngine engine(*db_, audit_.get(), [&] { return active; },
                         [&](int64_t) { return api::LocalTime{weekday, minute}; });
  // 평가는 엔진 작업 스레드에서 한다(리뷰 7a92 F1) — 넣고 끝날 때까지 기다린다
  auto feed = [&](const dto::Event& e) {
    engine.push(e);
    engine.waitIdle();
  };
  auto fires = [&](const std::string& rule) {
    auth::AuditQuery q;
    q.action = "event_rule.fire";
    size_t n = 0;
    for (const auto& r : audit_->list(q))
      if (r["target"] == rule) ++n;
    return n;
  };
  auto ev = [](std::string type, std::string cam, int64_t at) {
    dto::Event e;
    e.id = nvr::Uuid::generate().str();
    e.type = std::move(type);
    e.camera_id = std::move(cam);
    e.start_us = at;
    return e;
  };
  const int64_t t0 = nvr::nowUs();
  feed(ev("motion", cam_b, t0));  // 서버 이름 motion = 규칙 camera.motion · B 는 A 의 하위
  EXPECT_EQ(fires(motion), 1u);
  feed(ev("motion", cam_b, t0 + 10'000'000));  // 60초 억제 안
  EXPECT_EQ(fires(motion), 1u);
  feed(ev("motion", cam_b, t0 + 61'000'000));  // 억제 지남
  EXPECT_EQ(fires(motion), 2u);
  feed(ev("motion", cam_d, t0));  // 범위 밖
  EXPECT_EQ(fires(motion), 2u);
  feed(ev("input", cam_d, t0));  // camera.io ↔ input · 월요일 밤 창 안 · 범위 조건 없음
  EXPECT_EQ(fires(io_rule), 1u);
  weekday = 2, minute = 7 * 60;  // 화요일 07:00 — 창 밖
  feed(ev("input", cam_d, t0 + 1));
  EXPECT_EQ(fires(io_rule), 1u);
  active = false;  // Standby 는 평가하지 않는다
  feed(ev("motion", cam_b, t0 + 200'000'000));
  EXPECT_EQ(fires(motion), 2u);

  auth::AuditQuery q;
  q.action = "event_rule.fire";
  const auto rows = audit_->list(q);
  ASSERT_FALSE(rows.empty());
  const json d = legacyDetail(rows[0]);
  EXPECT_EQ(d["actions"], json::parse(R"([{"type":"audit","ok":true}])")) << d.dump();
  EXPECT_TRUE(d.contains("event_id"));
  EXPECT_EQ(rows.size(), 3u);  // 꺼진 규칙은 발동하지 않았다

  // POST /event-rules/test — 판정 단계와 동작 결과. real 이면 동작을 실제로 하고 감사 event_rule.test
  json probe = {{"rule", base}, {"event", {{"type", "camera.motion"}, {"camera_id", cam_b}, {"start_us", t0}}}, {"real", true}};
  auto t = call("POST", "/api/v1/event-rules/test", admin_, probe);
  ASSERT_EQ(t.status, 200) << t.body.dump();
  EXPECT_EQ(t.body["matched"], true);
  EXPECT_TRUE(t.body["steps"].is_array() && !t.body["steps"].empty());
  EXPECT_EQ(t.body["actions"], json::parse(R"([{"type":"audit","ok":true}])"));
  probe["event"]["camera_id"] = cam_d;
  auto miss = call("POST", "/api/v1/event-rules/test", admin_, probe);
  ASSERT_EQ(miss.status, 200);
  EXPECT_EQ(miss.body["matched"], false);
  EXPECT_EQ(miss.body["actions"][0]["ok"], false);
  EXPECT_EQ(miss.body["actions"][0]["reason"], "not_matched");
  auth::AuditQuery tq;
  tq.action = "event_rule.test";
  EXPECT_EQ(audit_->list(tq).size(), 1u);  // 맞은 시험만 실제로 했다
  EXPECT_EQ(call("POST", "/api/v1/event-rules/test", userWithRoles("watcher2", {"role-monitor"}), probe).status, 403);
  probe["rule"]["actions"] = {{{"type", "alarm"}}};
  EXPECT_EQ(call("POST", "/api/v1/event-rules/test", admin_, probe).status, 400);  // 저장과 같은 검사
}

// 리뷰 7a92 F1 — push 는 큐에 넣기만 하고 곧바로 돌아온다(녹화 · 수집 · PullPoint 스레드를 막지 않는다). 큐가 차면
// 가장 오래된 것을 버리고 그 수를 센다. 시각 단언 없이: 작업 스레드가 막힌 동안 다른 스레드의 push 가 끝나는지 본다.
TEST_F(ApiTest, RuleEngineQueuesWithoutBlockingAndDropsOldestWhenFull) {
  ASSERT_EQ(call("POST", "/api/v1/event-rules", admin_,
                 {{"name", "끊김"},
                  {"triggers", {{{"type", "camera.offline"}, {"source", "server"}}}},
                  {"actions", {{{"type", "audit"}}}}})
                .status,
            201);
  std::mutex gate;
  std::unique_lock hold(gate);  // 작업 스레드의 첫 평가(active 판정)를 막아 둔다
  std::atomic<int> calls{0};
  api::RuleEngine engine(
      *db_, audit_.get(),
      [&] {
        if (calls++ == 0) std::lock_guard g(gate);
        return true;
      },
      api::systemLocalTime, /*cap=*/2);
  auto ev = [](int i) {
    dto::Event e;
    e.id = "ev-" + std::to_string(i);
    e.type = "camera.offline";
    e.camera_id = "cam-" + std::to_string(i);  // 카메라가 달라 억제 없음
    e.start_us = nvr::nowUs();
    return e;
  };
  engine.push(ev(0));
  ASSERT_TRUE(nvr::test::waitUntil([&] { return calls.load() == 1; }));  // 0 번을 꺼내 막힘
  // 막힌 동안 다른 스레드의 push 4건이 끝난다(막혔다면 gate 를 풀 때까지 끝나지 않는다)
  std::atomic<bool> pushed{false};
  std::thread producer([&] {
    for (int i = 1; i <= 4; ++i) engine.push(ev(i));  // 1 · 2 가 차고 3 · 4 가 들어오며 1 · 2 를 밀어낸다
    pushed = true;
  });
  const bool done = nvr::test::waitUntil([&] { return pushed.load(); }, std::chrono::seconds(10));
  hold.unlock();
  producer.join();
  ASSERT_TRUE(done);
  EXPECT_EQ(engine.dropped(), 2u);
  engine.waitIdle();
  auth::AuditQuery q;
  q.action = "event_rule.fire";
  std::multiset<std::string> fired;
  for (const auto& r : audit_->list(q)) fired.insert(legacyDetail(r)["event_id"].get<std::string>());
  EXPECT_EQ(fired, (std::multiset<std::string>{"ev-0", "ev-3", "ev-4"}));

  // 리뷰 7a92 MINOR 1 — stop 뒤(서버 종료 중 cluster 소멸 전)에 이벤트가 와도 active(cluster) 판정을 부르지 않는다
  const int before = calls.load();
  engine.stop();
  engine.push(ev(9));
  engine.waitIdle();  // 멈춘 엔진은 곧바로 돌아온다
  EXPECT_EQ(calls.load(), before);
  EXPECT_EQ(audit_->list(q).size(), 3u);
  engine.stop();  // 두 번 불러도 된다(소멸자도 부른다)
}

TEST_F(ApiTest, MonitorSeesOnlyPermittedCamerasWithEffectivePerms) {
  // 지역 A > B, D. 카메라 cam_b(B) · cam_d(D) · cam_x(D)
  ASSERT_EQ(call("POST", "/api/v1/regions", admin_, {{"id", "A"}, {"name", "본관동"}}).status, 201);
  ASSERT_EQ(call("POST", "/api/v1/regions", admin_, {{"id", "B"}, {"parent_id", "A"}, {"name", "정문"}}).status, 201);
  ASSERT_EQ(call("POST", "/api/v1/regions", admin_, {{"id", "D"}, {"name", "별관"}}).status, 201);
  auto cam_b = createCamera("cam_b", "B");
  auto cam_d = createCamera("cam_d", "D");
  auto cam_x = createCamera("cam_x", "D");
  ASSERT_EQ(call("POST", "/api/v1/groups", admin_, {{"id", "g1"}, {"name", "그룹1"}, {"members", {cam_b, cam_x}}})
                .status,
            201);

  // 관제요원(LIVE|PTZ|EVENT 전체) + 정문 관제 프로파일(본관동 재생 허용, cam_x 전부 금지)
  json gate = {{"name", "정문 관제"},
               {"camera_rules",
                {{{"scope", "region"}, {"target", "A"}, {"allow", perm::PLAYBACK}, {"deny", 0}},
                 {{"scope", "camera"}, {"target", cam_x}, {"allow", 0}, {"deny", perm::ALL}}}}};
  auto role = call("POST", "/api/v1/roles", admin_, gate);
  ASSERT_EQ(role.status, 201) << role.body.dump();
  auto token = userWithRoles("watcher", {"role-monitor", role.body["id"].get<std::string>()});
  ASSERT_FALSE(token.empty());

  auto list = call("GET", "/api/v1/cameras", token);
  ASSERT_EQ(list.status, 200);
  std::map<std::string, json> by_id;
  for (const auto& c : list.body) by_id[c["id"].get<std::string>()] = c;
  ASSERT_EQ(by_id.size(), 2u);
  EXPECT_FALSE(by_id.count(cam_x));
  EXPECT_EQ(by_id[cam_b]["effective_perms"], perm::LIVE | perm::PTZ | perm::EVENT | perm::PLAYBACK);
  EXPECT_EQ(by_id[cam_d]["effective_perms"], perm::LIVE | perm::PTZ | perm::EVENT);
  EXPECT_EQ(by_id[cam_b]["groups"], json({"g1"}));
  EXPECT_EQ(by_id[cam_d]["groups"], json::array());

  EXPECT_EQ(call("GET", "/api/v1/cameras/" + cam_x, token).status, 404);
  auto one = call("GET", "/api/v1/cameras/" + cam_b, token);
  ASSERT_EQ(one.status, 200);
  EXPECT_EQ(one.body["effective_perms"], perm::LIVE | perm::PTZ | perm::EVENT | perm::PLAYBACK);
  // 그룹 구성원도 권한으로 거른다.
  EXPECT_EQ(call("GET", "/api/v1/groups/g1", token).body["members"], json({cam_b}));
  // 관리자는 전부
  EXPECT_EQ(call("GET", "/api/v1/cameras", admin_).body.size(), 3u);
}

// GET /cameras 의 recording_state — 녹화를 끈 카메라는 not_recording, 판정할 수집 상태가 없으면(이 시험 구성엔 수집 관리자가 없다)
// 싣지 않아 클라이언트가 SSE 를 기다린다. 받는 중(recording)은 실 카메라 시험(scripts/real-camera-smoke.ps1 -Client)이 본다.
// PRD R15 · S22 P1 — PTZ 제한(ptz_limits) · 프라이버시 마스크(privacy_masks) 저장 · 검사. 모양은 클라이언트 설정 화면
// (camera_settings_logic ptzToJson · privacyToJson)과 같다. 모르는 키는 버리고(정규형), 틀린 값은 400(저장하지 않음),
// null 은 지움, 본문에 없으면 그대로. resolution_review 는 서버가 채우는 값 — 본문의 객체는 무시하고 null 만 지운다.
TEST_F(ApiTest, CameraPtzLimitsAndPrivacyMasksAreValidatedAndStored) {
  const auto id = createCamera("PTZ 정문");
  const std::string path = "/api/v1/cameras/" + id;
  auto stored = [&](const char* key) { return call("GET", path, admin_).body[key]; };
  EXPECT_TRUE(stored("ptz_limits").is_null());  // 기본은 제한 없음
  EXPECT_TRUE(stored("privacy_masks").is_null());

  const json limits = {{"pan", {-90, 90}}, {"tilt", {-10, 45}}, {"home_return_s", 120}, {"presets", json::array({"1", "3"})},
                       {"home_preset", "1"}};
  json with_junk = limits;
  with_junk["junk"] = 1;
  auto put = call("PUT", path, admin_, {{"ptz_limits", with_junk}});
  ASSERT_EQ(put.status, 200) << put.body.dump();
  EXPECT_EQ(put.body["ptz_limits"], limits);  // 모르는 키는 버린다
  EXPECT_EQ(stored("ptz_limits"), limits);
  // 허용 프리셋 null = 모든 프리셋 허용 · home_preset 은 없어도 된다(카메라 홈 위치)
  const json open = {{"pan", {-180, 180}}, {"tilt", {-90, 90}}, {"home_return_s", 0}, {"presets", nullptr}};
  ASSERT_EQ(call("PUT", path, admin_, {{"ptz_limits", open}}).status, 200);
  EXPECT_EQ(stored("ptz_limits"), open);
  ASSERT_EQ(call("PUT", path, admin_, {{"ptz_limits", limits}}).status, 200);

  for (const json& bad : {json("x"), json{{"pan", {10, -10}}}, json{{"pan", {-200, 0}}}, json{{"tilt", {0, 100}}},
                          json{{"pan", "x"}}, json{{"pan", json::array({1})}}, json{{"pan", {0.5, 1}}}, json{{"home_return_s", -1}},
                          json{{"home_return_s", 5}}, json{{"home_return_s", 3601}}, json{{"presets", "1"}},
                          json{{"presets", json::array({1})}}, json{{"presets", json::array({std::string(65, 'p')})}}, json{{"presets", json::array({""})}},
                          json{{"home_preset", 1}}, json{{"home_preset", std::string(65, 'h')}}}) {
    auto x = call("PUT", path, admin_, {{"ptz_limits", bad}});
    EXPECT_EQ(x.status, 400) << bad.dump();
    EXPECT_EQ(x.code(), "bad_request") << bad.dump();
  }
  EXPECT_EQ(stored("ptz_limits"), limits);  // 거절한 것은 저장하지 않았다
  ASSERT_EQ(call("PUT", path, admin_, {{"name", "PTZ 정문2"}}).status, 200);
  EXPECT_EQ(stored("ptz_limits"), limits);  // 본문에 없으면 그대로

  // 마스크 — 사각형은 네 점, 다각형은 3~32점, 좌표는 영상 기준 0~1
  const json rect = {{"id", "m1"}, {"name", "마스크 1"}, {"kind", "rect"},
                     {"points", {{0.1, 0.1}, {0.4, 0.1}, {0.4, 0.3}, {0.1, 0.3}}}};
  const json poly = {{"id", "m2"}, {"name", "마스크 2"}, {"kind", "polygon"}, {"points", {{0.5, 0.5}, {0.9, 0.5}, {0.7, 1.0}}}};
  const json masks = {{"masks", json::array({rect, poly})},
                      {"scopes", {{"live", true}, {"playback", true}, {"export", false}}},
                      {"burn_in", false},
                      {"live_unmask", true},
                      {"resolution_review", nullptr},
                      {"preset", "2"}};
  json masks_in = masks;
  masks_in["junk"] = true;
  masks_in["masks"][0]["junk"] = 1;
  masks_in["resolution_review"] = {{"from", "1x1"}, {"to", "2x2"}};  // 서버가 채우는 값 — 본문 것은 무시
  auto pm = call("PUT", path, admin_, {{"privacy_masks", masks_in}});
  ASSERT_EQ(pm.status, 200) << pm.body.dump();
  EXPECT_EQ(pm.body["privacy_masks"], masks);
  EXPECT_EQ(stored("privacy_masks"), masks);

  // 서버가 해상도 변경을 적어 두면 PUT 이 객체를 보내도 서버 값이 남고, null 을 보내야([위치 확인 완료]) 지운다
  json reviewed = masks;
  reviewed["resolution_review"] = {{"from", "2560x1440"}, {"to", "1920x1080"}};
  db::CameraRepo(*db_).updateFields(id, {{"privacy_masks", reviewed}});
  ASSERT_EQ(call("PUT", path, admin_, {{"privacy_masks", masks_in}}).status, 200);
  EXPECT_EQ(stored("privacy_masks"), reviewed);
  ASSERT_EQ(call("PUT", path, admin_, {{"privacy_masks", masks}}).status, 200);
  EXPECT_EQ(stored("privacy_masks"), masks);

  auto with = [&](const char* key, const json& v) {
    json m = masks;
    m[key] = v;
    return m;
  };
  auto withMask = [&](const char* key, const json& v) {
    json m = masks;
    m["masks"][0][key] = v;
    return m;
  };
  json many = masks;
  many["masks"] = json::array();
  for (int i = 0; i < 33; ++i) {
    json m = rect;
    m["id"] = "m" + std::to_string(i);
    many["masks"].push_back(m);
  }
  json dup = masks;
  dup["masks"][1]["id"] = "m1";
  for (const json& bad : {json("x"), with("masks", "x"), withMask("kind", "circle"),
                          withMask("points", {{0.1, 0.1}, {0.4, 0.1}, {0.4, 0.3}}),
                          with("masks", json::array({json{{"id", "p"}, {"name", "p"}, {"kind", "polygon"}, {"points", {{0.1, 0.1}, {0.2, 0.2}}}}})),
                          withMask("points", {{1.5, 0.1}, {0.4, 0.1}, {0.4, 0.3}, {0.1, 0.3}}),
                          withMask("points", json::array({json::array({0.1}), {0.4, 0.1}, {0.4, 0.3}, {0.1, 0.3}})), withMask("id", ""),
                          withMask("name", std::string(65, 'n')), many, dup,
                          with("scopes", {{"live", "yes"}}), with("burn_in", "no"), with("live_unmask", 1),
                          with("preset", 2)}) {
    auto x = call("PUT", path, admin_, {{"privacy_masks", bad}});
    EXPECT_EQ(x.status, 400) << bad.dump().substr(0, 200);
    EXPECT_EQ(x.code(), "bad_request");
  }
  EXPECT_EQ(stored("privacy_masks"), masks);

  ASSERT_EQ(call("PUT", path, admin_, {{"ptz_limits", nullptr}, {"privacy_masks", nullptr}}).status, 200);
  EXPECT_TRUE(stored("ptz_limits").is_null());  // null 은 지운다
  EXPECT_TRUE(stored("privacy_masks").is_null());

  // 등록에서도 같은 검사
  auto made = call("POST", "/api/v1/cameras", admin_,
                   {{"name", "PTZ 후문"}, {"host", "10.0.0.2"}, {"ptz_limits", limits}, {"privacy_masks", masks_in}});
  ASSERT_EQ(made.status, 201) << made.body.dump();
  EXPECT_EQ(made.body["ptz_limits"], limits);
  EXPECT_EQ(made.body["privacy_masks"], masks);  // 등록 때도 resolution_review 는 비어 있다
  EXPECT_EQ(call("POST", "/api/v1/cameras", admin_, {{"name", "x"}, {"host", "10.0.0.3"}, {"ptz_limits", {{"pan", {5, 1}}}}})
                .status,
            400);
}

TEST_F(ApiTest, CameraListCarriesRecordingState) {
  auto r = call("POST", "/api/v1/cameras", admin_, {{"name", "후문"}, {"host", "10.0.0.6"}});
  ASSERT_EQ(r.status, 201) << r.body.dump();
  auto id = r.body["id"].get<std::string>();
  EXPECT_FALSE(call("GET", "/api/v1/cameras/" + id, admin_).body.contains("recording_state"));
  ASSERT_EQ(call("PUT", "/api/v1/cameras/" + id + "/recording", admin_, {{"mode", "off"}}).status, 200);
  EXPECT_EQ(call("GET", "/api/v1/cameras/" + id, admin_).body["recording_state"], "not_recording");
  auto list = call("GET", "/api/v1/cameras", admin_).body;
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0]["recording_state"], "not_recording");
}

// U-054(총괄) — 조사 때 받은 ONVIF Scopes 의 location(capabilities.device.scopes)으로 서버가 지역을 제안한다(PRD E2E-S11-02 ·
// SB1-01). 값(URL 디코딩)이 지역 경로("본관/3층" — 뿌리부터 이름을 / 로 이음)와 같으면 그 지역, 아니면 마지막 마디가 이름인
// 지역이 하나뿐일 때 그 지역(대소문자 무시), 둘 이상이거나 없으면 null. location 이 아닌 Scope(name 등)는 보지 않는다.
TEST_F(ApiTest, CameraCarriesSuggestedRegionFromScopesLocation) {
  auto region = [&](const std::string& name, const std::string& parent = {}) {
    json b = {{"name", name}};
    if (!parent.empty()) b["parent_id"] = parent;
    auto r = call("POST", "/api/v1/regions", admin_, b);
    EXPECT_EQ(r.status, 201) << r.body.dump();
    return r.body.value("id", "");
  };
  const std::string main_bld = region("본관"), annex = region("별관"), lobby = region("Lobby");
  const std::string main_3f = region("3층", main_bld), annex_3f = region("3층", annex);
  db::CameraRepo repo(*db_);
  auto cam = [&](const std::string& name, const json& scopes) {
    const std::string id = createCamera(name);
    if (!scopes.is_null()) repo.updateFields(id, {{"capabilities", {{"device", {{"scopes", scopes}}}}}});
    return id;
  };
  const std::string loc = "onvif://www.onvif.org/location/";
  const std::map<std::string, json> want = {
      {cam("경로", json::array({"onvif://www.onvif.org/type/video_encoder", loc + "%EB%B3%B8%EA%B4%80/3%EC%B8%B5"})), main_3f},
      {cam("이름", json::array({loc + "%EB%B3%B8%EA%B4%80"})), main_bld},
      {cam("대소문자", json::array({loc + "country/kr", loc + "lobby"})), lobby},
      {cam("겹침", json::array({loc + "3%EC%B8%B5"})), nullptr},  // 3층이 둘 — 고르지 않는다
      {cam("이름 Scope", json::array({"onvif://www.onvif.org/name/%EB%B3%B8%EA%B4%80"})), nullptr},
      {cam("없음", nullptr), nullptr},
  };
  auto list = call("GET", "/api/v1/cameras", admin_);
  ASSERT_EQ(list.status, 200);
  ASSERT_EQ(list.body.size(), want.size());
  for (const auto& c : list.body) {
    const std::string id = c["id"];
    ASSERT_TRUE(c.contains("suggested_region_id")) << c["name"];
    EXPECT_EQ(c["suggested_region_id"], want.at(id)) << c["name"];
    EXPECT_EQ(call("GET", "/api/v1/cameras/" + id, admin_).body["suggested_region_id"], want.at(id)) << c["name"];
  }
}

// N3 카메라 세션 예산(R20.2): 한도는 관리자 값 → 실측(rtsp_cache.observed_max_sessions) → 3. 이중 녹화를 켜는 저장은
// 녹화 1 + 이중 녹화 1 + 전이 예비 1 ≤ 한도가 아니면 409 session_budget{max_sessions, needed} 이고 DB 는 그대로다.
TEST_F(ApiTest, DualRecordBeyondSessionBudgetIs409) {
  const auto id = createCamera("한도 2");
  ASSERT_FALSE(id.empty());
  db::CameraRepo repo(*db_);
  // 실측 한도 2. 카메라가 알린 값(capabilities)은 세션 수가 아니라 보지 않는다.
  repo.updateFields(id, {{"rtsp_cache", {{"observed_max_sessions", 2}, {"record", json::object()}}},
                         {"capabilities", {{"max_sessions", 8}, {"encoder_instances", 8}}}});
  auto x = call("PUT", "/api/v1/cameras/" + id + "/recording", admin_, {{"dual_record", true}});
  EXPECT_EQ(x.status, 409) << x.body.dump();
  EXPECT_EQ(x.code(), "session_budget");
  EXPECT_EQ(x.body["error"]["details"]["max_sessions"], 2);
  EXPECT_EQ(x.body["error"]["details"]["needed"], 3);
  EXPECT_FALSE(repo.get(id)->recording.dual_record);
  // 카메라 전체 저장으로 켜도 같다.
  x = call("PUT", "/api/v1/cameras/" + id, admin_, {{"recording", {{"dual_record", true}}}});
  EXPECT_EQ(x.status, 409) << x.body.dump();
  EXPECT_EQ(x.code(), "session_budget");
  EXPECT_FALSE(repo.get(id)->recording.dual_record);
  // 이중 녹화와 상관없는 저장은 그대로 된다. 녹화를 끈 이중 녹화는 녹화(주)가 없어 2 라 들어간다.
  EXPECT_EQ(call("PUT", "/api/v1/cameras/" + id + "/recording", admin_, {{"retention_days", 7}}).status, 200);
  x = call("PUT", "/api/v1/cameras/" + id + "/recording", admin_, {{"mode", "off"}, {"dual_record", true}});
  EXPECT_EQ(x.status, 200) << x.body.dump();
  // 켜진 채 녹화를 다시 켜면 3 이 필요하다 — 409 로 비켜 가지 못한다(리뷰 b444 F1)
  x = call("PUT", "/api/v1/cameras/" + id + "/recording", admin_, {{"mode", "continuous"}});
  EXPECT_EQ(x.status, 409) << x.body.dump();
  EXPECT_EQ(x.body["error"]["details"]["needed"], 3);
  EXPECT_EQ(repo.get(id)->recording.mode, "off");

  // 관리자 값이 실측보다 앞선다 — 같은 저장에서 한도를 4 로 올리고 켜면 저장된다.
  const auto id2 = createCamera("한도 4");
  repo.updateFields(id2, {{"rtsp_cache", {{"observed_max_sessions", 2}}}});
  x = call("PUT", "/api/v1/cameras/" + id2, admin_, {{"max_sessions", 4}, {"recording", {{"dual_record", true}}}});
  EXPECT_EQ(x.status, 200) << x.body.dump();
  EXPECT_TRUE(repo.get(id2)->recording.dual_record);
  // 이중 녹화가 켜진 채 관리자 한도를 2 로 내리면 409 · 그대로 4
  x = call("PUT", "/api/v1/cameras/" + id2, admin_, {{"max_sessions", 2}});
  EXPECT_EQ(x.status, 409) << x.body.dump();
  EXPECT_EQ(repo.get(id2)->max_sessions, 4);
  // 만들 때 켜도 검사한다(기본 한도 3 은 들어간다 · 관리자 한도 2 는 409)
  x = call("POST", "/api/v1/cameras", admin_,
           {{"name", "새 카메라"}, {"host", "10.0.0.11"}, {"max_sessions", 2}, {"recording", {{"dual_record", true}}}});
  EXPECT_EQ(x.status, 409) << x.body.dump();
  x = call("POST", "/api/v1/cameras", admin_, {{"name", "새 카메라"}, {"host", "10.0.0.11"}, {"recording", {{"dual_record", true}}}});
  EXPECT_EQ(x.status, 201) << x.body.dump();
}

TEST_F(ApiTest, CameraCrudSealsPasswordAndValidatesRecording) {
  auto r = call("POST", "/api/v1/cameras", admin_,
                {{"name", "정문"}, {"host", "10.0.0.5"}, {"username", "root"}, {"password", "cam-secret"}});
  ASSERT_EQ(r.status, 201) << r.body.dump();
  auto id = r.body["id"].get<std::string>();
  EXPECT_TRUE(nvr::Uuid::parse(id));
  EXPECT_FALSE(r.body.contains("password"));
  // 새 카메라는 녹음 · 청취가 잠겨 있어(audio_policy=disabled) AUDIO 는 효력이 없다(R8.10).
  EXPECT_EQ(r.body["effective_perms"], perm::ALL & ~perm::AUDIO);
  auto enc = db::CameraRepo(*db_).passwordEnc(id);
  ASSERT_TRUE(enc);
  EXPECT_EQ(secrets_.open("nvr-cred|" + id, *enc), (std::vector<uint8_t>{'c', 'a', 'm', '-', 's', 'e', 'c', 'r', 'e', 't'}));

  // 조사 결과는 PUT 이 보내지 않은 필드라도 지우지 않는다.
  db::CameraRepo(*db_).updateFields(id, {{"vendor", "Hanwha"}});
  auto u = call("PUT", "/api/v1/cameras/" + id, admin_, {{"name", "정문2"}});
  ASSERT_EQ(u.status, 200);
  EXPECT_EQ(u.body["name"], "정문2");
  EXPECT_EQ(u.body["vendor"], "Hanwha");
  EXPECT_EQ(db::CameraRepo(*db_).passwordEnc(id), enc);
  EXPECT_EQ(call("POST", "/api/v1/cameras", admin_, {{"name", "x"}}).status, 400);

  for (json bad : {json{{"segment_seconds", 0}}, json{{"segment_seconds", 61}}, json{{"cipher_suite", "AES256-GCM"}},
                   json{{"segment_seconds", "four"}}}) {
    auto x = call("PUT", "/api/v1/cameras/" + id + "/recording", admin_, bad);
    EXPECT_EQ(x.status, 400) << bad.dump();
    EXPECT_EQ(x.code(), "bad_request");
  }
  auto ok = call("PUT", "/api/v1/cameras/" + id + "/recording", admin_,
                 {{"segment_seconds", 60}, {"cipher_suite", "LEA256-GCM"}});
  ASSERT_EQ(ok.status, 200);
  auto rec = call("GET", "/api/v1/cameras/" + id + "/recording", admin_);
  EXPECT_EQ(rec.body["segment_seconds"], 60);
  EXPECT_EQ(rec.body["cipher_suite"], "LEA256-GCM");
  EXPECT_EQ(rec.body["mode"], "continuous");

  EXPECT_EQ(call("DELETE", "/api/v1/cameras/" + id, admin_).status, 200);
  EXPECT_EQ(call("GET", "/api/v1/cameras/" + id, admin_).status, 404);
}

// N6(R8.10 · R15 녹음 · 청취 기본 잠금): public 카메라의 오디오는 400 audio_forbidden_public, non_public 은 근거가
// 있어야 켜진다. 바꾸면 감사 audio.policy 와 perm_epoch 증가. 녹화 설정의 record_audio 는 무시한다.
TEST_F(ApiTest, AudioPolicyIsLockedForPublicAndNeedsBasis) {
  auto audits = [this](const std::string& action) { return audit_->list(0, 0, "admin", action, 100); };
  const json basis = {{"ground", "consent"}, {"doc_ref", "동의서-2026-17"}, {"reason", "상담실 녹취"}};

  auto pub = call("POST", "/api/v1/cameras", admin_, {{"name", "로비"}, {"host", "10.0.0.7"}, {"audio_policy", "live_only"}});
  EXPECT_EQ(pub.status, 400);
  EXPECT_EQ(pub.code(), "audio_forbidden_public");
  for (json bad : {json{{"site_type", "outdoor"}}, json{{"audio_policy", "always"}}, json{{"identity_state", "x"}},
                   json{{"max_sessions", 0}}, json{{"audio_basis", "문자열"}}}) {
    bad["name"] = "x";
    bad["host"] = "10.0.0.8";
    auto x = call("POST", "/api/v1/cameras", admin_, bad);
    EXPECT_EQ(x.status, 400) << bad.dump();
    EXPECT_EQ(x.code(), "bad_request") << bad.dump();
  }

  const auto id = createCamera("상담실");
  ASSERT_FALSE(id.empty());
  EXPECT_TRUE(audits("audio.policy").empty());  // 기본값 그대로 만들면 남기지 않는다
  EXPECT_EQ(call("GET", "/api/v1/cameras/" + id, admin_).body["audio_policy"], "disabled");
  // public 에서 켜기 → 400 audio_forbidden_public
  auto x = call("PUT", "/api/v1/cameras/" + id, admin_, {{"audio_policy", "live_only"}});
  EXPECT_EQ(x.status, 400);
  EXPECT_EQ(x.code(), "audio_forbidden_public");
  // non_public 이라도 근거가 없거나 모자라면 400 bad_request
  x = call("PUT", "/api/v1/cameras/" + id, admin_, {{"site_type", "non_public"}, {"audio_policy", "live_only"}});
  EXPECT_EQ(x.status, 400);
  EXPECT_EQ(x.code(), "bad_request");
  x = call("PUT", "/api/v1/cameras/" + id, admin_,
           {{"site_type", "non_public"}, {"audio_policy", "live_only"}, {"audio_basis", {{"ground", "consent"}}}});
  EXPECT_EQ(x.status, 400);
  EXPECT_EQ(db::CameraRepo(*db_).get(id)->audio_policy, "disabled");
  EXPECT_TRUE(audits("audio.policy").empty());

  // 근거가 있으면 200 · 감사 audio.policy(이전 → 이후 · 근거) · perm_epoch 증가 · AUDIO 비트가 생긴다.
  const int64_t epoch = auth_->permEpoch();
  auto ok = call("PUT", "/api/v1/cameras/" + id, admin_,
                 {{"site_type", "non_public"}, {"audio_policy", "live_only"}, {"audio_basis", basis}});
  ASSERT_EQ(ok.status, 200) << ok.body.dump();
  EXPECT_EQ(ok.body["audio_policy"], "live_only");
  EXPECT_EQ(ok.body["audio_basis"], basis);
  EXPECT_EQ(ok.body["effective_perms"], perm::ALL);
  EXPECT_GT(auth_->permEpoch(), epoch);
  auto rows = audits("audio.policy");
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0]["target"], id);
  auto detail = json::parse(rows[0]["detail"].get<std::string>());
  EXPECT_EQ(detail["reason"], "상담실 녹취");
  EXPECT_EQ(detail["detail"]["before"]["audio_policy"], "disabled");
  EXPECT_EQ(detail["detail"]["before"]["site_type"], "public");
  EXPECT_EQ(detail["detail"]["after"]["audio_policy"], "live_only");
  EXPECT_EQ(detail["detail"]["after"]["audio_basis"], basis);
  // 근거가 남아 있으니 다시 public 으로 돌리려면 오디오를 먼저 꺼야 한다.
  EXPECT_EQ(call("PUT", "/api/v1/cameras/" + id, admin_, {{"site_type", "public"}}).code(), "audio_forbidden_public");

  // 정책과 무관한 변경은 audio.policy 도 perm_epoch 도 건드리지 않는다.
  const int64_t epoch2 = auth_->permEpoch();
  ASSERT_EQ(call("PUT", "/api/v1/cameras/" + id, admin_, {{"name", "상담실2"}}).status, 200);
  EXPECT_EQ(auth_->permEpoch(), epoch2);
  EXPECT_EQ(audits("audio.policy").size(), 1u);

  // Basic 인증을 켜면 camera.basic_auth 감사
  ASSERT_EQ(call("PUT", "/api/v1/cameras/" + id, admin_, {{"allow_basic_auth", true}}).status, 200);
  EXPECT_EQ(audits("camera.basic_auth").size(), 1u);
  EXPECT_TRUE(db::CameraRepo(*db_).get(id)->allow_basic_auth);
  ASSERT_EQ(call("PUT", "/api/v1/cameras/" + id, admin_, {{"description", "d"}}).status, 200);
  EXPECT_EQ(audits("camera.basic_auth").size(), 1u);

  // 녹화 설정의 record_audio 는 받아도 버린다(옛 클라이언트 호환).
  auto rec = call("PUT", "/api/v1/cameras/" + id + "/recording", admin_, {{"record_audio", true}, {"mode", "event"}});
  ASSERT_EQ(rec.status, 200) << rec.body.dump();
  EXPECT_FALSE(rec.body.contains("record_audio"));
  EXPECT_EQ(call("GET", "/api/v1/cameras/" + id + "/recording", admin_).body["mode"], "event");
  auto raw = db_->query("SELECT recording FROM cameras WHERE id=?", {id});
  EXPECT_EQ(raw[0]["recording"].get<std::string>().find("record_audio"), std::string::npos);
}

// Basic 허용은 켤 때도 끌 때도 camera.basic_auth 감사가 남는다(이전 → 이후). 바꾸지 않은 PUT 은 남기지 않는다.
TEST_F(ApiTest, BasicAuthToggleWritesAuditBothWays) {
  auto audits = [this] { return audit_->list(0, 0, "admin", "camera.basic_auth", 100); };
  const auto id = createCamera("현관");
  ASSERT_FALSE(id.empty());
  ASSERT_EQ(call("PUT", "/api/v1/cameras/" + id, admin_, {{"allow_basic_auth", true}}).status, 200);
  ASSERT_EQ(call("PUT", "/api/v1/cameras/" + id, admin_, {{"allow_basic_auth", true}}).status, 200);
  ASSERT_EQ(call("PUT", "/api/v1/cameras/" + id, admin_, {{"allow_basic_auth", false}}).status, 200);
  EXPECT_FALSE(db::CameraRepo(*db_).get(id)->allow_basic_auth);
  auto rows = audits();
  ASSERT_EQ(rows.size(), 2u);
  std::multiset<std::pair<bool, bool>> seen;
  for (const auto& r : rows) {
    EXPECT_EQ(r["target"], id);
    auto d = json::parse(r["detail"].get<std::string>())["detail"];
    seen.insert({d["before"].get<bool>(), d["after"].get<bool>()});
  }
  EXPECT_EQ(seen, (std::multiset<std::pair<bool, bool>>{{false, true}, {true, false}}));
}

TEST_F(ApiTest, LayoutIfMatchConflictReturnsServerCopy) {
  auto g = call("GET", "/api/v1/me/layout", admin_);
  ASSERT_EQ(g.status, 200);
  EXPECT_EQ(g.body["version"], 0);

  json pc1 = {{"live", {{"active_tab", "t1"}}}};
  auto a = call("PUT", "/api/v1/me/layout", admin_, pc1, {{"If-Match", "0"}});
  ASSERT_EQ(a.status, 200);
  EXPECT_EQ(a.body["version"], 1);

  json pc2 = {{"live", {{"active_tab", "t9"}}}};
  auto conflict = call("PUT", "/api/v1/me/layout", admin_, pc2, {{"If-Match", "0"}});
  EXPECT_EQ(conflict.status, 409);
  EXPECT_EQ(conflict.code(), "conflict");
  EXPECT_EQ(conflict.body["layout"]["version"], 1);
  EXPECT_EQ(conflict.body["layout"]["live"]["active_tab"], "t1");

  auto b = call("PUT", "/api/v1/me/layout", admin_, pc2, {{"If-Match", "\"1\""}});
  ASSERT_EQ(b.status, 200);
  EXPECT_EQ(b.body["version"], 2);
  EXPECT_EQ(call("GET", "/api/v1/me/layout", admin_).body["live"]["active_tab"], "t9");
}

TEST_F(ApiTest, WritesAreAuditedWithVerifiableChain) {
  auto cam = createCamera("cam");
  call("PUT", "/api/v1/cameras/" + cam, admin_, {{"description", "d"}});
  call("POST", "/api/v1/regions", admin_, {{"name", "본관동"}});
  ASSERT_EQ(call("POST", "/api/v1/users", admin_, {{"username", "user1"}, {"password", "short"}}).status, 400);
  ASSERT_EQ(call("POST", "/api/v1/users", admin_, {{"username", "user1"}, {"password", kUserPw}}).status, 201);
  ASSERT_EQ(call("POST", "/api/v1/users", admin_, {{"username", "user1"}, {"password", kUserPw}}).status, 409);

  auto rows = call("GET", "/api/v1/audit", userWithRoles("auditor1", {"role-auditor"}));
  ASSERT_EQ(rows.status, 200);
  std::vector<std::string> actions;
  for (const auto& r : rows.body) actions.push_back(r["action"].get<std::string>());
  for (const char* a : {"auth.login", "camera.create", "camera.update", "region.create", "user.create"})
    EXPECT_NE(std::find(actions.begin(), actions.end(), a), actions.end()) << a;
  EXPECT_TRUE(audit_->verifyChain());

  db_->exec("UPDATE audit SET target='other' WHERE action='camera.create'");
  EXPECT_FALSE(audit_->verifyChain());
}

TEST_F(ApiTest, WriteGuardRejectsWritesWith503) {
  std::atomic<bool> active{false};
  api_->setWriteGuard([&] { return active.load(); });
  auto r = call("POST", "/api/v1/regions", admin_, {{"name", "본관동"}});
  EXPECT_EQ(r.status, 503);
  EXPECT_EQ(r.code(), "not_active");
  EXPECT_EQ(call("PUT", "/api/v1/me/layout", admin_, json::object()).status, 503);
  EXPECT_EQ(call("GET", "/api/v1/regions", admin_).status, 200);
  EXPECT_FALSE(login("admin", kAdminPw).empty());  // /auth/* 는 받는다
  EXPECT_TRUE(db::RegionRepo(*db_).list().empty());

  active = true;
  EXPECT_EQ(call("POST", "/api/v1/regions", admin_, {{"name", "본관동"}}).status, 201);
}

// S11: 지역 유형(정해진 다섯 값 · 빈 값) · 그룹 중첩 1단계(없는 상위 · 자기 자신 · 하위의 하위 · 하위 있는 그룹을 하위로 → 400,
// 하위 있는 그룹 삭제 → 409, 최상위로 옮긴 뒤 삭제 200). 하위 그룹으로 옮기면 상위 그룹 규칙이 그 구성원에 닿는다.
TEST_F(ApiTest, RegionTypeAndOneLevelGroupNesting) {
  auto a = call("POST", "/api/v1/regions", admin_, {{"name", "본관"}, {"type", "building"}});
  ASSERT_EQ(a.status, 201) << a.body.dump();
  const std::string a_id = a.body["id"];
  EXPECT_EQ(call("GET", "/api/v1/regions/" + a_id, admin_).body["type"], "building");
  EXPECT_EQ(call("POST", "/api/v1/regions", admin_, {{"name", "x"}, {"type", "planet"}}).status, 400);
  EXPECT_EQ(call("PUT", "/api/v1/regions/" + a_id, admin_, {{"type", "floor"}}).body["type"], "floor");
  EXPECT_EQ(call("PUT", "/api/v1/regions/" + a_id, admin_, {{"type", ""}}).body["type"], "");

  const std::string cam = createCamera("cam_grp", a_id);
  const std::string top = call("POST", "/api/v1/groups", admin_, {{"name", "상위"}}).body["id"];
  const std::string mid = call("POST", "/api/v1/groups", admin_, {{"name", "하위"}, {"parent_id", top}}).body["id"];
  ASSERT_FALSE(mid.empty());
  EXPECT_EQ(call("GET", "/api/v1/groups/" + mid, admin_).body["parent_id"], top);
  EXPECT_EQ(call("POST", "/api/v1/groups", admin_, {{"name", "n"}, {"parent_id", "no-such"}}).status, 400);
  EXPECT_EQ(call("POST", "/api/v1/groups", admin_, {{"name", "n"}, {"parent_id", mid}}).status, 400);  // 둘째 단계
  EXPECT_EQ(call("PUT", "/api/v1/groups/" + top, admin_, {{"parent_id", top}}).status, 400);           // 자기 자신
  const std::string other = call("POST", "/api/v1/groups", admin_, {{"name", "다른"}}).body["id"];
  EXPECT_EQ(call("PUT", "/api/v1/groups/" + top, admin_, {{"parent_id", other}}).status, 400);  // 하위가 있는 그룹
  EXPECT_EQ(call("DELETE", "/api/v1/groups/" + top, admin_).status, 409);

  // 상위 그룹 규칙 → 하위 그룹 구성원
  ASSERT_EQ(call("PUT", "/api/v1/groups/" + mid + "/members", admin_, json::array({cam})).status, 200);
  const auto role = call("POST", "/api/v1/roles", admin_,
                         {{"name", "그룹 보기"},
                          {"camera_rules", {{{"scope", "group"}, {"target", top}, {"allow", perm::LIVE}, {"deny", 0}}}}});
  ASSERT_EQ(role.status, 201) << role.body.dump();
  const std::string viewer = userWithRoles("grpview", {role.body["id"].get<std::string>()});
  ASSERT_FALSE(viewer.empty());
  EXPECT_EQ(call("GET", "/api/v1/cameras/" + cam, viewer).status, 200);
  // 최상위로 옮기면 닿지 않는다 · 그 뒤 상위 그룹 삭제 가능
  ASSERT_EQ(call("PUT", "/api/v1/groups/" + mid, admin_, {{"parent_id", ""}}).status, 200);
  EXPECT_EQ(call("GET", "/api/v1/groups/" + mid, admin_).body["parent_id"], "");
  EXPECT_NE(call("GET", "/api/v1/cameras/" + cam, viewer).status, 200);
  EXPECT_EQ(call("DELETE", "/api/v1/groups/" + top, admin_).status, 200);
}

// S11-04 · S11-05 access-preview: 카메라를 옮기거나 지역을 지우면 볼 수 있는 사람이 어떻게 바뀌나 — lose · gain · same.
// 권한은 camera.manage · region.manage, 잘못된 대상은 400 · 404. 미리보기는 아무것도 바꾸지 않는다.
TEST_F(ApiTest, AccessPreviewForCameraMoveAndRegionDelete) {
  const std::string ra = call("POST", "/api/v1/regions", admin_, {{"name", "가동"}}).body["id"];
  const std::string rb = call("POST", "/api/v1/regions", admin_, {{"name", "나동"}}).body["id"];
  const std::string cam = createCamera("cam_pv", ra);
  auto roleFor = [&](const std::string& region) {
    const auto r = call("POST", "/api/v1/roles", admin_,
                        {{"name", "보기 " + region},
                         {"camera_rules", {{{"scope", "region"}, {"target", region}, {"allow", perm::LIVE}, {"deny", 0}}}}});
    EXPECT_EQ(r.status, 201) << r.body.dump();
    return r.body.value("id", "");
  };
  const std::string va = userWithRoles("pv_a", {roleFor(ra)});
  ASSERT_FALSE(userWithRoles("pv_b", {roleFor(rb)}).empty());
  auto names = [](const json& a) {
    std::vector<std::string> out;
    for (const auto& p : a) out.push_back(p["user"]);
    return out;
  };
  using V = std::vector<std::string>;

  const auto mv = call("GET", "/api/v1/cameras/" + cam + "/access-preview?region_id=" + rb, admin_);
  ASSERT_EQ(mv.status, 200) << mv.body.dump();
  EXPECT_EQ(names(mv.body["lose"]), V{"pv_a"});
  EXPECT_EQ(names(mv.body["gain"]), V{"pv_b"});
  EXPECT_GE(mv.body["same"].get<int>(), 1);  // 전체를 보는 관리자
  EXPECT_FALSE(mv.body["lose"][0]["user_id"].get<std::string>().empty());
  EXPECT_EQ(call("GET", "/api/v1/cameras/" + cam, admin_).body["region_id"], ra);  // 바뀌지 않음

  const auto none = call("GET", "/api/v1/cameras/" + cam + "/access-preview?region_id=", admin_);
  ASSERT_EQ(none.status, 200);
  EXPECT_EQ(names(none.body["lose"]), V{"pv_a"});
  EXPECT_TRUE(none.body["gain"].empty());
  EXPECT_EQ(call("GET", "/api/v1/cameras/" + cam + "/access-preview", admin_).status, 400);
  EXPECT_EQ(call("GET", "/api/v1/cameras/" + cam + "/access-preview?region_id=no-such", admin_).status, 400);
  EXPECT_EQ(call("GET", "/api/v1/cameras/no-such/access-preview?region_id=" + rb, admin_).status, 404);
  EXPECT_EQ(call("GET", "/api/v1/cameras/" + cam + "/access-preview?region_id=" + rb, va).status, 403);

  const auto del = call("GET", "/api/v1/regions/" + ra + "/access-preview", admin_);
  ASSERT_EQ(del.status, 200) << del.body.dump();
  EXPECT_EQ(names(del.body["lose"]), V{"pv_a"});
  EXPECT_TRUE(del.body["gain"].empty());
  EXPECT_EQ(del.body["cameras"], 1);
  EXPECT_EQ(call("GET", "/api/v1/regions/no-such/access-preview", admin_).status, 404);
  EXPECT_EQ(call("GET", "/api/v1/regions/" + ra + "/access-preview", va).status, 403);
  EXPECT_EQ(mv.body["lose_count"], 1);
  EXPECT_EQ(mv.body["gain_count"], 1);
  EXPECT_EQ(mv.body["names_hidden"], false);

  // camera.manage · region.manage 만 있는 사람: 수는 같고 이름 · id 는 없다(사용자 열거 방지 — effective 와 같은 권한)
  const auto mgr = call("POST", "/api/v1/roles", admin_,
                        {{"name", "배치 담당"}, {"global", {"camera.manage", "region.manage"}}, {"camera_rules", json::array()}});
  ASSERT_EQ(mgr.status, 201) << mgr.body.dump();
  const std::string placer = userWithRoles("pv_placer", {mgr.body["id"].get<std::string>()});
  ASSERT_FALSE(placer.empty());
  for (const std::string path : {"/api/v1/cameras/" + cam + "/access-preview?region_id=" + rb, "/api/v1/regions/" + ra + "/access-preview"}) {
    const auto h = call("GET", path, placer);
    ASSERT_EQ(h.status, 200) << path << " " << h.body.dump();
    EXPECT_EQ(h.body["names_hidden"], true);
    EXPECT_TRUE(h.body["lose"].empty());
    EXPECT_TRUE(h.body["gain"].empty());
    EXPECT_EQ(h.body["lose_count"], 1);
    EXPECT_EQ(h.body.dump().find("pv_a"), std::string::npos);
  }
  EXPECT_EQ(call("GET", "/api/v1/cameras/" + cam + "/access-preview?region_id=" + rb, placer).body["gain_count"], 1);
}

// S21 북마크: nvr.db(복제 — oplog 에 남음) · 그 카메라 BOOKMARK 만 보고 만들고 고치고 지움 · 클라이언트 별칭(camera · at_us ·
// name · memo) 받고 냄 · cameras/from/to 거름 · 잠긴 북마크 삭제는 storage.manage + 사유 · 감사 bookmark.delete.
TEST_F(ApiTest, BookmarksCrudByBookmarkPermission) {
  const std::string ca = createCamera("cam_bm_a"), cb = createCamera("cam_bm_b");
  const auto role = call("POST", "/api/v1/roles", admin_,
                         {{"name", "북마크 a"},
                          {"camera_rules", {{{"scope", "camera"}, {"target", ca}, {"allow", perm::LIVE | perm::PLAYBACK | perm::BOOKMARK}, {"deny", 0}}}}});
  ASSERT_EQ(role.status, 201) << role.body.dump();
  const std::string op = userWithRoles("bm_op", {role.body["id"].get<std::string>()});
  ASSERT_FALSE(op.empty());

  const int64_t seq0 = db_->lastSeq();
  auto made = call("POST", "/api/v1/bookmarks", op, {{"camera", ca}, {"at_us", 1000}, {"end_us", 5000}, {"name", "정문 수상"}});
  ASSERT_EQ(made.status, 201) << made.body.dump();
  EXPECT_EQ(made.body["camera_id"], ca);
  EXPECT_EQ(made.body["start_us"], 1000);
  EXPECT_EQ(made.body["title"], "정문 수상");
  EXPECT_EQ(made.body["name"], "정문 수상");
  EXPECT_EQ(made.body["created_by"], "bm_op");
  EXPECT_EQ(made.body["locked"], false);
  EXPECT_GT(db_->lastSeq(), seq0);  // 복제 표 — oplog
  const std::string id = made.body["id"];
  EXPECT_EQ(call("POST", "/api/v1/bookmarks", op, {{"camera_id", cb}, {"start_us", 1}}).status, 404);  // BOOKMARK 없음
  EXPECT_EQ(call("POST", "/api/v1/bookmarks", op, {{"camera_id", ca}, {"start_us", 9}, {"end_us", 3}}).status, 400);
  ASSERT_EQ(call("POST", "/api/v1/bookmarks", admin_, {{"camera_id", cb}, {"start_us", 2000}}).status, 201);

  auto mine = call("GET", "/api/v1/bookmarks", op);
  ASSERT_EQ(mine.status, 200);
  ASSERT_EQ(mine.body["bookmarks"].size(), 1u);  // cb 는 안 보임
  EXPECT_EQ(call("GET", "/api/v1/bookmarks?cameras=" + ca + "," + cb, admin_).body["bookmarks"].size(), 2u);
  EXPECT_EQ(call("GET", "/api/v1/bookmarks?cameras=" + cb, admin_).body["bookmarks"].size(), 1u);
  EXPECT_EQ(call("GET", "/api/v1/bookmarks?from=6000&to=9000", admin_).body["bookmarks"].size(), 0u);
  EXPECT_EQ(call("GET", "/api/v1/bookmarks?from=4000&to=4500", admin_).body["bookmarks"].size(), 1u);  // 겹침

  // 리뷰2 MINOR ①: 상한(5000)은 권한으로 거른 뒤 — 앞쪽에 볼 수 없는 카메라 행이 5000 개 넘게 있어도 자기 것이 보인다
  db_->transaction([&](db::Database& db) {
    for (int i = 0; i < 5001; ++i)
      db.exec("INSERT INTO bookmarks(id, camera_id, start_us, end_us, locked) VALUES(?,?,?,?,0)",
              {"bulk-" + std::to_string(i), cb, 10 + i % 500, 20 + i % 500});
  });
  const auto narrow = call("GET", "/api/v1/bookmarks", op);
  ASSERT_EQ(narrow.status, 200);
  ASSERT_EQ(narrow.body["bookmarks"].size(), 1u);
  EXPECT_EQ(narrow.body["bookmarks"][0]["id"], id);
  EXPECT_EQ(call("GET", "/api/v1/bookmarks", admin_).body["bookmarks"].size(), 5000u);  // 상한
  db_->exec("DELETE FROM bookmarks WHERE id LIKE 'bulk-%'");

  auto put = call("PUT", "/api/v1/bookmarks/" + id, op, {{"memo", "경찰 요청"}});
  ASSERT_EQ(put.status, 200);
  EXPECT_EQ(put.body["note"], "경찰 요청");
  EXPECT_EQ(put.body["title"], "정문 수상");

  // 잠긴 북마크(잠금 동작은 2단계 — 표에 직접): BOOKMARK 만으로는 못 지움, storage.manage 도 사유 필요
  db_->exec("UPDATE bookmarks SET locked=1 WHERE id=?", {id});
  EXPECT_EQ(call("DELETE", "/api/v1/bookmarks/" + id, op, json::object()).status, 403);
  EXPECT_EQ(call("DELETE", "/api/v1/bookmarks/" + id, admin_, json::object()).status, 400);
  ASSERT_EQ(call("DELETE", "/api/v1/bookmarks/" + id + "?reason=" + httplib::encode_uri_component("수사 종료"), admin_).status, 200);
  EXPECT_TRUE(db_->query("SELECT 1 FROM bookmarks WHERE id=?", {id}).empty());
  const auto rows = audit_->list(0, 0, "admin", "bookmark.delete", 10);
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_NE(rows[0].dump().find("수사 종료"), std::string::npos);
}

TEST_F(ApiTest, RegionsGroupsUsersRolesCrud) {
  auto a = call("POST", "/api/v1/regions", admin_, {{"name", "본관동"}});
  ASSERT_EQ(a.status, 201);
  auto a_id = a.body["id"].get<std::string>();
  auto b = call("POST", "/api/v1/regions", admin_, {{"name", "정문"}, {"parent_id", a_id}});
  ASSERT_EQ(b.status, 201);
  auto b_id = b.body["id"].get<std::string>();
  EXPECT_EQ(call("PUT", "/api/v1/regions/" + a_id, admin_, {{"parent_id", b_id}}).status, 400);  // 순환
  EXPECT_EQ(call("DELETE", "/api/v1/regions/" + a_id, admin_).status, 409);                      // 하위 있음
  EXPECT_EQ(call("DELETE", "/api/v1/regions/" + b_id, admin_).status, 200);
  EXPECT_EQ(call("GET", "/api/v1/regions", admin_).body.size(), 1u);

  auto g = call("POST", "/api/v1/groups", admin_, {{"name", "그룹"}});
  ASSERT_EQ(g.status, 201);
  auto g_id = g.body["id"].get<std::string>();
  auto cam = createCamera("cam");
  auto m = call("PUT", "/api/v1/groups/" + g_id + "/members", admin_, json::array({cam}));
  ASSERT_EQ(m.status, 200);
  EXPECT_EQ(m.body["members"], json({cam}));
  EXPECT_EQ(call("GET", "/api/v1/cameras/" + cam, admin_).body["groups"], json({g_id}));
  EXPECT_EQ(call("DELETE", "/api/v1/groups/" + g_id, admin_).status, 200);

  EXPECT_EQ(call("DELETE", "/api/v1/roles/role-monitor", admin_).status, 409);  // 기본 프로파일
  EXPECT_EQ(call("POST", "/api/v1/roles", admin_, {{"name", "x"}, {"global", {"no.such"}}}).status, 400);
  auto u = call("POST", "/api/v1/users", admin_, {{"username", "kim"}, {"password", kUserPw}, {"roles", {"nope"}}});
  EXPECT_EQ(u.status, 400);
  u = call("POST", "/api/v1/users", admin_, {{"username", "kim"}, {"password", kUserPw}, {"roles", {"role-operator"}}});
  ASSERT_EQ(u.status, 201);
  auto kim = u.body["id"].get<std::string>();
  auto kim_token = login("kim", kUserPw);
  ASSERT_FALSE(kim_token.empty());
  EXPECT_EQ(call("PUT", "/api/v1/users/" + kim, admin_, {{"enabled", false}}).status, 200);
  EXPECT_EQ(call("GET", "/api/v1/me", kim_token).status, 401);  // 비활성화하면 세션이 끝난다
  EXPECT_EQ(call("DELETE", "/api/v1/users/" + kim, admin_).status, 200);
  EXPECT_EQ(call("GET", "/api/v1/users/" + kim, admin_).status, 404);

  // 비밀번호 바꾸기
  auto lee_token = userWithRoles("lee", {});
  auto pw = call("POST", "/api/v1/auth/password", lee_token, {{"old_password", kUserPw}, {"new_password", "weak"}});
  EXPECT_EQ(pw.status, 400);
  pw = call("POST", "/api/v1/auth/password", lee_token, {{"old_password", kUserPw}, {"new_password", "N3w!passwd"}});
  EXPECT_EQ(pw.status, 200);
  EXPECT_FALSE(login("lee", "N3w!passwd").empty());
}

constexpr int64_t kMinUs = int64_t{60} * 1000000;

TEST_F(ApiTest, IdleSessionIsLockedWith423UntilUnlocked) {
  auto monitor = userWithRoles("monitor1", {"role-monitor"});
  ASSERT_FALSE(monitor.empty());
  clock_ += 5 * kMinUs;
  EXPECT_EQ(call("GET", "/api/v1/cameras", monitor).status, 200);  // 조회 · SSE 같은 배경 요청은 유휴를 늘리지 않는다
  clock_ += 6 * kMinUs;
  auto locked = call("GET", "/api/v1/cameras", monitor);
  EXPECT_EQ(locked.status, 423);
  EXPECT_EQ(locked.code(), "session_locked");
  EXPECT_EQ(call("POST", "/api/v1/auth/activity", monitor).status, 200);  // 허용 목록이지만 잠금은 그대로
  EXPECT_EQ(call("GET", "/api/v1/cameras", monitor).status, 423);
  auto bad = call("POST", "/api/v1/auth/unlock", monitor, {{"password", "wrong"}});
  EXPECT_EQ(bad.status, 401);
  EXPECT_EQ(bad.code(), "invalid_credentials");
  EXPECT_EQ(call("POST", "/api/v1/auth/unlock", monitor, {{"password", kUserPw}}).status, 200);
  EXPECT_EQ(call("GET", "/api/v1/cameras", monitor).status, 200);
  // 수동 잠금
  EXPECT_EQ(call("POST", "/api/v1/auth/lock", monitor).status, 200);
  EXPECT_EQ(call("GET", "/api/v1/me", monitor).status, 423);
}

TEST_F(ApiTest, PasswordResetForcesChangeBeforeOtherRequests) {
  auto kim = call("POST", "/api/v1/users", admin_, {{"username", "kim"}, {"password", kUserPw}, {"roles", {"role-operator"}},
                                                    {"must_change_password", true}});
  ASSERT_EQ(kim.status, 201) << kim.body.dump();
  EXPECT_FALSE(kim.body["must_change_password"]);  // 본문 값을 믿지 않는다
  const auto id = kim.body["id"].get<std::string>();
  const std::string temp = "Tq7!mZr4#k";
  EXPECT_EQ(call("POST", "/api/v1/users/" + id + "/password-reset", admin_, {{"password", temp}}).status, 400);  // 사유
  EXPECT_EQ(call("POST", "/api/v1/users/" + id + "/password-reset", admin_, {{"password", "kim12345!X"}, {"reason", "분실"}})
                .code(),
            "weak_password");
  ASSERT_EQ(call("POST", "/api/v1/users/" + id + "/password-reset", admin_, {{"password", temp}, {"reason", "분실"}}).status,
            200);
  auto r = call("POST", "/api/v1/auth/login", {}, {{"user", "kim"}, {"password", temp}});
  ASSERT_EQ(r.status, 200);
  EXPECT_TRUE(r.body["must_change_password"]);
  const auto token = r.body["token"].get<std::string>();
  auto blocked = call("GET", "/api/v1/cameras", token);
  EXPECT_EQ(blocked.status, 403);
  EXPECT_EQ(blocked.code(), "password_change_required");
  EXPECT_EQ(call("GET", "/api/v1/me", token).status, 200);
  ASSERT_EQ(call("POST", "/api/v1/auth/password", token, {{"old_password", temp}, {"new_password", "Bv8@nWq3$x"}}).status,
            200);
  EXPECT_EQ(call("GET", "/api/v1/cameras", token).status, 200);
}

TEST_F(ApiTest, SeparationOfDutiesAndGrantCeiling) {
  auto sec = call("POST", "/api/v1/users", admin_, {{"username", "sec1"}, {"password", kUserPw}, {"roles", {"role-secadmin"}}});
  ASSERT_EQ(sec.status, 201) << sec.body.dump();
  const auto sec_id = sec.body["id"].get<std::string>();
  const auto sec_token = login("sec1", kUserPw);
  ASSERT_FALSE(sec_token.empty());
  // 보안관리자가 자기에게 시스템관리자 → 403, 시스템관리자 계정 새로 만들기 → 403
  auto self = call("PUT", "/api/v1/users/" + sec_id, sec_token, {{"roles", {"role-secadmin", "role-sysadmin"}}});
  EXPECT_EQ(self.status, 403);
  EXPECT_EQ(self.code(), "self_change");
  auto exceed = call("POST", "/api/v1/users", sec_token, {{"username", "root2"}, {"password", kUserPw}, {"roles", {"role-sysadmin"}}});
  EXPECT_EQ(exceed.status, 403);
  EXPECT_EQ(exceed.code(), "grant_exceeds_actor");
  // 기본 프로파일 PUT → 409, 감사 조회 + 사용자 관리 프로파일 → 409
  EXPECT_EQ(call("PUT", "/api/v1/roles/role-monitor", admin_, {{"name", "x"}}).code(), "builtin");
  auto sod = call("POST", "/api/v1/roles", admin_, {{"name", "감사+관리"}, {"global", {"audit.view", "user.manage"}}});
  EXPECT_EQ(sod.status, 409);
  EXPECT_EQ(sod.code(), "sod_conflict");
  // 시스템관리자는 감사를 못 보고 감사자는 본다(감사자 할당은 부여 상한의 예외).
  EXPECT_EQ(call("GET", "/api/v1/audit", admin_).status, 403);
  auto aud = call("POST", "/api/v1/users", admin_, {{"username", "aud1"}, {"password", kUserPw}, {"roles", {"role-auditor"}}});
  ASSERT_EQ(aud.status, 201) << aud.body.dump();
  const auto aud_token = login("aud1", kUserPw);
  EXPECT_EQ(call("GET", "/api/v1/audit", aud_token).status, 200);
  // 마지막 감사자는 비활성 · 삭제 · 해제할 수 없다.
  const auto aud_id = aud.body["id"].get<std::string>();
  auto last = call("PUT", "/api/v1/users/" + aud_id, admin_, {{"enabled", false}});
  EXPECT_EQ(last.status, 409);
  EXPECT_EQ(last.code(), "last_holder");
  EXPECT_EQ(call("DELETE", "/api/v1/users/" + aud_id, admin_).code(), "last_holder");
  // 위반 시도는 perm.denied 로 남는다.
  auto denied = call("GET", "/api/v1/audit?action=perm.denied", aud_token);
  ASSERT_EQ(denied.status, 200);
  EXPECT_GE(denied.body.size(), 5u) << denied.body.dump();
}

TEST_F(ApiTest, ManagementTerminalsAndSecurityPolicy) {
  auto cidr = call("PUT", "/api/v1/system/mgmt-terminals", admin_, json::array({{{"ip", "10.0.0.0/24"}}}));
  EXPECT_EQ(cidr.status, 400);
  EXPECT_EQ(cidr.code(), "single_host_only");
  auto self = call("PUT", "/api/v1/system/mgmt-terminals", admin_, json::array({{{"ip", "10.0.0.5"}}}));
  EXPECT_EQ(self.status, 409);
  EXPECT_EQ(self.code(), "self_lockout");
  auto put = call("PUT", "/api/v1/system/mgmt-terminals", admin_,
                  json::array({{{"ip", "127.0.0.1"}}, {{"ip", "10.0.0.5"}, {"label", "관제실"}, {"kind", "admin"}}}));
  ASSERT_EQ(put.status, 200) << put.body.dump();
  EXPECT_EQ(call("GET", "/api/v1/system/mgmt-terminals", admin_).body.size(), 2u);

  // 목록이 비면 관리 권한 계정은 로그인하지 못하고(거부는 감사에 남는다), 관제요원은 들어온다.
  auto monitor = userWithRoles("monitor1", {"role-monitor"});
  auth_->setMgmtTerminals({});
  auto r = call("POST", "/api/v1/auth/login", {}, {{"user", "admin"}, {"password", kAdminPw}});
  EXPECT_EQ(r.status, 401);
  EXPECT_EQ(r.code(), "login_failed");
  EXPECT_FALSE(login("monitor1", kUserPw).empty());
  bool recorded = false;
  for (const auto& row : audit_->list(0, 0, "admin", "auth.login", 100))
    recorded = recorded || (row["detail"].is_string() && row["detail"].get<std::string>().find("mgmt_ip") != std::string::npos);
  EXPECT_TRUE(recorded);

  // 보안 정책 — 범위 밖은 400, 바꾼 키는 policy.change 로 남는다. 동시 세션 정책을 켜면 두 번째 로그인은 409.
  EXPECT_EQ(call("GET", "/api/v1/system/security-policy", admin_).body["mgmt_idle_s"], 600);
  EXPECT_EQ(call("PUT", "/api/v1/system/security-policy", admin_, {{"work_idle_s", 5}}).status, 400);
  ASSERT_EQ(call("PUT", "/api/v1/system/security-policy", admin_, {{"single_session", true}}).status, 200);
  EXPECT_EQ(audit_->list(0, 0, "admin", "policy.change", 10).size(), 1u);
  auto second = call("POST", "/api/v1/auth/login", {}, {{"user", "monitor1"}, {"password", kUserPw}});
  EXPECT_EQ(second.status, 409);
  EXPECT_EQ(second.code(), "session_exists");
  auto forced = call("POST", "/api/v1/auth/login", {}, {{"user", "monitor1"}, {"password", kUserPw}, {"force", true}});
  EXPECT_EQ(forced.status, 200);
  EXPECT_EQ(call("GET", "/api/v1/me", monitor).status, 401);  // 끊긴 세션
}

// IP 하나의 동시 TLS 연결 상한(시험은 2). 넘는 핸드셰이크는 거절되고, 하나를 닫으면 다시 받는다.
TEST(ApiServerTls, LimitsConcurrentConnectionsPerIp) {
  ASSERT_EQ(kc_init(), KC_OK);
  nvr::test::TempDir dir;
  auto db = db::Database::open(dir.path() / "nvr.db");
  auth::AuthService auth(*db, auth::AuthOptions{1000});
  // 자체 서명 인증서 하나를 서버 인증서이자 클라이언트가 믿는 CA 로 쓴다(이 시험은 키를 디스크에 두지 않는다).
  struct NoWrap : nvr::tls::IKeyWrap {
    std::vector<uint8_t> wrap(std::span<const uint8_t> p) override { return {p.begin(), p.end()}; }
    kcrypto::SecretBytes unwrap(std::span<const uint8_t> w) override { return {w.data(), w.size()}; }
  } no_wrap;
  auto bundle = nvr::tls::CertStore(dir.path() / "tls", no_wrap).selfSign({"localhost", {"127.0.0.1"}}, 1);
  nvr::tls::TlsConfig sc;
  sc.cert_pem = bundle.chain_pem;
  sc.key_pem = std::move(bundle.key_pem);
  api::ApiLimits limits;
  limits.connections_per_ip = 2;
  api::ApiServer api(auth, nvr::tls::TlsProvider::create(sc), limits);
  ASSERT_TRUE(api.start("127.0.0.1", nvr::test::allocatePort()));

  nvr::tls::TlsConfig tc;
  tc.ca_pem = bundle.chain_pem;
  auto client = nvr::tls::TlsProvider::create(tc);
  asio::io_context io;
  using Stream = asio::ssl::stream<asio::ip::tcp::socket>;
  auto connect = [&]() -> std::unique_ptr<Stream> {
    auto s = std::make_unique<Stream>(io, client->asioClientContext());
    asio::error_code ec;
    s->next_layer().connect({asio::ip::make_address("127.0.0.1"), api.port()}, ec);
    if (!ec) s->handshake(asio::ssl::stream_base::client, ec);
    return ec ? nullptr : std::move(s);
  };
  auto a = connect(), b = connect();
  ASSERT_TRUE(a && b);
  EXPECT_FALSE(connect());
  a.reset();  // 서버는 다음 요청을 기다리다 연결이 끊긴 것을 보고 SSL 을 해제한다
  EXPECT_TRUE(nvr::test::waitUntil([&] { return connect() != nullptr; }, std::chrono::seconds(30)));
}

}  // namespace

// 결정 N(R8.6): 조작 잠금(관제석)은 라이브 관제를 유지한다 — 그리드의 라이브 묶음 발급(POST /media-endpoints {mode:"live"})은
// 받고, 재생 묶음 · 다른 쓰기는 423 으로 막는다.
TEST_F(ApiTest, OperationLockAllowsLiveMediaEndpointsOnly) {
  auto pol = auth_->policy();
  pol.lock_mode = "operation";
  auth_->setPolicy(pol);
  auto monitor = userWithRoles("monitor2", {"role-monitor"});
  ASSERT_FALSE(monitor.empty());
  ASSERT_EQ(call("POST", "/api/v1/auth/lock", monitor).status, 200);
  EXPECT_NE(call("POST", "/api/v1/media-endpoints", monitor, {{"mode", "live"}, {"cameras", json::array()}}).status, 423);
  auto pb = call("POST", "/api/v1/media-endpoints", monitor,
                 {{"mode", "playback"}, {"cameras", json::array()}, {"from_us", 0}, {"to_us", 1}});
  EXPECT_EQ(pb.status, 423);
  EXPECT_EQ(pb.code(), "session_locked");
  EXPECT_EQ(call("POST", "/api/v1/media-endpoints", monitor, json::object()).status, 423);
}

// H3-1 세션 재개(PRD R7.7 · R12): 로그인이 resume_secret 을 주고, POST /auth/resume {token, resume_secret} 은 같은 세션을
// 이어 새 토큰 · 새 resume_secret 을 준다(옛 토큰 · 옛 secret 은 못 씀). 응답은 로그인과 같은 모양 · 감사 auth.resume.
TEST_F(ApiTest, ResumeContinuesSameSessionWithNewTokenAndSecret) {
  auto lr = call("POST", "/api/v1/auth/login", {}, {{"user", "admin"}, {"password", kAdminPw}});
  ASSERT_EQ(lr.status, 200);
  const std::string token = lr.body["token"], secret = lr.body.value("resume_secret", "");
  ASSERT_EQ(secret.size(), 64u);
  EXPECT_TRUE(db_->query("SELECT resume_hash FROM sessions WHERE resume_hash = ?", {secret}).empty());  // 해시만 남는다
  const auto sid = db_->query("SELECT session_id FROM sessions WHERE token_hash = ?", {auth::AuthService::tokenHash(token)});
  ASSERT_EQ(sid.size(), 1u);
  const auto n = db_->query("SELECT COUNT(*) AS n FROM sessions")[0]["n"];
  auto r = call("POST", "/api/v1/auth/resume", {}, {{"token", token}, {"resume_secret", secret}});
  ASSERT_EQ(r.status, 200) << r.body.dump();
  const std::string token2 = r.body["token"], secret2 = r.body.value("resume_secret", "");
  EXPECT_NE(token2, token);
  EXPECT_EQ(secret2.size(), 64u);
  EXPECT_NE(secret2, secret);
  EXPECT_EQ(r.body["user"]["username"], "admin");
  EXPECT_TRUE(r.body.contains("permissions") && r.body.contains("session") && r.body.contains("cluster"));
  EXPECT_EQ(db_->query("SELECT COUNT(*) AS n FROM sessions")[0]["n"], n);  // 같은 세션 — 늘지 않는다
  EXPECT_EQ(db_->query("SELECT session_id FROM sessions WHERE token_hash = ?", {auth::AuthService::tokenHash(token2)})[0]["session_id"],
            sid[0]["session_id"]);
  EXPECT_EQ(call("GET", "/api/v1/me", token).status, 401);
  EXPECT_EQ(call("GET", "/api/v1/me", token2).status, 200);
  EXPECT_EQ(audit_->list(0, 0, "admin", "auth.resume", 10).size(), 1u);
  // 옛 토큰 · 옛 secret 으로는 다시 못 잇는다
  auto again = call("POST", "/api/v1/auth/resume", {}, {{"token", token}, {"resume_secret", secret}});
  EXPECT_EQ(again.status, 401);
  EXPECT_EQ(again.code(), "reauth_required");
}

// 재개 실패는 401 reauth_required{reason}: 모르는 토큰 · 틀린 secret → session_unknown, 끝낸(로그아웃) 세션 · 절대 만료 →
// session_revoked. 활성이 아닌 노드는 503 not_active(세션은 Active 에서만 잇는다).
TEST_F(ApiTest, ResumeRejectsUnknownRevokedExpiredAndStandby) {
  auto reason = [&](const std::string& token, const std::string& secret) {
    auto r = call("POST", "/api/v1/auth/resume", {}, {{"token", token}, {"resume_secret", secret}});
    EXPECT_EQ(r.status, 401) << r.body.dump();
    EXPECT_EQ(r.code(), "reauth_required");
    return r.body["error"].value("details", json::object()).value("reason", "");
  };
  auto fresh = [&] {
    auto lr = call("POST", "/api/v1/auth/login", {}, {{"user", "admin"}, {"password", kAdminPw}});
    return std::pair<std::string, std::string>{lr.body["token"], lr.body.value("resume_secret", "")};
  };
  EXPECT_EQ(reason(std::string(64, 'a'), std::string(64, 'b')), "session_unknown");
  const auto [t1, s1] = fresh();
  EXPECT_EQ(reason(t1, std::string(64, 'b')), "session_unknown");
  EXPECT_EQ(call("POST", "/api/v1/auth/logout", t1).status, 200);
  EXPECT_EQ(reason(t1, s1), "session_revoked");
  const auto [t2, s2] = fresh();
  clock_ += int64_t{48} * 3600 * 1000000;  // 절대 만료(기본 12시간)를 넘김
  EXPECT_EQ(reason(t2, s2), "session_revoked");
  clock_ -= int64_t{48} * 3600 * 1000000;
  const auto [t3, s3] = fresh();
  api_->setWriteGuard([] { return false; });
  auto standby = call("POST", "/api/v1/auth/resume", {}, {{"token", t3}, {"resume_secret", s3}});
  EXPECT_EQ(standby.status, 503);
  EXPECT_EQ(standby.code(), "not_active");
  EXPECT_GE(audit_->list(0, 0, "", "auth.resume", 20).size(), 4u);  // 거절도 감사(denied)
}

// 잠긴 세션은 잠긴 채 잇고(재개로 잠금을 못 푼다), 같은 세션이라 동시 세션 수(single_session)에 다시 세지 않는다.
// 유휴는 재개 시각부터 — 승격한 노드처럼 그 세션의 session_activity(노드 로컬)가 없어도(5c2c MINOR ②).
TEST_F(ApiTest, ResumeKeepsLockSkipsSessionLimitAndIdleStartsAtResume) {
  ASSERT_EQ(call("PUT", "/api/v1/system/security-policy", admin_, {{"single_session", true}}).status, 200);
  ASSERT_FALSE(userWithRoles("monitor1", {"role-monitor"}).empty());  // 위 로그인은 버리고 resume_secret 을 받는 로그인으로
  auto lr = call("POST", "/api/v1/auth/login", {}, {{"user", "monitor1"}, {"password", kUserPw}, {"force", true}});
  ASSERT_EQ(lr.status, 200);
  std::string token = lr.body["token"], secret = lr.body["resume_secret"];
  ASSERT_EQ(call("POST", "/api/v1/auth/lock", token).status, 200);
  auto r = call("POST", "/api/v1/auth/resume", {}, {{"token", token}, {"resume_secret", secret}});
  ASSERT_EQ(r.status, 200) << r.body.dump();  // session_exists 가 아니다
  token = r.body["token"];
  secret = r.body["resume_secret"];
  EXPECT_EQ(call("GET", "/api/v1/me", token).status, 423);  // 잠긴 채
  ASSERT_EQ(call("POST", "/api/v1/auth/unlock", token, {{"password", kUserPw}}).status, 200);
  // 승격한 노드 — 이 세션의 노드 로컬 활동 기록이 없다. 로그인 뒤 오래 지나 재개해도 유휴는 재개 시각부터 센다.
  db_->exec("DELETE FROM session_activity");
  clock_ += 30 * kMinUs;
  r = call("POST", "/api/v1/auth/resume", {}, {{"token", token}, {"resume_secret", secret}});
  ASSERT_EQ(r.status, 200) << r.body.dump();
  token = r.body["token"];
  clock_ += 9 * kMinUs;
  EXPECT_EQ(call("GET", "/api/v1/me", token).status, 200);  // 업무 유휴 10분 안
  clock_ += 2 * kMinUs;
  EXPECT_EQ(call("GET", "/api/v1/me", token).status, 423);
}

// 로그인 · 재개 응답의 session.absolute_until_us = 세션 절대 만료 시각(µs) — 재개로 늘지 않는다(ui S14-08 「이 PC 연결」 의
// 재개 자격 남은 시간).
TEST_F(ApiTest, LoginAndResumeCarrySessionAbsoluteUntil) {
  auto lr = call("POST", "/api/v1/auth/login", {}, {{"user", "admin"}, {"password", kAdminPw}});
  ASSERT_EQ(lr.status, 200);
  const auto row = db_->query("SELECT absolute_until_us FROM sessions WHERE token_hash = ?",
                              {auth::AuthService::tokenHash(lr.body["token"].get<std::string>())});
  ASSERT_EQ(row.size(), 1u);
  const int64_t until = row[0]["absolute_until_us"].get<int64_t>();
  EXPECT_GT(until, clock_.load());
  EXPECT_EQ(lr.body["session"]["absolute_until_us"], until);
  clock_ += 5 * kMinUs;
  auto r = call("POST", "/api/v1/auth/resume", {}, {{"token", lr.body["token"]}, {"resume_secret", lr.body["resume_secret"]}});
  ASSERT_EQ(r.status, 200) << r.body.dump();
  EXPECT_EQ(r.body["session"]["absolute_until_us"], until);  // 같은 세션 — 늘지 않는다
}
