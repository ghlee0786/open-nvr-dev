// 접속 허용 · 차단 목록(V6): 판정 함수 · 저장 · 감사 묶음, REST(TLS) 의 TLS 전 끊김 · self_lockout · 변경 감사,
// Media 수락 지점의 끊김. 시험에서는 출발지를 바꿀 수 없으므로 127.0.0.1 을 목록으로 막고 끊기는지 본다.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <asio.hpp>
#include <asio/ssl.hpp>

#include "api/api_server.h"
#include "api/core_routes.h"
#include "db/repos.h"
#include "media/media_env.h"
#include "net/netfilter.h"
#include "nvrtls/cert_store.h"
#include "nvrtls/tls_provider.h"
#include "selftest/registry.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;
using namespace std::chrono_literals;

namespace {

constexpr const char* kAdminPw = "Adm1n!pass";

TEST(NetFilterRules, NormalizesCidr) {
  EXPECT_EQ(net::normalizeCidr("10.1.2.3/8"), "10.0.0.0/8");
  EXPECT_EQ(net::normalizeCidr("192.0.2.7"), "192.0.2.7/32");
  EXPECT_EQ(net::normalizeCidr("2001:DB8::1/32"), "2001:db8::/32");
  EXPECT_EQ(net::normalizeCidr("2001:db8::5"), "2001:db8::5/128");
  EXPECT_EQ(net::normalizeCidr("::ffff:10.0.0.1"), "10.0.0.1/32");
  EXPECT_EQ(net::normalizeCidr("0.0.0.0/0"), "0.0.0.0/0");
  EXPECT_FALSE(net::normalizeCidr("10.0.0.0/33"));
  EXPECT_FALSE(net::normalizeCidr("2001:db8::/129"));
  EXPECT_FALSE(net::normalizeCidr("10.0.0.0/"));
  EXPECT_FALSE(net::normalizeCidr("host.example"));
  EXPECT_FALSE(net::normalizeCidr("10.0.0.0/8x"));
}

TEST(NetFilterRules, ParsesAndRejects) {
  auto c = net::parseNetFilter({{"mode", "allow"},
                                {"entries", {{{"cidr", "10.1.0.0/16"}, {"label", "관제실"}},
                                             {{"cidr", "10.1.9.9/16"}, {"label", "중복"}}}}});
  EXPECT_EQ(c.mode, "allow");
  ASSERT_EQ(c.entries.size(), 1u);  // 정규형이 같은 항목은 하나로
  EXPECT_EQ(c.entries[0].cidr, "10.1.0.0/16");
  EXPECT_EQ(c.entries[0].label, "관제실");
  EXPECT_THROW(net::parseNetFilter({{"mode", "block"}}), std::invalid_argument);
  EXPECT_THROW(net::parseNetFilter({{"mode", "deny"}, {"entries", {{{"cidr", "nope"}}}}}), std::invalid_argument);
  EXPECT_THROW(net::parseNetFilter({{"mode", "deny"}, {"extra", 1}}), std::invalid_argument);
  EXPECT_THROW(net::parseNetFilter(json::array()), std::invalid_argument);
  EXPECT_EQ(net::parseNetFilter(json::object()).mode, "off");
}

TEST(NetFilterRules, JudgesIpv4AndIpv6) {
  const net::NetFilterConfig allow{"allow", {{"10.0.0.0/8", ""}, {"2001:db8::/32", ""}}};
  EXPECT_TRUE(net::netfilterAllows(allow, "10.20.30.40"));
  EXPECT_TRUE(net::netfilterAllows(allow, "::ffff:10.20.30.40"));  // 이중 스택 소켓의 IPv4 대응 주소
  EXPECT_TRUE(net::netfilterAllows(allow, "2001:db8:1::7"));
  EXPECT_FALSE(net::netfilterAllows(allow, "11.0.0.1"));
  EXPECT_FALSE(net::netfilterAllows(allow, "2001:db9::1"));
  EXPECT_FALSE(net::netfilterAllows(allow, "garbage"));

  const net::NetFilterConfig deny{"deny", {{"192.168.1.0/24", ""}, {"fe80::/10", ""}}};
  EXPECT_FALSE(net::netfilterAllows(deny, "192.168.1.200"));
  EXPECT_TRUE(net::netfilterAllows(deny, "192.168.2.1"));
  EXPECT_FALSE(net::netfilterAllows(deny, "fe80::1234"));
  EXPECT_TRUE(net::netfilterAllows(deny, "2001:db8::1"));

  const net::NetFilterConfig off{"off", {{"0.0.0.0/0", ""}}};
  EXPECT_TRUE(net::netfilterAllows(off, "1.2.3.4"));
  EXPECT_TRUE(net::netfilterAllows(off, "garbage"));
}

class NetFilterStoreTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    db_ = db::Database::open(dir_.path() / "nvr.db");
    auth::AuditOptions o;
    o.node_id = "node-1";
    o.background = false;
    audit_ = auth::AuditLog::open(dir_.path() / "audit.db", std::vector<uint8_t>(32, 0x42), o);
  }
  json rows(const std::string& action) {
    auth::AuditQuery q;
    q.action = action;
    return audit_->list(q);
  }
  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::AuditLog> audit_;
};

