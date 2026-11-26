#pragma once
// nvr.db 마이그레이션 — migrations/NNNN_<slug>.sql 을 빌드 때 실행 파일에 넣고(builtinMigrations), 시동 때
// schema_migrations 에 없는 번호를 오름차순으로 하나씩 적용한다. 0510 이하는 집합으로 비교해 빠진 번호를 채운다(이미 나간
// 판). 0511 부터는 번호가 스키마 판이라(PRD R7.4) 새 번호는 그때 가장 큰 번호보다 커야 한다 — 적용된 가장 큰 번호보다
// 작은 새 번호(kOrderedFrom 이상)가 있으면 시작하지 않는다. 한번 나간 파일은 고치지 않고 새 번호를 더한다.
#include <span>
#include <string_view>
#include <vector>

struct sqlite3;

namespace nvr::server::db {

// 이 번호부터 「새 번호 > 적용된 가장 큰 번호」 를 지킨다.
constexpr int kOrderedFrom = 511;

struct Migration {
  int id = 0;             // 파일 이름의 NNNN
  std::string_view name;  // 확장자를 뺀 파일 이름(오류 메시지용)
  std::string_view sql;
};

// 빌드 때 만든 목록(번호 오름차순). 정의는 생성 파일 migrations_gen.cpp 에 있다.
std::span<const Migration> builtinMigrations();

// 적용하지 않은 마이그레이션을 번호 오름차순으로 하나씩(각자 트랜잭션) 적용하고 새로 적용한 번호를 돌려준다.
// schema_migrations 가 비어 있고 user_version ≥ 1 인 DB(번호 표가 생기기 전에 설치된 DB)는 0001 을 적용됨으로 둔다.
// 번호가 겹치거나, kOrderedFrom 이상의 새 번호가 적용된 가장 큰 번호보다 작거나, SQL 이 실패하면 std::runtime_error
// (실패한 마이그레이션은 되돌린다 · 번호 검사 실패는 아무것도 적용하지 않는다).
std::vector<int> applyMigrations(sqlite3* db, std::span<const Migration> migrations);

}  // namespace nvr::server::db
