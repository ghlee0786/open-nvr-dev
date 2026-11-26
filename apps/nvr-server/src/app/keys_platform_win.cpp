#include "app/keys_platform.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <iostream>

#include "integrity/reseal_command.h"

namespace nvr::server::app {

const char* platformKwkProvider() { return "dpapi-machine"; }

std::unique_ptr<nvr::store::IKwkProvider> makePlatformKwkProvider() { return nvr::store::makeDpapiKwkProvider(); }

bool localAdminConsole(std::string* why) {
  const auto who = integrity::osLocalAdmin();
  if (!who.ok && why)
    *why = who.how == "not_admin" ? "관리자 권한(승격된 명령 프롬프트)으로 돌려야 한다"
                                  : "서버의 로컬 콘솔 세션에서 돌려야 한다(원격 세션 거부)";
  return who.ok;
}

std::string readConsoleSecret(const char* prompt) {
  std::cerr << prompt << std::flush;
  HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
  DWORD mode = 0;
  const bool console = GetConsoleMode(h, &mode) != 0;
  if (console) SetConsoleMode(h, mode & ~static_cast<DWORD>(ENABLE_ECHO_INPUT));
  std::string line;
  std::getline(std::cin, line);
  if (console) SetConsoleMode(h, mode);
  std::cerr << "\n";
  if (!line.empty() && line.back() == '\r') line.pop_back();
  return line;
}

}  // namespace nvr::server::app
