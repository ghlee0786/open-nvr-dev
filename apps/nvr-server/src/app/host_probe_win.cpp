// IHostProbe 의 Windows 구현 — Win32 토큰 · GetNamedSecurityInfo · Windows 방화벽 COM(INetFwPolicy2) · 서비스 관리자 ·
// 레지스트리(w32time · Windows Update 정책) · 전원 구성 · GetVolumeInformation. 읽기만 한다.
#include "app/host_probe.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <aclapi.h>
#include <netfw.h>
#include <powrprof.h>
#include <sddl.h>

#include <map>

#include "record/paths.h"

#pragma comment(lib, "powrprof.lib")

namespace nvr::server::app {

namespace fs = std::filesystem;

namespace {

std::string utf8(const std::wstring& w) { return record::utf8Path(fs::path(w)); }

// BSTR 은 wchar_t* 와 같은 형이라 오버로드로 두면 보통 문자열도 이리 온다 — 이름을 따로 둔다.
std::string bstrUtf8(BSTR b) { return b ? utf8(std::wstring(b, SysStringLen(b))) : std::string(); }

// 잘 알려진 계정은 OS 언어와 무관한 이름으로 낸다(한국어 Windows 도 같은 문자열로 비교하게).
std::string principalOf(PSID sid) {
  if (IsWellKnownSid(sid, WinBuiltinAdministratorsSid)) return "Administrators";
  if (IsWellKnownSid(sid, WinLocalSystemSid)) return "SYSTEM";
  wchar_t name[256], domain[256];
  DWORD nn = 256, dn = 256;
  SID_NAME_USE use;
  if (LookupAccountSidW(nullptr, sid, name, &nn, domain, &dn, &use))
    return dn ? utf8(std::wstring(domain) + L"\\" + name) : utf8(name);
  LPWSTR s = nullptr;
  if (!ConvertSidToStringSidW(sid, &s)) return {};
  std::string r = utf8(s);
  LocalFree(s);
  return r;
}

std::string accessOf(ACCESS_MASK m) {
  GENERIC_MAPPING map = {FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
  MapGenericMask(&m, &map);
  if ((m & FILE_ALL_ACCESS) == FILE_ALL_ACCESS) return "full";
  const bool read = (m & FILE_READ_DATA) != 0, write = (m & (FILE_WRITE_DATA | FILE_APPEND_DATA)) != 0;
  if (read && write && (m & DELETE)) return "modify";
  if (write) return "write";
  if (read && (m & FILE_EXECUTE)) return "read_execute";
  if (read) return "read";
  return "other";
}

int accessRank(const std::string& a) {
  static const std::map<std::string, int> rank = {{"other", 0}, {"read", 1}, {"read_execute", 2},
                                                  {"write", 3}, {"modify", 4}, {"full", 5}};
  return rank.at(a);
}

// 현재 스레드에서 COM 을 쓴다. 이미 다른 모드로 열려 있으면 그대로 쓴다(그때는 닫지 않는다).
struct ComScope {
  bool owned;
  ComScope() : owned(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {}
  ~ComScope() {
    if (owned) CoUninitialize();
  }
};

template <class T>
struct ComPtr {
  T* p = nullptr;
  ~ComPtr() {
    if (p) p->Release();
  }
  T** put() { return &p; }
  T* operator->() const { return p; }
};

std::vector<std::string> splitComma(const std::string& s) {
  std::vector<std::string> out;
  size_t i = 0;
  while (i <= s.size()) {
    size_t j = s.find(',', i);
    if (j == std::string::npos) j = s.size();
    if (j > i) out.push_back(s.substr(i, j - i));
    i = j + 1;
  }
  return out;
}

std::optional<std::wstring> regString(HKEY root, const wchar_t* key, const wchar_t* value) {
  wchar_t buf[1024];
  DWORD size = sizeof(buf);
  if (RegGetValueW(root, key, value, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, buf, &size) != ERROR_SUCCESS)
    return std::nullopt;
  return std::wstring(buf);
}

std::optional<DWORD> regDword(HKEY root, const wchar_t* key, const wchar_t* value) {
  DWORD v = 0, size = sizeof(v);
  if (RegGetValueW(root, key, value, RRF_RT_REG_DWORD, nullptr, &v, &size) != ERROR_SUCCESS) return std::nullopt;
  return v;
}

// winnt.h 의 GUID 는 링크할 정의가 따로 있어야 하므로 값을 여기 둔다.
constexpr GUID kSleepSubgroup = {0x238c9fa8, 0x0aad, 0x41ed, {0x83, 0xf4, 0x97, 0xbe, 0x24, 0x2c, 0x8f, 0x20}};
constexpr GUID kStandbyTimeout = {0x29f6c1db, 0x86da, 0x48c5, {0x9f, 0xdb, 0xf2, 0xb6, 0x7b, 0x1f, 0x44, 0xda}};
constexpr GUID kDiskSubgroup = {0x0012ee47, 0x9041, 0x4b5d, {0x9b, 0x77, 0x53, 0x5f, 0xba, 0x8b, 0x14, 0x42}};
constexpr GUID kDiskPowerdownTimeout = {0x6738e2c4, 0xe8a5, 0x4a42, {0xb1, 0x6a, 0xe0, 0x40, 0xe7, 0x69, 0x75, 0x6e}};

class WinHostProbe : public IHostProbe {
 public:
  HostAccount account() override {
    HostAccount a;
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return a;
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<BYTE> buf(size);
    if (size && GetTokenInformation(token, TokenUser, buf.data(), size, &size)) {
      PSID sid = reinterpret_cast<TOKEN_USER*>(buf.data())->User.Sid;
      a.local_system = IsWellKnownSid(sid, WinLocalSystemSid) != FALSE;
      a.name = a.local_system ? "NT AUTHORITY\\SYSTEM" : principalOf(sid);
      LPWSTR s = nullptr;
      if (ConvertSidToStringSidW(sid, &s)) {
        a.sid = utf8(s);
        LocalFree(s);
      }
      a.service_account = a.name.rfind("NT SERVICE\\", 0) == 0;
    }
    CloseHandle(token);
    BYTE admins[SECURITY_MAX_SID_SIZE];
    DWORD as = sizeof(admins);
    BOOL member = FALSE;
    if (CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, admins, &as) &&
        CheckTokenMembership(nullptr, admins, &member))
      a.admin = member != FALSE;
    return a;
  }

  FolderAcl folderAcl(const fs::path& dir) override {
    FolderAcl f;
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return f;
    f.exists = true;
    PSID owner = nullptr;
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (GetNamedSecurityInfoW(dir.wstring().c_str(), SE_FILE_OBJECT,
                              OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, nullptr, &dacl, nullptr,
                              &sd) != ERROR_SUCCESS)
      return f;
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    if (GetSecurityDescriptorControl(sd, &control, &revision)) f.inherits = (control & SE_DACL_PROTECTED) == 0;
    if (owner) f.owner = principalOf(owner);
    std::map<std::string, std::string> merged;
    std::vector<std::string> order;
    for (DWORD i = 0; dacl && i < dacl->AceCount; ++i) {
      ACE_HEADER* h = nullptr;
      if (!GetAce(dacl, i, reinterpret_cast<void**>(&h)) || h->AceType != ACCESS_ALLOWED_ACE_TYPE) continue;
      if (h->AceFlags & INHERIT_ONLY_ACE) continue;  // 이 폴더 자체에는 적용되지 않는 항목(CREATOR OWNER 등)
      auto* ace = reinterpret_cast<ACCESS_ALLOWED_ACE*>(h);
      const std::string who = principalOf(reinterpret_cast<PSID>(&ace->SidStart));
      const std::string acc = accessOf(ace->Mask);
      auto [it, added] = merged.emplace(who, acc);
      if (added)
        order.push_back(who);
      else if (accessRank(acc) > accessRank(it->second))
        it->second = acc;
    }
    for (const auto& who : order) f.entries.push_back({who, merged[who]});
    LocalFree(sd);
    return f;
  }

  FirewallState firewall() override {
    FirewallState st;
    ComScope com;
    ComPtr<INetFwPolicy2> policy;
    if (FAILED(CoCreateInstance(__uuidof(NetFwPolicy2), nullptr, CLSCTX_INPROC_SERVER, __uuidof(INetFwPolicy2),
                                reinterpret_cast<void**>(policy.put()))))
      return st;
    long profiles = 0;
    if (FAILED(policy->get_CurrentProfileTypes(&profiles))) return st;
    st.enabled = true;
    for (long bit : {NET_FW_PROFILE2_DOMAIN, NET_FW_PROFILE2_PRIVATE, NET_FW_PROFILE2_PUBLIC}) {
      if (!(profiles & bit)) continue;
      VARIANT_BOOL on = VARIANT_FALSE;
      if (FAILED(policy->get_FirewallEnabled(static_cast<NET_FW_PROFILE_TYPE2>(bit), &on)) || !on) st.enabled = false;
    }
    ComPtr<INetFwRules> rules;
    ComPtr<IUnknown> unk;
    ComPtr<IEnumVARIANT> it;
    if (FAILED(policy->get_Rules(rules.put())) || FAILED(rules->get__NewEnum(unk.put())) ||
        FAILED(unk->QueryInterface(__uuidof(IEnumVARIANT), reinterpret_cast<void**>(it.put()))))
      return st;
    st.readable = true;
    VARIANT v;
    VariantInit(&v);
    while (it->Next(1, &v, nullptr) == S_OK) {
      ComPtr<INetFwRule> r;
      if (v.vt == VT_DISPATCH && v.pdispVal &&
          SUCCEEDED(v.pdispVal->QueryInterface(__uuidof(INetFwRule), reinterpret_cast<void**>(r.put())))) {
        NET_FW_RULE_DIRECTION dir = NET_FW_RULE_DIR_OUT;
        VARIANT_BOOL enabled = VARIANT_FALSE;
        r->get_Direction(&dir);
        r->get_Enabled(&enabled);
        if (dir == NET_FW_RULE_DIR_IN && enabled) st.rules.push_back(ruleOf(r.p));
      }
      VariantClear(&v);
    }
    return st;
  }

  TimeSyncState timeSync() override {
    TimeSyncState t;
    t.service = "w32time";
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return t;
    SC_HANDLE svc = OpenServiceW(scm, L"W32Time", SERVICE_QUERY_STATUS);
    SERVICE_STATUS ss{};
    const bool running = svc && QueryServiceStatus(svc, &ss) && ss.dwCurrentState == SERVICE_RUNNING;
    if (svc) CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    t.readable = true;
    constexpr const wchar_t* kParams = L"SYSTEM\\CurrentControlSet\\Services\\W32Time\\Parameters";
    const auto type = regString(HKEY_LOCAL_MACHINE, kParams, L"Type");
    // Type: NTP(지정 서버) · NT5DS(도메인 계층) · AllSync · NoSync(동기 안 함).
    t.synchronized = running && type && _wcsicmp(type->c_str(), L"NoSync") != 0;
    if (type && _wcsicmp(type->c_str(), L"NT5DS") == 0)
      t.source = "domain";
    else if (auto ntp = regString(HKEY_LOCAL_MACHINE, kParams, L"NtpServer"))
      t.source = utf8(*ntp);
    return t;
  }

  PowerState power() override {
    PowerState p;
    GUID* scheme = nullptr;
    if (PowerGetActiveScheme(nullptr, &scheme) != ERROR_SUCCESS) return p;
    DWORD sleep = 0, disk = 0;
    p.readable = PowerReadACValueIndex(nullptr, scheme, &kSleepSubgroup, &kStandbyTimeout, &sleep) == ERROR_SUCCESS &&
                 PowerReadACValueIndex(nullptr, scheme, &kDiskSubgroup, &kDiskPowerdownTimeout, &disk) == ERROR_SUCCESS;
    LocalFree(scheme);
    if (p.readable) {
      p.sleep_after_s = static_cast<int>(sleep);
      p.disk_off_after_s = static_cast<int>(disk);
    }
    return p;
  }

  UpdatePolicyState updatePolicy() override {
    UpdatePolicyState u;
    constexpr const wchar_t* kAu = L"SOFTWARE\\Policies\\Microsoft\\Windows\\WindowsUpdate\\AU";
    u.readable = true;
    // 정책이 없으면 Windows 기본 — 업데이트 뒤 스스로 재부팅할 수 있다. 자동 업데이트를 끄거나(NoAutoUpdate=1)
    // 알림 · 내려받기만(AUOptions 2 · 3) 하면 관리자가 재부팅한다.
    const auto off = regDword(HKEY_LOCAL_MACHINE, kAu, L"NoAutoUpdate");
    const auto options = regDword(HKEY_LOCAL_MACHINE, kAu, L"AUOptions");
    u.auto_reboot = !((off && *off == 1) || (options && (*options == 2 || *options == 3)));
    return u;
  }

  VolumeState volume(const fs::path& path) override {
    VolumeState v;
    wchar_t root[MAX_PATH + 1];
    if (!GetVolumePathNameW(path.wstring().c_str(), root, MAX_PATH + 1)) return v;
    wchar_t fsname[MAX_PATH + 1];
    ULARGE_INTEGER avail{}, total{}, freeb{};
    if (!GetVolumeInformationW(root, nullptr, 0, nullptr, nullptr, nullptr, fsname, MAX_PATH + 1) ||
        !GetDiskFreeSpaceExW(root, &avail, &total, &freeb))
      return v;
    v.readable = true;
    v.filesystem = utf8(fsname);
    v.total_bytes = total.QuadPart;
    v.free_bytes = avail.QuadPart;
    return v;
  }

 private:
  static FirewallRule ruleOf(INetFwRule* r) {
    FirewallRule fr;
    BSTR name = nullptr, ports = nullptr, remote = nullptr, app = nullptr;
    long proto = NET_FW_IP_PROTOCOL_ANY;
    NET_FW_ACTION action = NET_FW_ACTION_BLOCK;
    r->get_Name(&name);
    r->get_Protocol(&proto);
    r->get_LocalPorts(&ports);
    r->get_RemoteAddresses(&remote);
    r->get_Action(&action);
    r->get_ApplicationName(&app);
    fr.name = bstrUtf8(name);
    fr.protocol = proto == NET_FW_IP_PROTOCOL_TCP ? "tcp" : proto == NET_FW_IP_PROTOCOL_UDP ? "udp" : "any";
    fr.local_ports = ports ? bstrUtf8(ports) : "*";
    fr.remote_addresses = splitComma(remote ? bstrUtf8(remote) : "*");
    fr.allow = action == NET_FW_ACTION_ALLOW;
    if (app) fr.program = fs::path(std::wstring(app, SysStringLen(app)));
    for (BSTR b : {name, ports, remote, app}) SysFreeString(b);
    return fr;
  }
};

}  // namespace

std::unique_ptr<IHostProbe> makeHostProbe() { return std::make_unique<WinHostProbe>(); }

}  // namespace nvr::server::app
