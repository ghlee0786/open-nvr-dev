// Windows 격리: AppContainer(능력 없음 → 네트워크 없음 · 낮은 무결성) 프로필로 띄우고, 안 되면 제한 토큰 + 낮은 무결성.
// 쓰기는 work_dir 에만(그 SID 쓰기 ACL), 자원은 Job 객체(메모리 · CPU 비율 · 프로세스 1개 · 닫으면 종료 ·
// 처리 안 된 예외면 바로 종료)로 막는다. 표준 입출력은 익명 파이프 — 상속하는 핸들은 자식 쪽 셋뿐이다.
#include <windows.h>

#include <aclapi.h>
#include <sddl.h>
#include <userenv.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <stdexcept>

#include "sandbox/sandbox_detail.h"

namespace nvr::server::sandbox::detail {

namespace {

std::atomic<bool> g_force_restricted{false};
// 대체 경로(같은 계정 제한 토큰)를 쓸지. 그 자식은 서버 계정이 읽는 data_dir · 키 파일을 읽을 수 있어 격리 의미가 없으므로
// 설치판은 쓰지 않는다(AppContainer 가 안 뜨면 시작을 거절 — fail-closed). 개발 빌드는 경고(요약)와 함께 허용.
#ifdef NVR_INSECURE_DEV
std::atomic<bool> g_allow_restricted{true};
#else
std::atomic<bool> g_allow_restricted{false};
#endif
// 마지막으로 띄운 자식이 AppContainer 대신 제한 토큰으로 떴다 — isolationSummary 가 네트워크 미차단을 적는다.
std::atomic<bool> g_last_restricted{false};
// 그때 AppContainer 가 실패한 단계(1 프로필 · 2 work_dir ACL · 3 CreateProcess)와 오류 코드 — 요약에 적어 원인을 남긴다.
std::atomic<int> g_ac_stage{0};
std::atomic<uint32_t> g_ac_error{0};
std::atomic<uint64_t> g_seq{0};
// 같은 폴더 DACL 을 읽고-고쳐-쓰는 동안 이 프로세스 안의 다른 시작과 겹치지 않게 한다.
std::mutex g_acl_mu;

std::wstring widen(const std::string& s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}

// CommandLineToArgvW 규칙에 맞춘 인자 따옴표(역슬래시 + 따옴표 처리)
std::wstring quoteArg(const std::wstring& a) {
  if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) return a;
  std::wstring out = L"\"";
  for (size_t i = 0;; ++i) {
    size_t bs = 0;
    while (i < a.size() && a[i] == L'\\') {
      ++i;
      ++bs;
    }
    if (i == a.size()) {
      out.append(bs * 2, L'\\');
      break;
    }
    if (a[i] == L'"') {
      out.append(bs * 2 + 1, L'\\');
      out += L'"';
    } else {
      out.append(bs, L'\\');
      out += a[i];
    }
  }
  out += L'"';
  return out;
}

std::string errText(const char* what, DWORD code) {
  return std::string("sandbox: ") + what + " 실패(오류 " + std::to_string(code) + ")";
}
std::string lastError(const char* what) { return errText(what, GetLastError()); }

struct Handle {
  HANDLE h = nullptr;
  Handle() = default;
  explicit Handle(HANDLE v) : h(v == INVALID_HANDLE_VALUE ? nullptr : v) {}
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
  ~Handle() { reset(); }
  void reset(HANDLE v = nullptr) {
    if (h) CloseHandle(h);
    h = v == INVALID_HANDLE_VALUE ? nullptr : v;
  }
  HANDLE* out() {
    reset();
    return &h;
  }
};

// path 의 DACL 에 sid 항목을 더하거나(GRANT_ACCESS) 뺀다(REVOKE_ACCESS). 하위 폴더 · 파일로 상속된다.
DWORD changeAcl(const std::filesystem::path& path, PSID sid, DWORD mask, ACCESS_MODE mode) {
  PACL old = nullptr;
  PSECURITY_DESCRIPTOR sd = nullptr;
  DWORD rc = GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &old,
                                   nullptr, &sd);
  if (rc != ERROR_SUCCESS) return rc;
  EXPLICIT_ACCESSW ea{};
  ea.grfAccessPermissions = mask;
  ea.grfAccessMode = mode;
  ea.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
  ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
  ea.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
  ea.Trustee.ptstrName = static_cast<LPWSTR>(sid);
  PACL acl = nullptr;
  rc = SetEntriesInAclW(1, &ea, old, &acl);
  if (rc == ERROR_SUCCESS) {
    rc = SetNamedSecurityInfoW(const_cast<wchar_t*>(path.c_str()), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr,
                               nullptr, acl, nullptr);
  }
  LocalFree(acl);
  LocalFree(sd);
  return rc;
}

