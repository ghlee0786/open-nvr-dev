// 자식 프로세스: Windows 는 CreateProcessW + Job 객체, POSIX 는 fork/execve + 프로세스 그룹.
#include "support/test_support.h"

#include <chrono>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <cstring>

#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif
extern char** environ;
#endif

namespace nvr::test {

#ifdef _WIN32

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

// 현재 환경에 env 를 덮어쓴 CREATE_UNICODE_ENVIRONMENT 블록. 이름은 대소문자를 가리지 않는다.
std::wstring makeEnvBlock(const std::map<std::string, std::string>& env) {
  std::vector<std::wstring> entries;
  if (wchar_t* cur = GetEnvironmentStringsW()) {
    for (const wchar_t* p = cur; *p; p += wcslen(p) + 1) entries.emplace_back(p);
    FreeEnvironmentStringsW(cur);
  }
  for (const auto& [k, v] : env) {
    std::wstring key = widen(k);
    std::erase_if(entries, [&](const std::wstring& e) {
      // "=C:=C:\…" 처럼 '=' 로 시작하는 항목이 있으므로 이름 끝은 첫 글자 뒤에서 찾는다.
      size_t eq = e.find(L'=', 1);
      return eq == key.size() && _wcsnicmp(e.c_str(), key.c_str(), key.size()) == 0;
    });
    entries.push_back(key + L"=" + widen(v));
  }
  std::wstring block;
  for (const auto& e : entries) {
    block += e;
    block += L'\0';
  }
  block += L'\0';
  return block;
}

std::string lastError(const char* what) { return std::string(what) + " 실패(GetLastError=" + std::to_string(GetLastError()) + ")"; }

}  // namespace

struct Process::Impl {
  HANDLE process = nullptr;
  HANDLE job = nullptr;
  DWORD pid = 0;
  ~Impl() {
    if (process) CloseHandle(process);
    if (job) CloseHandle(job);  // KILL_ON_JOB_CLOSE — 남은 자손도 여기서 끝난다
  }
};

Process::Process(std::filesystem::path exe, std::vector<std::string> args, std::filesystem::path log_file,
                 std::map<std::string, std::string> env)
    : impl_(std::make_unique<Impl>()) {
  std::wstring cmd = quoteArg(exe.wstring());
  for (const auto& a : args) cmd += L" " + quoteArg(widen(a));

  SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
  HANDLE in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
  HANDLE out = log_file.empty()
                   ? CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr)
                   : CreateFileW(log_file.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  auto closeStd = [&] {
    if (in != INVALID_HANDLE_VALUE) CloseHandle(in);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
  };
  if (in == INVALID_HANDLE_VALUE || out == INVALID_HANDLE_VALUE) {
    closeStd();
    throw std::runtime_error(lastError("로그 파일 열기") + ": " + log_file.string());
  }

  // 시험이 여러 스레드에서 프로세스를 띄워도 다른 핸들이 새지 않게 상속할 핸들을 둘로 제한한다.
  SIZE_T attr_size = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
  std::vector<char> attr_buf(attr_size);
  auto attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.data());
  HANDLE inherit[2] = {in, out};
  if (!InitializeProcThreadAttributeList(attrs, 1, 0, &attr_size) ||
      !UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof inherit, nullptr,
                                 nullptr)) {
    closeStd();
    throw std::runtime_error(lastError("프로세스 속성 준비"));
  }

  STARTUPINFOEXW si{};
  si.StartupInfo.cb = sizeof si;
  si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  si.StartupInfo.hStdInput = in;
  si.StartupInfo.hStdOutput = out;
  si.StartupInfo.hStdError = out;
  si.lpAttributeList = attrs;

  impl_->job = CreateJobObjectW(nullptr, nullptr);
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  if (!impl_->job ||
      !SetInformationJobObject(impl_->job, JobObjectExtendedLimitInformation, &limits, sizeof limits)) {
    DeleteProcThreadAttributeList(attrs);
    closeStd();
    throw std::runtime_error(lastError("Job 객체 만들기"));
  }

  std::wstring env_block = env.empty() ? std::wstring() : makeEnvBlock(env);
  PROCESS_INFORMATION pi{};
  // 잡에 넣기 전에 자식이 손자를 띄우지 못하도록 멈춘 채로 만든다.
  BOOL ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                           EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW,
                           env.empty() ? nullptr : env_block.data(), nullptr, &si.StartupInfo, &pi);
  std::string err = ok ? "" : lastError("CreateProcess");
  DeleteProcThreadAttributeList(attrs);
  closeStd();
  if (!ok) throw std::runtime_error(err + ": " + exe.string());
  if (!AssignProcessToJobObject(impl_->job, pi.hProcess)) {
    err = lastError("AssignProcessToJobObject");
    TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    throw std::runtime_error(err);
  }
  ResumeThread(pi.hThread);
  CloseHandle(pi.hThread);
  impl_->process = pi.hProcess;
  impl_->pid = pi.dwProcessId;
}

bool Process::running() { return impl_ && WaitForSingleObject(impl_->process, 0) == WAIT_TIMEOUT; }

void Process::kill() {
  if (!impl_) return;
  TerminateJobObject(impl_->job, 1);
  WaitForSingleObject(impl_->process, 10000);
}

std::optional<int> Process::wait(int ms) {
  if (!impl_) return std::nullopt;
  if (WaitForSingleObject(impl_->process, ms < 0 ? INFINITE : static_cast<DWORD>(ms)) != WAIT_OBJECT_0)
    return std::nullopt;
  DWORD code = 0;
  GetExitCodeProcess(impl_->process, &code);
  return static_cast<int>(code);
}

