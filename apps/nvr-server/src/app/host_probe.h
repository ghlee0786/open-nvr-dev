#pragma once
// 호스트 조회(PRD R22.1 · R22.2 · 계약 4): 실행 계정 · 폴더 ACL · 방화벽 · 시간 동기 · 전원 · 업데이트 정책 · 볼륨을
// OS 에서 읽는다. 시동 확인(servicePreflight)과 자가 진단(--doctor)이 이 인터페이스 뒤에서 읽으므로 시험은 가짜
// (tests/app/fake_host_probe.h)로 오설정을 주입한다. 읽기만 한다 — 만들고 바꾸는 일은 service_host 의 설치 명령이 한다.
// 구현은 host_probe_win.cpp · host_probe_linux.cpp(nvr_server_glob 이 플랫폼별로 고른다).
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace nvr::server::app {

// 이 프로세스의 실행 계정.
struct HostAccount {
  std::string name;          // "NT SERVICE\open-nvr-server" · "NT AUTHORITY\SYSTEM" · Linux 는 사용자 이름
  std::string sid;           // Windows SID 문자열 · Linux 는 "uid:<n>"
  bool local_system = false;  // Windows LocalSystem(S-1-5-18). Linux 는 늘 false(root 는 admin 으로만 알린다)
  bool admin = false;         // Windows 승격된 Administrators 구성원 · Linux uid 0
  bool service_account = false;  // 가상 서비스 계정(NT SERVICE\…)
};

// 폴더 ACL 의 허용 항목 하나. principal 은 잘 알려진 것을 OS 언어와 무관한 이름으로 쓴다:
// "Administrators" · "SYSTEM" · 그 밖은 "도메인\이름"(가상 서비스 계정은 "NT SERVICE\<서비스 이름>"), 풀지 못하면 SID 문자열.
// access 는 "full" · "modify"(읽기 · 쓰기 · 실행 · 삭제) · "write" · "read_execute" · "read" · "other" 중 하나.
struct AclEntry {
  std::string principal;
  std::string access;
  bool operator==(const AclEntry&) const = default;
};

struct FolderAcl {
  bool exists = false;
  bool inherits = false;  // 부모 ACL 을 물려받는가(R22.1 은 상속을 끊는다)
  std::string owner;      // principal 과 같은 이름 규칙
  std::vector<AclEntry> entries;  // 허용 항목(같은 principal 이 여럿이면 넓은 것 하나로 합친다)
  // Linux: 모드 비트(stat). Windows 는 0.
  uint32_t mode = 0;
};

// 인바운드 방화벽 규칙. remote_addresses 의 "*" 는 모든 주소.
struct FirewallRule {
  std::string name;
  std::string protocol = "tcp";  // tcp · udp · any
  std::string local_ports;       // "7443" · "*"
  std::vector<std::string> remote_addresses;
  bool enabled = true;
  bool allow = true;
  std::filesystem::path program;  // 비면 모든 프로그램
  bool operator==(const FirewallRule&) const = default;
};

struct FirewallState {
  bool readable = false;  // 읽지 못했으면(권한 · 서비스 없음) false — rules 는 비어 있다
  bool enabled = false;   // 현재 프로필에서 방화벽이 켜져 있는가
  std::vector<FirewallRule> rules;  // 켜진 인바운드 규칙 전부
};

struct TimeSyncState {
  bool readable = false;
  bool synchronized = false;  // 시간 동기 서비스(w32time · chrony · timesyncd)가 돌고 원본이 있다
  std::string service;        // "w32time" · "chrony" · "systemd-timesyncd"
  std::string source;         // 시간 원본(NTP 서버 이름) — 모르면 ""
};

struct PowerState {
  bool readable = false;
  int sleep_after_s = -1;     // 절전까지(전원 연결). 0 = 하지 않음
  int disk_off_after_s = -1;  // 디스크 전원 끄기까지(전원 연결). 0 = 하지 않음
};

struct UpdatePolicyState {
  bool readable = false;
  // 로그온한 사용자가 없을 때 업데이트 뒤 자동 재부팅을 할 수 있는가(Windows Update 정책). Linux 는 늘 false.
  bool auto_reboot = true;
};

struct VolumeState {
  bool readable = false;
  std::string filesystem;  // "NTFS" · "ext4" …
  uint64_t total_bytes = 0, free_bytes = 0;
};

class IHostProbe {
 public:
  virtual ~IHostProbe() = default;
  virtual HostAccount account() = 0;
  virtual FolderAcl folderAcl(const std::filesystem::path& dir) = 0;
  virtual FirewallState firewall() = 0;
  virtual TimeSyncState timeSync() = 0;
  virtual PowerState power() = 0;
  virtual UpdatePolicyState updatePolicy() = 0;
  virtual VolumeState volume(const std::filesystem::path& path) = 0;
};

// 이 플랫폼의 실제 조회.
std::unique_ptr<IHostProbe> makeHostProbe();

}  // namespace nvr::server::app
