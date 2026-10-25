#include "ingest/session_budget.h"

#include <algorithm>

#include "live/ladder.h"

namespace nvr::server::ingest {

BudgetCheck checkSessionBudget(const nvr::dto::Camera& cam, const nvr::dto::RecordingSettings& next, int peer_sessions) {
  BudgetCheck r;
  r.max_sessions = live::effectiveMaxSessions(cam);
  // 녹화(주) 1 + 이중 녹화(부) 1 + 전이 예비 1. 서브 녹화(secondary_stream)는 아직 dto 에 없어 0 이다.
  // 이중 녹화(부)는 피어 노드가 연다 — 피어가 이미 그보다 많이 열고 있으면(겹침 · 남은 세션) 그 수를 센다.
  const int main = next.mode != "off" ? 1 : 0;
  const int dual = next.dual_record ? 1 : 0;
  r.needed = main + std::max(dual, std::max(0, peer_sessions)) + live::kTransitionReserve;
  // 검사는 켜는 저장에만 한다 — 이미 켜진 설정의 다른 값(보존 기간 등)을 바꾸는 저장은 막지 않는다.
  const bool turning_on = next.dual_record && !cam.recording.dual_record;
  r.ok = !turning_on || r.needed <= r.max_sessions;
  return r;
}

}  // namespace nvr::server::ingest