TEST_F(NetFilterStoreTest, PersistsInReplicatedSettingsAndBundlesDenials) {
  net::NetFilter f(*db_);
  f.setAudit(audit_.get());
  EXPECT_EQ(f.config().mode, "off");
  EXPECT_TRUE(f.admit("203.0.113.5", "rest"));

  const auto before = db_->lastSeq();
  f.set({"deny", {{"203.0.113.0/24", "외부"}}});
  EXPECT_GT(db_->lastSeq(), before);  // oplog 에 남는다(복제 대상)
  EXPECT_EQ(db::SettingsRepo(*db_).get("netfilter")->at("mode"), "deny");
  EXPECT_EQ(net::NetFilter(*db_).config().entries.at(0).cidr, "203.0.113.0/24");

  // 같은 출발지의 거부는 60초에 한 행으로 묶는다(첫 거부는 바로).
  EXPECT_FALSE(f.admit("203.0.113.5", "rest"));
  EXPECT_FALSE(f.admit("203.0.113.5", "rest"));
  EXPECT_FALSE(f.admit("203.0.113.6", "media"));
  EXPECT_TRUE(f.admit("198.51.100.1", "rest"));
  const auto denied = rows("access.denied");
  ASSERT_EQ(denied.size(), 2u);
  for (const auto& r : denied) EXPECT_EQ(r["reason"], "netfilter");

  // 다른 쪽(복제 적용 · 다른 객체)이 settings 를 바꿔도 구독으로 다시 읽는다.
  net::NetFilter other(*db_);
  other.set({"off", {}});
  EXPECT_TRUE(nvr::test::waitUntil([&] { return f.admit("203.0.113.5", "rest"); }, 5s));

  const auto st = f.selfTest();
  EXPECT_TRUE(st.ok) << st.detail;
}

// 도는 중에 목록을 읽지 못하면 마지막으로 읽은 목록을 그대로 쓴다 — 실패했다고 열리지 않는다.
TEST_F(NetFilterStoreTest, KeepsLastListWhenReloadFails) {
  net::NetFilter f(*db_);
  f.set({"deny", {{"203.0.113.0/24", ""}}});
  db::SettingsRepo(*db_).put("netfilter", {{"mode", "block"}});  // 알림은 put 안에서 온다
  EXPECT_FALSE(f.admit("203.0.113.5", "rest"));
  EXPECT_TRUE(f.admit("198.51.100.1", "rest"));
  EXPECT_FALSE(f.selfTest().ok);

  db::SettingsRepo(*db_).put("netfilter", {{"mode", "deny"}, {"entries", {{{"cidr", "198.51.100.0/24"}, {"label", ""}}}}});
  EXPECT_TRUE(f.admit("203.0.113.5", "rest"));
  EXPECT_FALSE(f.admit("198.51.100.1", "rest"));
  EXPECT_TRUE(f.selfTest().ok);
}

