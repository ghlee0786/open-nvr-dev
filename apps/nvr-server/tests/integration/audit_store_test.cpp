// 서버 프로세스의 감사 저장소(PRD R8.11 · 작업 목록 U5 · U6): 감사는 노드 로컬 audit.db 에 쌓이고 nvr.db 에는 새 행이 없다 ·
// 옛 데이터 폴더(nvr.db audit 표)에서 시작하면 옛 행을 audit.db 체인 뒤로 옮겨 적고 검증이 통과한다 · 용량 경보가 SSE 로
// 가고 100% 에서 감사 대상 쓰기는 503 audit_full · syslog(TLS) 를 설정하면 체크포인트가 그리로 간다.
#if defined(_MSC_VER)
#pragma warning(disable : 4996)  // 옛 API(AuditLog(Database&, key))로 옛 nvr.db 감사 행을 만든다
#elif defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif

#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>
#include <sqlite3.h>

#include <asio/ssl.hpp>

#include <atomic>
#include <csignal>
#include <fstream>
#include <regex>

#include "app/config.h"
#include "app/node_keys.h"
#include "auth/audit_log.h"
#include "nvrcore/time.h"
#include "nvrtls/tls_provider.h"
#include "server_env.h"

using namespace itest;
namespace app = nvr::server::app;

