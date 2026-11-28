// --setup 의 데이터 폴더 잠금(Linux) — 0700(설치를 돌린 root 만). 패키지 postinst 가 서비스 사용자 소유로 바꾼다.
#include "app/setup_command.h"

namespace nvr::server::app {

bool restrictDataDir(const std::filesystem::path& dir, std::string* why) {
  std::error_code ec;
  std::filesystem::permissions(dir, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace, ec);
  if (ec) *why = "데이터 폴더 권한을 바꾸지 못했다(" + ec.message() + ")";
  return !ec;
}

}  // namespace nvr::server::app
