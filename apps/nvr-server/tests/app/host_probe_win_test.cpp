// IHostProbe 의 Windows 구현이 이 PC 에서 읽히는지(값의 옳고 그름이 아니라 조회 경로) — 바꾸는 호출은 없다.
#include "app/host_probe.h"

#include <gtest/gtest.h>

#include "support/test_support.h"

using namespace nvr::server::app;

TEST(HostProbeWin, ReadsAccountFolderAndVolume) {
  auto probe = makeHostProbe();
  const HostAccount a = probe->account();
  EXPECT_FALSE(a.name.empty());
  EXPECT_EQ(a.sid.rfind("S-1-5-", 0), 0u) << a.sid;

  nvr::test::TempDir dir;
  const FolderAcl acl = probe->folderAcl(dir.path());
  EXPECT_TRUE(acl.exists);
  EXPECT_FALSE(acl.owner.empty());
  EXPECT_FALSE(acl.entries.empty());
  EXPECT_FALSE(probe->folderAcl(dir.path() / "missing").exists);

  const VolumeState v = probe->volume(dir.path());
  ASSERT_TRUE(v.readable);
  EXPECT_FALSE(v.filesystem.empty());
  EXPECT_GT(v.total_bytes, 0u);
}

TEST(HostProbeWin, ReadsPoliciesWithoutThrowing) {
  auto probe = makeHostProbe();
  // 방화벽 · 시간 · 전원은 서비스 상태 · 권한에 따라 못 읽을 수 있다 — 읽었으면 값의 모양만 본다.
  const FirewallState fw = probe->firewall();
  for (const auto& r : fw.rules) EXPECT_FALSE(r.local_ports.empty()) << r.name;
  const TimeSyncState t = probe->timeSync();
  EXPECT_EQ(t.service, "w32time");
  const PowerState p = probe->power();
  if (p.readable) EXPECT_GE(p.sleep_after_s, 0);
  EXPECT_TRUE(probe->updatePolicy().readable);
}
