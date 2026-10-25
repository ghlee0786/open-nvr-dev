// 서비스 호스트의 Windows 부분 — 서비스 등록 · 해제(서비스 관리자) · 폴더 ACL(SetNamedSecurityInfo) · 방화벽 규칙
// (INetFwPolicy2) · 서비스 관리자와의 상태 주고받기.
#include "app/service_host.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <aclapi.h>
#include <netfw.h>
#include <shellapi.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <thread>

#include "record/paths.h"

#pragma comment(lib, "shell32.lib")

namespace nvr::server::app::service_platform {

namespace fs = std::filesystem;

namespace {

constexpr DWORD kRestartDelayMs = 60'000;  // 복구 옵션: 1 · 2 · 3회 실패 모두 60초 뒤 재시작(R22.1)
constexpr DWORD kFailureResetS = 86'400;   // 하루 동안 실패가 없으면 횟수를 다시 센다

std::wstring wide(const std::string& s) { return record::fromUtf8(s).wstring(); }

std::string winError(DWORD code) { return "Win32 오류 " + std::to_string(code); }

// 항목별 결과 — 성공은 표준 출력, 실패는 사유와 함께 표준 오류. 설치 관리자가 둘 다 받아 보인다.
struct Report {
  bool ok = true;
  void pass(const std::string& item) { std::cout << "ok " << item << "\n"; }
  void fail(const std::string& item, const std::string& why) {
    ok = false;
    std::cerr << "failed " << item << ": " << why << "\n";
  }
};

struct ScHandle {
  SC_HANDLE h = nullptr;
  explicit ScHandle(SC_HANDLE v) : h(v) {}
  ~ScHandle() {
    if (h) CloseServiceHandle(h);
  }
  ScHandle(const ScHandle&) = delete;
  ScHandle& operator=(const ScHandle&) = delete;
  explicit operator bool() const { return h != nullptr; }
};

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

struct Bstr {
  BSTR b;
  explicit Bstr(const std::wstring& s) : b(SysAllocString(s.c_str())) {}
  ~Bstr() { SysFreeString(b); }
  operator BSTR() const { return b; }
};

fs::path currentExe() {
  std::wstring buf(MAX_PATH, L'\0');
  for (;;) {
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (n < buf.size()) return fs::path(buf.substr(0, n));
    buf.resize(buf.size() * 2);
  }
}

// 설치 명령에 준 --config 를 서비스 명령줄에도 넣는다 — Config 에는 읽은 파일 경로가 남지 않는다.
std::optional<fs::path> commandLineConfig() {
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (!argv) return std::nullopt;
  std::optional<fs::path> found;
  for (int i = 1; i + 1 < argc; ++i)
    if (std::wstring(argv[i]) == L"--config") {
      found = fs::absolute(fs::path(argv[i + 1]));
      break;
    }
  LocalFree(argv);
  return found;
}

// ---- 서비스 등록 ----

void installService(const Edition& ed, Report& rep) {
  const std::string item = "service " + ed.serviceName();
  const std::wstring name = wide(ed.serviceName());
  const std::wstring display = wide(ed.productName() + " Server");
  const std::wstring account = wide(serviceAccountName(ed));
  std::wstring cmd = L"\"" + currentExe().wstring() + L"\"";
  if (auto cfg = commandLineConfig()) cmd += L" --config \"" + cfg->wstring() + L"\"";

  ScHandle scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE));
  if (!scm) return rep.fail(item, "서비스 관리자를 열지 못했다(" + winError(GetLastError()) + ") — 관리자 권한으로 돌린다");
  ScHandle svc(OpenServiceW(scm.h, name.c_str(), SERVICE_ALL_ACCESS));
  if (svc) {
    // 같은 정의로 갱신한다(업그레이드 · 다시 설치). 가상 계정은 비밀번호가 없다.
    if (!ChangeServiceConfigW(svc.h, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, cmd.c_str(),
                              nullptr, nullptr, nullptr, account.c_str(), L"", display.c_str()))
      return rep.fail(item, "서비스 정의를 바꾸지 못했다(" + winError(GetLastError()) + ")");
  } else {
    svc.h = CreateServiceW(scm.h, name.c_str(), display.c_str(), SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
                           SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, cmd.c_str(), nullptr, nullptr, nullptr,
                           account.c_str(), nullptr);
    if (!svc) return rep.fail(item, "서비스를 만들지 못했다(" + winError(GetLastError()) + ")");
  }

