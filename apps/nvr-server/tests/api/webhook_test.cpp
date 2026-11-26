// 이벤트 규칙 webhook 실행(S19 E2 · PRD R12.2 · R15): 허용 목록 · https 만 · 늘 거부하는 주소(이름 풀린 주소 기준) ·
// 리다이렉트 안 따름 · 시간 · 본문 상한 · 재시도 · 토큰 봉인(CK, 응답에 안 나감) · 엔진 작업 스레드를 막지 않는 큐.
// 수신처는 127.0.0.1 의 시험 HTTPS 서버(시험 PKI) — 루프백을 쓰려고 주소 판정만 바꾼 sender 와 기본 판정 sender 를 함께 본다.
#include <gtest/gtest.h>
#include <httplib.h>
#include <kcrypto/kcrypto.h>

#include <atomic>
#include <condition_variable>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>

#include <nvrtls/test_pki.h>

#include "api/api_server.h"
#include "api/core_routes.h"
#include "api/rule_engine.h"
#include "api/webhook.h"
#include "db/repos.h"
#include "nvrcore/encoding.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;
namespace dto = nvr::dto;
namespace tpki = nvr::tls::testing;

namespace {

constexpr const char* kAdminPw = "Adm1n!pass";

// 시험용 ISecretBox — aad 를 앞에 붙인다(감쌌는지 · aad 가 맞는지만 본다)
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

std::string slurp(const std::filesystem::path& p) {
  std::ifstream f(p, std::ios::binary);
  std::stringstream s;
  s << f.rdbuf();
  return s.str();
}

// 시험 수신처: /hook 200 · /redir 302(→ /hook) · /slow 풀어 줄 때까지 붙잡음 · /flaky 처음 503 뒤 200 · /bad 400
class HookServer {
 public:
  explicit HookServer(const tpki::PemPair& tls)
      : svr_(tls.cert.string().c_str(), tls.key.string().c_str()) {
    svr_.Post("/hook", [this](const httplib::Request& req, httplib::Response& res) {
      std::lock_guard lk(mu_);
      ++hook;
      auth = req.get_header_value("Authorization");
      body = req.body;
      res.set_content("ok", "text/plain");
    });
    svr_.Post("/redir", [this](const httplib::Request&, httplib::Response& res) {
      ++redir;
      res.set_redirect("/hook", 302);
    });
    svr_.Post("/slow", [this](const httplib::Request&, httplib::Response& res) {
      ++slow;
      std::unique_lock lk(mu_);
      cv_.wait_for(lk, std::chrono::seconds(30), [this] { return released_; });
      res.set_content("late", "text/plain");
    });
    svr_.Post("/flaky", [this](const httplib::Request&, httplib::Response& res) { res.status = flaky++ == 0 ? 503 : 200; });
    svr_.Post("/bad", [this](const httplib::Request&, httplib::Response& res) {
      ++bad;
      res.status = 400;
    });
    port_ = nvr::test::allocatePort();
    th_ = std::thread([this] { svr_.listen("127.0.0.1", port_); });
    svr_.wait_until_ready();
  }
  ~HookServer() {
    release();
    svr_.stop();
    th_.join();
  }
  void release() {
    {
      std::lock_guard lk(mu_);
      released_ = true;
    }
    cv_.notify_all();
  }
  std::string url(const std::string& host, const std::string& path) const {
    return "https://" + host + ":" + std::to_string(port_) + path;
  }
  std::string lastAuth() {
    std::lock_guard lk(mu_);
    return auth;
  }
  std::string lastBody() {
    std::lock_guard lk(mu_);
    return body;
  }

  std::atomic<int> hook{0}, redir{0}, slow{0}, flaky{0}, bad{0};

 private:
  httplib::SSLServer svr_;
  std::mutex mu_;
  std::condition_variable cv_;
  bool released_ = false;
  std::string auth, body;
  uint16_t port_ = 0;
  std::thread th_;
};

class WebhookTest : public ::testing::Test {
 protected:
  static void SetUpTestSuite() {
    ASSERT_EQ(kc_init(), KC_OK);
    pki_dir_ = new nvr::test::TempDir();
    pki_ = new tpki::Pki(tpki::makePki(pki_dir_->path() / "pki"));
  }
  static void TearDownTestSuite() {
    delete pki_;
    delete pki_dir_;
  }

