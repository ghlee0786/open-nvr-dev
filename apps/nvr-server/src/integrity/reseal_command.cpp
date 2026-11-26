#include "integrity/reseal_command.h"

#include <cstdlib>
#include <filesystem>
#include <stdexcept>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "auth/audit_log.h"
#include "db/database.h"
#include "integrity/audit_key.h"
#include "integrity/config_mac.h"
#include "nvrcore/edition.h"
#include "nvrcore/log.h"
#include "nvrstore/keys.h"

namespace nvr::server::integrity {

namespace fs = std::filesystem;

namespace {

bool envIs(const char* name, const char* value) {
  const char* e = std::getenv(name);
  return e && std::string(e) == value;
}

}  // namespace

LocalAdmin judgeConsole(bool admin, uint32_t session, uint32_t console, bool remote_desktop) {
  if (!admin) return {false, "not_admin"};
  if (remote_desktop) return {false, "remote_session"};
  // WinRM · PsExec · 서비스 · 예약 작업은 세션 0 이다 — 원격 데스크톱 표시가 없어도 로컬 콘솔이 아니다.
  if (console == 0xFFFFFFFFu || session != console) return {false, "not_console"};
  return {true, "elevated"};
}

namespace {

bool testAssume() { return nvr::Edition::current().isDev() && envIs("NVR_TEST_ASSUME_LOCAL_ADMIN", "1"); }

#ifdef _WIN32
// 승격된 Administrators 인가 — 승격되지 않은 토큰은 Administrators 가 "거부 전용" 이라 FALSE 다.
bool administratorsToken() {
  BOOL admin = FALSE;
  SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
  PSID admins = nullptr;
  if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &admins)) {
    if (!CheckTokenMembership(nullptr, admins, &admin)) admin = FALSE;
    FreeSid(admins);
  }
  return admin != FALSE;
}
#endif

}  // namespace

LocalAdmin osLocalAdmin() {
#ifdef _WIN32
  DWORD session = 0;
  if (!ProcessIdToSessionId(GetCurrentProcessId(), &session)) session = 0;
  return judgeConsole(administratorsToken(), session, WTSGetActiveConsoleSessionId(), GetSystemMetrics(SM_REMOTESESSION) != 0);
#else
  if (geteuid() != 0) return {false, "not_admin"};
  if (std::getenv("SSH_CONNECTION") || std::getenv("SSH_TTY")) return {false, "remote_session"};
  return {true, "root"};
#endif
}

LocalAdmin checkLocalAdmin() { return testAssume() ? LocalAdmin{true, "test_assume"} : osLocalAdmin(); }

LocalAdmin checkInstallerAdmin() {
  if (testAssume()) return {true, "test_assume"};
#ifdef _WIN32
  bool elevated = false;
  HANDLE token = nullptr;
  if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
    TOKEN_ELEVATION el{};
    DWORD n = 0;
    elevated = GetTokenInformation(token, TokenElevation, &el, sizeof(el), &n) && el.TokenIsElevated;
    CloseHandle(token);
  }
  if (!elevated) return {false, "not_admin"};
  if (GetSystemMetrics(SM_REMOTESESSION) != 0) return {false, "remote_session"};
  return {true, "elevated"};
#else
  return osLocalAdmin();
#endif
}

int runResealConfig(const app::Config& cfg, db::Database& db, nvr::store::KeyStore& keys) {
  try {
    // server.cpp 의 감사 로그와 같은 키로 쓴다 — 서버가 읽는 같은 감사 표 · 체인에 남는다.
    auth::AuditLog audit(db, loadAuditKey(keys));

    auth::AuditEvent ev;
    ev.action = "config.reseal";
    ev.target = "config";
    const LocalAdmin who = checkLocalAdmin();
    if (!who.ok) {
      ev.result = "denied";
      ev.reason = who.how;
      audit.write(ev);
      nvr::log::json({{"level", "error"},
                      {"event", "integrity.reseal_denied"},
                      {"reason", who.how},
                      {"hint", "로컬 콘솔에서 관리자 권한(Windows: 관리자 권한으로 실행 · Linux: root)으로 실행한다"}});
      return 1;
    }

    ConfigMacGuard guard(db, loadConfigMacKey(keys), cfg.config_file);
    const ConfigMacResult before = guard.verifyAll();
    guard.resealAll();
    ev.detail = {{"mismatched", before.mismatched}, {"local_admin", who.how}};
    audit.write(ev);
    nvr::log::json({{"event", "integrity.config_resealed"}, {"mismatched", before.mismatched}});
    return 0;
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "integrity.reseal_failed"}, {"error", e.what()}});
    return 1;
  }
}

}  // namespace nvr::server::integrity
