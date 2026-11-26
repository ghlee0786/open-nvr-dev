#include "app/force_active_command.h"

#include <kcrypto/kcrypto.h>

#include <filesystem>

#include "app/mgmt_ip_command.h"
#include "app/node_audit.h"
#include "app/node_keys.h"
#include "auth/audit_log.h"
#include "cluster/force_active.h"
#include "integrity/reseal_command.h"
#include "nvrcore/log.h"

namespace nvr::server::app {

namespace {

// 거부를 서버와 같은 감사 키 · 감사 표에 남긴다. 키를 아직 만들지 않은 노드이거나 이 사용자가 키를 열지 못하면 로그만 남는다.
void auditDenied(const Config& cfg, const std::string& why, const std::string& reason) {
  try {
    if (!std::filesystem::exists(cfg.data_dir / "keys" / "keys.db") || kc_init() != KC_OK) return;
    const auto opened = openKeys(cfg);
    migrateAuditKeyFile(*opened.keys, cfg.data_dir);
    const auto audit_owner = openCommandAudit(cfg, *opened.db, *opened.keys);  // 서버와 같은 audit.db · 체인(ⓐ2)
    auth::AuditLog& audit = *audit_owner;
    auth::AuditEvent ev;
    ev.action = "cluster.force_active";
    ev.username = osUserName();
    ev.target = nodeIdOf(cfg, opened);
    ev.result = "denied";
    ev.reason = why;
    ev.detail = {{"local", true}, {"requested_reason", reason}};
    audit.write(ev);
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "cluster.force_active_audit_failed"}, {"error", e.what()}});
  }
}

}  // namespace

int runForceActiveCommand(const Config& cfg, const std::string& reason) {
  if (reason.empty()) return cluster::forceActive(cfg.data_dir / "nvr.db", cfg.node_id, reason);  // 인자 오류 2
  const auto who = integrity::checkLocalAdmin();
  if (!who.ok) {
    nvr::log::json({{"level", "error"},
                    {"event", "cluster.force_active_denied"},
                    {"reason", who.how},
                    {"hint", "로컬 콘솔에서 관리자 권한(Windows: 관리자 권한으로 실행 · Linux: root)으로 실행한다"}});
    auditDenied(cfg, who.how, reason);
    return 1;
  }
  return cluster::forceActive(cfg.data_dir / "nvr.db", cfg.node_id, reason, {osUserName(), who.how});
}

}  // namespace nvr::server::app