  void SetUp() override {
    db_ = db::Database::open(dir_.path() / "nvr.db");
    auth::AuthOptions opts;
    opts.password_iterations = 1000;
    opts.background = false;
    auth_ = std::make_unique<auth::AuthService>(*db_, opts);
    perms_ = std::make_unique<auth::PermissionEvaluator>(*db_);
    audit_ = std::make_unique<auth::AuditLog>(*db_, std::vector<uint8_t>(32, 0x42));
    auth_->bootstrapAdmin(kAdminPw);
    hooks_ = std::make_unique<HookServer>(pki_->server);
    sender_ = std::make_unique<api::WebhookSender>(*db_, &secrets_, audit_.get(), options());
    ctx_.db = db_.get();
    ctx_.auth = auth_.get();
    ctx_.perms = perms_.get();
    ctx_.audit = audit_.get();
    ctx_.secrets = &secrets_;
    ctx_.webhooks = sender_.get();
    api_ = std::make_unique<api::ApiServer>(*auth_);
    api::registerCoreRoutes(*api_, ctx_);
    ASSERT_TRUE(api_->start("127.0.0.1", nvr::test::allocatePort()));
    admin_ = login();
    ASSERT_FALSE(admin_.empty());
  }
  void TearDown() override {
    if (api_) api_->stop();
    if (hooks_) hooks_->release();
    if (sender_) sender_->stop();
  }

  // 시험 수신처(루프백)를 쓰려고 주소 판정만 연다. 신뢰는 시험 CA 만.
  api::WebhookSender::Options options() {
    api::WebhookSender::Options o;
    o.check_address = [](const std::string&) -> std::optional<std::string> { return std::nullopt; };
    o.ca_pem = slurp(pki_->ca_cert);
    o.retry_base_ms = 1;
    o.read_ms = 20000;  // /slow 를 풀어 줄 때까지(느린 수신처 시험) — 시간 상한 시험은 따로 짧게
    return o;
  }

  std::pair<int, json> call(const std::string& method, const std::string& path, const json& body = nullptr) {
    httplib::Client cli("127.0.0.1", api_->port());
    httplib::Headers h;
    if (!admin_.empty()) h.emplace("Authorization", "Bearer " + admin_);
    const std::string payload = body.is_null() ? "" : body.dump();
    auto r = method == "GET"   ? cli.Get(path, h)
             : method == "PUT" ? cli.Put(path, h, payload, "application/json")
                               : cli.Post(path, h, payload, "application/json");
    if (!r) return {0, nullptr};
    return {r->status, json::parse(r->body, nullptr, false)};
  }
  std::string login() {
    auto [s, b] = call("POST", "/api/v1/auth/login", {{"user", "admin"}, {"password", kAdminPw}});
    return s == 200 ? b.value("token", "") : "";
  }

  std::vector<json> audits(const std::string& action) {
    auth::AuditQuery q;
    q.action = action;
    std::vector<json> out;
    for (auto r : audit_->list(q)) {
      // 이 틀의 AuditLog 는 옛 표에 쓴다 — detail 은 {"result","reason","detail"} 을 담은 글자. 그 안의 detail 을 꺼낸다
      if (r["detail"].is_string()) {
        const auto j = json::parse(r["detail"].get<std::string>(), nullptr, false);
        r["detail"] = j.is_object() && j.contains("detail") ? j["detail"] : j;
      }
      out.push_back(r);
    }
    return out;
  }

  api::WebhookJob job(const std::string& url, int retries = 0) {
    api::WebhookJob j;
    j.rule_id = "r1";
    j.rule_name = "시험";
    j.event_id = "e1";
    j.url = url;
    j.retries = retries;
    j.body = R"({"event":{"id":"e1"}})";
    return j;
  }