  std::wstring desc = display;
  SERVICE_DESCRIPTIONW d{desc.data()};
  SERVICE_DELAYED_AUTO_START_INFO delayed{TRUE};
  // 가상 서비스 계정의 SID(NT SERVICE\<이름>)를 토큰에 넣는다 — 폴더 ACL 이 이 SID 로 걸린다.
  SERVICE_SID_INFO sid{SERVICE_SID_TYPE_UNRESTRICTED};
  SC_ACTION actions[3] = {{SC_ACTION_RESTART, kRestartDelayMs},
                          {SC_ACTION_RESTART, kRestartDelayMs},
                          {SC_ACTION_RESTART, kRestartDelayMs}};
  SERVICE_FAILURE_ACTIONSW fa{kFailureResetS, nullptr, nullptr, 3, actions};
  // 충돌이 아니라 SERVICE_STOPPED + 오류 코드로 끝나도(시동 거부 · 시작 실패) 복구 옵션을 적용한다.
  SERVICE_FAILURE_ACTIONS_FLAG flag{TRUE};
  struct {
    DWORD level;
    void* info;
    const char* what;
  } configs[] = {{SERVICE_CONFIG_DESCRIPTION, &d, "설명"},
                 {SERVICE_CONFIG_DELAYED_AUTO_START_INFO, &delayed, "지연 자동 시작"},
                 {SERVICE_CONFIG_SERVICE_SID_INFO, &sid, "서비스 SID"},
                 {SERVICE_CONFIG_FAILURE_ACTIONS, &fa, "복구 옵션"},
                 {SERVICE_CONFIG_FAILURE_ACTIONS_FLAG, &flag, "복구 옵션(오류 종료)"}};
  for (const auto& c : configs)
    if (!ChangeServiceConfig2W(svc.h, c.level, c.info))
      return rep.fail(item, std::string(c.what) + " 을 걸지 못했다(" + winError(GetLastError()) + ")");
  rep.pass(item);
}

// 멈출 때까지 기다린다 — 서버의 정상 종료(녹화 블록 마감)는 수 초가 걸린다.
bool stopAndWait(SC_HANDLE svc) {
  SERVICE_STATUS ss{};
  if (!QueryServiceStatus(svc, &ss)) return false;
  if (ss.dwCurrentState == SERVICE_STOPPED) return true;
  if (ss.dwCurrentState != SERVICE_STOP_PENDING) ControlService(svc, SERVICE_CONTROL_STOP, &ss);
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(90);
  while (std::chrono::steady_clock::now() < end) {
    if (!QueryServiceStatus(svc, &ss)) return false;
    if (ss.dwCurrentState == SERVICE_STOPPED) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
  }
  return false;
}

void uninstallService(const Edition& ed, Report& rep) {
  const std::string item = "service " + ed.serviceName();
  ScHandle scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
  if (!scm) return rep.fail(item, "서비스 관리자를 열지 못했다(" + winError(GetLastError()) + ") — 관리자 권한으로 돌린다");
  ScHandle svc(OpenServiceW(scm.h, wide(ed.serviceName()).c_str(), SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE));
  if (!svc) {
    const DWORD e = GetLastError();
    if (e == ERROR_SERVICE_DOES_NOT_EXIST) return rep.pass(item + " (없음)");
    return rep.fail(item, "서비스를 열지 못했다(" + winError(e) + ")");
  }
  if (!stopAndWait(svc.h)) return rep.fail(item, "서비스가 멈추지 않았다(" + winError(GetLastError()) + ")");
  if (!DeleteService(svc.h) && GetLastError() != ERROR_SERVICE_MARKED_FOR_DELETE)
    return rep.fail(item, "서비스를 지우지 못했다(" + winError(GetLastError()) + ")");
  rep.pass(item);
}

// ---- 폴더 ACL ----

ACCESS_MASK maskOf(const std::string& access) {
  if (access == "full") return FILE_ALL_ACCESS;
  if (access == "modify") return FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_GENERIC_EXECUTE | DELETE;
  if (access == "write") return FILE_GENERIC_WRITE;
  if (access == "read_execute") return FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
  return FILE_GENERIC_READ;
}