// 시동 때부터 읽지 못하면 루프백만 받고, 시동 자체시험이 감사 · 경보로 알린다. 다시 읽히면 그 목록을 쓴다.
TEST_F(NetFilterStoreTest, StartsLoopbackOnlyAndAlarmsWhenListUnreadable) {
  db::SettingsRepo(*db_).put("netfilter", {{"mode", "block"}});
  net::NetFilter f(*db_);
  EXPECT_TRUE(f.admit("127.0.0.1", "rest"));
  EXPECT_TRUE(f.admit("::1", "media"));
  EXPECT_FALSE(f.admit("203.0.113.5", "rest"));
  EXPECT_FALSE(f.admit("10.0.0.5", "media"));

  selftest::SelfTestRegistry reg(audit_.get());
  reg.add(selftest::makeSelfTest("netfilter", [&f] {
    auto n = f.selfTest();
    return selftest::SelfTestResult{n.ok, n.detail};
  }));
  int alarms = 0;
  reg.on_failure = [&](const json& report) {
    ++alarms;
    EXPECT_EQ(report["items"][0]["name"], "netfilter");
  };
  EXPECT_FALSE(reg.run("startup")["ok"].get<bool>());
  EXPECT_EQ(alarms, 1);
  const auto failed = rows("system.selftest");
  ASSERT_EQ(failed.size(), 1u);
  EXPECT_EQ(failed[0]["target"], "netfilter");
  EXPECT_EQ(failed[0]["result"], "failed");

  db::SettingsRepo(*db_).put("netfilter", {{"mode", "off"}, {"entries", json::array()}});
  EXPECT_TRUE(f.admit("203.0.113.5", "rest"));
  EXPECT_TRUE(reg.run("manual")["ok"].get<bool>());
}

// 행은 있는데 해석할 수 없는 값(깨진 JSON · null · 객체 아님 · SQL NULL)도 읽기 실패다 — 목록이 없는 것(off)으로 보지 않는다.
TEST_F(NetFilterStoreTest, UnparsableStoredValueIsReadFailureNotOff) {
  net::NetFilter(*db_).set({"deny", {{"203.0.113.0/24", ""}}});
  for (const json& bad : {json("{\"mode\":\"deny\""), json("null"), json("[]"), json("\"off\""), json(""), json("{}"),
                          json("{\"entries\":[]}"), json("{\"mode\":\"off\"}"), json(nullptr)}) {
    SCOPED_TRACE(bad.dump());
    db_->exec("UPDATE settings SET value=? WHERE key='netfilter'", {bad});  // 알림 없이(서버 밖에서 바뀐 것처럼)
    net::NetFilter f(*db_);
    EXPECT_FALSE(f.admit("198.51.100.1", "rest"));
    EXPECT_TRUE(f.admit("127.0.0.1", "rest"));
    EXPECT_FALSE(f.selfTest().ok);
    EXPECT_FALSE(f.selfTest().ok);  // 다시 읽어도 깨져 있으면 계속 실패
  }
  // 행이 없으면 목록이 없는 것이다.
  db_->exec("DELETE FROM settings WHERE key='netfilter'");
  net::NetFilter none(*db_);
  EXPECT_TRUE(none.admit("198.51.100.1", "rest"));
  EXPECT_TRUE(none.selfTest().ok);
}

