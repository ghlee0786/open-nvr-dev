// SSE GET /api/v1/events/stream(PRD R12.4 · R8.6) — 권한 필터 · Last-Event-ID 이어 받기 · reset · 화면 잠금 요약 ·
// keepalive · 사용자당 4 연결 · perm_changed/session 범위. 기다림은 모두 조건 대기다(수신 순서 · 수신 시각 차로 판정).
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>

#include "api/alarms.h"
#include "api/api_server.h"
#include "api/core_routes.h"
#include "api/sse_events.h"
#include "api/sse_hub.h"
#include "nvrcore/time.h"
#include "support/test_support.h"

using namespace nvr::server;
using namespace std::chrono_literals;
using nlohmann::json;
namespace perm = nvr::perm;

namespace {

constexpr const char* kAdminPw = "Adm1n!pass";
constexpr const char* kUserPw = "User1!pass";
constexpr auto kKeepalive = 100ms;
constexpr int64_t kSecUs = 1'000'000;

struct SseEvent {
  uint64_t id = 0;
  std::string type;  // "" 이면 주석 줄(keepalive)
  json data;
  std::chrono::steady_clock::time_point at;
};

// 스트림 하나를 별도 스레드에서 읽는다. stop 하면 다음 조각(keepalive 주기 안에 온다)에서 끊는다.
class SseClient {
 public:
  SseClient(uint16_t port, const std::string& token, std::optional<uint64_t> last_id = std::nullopt) {
    thread_ = std::thread([this, port, token, last_id] {
      httplib::Client cli("127.0.0.1", port);
      cli.set_connection_timeout(5);
      cli.set_read_timeout(30);
      httplib::Headers h{{"Authorization", "Bearer " + token}};
      if (last_id) h.emplace("Last-Event-ID", std::to_string(*last_id));
      cli.Get(
          "/api/v1/events/stream", h,
          [this](const httplib::Response& r) {
            status_ = r.status;
            return r.status == 200;
          },
          [this](const char* d, size_t n) {
            feed(std::string_view(d, n));
            return !stop_;
          });
      done_ = true;
    });
  }
  ~SseClient() { stop(); }

  void stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
  }
  int status() const { return status_; }
  bool done() const { return done_; }
  std::vector<SseEvent> events() {
    std::lock_guard lk(mu_);
    return events_;
  }
  // 주석 줄을 뺀 이벤트
  std::vector<SseEvent> typed() {
    std::vector<SseEvent> out;
    for (auto& e : events())
      if (!e.type.empty()) out.push_back(std::move(e));
    return out;
  }
  bool connected() {
    std::lock_guard lk(mu_);
    return !events_.empty();
  }
  // 그 type 의 이벤트가 오면(pred 도 맞으면) 그것을 돌려준다
  std::optional<SseEvent> waitFor(const std::string& type, std::function<bool(const SseEvent&)> pred = {}) {
    std::optional<SseEvent> found;
    nvr::test::waitUntil([&] {
      for (auto& e : typed())
        if (e.type == type && (!pred || pred(e))) {
          found = e;
          return true;
        }
      return false;
    });
    return found;
  }
  std::string raw() {
    std::lock_guard lk(mu_);
    return raw_;
  }

 private:
  void feed(std::string_view chunk) {
    std::lock_guard lk(mu_);
    raw_ += chunk;
    buf_ += chunk;
    for (size_t end; (end = buf_.find("\n\n")) != std::string::npos; buf_.erase(0, end + 2)) {
      SseEvent ev;
      ev.at = std::chrono::steady_clock::now();
      size_t pos = 0;
      const std::string block = buf_.substr(0, end);
      while (pos <= block.size()) {
        size_t nl = block.find('\n', pos);
        if (nl == std::string::npos) nl = block.size();
        const std::string line = block.substr(pos, nl - pos);
        if (line.rfind("id: ", 0) == 0) ev.id = std::stoull(line.substr(4));
        if (line.rfind("event: ", 0) == 0) ev.type = line.substr(7);
        if (line.rfind("data: ", 0) == 0) ev.data = json::parse(line.substr(6));
        pos = nl + 1;
      }
      events_.push_back(std::move(ev));
    }
  }

  std::mutex mu_;
  std::string buf_, raw_;
  std::vector<SseEvent> events_;
  std::atomic<int> status_{0};
  std::atomic<bool> stop_{false}, done_{false};
  std::thread thread_;
};

struct Reply {
  int status = 0;
  json body;
  std::string code() const { return body.is_object() && body.contains("error") ? body["error"].value("code", "") : ""; }
};

struct User {
  std::string id, token;
};