// 계획의 principal 이름 → SID. 잘 알려진 것은 언어와 무관하게 만든다.
std::vector<BYTE> sidOf(const std::string& principal, std::string* why) {
  std::vector<BYTE> sid(SECURITY_MAX_SID_SIZE);
  DWORD size = static_cast<DWORD>(sid.size());
  if (principal == "Administrators" || principal == "SYSTEM") {
    if (CreateWellKnownSid(principal == "SYSTEM" ? WinLocalSystemSid : WinBuiltinAdministratorsSid, nullptr, sid.data(),
                           &size))
      return sid;
  } else {
    wchar_t domain[256];
    DWORD dn = 256;
    SID_NAME_USE use;
    if (LookupAccountNameW(nullptr, wide(principal).c_str(), sid.data(), &size, domain, &dn, &use)) return sid;
  }
  *why = "계정 " + principal + " 을 찾지 못했다(" + winError(GetLastError()) + ")";
  return {};
}

void applyAcl(const FolderAclPlan& plan, Report& rep) {
  const std::string item = "acl " + record::utf8Path(plan.dir);
  std::error_code ec;
  fs::create_directories(plan.dir, ec);
  if (ec) return rep.fail(item, "폴더를 만들지 못했다(" + ec.message() + ")");
  std::string why;
  std::vector<std::vector<BYTE>> sids;
  std::vector<EXPLICIT_ACCESS_W> ea;
  sids.reserve(plan.entries.size());
  for (const auto& e : plan.entries) {
    sids.push_back(sidOf(e.principal, &why));
    if (sids.back().empty()) return rep.fail(item, why);
    EXPLICIT_ACCESS_W x{};
    x.grfAccessPermissions = maskOf(e.access);
    x.grfAccessMode = SET_ACCESS;
    x.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    x.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    x.Trustee.ptstrName = reinterpret_cast<LPWSTR>(sids.back().data());
    ea.push_back(x);
  }
  std::vector<BYTE> owner;
  if (!plan.owner.empty() && (owner = sidOf(plan.owner, &why)).empty()) return rep.fail(item, why);
  PACL acl = nullptr;
  if (DWORD rc = SetEntriesInAclW(static_cast<ULONG>(ea.size()), ea.data(), nullptr, &acl); rc != ERROR_SUCCESS)
    return rep.fail(item, "ACL 을 만들지 못했다(" + winError(rc) + ")");
  // PROTECTED: 부모 ACL 상속을 끊는다(R22.1). 하위 항목은 새 ACL 을 물려받는다.
  SECURITY_INFORMATION si = DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION;
  if (!owner.empty()) si |= OWNER_SECURITY_INFORMATION;
  std::wstring path = plan.dir.wstring();
  const DWORD rc = SetNamedSecurityInfoW(path.data(), SE_FILE_OBJECT, si, owner.empty() ? nullptr : owner.data(),
                                         nullptr, acl, nullptr);
  LocalFree(acl);
  if (rc != ERROR_SUCCESS) return rep.fail(item, "ACL 을 걸지 못했다(" + winError(rc) + ")");
  rep.pass(item);
}

// ---- 방화벽 ----

bool openRules(ComPtr<INetFwRules>& rules, std::string* why) {
  ComPtr<INetFwPolicy2> policy;
  HRESULT hr = CoCreateInstance(__uuidof(NetFwPolicy2), nullptr, CLSCTX_INPROC_SERVER, __uuidof(INetFwPolicy2),
                                reinterpret_cast<void**>(policy.put()));
  if (SUCCEEDED(hr)) hr = policy->get_Rules(rules.put());
  if (FAILED(hr)) *why = "Windows 방화벽을 열지 못했다(HRESULT " + std::to_string(static_cast<long>(hr)) + ")";
  return SUCCEEDED(hr);
}

// 같은 이름 규칙을 모두 지운다(앞 설치가 남긴 것 · 사람이 복사한 것).
void removeNamed(INetFwRules* rules, const std::wstring& name) {
  Bstr b(name);
  for (int i = 0; i < 16; ++i) {
    ComPtr<INetFwRule> r;
    if (FAILED(rules->Item(b, r.put()))) return;
    rules->Remove(b);
  }
}

std::wstring joined(const std::vector<std::string>& v) {
  std::string s;
  for (const auto& x : v) s += (s.empty() ? "" : ",") + x;
  return wide(s);
}