  static nvr::test::TempDir* pki_dir_;
  static tpki::Pki* pki_;
  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::AuthService> auth_;
  std::unique_ptr<auth::PermissionEvaluator> perms_;
  std::unique_ptr<auth::AuditLog> audit_;
  FakeSecretBox secrets_;
  std::unique_ptr<HookServer> hooks_;
  std::unique_ptr<api::WebhookSender> sender_;
  api::RouteContext ctx_;
  std::unique_ptr<api::ApiServer> api_;
  std::string admin_;
};
nvr::test::TempDir* WebhookTest::pki_dir_ = nullptr;
tpki::Pki* WebhookTest::pki_ = nullptr;

}  // namespace

// 늘 거부하는 주소: 루프백 · 링크로컬(메타데이터 169.254.169.254) · 클라우드 메타데이터 · 사설 · CGNAT · ULA · 미지정 · 멀티캐스트
TEST(WebhookAddress, RejectsLoopbackLinkLocalMetadataAndPrivate) {
  for (const char* ip : {"127.0.0.1", "::1", "::ffff:127.0.0.1", "169.254.169.254", "fe80::1", "100.100.100.200",
                         "168.63.129.16", "fd00:ec2::254", "10.1.2.3", "172.16.0.1", "172.31.255.255", "192.168.1.10",
                         "100.64.0.1", "0.0.0.0", "0.1.2.3", "::", "224.0.0.1", "255.255.255.255", "::ffff:10.0.0.1"})
    EXPECT_TRUE(api::webhookAddressReason(ip).has_value()) << ip;
  // IPv4 를 품은 IPv6(리뷰2 10f3 MINOR 1): NAT64 · 6to4 · Teredo(클라이언트 주소는 비트 반전) — 품은 IPv4 로 본다
  for (const char* ip : {"64:ff9b::a9fe:a9fe", "64:ff9b::a00:1", "64:ff9b:1::1", "2002:c0a8:101::1",
                         "2001:0:4136:e378:8000:63bf:f5ff:fffe", "2001:0:a00:1::1", "192.0.0.1"})
    EXPECT_TRUE(api::webhookAddressReason(ip).has_value()) << ip;
  for (const char* ip : {"8.8.8.8", "1.1.1.1", "172.32.0.1", "100.128.0.1", "2001:4860:4860::8888", "64:ff9b::808:808",
                         "2002:808:808::1"})
    EXPECT_FALSE(api::webhookAddressReason(ip).has_value()) << ip;
  EXPECT_TRUE(api::webhookAddressReason("not-an-ip").has_value());
}

// 허용 목록 라우트(system.config) — 검사 · 정규화 · 감사
TEST_F(WebhookTest, AllowListRouteValidatesAndAudits) {
  auto [s0, b0] = call("GET", "/api/v1/system/webhook-allow");
  ASSERT_EQ(s0, 200);
  EXPECT_EQ(b0["hosts"], json::array());  // 기본은 비어 있다 = 아무 데도 보내지 않는다
  auto [s1, b1] = call("PUT", "/api/v1/system/webhook-allow", {{"hosts", json::array({"VMS.Example.com", "[2001:db8::1]", "vms.example.com"})}});
  ASSERT_EQ(s1, 200) << b1.dump();
  EXPECT_EQ(b1["hosts"], json::array({"vms.example.com", "2001:db8::1"}));
  EXPECT_EQ(call("PUT", "/api/v1/system/webhook-allow", {{"hosts", json::array({"bad host"})}}).first, 400);
  EXPECT_EQ(call("PUT", "/api/v1/system/webhook-allow", {{"hosts", json::array({"https://x"})}}).first, 400);
  EXPECT_EQ(call("PUT", "/api/v1/system/webhook-allow", {{"hosts", std::vector<std::string>(65, "a.example")}}).first, 400);
  EXPECT_EQ(call("GET", "/api/v1/system/webhook-allow").second["hosts"], json::array({"vms.example.com", "2001:db8::1"}));
  const auto rows = audits("webhook_allow.change");
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0]["detail"]["after"], json::array({"vms.example.com", "2001:db8::1"}));
}