class SseTest : public ::testing::Test {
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
    hub_ = std::make_unique<api::SseHub>(*db_, *auth_, *perms_,
                                         api::SseOptions{kKeepalive, [this] { return clock_.load(); }});
    api_ = std::make_unique<api::ApiServer>(*auth_);
    ctx_.db = db_.get();
    ctx_.auth = auth_.get();
    ctx_.perms = perms_.get();
    ctx_.audit = audit_.get();
    ctx_.sse = hub_.get();
    api::registerCoreRoutes(*api_, ctx_);
    ASSERT_TRUE(api_->start("127.0.0.1", nvr::test::allocatePort()));
    admin_ = login("admin", kAdminPw);
    ASSERT_FALSE(admin_.empty());
  }
  void TearDown() override {
    clients_.clear();
    if (hub_) hub_->stop();
    if (api_) api_->stop();
  }

  Reply call(const std::string& method, const std::string& path, const std::string& token = {},
             const json& body = nullptr) {
    httplib::Client cli("127.0.0.1", api_->port());
    cli.set_connection_timeout(5);
    cli.set_read_timeout(15);
    httplib::Headers headers;
    if (!token.empty()) headers.emplace("Authorization", "Bearer " + token);
    const std::string payload = body.is_null() ? "" : body.dump();
    httplib::Result r = method == "GET"    ? cli.Get(path, headers)
                        : method == "PUT"  ? cli.Put(path, headers, payload, "application/json")
                                           : cli.Post(path, headers, payload, "application/json");
    Reply out;
    if (!r) return out;
    out.status = r->status;
    out.body = json::parse(r->body, nullptr, false);
    return out;
  }
  std::string login(const std::string& user, const std::string& pw, bool force = false) {
    auto r = call("POST", "/api/v1/auth/login", {}, {{"user", user}, {"password", pw}, {"force", force}});
    return r.status == 200 ? r.body.value("token", "") : "";
  }
  std::string createCamera(const std::string& name) {
    auto r = call("POST", "/api/v1/cameras", admin_, {{"name", name}, {"host", "10.0.0.1"}});
    EXPECT_EQ(r.status, 201) << r.body.dump();
    return r.body.value("id", "");
  }
  // 그 카메라들에만 LIVE · EVENT 를 주는 프로파일을 가진 업무 사용자
  User userFor(const std::string& name, const std::vector<std::string>& cameras, std::string* role_id = nullptr) {
    json rules = json::array();
    for (const auto& c : cameras)
      rules.push_back({{"scope", "camera"}, {"target", c}, {"allow", perm::LIVE | perm::EVENT}, {"deny", 0}});
    auto role = call("POST", "/api/v1/roles", admin_, {{"name", name + "-role"}, {"camera_rules", rules}});
    EXPECT_EQ(role.status, 201) << role.body.dump();
    if (role_id) *role_id = role.body.value("id", "");
    auto u = call("POST", "/api/v1/users", admin_,
                  {{"username", name}, {"password", kUserPw}, {"roles", {role.body.value("id", "")}}});
    EXPECT_EQ(u.status, 201) << u.body.dump();
    return {u.body.value("id", ""), login(name, kUserPw)};
  }
  // 연결하고 첫 조각(곧바로 오는 주석 줄)을 받을 때까지 기다린다 — 그 뒤에 낸 이벤트는 이 연결에 반드시 간다.
  SseClient& connect(const std::string& token, std::optional<uint64_t> last_id = std::nullopt) {
    clients_.push_back(std::make_unique<SseClient>(api_->port(), token, last_id));
    auto& c = *clients_.back();
    EXPECT_TRUE(nvr::test::waitUntil([&] { return c.connected() || c.done(); }));
    EXPECT_EQ(c.status(), 200);
    return c;
  }
  // 범위 없는 표지 이벤트 — 받은 쪽은 그 앞의 이벤트를 모두 받았다(순서대로 오므로).
  uint64_t marker(const std::string& name) { return hub_->publish("config_changed", {{"table", "marker"}, {"id", name}}); }
  static bool sawMarker(SseClient& c, uint64_t id) {
    return c.waitFor("config_changed", [&](const SseEvent& e) { return e.id == id; }).has_value();
  }
  static std::vector<SseEvent> before(SseClient& c, uint64_t id) {
    std::vector<SseEvent> out;
    for (auto& e : c.typed())
      if (e.id < id) out.push_back(e);
    return out;
  }
  static api::SseScope cam(const std::string& id) { return {id, std::nullopt, std::nullopt}; }

  std::atomic<int64_t> clock_{nvr::nowUs()};
  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::AuthService> auth_;
  std::unique_ptr<auth::PermissionEvaluator> perms_;
  std::unique_ptr<auth::AuditLog> audit_;
  std::unique_ptr<auth::AuditLog> cap_log_;  // hub_ 보다 먼저 선언 — 허브 소멸자가 건 알림을 풀 때 아직 살아 있다
  std::unique_ptr<api::SseHub> hub_;  // api_ 보다 먼저 — 스트림 스레드가 api_->stop 까지 허브를 쓴다
  std::unique_ptr<api::ApiServer> api_;
  api::RouteContext ctx_;
  std::string admin_;
  std::vector<std::unique_ptr<SseClient>> clients_;
};

TEST_F(SseTest, RequiresLogin) {
  EXPECT_EQ(call("GET", "/api/v1/events/stream").status, 401);
  EXPECT_EQ(call("GET", "/api/v1/events/stream", "bad-token").code(), "unauthorized");
  // 모르는 토큰은 재사용 시도로 남는다(토큰 없음은 아니다).
  EXPECT_EQ(audit_->list(0, 0, "", "auth.token_reuse", 10).size(), 1u);
}

// 계정 잠금 즉시 통보(34장 2.2.2): security_alert 는 user.manage · system.config 를 가진 관리 세션에만, 잠긴 계정이 관리
// 권한 계정이면 critical.
TEST_F(SseTest, AccountLockoutAlertsOnlyManagementSessions) {
  auto u = userFor("watcher", {});
  ASSERT_FALSE(u.token.empty());
  auto other = userFor("bystander", {});
  ASSERT_FALSE(other.token.empty());
  ASSERT_EQ(call("POST", "/api/v1/users", admin_, {{"username", "mgr1"}, {"password", kUserPw}, {"roles", {"role-sysadmin"}}})
                .status,
            201);
  auto& admin = connect(admin_);
  auto& user = connect(other.token);

  for (int i = 0; i < 5; ++i) EXPECT_EQ(call("POST", "/api/v1/auth/login", {}, {{"user", "watcher"}, {"password", "wrong"}}).status, 401);
  auto alert = admin.waitFor("security_alert");
  ASSERT_TRUE(alert) << admin.raw();
  EXPECT_EQ(alert->data["kind"], "account_locked");
  EXPECT_EQ(alert->data["user"], "watcher");
  EXPECT_EQ(alert->data["ip"], "127.0.0.1");
  EXPECT_GT(alert->data["ts_us"].get<int64_t>(), 0);
  EXPECT_EQ(alert->data["severity"], "warning");

  for (int i = 0; i < 5; ++i) call("POST", "/api/v1/auth/login", {}, {{"user", "mgr1"}, {"password", "wrong"}});
  auto critical = admin.waitFor("security_alert", [](const SseEvent& e) { return e.data["user"] == "mgr1"; });
  ASSERT_TRUE(critical) << admin.raw();
  EXPECT_EQ(critical->data["severity"], "critical");

  // 관리 권한이 없는 세션은 받지 못한다.
  const auto m = marker("after-lock");
  ASSERT_TRUE(sawMarker(user, m));
  for (const auto& e : before(user, m)) EXPECT_NE(e.type, "security_alert") << e.data.dump();
}

