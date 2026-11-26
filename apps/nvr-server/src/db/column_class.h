#pragma once
// 복제 표 열의 공개 · 비밀 분류(spare 23) — 표 → 열 → 분류를 여기 한 곳에만 둔다. 복제 표에 열을 더하면 여기에도 더해야
// 스키마 시험(ColumnClass.EveryReplicatedColumnIsClassified)이 통과한다. 대장 조회처럼 행을 그대로 보여 주는 곳은
// maskSecrets 로 가린다(분류 안 된 열도 가린다 — 새 비밀 열이 분류 전에 새지 않게).
// 분류는 「어디로 내보내도 되나」 의 근거다 — 보여 주는 곳(대장 조회 등)은 Secret 을 가리고, 설정 백업은 Secret 도 담는다
// (복원에 해시 · 봉인이 필요하고 백업 파일 자체가 백업 비밀번호로 암호화된다 — R21.8).
#include <optional>
#include <string_view>

#include <nlohmann/json.hpp>

namespace nvr::server::db {

enum class ColumnClass {
  Public,
  Secret,         // 비밀번호 해시 · 토큰 해시 · 봉인한 비밀 · 인증 캐시 · 외부 대상 설정(토큰이 들 수 있음)
  SettingValue,   // settings.value — 보안 키(Database::classify == security)면 비밀
  NestedRow,      // repl_conflicts.json — 그 행의 표(table 열) 분류로 다시 가린다
};

// 모르는 표 · 열이면 nullopt.
std::optional<ColumnClass> columnClass(std::string_view table, std::string_view column);

// row 의 비밀 열(분류 안 된 열 포함)을 null 로 바꾼다. 하나라도 가렸으면 true.
bool maskSecrets(std::string_view table, nlohmann::json& row);

}  // namespace nvr::server::db
