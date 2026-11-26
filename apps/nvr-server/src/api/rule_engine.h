#pragma once
// 이벤트 규칙 실행(PRD R15 · R12.2 `/event-rules` · 설계 S19). 저장된 이벤트마다 켜진 규칙을 평가하고(Active 노드만),
// 맞으면 동작을 차례로 실행하고 감사 event_rule.fire 에 동작별 결과를 남긴다. 실행하는 동작은 audit(E1) · webhook(E2 —
// WebhookSender 큐에 넣기만, api/webhook.h)이다(alarm · record · preset · relay · notify · layout = E3). 저장 검사는 아래
// 지원 목록 밖을 400 으로 막는다.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "api/webhook.h"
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
// rule 의 동작을 차례로 실행한다(하나가 실패해도 나머지는 한다). 결과 [{type, ok, queued?, reason?}].
// webhook 은 webhooks 에 넣기만 한다(nullptr 이면 not_available). rule 의 id 는 토큰 봉인 AAD 에 쓰인다.
nlohmann::json runRuleActions(const nlohmann::json& rule, const nvr::dto::Event& ev, WebhookSender* webhooks);

// 이벤트를 상한 있는 큐에 받아 작업 스레드 하나가 평가한다(리뷰 7a92 F1 — EventIndex::insert 를 부른 녹화 · 수집 ·
// PullPoint 스레드가 nvr.db 질의 · 감사 쓰기를 기다리지 않게). 모양은 S16 AlarmQueue(push · dropped · cap)와 같다.
class RuleEngine {
 public:
  RuleEngine(db::Database& db, auth::AuditLog* audit, std::function<bool()> active,
             std::function<LocalTime(int64_t)> local = systemLocalTime, size_t cap = 1000);
  ~RuleEngine();  // stop()
  // 남은 것을 버리고 작업 스레드와 합류한다. 그 뒤 push 는 무시한다. 여러 번 불러도 된다 — 서버는 cluster 가
  // 사라지기 전에 부른다(평가 중 active 판정이 사라진 cluster 를 보지 않게, 리뷰 7a92 MINOR 1).
  void stop();
  RuleEngine(const RuleEngine&) = delete;
  RuleEngine& operator=(const RuleEngine&) = delete;

  // 곧바로 돌아온다(EventIndex 삽입 리스너). 큐가 차면 가장 오래된 것을 버리고 센다(100건마다 로그).
  void push(const nvr::dto::Event& ev);
  uint64_t dropped() const { return dropped_; }
  // webhook 동작을 넣을 곳(없으면 webhook 동작은 not_available). 엔진보다 오래 살아야 한다
  void setWebhooks(WebhookSender* w) { webhooks_ = w; }
  // 큐가 비고 평가 중인 것이 없을 때까지 기다린다(시험 · 진단)
  void waitIdle();

 private:
  void run();
  void process(const nvr::dto::Event& ev);  // 작업 스레드에서만. 예외를 밖으로 내지 않는다
  db::Database& db_;
  auth::AuditLog* audit_;
  std::function<bool()> active_;
  std::function<LocalTime(int64_t)> local_;
  const size_t cap_;
  std::mutex mu_;
  std::condition_variable cv_, idle_cv_;
  std::deque<nvr::dto::Event> q_;
  bool stop_ = false, busy_ = false;
  std::atomic<uint64_t> dropped_{0};
  std::atomic<WebhookSender*> webhooks_{nullptr};
  std::map<std::string, int64_t> last_fire_us_;  // "규칙|카메라" → 마지막 발동 이벤트 시각(억제, 작업 스레드만)
  std::thread worker_;
};

}  // namespace nvr::server::api