TEST_F(SseTest, CameraEventsOnlyReachPermittedConnections) {
  const auto cam_a = createCamera("정문");
  const auto cam_b = createCamera("후문");
  auto u = userFor("watcher", {cam_a});
  auto& user = connect(u.token);
  auto& admin = connect(admin_);

  hub_->publish("event", {{"id", "e1"}, {"camera_id", cam_b}, {"type", "motion"}, {"severity", 2}}, cam(cam_b));
  hub_->publish("camera_state", {{"camera", cam_b}, {"state", "offline"}}, cam(cam_b));
  const auto a = hub_->publish("event", {{"id", "e2"}, {"camera_id", cam_a}, {"type", "motion"}, {"severity", 2}},
                               cam(cam_a));
  ASSERT_TRUE(user.waitFor("event", [&](const SseEvent& e) { return e.id == a; }));
  for (const auto& e : user.typed()) EXPECT_NE(e.data.dump().find(cam_a), std::string::npos) << e.data.dump();
  EXPECT_EQ(user.raw().find(cam_b), std::string::npos);
  // 관리자(모든 카메라)는 셋 다 받는다 — 거름이 빈 판정이 아님을 확인
  ASSERT_TRUE(admin.waitFor("event", [&](const SseEvent& e) { return e.id == a; }));
  EXPECT_EQ(admin.typed().size(), 3u);
}

TEST_F(SseTest, ResumeWithLastEventIdDeliversMissedEventsInOrder) {
  auto& first = connect(admin_);
  std::vector<uint64_t> ids;
  for (int i = 0; i < 3; ++i) ids.push_back(marker("a" + std::to_string(i)));
  ASSERT_TRUE(sawMarker(first, ids.back()));
  first.stop();
  for (int i = 0; i < 3; ++i) ids.push_back(marker("b" + std::to_string(i)));

  auto& again = connect(admin_, ids[2]);
  ids.push_back(marker("live"));
  ASSERT_TRUE(sawMarker(again, ids.back()));
  std::vector<uint64_t> got;
  for (const auto& e : again.typed()) {
    EXPECT_NE(e.type, "reset");
    got.push_back(e.id);
  }
  EXPECT_EQ(got, std::vector<uint64_t>(ids.begin() + 3, ids.end()));
}

TEST_F(SseTest, StaleLastEventIdGetsReset) {
  auto& first = connect(admin_);
  const auto id = marker("old");
  ASSERT_TRUE(sawMarker(first, id));
  first.stop();

  // 61초 뒤 — 링(60초)에 없다
  clock_ += 61 * kSecUs;
  auto& late = connect(admin_, id);
  auto r = late.waitFor("reset");
  ASSERT_TRUE(r);
  const auto next = marker("after");
  ASSERT_TRUE(sawMarker(late, next));
  EXPECT_EQ(late.typed().front().type, "reset");
  EXPECT_EQ(late.typed().size(), 2u);  // reset 뒤에는 새 이벤트만

  // 1,000건을 넘어 밀려난 경우도 reset
  late.stop();
  const auto keep = marker("keep");
  for (size_t i = 0; i < api::SseHub::kRingMax; ++i) marker("fill");
  auto& overflow = connect(admin_, keep);
  ASSERT_TRUE(overflow.waitFor("reset"));
  EXPECT_EQ(overflow.typed().front().type, "reset");

  // 링 안의 id 는 61초가 지나기 전이면 이어 준다(시계 경계 확인)
  overflow.stop();
  const auto recent = marker("recent");
  clock_ += 59 * kSecUs;
  marker("tail");
  auto& ok = connect(admin_, recent);
  ASSERT_TRUE(ok.waitFor("config_changed"));
  EXPECT_NE(ok.typed().front().type, "reset");
}

TEST_F(SseTest, ScreenLockedSessionGetsOnlyAlarmSummary) {
  const auto cam_a = createCamera("정문카메라");
  auto u = userFor("guard", {cam_a});
  auto& s = connect(u.token);

  ASSERT_EQ(call("POST", "/api/v1/auth/lock", u.token).status, 200);
  ASSERT_TRUE(s.waitFor("session", [](const SseEvent& e) { return e.data["state"] == "locked"; }));
  ASSERT_TRUE(s.waitFor("alarm_summary", [](const SseEvent& e) { return e.data["count"] == 0; }));

  hub_->publish("camera_state", {{"camera", cam_a}, {"state", "offline"}}, cam(cam_a));
  hub_->publish("event", {{"id", "e1"}, {"camera_id", cam_a}, {"camera_name", "정문카메라"}, {"severity", 3}},
                cam(cam_a));
  hub_->publish("event", {{"id", "e2"}, {"camera_id", cam_a}, {"camera_name", "정문카메라"}, {"severity", 1}},
                cam(cam_a));
  auto sum = s.waitFor("alarm_summary", [](const SseEvent& e) { return e.data["count"] == 2; });
  ASSERT_TRUE(sum);
  EXPECT_EQ(sum->data, json({{"count", 2}, {"max_severity", 3}}));
  EXPECT_EQ(s.raw().find(cam_a), std::string::npos);
  EXPECT_EQ(s.raw().find("정문카메라"), std::string::npos);
  for (const auto& e : s.typed()) EXPECT_TRUE(e.type == "session" || e.type == "alarm_summary") << e.type;

  // 잠긴 채로 새로 붙어도(REST 는 423) 요약만 받는다
  auto& again = connect(u.token);
  auto first = again.waitFor("alarm_summary");
  ASSERT_TRUE(first);
  EXPECT_EQ(first->data, json({{"count", 2}, {"max_severity", 3}}));

  // 풀리면 session{unlocked} 뒤 reset(걸러 낸 것을 다시 읽게) → 다시 전체
  ASSERT_EQ(call("POST", "/api/v1/auth/unlock", u.token, {{"password", kUserPw}}).status, 200);
  ASSERT_TRUE(s.waitFor("reset"));
  const auto live = hub_->publish("event", {{"id", "e3"}, {"camera_id", cam_a}, {"severity", 1}}, cam(cam_a));
  ASSERT_TRUE(s.waitFor("event", [&](const SseEvent& e) { return e.id == live; }));
  auto all = s.typed();
  ASSERT_GE(all.size(), 3u);
  EXPECT_EQ(all[all.size() - 3].type, "session");
  EXPECT_EQ(all[all.size() - 3].data["state"], "unlocked");
  EXPECT_EQ(all[all.size() - 2].type, "reset");
}

