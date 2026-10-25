// 서비스 호스트(PRD R22.1 · 작업 목록 O12): 실행 계정 확인 · 고정 규칙 이름 · ACL · 방화벽 계획 · 와치독 · 비정상 종료 감사.
// 실제 서비스 등록 · 방화벽 변경은 하지 않는다 — 계획(순수 함수)과 가짜 IHostProbe 만 본다.
#include "app/service_host.h"

#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <atomic>
#include <fstream>
#include <set>

#include "auth/audit_log.h"
#include "fake_host_probe.h"
#include "nvrstore/event_index.h"
#include "support/test_support.h"

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace nvr::server;
using namespace nvr::server::app;

namespace {

const nvr::Edition kInstalled(nvr::EditionKind::Installed);

Config portsConfig(const fs::path& data_dir) {
  Config cfg;
  cfg.data_dir = data_dir;
  const auto p = kInstalled.defaultPorts();
  cfg.api_port = p.rest;
  cfg.media_port = p.media;
  cfg.peer_port = p.peer;
  return cfg;
}

}  // namespace

TEST(ServicePreflight, RefusesLocalSystem) {
  FakeHostProbe probe;
  probe.account_value.name = "NT AUTHORITY\\SYSTEM";
  probe.account_value.local_system = true;
  EXPECT_EQ(servicePreflight(Config{}, probe), 1);
}

TEST(ServicePreflight, AcceptsVirtualServiceAccount) {
  FakeHostProbe probe;
  probe.account_value.name = serviceAccountName(kInstalled);
  probe.account_value.service_account = true;
  EXPECT_EQ(servicePreflight(Config{}, probe), 0);
}

TEST(ServiceFirewall, RuleNamesAreFixedAndComeFromEdition) {
  const auto names = expectedFirewallRuleNames(kInstalled);
  ASSERT_EQ(names.size(), 3u);
  EXPECT_EQ(std::set<std::string>(names.begin(), names.end()).size(), 3u);
  for (const auto& n : names) EXPECT_EQ(n.rfind(kInstalled.productName() + " ", 0), 0u) << n;
  EXPECT_EQ(names, expectedFirewallRuleNames(nvr::Edition(nvr::EditionKind::Installed)));
}

TEST(ServiceFirewall, SingleNodePlanOpensRestAndMediaToClientRanges) {
  const Config cfg = portsConfig("data");
  const auto names = expectedFirewallRuleNames(kInstalled);
  const auto plan = planFirewallRules(cfg, kInstalled, {"192.168.10.0/24", "10.0.0.0/16"}, "C:/p/nvr-server.exe");
  EXPECT_TRUE(plan.errors.empty());
  ASSERT_EQ(plan.rules.size(), 2u);  // 단일 구성은 노드 간 포트를 열지 않는다
  EXPECT_EQ(plan.rules[0].name, names[0]);
  EXPECT_EQ(plan.rules[0].local_ports, std::to_string(cfg.api_port));
  EXPECT_EQ(plan.rules[1].name, names[1]);
  EXPECT_EQ(plan.rules[1].local_ports, std::to_string(cfg.media_port));
  for (const auto& r : plan.rules) {
    EXPECT_EQ(r.protocol, "tcp");
    EXPECT_TRUE(r.allow);
    EXPECT_EQ(r.program, fs::path("C:/p/nvr-server.exe"));
    EXPECT_EQ(r.remote_addresses, (std::vector<std::string>{"192.168.10.0/24", "10.0.0.0/16"}));
  }
  // 대역을 받지 못하면 모든 주소가 아니라 로컬 서브넷.
  const auto narrow = planFirewallRules(cfg, kInstalled, {}, {});
  for (const auto& r : narrow.rules) EXPECT_EQ(r.remote_addresses, std::vector<std::string>{"LocalSubnet"});
}

TEST(ServiceFirewall, PeerRuleOnlyForPeerAndWitnessIps) {
  Config cfg = portsConfig("data");
  cfg.cluster.peers = {"https://10.0.0.2:7444", "https://10.0.0.2:7444/x"};
  cfg.cluster.witness = "https://[fd00::5]:7444";
  const auto plan = planFirewallRules(cfg, kInstalled, {"192.168.10.0/24"}, {});
  EXPECT_TRUE(plan.errors.empty());
  ASSERT_EQ(plan.rules.size(), 3u);
  EXPECT_EQ(plan.rules[2].name, expectedFirewallRuleNames(kInstalled)[2]);
  EXPECT_EQ(plan.rules[2].local_ports, std::to_string(cfg.peer_port));
  EXPECT_EQ(plan.rules[2].remote_addresses, (std::vector<std::string>{"10.0.0.2", "fd00::5"}));

  // 이름 주소는 규칙에 넣지 않고 사유로 알린다.
  cfg.cluster.peers = {"https://node-b.example:7444"};
  cfg.cluster.witness.clear();
  const auto named = planFirewallRules(cfg, kInstalled, {}, {});
  EXPECT_EQ(named.rules.size(), 2u);
  EXPECT_EQ(named.errors.size(), 1u);
}

