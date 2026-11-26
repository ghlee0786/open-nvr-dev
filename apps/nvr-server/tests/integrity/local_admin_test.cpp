// 로컬 관리 명령의 확인(PRD R1.5 · R21.8): 승격된 Administrators 토큰이고 활성 콘솔 세션에서 도는가. WinRM · PsExec · 예약 작업 ·
// 서비스는 세션 0 이라 원격 데스크톱 표시가 없어도 로컬 콘솔이 아니다.
#include <gtest/gtest.h>

#include <cstdlib>

#include "integrity/reseal_command.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using namespace nvr::server::integrity;

TEST(LocalAdminConsole, OnlyElevatedAdministratorOnActiveConsoleSession) {
  EXPECT_TRUE(judgeConsole(true, 1, 1, false).ok);
  EXPECT_EQ(judgeConsole(true, 1, 1, false).how, "elevated");
  EXPECT_EQ(judgeConsole(false, 1, 1, false).how, "not_admin");
  EXPECT_FALSE(judgeConsole(false, 1, 1, false).ok);
  // 원격 데스크톱 — 세션 번호가 콘솔과 다르다.
  EXPECT_FALSE(judgeConsole(true, 2, 1, true).ok);
  EXPECT_EQ(judgeConsole(true, 2, 1, true).how, "remote_session");
  // 세션 0(WinRM · 서비스 · 예약 작업)은 원격 데스크톱 표시가 없어도 로컬 콘솔이 아니다.
  EXPECT_FALSE(judgeConsole(true, 0, 1, false).ok);
  EXPECT_EQ(judgeConsole(true, 0, 1, false).how, "not_console");
  // 다른 로컬 세션(빠른 사용자 전환으로 밀려난 세션)도 활성 콘솔이 아니다.
  EXPECT_EQ(judgeConsole(true, 2, 3, false).how, "not_console");
  // 활성 콘솔이 없다(붙거나 떨어지는 중).
  EXPECT_FALSE(judgeConsole(true, 0xFFFFFFFFu, 0xFFFFFFFFu, false).ok);
}

#ifdef _WIN32
// 이 프로세스의 실제 값과 같게 판정한다(시험용 우회 변수 없이).
TEST(LocalAdminConsole, MatchesThisProcess) {
  _putenv_s("NVR_TEST_ASSUME_LOCAL_ADMIN", "");
  BOOL admin = FALSE;
  SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
  PSID sid = nullptr;
  ASSERT_TRUE(AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &sid));
  CheckTokenMembership(nullptr, sid, &admin);
  FreeSid(sid);
  DWORD session = 0;
  ASSERT_TRUE(ProcessIdToSessionId(GetCurrentProcessId(), &session));
  EXPECT_EQ(checkLocalAdmin().ok, admin && session == WTSGetActiveConsoleSessionId());
}
#endif