TEST_F(SseTest, KeepaliveCommentsArriveAtInjectedInterval) {
  auto& s = connect(admin_);
  ASSERT_TRUE(nvr::test::waitUntil([&] { return s.events().size() >= 5; }));
  auto ev = s.events();
  for (size_t i = 0; i < ev.size(); ++i) EXPECT_TRUE(ev[i].type.empty());  // 모두 주석 줄
  EXPECT_NE(s.raw().find(": keepalive\n\n"), std::string::npos);
  // 첫 줄은 곧바로, 그 뒤는 주기마다 — 보낸 쪽 기한이 앞 쓰기 + 주기라 수신 간격이 주기보다 크게 짧을 수 없다.
  for (size_t i = 2; i < ev.size(); ++i) EXPECT_GE(ev[i].at - ev[i - 1].at, kKeepalive / 2);
}

TEST_F(SseTest, FifthConnectionPerUserIsRejected) {
  for (int i = 0; i < api::SseHub::kPerUser; ++i) connect(admin_);
  auto r = call("GET", "/api/v1/events/stream", admin_);
  EXPECT_EQ(r.status, 429);
  EXPECT_EQ(r.code(), "rate_limited");
  EXPECT_EQ(r.body["error"]["details"]["retry_after_s"], 2);
  // 다른 사용자는 따로 센다
  auto u = userFor("other", {});
  connect(u.token);
  // 하나를 닫으면 다시 붙을 수 있다(서버는 다음 keepalive 쓰기에서 빈자리를 안다)
  clients_.front()->stop();
  ASSERT_TRUE(nvr::test::waitUntil([&] {
    SseClient probe(api_->port(), admin_);
    nvr::test::waitUntil([&] { return probe.status() != 0 || probe.done(); });
    return probe.status() == 200;
  }));
}

TEST_F(SseTest, PermChangedAndSessionReachOnlyTheirUserAndSession) {
  const auto cam_a = createCamera("정문");
  std::string role;
  auto u = userFor("watcher", {cam_a}, &role);
  auto v = userFor("bystander", {cam_a});
  auto& us = connect(u.token);
  auto& vs = connect(v.token);
  auto& admin = connect(admin_);

  // 권한 쓰기(프로파일에서 cam_a 를 뺀다) → 그 사용자에게만 perm_changed, 그 뒤 cam_a 이벤트는 안 간다
  ASSERT_EQ(call("PUT", "/api/v1/roles/" + role, admin_, {{"camera_rules", json::array()}}).status, 200);
  auto pc = us.waitFor("perm_changed");
  ASSERT_TRUE(pc);
  EXPECT_EQ(pc->data["user"], u.id);
  hub_->publish("event", {{"id", "e1"}, {"camera_id", cam_a}, {"severity", 2}}, cam(cam_a));
  auto m1 = marker("m1");
  for (auto* c : {&us, &vs, &admin}) ASSERT_TRUE(sawMarker(*c, m1));
  for (const auto& e : before(us, m1)) EXPECT_NE(e.type, "event");
  ASSERT_TRUE(vs.waitFor("event"));  // 다른 사용자는 권한이 그대로라 받는다
  for (auto* c : {&vs, &admin})
    for (const auto& e : before(*c, m1)) EXPECT_NE(e.type, "perm_changed");

  // 잠금 · 로그아웃은 그 세션에만. 로그아웃하면 revoked 를 보내고 스트림을 닫는다.
  ASSERT_EQ(call("POST", "/api/v1/auth/lock", v.token).status, 200);
  ASSERT_TRUE(vs.waitFor("session", [](const SseEvent& e) { return e.data["state"] == "locked"; }));
  ASSERT_EQ(call("POST", "/api/v1/auth/logout", u.token).status, 200);
  auto end = us.waitFor("session");
  ASSERT_TRUE(end);
  EXPECT_EQ(end->data["state"], "revoked");
  EXPECT_TRUE(nvr::test::waitUntil([&] { return us.done(); }));
  auto m2 = marker("m2");
  ASSERT_TRUE(sawMarker(admin, m2));
  for (const auto& e : admin.typed()) EXPECT_NE(e.type, "session");
  for (const auto& e : vs.typed())
    if (e.type == "session") EXPECT_EQ(e.data["state"], "locked");
}

TEST_F(SseTest, SessionEndReasonsExpiredAndReplaced) {
  ASSERT_EQ(call("PUT", "/api/v1/system/security-policy", admin_, {{"single_session", true}}).status, 200);
  auto u = userFor("worker", {});
  auto& s = connect(u.token);
  // force 로그인이 앞 세션을 끊는다
  clock_ += kSecUs;
  ASSERT_FALSE(login("worker", kUserPw, true).empty());
  auto r = s.waitFor("session");
  ASSERT_TRUE(r);
  EXPECT_EQ(r->data["state"], "replaced");
  EXPECT_TRUE(nvr::test::waitUntil([&] { return s.done(); }));

  // 절대 시간(12시간)이 지나면 expired
  auto& a = connect(admin_);
  clock_ += 43201 * kSecUs;
  auth_->sweep();
  auto e = a.waitFor("session");
  ASSERT_TRUE(e);
  EXPECT_EQ(e->data["state"], "expired");
}

TEST_F(SseTest, RecordingChannelUpDownPublishesCameraAndRecordingState) {
  const auto cam_a = createCamera("정문");
  auto& s = connect(admin_);
  IFrameSink& sink = *hub_;
  sink.onStreamInfo(cam_a, 1, {});  // 라이브 채널은 녹화 상태와 무관
  sink.onStreamInfo(cam_a, 0, {});
  sink.onStreamInfo(cam_a, 0, {});  // 같은 연결의 재통지는 한 번만
  sink.onChannelDown(cam_a, 0);
  auto m = marker("m");
  ASSERT_TRUE(sawMarker(s, m));
  auto ev = before(s, m);
  ASSERT_EQ(ev.size(), 4u);
  EXPECT_EQ(ev[0].type, "camera_state");
  EXPECT_EQ(ev[0].data["state"], "online");
  EXPECT_EQ(ev[1].type, "recording_state");
  EXPECT_EQ(ev[1].data["state"], "recording");
  EXPECT_EQ(ev[1].data["since_us"], clock_.load());
  EXPECT_EQ(ev[2].data["state"], "offline");
  EXPECT_EQ(ev[3].data["state"], "gap");
  EXPECT_EQ(ev[3].data["reason"], "camera");
  EXPECT_EQ(ev[3].data["camera"], cam_a);
}

}  // namespace

