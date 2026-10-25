#pragma once
// 노드 판 정보(PRD R7.8): {sw, schema, proto}. 하트비트에 싣는다. 호환 판정 · whois · 로그인 응답은 H6 가 이 자리를 쓴다.
#include <nlohmann/json.hpp>

#include "db/database.h"

namespace nvr::server::cluster {

// sw = 빌드 판(프로젝트 VERSION), schema = 적용된 nvr.db 마이그레이션의 가장 큰 번호, proto = "<주>.<부>"
nlohmann::json versions(db::Database& db);

}  // namespace nvr::server::cluster
