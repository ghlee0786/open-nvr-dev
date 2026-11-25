// PRD R7.10 · R7.9 — 서버 프로세스 셋(A · B 는 cluster.role=member, W 는 cluster.role=witness 인 nvr-server):
// 둘 다 standby 로 시작해 찬 시동으로 A 만 Active · oplog 복제 · 로그인 응답의 노드 목록 · A 종료 → B 가 증인 표로 승격 ·
// 증인이 없으면 승격하지 않음. 노드 사이는 노드 간 포트(peer_port)의 mTLS 다 — 노드 인증서는 시험 PKI 를
// nvr-server --import-node-cert 로 넣는다. 다른 CA · 피어 목록 밖 node_id · 옛 공유 비밀 헤더는 어디서도 통하지 않는다.
// 임대 · 하트비트는 설정으로 줄인다.
#include <gtest/gtest.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

#include <sqlite3.h>

#include <algorithm>
#include <fstream>
#include <sstream>

#include "nvrtls/test_pki.h"
#include "server_env.h"

using namespace itest;
namespace tpki = nvr::tls::testing;

namespace {

constexpr int kLeaseMs = 3000, kGraceMs = 500;
const httplib::Headers kOldSecretHeader{{"X-NVR-Cluster-Secret", "cluster-secret-1"}};

std::string httpsUrl(uint16_t port) { return "https://127.0.0.1:" + std::to_string(port); }

// 시험용 시간 상수(운영 기본값 5초 · 1초 · 1초 · 10초)
json clusterTimes(json c) {
  c["lease_ms"] = kLeaseMs;
  c["heartbeat_ms"] = 300;
  c["grace_ms"] = kGraceMs;
  c["cold_start_wait_ms"] = 3000;
  return c;
}

json endpoint(const std::string& node, uint16_t peer_port) { return {{"node_id", node}, {"url", httpsUrl(peer_port)}}; }

// as 의 노드 인증서(시험 PKI 파일)로 노드 간 포트에 요청한다. TLS 가 끊기면 status 0.
Reply peerHttp(uint16_t port, const tpki::PemPair& as, const fs::path& ca, const std::string& path,
               const httplib::Headers& headers = {}) {
  httplib::SSLClient cli("127.0.0.1", port, nvr::test::utf8Path(as.cert), nvr::test::utf8Path(as.key));
  std::ifstream in(ca, std::ios::binary);
  const std::string pem((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  cli.load_ca_cert_store(pem.data(), pem.size());
  cli.set_connection_timeout(5);
  cli.set_read_timeout(15);
  auto r = cli.Get(path, headers);
  Reply out;
  if (!r) return out;
  out.status = r->status;
  out.body = json::parse(r->body, nullptr, false);
  return out;
}

// pair 의 인증서를 같은 CA 가 서명한 "한 시간 전에 끝난" 인증서로 바꿔 <이름>.expired.crt 에 쓴다(키는 그대로).
tpki::PemPair expiredCopy(const tpki::PemPair& pair, const tpki::Pki& pki) {
  auto open = [](const fs::path& p, const char* mode) { return BIO_new_file(nvr::test::utf8Path(p).c_str(), mode); };
  BIO* c = open(pair.cert, "rb");
  BIO* k = open(pki.ca_key, "rb");
  X509* x = c ? PEM_read_bio_X509(c, nullptr, nullptr, nullptr) : nullptr;
  EVP_PKEY* ca = k ? PEM_read_bio_PrivateKey(k, nullptr, nullptr, nullptr) : nullptr;
  tpki::PemPair out{fs::path(pair.cert).replace_extension(".expired.crt"), pair.key};
  bool ok = x && ca && X509_gmtime_adj(X509_getm_notAfter(x), -3600) && X509_sign(x, ca, EVP_sha256()) > 0;
  BIO* w = ok ? open(out.cert, "wb") : nullptr;
  ok = w && PEM_write_bio_X509(w, x) == 1;
  BIO_free(w);
  BIO_free(k);
  BIO_free(c);
  X509_free(x);
  EVP_PKEY_free(ca);
  if (!ok) throw std::runtime_error("만료 인증서를 만들지 못했다");
  return out;
}

class Failover : public ::testing::Test {
 protected:
  // 노드 인증서를 넣는다 — 서버를 처음 띄우기 전에(데이터 폴더 · 키도 이때 만든다).
  void importNodeCert(ServerProcess& s, const std::string& node) {
    const auto& pair = pki_.nodes.at(node);
    ASSERT_EQ(s.command({"--import-node-cert", nvr::test::utf8Path(pair.cert), "--key", nvr::test::utf8Path(pair.key),
                         "--cluster-ca", nvr::test::utf8Path(pki_.ca_cert)},
                        "import-node-cert.out"),
              0);
  }

  // 증인을 띄우고, A(priority 100)를 띄워 그 kek.bin 을 B 에 복사한 뒤 B 를 띄운다. A 가 찬 시동으로 Active 가 되어
  // admin 을 만들 때까지 기다린다.
  void startAll() {
    const uint16_t pw = nvr::test::allocatePort(), pa = nvr::test::allocatePort(), pb = nvr::test::allocatePort();
    const uint16_t qa = nvr::test::allocatePort(), qb = nvr::test::allocatePort();  // 노드 간 포트
    w_ = std::make_unique<ServerProcess>(
        tmp_.path() / "w",
        json{{"peer_port", pw},
             {"node", {{"id", "witness"}, {"name", "witness"}}},
             {"cluster", clusterTimes({{"role", "witness"}, {"peers", {endpoint("node-a", qa), endpoint("node-b", qb)}}})}});
    auto config = [&](const char* node, uint16_t self, uint16_t self_peer, const char* peer, uint16_t peer_port,
                      int priority) {
      return json{{"api_port", self},
                  {"peer_port", self_peer},
                  {"node", {{"id", node}, {"name", node}}},
                  {"cluster", clusterTimes({{"role", "member"},
                                            {"priority", priority},
                                            {"peers", {endpoint(peer, peer_port)}},
                                            {"witness", endpoint("witness", pw)}})}};
    };
    a_ = std::make_unique<ServerProcess>(tmp_.path() / "a", config("node-a", pa, qa, "node-b", qb, 100));
    b_ = std::make_unique<ServerProcess>(tmp_.path() / "b", config("node-b", pb, qb, "node-a", qa, 0));
    // 노드마다 키를 만든 직후에 띄운다 — 이 환경의 KWK(systemd-creds 자격)는 기계에 하나라서 다음 노드의 키를 만들면
    // 앞 노드는 다시 열 수 없다(떠 있는 프로세스는 KEK 를 이미 열었다).
    ASSERT_NO_FATAL_FAILURE(importNodeCert(*w_, "witness"));
    ASSERT_NO_THROW(w_->start());
    ASSERT_NO_FATAL_FAILURE(importNodeCert(*a_, "node-a"));
    ASSERT_NO_THROW(a_->start());
    // 시작은 언제나 standby 다 — priority 가 높아도 임대를 얻기 전에는 Active 가 아니다(R7.1).
    EXPECT_NE(heartbeat(*a_)["state"], "active");
    fs::create_directories(b_->dataDir() / "keys");
    fs::copy_file(a_->dataDir() / "keys" / "kek.bin", b_->dataDir() / "keys" / "kek.bin",
                  fs::copy_options::skip_existing);
    ASSERT_NO_FATAL_FAILURE(importNodeCert(*b_, "node-b"));
    ASSERT_NO_THROW(b_->start());
    json hb;
    ASSERT_TRUE(waitUntil([&] { return (hb = heartbeat(*a_))["state"] == "active"; }, 30s)) << hb.dump() << a_->output();
    EXPECT_EQ(hb["epoch"], 1);
    json resp;
    ASSERT_TRUE(waitUntil([&] { return !(admin_a_ = a_->login(kAdminUser, kAdminPw, &resp)).empty(); }, 30s))
        << resp.dump() << "\n" << a_->output();
  }

  // 하트비트는 노드 간 포트에서 상대 노드의 인증서로만 읽힌다(A 는 node-b, 나머지는 node-a 로 묻는다).
  json heartbeat(ServerProcess& s) {
    const auto& as = pki_.nodes.at(&s == a_.get() || !b_ ? "node-b" : "node-a");
    return peerHttp(s.peerPort(), as, pki_.ca_cert, "/api/v1/cluster/heartbeat").body;
  }

  // admin 이 B 로 복제되어 B 에서 로그인할 수 있을 때까지(B 는 admin 을 따로 만들지 않는다)
  std::string waitAdminOnB() {
    std::string t;
    waitUntil([&] { return !(t = b_->login(kAdminUser, kAdminPw)).empty(); }, 20s);
    return t;
  }

  nvr::test::TempDir tmp_;
  tpki::Pki pki_ = tpki::makePki(tmp_.path() / "pki", {"node-a", "node-b", "node-x", "witness"});
  std::unique_ptr<ServerProcess> w_, a_, b_;
  std::string admin_a_;
};

}  // namespace

TEST_F(Failover, ReplicatesToStandbyAndPromotesWhenWitnessIsVisible) {
  ASSERT_NO_FATAL_FAILURE(startAll());
  const uint16_t pa = a_->apiPort(), pb = b_->apiPort();

  // A 에 지역 · 카메라 · 사용자를 만든다.
  auto region = http(pa, "POST", "/api/v1/regions", admin_a_, {{"name", "본관동"}});
  ASSERT_EQ(region.status, 201) << region.body.dump();
  // 카메라 등록 대상은 카메라 대역 안이어야 한다(R15)
  ASSERT_EQ(http(pa, "PUT", "/api/v1/system/camera-subnets", admin_a_, {{"subnets", nlohmann::json::array({"10.0.0.0/8"})}}).status, 200);
  auto camera = http(pa, "POST", "/api/v1/cameras", admin_a_,
                     {{"name", "정문"}, {"host", "10.0.0.1"}, {"region_id", region.body["id"]}, {"recording", {{"mode", "off"}}}});
  ASSERT_EQ(camera.status, 201) << camera.body.dump();
  const std::string kOperPw = "Oper1!pass";
  auto user = http(pa, "POST", "/api/v1/users", admin_a_,
                   {{"username", "oper1"}, {"password", kOperPw}, {"roles", {"role-operator"}}});
  ASSERT_EQ(user.status, 201) << user.body.dump();

  // B 로 복제된다 — 새 사용자로 B 에 로그인하고, 지역 · 카메라가 보인다.
  std::string oper_b;
  ASSERT_TRUE(waitUntil([&] { return !(oper_b = b_->login("oper1", kOperPw)).empty(); }, 20s)) << b_->output();
  const std::string admin_b = waitAdminOnB();
  ASSERT_FALSE(admin_b.empty());
  auto regions = http(pb, "GET", "/api/v1/regions", admin_b).body;
  ASSERT_TRUE(regions.is_array());
  EXPECT_TRUE(std::any_of(regions.begin(), regions.end(), [&](const json& r) { return r["id"] == region.body["id"]; }));
  auto cams = http(pb, "GET", "/api/v1/cameras", oper_b).body;
  ASSERT_EQ(cams.size(), 1u) << cams.dump();
  EXPECT_EQ(cams[0]["id"], camera.body["id"]);

  // 로그인 응답의 cluster.nodes 에 두 노드와 실행 상태가 있다(주소는 클라이언트가 쓰는 REST 주소).
  json resp;
  ASSERT_TRUE(waitUntil(
      [&] {
        a_->login(kAdminUser, kAdminPw, &resp);
        const json& nodes = resp["cluster"]["nodes"];
        if (!nodes.is_array() || nodes.size() != 2) return false;
        bool a = false, b = false;
        for (const auto& n : nodes) {
          a = a || (n["id"] == "node-a" && n["role"] == "active" && n["url"] == a_->url());
          b = b || (n["id"] == "node-b" && n["role"] == "standby" && n["url"] == b_->url());
        }
        return a && b;
      },
      10s))
      << resp.dump();
  EXPECT_EQ(heartbeat(*b_)["state"], "standby");
  EXPECT_EQ(heartbeat(*b_)["epoch"], 1);
  // Standby 는 쓰기를 받지 않는다.
  EXPECT_EQ(http(pb, "POST", "/api/v1/regions", admin_b, {{"name", "별관"}}).code(), "not_active");

  // A 를 죽이면 A 에게 한 약속이 끝난 뒤 B 가 자기 표 + 증인 표로 epoch 2 를 얻는다.
  a_->kill();
  json hb;
  ASSERT_TRUE(waitUntil([&] { return (hb = heartbeat(*b_))["state"] == "active"; }, 30s)) << hb.dump();
  EXPECT_EQ(hb["epoch"], 2);
  auto health = http(pb, "GET", "/api/v1/system/health", admin_b);
  EXPECT_EQ(health.body["role"], "active");
  EXPECT_EQ(health.body["epoch"], 2);
  auto write = http(pb, "POST", "/api/v1/regions", admin_b, {{"name", "별관"}});
  EXPECT_EQ(write.status, 201) << write.body.dump();
}

TEST_F(Failover, StandbyDoesNotPromoteWithoutWitness) {
  ASSERT_NO_FATAL_FAILURE(startAll());
  const std::string admin_b = waitAdminOnB();
  ASSERT_FALSE(admin_b.empty()) << b_->output();
  ASSERT_TRUE(waitUntil([&] { return heartbeat(*b_)["epoch"] == 1; }, 10s));

  w_->kill();
  a_->kill();
  // 임대(L + Δ)를 두 번 넘게 지켜봐도 Standby(또는 획득 시도 중)로 남는다 — 증인 표 없이는 epoch 가 오르지 않는다.
  const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds((kLeaseMs + kGraceMs) * 2);
  while (std::chrono::steady_clock::now() < until) {
    ASSERT_NE(heartbeat(*b_)["state"], "active");
    std::this_thread::sleep_for(200ms);
  }
  EXPECT_EQ(heartbeat(*b_)["epoch"], 1);
  auto write = http(b_->apiPort(), "POST", "/api/v1/regions", admin_b, {{"name", "별관"}});
  EXPECT_EQ(write.status, 503);
  EXPECT_EQ(write.code(), "not_active");
}

// 노드 간 포트(R7.9 · R17.4): 피어 목록의 노드 인증서만 받는다 — 다른 CA · 목록 밖 node_id · 인증서 없는 옛 공유 비밀
// 요청은 TLS 에서 끊기고, REST(7443)에는 노드 간 경로가 없다(404). 증인은 노드 간 포트 하나만 연다.
TEST_F(Failover, NodeLinkAcceptsOnlyListedNodeCertificates) {
  ASSERT_NO_FATAL_FAILURE(startAll());
  const auto other = tpki::makePki(tmp_.path() / "other-pki", {"node-b"});  // 다른 사이트 CA, 같은 node_id
  const uint16_t qa = a_->peerPort();
  EXPECT_EQ(peerHttp(qa, pki_.nodes.at("node-b"), pki_.ca_cert, "/api/v1/cluster/oplog?after=0").status, 200);
  EXPECT_EQ(peerHttp(qa, other.nodes.at("node-b"), pki_.ca_cert, "/api/v1/cluster/oplog?after=0").status, 0);
  EXPECT_EQ(peerHttp(qa, pki_.nodes.at("node-x"), pki_.ca_cert, "/api/v1/cluster/oplog?after=0").status, 0);
  // 만료된 노드 인증서 — 같은 CA · 같은 node_id 여도 끊긴다.
  EXPECT_EQ(peerHttp(qa, expiredCopy(pki_.nodes.at("node-b"), pki_), pki_.ca_cert, "/api/v1/cluster/oplog?after=0").status, 0);
  // 거절한 까닭이 로그에 남는다(노드 · 사유만 — 목록 밖 node-x · 검증에 실패한 상대는 "-").
  auto logged = [&](const std::string& node, const std::string& reason) {
    for (const auto& l : a_->logLines())
      if (l.value("event", "") == "cluster.peer_fault" && l.value("dir", "") == "in" && l.value("node", "") == node &&
          l.value("reason", "") == reason)
        return true;
    return false;
  };
  EXPECT_TRUE(waitUntil([&] { return logged("node-x", "not_listed") && logged("-", "cert_untrusted"); }, 10s)) << a_->output();
  {
    httplib::SSLClient raw("127.0.0.1", qa);  // 클라이언트 인증서 없이 옛 공유 비밀 헤더만
    raw.enable_server_certificate_verification(false);
    raw.set_connection_timeout(5);
    EXPECT_FALSE(raw.Get("/api/v1/cluster/oplog?after=0", kOldSecretHeader));
  }
  for (const char* path : {"/api/v1/cluster/oplog?after=0", "/api/v1/cluster/heartbeat", "/api/v1/cluster/snapshot"}) {
    auto r = http(a_->apiPort(), "GET", path, {}, nullptr, kOldSecretHeader);
    EXPECT_EQ(r.status, 404) << path;
    EXPECT_EQ(r.code(), "not_found") << path;
  }
  // 사용자 경로(status)는 REST 에 있다.
  EXPECT_EQ(http(a_->apiPort(), "GET", "/api/v1/cluster/status", admin_a_).status, 200);

  // 증인: REST · Media 없이 노드 간 포트만, member 의 인증서로만.
  EXPECT_FALSE(listening(w_->apiPort()));
  EXPECT_FALSE(listening(w_->mediaPort()));
  EXPECT_EQ(listeningPorts(w_->pid()), std::vector<uint16_t>{w_->peerPort()});
  EXPECT_EQ(peerHttp(w_->peerPort(), pki_.nodes.at("node-a"), pki_.ca_cert, "/api/v1/system/health").status, 200);
  EXPECT_EQ(peerHttp(w_->peerPort(), pki_.nodes.at("node-x"), pki_.ca_cert, "/api/v1/system/health").status, 0);
}

// 이중 장애 비상 수단(R7.2): 피어 · 증인이 모두 없어 standby 로 남은 노드를 `nvr-server cluster force-active` 로 강제
// 승격한다 — 로컬 nvr.db 에 epoch + 1 을 남기고, 다시 뜬 서버가 그 epoch 의 Active 가 되며 감사를 남긴다.
TEST_F(Failover, ForceActiveCommandPromotesLoneNode) {
  const uint16_t dead_peer = nvr::test::allocatePort(), dead_witness = nvr::test::allocatePort();
  ServerProcess a(tmp_.path() / "a",
                  json{{"node", {{"id", "node-a"}, {"name", "node-a"}}},
                       {"cluster", clusterTimes({{"role", "member"},
                                                 {"peers", {endpoint("node-b", dead_peer)}},
                                                 {"witness", endpoint("witness", dead_witness)}})}});
  ASSERT_NO_FATAL_FAILURE(importNodeCert(a, "node-a"));
  ASSERT_NO_THROW(a.start());
  EXPECT_EQ(heartbeat(a)["state"], "standby");
  a.kill();

  const std::string config = nvr::test::utf8Path(tmp_.path() / "a" / "nvr-server.json");
  auto run = [&](std::vector<std::string> args) {
    args.insert(args.begin(), {"--config", config});
    // 로컬 관리 명령의 OS 관리자 확인을 시험에서만 통과시킨다(개발 판만 따른다).
    nvr::test::Process p(fs::path(NVR_SERVER_EXE), args, tmp_.path() / "force.out", {{"NVR_TEST_ASSUME_LOCAL_ADMIN", "1"}});
    return p.wait(60000);
  };
  EXPECT_EQ(run({"cluster", "force-active"}), 2);                      // 사유 없음
  EXPECT_EQ(run({"--reason", "사유만"}), 2);                            // force-active 없이 --reason
  EXPECT_EQ(run({"cluster", "force-active", "--reason", "B · 증인 동시 장애"}), 0);

  ASSERT_NO_THROW(a.start());
  json hb;
  ASSERT_TRUE(waitUntil([&] { return (hb = heartbeat(a))["state"] == "active"; }, 30s)) << hb.dump() << a.output();
  EXPECT_EQ(hb["epoch"], 1);
  std::string token;
  ASSERT_TRUE(waitUntil([&] { return !(token = a.login(kAdminUser, kAdminPw)).empty(); }, 30s)) << a.output();
  EXPECT_EQ(http(a.apiPort(), "POST", "/api/v1/regions", token, {{"name", "별관"}}).status, 201);
  // 서버가 강제 요청을 적용하며 남긴 줄(감사 행은 프로세스 안 시험이 본다)
  const auto lines = a.logLines();
  EXPECT_TRUE(std::any_of(lines.begin(), lines.end(), [](const json& l) {
    return l.value("event", "") == "cluster.force_active" && l.value("epoch", 0) == 1;
  }));
}

// 정확성 재리뷰 N2: 업그레이드 대역 채움(결정 P(2))은 settings(복제 테이블)를 쓰므로 Active 만 한다 — Standby 는 표시를 남겨
// 두고, Active 가 된 뒤에 한 번 한다.
TEST_F(Failover, UpgradeSubnetSeedRunsOnlyWhenActive) {
  // 카드 H 뒤 이중화 구성은 노드 인증서(mTLS)로만 뜬다 — 외톨이 노드도 ForceActiveCommandPromotesLoneNode 와 같은 방식.
  const uint16_t dead_peer = nvr::test::allocatePort(), dead_witness = nvr::test::allocatePort();
  ServerProcess a(tmp_.path() / "a",
                  json{{"node", {{"id", "node-a"}, {"name", "node-a"}}},
                       {"cluster", clusterTimes({{"role", "member"},
                                                 {"peers", {endpoint("node-b", dead_peer)}},
                                                 {"witness", endpoint("witness", dead_witness)}})}});
  ASSERT_NO_FATAL_FAILURE(importNodeCert(a, "node-a"));
  ASSERT_NO_THROW(a.start());
  a.kill();
  // 업그레이드 표시(마이그레이션 0303 이 남기는 것)를 서버 밖에서 넣는다 — upgrade_tasks 는 설정 MAC 보호 대상이 아니다.
  auto sql = [&](const std::string& q) {
    sqlite3* db = nullptr;
    EXPECT_EQ(sqlite3_open(nvr::test::utf8Path(a.dataDir() / "nvr.db").c_str(), &db), SQLITE_OK);
    sqlite3_busy_timeout(db, 10000);
    int rows = 0;
    EXPECT_EQ(sqlite3_exec(db, q.c_str(), [](void* n, int, char**, char**) { ++*static_cast<int*>(n); return 0; }, &rows,
                           nullptr),
              SQLITE_OK)
        << sqlite3_errmsg(db);
    sqlite3_close(db);
    return rows;
  };
  sql("INSERT INTO upgrade_tasks(name) VALUES('camera_subnets_seed')");
  auto seeded = [&] {
    const auto lines = a.logLines();
    return std::any_of(lines.begin(), lines.end(),
                       [](const json& l) { return l.value("event", "") == "camera_subnets.upgrade_seed"; });
  };

  ASSERT_NO_THROW(a.start());  // Standby — 채우지 않는다
  std::this_thread::sleep_for(std::chrono::milliseconds(kLeaseMs + kGraceMs));
  EXPECT_NE(heartbeat(a)["state"], "active");  // standby 또는 획득 시도 중(candidate)
  EXPECT_FALSE(seeded());
  a.kill();
  EXPECT_EQ(sql("SELECT name FROM upgrade_tasks WHERE name = 'camera_subnets_seed'"), 1);

  const std::string config = nvr::test::utf8Path(tmp_.path() / "a" / "nvr-server.json");
  nvr::test::Process p(fs::path(NVR_SERVER_EXE),
                       {"--config", config, "cluster", "force-active", "--reason", "시험"}, tmp_.path() / "force.out",
                       {{"NVR_TEST_ASSUME_LOCAL_ADMIN", "1"}});  // 로컬 관리 명령(개발 판만 따른다, 배정 8 R3)
  ASSERT_EQ(p.wait(60000), 0);
  ASSERT_NO_THROW(a.start());
  ASSERT_TRUE(waitUntil([&] { return heartbeat(a)["state"] == "active"; }, 30s)) << a.output();
  ASSERT_TRUE(waitUntil(seeded, 10s)) << a.output();
  a.kill();
  EXPECT_EQ(sql("SELECT name FROM upgrade_tasks WHERE name = 'camera_subnets_seed'"), 0);
}

// 노드 인증서가 없는 이중화 구성은 뜨지 않는다 — 공유 비밀로 돌아가는 길이 없다.
TEST_F(Failover, ClusterConfigWithoutNodeCertificateRefusesToStart) {
  ServerProcess a(tmp_.path() / "a",
                  json{{"node", {{"id", "node-a"}, {"name", "node-a"}}},
                       {"cluster", clusterTimes({{"role", "member"},
                                                 {"secret", "cluster-secret-1"},
                                                 {"peers", {endpoint("node-b", nvr::test::allocatePort())}}})}});
  EXPECT_THROW(a.start(), std::runtime_error);
  const auto lines = a.logLines();
  EXPECT_TRUE(std::any_of(lines.begin(), lines.end(),
                          [](const json& l) { return l.value("event", "") == "server.node_cert_missing"; }))
      << a.output();
}