// 자체시험은 저장값만이 아니라 실제로 쓰고 있는 목록과 견준다.
TEST_F(NetFilterStoreTest, SelfTestComparesStoredListWithTheOneInUse) {
  net::NetFilter f(*db_);
  f.set({"deny", {{"203.0.113.0/24", ""}}});
  EXPECT_TRUE(f.selfTest().ok);
  db_->exec("UPDATE settings SET value=? WHERE key='netfilter'", {R"({"mode":"deny","entries":[{"cidr":"198.51.100.0/24","label":""}]})"});
  EXPECT_TRUE(f.admit("198.51.100.1", "rest"));  // 알림이 없어 옛 목록
  EXPECT_FALSE(f.selfTest().ok);
  EXPECT_FALSE(f.admit("198.51.100.1", "rest"));  // 자체시험이 다시 읽었다
  EXPECT_TRUE(f.selfTest().ok);
}

// 읽기가 잠깐 실패했으면 저장 값이 멀쩡해도 자체시험이 한 번 실패로 알리고, 그때 다시 읽는다.
TEST_F(NetFilterStoreTest, TransientReadFailureIsReportedOnceAndRetried) {
  net::NetFilter(*db_).set({"deny", {{"203.0.113.0/24", ""}}});
  db_->exec("ALTER TABLE settings RENAME TO settings_x");
  net::NetFilter f(*db_);
  db_->exec("ALTER TABLE settings_x RENAME TO settings");
  EXPECT_FALSE(f.admit("198.51.100.1", "rest"));  // 루프백만
  EXPECT_FALSE(f.selfTest().ok);
  EXPECT_TRUE(f.admit("198.51.100.1", "rest"));
  EXPECT_FALSE(f.admit("203.0.113.5", "rest"));
  EXPECT_TRUE(f.selfTest().ok);
}

// ---- REST: TLS ApiServer 에 수락 훅을 걸고 PUT · 끊김을 본다.
class NetFilterRestTest : public NetFilterStoreTest {
 protected:
  void SetUp() override {
    NetFilterStoreTest::SetUp();
    auth::AuthOptions ao;
    ao.password_iterations = 1000;
    ao.background = false;
    auth_ = std::make_unique<auth::AuthService>(*db_, ao);
    perms_ = std::make_unique<auth::PermissionEvaluator>(*db_);
    auth_->bootstrapAdmin(kAdminPw);
    filter_ = std::make_unique<net::NetFilter>(*db_);
    filter_->setAudit(audit_.get());

    struct NoWrap : nvr::tls::IKeyWrap {
      std::vector<uint8_t> wrap(std::span<const uint8_t> p) override { return {p.begin(), p.end()}; }
      kcrypto::SecretBytes unwrap(std::span<const uint8_t> w) override { return {w.data(), w.size()}; }
    } no_wrap;
    auto bundle = nvr::tls::CertStore(dir_.path() / "tls", no_wrap).selfSign({"localhost", {"127.0.0.1"}}, 1);
    ca_ = bundle.chain_pem;
    nvr::tls::TlsConfig sc;
    sc.cert_pem = bundle.chain_pem;
    sc.key_pem = std::move(bundle.key_pem);
    api_ = std::make_unique<api::ApiServer>(*auth_, nvr::tls::TlsProvider::create(sc));
    api_->setAudit(audit_.get());
    api_->setAcceptFilter([this](const std::string& ip) { return filter_->admit(ip, "rest"); });
    ctx_.db = db_.get();
    ctx_.auth = auth_.get();
    ctx_.perms = perms_.get();
    ctx_.audit = audit_.get();
    ctx_.netfilter = filter_.get();
    api::registerCoreRoutes(*api_, ctx_);
    ASSERT_TRUE(api_->start("127.0.0.1", nvr::test::allocatePort()));
    std::string err;
    auto r = auth_->login("admin", kAdminPw, "127.0.0.1", &err);
    ASSERT_TRUE(r) << err;
    token_ = r->first;
    nvr::tls::TlsConfig tc;
    tc.ca_pem = ca_;
    client_tls_ = nvr::tls::TlsProvider::create(tc);
  }
  void TearDown() override {
    if (api_) api_->stop();
  }