// path 의 DACL 에 sid 에게 mask 를 모두 주는 허용 항목이 이미 있는가(상속 전용 항목은 빼고)
bool hasAllow(const std::filesystem::path& path, PSID sid, DWORD mask) {
  PACL acl = nullptr;
  PSECURITY_DESCRIPTOR sd = nullptr;
  if (GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &acl, nullptr,
                            &sd) != ERROR_SUCCESS)
    return false;
  bool found = false;
  for (DWORD i = 0; acl && i < acl->AceCount && !found; ++i) {
    void* ace = nullptr;
    if (!GetAce(acl, i, &ace)) continue;
    auto* hdr = static_cast<ACE_HEADER*>(ace);
    if (hdr->AceType != ACCESS_ALLOWED_ACE_TYPE || (hdr->AceFlags & INHERIT_ONLY_ACE)) continue;
    auto* allowed = static_cast<ACCESS_ALLOWED_ACE*>(ace);
    found = (allowed->Mask & mask) == mask && EqualSid(&allowed->SidStart, sid);
  }
  LocalFree(sd);
  return found;
}

// 실행 파일 폴더를 모든 AppContainer(ALL APPLICATION PACKAGES)가 읽고 실행할 수 있게 한다.
// Program Files 에는 이미 있는 항목이다. 시작마다 다른 SID 를 더하면 폴더 DACL 이 쌓이고 여러 프로세스가 동시에
// 읽고-고쳐-쓸 때 서로의 항목을 지우므로, 늘 같은 항목 하나만 두고 이미 있으면 건드리지 않는다.
void grantExeFolder(const std::filesystem::path& dir) {
  BYTE buf[SECURITY_MAX_SID_SIZE];
  DWORD size = sizeof buf;
  if (!CreateWellKnownSid(WinBuiltinAnyPackageSid, nullptr, buf, &size)) return;
  constexpr DWORD kRX = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
  std::lock_guard lock(g_acl_mu);
  if (!hasAllow(dir, buf, kRX)) changeAcl(dir, buf, kRX, GRANT_ACCESS);  // 실패하면 시작이 실패해 대체 경로로 간다
}

// 시작마다 만드는 AppContainer 프로필 — 자식마다 SID 가 달라 동시에 도는 다른 자식의 work_dir 에 쓰지 못한다.
class AppContainerProfile {
 public:
  ~AppContainerProfile() {
    if (sid_) FreeSid(sid_);
    if (created_) DeleteAppContainerProfile(name_.c_str());
  }
  HRESULT create() {
    name_ = L"nvr.sandbox." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(++g_seq) + L"." +
            std::to_wstring(GetTickCount64());
    HRESULT hr = CreateAppContainerProfile(name_.c_str(), name_.c_str(), L"NVR sandboxed child", nullptr, 0, &sid_);
    if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) hr = DeriveAppContainerSidFromAppContainerName(name_.c_str(), &sid_);
    created_ = SUCCEEDED(hr);
    return hr;
  }
  PSID sid() const { return sid_; }

 private:
  std::wstring name_;
  PSID sid_ = nullptr;
  bool created_ = false;
};

