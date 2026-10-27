#include "net/netfilter_command.h"

#include <iostream>

#include "auth/audit_log.h"
#include "db/database.h"
#include "integrity/audit_key.h"
#include "integrity/config_mac.h"
#include "integrity/reseal_command.h"
#include "net/netfilter.h"
#include "nvrcore/log.h"
#include "nvrstore/keys.h"

namespace nvr::server::net {

int runAdminCommand(const app::Config& cfg, db::Database& db, nvr::store::KeyStore& keys,
                    const std::vector<std::string>& args) {
  if (args != std::vector<std::string>{"netfilter", "off"}) {
    std::cerr << "usage: nvr-server [--config <nvr-server.json>] admin netfilter off\n";
    return 2;
  }
  try {
    // 서버와 같은 감사 키 · 감사 표에 남긴다(--reseal-config 와 같다).
    auth::AuditLog audit(db, integrity::loadAuditKey(keys));
    NetFilter filter(db);
    const NetFilterConfig before = filter.config();

    auth::AuditEvent ev;
    ev.action = "netfilter.change";
    ev.target = "netfilter";
    ev.detail = {{"before", before}, {"local", true}};
    const integrity::LocalAdmin who = integrity::checkLocalAdmin();
    if (!who.ok) {
      ev.result = "denied";
      ev.reason = who.how;
      audit.write(ev);
      nvr::log::json({{"level", "error"},
                      {"event", "netfilter.off_denied"},
                      {"reason", who.how},
                      {"hint", "로컬 콘솔에서 관리자 권한(Windows: 관리자 권한으로 실행 · Linux: root)으로 실행한다"}});
      return 1;
    }
    ev.detail["local_admin"] = who.how;

    integrity::ConfigMacGuard guard(db, integrity::loadConfigMacKey(keys), cfg.config_file);
    const bool sealed = guard.startupCheck().ok;
    NetFilterConfig after = before;
    after.mode = "off";
    filter.set(after);
    // 바꾸기 전에 기록과 맞았으면 이 변경만 봉인한다. 아니면 다음 시동이 설정 MAC 실패로 알린다(확인 뒤 --reseal-config).
    if (sealed) guard.resealAll();
    ev.detail["after"] = after;
    ev.detail["resealed"] = sealed;
    audit.write(ev);
    nvr::log::json({{"event", "netfilter.off"}, {"from", before.mode}, {"resealed", sealed}});
    return 0;
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "netfilter.off_failed"}, {"error", e.what()}});
    return 1;
  }
}

}  // namespace nvr::server::net