// U-021: 저장된 이벤트 행을 SSE event 로(R12.4 — id · camera_id · type · severity · start_us · end_us). 카메라 이벤트는 그
// 카메라 권한이 있는 연결에만, 카메라 없는 시스템 이벤트는 system.config 를 가진 연결에만.
TEST_F(SseTest, PublishEventSendsEventRowsToPermittedConnections) {
  const auto cam_a = createCamera("정문");
  const auto cam_b = createCamera("후문");
  auto u = userFor("watcher", {cam_a});
  auto& user = connect(u.token);
  auto& admin = connect(admin_);

  nvr::dto::Event other;
  other.id = "ev-b";
  other.camera_id = cam_b;
  other.type = "motion";
  other.severity = 2;
  hub_->publishEvent(other);
  nvr::dto::Event system;
  system.id = "ev-sys";
  system.type = "system.clock_unsynced";
  system.severity = 2;
  hub_->publishEvent(system);
  nvr::dto::Event mine;
  mine.id = "ev-a";
  mine.camera_id = cam_a;
  mine.type = "motion";
  mine.severity = 3;
  mine.start_us = 1'800'000'000'000'000;
  mine.end_us = mine.start_us + 5'000'000;
  const auto a = hub_->publishEvent(mine);

  auto got = user.waitFor("event", [&](const SseEvent& e) { return e.id == a; });
  ASSERT_TRUE(got) << user.raw();
  EXPECT_EQ(got->data["id"], "ev-a");
  EXPECT_EQ(got->data["camera_id"], cam_a);
  EXPECT_EQ(got->data["type"], "motion");
  EXPECT_EQ(got->data["severity"], 3);
  EXPECT_EQ(got->data["start_us"], mine.start_us);
  EXPECT_EQ(got->data["end_us"], mine.end_us);
  for (const auto& e : user.typed()) EXPECT_EQ(e.data["camera_id"], cam_a) << e.data.dump();  // 후문 · 시스템 이벤트 없음
  ASSERT_TRUE(admin.waitFor("event", [&](const SseEvent& e) { return e.id == a; }));
  EXPECT_EQ(admin.typed().size(), 3u);  // 관리자(system.config · 모든 카메라)는 셋 다
}

// U-046 minor-backlog 477 ①(총괄 15:33 · PRD R12.4): 이벤트 확인을 SSE event_acked{id, camera_id, acked_by, acked_us} 로 —
// 이벤트와 같은 거름(카메라 이벤트는 그 카메라 권한 연결, 카메라 없는 이벤트는 system.config).
TEST_F(SseTest, PublishEventAckedGoesToPermittedConnections) {
  const auto cam_a = createCamera("정문");
  const auto cam_b = createCamera("후문");
  auto u = userFor("watcher", {cam_a});
  auto& user = connect(u.token);
  auto& admin = connect(admin_);

  nvr::dto::Event other;
  other.id = "ev-b";
  other.camera_id = cam_b;
  other.acked_by = "admin";
  other.acked_us = 1'800'000'000'000'000;
  hub_->publishEventAcked(other);
  nvr::dto::Event system;
  system.id = "ev-sys";
  system.acked_by = "admin";
  system.acked_us = other.acked_us + 1;
  hub_->publishEventAcked(system);
  nvr::dto::Event mine;
  mine.id = "ev-a";
  mine.camera_id = cam_a;
  mine.acked_by = "kim";
  mine.acked_us = other.acked_us + 2;
  const auto a = hub_->publishEventAcked(mine);

  auto got = user.waitFor("event_acked", [&](const SseEvent& e) { return e.id == a; });
  ASSERT_TRUE(got) << user.raw();
  EXPECT_EQ(got->data, (json{{"id", "ev-a"}, {"camera_id", cam_a}, {"acked_by", "kim"}, {"acked_us", mine.acked_us}}));
  for (const auto& e : user.typed()) EXPECT_EQ(e.data["camera_id"], cam_a) << e.data.dump();  // 후문 · 시스템 없음
  ASSERT_TRUE(admin.waitFor("event_acked", [&](const SseEvent& e) { return e.id == a; }));
  EXPECT_EQ(admin.typed().size(), 3u);
}

// S16 기본 알람 규칙(규칙 계약 S19 전까지): severity ≥ 2 이벤트가 알람, 같은 카메라 · 유형의 닫히지 않은 알람에 60초 안이면 묶음.
TEST_F(SseTest, AlarmStoreDefaultRuleGroupsSixtySeconds) {
  api::AlarmStore store(*db_);
  auto ev = [](const std::string& id, const std::string& cam, const std::string& type, int sev, int64_t at) {
    nvr::dto::Event e;
    e.id = id;
    e.camera_id = cam;
    e.type = type;
    e.severity = sev;
    e.start_us = at;
    return e;
  };
  const int64_t t = 1'000'000'000'000;
  EXPECT_FALSE(store.onEvent(ev("e0", "c1", "motion", 1, t)));  // 보통은 알람 아님
  const auto a = store.onEvent(ev("e1", "c1", "motion", 2, t));
  ASSERT_TRUE(a);
  EXPECT_EQ((*a)["state"], "open");
  EXPECT_EQ((*a)["event_id"], "e1");
  EXPECT_TRUE((*a)["rule_id"].is_null());
  const auto b = store.onEvent(ev("e2", "c1", "motion", 3, t + 59'000'000));
  ASSERT_TRUE(b);
  EXPECT_EQ((*b)["id"], (*a)["id"]);
  EXPECT_EQ((*b)["count"], 2);
  EXPECT_EQ((*b)["severity"], 3);
  EXPECT_NE(store.onEvent(ev("e3", "c1", "input", 2, t + 1))->at("id"), (*a)["id"]);             // 다른 유형
  EXPECT_NE(store.onEvent(ev("e4", "c1", "motion", 2, t + 61'000'000))->at("id"), (*a)["id"]);   // 60초 넘음
  store.update((*a)["id"], "resolved", "kim", "확인", t + 2);
  EXPECT_NE(store.onEvent(ev("e5", "c1", "motion", 2, t + 3))->at("id"), (*a)["id"]);            // 닫힌 알람엔 안 묶음
}

