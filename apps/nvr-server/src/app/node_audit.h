#pragma once
// 노드 감사 로그 열기(PRD R8.11): <data>/audit.db 를 열고 1판 nvr.db 의 옛 audit 표를 옮긴다(auth/audit_migrate).
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "app/config.h"
#include "auth/audit_log.h"
#include "db/database.h"

namespace nvr::store {
class KeyStore;
}

namespace nvr::server::app {

// 열기 · 이전이 실패하면 critical 로그(audit.open_failed)를 남긴다. 인증 구성(certified)이면 nullptr — 용량 · 노드 밖
// 앵커 · 보관 정리가 없는 옛 표로 운영하지 않고 시동을 거부한다. 표준 구성은 옛 nvr.db 표에 쓰는 감사 로그를 돌려준다 —
// 감사를 잃지 않게(가용성). 다음 시동이 다시 옮긴다. background 는 AuditOptions::background(주기 작업 스레드).
std::unique_ptr<auth::AuditLog> openNodeAudit(const std::filesystem::path& data_dir, db::Database& nvr_db,
                                              const std::vector<uint8_t>& audit_key, const std::string& node_id,
                                              bool certified, bool background = true);

// 로컬 관리 명령(서버와 다른 프로세스)의 감사 로그 — 서버와 같은 audit.db · 같은 체인(U-015 ⓐ2). 서버가 꺼져 있으면 옛 표
// 이전도 이 명령이 한다(처음 audit.db 를 여는 쪽). 주기 작업 스레드는 띄우지 않는다. 인증 구성에서 열 수 없으면 던진다 —
// 감사 없이 관리 동작을 하지 않는다.
std::unique_ptr<auth::AuditLog> openCommandAudit(const Config& cfg, db::Database& nvr_db, nvr::store::KeyStore& keys);

}  // namespace nvr::server::app
