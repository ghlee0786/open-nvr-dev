#include "app/node_audit.h"

#include <kcrypto/kcrypto.h>

#include <exception>
#include <stdexcept>

#include "auth/audit_migrate.h"
#include "integrity/audit_key.h"
#include "nvrcore/log.h"

namespace nvr::server::app {

std::unique_ptr<auth::AuditLog> openNodeAudit(const std::filesystem::path& data_dir, db::Database& nvr_db,
                                              const std::vector<uint8_t>& audit_key, const std::string& node_id,
                                              bool certified, bool background) {
  try {
    auth::AuditOptions o;
    o.node_id = node_id;
    o.background = background;
    auto audit = auth::AuditLog::open(data_dir / "audit.db", audit_key, o);
    const auto r = auth::migrateLegacyAudit(nvr_db, audit_key, *audit);
    if (r.migrated)
      nvr::log::json({{"level", "info"},
                      {"event", "audit.legacy_migrated"},
                      {"rows", r.rows},
                      {"delta", r.delta},
                      {"legacy_chain_ok", r.legacy_chain_ok}});
    return audit;
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "critical"},
                    {"event", "audit.open_failed"},
                    {"error", e.what()},
                    {"hint", certified ? "audit.db 를 열거나 옛 감사 표를 옮기지 못했다 — 인증 구성은 시동을 거부한다(audit.db · "
                                         "디스크를 확인한 뒤 다시 시작)"
                                       : "audit.db 를 열거나 옛 감사 표를 옮기지 못해 이번 시동은 nvr.db 옛 표에 쓴다 — 다음 "
                                         "시동이 다시 옮긴다"}});
  }
  if (certified) return nullptr;
#if defined(_MSC_VER)
#pragma warning(suppress : 4996)  // 옛 표 — 위가 실패했을 때만
#endif
  return std::unique_ptr<auth::AuditLog>(new auth::AuditLog(nvr_db, audit_key));
}

std::unique_ptr<auth::AuditLog> openCommandAudit(const Config& cfg, db::Database& nvr_db, nvr::store::KeyStore& keys) {
  auto key = integrity::loadAuditKey(keys);
  const std::string node_id = cfg.node_id.empty() ? nvr_db.localGet("node.uuid") : cfg.node_id;  // nodeIdOf 와 같은 규칙
  auto audit = openNodeAudit(cfg.data_dir, nvr_db, key, node_id, cfg.product.profile == "certified", false);
  kc_secure_zero(key.data(), key.size());
  if (!audit) throw std::runtime_error("감사 저장소(audit.db)를 열 수 없다 — 인증 구성은 감사 없이 관리 명령을 하지 않는다");
  return audit;
}

}  // namespace nvr::server::app
