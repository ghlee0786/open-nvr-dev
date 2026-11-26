// 설정 "cluster" 절(PRD R7.1 · R7.2 · R7.9) — role member|witness|archive · 옛 값 별칭 · 시간 값 검증 ·
// 노드 간 상대 {node_id, url}(mTLS — 공유 비밀 없음).
#include <gtest/gtest.h>

#include <stdexcept>

#include "cluster/cluster_config.h"

using nvr::server::cluster::parseClusterConfig;
using nlohmann::json;

TEST(ClusterConfig, DefaultsWhenMissing) {
  auto c = parseClusterConfig(nullptr);
  EXPECT_EQ(c.role, "member");
  EXPECT_EQ(c.priority, 0);
  EXPECT_FALSE(c.auto_failback);
  EXPECT_EQ(c.fenced_media_grace_s, 30);
  EXPECT_EQ(c.lease_ms, 5000);
  EXPECT_EQ(c.heartbeat_ms, 1000);
  EXPECT_EQ(c.grace_ms, 1000);
  EXPECT_EQ(c.cold_start_wait_ms, 10000);
  EXPECT_TRUE(c.peers.empty());
  EXPECT_TRUE(c.peer_ids.empty());
  EXPECT_TRUE(c.witness.empty());
  EXPECT_TRUE(c.witness_id.empty());
  EXPECT_TRUE(c.warnings.empty());
}

TEST(ClusterConfig, ReadsEveryKey) {
  auto c = parseClusterConfig({{"role", "member"},
                               {"priority", 7},
                               {"auto_failback", true},
                               {"fenced_media_grace_s", 12},
                               {"peers", {{{"node_id", "node-b"}, {"url", "https://10.0.0.2:7444"}}}},
                               {"witness", {{"node_id", "witness-1"}, {"url", "https://10.0.0.9:7444"}}},
                               {"lease_ms", 3000},
                               {"heartbeat_ms", 300},
                               {"grace_ms", 400},
                               {"cold_start_wait_ms", 5000}});
  EXPECT_EQ(c.priority, 7);
  EXPECT_TRUE(c.auto_failback);
  EXPECT_EQ(c.fenced_media_grace_s, 12);
  EXPECT_EQ(c.peers, std::vector<std::string>{"https://10.0.0.2:7444"});
  EXPECT_EQ(c.peer_ids, std::vector<std::string>{"node-b"});
  EXPECT_EQ(c.witness, "https://10.0.0.9:7444");
  EXPECT_EQ(c.witness_id, "witness-1");
  EXPECT_TRUE(c.warnings.empty());
  EXPECT_EQ(c.lease_ms, 3000);
  EXPECT_EQ(c.heartbeat_ms, 300);
  EXPECT_EQ(c.grace_ms, 400);
  EXPECT_EQ(c.cold_start_wait_ms, 5000);
  EXPECT_EQ(parseClusterConfig({{"role", "witness"}}).role, "witness");
  EXPECT_EQ(parseClusterConfig({{"role", "archive"}}).role, "archive");
}

TEST(ClusterConfig, OldRolesAreAliasesWithWarning) {
  auto p = parseClusterConfig({{"role", "primary"}});
  EXPECT_EQ(p.role, "member");
  EXPECT_EQ(p.priority, 100);
  ASSERT_EQ(p.warnings.size(), 1u);
  EXPECT_NE(p.warnings[0].find("primary"), std::string::npos);
  auto s = parseClusterConfig({{"role", "standby"}});
  EXPECT_EQ(s.role, "member");
  EXPECT_EQ(s.priority, 0);
  EXPECT_EQ(s.warnings.size(), 1u);
  // priority 를 함께 적었으면 그 값이 앞선다.
  EXPECT_EQ(parseClusterConfig({{"role", "primary"}, {"priority", 5}}).priority, 5);
}

TEST(ClusterConfig, RejectsBadValues) {
  EXPECT_THROW(parseClusterConfig({{"role", "leader"}}), std::runtime_error);
  EXPECT_THROW(parseClusterConfig({{"witness", {{"node_id", "w"}, {"url", "tcp://10.0.0.9:7444"}}}}), std::runtime_error);
  EXPECT_THROW(parseClusterConfig({{"lease_ms", 0}}), std::runtime_error);
  EXPECT_THROW(parseClusterConfig({{"lease_ms", 1000}, {"heartbeat_ms", 1000}}), std::runtime_error);
  EXPECT_THROW(parseClusterConfig({{"fenced_media_grace_s", -1}}), std::runtime_error);
  EXPECT_THROW(parseClusterConfig({{"priority", "high"}}), json::exception);
}

// 노드 간 상대는 노드 인증서의 node_id 로 받는다 — 주소만 적은 옛 형식 · 평문 주소 · 빈 node_id 는 거부한다.
TEST(ClusterConfig, PeersNeedNodeIdAndHttps) {
  EXPECT_THROW(parseClusterConfig({{"peers", {"https://10.0.0.2:7443"}}}), std::runtime_error);
  EXPECT_THROW(parseClusterConfig({{"witness", "https://10.0.0.9:7443"}}), std::runtime_error);
  EXPECT_THROW(parseClusterConfig({{"peers", {{{"node_id", "b"}, {"url", "http://10.0.0.2:7444"}}}}}), std::runtime_error);
  EXPECT_THROW(parseClusterConfig({{"peers", {{{"node_id", ""}, {"url", "https://10.0.0.2:7444"}}}}}), std::runtime_error);
  EXPECT_THROW(parseClusterConfig({{"peers", json::array({json{{"url", "https://10.0.0.2:7444"}}})}}), std::runtime_error);
}

// 공유 비밀은 없앴다 — 옛 설정의 cluster.secret 은 읽지 않고 경고만 남긴다.
TEST(ClusterConfig, SharedSecretIsIgnoredWithWarning) {
  auto c = parseClusterConfig({{"secret", "s"}});
  ASSERT_EQ(c.warnings.size(), 1u);
  EXPECT_NE(c.warnings[0].find("secret"), std::string::npos);
}