void applyFirewall(const Edition& ed, const FirewallPlan& plan, Report& rep) {
  for (const auto& e : plan.errors) rep.fail("firewall", e);
  ComScope com;
  ComPtr<INetFwRules> rules;
  std::string why;
  if (!openRules(rules, &why)) return rep.fail("firewall", why);
  for (const auto& r : plan.rules) {
    const std::string item = "firewall " + r.name;
    removeNamed(rules.p, wide(r.name));
    ComPtr<INetFwRule> rule;
    HRESULT hr = CoCreateInstance(__uuidof(NetFwRule), nullptr, CLSCTX_INPROC_SERVER, __uuidof(INetFwRule),
                                  reinterpret_cast<void**>(rule.put()));
    // 프로토콜을 포트보다 먼저 정해야 포트를 받는다.
    if (SUCCEEDED(hr)) hr = rule->put_Name(Bstr(wide(r.name)));
    if (SUCCEEDED(hr)) hr = rule->put_Grouping(Bstr(wide(ed.productName())));
    if (SUCCEEDED(hr)) hr = rule->put_Protocol(NET_FW_IP_PROTOCOL_TCP);
    if (SUCCEEDED(hr)) hr = rule->put_LocalPorts(Bstr(wide(r.local_ports)));
    if (SUCCEEDED(hr)) hr = rule->put_RemoteAddresses(Bstr(joined(r.remote_addresses)));
    if (SUCCEEDED(hr) && !r.program.empty()) hr = rule->put_ApplicationName(Bstr(r.program.wstring()));
    if (SUCCEEDED(hr)) hr = rule->put_Direction(NET_FW_RULE_DIR_IN);
    if (SUCCEEDED(hr)) hr = rule->put_Action(NET_FW_ACTION_ALLOW);
    if (SUCCEEDED(hr)) hr = rule->put_Profiles(NET_FW_PROFILE2_ALL);
    if (SUCCEEDED(hr)) hr = rule->put_Enabled(VARIANT_TRUE);
    if (SUCCEEDED(hr)) hr = rules->Add(rule.p);
    if (FAILED(hr))
      rep.fail(item, "규칙을 만들지 못했다(HRESULT " + std::to_string(static_cast<long>(hr)) + ")");
    else
      rep.pass(item);
  }
}

void removeFirewall(const Edition& ed, Report& rep) {
  ComScope com;
  ComPtr<INetFwRules> rules;
  std::string why;
  if (!openRules(rules, &why)) return rep.fail("firewall", why);
  for (const auto& name : expectedFirewallRuleNames(ed)) {
    removeNamed(rules.p, wide(name));
    ComPtr<INetFwRule> left;
    if (SUCCEEDED(rules->Item(Bstr(wide(name)), left.put())))
      rep.fail("firewall " + name, "규칙을 지우지 못했다");
    else
      rep.pass("firewall " + name);
  }
}

// ---- 서비스 관리자와의 상태 ----

struct ScmState {
  std::mutex mu;
  std::wstring name;
  SERVICE_STATUS_HANDLE handle = nullptr;
  SERVICE_STATUS status{SERVICE_WIN32_OWN_PROCESS, SERVICE_START_PENDING, 0, NO_ERROR, 0, 0, 0};
  bool running = false;  // serviceStarted 가 불렸다(서비스 관리자에 붙기 전일 수도 있다)
  std::atomic<bool> stop_requested{false};
};

ScmState& scm() {
  static ScmState s;
  return s;
}

// mu 를 잡고 부른다.
void setStatusLocked(ScmState& s, DWORD state, DWORD wait_hint_ms) {
  if (!s.handle) return;
  s.status.dwCurrentState = state;
  s.status.dwWaitHint = wait_hint_ms;
  s.status.dwControlsAccepted = state == SERVICE_START_PENDING ? 0 : SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
  const bool pending = state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING;
  s.status.dwCheckPoint = pending ? s.status.dwCheckPoint + 1 : 0;
  SetServiceStatus(s.handle, &s.status);
}