// 토큰은 봉인해 저장하고 응답에 내보내지 않으며, 규칙 발동 때 엔진은 넣기만 하고 sender 가 Bearer 로 보낸다.
TEST_F(WebhookTest, RuleFiresWebhookWithSealedTokenOnlyToAllowedHost) {
  ASSERT_EQ(call("PUT", "/api/v1/system/webhook-allow", {{"hosts", json::array({"localhost"})}}).first, 200);
  const json rule = {{"name", "오프라인 알림"},
                     {"triggers", {{{"type", "camera.offline"}}}},
                     {"actions", {{{"type", "webhook"}, {"url", hooks_->url("localhost", "/hook")}, {"token", "s3cret-tok"}}}}};
  auto [s, created] = call("POST", "/api/v1/event-rules", rule);
  ASSERT_EQ(s, 201) << created.dump();
  const std::string id = created["id"];
  EXPECT_EQ(created["actions"][0].value("token_set", false), true);
  EXPECT_FALSE(created["actions"][0].contains("token"));
  EXPECT_FALSE(created["actions"][0].contains("token_enc"));
  auto stored = [&] {
    return json::parse(db_->query("SELECT actions_json FROM event_rules WHERE id=?", {id})[0]["actions_json"].get<std::string>());
  };
  ASSERT_FALSE(stored()[0].contains("token"));  // 평문 키로는 남지 않는다
  const auto enc = nvr::base64Decode(stored()[0].value("token_enc", ""));
  ASSERT_TRUE(enc);
  const auto plain = secrets_.open(api::webhookTokenAad(id), *enc);
  ASSERT_TRUE(plain);
  EXPECT_EQ(std::string(plain->begin(), plain->end()), "s3cret-tok");

  // 토큰을 다시 보내지 않고 고치면(같은 url) 봉인한 토큰을 이어 쓴다
  json edit = rule;
  edit["name"] = "오프라인 알림 2";
  edit["actions"][0].erase("token");
  auto [su, updated] = call("PUT", "/api/v1/event-rules/" + id, edit);
  ASSERT_EQ(su, 200) << updated.dump();
  EXPECT_EQ(updated["actions"][0].value("token_set", false), true);
  EXPECT_EQ(call("GET", "/api/v1/event-rules/" + id).second["actions"][0].value("token_set", false), true);

  api::RuleEngine engine(*db_, audit_.get(), [] { return true; });
  engine.setWebhooks(sender_.get());
  dto::Event ev;
  ev.id = nvr::Uuid::generate().str();
  ev.type = "camera.offline";
  ev.start_us = nvr::nowUs();
  engine.push(ev);
  engine.waitIdle();
  sender_->waitIdle();
  EXPECT_EQ(hooks_->hook.load(), 1);
  EXPECT_EQ(hooks_->lastAuth(), "Bearer s3cret-tok");
  const json sent = json::parse(hooks_->lastBody());
  EXPECT_EQ(sent["event"]["id"], ev.id);
  EXPECT_EQ(sent["rule"]["id"], id);
  const auto fire = audits("event_rule.fire");
  ASSERT_EQ(fire.size(), 1u);
  EXPECT_EQ(fire[0]["detail"]["actions"], json::parse(R"([{"type":"webhook","ok":true,"queued":true}])"));
  auto done = audits("event_rule.webhook");
  ASSERT_EQ(done.size(), 1u);
  EXPECT_EQ(done[0]["detail"]["ok"], true);
  EXPECT_EQ(done[0]["detail"]["host"], "localhost");
  EXPECT_EQ(done[0]["detail"]["status"], 200);
  EXPECT_EQ(done[0]["detail"].dump().find("s3cret-tok"), std::string::npos);  // 감사에 토큰 없음

  // 시험 실행(real) — 저장된 규칙 id 면 토큰을 다시 주지 않아도 봉인한 토큰으로 보낸다
  json probe = {{"rule", edit}, {"event", {{"type", "camera.offline"}}}, {"real", true}};
  probe["rule"]["id"] = id;
  auto [st, tested] = call("POST", "/api/v1/event-rules/test", probe);
  ASSERT_EQ(st, 200) << tested.dump();
  EXPECT_EQ(tested["actions"], json::parse(R"([{"type":"webhook","ok":true,"queued":true}])"));
  sender_->waitIdle();
  EXPECT_EQ(hooks_->hook.load(), 2);
  EXPECT_EQ(hooks_->lastAuth(), "Bearer s3cret-tok");

  // 빈 토큰은 지운다
  edit["actions"][0]["token"] = "";
  EXPECT_FALSE(call("PUT", "/api/v1/event-rules/" + id, edit).second["actions"][0].contains("token_set"));
}

