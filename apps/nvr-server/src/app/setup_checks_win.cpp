// 설치 관리자 즉시 검사의 Windows 부분 — NTFS · 드라이브 비교 · 시스템 드라이브 · UTF-8 명령줄.
#include "app/setup_checks.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

// CommandLineToArgvW 는 shell32 에 있다 — nvrsrv_app 의 링크 목록에 없어 여기서 더한다.
#pragma comment(lib, "shell32.lib")

namespace nvr::server::app {

namespace {

std::string utf8(const std::wstring& w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
  return out;
}

}  // namespace

std::optional<std::string> requiredFsMismatch(const std::filesystem::path& existing) {
  wchar_t root[MAX_PATH + 1] = {};
  wchar_t fs_name[MAX_PATH + 1] = {};
  if (!GetVolumePathNameW(existing.c_str(), root, MAX_PATH) ||
      !GetVolumeInformationW(root, nullptr, 0, nullptr, nullptr, nullptr, fs_name, MAX_PATH))
    return std::nullopt;  // 기본 검사처럼 모르면 막지 않는다
  if (_wcsicmp(fs_name, L"NTFS") == 0) return std::nullopt;
  return utf8(fs_name);
}

// 기본 검사(ExtractFileDrive 비교)와 같은 뜻 — 드라이브 문자 · UNC 공유 이름을 대소문자 없이 견준다.
bool sameVolume(const std::filesystem::path& a, const std::filesystem::path& b) {
  const std::wstring ra = std::filesystem::absolute(a).root_name().wstring();
  const std::wstring rb = std::filesystem::absolute(b).root_name().wstring();
  return !ra.empty() && _wcsicmp(ra.c_str(), rb.c_str()) == 0;
}

std::optional<std::filesystem::path> systemVolumeRoot() {
  wchar_t dir[MAX_PATH + 1] = {};
  if (GetSystemDirectoryW(dir, MAX_PATH) == 0) return std::nullopt;
  return std::filesystem::path(dir).root_path();
}

std::vector<std::string> utf8ValidateArgs(const std::vector<std::string>& args) {
  int argc = 0;
  wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (!argv) return args;
  std::vector<std::string> out;
  bool found = false;
  for (int i = 1; i < argc; ++i) {
    if (found)
      out.push_back(utf8(argv[i]));
    else if (std::wstring_view(argv[i]) == L"--validate-setup")
      found = true;
  }
  LocalFree(argv);
  return found && out.size() == args.size() ? out : args;
}

}  // namespace nvr::server::app