// S16 알람 REST: EVENT 가진 카메라만 보임 · 처리는 메모 필수(400 memo_required) · 다른 사람 담당은 409(가져오기는 claim — 감사
// from_owner) · resolve result false_alarm · 닫힌 알람 409 · state 필터 · SSE alarm · 감사 alarm.claim · resolve · escalate.
TEST_F(SseTest, AlarmRestClaimResolveEscalateWithMemoAndAudit) {
  api::AlarmStore store(*db_);
  ctx_.alarms = &store;
  const auto cam = createCamera("cam-alarm");
  auto u = userFor("guard", {cam});
  auto other = userFor("visitor", {});
  ASSERT_FALSE(u.token.empty());
  nvr::dto::Event e;
  e.id = "ev-1";
  e.camera_id = cam;
  e.type = "motion";
  e.severity = 2;
  e.start_us = nvr::nowUs();
  const std::string id = (*store.onEvent(e))["id"];
  auto& sse = connect(u.token);

  auto list = call("GET", "/api/v1/alarms?state=open", u.token);
  ASSERT_EQ(list.status, 200);
  ASSERT_EQ(list.body["items"].size(), 1u);
  EXPECT_EQ(list.body["items"][0]["camera"], cam);
  EXPECT_TRUE(call("GET", "/api/v1/alarms", other.token).body["items"].empty());
  EXPECT_EQ(call("POST", "/api/v1/alarms/" + id + "/claim", other.token, json::object()).status, 404);

  const std::string base = "/api/v1/alarms/" + id;
  auto noMemo = call("POST", base + "/resolve", u.token, json::object());
  EXPECT_EQ(noMemo.status, 400);
  EXPECT_EQ(noMemo.body["error"]["code"], "memo_required");
  auto claimed = call("POST", base + "/claim", u.token, json::object());
  ASSERT_EQ(claimed.status, 200) << claimed.body.dump();
  EXPECT_EQ(claimed.body["owner"], "guard");
  EXPECT_EQ(call("POST", base + "/resolve", admin_, {{"memo", "x"}}).status, 409);  // 다른 사람 담당
  ASSERT_EQ(call("POST", base + "/claim", admin_, json::object()).status, 200);        // 가져오기
  auto esc = call("POST", base + "/escalate", admin_, {{"memo", "상황실 보고"}});
  ASSERT_EQ(esc.status, 200);
  EXPECT_EQ(esc.body["state"], "escalated");
  EXPECT_EQ(call("POST", base + "/resolve", admin_, {{"memo", "x"}, {"result", "maybe"}}).status, 400);
  auto fa = call("POST", base + "/resolve", admin_, {{"memo", "바람에 흔들림"}, {"result", "false_alarm"}});
  ASSERT_EQ(fa.status, 200);
  EXPECT_EQ(fa.body["state"], "false_alarm");
  EXPECT_GT(fa.body["closed_us"].get<int64_t>(), 0);
  EXPECT_EQ(call("POST", base + "/claim", admin_, json::object()).status, 409);  // 닫힘
  EXPECT_TRUE(call("GET", "/api/v1/alarms?state=open", u.token).body["items"].empty());
  EXPECT_EQ(call("GET", "/api/v1/alarms?state=resolved,false_alarm", u.token).body["items"].size(), 1u);

  ASSERT_TRUE(sse.waitFor("alarm", [](const SseEvent& s) { return s.data["state"] == "false_alarm"; })) << sse.raw();
  // 이 틀은 옛 감사 표(legacy)라 detail 이 문자열로 오고, 풀면 {result, reason, detail} 로 감싸져 있다 — 풀어서 안을 꺼낸다
  auto outer = [](const json& row) {
    const json& d = row["detail"];
    return d.is_string() ? json::parse(d.get<std::string>(), nullptr, false) : d;
  };
  auto inner = [&](const json& row) {
    const json d = outer(row);
    return d.is_object() && d.contains("detail") && d.contains("reason") ? d["detail"] : d;
  };
  auto reasonOf = [&](const json& row) {
    const json d = outer(row);
    return d.is_object() && d.contains("reason") && d.contains("detail") ? d["reason"] : row["reason"];
  };
  auth::AuditQuery q;
  q.action = "alarm.claim";
  const auto claims = audit_->list(q);
  ASSERT_EQ(claims.size(), 2u);
  EXPECT_EQ(inner(claims[0])["from_owner"], "guard") << claims[0].dump();  // 새것부터
  EXPECT_FALSE(inner(claims[1]).contains("from_owner")) << claims[1].dump();  // 처음 claim 은 담당 없음에서
  q.action = "alarm.resolve";
  const auto res = audit_->list(q);
  ASSERT_EQ(res.size(), 1u);
  EXPECT_EQ(reasonOf(res[0]), "바람에 흔들림") << res[0].dump();
  EXPECT_EQ(inner(res[0])["result"], "false_alarm") << res[0].dump();
  q.action = "alarm.escalate";
  EXPECT_EQ(audit_->list(q).size(), 1u);
  ctx_.alarms = nullptr;
}

