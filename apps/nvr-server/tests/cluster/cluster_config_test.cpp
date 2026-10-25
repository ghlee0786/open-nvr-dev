// 설정 "cluster" 절(PRD R7.1 · R7.2) — role member|witness|archive · 옛 값 별칭 · 시간 값 검증.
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
  EXPECT_TRUE(c.witness.empty());
  EXPECT_TRUE(c.warnings.empty());
}

TEST(ClusterConfig, ReadsEveryKey) {
  auto c = parseClusterConfig({{"role", "member"},
                               {"priority", 7},
                               {"auto_failback", true},
                               {"fenced_media_grace_s", 12},
                               {"peers", {"https://10.0.0.2:7443"}},
                               {"witness", "https://10.0.0.9:7443"},
                               {"secret", "s"},
                               {"lease_ms", 3000},
                               {"heartbeat_ms", 300},
                               {"grace_ms", 400},
                               {"cold_start_wait_ms", 5000}});
  EXPECT_EQ(c.priority, 7);
  EXPECT_TRUE(c.auto_failback);
  EXPECT_EQ(c.fenced_media_grace_s, 12);
  EXPECT_EQ(c.peers, std::vector<std::string>{"https://10.0.0.2:7443"});
  EXPECT_EQ(c.witness, "https://10.0.0.9:7443");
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
  EXPECT_THROW(parseClusterConfig({{"witness", "tcp://10.0.0.9:7443"}}), std::runtime_error);
  EXPECT_THROW(parseClusterConfig({{"lease_ms", 0}}), std::runtime_error);
  EXPECT_THROW(parseClusterConfig({{"lease_ms", 1000}, {"heartbeat_ms", 1000}}), std::runtime_error);
  EXPECT_THROW(parseClusterConfig({{"fenced_media_grace_s", -1}}), std::runtime_error);
  EXPECT_THROW(parseClusterConfig({{"priority", "high"}}), json::exception);
}