  httplib::Result put(const json& body) {
    httplib::SSLClient cli("127.0.0.1", api_->port());
    cli.enable_server_certificate_verification(false);
    cli.set_connection_timeout(5);
    cli.set_read_timeout(15);
    return cli.Put("/api/v1/system/netfilter", {{"Authorization", "Bearer " + token_}}, body.dump(),
                   "application/json");
  }

  // TCP 를 잇고 TLS ClientHello 처럼 바이트를 보낸 뒤, 서버가 아무것도 보내지 않고 닫는가(EOF 까지 받은 바이트 수).
  // 서버가 닫지 않고 기다리면(받아들였으면) -1.
  int bytesBeforeClose() {
    asio::io_context io;
    asio::ip::tcp::socket s(io);
    s.connect({asio::ip::make_address("127.0.0.1"), api_->port()});
    // TLS 1.2 ClientHello 의 레코드 머리 + 쓰레기 — 받아들인 서버라면 alert 를 보내고 닫는다(바이트 > 0).
    const uint8_t hello[] = {0x16, 0x03, 0x01, 0x00, 0x05, 0x01, 0x00, 0x00, 0x01, 0x00};
    asio::error_code ec;
    asio::write(s, asio::buffer(hello), ec);
    int got = 0;
    std::array<uint8_t, 512> buf{};
    s.non_blocking(true);
    const auto end = std::chrono::steady_clock::now() + 5s;
    while (std::chrono::steady_clock::now() < end) {
      const size_t n = s.read_some(asio::buffer(buf), ec);
      if (ec == asio::error::would_block) {
        std::this_thread::sleep_for(10ms);
        continue;
      }
      if (ec) return got;  // eof · reset
      got += static_cast<int>(n);
    }
    return -1;
  }

  bool handshake() {
    asio::io_context io;
    asio::ssl::stream<asio::ip::tcp::socket> s(io, client_tls_->asioClientContext());
    asio::error_code ec;
    s.next_layer().connect({asio::ip::make_address("127.0.0.1"), api_->port()}, ec);
    if (!ec) s.handshake(asio::ssl::stream_base::client, ec);
    return !ec;
  }

  std::unique_ptr<auth::AuthService> auth_;
  std::unique_ptr<auth::PermissionEvaluator> perms_;
  std::unique_ptr<net::NetFilter> filter_;
  std::unique_ptr<api::ApiServer> api_;
  std::shared_ptr<nvr::tls::TlsProvider> client_tls_;
  api::RouteContext ctx_;
  std::string ca_, token_;
};

TEST_F(NetFilterRestTest, PutRejectsSelfLockoutAndAudits) {
  // 자기(127.0.0.1)를 막는 deny · 자기가 빠진 allow 는 409 이고 바뀌지 않는다.
  auto r = put({{"mode", "deny"}, {"entries", {{{"cidr", "127.0.0.0/8"}, {"label", "루프백"}}}}});
  ASSERT_TRUE(r);
  EXPECT_EQ(r->status, 409);
  EXPECT_EQ(json::parse(r->body)["error"]["code"], "self_lockout");
  r = put({{"mode", "allow"}, {"entries", {{{"cidr", "10.0.0.0/8"}}}}});
  ASSERT_TRUE(r);
  EXPECT_EQ(r->status, 409);
  EXPECT_EQ(filter_->config().mode, "off");
  r = put({{"mode", "allow"}, {"entries", {{{"cidr", "bogus"}}}}});
  ASSERT_TRUE(r);
  EXPECT_EQ(r->status, 400);

  r = put({{"mode", "allow"}, {"entries", {{{"cidr", "127.0.0.1"}, {"label", "콘솔"}}, {{"cidr", "10.0.0.0/8"}}}}});
  ASSERT_TRUE(r);
  ASSERT_EQ(r->status, 200) << r->body;
  EXPECT_EQ(json::parse(r->body)["entries"][0]["cidr"], "127.0.0.1/32");
  EXPECT_EQ(filter_->config().mode, "allow");

  httplib::SSLClient cli("127.0.0.1", api_->port());
  cli.enable_server_certificate_verification(false);
  auto g = cli.Get("/api/v1/system/netfilter", httplib::Headers{{"Authorization", "Bearer " + token_}});
  ASSERT_TRUE(g);
  EXPECT_EQ(json::parse(g->body)["mode"], "allow");

  const auto changes = rows("netfilter.change");
  int ok = 0, denied = 0;
  for (const auto& row : changes) {
    if (row["result"] == "ok") ++ok;
    if (row["result"] == "denied" && row["reason"] == "self_lockout") ++denied;
  }
  EXPECT_EQ(ok, 1);
  EXPECT_EQ(denied, 2);
}