// 리뷰2 ③: 읽은 state · owner 그대로일 때만 바뀐다 — 닫힌 알람에 늦게 온 claim 은 되살리지 못한다. ②: 메모 1000자 상한.
TEST_F(SseTest, AlarmTransitionsAreConditionalAndMemoIsBounded) {
  api::AlarmStore store(*db_);
  ctx_.alarms = &store;
  const auto cam = createCamera("cam-alarm2");
  nvr::dto::Event e;
  e.id = "ev-2";
  e.camera_id = cam;
  e.type = "motion";
  e.severity = 3;
  e.start_us = nvr::nowUs();
  const std::string id = (*store.onEvent(e))["id"];
  // 두 요청이 같이 open 을 읽었다 — 하나가 닫은 뒤 늦게 온 claim(open 기대)은 0행
  ASSERT_TRUE(store.transition(id, "open", "", "resolved", "kim", "확인", nvr::nowUs()));
  EXPECT_FALSE(store.transition(id, "open", "", "claimed", "lee", "", 0));
  EXPECT_EQ((*store.get(id))["state"], "resolved");
  EXPECT_FALSE(store.transition(id, "resolved", "lee", "claimed", "lee", "", 0));  // owner 가 다르면 0행

  e.id = "ev-3";
  e.type = "input";
  const std::string id2 = (*store.onEvent(e))["id"];
  std::string memo;
  for (int i = 0; i < 1001; ++i) memo += "가";
  auto big = call("POST", "/api/v1/alarms/" + id2 + "/resolve", admin_, {{"memo", memo}});
  EXPECT_EQ(big.status, 400);
  EXPECT_EQ(big.body["error"]["details"]["field"], "memo");
  memo.resize(memo.size() - 3);  // 1000자(한 글자 3바이트)
  EXPECT_EQ(call("POST", "/api/v1/alarms/" + id2 + "/resolve", admin_, {{"memo", memo}}).status, 200);
  ctx_.alarms = nullptr;
}

