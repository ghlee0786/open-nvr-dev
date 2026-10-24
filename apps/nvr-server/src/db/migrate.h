#pragma once
// nvr.db 마이그레이션 — migrations/NNNN_<slug>.sql 을 빌드 때 실행 파일에 넣고(builtinMigrations), 시동 때
// schema_migrations 에 없는 번호를 오름차순으로 하나씩 적용한다. 가장 높은 번호가 아니라 집합으로 비교하므로 여러
// 갈래에서 만든 마이그레이션이 어떤 순서로 합쳐져도 빠진 번호가 적용된다. 한번 나간 파일은 고치지 않고 새 번호를 더한다.
#include <span>
#include <string_view>
#include <vector>

struct sqlite3;

namespace nvr::server::db {

struct Migration {
  int id = 0;             // 파일 이름의 NNNN
  std::string_view name;  // 확장자를 뺀 파일 이름(오류 메시지용)
  std::string_view sql;
};

// 빌드 때 만든 목록(번호 오름차순). 정의는 생성 파일 migrations_gen.cpp 에 있다.
std::span<const Migration> builtinMigrations();

// 적용하지 않은 마이그레이션을 번호 오름차순으로 하나씩(각자 트랜잭션) 적용하고 새로 적용한 번호를 돌려준다.
// schema_migrations 가 비어 있고 user_version ≥ 1 인 DB(번호 표가 생기기 전에 설치된 DB)는 0001 을 적용됨으로 둔다.
// 번호가 겹치거나 SQL 이 실패하면 std::runtime_error(실패한 마이그레이션은 되돌린다).
std::vector<int> applyMigrations(sqlite3* db, std::span<const Migration> migrations);

}  // namespace nvr::server::db