TEST_F(NetFilterRestTest, DropsBeforeTlsInAllowAndDenyModes) {
  ASSERT_TRUE(handshake());
  EXPECT_GT(bytesBeforeClose(), 0);  // 받아들인 서버는 잘못된 ClientHello 에 alert 를 보내고 닫는다

  // allow — 목록 밖 출발지(127.0.0.1)는 TLS 전에 끊긴다(바이트 0).
  filter_->set({"allow", {{"10.0.0.0/8", ""}}});
  EXPECT_FALSE(handshake());
  EXPECT_EQ(bytesBeforeClose(), 0);

  // deny — 목록에 든 출발지가 끊긴다.
  filter_->set({"deny", {{"127.0.0.1/32", ""}}});
  EXPECT_FALSE(handshake());
  EXPECT_EQ(bytesBeforeClose(), 0);
  filter_->set({"deny", {{"10.0.0.0/8", ""}}});
  EXPECT_TRUE(handshake());

  // 거부는 access.denied{reason:"netfilter"} — 같은 출발지는 60초에 한 행
  const auto denied = rows("access.denied");
  ASSERT_EQ(denied.size(), 1u);
  EXPECT_EQ(denied[0]["reason"], "netfilter");
  EXPECT_EQ(denied[0]["ip"], "127.0.0.1");

  filter_->set({"off", {}});
  EXPECT_TRUE(handshake());
}

// ---- Media: 수락 지점(accept_filter)이 TLS · HELLO 전에 닫는다.
class NetFilterMediaTest : public mediatest::MediaServerTest {
 protected:
  void configure(media::MediaDeps& deps) override {
    filter_ = std::make_unique<net::NetFilter>(*db_);
    deps.accept_filter = [this](const std::string& ip) { return filter_->admit(ip, "media"); };
  }
  // 서버가 곧바로 닫으면 true(받은 바이트 없이 EOF).
  bool closedImmediately() {
    asio::io_context io;
    asio::ip::tcp::socket s(io);
    s.connect({asio::ip::make_address("127.0.0.1"), server_->port()});
    s.non_blocking(true);
    std::array<uint8_t, 64> buf{};
    const auto end = std::chrono::steady_clock::now() + 2s;
    while (std::chrono::steady_clock::now() < end) {
      asio::error_code ec;
      const size_t n = s.read_some(asio::buffer(buf), ec);
      if (ec == asio::error::would_block) {
        std::this_thread::sleep_for(10ms);
        continue;
      }
      return ec && n == 0;
    }
    return false;  // HELLO 를 기다리며 열려 있다(5초 상한)
  }
  std::unique_ptr<net::NetFilter> filter_;
};

TEST_F(NetFilterMediaTest, DropsListedSourceOnAccept) {
  EXPECT_FALSE(closedImmediately());
  {
    mediatest::Client c(server_->port());
    EXPECT_TRUE(c.hello(admin_));
  }
  filter_->set({"deny", {{"127.0.0.1/32", ""}}});
  EXPECT_TRUE(closedImmediately());
  filter_->set({"allow", {{"10.0.0.0/8", ""}}});
  EXPECT_TRUE(closedImmediately());
  filter_->set({"allow", {{"127.0.0.0/8", ""}}});
  EXPECT_FALSE(closedImmediately());
}

}  // namespace
