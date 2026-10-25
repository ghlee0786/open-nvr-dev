#include "app/keys_platform.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <iostream>

namespace nvr::server::app {

const char* platformKwkProvider() { return "dpapi-machine"; }

std::unique_ptr<nvr::store::IKwkProvider> makePlatformKwkProvider() { return nvr::store::makeDpapiKwkProvider(); }

bool localAdminConsole(std::string* why) {
  BOOL admin = FALSE;
  SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
  PSID admins = nullptr;
  if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &admins)) {
    // 승격되지 않은 토큰은 Administrators 가 "거부 전용"이라 CheckTokenMembership 이 FALSE 를 준다.
    if (!CheckTokenMembership(nullptr, admins, &admin)) admin = FALSE;
    FreeSid(admins);
  }
  if (!admin) {
    if (why) *why = "관리자 권한(승격된 명령 프롬프트)으로 돌려야 한다";
    return false;
  }
  // 원격 데스크톱 세션은 로컬 콘솔이 아니다.
  DWORD session = 0;
  if (!ProcessIdToSessionId(GetCurrentProcessId(), &session) || session != WTSGetActiveConsoleSessionId()) {
    if (why) *why = "서버의 로컬 콘솔 세션에서 돌려야 한다(원격 세션 거부)";
    return false;
  }
  return true;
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