// 대체 경로의 토큰: Administrators 거부 전용 · 특권 최소(SeChangeNotify 만) · 낮은 무결성.
// 같은 사용자 토큰을 줄인 것이라 CreateProcessAsUserW 에 SeAssignPrimaryToken 특권이 필요 없다.
HANDLE restrictedLowToken() {
  Handle self;
  if (!OpenProcessToken(GetCurrentProcess(),
                        TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT, self.out()))
    throw std::runtime_error(lastError("OpenProcessToken"));
  BYTE admin[SECURITY_MAX_SID_SIZE];
  DWORD size = sizeof admin;
  CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, admin, &size);
  SID_AND_ATTRIBUTES deny{admin, 0};
  HANDLE token = nullptr;
  if (!CreateRestrictedToken(self.h, DISABLE_MAX_PRIVILEGE, 1, &deny, 0, nullptr, 0, nullptr, &token))
    throw std::runtime_error(lastError("CreateRestrictedToken"));
  Handle owned(token);
  BYTE low[SECURITY_MAX_SID_SIZE];
  size = sizeof low;
  CreateWellKnownSid(WinLowLabelSid, nullptr, low, &size);
  TOKEN_MANDATORY_LABEL label{{low, SE_GROUP_INTEGRITY}};
  if (!SetTokenInformation(token, TokenIntegrityLevel, &label, sizeof label + GetLengthSid(low)))
    throw std::runtime_error(lastError("SetTokenInformation(낮은 무결성)"));
  owned.h = nullptr;
  return token;
}

// 낮은 무결성 프로세스는 중간 무결성 폴더에 쓰지 못한다(no-write-up) — work_dir 에만 낮은 무결성 레이블을 상속으로 단다.
void labelLow(const std::filesystem::path& dir) {
  PSECURITY_DESCRIPTOR sd = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"S:(ML;OICI;NW;;;LW)", SDDL_REVISION_1, &sd, nullptr))
    throw std::runtime_error(lastError("낮은 무결성 레이블 만들기"));
  PACL sacl = nullptr;
  BOOL present = FALSE, defaulted = FALSE;
  GetSecurityDescriptorSacl(sd, &present, &sacl, &defaulted);
  DWORD rc = SetNamedSecurityInfoW(const_cast<wchar_t*>(dir.c_str()), SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION,
                                   nullptr, nullptr, nullptr, sacl);
  LocalFree(sd);
  if (rc != ERROR_SUCCESS) throw std::runtime_error(errText("work_dir 낮은 무결성 레이블", rc));
}

// 부모 환경(키 · 비밀이 있을 수 있다)을 물려주지 않는다 — DLL 찾기 · 임시 폴더 · 프로필 경로에 필요한 것만.
// AppContainer 시작은 LOCALAPPDATA · USERPROFILE 로 패키지 폴더 경로를 만들므로 없으면 ERROR_ENVVAR_NOT_FOUND 로 실패한다.
std::wstring envBlock(const std::filesystem::path& work_dir) {
  std::wstring block;
  // 이름순(대소문자 무시)으로 둔다
  for (const wchar_t* name :
       {L"LOCALAPPDATA", L"PATH", L"SystemDrive", L"SystemRoot", L"TEMP", L"TMP", L"USERPROFILE", L"windir"}) {
    std::wstring v;
    if (wcscmp(name, L"TEMP") == 0 || wcscmp(name, L"TMP") == 0) {
      v = work_dir.wstring();
    } else {
      DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
      if (n == 0) continue;
      v.resize(n);
      v.resize(GetEnvironmentVariableW(name, v.data(), n));
    }
    block += std::wstring(name) + L"=" + v + L'\0';
  }
  block += L'\0';
  return block;
}