// 보내지 않는 경우들 — 요청이 수신처에 닿지 않는다
TEST_F(WebhookTest, RefusesBeforeSendingWhenNotAllowedRejectedOrTooLarge) {
  // 허용 목록이 비었다
  auto o = sender_->deliver(job(hooks_->url("localhost", "/hook")));
  EXPECT_EQ(o.reason, "not_allowed");
  api::saveWebhookAllow(*db_, {"localhost", "127.0.0.1"});

  // 기본 주소 판정: 이름이 루프백으로 풀리면(DNS 재바인딩 포함 — 연결 때 다시 풀어 본다) · IP 리터럴 루프백
  api::WebhookSender::Options strict;
  strict.ca_pem = slurp(pki_->ca_cert);
  api::WebhookSender guarded(*db_, &secrets_, audit_.get(), strict);
  EXPECT_EQ(guarded.deliver(job(hooks_->url("localhost", "/hook"))).reason, "address_rejected");
  EXPECT_EQ(guarded.deliver(job(hooks_->url("127.0.0.1", "/hook"))).reason, "address_rejected");

  // https 만
  EXPECT_EQ(sender_->deliver(job("http://localhost/hook")).reason, "not_https");
  // 본문 상한
  api::WebhookSender::Options small = options();
  small.max_body = 16;
  api::WebhookSender tiny(*db_, &secrets_, audit_.get(), small);
  EXPECT_EQ(tiny.deliver(job(hooks_->url("localhost", "/hook"))).reason, "too_large");
  // 열 수 없는 토큰(다른 CK 로 봉인 등) — 토큰 없이 보내지 않는다
  auto j = job(hooks_->url("localhost", "/hook"));
  j.token_enc = nvr::base64Encode(std::string_view("other-cluster#tok"));
  EXPECT_EQ(sender_->deliver(j).reason, "secret_unavailable");
  EXPECT_EQ(hooks_->hook.load(), 0);

  // 리다이렉트는 따르지 않는다
  auto r = sender_->deliver(job(hooks_->url("localhost", "/redir"), 3));
  EXPECT_FALSE(r.ok);
  EXPECT_EQ(r.reason, "redirect");
  EXPECT_EQ(r.status, 302);
  EXPECT_EQ(r.attempts, 1);  // 재시도하지 않는다
  EXPECT_EQ(hooks_->redir.load(), 1);
  EXPECT_EQ(hooks_->hook.load(), 0);
}

// 시간 상한 · 다시 해서 나아질 수 있는 실패만 재시도
TEST_F(WebhookTest, TimesOutAndRetriesOnlyTransientFailures) {
  api::saveWebhookAllow(*db_, {"localhost"});
  api::WebhookSender::Options quick = options();
  quick.read_ms = 300;
  api::WebhookSender s(*db_, &secrets_, audit_.get(), quick);
  auto t = s.deliver(job(hooks_->url("localhost", "/slow"), 1));
  EXPECT_FALSE(t.ok);
  EXPECT_EQ(t.reason, "timeout");
  EXPECT_EQ(t.attempts, 2);

  auto f = sender_->deliver(job(hooks_->url("localhost", "/flaky"), 2));
  EXPECT_TRUE(f.ok) << f.reason;
  EXPECT_EQ(f.attempts, 2);

  auto b = sender_->deliver(job(hooks_->url("localhost", "/bad"), 3));
  EXPECT_EQ(b.reason, "status");
  EXPECT_EQ(b.status, 400);
  EXPECT_EQ(b.attempts, 1);
  EXPECT_EQ(hooks_->bad.load(), 1);
}

