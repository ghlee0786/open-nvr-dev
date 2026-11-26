// PRD R21.5 · R12.1 — 구성별 라우트 · 수신 포트(인증 구성 증명). 구성 A(단일)는 REST · Media 만 열고 /cluster/* 를 하나도
// 등록하지 않는다(인증과 상관없이 404). 구성 B(이중화)는 노드 간 포트(mTLS)를 더 연다. `nvr-server --print-routes` 의
// 출력이 apps/nvr-server/tests/certification/routes-<구성>.txt 와 같아야 한다 — 라우트를 더하거나 바꾸면 그 파일을 같은
// 커밋에서 고친다(출력을 그대로 옮긴다).
#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <sstream>

#include "nvrtls/test_pki.h"
#include "server_env.h"

using namespace itest;
namespace tpki = nvr::tls::testing;

namespace {

std::string readText(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

// --print-routes 출력에서 목록 줄만(로그 JSON 줄은 뺀다)
std::string routeLines(const std::string& out) {
  std::istringstream in(out);
  std::string line, keep;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.rfind("listen ", 0) == 0 || line.rfind("api ", 0) == 0 || line.rfind("peer ", 0) == 0) keep += line + "\n";
  }
  return keep;
}

std::string expected(const char* name) {
  std::string s = readText(fs::path(NVR_CERT_DIR) / name);
  s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
  return s;
}

std::vector<uint16_t> sorted(std::vector<uint16_t> v) {
  std::sort(v.begin(), v.end());
  return v;
}

class Routes : public ::testing::Test {
 protected:
  // 떠 있던 서버를 내린 뒤 같은 설정으로 --print-routes 를 돌린다.
  std::string printRoutes(ServerProcess& s) {
    s.kill();
    const fs::path out = s.dataDir().parent_path() / "routes.out";
    EXPECT_EQ(s.command({"--print-routes"}, "routes.out"), 0) << readText(out);
    return routeLines(readText(out));
  }

  nvr::test::TempDir tmp_;
};

}  // namespace

TEST_F(Routes, SingleConfigOpensRestAndMediaOnlyAndHasNoClusterRoutes) {
  ServerProcess s(tmp_.path() / "single");
  ASSERT_NO_THROW(s.start());
  EXPECT_TRUE(listening(s.apiPort()));
  EXPECT_TRUE(listening(s.mediaPort()));
  EXPECT_FALSE(listening(s.peerPort()));
  // 프로세스의 수신 소켓 전체가 기대 목록과 같다 — 모르는 포트를 열지 않는다(R21.5 포트).
  EXPECT_EQ(listeningPorts(s.pid()), sorted({s.apiPort(), s.mediaPort()}));
  std::string token;
  ASSERT_TRUE(waitUntil([&] { return !(token = s.login(kAdminUser, kAdminPw)).empty(); }, 30s)) << s.output();
  // 등록되지 않은 경로는 인증과 상관없이 404 다.
  for (const std::string& t : {std::string(), token}) {
    EXPECT_EQ(http(s.apiPort(), "GET", "/api/v1/cluster/status", t).status, 404);
    EXPECT_EQ(http(s.apiPort(), "POST", "/api/v1/cluster/switchover", t).status, 404);
    EXPECT_EQ(http(s.apiPort(), "GET", "/api/v1/cluster/heartbeat", t).status, 404);
  }

  const std::string got = printRoutes(s);
  EXPECT_EQ(got.find("/cluster/"), std::string::npos);
  EXPECT_EQ(got.find("listen peer_port"), std::string::npos);
  EXPECT_EQ(got, expected("routes-single.txt")) << "nvr-server --print-routes 출력:\n" << got;
}

TEST_F(Routes, HaConfigAddsMutualTlsPeerPort) {
  const auto pki = tpki::makePki(tmp_.path() / "pki", {"node-a"});
  // 피어 · 증인은 떠 있지 않아도 된다 — 이 노드의 리스너 · 라우트만 본다.
  ServerProcess s(tmp_.path() / "ha",
                  json{{"node", {{"id", "node-a"}, {"name", "node-a"}}},
                       {"cluster",
                        {{"role", "member"},
                         {"lease_ms", 3000},
                         {"heartbeat_ms", 300},
                         {"cold_start_wait_ms", 3000},
                         {"peers", {{{"node_id", "node-b"}, {"url", "https://127.0.0.1:" + std::to_string(nvr::test::allocatePort())}}}},
                         {"witness", {{"node_id", "witness"}, {"url", "https://127.0.0.1:" + std::to_string(nvr::test::allocatePort())}}}}}});
  ASSERT_EQ(s.command({"--import-node-cert", nvr::test::utf8Path(pki.nodes.at("node-a").cert), "--key",
                       nvr::test::utf8Path(pki.nodes.at("node-a").key), "--cluster-ca", nvr::test::utf8Path(pki.ca_cert)},
                      "import-node-cert.out"),
            0);
  ASSERT_NO_THROW(s.start());
  EXPECT_TRUE(listening(s.apiPort()));
  EXPECT_TRUE(listening(s.mediaPort()));
  EXPECT_TRUE(waitUntil([&] { return listening(s.peerPort()); }, 10s));
  EXPECT_EQ(listeningPorts(s.pid()), sorted({s.apiPort(), s.mediaPort(), s.peerPort()}));

  const std::string got = printRoutes(s);
  EXPECT_NE(got.find("listen peer_port mtls"), std::string::npos);
  EXPECT_NE(got.find("peer GET /api/v1/cluster/oplog"), std::string::npos);
  EXPECT_EQ(got.find("api GET /api/v1/cluster/oplog"), std::string::npos);  // 노드 간 경로는 REST 에 없다
  EXPECT_EQ(got, expected("routes-ha.txt")) << "nvr-server --print-routes 출력:\n" << got;
}

// 다른 노드 id 의 인증서는 노드 인증서로 넣지 않는다(받는 쪽이 인증서의 node_id 로 노드를 가린다).
TEST_F(Routes, ImportNodeCertRejectsOtherNodeId) {
  const auto pki = tpki::makePki(tmp_.path() / "pki", {"node-b"});
  ServerProcess s(tmp_.path() / "ha", json{{"node", {{"id", "node-a"}, {"name", "node-a"}}}});
  EXPECT_EQ(s.command({"--import-node-cert", nvr::test::utf8Path(pki.nodes.at("node-b").cert), "--key",
                       nvr::test::utf8Path(pki.nodes.at("node-b").key), "--cluster-ca", nvr::test::utf8Path(pki.ca_cert)},
                      "import-node-cert.out"),
            1);
  EXPECT_FALSE(fs::exists(s.dataDir() / "tls" / "node" / "active.pem"));
}