class WinChild final : public Child {
 public:
  ~WinChild() override {
    if (job_.h) TerminateJobObject(job_.h, 1);
    if (process_.h) WaitForSingleObject(process_.h, 10000);
    if (profile_ && !work_dir_.empty()) {
      std::error_code ec;
      if (std::filesystem::exists(work_dir_, ec)) changeAcl(work_dir_, profile_->sid(), 0, REVOKE_ACCESS);
    }
  }

  void launch(const Spec& spec);

  bool writeStdin(const uint8_t* data, size_t n) override {
    std::lock_guard lock(in_mu_);
    while (n > 0 && in_w_.h) {
      DWORD wrote = 0;
      DWORD chunk = static_cast<DWORD>(std::min<size_t>(n, 1u << 20));
      if (!WriteFile(in_w_.h, data, chunk, &wrote, nullptr)) return false;
      data += wrote;
      n -= wrote;
    }
    return n == 0;
  }

  void closeStdin() override {
    std::lock_guard lock(in_mu_);
    in_w_.reset();
  }

  long readStdout(char* buf, size_t n) override {
    for (;;) {
      DWORD got = 0;
      if (!ReadFile(out_r_.h, buf, static_cast<DWORD>(std::min<size_t>(n, 1u << 20)), &got, nullptr))
        return GetLastError() == ERROR_BROKEN_PIPE ? 0 : -1;
      if (got > 0) return static_cast<long>(got);
    }
  }

  std::optional<Exit> waitExit(std::chrono::milliseconds timeout) override {
    DWORD ms = static_cast<DWORD>(std::clamp<int64_t>(timeout.count(), 0, INFINITE - 1));
    if (WaitForSingleObject(process_.h, ms) != WAIT_OBJECT_0) return std::nullopt;
    std::lock_guard lock(exit_mu_);
    if (exit_) return exit_;
    DWORD code = 0;
    GetExitCodeProcess(process_.h, &code);
    Exit e{static_cast<int>(code), code >= 0xC0000000u ? "crashed" : "exited"};
    if (memoryLimitHit()) e.reason = "memory";
    exit_ = e;
    return exit_;
  }

  void terminate() override { TerminateJobObject(job_.h, 1); }
  int pid() const override { return static_cast<int>(pid_); }

 private:
  // Job 알림 포트를 마지막 프로세스가 끝났다는 알림까지 비운다. 한도 알림은 그 앞에 쌓인다.
  bool memoryLimitHit() {
    bool hit = false;
    DWORD msg = 0;
    ULONG_PTR key = 0;
    LPOVERLAPPED ov = nullptr;
    while (GetQueuedCompletionStatus(port_.h, &msg, &key, &ov, 1000)) {
      if (msg == JOB_OBJECT_MSG_PROCESS_MEMORY_LIMIT || msg == JOB_OBJECT_MSG_JOB_MEMORY_LIMIT) hit = true;
      if (msg == JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO) break;
    }
    return hit;
  }

  Handle process_, job_, port_, in_w_, out_r_;
  DWORD pid_ = 0;
  std::mutex in_mu_, exit_mu_;
  std::optional<Exit> exit_;
  std::unique_ptr<AppContainerProfile> profile_;
  std::filesystem::path work_dir_;
};

