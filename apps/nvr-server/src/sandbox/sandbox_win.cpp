// Windows 격리 ①(E3-1): Job 객체(메모리 · CPU 비율 · 프로세스 1개 · 닫으면 종료 · 처리 안 된 예외면 바로 종료)에 넣은 채로 띄우고,
// 표준 입출력은 익명 파이프 — 상속하는 핸들은 자식 쪽 셋뿐이다. 부모 환경 변수는 물려주지 않는다.
// 권한 낮추기(AppContainer · 제한 토큰 + 낮은 무결성 · work_dir 쓰기 ACL)는 E3-2 가 이 파일에 더한다.
#include <windows.h>

#include <algorithm>
#include <mutex>
#include <stdexcept>
#include <vector>

#include "sandbox/sandbox_detail.h"

namespace nvr::server::sandbox::detail {

namespace {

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

// 부모 환경(키 · 비밀이 있을 수 있다)을 물려주지 않는다 — DLL 찾기 · 임시 폴더 · 프로필 경로에 필요한 것만, 이름순.
// TEMP · TMP 는 work_dir 로 둔다(자식의 임시 파일도 작업 폴더 안에).
std::wstring envBlock(const std::filesystem::path& work_dir) {
  std::wstring block;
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

  SIZE_T size = 0;
  InitializeProcThreadAttributeList(nullptr, 2, 0, &size);
  std::vector<char> buf(size);
  auto attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buf.data());
  HANDLE inherit[3] = {in_r.h, out_w.h, nul.h};
  HANDLE jobs[1] = {job_.h};
  if (!InitializeProcThreadAttributeList(attrs, 2, 0, &size)) throw std::runtime_error(lastError("속성 목록"));
  BOOL ok = UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof inherit, nullptr,
                                      nullptr) &&
            UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, jobs, sizeof jobs, nullptr, nullptr);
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
  if (ok)
    ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, flags, env.data(), work_dir.c_str(),
                        &si.StartupInfo, &pi);
  const DWORD err = ok ? ERROR_SUCCESS : GetLastError();
  DeleteProcThreadAttributeList(attrs);
  if (!ok) throw std::runtime_error(errText("CreateProcess", err));
  CloseHandle(pi.hThread);
  process_.reset(pi.hProcess);
  pid_ = pi.dwProcessId;
}

}  // namespace

std::unique_ptr<Child> launch(const Spec& spec) {
  auto child = std::make_unique<WinChild>();
  child->launch(spec);
  return child;
}

std::string platformIsolation() {
  // 못 건 격리도 적는다 — 권한 낮추기는 E3-2 에서
  return "windows: job(process_memory, cpu_rate_hard_cap, active_process=1, kill_on_job_close, "
         "die_on_unhandled_exception), stdio: anonymous pipes, env: minimal, wall: parent-enforced; "
         "privilege NOT lowered (same user token: network and writes outside work_dir NOT blocked)";
}

}  // namespace nvr::server::sandbox::detail
