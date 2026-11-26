#pragma once
// 알람 저장소(PRD R12.5 「알람」 · S16). 규칙 계약(S19) 전까지의 기본 규칙: severity ≥ 2(높음 · 심각) 이벤트가 알람이 되고,
// 같은 카메라 · 유형의 닫히지 않은 알람이 첫 이벤트부터 60초 안이면 그 알람에 묶는다(count · severity 최댓값). rule_id 는 비운다.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "db/database.h"
#include "nvrcore/dto.h"

namespace nvr::server::api {

class AlarmStore {
 public:
  static constexpr int kMinSeverity = 2;
  static constexpr int64_t kGroupWindowUs = 60'000'000;

  explicit AlarmStore(db::Database& db) : db_(db) {}

  // 저장된 이벤트 하나를 기본 규칙으로 본다. 알람이 생기거나 묶였으면 그 알람 행.
  std::optional<nlohmann::json> onEvent(const nvr::dto::Event& ev);
  std::optional<nlohmann::json> get(const std::string& id);
  // states 가 비면 모두. opened_us ∈ [from_us, to_us)(0 이면 그쪽 제한 없음). 새것부터 limit 개.
  std::vector<nlohmann::json> list(const std::vector<std::string>& states, int64_t from_us, int64_t to_us, int limit = 1000);
  // 상태 · 담당 · 메모를 바꾼다(closed 면 closed_us 도). 바뀐 행.
  nlohmann::json update(const std::string& id, const std::string& state, const std::string& owner, const std::string& memo,
                        int64_t closed_us);

  static bool closed(const std::string& state) { return state == "resolved" || state == "false_alarm"; }

 private:
  db::Database& db_;
};

}  // namespace nvr::server::api
