#include "app/install_audit.h"

#include <stdexcept>

#include "auth/audit_log.h"
#include "db/database.h"
#include "integrity/audit_key.h"
#include "integrity/reseal_command.h"
#include "nvrcore/log.h"
#include "nvrstore/keys.h"

namespace nvr::server::app {

std::optional<InstallAuditArgs> parseInstallAuditArgs(const std::vector<std::string>& args) {
  if (args.empty() || (args[0] != "system.uninstall" && args[0] != "system.reinstall")) return std::nullopt;
  InstallAuditArgs out{args[0], ""};
  for (size_t i = 1; i < args.size(); ++i) {
    if (args[i] == "--reason" && i + 1 < args.size())
      out.reason = args[++i];
    else
      return std::nullopt;
  }
  return out;
}

int runInstallAudit(db::Database& db, nvr::store::KeyStore& keys, const InstallAuditArgs& args) {
  try {
    // server.cpp 의 감사 로그와 같은 키로 쓴다 — 서버가 읽는 같은 감사 표 · 체인에 남는다.
    auth::AuditLog audit(db, integrity::loadAuditKey(keys));
    auth::AuditEvent ev;
    ev.action = args.action;
    ev.category = "security";  // 카탈로그(V4 표) — 분류 표에 없는 system.* 는 config 로 떨어지므로 정해 준다
    ev.target = "nvr-server";
    ev.reason = args.reason;
    const integrity::LocalAdmin who = integrity::checkInstallerAdmin();
    if (!who.ok) {
      ev.result = "denied";
      ev.reason = who.how;
      audit.write(ev);
      nvr::log::json({{"level", "error"}, {"event", "system.install_audit_denied"}, {"reason", who.how}});
      return 1;
    }
    ev.detail = {{"local_admin", who.how}};
    if (!audit.write(ev)) throw std::runtime_error("감사 행을 남기지 못했다(감사 저장소 가득 참)");
    nvr::log::json({{"event", "system.install_audit"}, {"action", args.action}});
    return 0;
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "system.install_audit_failed"}, {"error", e.what()}});
    return 1;
  }
}

}  // namespace nvr::server::app