// spare 24: claim 의 reason(모두 확인의 사유)은 감사 reason 에, resolve 의 sop([{label, done}])는 알람 행 sop 와 감사 detail 에.
// GET closed_from · closed_to 는 closed_us 범위 — 어제 열려 오늘 닫힌 알람도 「오늘 처리」 에 든다. 잘못된 reason · sop 는 400.
TEST_F(SseTest, AlarmClaimReasonResolveSopAndClosedRange) {
  ASSERT_EQ(kc_init(), KC_OK);  // 감사 detail 의 labels_sha256(kc_sha256)
  api::AlarmStore store(*db_);
  ctx_.alarms = &store;
  const auto cam = createCamera("cam-alarm3");
  const int64_t now = nvr::nowUs();
  nvr::dto::Event e;
  e.id = "ev-4";
  e.camera_id = cam;
  e.type = "motion";
  e.severity = 2;
  e.start_us = now - 86'400'000'000;  // 어제 열림
  const std::string id = (*store.onEvent(e))["id"];
  const std::string base = "/api/v1/alarms/" + id;

  auto bad = call("POST", base + "/claim", admin_, {{"reason", std::string(1001, 'x')}});
  EXPECT_EQ(bad.status, 400);
  EXPECT_EQ(bad.body["error"]["details"]["field"], "reason");
  ASSERT_EQ(call("POST", base + "/claim", admin_, {{"reason", "모두 확인 — 점검 중"}}).status, 200);
  EXPECT_EQ(call("POST", base + "/resolve", admin_, {{"memo", "x"}, {"sop", "다 함"}}).status, 400);
  EXPECT_EQ(call("POST", base + "/resolve", admin_, {{"memo", "x"}, {"sop", json::array({{{"label", 1}, {"done", true}}})}}).status,
            400);
  const json sop = json::array({{{"label", "현장 확인"}, {"done", true}}, {{"label", "보고"}, {"done", false}}});
  auto done = call("POST", base + "/resolve", admin_, {{"memo", "처리"}, {"sop", sop}});
  ASSERT_EQ(done.status, 200) << done.body.dump();
  EXPECT_EQ(done.body["sop"], sop);
  EXPECT_EQ((*store.get(id))["sop"], sop);

  const std::string today = std::to_string(now - 3'600'000'000);
  EXPECT_TRUE(call("GET", "/api/v1/alarms?state=resolved&from=" + today, admin_).body["items"].empty());  // opened 범위로는 빠짐
  auto closed = call("GET", "/api/v1/alarms?state=resolved,false_alarm&closed_from=" + today +
                                "&closed_to=" + std::to_string(nvr::nowUs() + 60'000'000), admin_);
  ASSERT_EQ(closed.status, 200);
  ASSERT_EQ(closed.body["items"].size(), 1u);
  EXPECT_EQ(closed.body["items"][0]["id"], id);
  EXPECT_TRUE(call("GET", "/api/v1/alarms?closed_to=" + today, admin_).body["items"].empty());
  EXPECT_TRUE(call("GET", "/api/v1/alarms?closed_from=" + std::to_string(nvr::nowUs() + 60'000'000), admin_).body["items"].empty());  // 닫힌 시각 뒤부터는 빠짐
  EXPECT_EQ(call("GET", "/api/v1/alarms?closed_from=x", admin_).status, 400);

  // 옛 감사 표(legacy)는 detail 을 {result, reason, detail} 로 감싼 문자열로 낸다 — 풀어서 안을 꺼낸다
  auto outer = [](const json& row) {
    const json& d = row["detail"];
    return d.is_string() ? json::parse(d.get<std::string>(), nullptr, false) : d;
  };
  auth::AuditQuery q;
  q.action = "alarm.claim";
  const auto claims = audit_->list(q);
  ASSERT_EQ(claims.size(), 1u);
  EXPECT_EQ(outer(claims[0])["reason"], "모두 확인 — 점검 중") << claims[0].dump();
  q.action = "alarm.resolve";
  const auto res = audit_->list(q);
  ASSERT_EQ(res.size(), 1u);
  // 리뷰2 MINOR ①: 감사 체인에는 요약만(전체 SOP 는 알람 행 sop_json 에만)
  EXPECT_EQ(outer(res[0])["detail"]["sop"]["total"], 2) << res[0].dump();
  EXPECT_EQ(outer(res[0])["detail"]["sop"]["done"], 1) << res[0].dump();
  EXPECT_EQ(outer(res[0])["detail"]["sop"]["labels_sha256"].get<std::string>().size(), 64u) << res[0].dump();
  EXPECT_EQ(res[0].dump().find("현장 확인"), std::string::npos) << res[0].dump();
  ctx_.alarms = nullptr;
}

// 리뷰2 ④: AlarmQueue — push 는 작업 스레드가 막혀 있어도 곧바로 돌아오고, 상한을 넘으면 버리고 센다. 풀리면 남은 것을 처리.
TEST_F(SseTest, AlarmQueuePushNeverBlocksAndDropsOverCap) {
  api::AlarmStore store(*db_);
  std::mutex gate;
  std::unique_lock hold(gate);  // 작업 스레드의 on_alarm 을 막아 둔다
  std::atomic<int> made{0};
  api::AlarmQueue q(store, [&](const json&) {
    std::lock_guard g(gate);
    ++made;
  }, 3);
  auto ev = [](int i) {
    nvr::dto::Event e;
    e.id = "q" + std::to_string(i);
    e.camera_id = "cam-q" + std::to_string(i);  // 묶이지 않게 카메라마다
    e.type = "motion";
    e.severity = 2;
    e.start_us = 1'000'000 + i;
    return e;
  };
  q.push(ev(0));
  ASSERT_TRUE(nvr::test::waitUntil([&] { return !store.list({}, 0, 0).empty(); }));  // 첫 것은 작업 스레드가 꺼내 on_alarm 에서 막힘
  // gate 가 잠겨 작업 스레드가 막힌 동안 다른 스레드의 push 10건이 끝난다(막혔다면 gate 를 풀 때까지 끝나지 않는다)
  std::atomic<bool> pushed{false};
  std::thread pusher([&] {
    for (int i = 1; i <= 10; ++i) q.push(ev(i));
    pushed = true;
  });
  const bool done = nvr::test::waitUntil([&] { return pushed.load(); }, std::chrono::seconds(10));
  if (!done) hold.unlock();  // 실패해도 스레드를 거둘 수 있게
  pusher.join();
  ASSERT_TRUE(done);
  EXPECT_EQ(q.dropped(), 7u);  // 상한 3 — 1~3 만 들어감
  nvr::dto::Event low = ev(99);
  low.severity = 1;
  q.push(low);  // 알람이 될 수 없는 것은 넣지도 세지도 않음
  EXPECT_EQ(q.dropped(), 7u);
  hold.unlock();
  ASSERT_TRUE(nvr::test::waitUntil([&] { return made.load() == 4; }));
  EXPECT_EQ(store.list({}, 0, 0).size(), 4u);
}

// audit_capacity(R12.4 · R8.11): 감사 저장소 용량 단계가 바뀌면 audit.view 또는 system.config 를 가진 연결에만
// {used_pct, level} 을 보낸다(SseHub::watchAuditCapacity — 서버가 AuditLog 에 건다).
TEST_F(SseTest, AuditCapacityLevelsReachOnlyAuditOrConfigConnections) {
  auth::AuditOptions o;
  o.node_id = "node-1";
  o.background = false;
  o.max_bytes = 256 << 10;
  cap_log_ = auth::AuditLog::open(dir_.path() / "audit.db", std::vector<uint8_t>(32, 0x42), o);
  auto& log = cap_log_;
  hub_->watchAuditCapacity(*log);
  auto plain = userFor("plain", {});
  ASSERT_FALSE(plain.token.empty());
  auto& admin = connect(admin_);
  auto& user = connect(plain.token);

  auth::AuditEvent big;
  big.action = "camera.update";
  big.detail = {{"blob", std::string(2000, 'x')}};
  for (int i = 0; i < 500 && log->capacity().level != "critical"; ++i) ASSERT_TRUE(log->write(big));
  auto warn = admin.waitFor("audit_capacity", [](const SseEvent& e) { return e.data["level"] == "warn"; });
  ASSERT_TRUE(warn) << admin.raw();
  EXPECT_GE(warn->data["used_pct"].get<int>(), 70);
  ASSERT_TRUE(admin.waitFor("audit_capacity", [](const SseEvent& e) { return e.data["level"] == "critical"; }));

  const auto m = marker("after-capacity");
  ASSERT_TRUE(sawMarker(user, m));
  for (const auto& e : before(user, m)) EXPECT_NE(e.type, "audit_capacity") << e.data.dump();
}

// 리뷰 0a1b MAJOR — config_changed 의 group_members 는 그 카메라 권한이 있는 연결에만(권한 없는 운영자가 볼 수 없는 카메라 id ·
// 그 그룹을 알지 않게), layouts 는 그 사용자의 연결에만(누가 저장했는지 모두에게 가지 않게).
TEST_F(SseTest, ConfigChangedGroupMembersAndLayoutsAreScoped) {
  const auto cam_a = createCamera("정문");
  const auto cam_b = createCamera("후문");
  auto u = userFor("watcher", {cam_a});
  auto& user = connect(u.token);
  auto& admin = connect(admin_);
  auto pub = [&](const nvr::server::db::Change& ch) {
    const auto e = api::configChangedEvent(ch);
    ASSERT_TRUE(e) << ch.table;
    hub_->publish("config_changed", e->data, e->scope);
  };
  pub({"group_members", "upsert", {{"group_id", "g1"}, {"camera_id", cam_b}}});
  pub({"layouts", "upsert", {{"user_id", "someone-else"}}});
  pub({"group_members", "upsert", {{"group_id", "g1"}, {"camera_id", cam_a}}});
  pub({"layouts", "upsert", {{"user_id", u.id}}});
  const auto m = marker("after-config");
  ASSERT_TRUE(sawMarker(user, m)) << user.raw();
  ASSERT_TRUE(sawMarker(admin, m)) << admin.raw();
  int mine = 0;
  for (const auto& e : before(user, m)) {
    if (e.type != "config_changed") continue;
    const std::string d = e.data.dump();
    EXPECT_EQ(d.find(cam_b), std::string::npos) << "권한 없는 카메라의 그룹 구성원: " << d;
    EXPECT_EQ(d.find("someone-else"), std::string::npos) << "다른 사용자의 레이아웃: " << d;
    ++mine;
  }
  EXPECT_EQ(mine, 2) << user.raw();  // 자기 카메라의 그룹 구성원 · 자기 레이아웃
  bool admin_saw_b = false;
  for (const auto& e : before(admin, m)) admin_saw_b |= e.data.dump().find(cam_b) != std::string::npos;
  EXPECT_TRUE(admin_saw_b) << admin.raw();
}
