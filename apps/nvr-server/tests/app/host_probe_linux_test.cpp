// IHostProbe 의 Linux 구현이 이 PC 에서 읽히는지(값의 옳고 그름이 아니라 조회 경로) — 바꾸는 호출은 없다.
#include "app/host_probe.h"

#include <gtest/gtest.h>

#include "support/test_support.h"

using namespace nvr::server::app;

TEST(HostProbeLinux, ReadsAccountFolderAndVolume) {
  auto probe = makeHostProbe();
  const HostAccount a = probe->account();
  EXPECT_FALSE(a.name.empty());
  EXPECT_EQ(a.sid.rfind("uid:", 0), 0u) << a.sid;
  EXPECT_FALSE(a.local_system);

  nvr::test::TempDir dir;
  const FolderAcl acl = probe->folderAcl(dir.path());
  EXPECT_TRUE(acl.exists);
  EXPECT_NE(acl.mode, 0u);
  EXPECT_EQ(acl.entries.size(), 3u);
  EXPECT_FALSE(probe->folderAcl(dir.path() / "missing").exists);

  const VolumeState v = probe->volume(dir.path());
  ASSERT_TRUE(v.readable);
  EXPECT_FALSE(v.filesystem.empty());
  EXPECT_GT(v.total_bytes, 0u);
}