// 느린 수신처가 규칙 엔진을 막지 않는다 — 수신처가 붙잡고 있는 동안 엔진은 평가 · 발동 감사를 끝낸다
TEST_F(WebhookTest, SlowReceiverDoesNotBlockRuleEngine) {
  api::saveWebhookAllow(*db_, {"localhost"});
  ASSERT_EQ(call("POST", "/api/v1/event-rules",
                 {{"name", "느린 수신처"},
                  {"triggers", {{{"type", "camera.offline"}}}},
                  {"actions", {{{"type", "webhook"}, {"url", hooks_->url("localhost", "/slow")}}, {{"type", "audit"}}}}})
                .first,
            201);
  api::RuleEngine engine(*db_, audit_.get(), [] { return true; });
  engine.setWebhooks(sender_.get());
  dto::Event ev;
  ev.id = "ev-slow";
  ev.type = "camera.offline";
  engine.push(ev);
  ASSERT_TRUE(nvr::test::waitUntil([&] { return hooks_->slow.load() == 1; }));  // 수신처가 붙잡는 중
  engine.waitIdle();
  EXPECT_EQ(audits("event_rule.fire").size(), 1u);
  EXPECT_TRUE(audits("event_rule.webhook").empty());  // 아직 보내는 중
  hooks_->release();
  sender_->waitIdle();
  const auto done = audits("event_rule.webhook");
  ASSERT_EQ(done.size(), 1u);
  EXPECT_EQ(done[0]["detail"]["ok"], true);
}

// 리뷰2 10f3 M1 — 블랙홀 수신처(응답 없음 · 재시도 10)가 다른 수신처의 webhook 을 늦추지 않는다. 재시도는 지연 큐로
// 되넣고(작업 스레드가 자며 기다리지 않음), 작업 스레드 여럿 · 수신처마다 동시 1건이다.
TEST_F(WebhookTest, BlackholeReceiverDoesNotDelayOtherReceivers) {
  api::saveWebhookAllow(*db_, {"localhost", "127.0.0.1"});
  auto hole = job(hooks_->url("localhost", "/slow"), 10);
  hole.event_id = "ev-hole";
  ASSERT_TRUE(sender_->push(hole));
  ASSERT_TRUE(nvr::test::waitUntil([&] { return hooks_->slow.load() == 1; }));  // 블랙홀이 붙잡는 중(읽기 상한 20초)
  auto fine = job(hooks_->url("127.0.0.1", "/hook"));
  fine.event_id = "ev-fine";
  ASSERT_TRUE(sender_->push(fine));
  // 블랙홀의 한 번 시도(20초)보다 훨씬 짧은 상한 안에 정상 수신처가 받는다
  EXPECT_TRUE(nvr::test::waitUntil([&] { return hooks_->hook.load() == 1; }, std::chrono::seconds(5)));
  ASSERT_TRUE(nvr::test::waitUntil([&] { return !audits("event_rule.webhook").empty(); }, std::chrono::seconds(5)));
  const auto first = audits("event_rule.webhook");
  ASSERT_EQ(first.size(), 1u);
  EXPECT_EQ(first[0]["detail"]["event_id"], "ev-fine");
  EXPECT_EQ(first[0]["detail"]["ok"], true);
  hooks_->release();
}