void WinChild::launch(const Spec& spec) {
  std::error_code ec;
  const auto exe = std::filesystem::absolute(spec.exe, ec);
  const auto work_dir = std::filesystem::absolute(spec.work_dir, ec);
  if (!std::filesystem::is_regular_file(exe, ec)) throw std::runtime_error("sandbox: 실행 파일이 없다");
  if (!std::filesystem::is_directory(work_dir, ec)) throw std::runtime_error("sandbox: work_dir 이 폴더가 아니다");

  // Job: 자식이 만들어질 때(JOB_LIST 속성) 이미 들어가 있어 한도 밖에서 도는 순간이 없다.
  job_.reset(CreateJobObjectW(nullptr, nullptr));
  port_.reset(CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1));
  if (!job_.h || !port_.h) throw std::runtime_error(lastError("Job 객체 만들기"));
  JOBOBJECT_ASSOCIATE_COMPLETION_PORT acp{job_.h, port_.h};
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
  li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
                                        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
                                        JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
  li.BasicLimitInformation.ActiveProcessLimit = 1;  // 자식이 또 자식을 띄우지 못한다
  li.ProcessMemoryLimit = static_cast<SIZE_T>(spec.limits.memory_bytes);
  JOBOBJECT_CPU_RATE_CONTROL_INFORMATION cpu{};
  cpu.ControlFlags = JOB_OBJECT_CPU_RATE_CONTROL_ENABLE | JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP;
  cpu.CpuRate = static_cast<DWORD>(std::clamp(spec.limits.cpu_percent, 1, 100) * 100);  // 1/100 % 단위
  if (!SetInformationJobObject(job_.h, JobObjectAssociateCompletionPortInformation, &acp, sizeof acp) ||
      !SetInformationJobObject(job_.h, JobObjectExtendedLimitInformation, &li, sizeof li) ||
      !SetInformationJobObject(job_.h, JobObjectCpuRateControlInformation, &cpu, sizeof cpu))
    throw std::runtime_error(lastError("Job 한도 걸기"));

  // 파이프는 상속 안 함으로 만들고 자식 쪽만 상속 가능으로 바꾼다 — 부모 쪽 핸들은 한순간도 상속되지 않는다.
  Handle in_r, out_w;
  if (!CreatePipe(in_r.out(), in_w_.out(), nullptr, 0) || !CreatePipe(out_r_.out(), out_w.out(), nullptr, 0))
    throw std::runtime_error(lastError("CreatePipe"));
  SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
  Handle nul(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr));
  if (!nul.h || !SetHandleInformation(in_r.h, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT) ||
      !SetHandleInformation(out_w.h, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT))
    throw std::runtime_error(lastError("표준 입출력 준비"));

  std::wstring cmd = quoteArg(exe.wstring());
  for (const auto& a : spec.args) cmd += L" " + quoteArg(widen(a));
  std::wstring env = envBlock(work_dir);

  auto create = [&](bool appcontainer, HANDLE token) -> DWORD {
    SECURITY_CAPABILITIES caps{};  // 능력 0개: internetClient · privateNetwork 가 없어 루프백까지 막힌다
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 3, 0, &size);
    std::vector<char> buf(size);
    auto attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buf.data());
    HANDLE inherit[3] = {in_r.h, out_w.h, nul.h};
    HANDLE jobs[1] = {job_.h};
    if (!InitializeProcThreadAttributeList(attrs, 3, 0, &size)) return GetLastError();
    BOOL ok = UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof inherit, nullptr,
                                        nullptr) &&
              UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, jobs, sizeof jobs, nullptr, nullptr);
    if (ok && appcontainer) {
      caps.AppContainerSid = profile_->sid();
      ok = UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &caps, sizeof caps,
                                     nullptr, nullptr);
    }
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = in_r.h;
    si.StartupInfo.hStdOutput = out_w.h;
    si.StartupInfo.hStdError = nul.h;
    si.lpAttributeList = attrs;
    PROCESS_INFORMATION pi{};
    // DETACHED_PROCESS: 콘솔이 없으면 conhost 도 안 뜬다 — 프로세스 1개 한도에 걸리지 않는다.
    const DWORD flags = EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | DETACHED_PROCESS;
    if (ok) {
      ok = token ? CreateProcessAsUserW(token, exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, flags, env.data(),
                                        work_dir.c_str(), &si.StartupInfo, &pi)
                 : CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, flags, env.data(), work_dir.c_str(),
                                  &si.StartupInfo, &pi);
    }
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    DeleteProcThreadAttributeList(attrs);
    if (!ok) return err;
    CloseHandle(pi.hThread);
    process_.reset(pi.hProcess);
    pid_ = pi.dwProcessId;
    return ERROR_SUCCESS;
  };

  DWORD rc = ERROR_NOT_SUPPORTED;
  if (!g_force_restricted) {
    profile_ = std::make_unique<AppContainerProfile>();
    int stage = 1;
    HRESULT hr = profile_->create();
    rc = SUCCEEDED(hr) ? ERROR_SUCCESS : static_cast<DWORD>(hr);
    if (rc == ERROR_SUCCESS) {
      grantExeFolder(exe.parent_path());
      stage = 2;
      rc = changeAcl(work_dir, profile_->sid(), FILE_ALL_ACCESS, GRANT_ACCESS);
      if (rc == ERROR_SUCCESS) {
        stage = 3;
        rc = create(true, nullptr);
      }
      if (rc != ERROR_SUCCESS) changeAcl(work_dir, profile_->sid(), 0, REVOKE_ACCESS);
    }
    if (rc != ERROR_SUCCESS) {
      profile_.reset();
      g_ac_stage = stage;
      g_ac_error = rc;
    }
  }
  if (rc != ERROR_SUCCESS && !g_allow_restricted) {
    static const char* stages[] = {"forced", "profile", "work_dir acl", "CreateProcess"};
    char why[96];
    std::snprintf(why, sizeof why, "%s 0x%08X", stages[g_force_restricted ? 0 : g_ac_stage.load()],
                  static_cast<unsigned>(g_force_restricted ? 0 : g_ac_error.load()));
    throw std::runtime_error(std::string("sandbox: AppContainer 를 쓸 수 없어(") + why +
                             ") 격리하지 못한다 — 설치판은 같은 계정 제한 토큰으로 대신 띄우지 않는다");
  }
  if (rc != ERROR_SUCCESS) {
    labelLow(work_dir);
    Handle token(restrictedLowToken());
    rc = create(false, token.h);
    if (rc != ERROR_SUCCESS) throw std::runtime_error(errText("CreateProcess", rc));
  }
  g_last_restricted = !profile_;
  work_dir_ = work_dir;
}

}  // namespace

