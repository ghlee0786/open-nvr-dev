#pragma once
// 이벤트 규칙 실행 E1(PRD R15 · R12.2 `/event-rules` · 설계 S19). 저장된 이벤트마다 켜진 규칙을 평가하고(Active 노드만),
// 맞으면 동작을 차례로 실행하고 감사 event_rule.fire 에 동작별 결과를 남긴다. E1 이 실행하는 동작은 audit 하나다
// (webhook = E2, alarm · record · preset · relay · notify · layout = E3). 저장 검사는 아래 지원 목록 밖을 400 으로 막는다.
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "auth/audit_log.h"
#include "db/database.h"
#include "nvrcore/dto.h"

namespace nvr::server::api {

// 이 서버가 지금 실행하는 트리거 · 동작(E1)
bool ruleTriggerSupported(const std::string& type);
bool ruleActionSupported(const std::string& type);
const char* ruleTriggersSupportedText();  // 오류 · PRD 문구용
const char* ruleActionsSupportedText();

struct LocalTime {
  int weekday = 1;  // 1 월 … 7 일
  int minute = 0;   // 0~1439(서버 지역 시각)
};
LocalTime systemLocalTime(int64_t us);

struct RuleStep {
  std::string condition;  // trigger · cameras · schedule · object · min_duration_s · armed
  bool ok = false;
  std::string why;
};
struct RuleEval {
  bool matched = false;
  std::vector<RuleStep> steps;
};
// rule: GET /event-rules 한 항목 모양({triggers, conditions, actions, …}). 억제(suppress_s)는 RuleEngine 이 본다.
RuleEval evaluateRule(db::Database& db, const nlohmann::json& rule, const nvr::dto::Event& ev, LocalTime at);
// 동작을 차례로 실행한다(하나가 실패해도 나머지는 한다). 결과 [{type, ok, reason?}]
nlohmann::json runRuleActions(const nlohmann::json& actions);

class RuleEngine {
 public:
  RuleEngine(db::Database& db, auth::AuditLog* audit, std::function<bool()> active,
             std::function<LocalTime(int64_t)> local = systemLocalTime);
  // 이벤트 저장 뒤 부른다(EventIndex 삽입 리스너). 예외를 밖으로 내지 않는다.
  void onEvent(const nvr::dto::Event& ev);

 private:
  db::Database& db_;
  auth::AuditLog* audit_;
  std::function<bool()> active_;
  std::function<LocalTime(int64_t)> local_;
  std::mutex mu_;
  std::map<std::string, int64_t> last_fire_us_;  // "규칙|카메라" → 마지막 발동 이벤트 시각(억제)
};

}  // namespace nvr::server::api
