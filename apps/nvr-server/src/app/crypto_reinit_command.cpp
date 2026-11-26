#include "app/crypto_reinit_command.h"

#include <kcrypto/kcrypto.h>

#include <filesystem>
#include <iostream>
#include <thread>

#include "app/mgmt_ip_command.h"
#include "app/node_audit.h"
#include "app/node_keys.h"
#include "auth/audit_log.h"
#include "db/database.h"
#include "integrity/reseal_command.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"

namespace nvr::server::app {

using nlohmann::json;

void writeReinitRequest(db::Database& db, const json& request) { db.localSet(kReinitRequestKey, request.dump()); }

std::optional<json> takeReinitRequest(db::Database& db) {
  std::optional<json> out;
  db.transaction([&](db::Database& d) {
    const std::string v = d.localGet(kReinitRequestKey);
    if (v.empty()) return;
    d.localSet(kReinitRequestKey, "");
    auto j = json::parse(v, nullptr, false);
    if (j.is_object()) out = std::move(j);
  });
  return out;
}

void writeReinitResult(db::Database& db, const json& result) { db.localSet(kReinitResultKey, result.dump()); }

namespace {

// 거부를 서버와 같은 감사 키 · 감사 표에 남긴다(이 프로세스의 모듈은 kc_init 으로 따로 연다).
void auditDenied(const Config& cfg, const std::string& why, const std::string& reason) {
  try {
    if (!std::filesystem::exists(cfg.data_dir / "keys" / "keys.db") || kc_init() != KC_OK) return;
    const auto opened = openKeys(cfg);
    migrateAuditKeyFile(*opened.keys, cfg.data_dir);
    const auto audit_owner = openCommandAudit(cfg, *opened.db, *opened.keys);  // 서버와 같은 audit.db · 체인(ⓐ2)
    auth::AuditLog& audit = *audit_owner;
    auth::AuditEvent ev;
    ev.action = "crypto.reinit";
    ev.username = osUserName();
    ev.target = "kcrypto";
    ev.result = "denied";
    ev.reason = why;
    ev.detail = {{"trigger", "console"}, {"requested_reason", reason}};
    audit.write(ev);
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "crypto.reinit_audit_failed"}, {"error", e.what()}});
  }
}

}  // namespace

int runCryptoReinitCommand(const Config& cfg, const std::string& reason, std::chrono::milliseconds wait) {
  if (reason.empty()) {
    std::cerr << "usage: nvr-server [--config <nvr-server.json>] crypto reinit --reason <사유>\n";
    return 2;
  }
  const auto who = integrity::checkLocalAdmin();
  if (!who.ok) {
    nvr::log::json({{"level", "error"},
                    {"event", "crypto.reinit_denied"},
                    {"reason", who.how},
                    {"hint", "로컬 콘솔에서 관리자 권한(Windows: 관리자 권한으로 실행 · Linux: root)으로 실행한다"}});
    auditDenied(cfg, who.how, reason);
    return 1;
  }
  try {
    auto db = db::Database::open(cfg.data_dir / "nvr.db");
    const int64_t at = nvr::nowUs();
    writeReinitRequest(*db, {{"reason", reason}, {"requested_us", at}, {"os_user", osUserName()}, {"local_admin", who.how}});
    nvr::log::json({{"level", "warn"}, {"event", "crypto.reinit_requested"}, {"reason", reason}, {"os_user", osUserName()}});
    const auto until = std::chrono::steady_clock::now() + wait;
    while (std::chrono::steady_clock::now() < until) {
      const auto r = json::parse(db->localGet(kReinitResultKey), nullptr, false);
      if (r.is_object() && r.value("requested_us", int64_t{0}) == at) {
        std::cout << r.dump() << "\n";
        const std::string result = r.value("result", "");
        return result == "ok" || result == "not_needed" ? 0 : 1;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    std::cerr << "서버의 결과가 없다 — 서버가 돌고 있지 않으면 다음 시작 때 처리한다(시작은 언제나 kc_init 부터 한다)\n";
    return 3;
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "crypto.reinit_request_failed"}, {"error", e.what()}});
    return 1;
  }
}

}  // namespace nvr::server::app
