#pragma once
// 노드 감사 로그 열기(PRD R8.11): <data>/audit.db 를 열고 1판 nvr.db 의 옛 audit 표를 옮긴다(auth/audit_migrate).
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "auth/audit_log.h"
#include "db/database.h"

namespace nvr::server::app {

// 열기 · 이전이 실패하면 critical 로그(audit.open_failed)를 남긴다. 인증 구성(certified)이면 nullptr — 용량 · 노드 밖
// 앵커 · 보관 정리가 없는 옛 표로 운영하지 않고 시동을 거부한다. 표준 구성은 옛 nvr.db 표에 쓰는 감사 로그를 돌려준다 —
// 감사를 잃지 않게(가용성). 다음 시동이 다시 옮긴다. background 는 AuditOptions::background(주기 작업 스레드).
std::unique_ptr<auth::AuditLog> openNodeAudit(const std::filesystem::path& data_dir, db::Database& nvr_db,
                                              const std::vector<uint8_t>& audit_key, const std::string& node_id,
                                              bool certified, bool background = true);

}  // namespace nvr::server::app
