// IHostProbe 의 Linux 구현 — getuid · stat 모드 · nftables(nft -j list ruleset, 읽기만) · chrony/timesyncd(timedatectl) ·
// statvfs · /proc/mounts. 읽기만 한다. Linux 서버는 평가 구성 밖이라(R22.1) 전원 정책은 읽지 않는다.
#include "app/host_probe.h"

#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

namespace nvr::server::app {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

// 명령의 표준 출력. 실패하면 nullopt. 셸을 거치지만 인자는 고정 문자열뿐이다.
std::optional<std::string> run(const char* cmd) {
  FILE* p = popen(cmd, "r");
  if (!p) return std::nullopt;
  std::string out;
  char buf[4096];
  while (size_t n = fread(buf, 1, sizeof(buf), p)) out.append(buf, n);
  if (pclose(p) != 0) return std::nullopt;
  return out;
}

std::string userName(uid_t uid) {
  if (const passwd* pw = getpwuid(uid)) return pw->pw_name;
  return "uid:" + std::to_string(uid);
}

std::string groupName(gid_t gid) {
  if (const group* g = getgrgid(gid)) return g->gr_name;
  return "gid:" + std::to_string(gid);
}

std::string accessOf(mode_t bits) {  // rwx 3비트
  const bool r = bits & 4, w = bits & 2, x = bits & 1;
  if (r && w && x) return "full";
  if (w) return r ? "modify" : "write";
  if (r) return x ? "read_execute" : "read";
  return "other";
}

// nft JSON 의 match 에서 대상 포트(dport) 문자열.
std::string dportOf(const json& expr) {
  for (const auto& e : expr) {
    const json* m = e.contains("match") ? &e["match"] : nullptr;
    if (!m || !(*m)["left"].contains("payload")) continue;
    if ((*m)["left"]["payload"].value("field", "") != "dport") continue;
    const json& right = (*m)["right"];
    if (right.is_number()) return std::to_string(right.get<int>());
    if (right.contains("set")) {
      std::string s;
      for (const auto& v : right["set"]) s += (s.empty() ? "" : ",") + (v.is_number() ? std::to_string(v.get<int>()) : v.dump());
      return s;
    }
    return right.dump();
  }
  return "*";
}

class LinuxHostProbe : public IHostProbe {
 public:
  HostAccount account() override {
    HostAccount a;
    const uid_t uid = getuid();
    a.name = userName(uid);
    a.sid = "uid:" + std::to_string(uid);
    a.admin = uid == 0;
    return a;
  }

  FolderAcl folderAcl(const fs::path& dir) override {
    FolderAcl f;
    struct stat st {};
    if (stat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return f;
    f.exists = true;
    f.mode = st.st_mode & 07777;
    f.owner = userName(st.st_uid);
    f.entries = {{f.owner, accessOf((st.st_mode >> 6) & 7)},
                 {"group:" + groupName(st.st_gid), accessOf((st.st_mode >> 3) & 7)},
                 {"other", accessOf(st.st_mode & 7)}};
    return f;
  }

  FirewallState firewall() override {
    FirewallState s;
    const auto out = run("nft -j list ruleset 2>/dev/null");
    if (!out) return s;
    const json j = json::parse(*out, nullptr, false);
    if (j.is_discarded() || !j.contains("nftables")) return s;
    s.readable = true;
    // input 훅 체인을 찾고, 그 체인의 accept 규칙을 모은다.
    std::vector<std::pair<std::string, std::string>> input;  // (table, chain)
    for (const auto& o : j["nftables"])
      if (o.contains("chain") && o["chain"].value("hook", "") == "input") {
        input.emplace_back(o["chain"].value("table", ""), o["chain"].value("name", ""));
        if (o["chain"].value("policy", "accept") == "drop") s.enabled = true;
      }
    for (const auto& o : j["nftables"]) {
      if (!o.contains("rule")) continue;
      const json& r = o["rule"];
      const std::pair<std::string, std::string> key{r.value("table", ""), r.value("chain", "")};
      if (std::find(input.begin(), input.end(), key) == input.end()) continue;
      const json expr = r.value("expr", json::array());
      bool accept = false;
      for (const auto& e : expr) accept = accept || e.contains("accept");
      if (!accept) continue;
      FirewallRule fr;
      fr.name = r.value("comment", "");
      fr.local_ports = dportOf(expr);
      fr.protocol = "any";
      fr.remote_addresses = {"*"};
      s.rules.push_back(std::move(fr));
    }
    return s;
  }

  TimeSyncState timeSync() override {
    TimeSyncState t;
    const auto synced = run("timedatectl show -p NTPSynchronized --value 2>/dev/null");
    if (!synced) return t;
    t.readable = true;
    t.synchronized = synced->rfind("yes", 0) == 0;
    std::error_code ec;
    if (fs::exists("/run/chrony", ec) || fs::exists("/var/run/chrony", ec))
      t.service = "chrony";
    else if (fs::exists("/run/systemd/timesync", ec))
      t.service = "systemd-timesyncd";
    return t;
  }

  PowerState power() override { return {}; }

  UpdatePolicyState updatePolicy() override {
    UpdatePolicyState u;
    u.readable = true;
    u.auto_reboot = false;
    // unattended-upgrades 의 자동 재부팅 설정만 본다.
    std::ifstream f("/etc/apt/apt.conf.d/50unattended-upgrades");
    for (std::string line; std::getline(f, line);) {
      const auto c = line.find("//");
      if (c != std::string::npos) line.erase(c);
      if (line.find("Unattended-Upgrade::Automatic-Reboot ") != std::string::npos && line.find("\"true\"") != std::string::npos)
        u.auto_reboot = true;
    }
    return u;
  }

  VolumeState volume(const fs::path& path) override {
    VolumeState v;
    struct statvfs sv {};
    if (statvfs(path.c_str(), &sv) != 0) return v;
    v.readable = true;
    v.total_bytes = static_cast<uint64_t>(sv.f_blocks) * sv.f_frsize;
    v.free_bytes = static_cast<uint64_t>(sv.f_bavail) * sv.f_frsize;
    // 가장 긴 마운트 지점이 이 경로의 파일 시스템이다.
    std::error_code ec;
    const std::string target = fs::weakly_canonical(path, ec).string();
    std::ifstream mounts("/proc/mounts");
    size_t best = 0;
    for (std::string line; std::getline(mounts, line);) {
      std::istringstream in(line);
      std::string dev, mnt, type;
      in >> dev >> mnt >> type;
      const bool under = target.rfind(mnt, 0) == 0 && (mnt == "/" || target.size() == mnt.size() || target[mnt.size()] == '/');
      if (under && mnt.size() >= best) {
        best = mnt.size();
        v.filesystem = type;
      }
    }
    return v;
  }
};

}  // namespace

std::unique_ptr<IHostProbe> makeHostProbe() { return std::make_unique<LinuxHostProbe>(); }

}  // namespace nvr::server::app