std::unique_ptr<Child> launch(const Spec& spec) {
  auto child = std::make_unique<WinChild>();
  child->launch(spec);
  return child;
}

std::string platformIsolation() {
  const char* job =
      "job(process_memory, cpu_rate_hard_cap, active_process=1, kill_on_job_close, die_on_unhandled_exception), "
      "stdio: anonymous pipes, env: minimal, wall: parent-enforced";
  if (g_last_restricted || g_force_restricted) {
    static const char* stages[] = {"forced", "profile", "work_dir acl", "CreateProcess"};
    char why[64];
    std::snprintf(why, sizeof why, "%s 0x%08X", stages[g_force_restricted ? 0 : g_ac_stage.load()],
                  static_cast<unsigned>(g_force_restricted ? 0 : g_ac_error.load()));
    // 같은 계정 토큰을 줄인 것이라 막는 것은 높은 무결성 쪽 쓰기 · 자식 생성뿐이다 — 못 막는 것을 그대로 적는다(리뷰 2af6 A1)
    return std::string("WARNING(dev build only — installed builds refuse): windows: restricted_token(admin deny-only, "
                       "no privileges) + low integrity "
                       "(appcontainer unavailable: ") +
           why +
           "), reads NOT restricted (same account: data_dir and key files readable), "
           "writes: low-integrity locations incl. other children's work_dir (not work_dir only), "
           "network NOT blocked, " +
           job;
  }
  return std::string("windows: appcontainer(no capabilities: network blocked, low integrity), "
                     "write: work_dir only (per-child SID ACL), ") +
         job;
}

void forceRestrictedTokenForTest(bool on) { g_force_restricted = on; }
void allowRestrictedFallbackForTest(bool on) { g_allow_restricted = on; }

}  // namespace nvr::server::sandbox::detail