TEST(ServiceAcl, PlanFollowsR22_1Table) {
  Config cfg = portsConfig("D:/nvr-data");
  cfg.log_dir = "D:/nvr-logs";
  const std::string svc = serviceAccountName(kInstalled);
  EXPECT_EQ(svc, "NT SERVICE\\" + kInstalled.serviceName());
  const auto plan = planFolderAcls(cfg, kInstalled, "C:/Program Files/x");
  ASSERT_EQ(plan.size(), 4u);
  auto entries = [&](size_t i) { return plan[i].entries; };
  EXPECT_EQ(plan[0].dir, fs::path("C:/Program Files/x"));
  EXPECT_EQ(entries(0), (std::vector<AclEntry>{{"Administrators", "full"}, {svc, "read_execute"}}));
  EXPECT_EQ(plan[1].dir, fs::path("D:/nvr-data"));
  EXPECT_EQ(entries(1), (std::vector<AclEntry>{{"Administrators", "full"}, {svc, "modify"}}));
  // keys: 서비스 계정 + SYSTEM 만. Administrators 는 소유자로만.
  EXPECT_EQ(plan[2].dir, fs::path("D:/nvr-data") / "keys");
  EXPECT_EQ(entries(2), (std::vector<AclEntry>{{svc, "modify"}, {"SYSTEM", "full"}}));
  EXPECT_EQ(plan[2].owner, "Administrators");
  EXPECT_EQ(plan[3].dir, fs::path("D:/nvr-logs"));
  EXPECT_EQ(entries(3), (std::vector<AclEntry>{{svc, "modify"}, {"Administrators", "read"}}));
  // 로그 폴더를 주지 않으면 판의 로그 폴더.
  cfg.log_dir.clear();
  EXPECT_EQ(planFolderAcls(cfg, kInstalled, "C:/p")[3].dir, kInstalled.logDirFor(cfg.data_dir));
}

class ServiceLifecycleTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    cfg_.data_dir = dir_.path();
    auth::AuditOptions opts;
    opts.node_id = "node-a";
    opts.background = false;
    audit_ = auth::AuditLog::open(dir_.path() / "audit.db", std::vector<uint8_t>(32, 7), opts);
    events_ = nvr::store::EventIndex::open(dir_.path() / "events.db");
    ctx_.config = &cfg_;
    ctx_.audit = audit_.get();
    ctx_.events = events_.get();
    // 기본 와치독은 프로세스를 끝내므로 시험에서는 늘 콜백으로 바꾼다.
    setWatchdogForTest(std::chrono::hours(1), [] {});
  }
  void TearDown() override { setWatchdogForTest(kWatchdogLimit, {}); }

  size_t uncleanAudits() {
    auth::AuditQuery q;
    q.action = "system.unclean_shutdown";
    return audit_->list(q).size();
  }
  size_t uncleanEvents() {
    nvr::store::EventIndex::Query q;
    q.types = {"system.unclean_shutdown"};
    return events_->search(q).first.size();
  }
  fs::path marker() const { return dir_.path() / kRunMarkerFile; }

  nvr::test::TempDir dir_;
  Config cfg_;
  std::unique_ptr<auth::AuditLog> audit_;
  std::unique_ptr<nvr::store::EventIndex> events_;
  api::RouteContext ctx_;
};

TEST_F(ServiceLifecycleTest, LeftoverMarkerRecordsOneUncleanShutdown) {
  std::ofstream(marker()) << R"({"started_us":1})";
  serviceStarted(ctx_);
  EXPECT_EQ(uncleanAudits(), 1u);
  EXPECT_EQ(uncleanEvents(), 1u);
  auth::AuditQuery q;
  q.action = "system.unclean_shutdown";
  EXPECT_EQ(audit_->list(q)[0]["category"], "security");
  EXPECT_TRUE(fs::exists(marker()));  // 이번 실행의 표지

  serviceStopping();
  EXPECT_FALSE(fs::exists(marker()));
  // 정상 종료 뒤의 시동은 감사를 더하지 않는다.
  serviceStarted(ctx_);
  serviceStopping();
  EXPECT_EQ(uncleanAudits(), 1u);
}

TEST_F(ServiceLifecycleTest, CleanStartRecordsNothing) {
  serviceStarted(ctx_);
  serviceTick();
  serviceStopping();
  EXPECT_EQ(uncleanAudits(), 0u);
  EXPECT_EQ(uncleanEvents(), 0u);
}

TEST_F(ServiceLifecycleTest, WatchdogStallCallsExitCallback) {
  std::atomic<bool> stalled{false};
  setWatchdogForTest(50ms, [&] { stalled = true; });
  serviceStarted(ctx_);
  // serviceTick 을 부르지 않는다 — 주 루프가 멈춘 것과 같다.
  EXPECT_TRUE(nvr::test::waitUntil([&] { return stalled.load(); }, 10s));
  serviceStopping();
}
