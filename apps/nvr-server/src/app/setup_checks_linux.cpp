// 설치 관리자 즉시 검사의 Linux 부분 — NTFS · 시스템 드라이브 구분이 없고 명령줄은 이미 UTF-8 이다.
#include "app/setup_checks.h"

#include <sys/stat.h>

namespace nvr::server::app {

std::optional<std::string> requiredFsMismatch(const std::filesystem::path&) { return std::nullopt; }

// 드라이브 문자가 없으므로 같은 장치(st_dev)인지로 본다.
bool sameVolume(const std::filesystem::path& a, const std::filesystem::path& b) {
  struct stat sa {}, sb {};
  return ::stat(a.c_str(), &sa) == 0 && ::stat(b.c_str(), &sb) == 0 && sa.st_dev == sb.st_dev;
}

std::optional<std::filesystem::path> systemVolumeRoot() { return std::nullopt; }

std::vector<std::string> utf8ValidateArgs(const std::vector<std::string>& args) { return args; }

}  // namespace nvr::server::app
