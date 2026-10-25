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

struct LocalAdmin {
  bool ok = false;
  std::string how;  // ok 면 확인 방법(elevated · root · test_assume), 아니면 거부 사유(not_admin · remote_session)
};

bool envIs(const char* name, const char* value) {
  const char* e = std::getenv(name);
  return e && std::string(e) == value;
}

LocalAdmin checkLocalAdmin() {
  if (nvr::Edition::current().isDev() && envIs("NVR_TEST_ASSUME_LOCAL_ADMIN", "1")) return {true, "test_assume"};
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
  if (geteuid() != 0) return {false, "not_admin"};
  if (std::getenv("SSH_CONNECTION") || std::getenv("SSH_TTY")) return {false, "remote_session"};
  return {true, "root"};
#endif
}

}  // namespace

int runResealConfig(const app::Config& cfg, const std::string& passphrase) {
  try {
    // server.cpp 의 openKeyStore · 감사 로그와 같은 길로 연다 — 서버가 읽는 같은 감사 표에 남는다.
    fs::create_directories(cfg.data_dir / "keys");
    auto keystore =
        nvr::store::KeyStore::openOrCreate(cfg.data_dir / "keys" / "kek.bin", passphrase, cfg.kek_iterations);
    auto db = db::Database::open(cfg.data_dir / "nvr.db");
    auth::AuditLog audit(*db, loadAuditKey(*keystore, cfg.data_dir / "keys" / "audit.key"));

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

    ConfigMacGuard guard(*db, loadConfigMacKey(*keystore), cfg.config_file);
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