// 수신처별 연속 실패 차단 — N회 연속 일시 실패면 그 수신처는 한동안 보내지 않고 바로 실패(host_blocked).
// 큐가 차 버린 것도 감사(reason queue_full)에 남는다.
TEST_F(WebhookTest, HostBreakerAndQueueOverflowAreAudited) {
  api::saveWebhookAllow(*db_, {"localhost"});
  api::WebhookSender::Options quick = options();
  quick.read_ms = 200;
  quick.breaker_fails = 2;
  {
    api::WebhookSender s(*db_, &secrets_, audit_.get(), quick);
    auto a = job(hooks_->url("localhost", "/slow"), 5);
    a.event_id = "ev-a";
    ASSERT_TRUE(s.push(a));
    s.waitIdle();
    auto b = job(hooks_->url("localhost", "/hook"));
    b.event_id = "ev-b";
    ASSERT_TRUE(s.push(b));
    s.waitIdle();
  }
  EXPECT_EQ(hooks_->slow.load(), 2);  // 두 번 실패한 뒤로는 보내지 않았다
  EXPECT_EQ(hooks_->hook.load(), 0);
  std::map<std::string, json> by_event;
  for (const auto& r : audits("event_rule.webhook")) by_event[r["detail"]["event_id"]] = r["detail"];
  ASSERT_EQ(by_event.size(), 2u);
  EXPECT_EQ(by_event["ev-a"]["reason"], "host_blocked");
  EXPECT_EQ(by_event["ev-a"]["attempts"], 2);
  EXPECT_EQ(by_event["ev-b"]["reason"], "host_blocked");
  EXPECT_EQ(by_event["ev-b"]["attempts"], 0);

  // 큐 상한 1 — 붙잡힌 수신처 뒤에 쌓인 것 중 가장 오래된 것을 버리고 감사한다
  api::WebhookSender::Options capped = options();
  capped.cap = 1;
  api::WebhookSender c(*db_, &secrets_, audit_.get(), capped);
  auto hold = job(hooks_->url("localhost", "/slow"));
  hold.event_id = "ev-hold";
  ASSERT_TRUE(c.push(hold));
  ASSERT_TRUE(nvr::test::waitUntil([&] { return hooks_->slow.load() == 3; }));
  auto old = job(hooks_->url("localhost", "/hook"));
  old.event_id = "ev-old";
  auto next = job(hooks_->url("localhost", "/hook"));
  next.event_id = "ev-new";
  ASSERT_TRUE(c.push(old));
  ASSERT_TRUE(c.push(next));
  EXPECT_EQ(c.dropped(), 1u);
  json dropped;
  for (const auto& r : audits("event_rule.webhook"))
    if (r["detail"]["event_id"] == "ev-old") dropped = r["detail"];
  EXPECT_EQ(dropped.value("reason", ""), "queue_full") << dropped.dump();
  EXPECT_EQ(dropped.value("ok", true), false);
  hooks_->release();
  c.waitIdle();
  EXPECT_EQ(hooks_->hook.load(), 1);  // 버리지 않은 ev-new 만 갔다
}

// 리뷰2 10f3 재리뷰 MINOR — 이름 서버가 멈춰도 상한을 넘긴 풀기 스레드가 쌓이지 않는다: 살아 있는 풀기가
// max_resolving 이면 새로 띄우지 않고 바로 resolve_failed
TEST_F(WebhookTest, StuckNameServerDoesNotPileUpResolverThreads) {
  api::saveWebhookAllow(*db_, {"stuck.example"});
  std::mutex m;
  std::condition_variable cv;
  bool go = false;
  std::atomic<int> calls{0};
  api::WebhookSender::Options o = options();
  o.resolve_ms = 50;
  o.max_resolving = 2;
  o.resolver = [&](const std::string&) {
    ++calls;
    std::unique_lock lk(m);
    cv.wait(lk, [&] { return go; });
    return std::vector<std::string>{};
  };
  api::WebhookSender s(*db_, &secrets_, audit_.get(), o);
  for (int i = 0; i < 4; ++i) EXPECT_EQ(s.deliver(job("https://stuck.example/hook")).reason, "resolve_failed") << i;
  EXPECT_EQ(calls.load(), 2);  // 멈춘 풀기 2개 뒤로는 스레드를 띄우지 않았다
  EXPECT_EQ(s.resolving(), 2);
  {
    std::lock_guard lk(m);
    go = true;
  }
  cv.notify_all();
  // 풀기 스레드가 이 시험의 지역 변수를 놓을 때까지 기다린다
  EXPECT_TRUE(nvr::test::waitUntil([&] { return s.resolving() == 0; }));
}
