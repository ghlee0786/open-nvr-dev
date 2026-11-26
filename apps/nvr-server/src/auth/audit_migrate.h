#pragma once
// 1판 nvr.db 의 옛 audit 표를 audit.db 로 옮긴다(PRD R8.11 「1판 nvr.db audit 표 이전」). 옛 표는 지우지 않고 읽기만 한다.
#include <cstdint>
#include <functional>
#include <vector>

#include "auth/audit_log.h"
#include "db/database.h"

namespace nvr::server::auth {

struct AuditMigrateResult {
  bool migrated = false;  // 이번에 옮긴 행이 있다(audit.migrate 행을 썼다)
  bool delta = false;     // 앞 이전 뒤 옛 표에 더 쌓인 행만 옮겼다
  int64_t rows = 0;       // 이번에 옮긴 옛 행 수
  bool legacy_chain_ok = true;
  int64_t first_bad_id = 0;  // 옛 체인이 처음 어긋난 id(없으면 0)
};

// 옛 체인을 끝까지 검증하고, 아직 옮기지 않은 행(id > 앞 audit.migrate 의 legacy_last_id)을 id 순서로 audit.db 한 트랜잭션에서
// 새 체인으로 잇고, 바로 뒤에 audit.migrate 행(legacy_rows · legacy_first_id · legacy_last_id · legacy_head · legacy_chain_ok ·
// first_bad_id · delta)을 쓴다. 옮길 행이 없으면 아무것도 쓰지 않는다(두 번 돌려도 같음). 옛 체인이 깨져 있어도 옮기고
// audit.migrate 를 failed(legacy_chain_broken)로 남긴다. 실패하면 audit.db 는 그대로(되돌림)이고 던진다.
// on_row 는 시험의 실패 주입용(AuditLog::importRows 로 넘긴다).
AuditMigrateResult migrateLegacyAudit(db::Database& nvr_db, const std::vector<uint8_t>& audit_key, AuditLog& audit,
                                      const std::function<void(size_t)>& on_row = {});

}  // namespace nvr::server::auth