namespace {

constexpr const char* kUserPw = "Us3r!passw0rd";

std::string readText(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// SQLite 파일의 표 행 수(없는 표는 -1). 서버가 연 채로 읽는다(WAL).
int64_t countRows(const fs::path& file, const std::string& table) {
  sqlite3* db = nullptr;
  if (sqlite3_open_v2(nvr::test::utf8Path(file).c_str(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
    sqlite3_close(db);
    return -1;
  }
  sqlite3_busy_timeout(db, 5000);
  sqlite3_stmt* s = nullptr;
  int64_t n = -1;
  if (sqlite3_prepare_v2(db, ("SELECT COUNT(*) FROM " + table).c_str(), -1, &s, nullptr) == SQLITE_OK &&
      sqlite3_step(s) == SQLITE_ROW)
    n = sqlite3_column_int64(s, 0);
  sqlite3_finalize(s);
  sqlite3_close(db);
  return n;
}

// GET /events/stream 을 읽어 쌓는다(따로 스레드). keepalive(2초)마다 멈춤 여부를 본다.
class SseReader {
 public:
  SseReader(uint16_t port, const std::string& token) {
    th_ = std::thread([this, port, token] {
      const std::string ca = readText(testCert().cert);
      httplib::SSLClient cli("127.0.0.1", port);
      cli.load_ca_cert_store(ca.data(), ca.size());
      cli.set_read_timeout(30);
      cli.Get("/api/v1/events/stream", httplib::Headers{{"Authorization", "Bearer " + token}}, [this](const char* d, size_t n) {
        std::lock_guard lk(mu_);
        text_.append(d, n);
        return !stop_.load();
      });
    });
  }
  ~SseReader() {
    stop_ = true;
    th_.join();
  }
  std::string text() {
    std::lock_guard lk(mu_);
    return text_;
  }
  // event: type 의 data 줄(JSON)들
  std::vector<json> events(const std::string& type) {
    std::vector<json> out;
    const std::string t = text();
    const std::string head = "event: " + type + "\ndata: ";
    for (size_t at = t.find(head); at != std::string::npos; at = t.find(head, at + 1)) {
      const size_t from = at + head.size(), end = t.find('\n', from);
      if (end == std::string::npos) break;
      out.push_back(json::parse(t.substr(from, end - from), nullptr, false));
    }
    return out;
  }

 private:
  std::thread th_;
  std::atomic<bool> stop_{false};
  std::mutex mu_;
  std::string text_;
};

// 가짜 syslog 수신기(RFC 5425 — TLS 위의 octet-counting). 시험 인증서로 받는다.
class FakeSyslog {
 public:
  FakeSyslog() : port_(nvr::test::allocatePort()) {
    nvr::tls::TlsConfig c;
    c.cert_pem = readText(testCert().cert);
    const std::string key = readText(testCert().key);
    c.key_pem = kcrypto::SecretBytes(reinterpret_cast<const uint8_t*>(key.data()), key.size());
    tls_ = nvr::tls::TlsProvider::create(c);
    acceptor_.emplace(io_, asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), port_));
    accept();
    th_ = std::thread([this] { io_.run(); });
  }
  ~FakeSyslog() {
    io_.stop();
    th_.join();
  }
  uint16_t port() const { return port_; }
  // 연결마다 받은 바이트를 "<길이> <메시지>" 로 잘라 낸 메시지들
  std::vector<std::string> messages() {
    std::lock_guard lk(mu_);
    std::vector<std::string> out;
    for (const auto& conn : conns_) {
      size_t at = 0;
      while (at < conn->size()) {
        const size_t sp = conn->find(' ', at);
        if (sp == std::string::npos) break;
        const size_t len = std::stoul(conn->substr(at, sp - at));
        if (sp + 1 + len > conn->size()) break;
        out.push_back(conn->substr(sp + 1, len));
        at = sp + 1 + len;
      }
    }
    return out;
  }

 private:
  using Stream = asio::ssl::stream<asio::ip::tcp::socket>;
  void accept() {
    acceptor_->async_accept([this](asio::error_code ec, asio::ip::tcp::socket s) {
      if (ec) return;
      auto st = std::make_shared<Stream>(std::move(s), tls_->asioServerContext());
      st->async_handshake(asio::ssl::stream_base::server, [this, st](asio::error_code ec) {
        if (ec) return;
        auto data = std::make_shared<std::string>();
        {
          std::lock_guard lk(mu_);
          conns_.push_back(data);
        }
        read(st, data);
      });
      accept();
    });
  }
  void read(std::shared_ptr<Stream> st, std::shared_ptr<std::string> data) {
    auto buf = std::make_shared<std::array<char, 4096>>();
    st->async_read_some(asio::buffer(*buf), [this, st, data, buf](asio::error_code ec, size_t n) {
      {
        std::lock_guard lk(mu_);
        data->append(buf->data(), n);
      }
      if (!ec) read(st, data);
    });
  }

  uint16_t port_;
  std::shared_ptr<nvr::tls::TlsProvider> tls_;
  asio::io_context io_;
  std::optional<asio::ip::tcp::acceptor> acceptor_;
  std::thread th_;
  std::mutex mu_;
  std::vector<std::shared_ptr<std::string>> conns_;
};

class AuditStore : public ::testing::Test {
 protected:
  void start(const json& extra = json::object()) {
#ifndef _WIN32
    // 서버가 먼저 닫은 TLS 연결에 httplib 클라이언트가 close_notify 를 쓰면 SIGPIPE 로 시험 프로세스가 죽는다(OpenSSL BIO 는
    // MSG_NOSIGNAL 을 쓰지 않는다) — 시험 프로세스에서는 무시한다.
    std::signal(SIGPIPE, SIG_IGN);
#endif
    srv_ = std::make_unique<ServerProcess>(tmp_.path() / "srv", extra);
    ASSERT_NO_THROW(srv_->start()) << (srv_ ? srv_->output() : "");
    admin_ = srv_->login(kAdminUser, kAdminPw);
    ASSERT_FALSE(admin_.empty()) << srv_->output();
  }
  std::string userWithRoles(const std::string& name, const std::vector<std::string>& roles) {
    auto r = http(srv_->apiPort(), "POST", "/api/v1/users", admin_,
                  {{"username", name}, {"password", kUserPw}, {"roles", roles}});
    EXPECT_EQ(r.status, 201) << r.body.dump();
    return srv_->login(name, kUserPw);
  }
  json audit(const std::string& token, const std::string& query) {
    auto r = http(srv_->apiPort(), "GET", "/api/v1/audit?" + query, token);
    EXPECT_EQ(r.status, 200) << r.body.dump();
    return r.body;
  }
  json verify(const std::string& token) {
    auto r = http(srv_->apiPort(), "POST", "/api/v1/audit/verify", token, json::object());
    EXPECT_EQ(r.status, 200) << r.body.dump();
    return r.body;
  }

  nvr::test::TempDir tmp_;
  std::unique_ptr<ServerProcess> srv_;
  std::string admin_;
};

}  // namespace

TEST_F(AuditStore, ServerWritesAuditDbAndNoNewNvrDbRows) {
  ASSERT_NO_FATAL_FAILURE(start());
  const auto auditor = userWithRoles("auditor1", {"role-auditor"});
  ASSERT_FALSE(auditor.empty());
  const fs::path data = srv_->dataDir();

  // 서버가 남긴 행(시작 · 로그인 · 사용자 만들기)이 audit.db 에 있다.
  EXPECT_FALSE(audit(auditor, "action=audit.start").empty());
  const auto created = audit(auditor, "action=user.create");
  ASSERT_EQ(created.size(), 1u);
  EXPECT_EQ(created[0]["username"], kAdminUser);
  EXPECT_EQ(created[0]["category"], "perm");
  EXPECT_GT(countRows(data / "audit.db", "audit"), 3);
  EXPECT_EQ(countRows(data / "nvr.db", "audit"), 0);

  const auto v = verify(auditor);
  EXPECT_TRUE(v["ok"]);
  EXPECT_FALSE(v["empty"]);

  // 용량 · 점검 기록도 audit.db 위에서 돈다.
  auto cap = http(srv_->apiPort(), "GET", "/api/v1/audit/capacity", auditor);
  ASSERT_EQ(cap.status, 200) << cap.body.dump();
  EXPECT_EQ(cap.body["max_bytes"], int64_t{1} << 30);  // audit.max_mb 기본 1,024
  EXPECT_GT(cap.body["used_bytes"].get<int64_t>(), 0);
  EXPECT_EQ(cap.body["level"], "ok");
  auto ins = http(srv_->apiPort(), "POST", "/api/v1/audit/inspections", auditor,
                  {{"from_us", 1}, {"to_us", nvr::nowUs()}, {"scope", "전체"}, {"result", "이상 없음"}});
  ASSERT_EQ(ins.status, 201) << ins.body.dump();
  auto list = http(srv_->apiPort(), "GET", "/api/v1/audit/inspections", auditor);
  ASSERT_EQ(list.status, 200);
  ASSERT_EQ(list.body.size(), 1u);
  EXPECT_EQ(list.body[0]["inspector"], "auditor1");
  EXPECT_EQ(audit(auditor, "action=audit.inspection").size(), 1u);
  // 카드 B 의 정렬 · 쉼표 OR 조건도 audit.db 에서 같다.
  const auto both = audit(auditor, "action=user.create,audit.inspection&sort=seq&order=asc");
  ASSERT_EQ(both.size(), 2u);
  EXPECT_EQ(both[0]["action"], "user.create");
  EXPECT_EQ(both[1]["action"], "audit.inspection");
  EXPECT_EQ(countRows(data / "nvr.db", "audit"), 0);
}

TEST_F(AuditStore, LegacyDataDirRowsMoveIntoAuditDbAndTheChainVerifies) {
  ASSERT_NO_FATAL_FAILURE(start());
  srv_->kill();
  const fs::path data = srv_->dataDir();
  // audit.db 가 생기기 전의 데이터 폴더 — 감사는 nvr.db 의 옛 표에 있었다.
  for (const char* f : {"audit.db", "audit.db-wal", "audit.db-shm"}) fs::remove(data / f);
  const auto legacyWrite = [&](int n, const std::string& action) {
    ASSERT_EQ(kc_init(), KC_OK);
    std::optional<app::OpenedKeys> opened;
    try {
      opened.emplace(app::openKeys(app::loadConfig(tmp_.path() / "srv" / "nvr-server.json")));
    } catch (const std::exception& e) {
      GTEST_SKIP() << "시험 프로세스가 서버의 키 저장소를 열 수 없다: " << e.what();
    }
    const auto k = opened->keys->nodeKey(nvr::store::NodeKeyKind::Audit);
    nvr::server::auth::AuditLog legacy(*opened->db, std::vector<uint8_t>(k.key.data(), k.key.data() + k.key.size()));
    for (int i = 0; i < n; ++i) legacy.write("", "admin", action, "cam-" + std::to_string(i), "", "127.0.0.1");
  };
  legacyWrite(3, "camera.update");
  if (IsSkipped()) return;
  ASSERT_EQ(countRows(data / "nvr.db", "audit"), 3);

  ASSERT_NO_THROW(srv_->start());
  admin_ = srv_->login(kAdminUser, kAdminPw);
  const auto auditor = userWithRoles("auditor2", {"role-auditor"});
  ASSERT_FALSE(auditor.empty());
  const auto migrated = audit(auditor, "action=audit.migrate");
  ASSERT_EQ(migrated.size(), 1u) << srv_->output();
  EXPECT_EQ(migrated[0]["result"], "ok");
  EXPECT_EQ(migrated[0]["detail"]["rows"], 3);
  EXPECT_TRUE(migrated[0]["detail"]["legacy_chain_ok"]);
  const auto moved = audit(auditor, "action=camera.update&sort=seq&order=asc");
  ASSERT_EQ(moved.size(), 3u);
  EXPECT_EQ(moved[0]["detail"]["legacy"]["id"], 1);
  EXPECT_EQ(moved[0]["seq"], 1);  // 옮긴 행이 새 체인의 앞이다
  EXPECT_TRUE(verify(auditor)["ok"]);
  EXPECT_EQ(countRows(data / "nvr.db", "audit"), 3);  // 옛 표는 그대로, 새 행은 없다

  // 서버가 멈춘 동안 옛 표에 쓴 행(콘솔 명령)은 다음 시동에 이어 옮긴다 — 다시 옮기지 않는다.
  srv_->kill();
  legacyWrite(1, "netfilter.change");
  ASSERT_NO_THROW(srv_->start());
  const auto auditor2 = srv_->login("auditor2", kUserPw);
  ASSERT_FALSE(auditor2.empty());
  EXPECT_EQ(audit(auditor2, "action=audit.migrate").size(), 2u);
  EXPECT_EQ(audit(auditor2, "action=camera.update").size(), 3u);
  EXPECT_EQ(audit(auditor2, "action=netfilter.change").size(), 1u);
  const auto v = verify(auditor2);
  EXPECT_TRUE(v["ok"]) << v.dump();
}

TEST_F(AuditStore, CapacityAlarmsGoOverSseAndFullStoreRefusesAuditedWrites) {
  ASSERT_NO_FATAL_FAILURE(start({{"audit", {{"max_mb", 0.3}}}}));
  const auto auditor = userWithRoles("auditor3", {"role-auditor"});
  ASSERT_FALSE(auditor.empty());
  auto cap = [&] { return http(srv_->apiPort(), "GET", "/api/v1/audit/capacity", auditor).body; };
  ASSERT_EQ(cap()["level"], "ok") << cap().dump();

  SseReader sse(srv_->apiPort(), auditor);
  ASSERT_TRUE(waitUntil([&] { return sse.text().find(": keepalive") != std::string::npos; }, 10s));
  // 조회 조건이 긴 감사 조회(audit.view — 대상에 조건이 남는다)로 채운다. 감사 분류는 가득 찬 뒤에도 예약 영역에 쓴다.
  const std::string q = std::string(900, 'x');  // 요청 줄 상한 안
  for (int i = 0; i < 1500 && cap()["level"] != "full"; ++i)
    ASSERT_EQ(http(srv_->apiPort(), "GET", "/api/v1/audit?limit=1&q=" + q, auditor).status, 200);
  ASSERT_EQ(cap()["level"], "full") << cap().dump();

  // 70 · 90 · 100% 경보가 SSE audit_capacity 로 왔다.
  ASSERT_TRUE(waitUntil([&] { return sse.events("audit_capacity").size() >= 3; }, 10s)) << sse.text();
  std::vector<std::string> levels;
  for (const auto& e : sse.events("audit_capacity")) levels.push_back(e.value("level", ""));
  EXPECT_EQ(levels, (std::vector<std::string>{"warn", "critical", "full"}));
  EXPECT_EQ(audit(auditor, "action=audit.capacity").size(), 2u);
  EXPECT_EQ(audit(auditor, "action=audit.full").size(), 1u);

  // 감사 대상 쓰기(사용자 만들기)는 503 audit_full, 읽기 · 로그인 · 감사 조회는 된다.
  auto refused = http(srv_->apiPort(), "POST", "/api/v1/users", admin_,
                      {{"username", "late1"}, {"password", kUserPw}, {"roles", {"role-monitor"}}});
  EXPECT_EQ(refused.status, 503);
  EXPECT_EQ(refused.code(), "audit_full");
  EXPECT_EQ(http(srv_->apiPort(), "GET", "/api/v1/users", admin_).status, 200);
  EXPECT_FALSE(srv_->login(kAdminUser, kAdminPw).empty());
  EXPECT_TRUE(verify(auditor)["ok"]);
}

TEST_F(AuditStore, CheckpointsGoToTheConfiguredSyslog) {
  FakeSyslog syslog;
  ASSERT_NO_FATAL_FAILURE(
      start({{"node", {{"name", "nvr-a"}}},
             {"audit",
              {{"checkpoint_rows", 5},
               {"syslog",
                {{"host", "127.0.0.1"}, {"port", syslog.port()}, {"ca", nvr::test::utf8Path(testCert().cert)}}}}}}));
  const auto auditor = userWithRoles("auditor4", {"role-auditor"});
  ASSERT_FALSE(auditor.empty());
  ASSERT_TRUE(waitUntil([&] { return !syslog.messages().empty(); }, 20s)) << srv_->output();

  // RFC 5424: <109>1 시각 호스트 nvr-server - audit.checkpoint - {체크포인트 JSON}
  const std::string msg = syslog.messages().front();
  const std::regex head(R"(^<109>1 \S+ nvr-a nvr-server - audit\.checkpoint - (\{.*\})$)");
  std::smatch m;
  ASSERT_TRUE(std::regex_match(msg, m, head)) << msg;
  const json cp = json::parse(m[1].str());
  EXPECT_GT(cp["seq"].get<int64_t>(), 0);
  EXPECT_EQ(cp["chain_head"].get<std::string>().size(), 64u);

  // 체크포인트 머리는 그 seq 행의 chain 이고, 보낸 곳(syslog)이 audit.checkpoint 행에 남는다. 실패 행은 없다.
  const auto rows = audit(auditor, "action=audit.checkpoint&sort=seq&order=asc&limit=10000");
  ASSERT_FALSE(rows.empty());
  bool found = false;
  for (const auto& r : rows) {
    EXPECT_EQ(r["result"], "ok") << r.dump();
    if (r["seq"] == cp["seq"]) {
      found = true;
      EXPECT_EQ(r["chain"], cp["chain_head"]);
      EXPECT_EQ(r["detail"]["to"], json::array({"syslog"}));
    }
  }
  EXPECT_TRUE(found);
  EXPECT_TRUE(verify(auditor)["ok"]);
}