DWORD WINAPI controlHandler(DWORD control, DWORD, LPVOID, LPVOID) {
  ScmState& s = scm();
  switch (control) {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
      // main 의 SIGTERM 처리기가 대기 루프를 끝낸다. CRT 는 처리기를 부른 뒤 기본값으로 되돌리므로 한 번만 보낸다
      // (두 번째 raise 는 프로세스를 바로 끝낸다).
      if (!s.stop_requested.exchange(true)) {
        {
          std::lock_guard lk(s.mu);
          setStatusLocked(s, SERVICE_STOP_PENDING, 90'000);
        }
        std::raise(SIGTERM);
      }
      return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE:
      return NO_ERROR;
    default:
      return ERROR_CALL_NOT_IMPLEMENTED;
  }
}

void WINAPI serviceMain(DWORD, LPWSTR*) {
  ScmState& s = scm();
  std::lock_guard lk(s.mu);
  s.handle = RegisterServiceCtrlHandlerExW(s.name.c_str(), controlHandler, nullptr);
  // 키 열기 · DB 이전이 길 수 있다 — 시작 대기 힌트를 넉넉히.
  setStatusLocked(s, s.running ? SERVICE_RUNNING : SERVICE_START_PENDING, s.running ? 0 : 120'000);
}

// 정상 경로(main 이 돌아옴)로 끝날 때 서비스 관리자에 멈춤을 알린다. 서비스 관리자의 정지 요청이 아니었으면
// (시동 거부 · 시작 실패 · 예외) 오류 코드로 알려 복구 옵션이 재시작하게 한다. 와치독 종료(TerminateProcess)는
// 여기를 지나지 않으므로 서비스 관리자가 충돌로 본다.
void reportStoppedAtExit() {
  ScmState& s = scm();
  std::lock_guard lk(s.mu);
  if (!s.handle) return;
  if (!s.stop_requested) {
    s.status.dwWin32ExitCode = ERROR_SERVICE_SPECIFIC_ERROR;
    s.status.dwServiceSpecificExitCode = 1;
  }
  setStatusLocked(s, SERVICE_STOPPED, 0);
}

}  // namespace

int install(const Config& cfg, const std::vector<std::string>& args) {
  const Edition& ed = Edition::current();
  std::vector<std::string> cidrs;
  bool firewall = true;
  for (size_t i = 0; i < args.size(); ++i) {
    if (args[i] == "--client-cidrs" && i + 1 < args.size()) {
      for (std::string rest = args[++i]; !rest.empty();) {
        const size_t c = rest.find(',');
        std::string one = rest.substr(0, c);
        one.erase(0, one.find_first_not_of(' '));
        one.erase(one.find_last_not_of(' ') + 1);
        if (!one.empty()) cidrs.push_back(one);
        rest = c == std::string::npos ? "" : rest.substr(c + 1);
      }
    } else if (args[i] == "--no-firewall") {
      firewall = false;
    } else {
      std::cerr << "nvr-server --install-service: 모르는 인자 " << args[i] << "\n";
      return 2;
    }
  }
  Report rep;
  // 서비스를 먼저 만든다 — 폴더 ACL 이 가상 서비스 계정(NT SERVICE\<이름>)의 SID 를 쓴다.
  installService(ed, rep);
  const fs::path exe = currentExe();
  for (const auto& plan : planFolderAcls(cfg, ed, exe.parent_path())) applyAcl(plan, rep);
  if (firewall) applyFirewall(ed, planFirewallRules(cfg, ed, cidrs, exe), rep);
  return rep.ok ? 0 : 1;
}

int uninstall(const Config&) {
  const Edition& ed = Edition::current();
  Report rep;
  // 데이터 · 로그 폴더는 남긴다 — 지우기는 설치 관리자의 --purge-data 가 따로 한다.
  uninstallService(ed, rep);
  removeFirewall(ed, rep);
  return rep.ok ? 0 : 1;
}

void attach(const Edition& ed) {
  if (ed.isDev()) return;  // 개발 판은 서비스로 등록하지 않는다
  ScmState& s = scm();
  s.name = wide(ed.serviceName());
  std::atexit(reportStoppedAtExit);
  // 디스패처는 서비스가 멈출 때까지 돌아오지 않으므로 따로 둔다. 콘솔에서 띄운 프로세스면 바로 실패하고 끝난다.
  std::thread([] {
    SERVICE_TABLE_ENTRYW table[] = {{scm().name.data(), serviceMain}, {nullptr, nullptr}};
    StartServiceCtrlDispatcherW(table);
  }).detach();
}

void reportRunning() {
  ScmState& s = scm();
  std::lock_guard lk(s.mu);
  s.running = true;
  setStatusLocked(s, SERVICE_RUNNING, 0);
}

void reportStopping() {
  ScmState& s = scm();
  std::lock_guard lk(s.mu);
  if (s.status.dwCurrentState != SERVICE_STOP_PENDING) setStatusLocked(s, SERVICE_STOP_PENDING, 90'000);
}

void exitWithoutDump(int code) {
  // abort() 는 오류 보고(WER) 덤프를 만들 수 있다 — 곧바로 끝낸다.
  TerminateProcess(GetCurrentProcess(), static_cast<UINT>(code));
  std::_Exit(code);
}

}  // namespace nvr::server::app::service_platform