int Process::pid() const { return impl_ ? static_cast<int>(impl_->pid) : 0; }

#else  // POSIX

struct Process::Impl {
  pid_t pid = -1;
  std::optional<int> exit_code;

  bool reap(int options) {
    if (exit_code) return true;
    int st = 0;
    pid_t r = waitpid(pid, &st, options);
    if (r != pid) return false;
    exit_code = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + (WIFSIGNALED(st) ? WTERMSIG(st) : 0);
    return true;
  }
};

Process::Process(std::filesystem::path exe, std::vector<std::string> args, std::filesystem::path log_file,
                 std::map<std::string, std::string> env)
    : impl_(std::make_unique<Impl>()) {
  // fork 뒤에는 할당하지 않도록 argv · envp 를 미리 만든다.
  std::string exe_s = exe.string();
  std::vector<char*> argv{exe_s.data()};
  for (auto& a : args) argv.push_back(a.data());
  argv.push_back(nullptr);

  std::vector<std::string> env_s;
  for (char** e = environ; *e; ++e) {
    std::string_view entry(*e);
    auto name = entry.substr(0, entry.find('='));
    if (!env.contains(std::string(name))) env_s.emplace_back(entry);
  }
  for (const auto& [k, v] : env) env_s.push_back(k + "=" + v);
  std::vector<char*> envp;
  for (auto& e : env_s) envp.push_back(e.data());
  envp.push_back(nullptr);
  std::string log_s = log_file.empty() ? std::string("/dev/null") : log_file.string();

  // fork 는 성공해도 로그 열기 · execve 는 자식에서 실패한다. Windows(CreateProcess 실패 → throw)와 같게
  // 생성자에서 드러나도록 close-on-exec 파이프로 자식의 errno 를 돌려받는다 — execve 가 성공하면 파이프가
  // 닫혀 부모의 read 는 0 을 받는다.
  int report[2];
#ifdef __linux__
  // 다른 스레드가 그사이 fork 해도 쓰기 끝이 새지 않게(새면 그 자식이 끝날 때까지 read 가 막힌다)
  if (pipe2(report, O_CLOEXEC) != 0) throw std::runtime_error("pipe2 실패: " + exe_s);
#else
  if (pipe(report) != 0) throw std::runtime_error("pipe 실패: " + exe_s);
  fcntl(report[0], F_SETFD, FD_CLOEXEC);
  fcntl(report[1], F_SETFD, FD_CLOEXEC);
#endif
  enum Stage : int { kOpenLog = 1, kExec = 2 };

  pid_t pid = fork();
  if (pid < 0) {
    close(report[0]);
    close(report[1]);
    throw std::runtime_error("fork 실패: " + exe_s);
  }
  if (pid == 0) {
    close(report[0]);
    // fork 뒤에는 async-signal-safe 함수만 — 실패 단계와 errno 를 write 로 보내고 끝낸다.
    auto fail = [&](int stage) {
      const int msg[2] = {stage, errno};
      [[maybe_unused]] ssize_t n = write(report[1], msg, sizeof msg);
      _exit(127);
    };
    setpgid(0, 0);  // kill 이 손자까지 닿도록 새 프로세스 그룹
#ifdef __linux__
    prctl(PR_SET_PDEATHSIG, SIGKILL);  // 시험 프로세스가 죽으면 함께 끝난다
#endif
    int in = open("/dev/null", O_RDONLY);
    int out = open(log_s.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out < 0) fail(kOpenLog);
    if (in >= 0) dup2(in, 0);
    dup2(out, 1);
    dup2(out, 2);
    execve(exe_s.c_str(), argv.data(), envp.data());
    fail(kExec);
  }
  close(report[1]);
  setpgid(pid, pid);
  impl_->pid = pid;

  int msg[2] = {0, 0};
  ssize_t n;
  do {
    n = read(report[0], msg, sizeof msg);
  } while (n < 0 && errno == EINTR);
  close(report[0]);
  if (n > 0) {
    impl_->reap(0);  // 자식은 이미 _exit 중 — 좀비로 남기지 않는다
    const std::string what = msg[0] == kOpenLog ? "로그 파일 열기" : "execve";
    throw std::runtime_error(what + " 실패(errno=" + std::to_string(msg[1]) + " " + std::strerror(msg[1]) +
                             "): " + (msg[0] == kOpenLog ? log_s : exe_s));
  }
}

bool Process::running() { return impl_ && !impl_->reap(WNOHANG); }

void Process::kill() {
  if (!impl_ || impl_->exit_code) return;
  ::kill(-impl_->pid, SIGKILL);
  ::kill(impl_->pid, SIGKILL);
  impl_->reap(0);
}

std::optional<int> Process::wait(int ms) {
  if (!impl_) return std::nullopt;
  if (ms < 0) {
    impl_->reap(0);
    return impl_->exit_code;
  }
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (!impl_->reap(WNOHANG)) {
    if (std::chrono::steady_clock::now() >= deadline) return std::nullopt;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return impl_->exit_code;
}

int Process::pid() const { return impl_ ? static_cast<int>(impl_->pid) : 0; }

#endif

Process::~Process() { kill(); }

Process::Process(Process&&) noexcept = default;

Process& Process::operator=(Process&& o) noexcept {
  if (this != &o) {
    kill();
    impl_ = std::move(o.impl_);
  }
  return *this;
}

}  // namespace nvr::test
