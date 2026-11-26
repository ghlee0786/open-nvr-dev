// nvr_sandbox_probe — 격리 안에서 동작 하나씩 해 보는 시험 도우미(Windows).
//   --spawn · --alloc-mb <n> · --sleep-ms <n> · --echo-stdin · --env <이름>(그 환경 변수가 보이면 됨)
// 인자 순서대로 하고, 모두 되면 0, 격리에 막히면 10, 그 밖(잘못된 인자 등)은 1 로 끝난다.
#include <windows.h>

#include <fcntl.h>
#include <io.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr int kOk = 0, kBlocked = 10, kOther = 1;

int doSpawn() {
  wchar_t self[MAX_PATH];
  GetModuleFileNameW(nullptr, self, MAX_PATH);
  std::wstring cmd = L"\"" + std::wstring(self) + L"\" --sleep-ms 0";
  STARTUPINFOW si{};
  si.cb = sizeof si;
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(self, cmd.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr, &si, &pi))
    return kBlocked;
  WaitForSingleObject(pi.hProcess, INFINITE);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return kOk;
}

int doAlloc(long long mb) {
  std::vector<std::unique_ptr<char[]>> blocks;
  try {
    for (long long i = 0; i < mb; ++i) {
      blocks.emplace_back(new char[1 << 20]);
      std::memset(blocks.back().get(), 1, 1 << 20);  // 실제로 커밋되게 쓴다
    }
  } catch (const std::bad_alloc&) {
    return kBlocked;
  }
  return kOk;
}

int doEcho() {
  _setmode(_fileno(stdin), _O_BINARY);
  _setmode(_fileno(stdout), _O_BINARY);
  char buf[4096];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, stdin)) > 0) {
    if (std::fwrite(buf, 1, n, stdout) != n) return kOther;
    std::fflush(stdout);
  }
  return kOk;
}

int doEnv(const std::wstring& name) { return GetEnvironmentVariableW(name.c_str(), nullptr, 0) > 0 ? kOk : kBlocked; }

int run(const std::vector<std::wstring>& args) {
  for (size_t i = 0; i < args.size(); ++i) {
    const std::wstring& a = args[i];
    const bool has_value = i + 1 < args.size();
    int rc;
    if (a == L"--spawn") {
      rc = doSpawn();
    } else if (a == L"--alloc-mb" && has_value) {
      rc = doAlloc(std::stoll(args[++i]));
    } else if (a == L"--sleep-ms" && has_value) {
      std::this_thread::sleep_for(std::chrono::milliseconds(std::stoll(args[++i])));
      rc = kOk;
    } else if (a == L"--echo-stdin") {
      rc = doEcho();
    } else if (a == L"--env" && has_value) {
      rc = doEnv(args[++i]);
    } else {
      rc = kOther;
    }
    if (rc != kOk) return rc;
  }
  return kOk;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  try {
    return run(std::vector<std::wstring>(argv + 1, argv + argc));
  } catch (const std::exception&) {
    return kOther;
  }
}
