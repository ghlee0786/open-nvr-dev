#pragma once
// 시험용 IHostProbe — 필드에 넣은 값을 그대로 돌려준다. 오설정(LocalSystem · 넓은 ACL · 규칙 없음 …)을 주입할 때 쓴다.
#include <map>

#include "app/host_probe.h"

namespace nvr::server::app {

class FakeHostProbe : public IHostProbe {
 public:
  HostAccount account_value;
  std::map<std::filesystem::path, FolderAcl> acls;  // 없는 폴더는 FolderAcl{}(exists=false)
  FirewallState firewall_value;
  TimeSyncState time_value;
  PowerState power_value;
  UpdatePolicyState update_value;
  VolumeState volume_value;

  HostAccount account() override { return account_value; }
  FolderAcl folderAcl(const std::filesystem::path& dir) override {
    auto it = acls.find(dir);
    return it == acls.end() ? FolderAcl{} : it->second;
  }
  FirewallState firewall() override { return firewall_value; }
  TimeSyncState timeSync() override { return time_value; }
  PowerState power() override { return power_value; }
  UpdatePolicyState updatePolicy() override { return update_value; }
  VolumeState volume(const std::filesystem::path&) override { return volume_value; }
};

}  // namespace nvr::server::app
