#include "ingest/session_budget.h"

namespace nvr::server::ingest {

int effectiveMaxSessions(const nvr::dto::Camera& cam) {
  if (cam.max_sessions && *cam.max_sessions >= 1) return *cam.max_sessions;
  if (cam.rtsp_cache.is_object()) {
    const auto it = cam.rtsp_cache.find("observed_max_sessions");
    if (it != cam.rtsp_cache.end() && it->is_number_integer() && it->get<int64_t>() >= 1 && it->get<int64_t>() <= 1000)
      return static_cast<int>(it->get<int64_t>());
  }
  return kDefaultMaxSessions;
}

namespace {

// 이중 녹화가 켜진 녹화 설정이 쓰는 세션(녹화 주 1 + 이중 녹화 1 + 전이 예비 1), 꺼져 있으면 0
int needed(const nvr::dto::Camera& c) {
  if (!c.recording.dual_record) return 0;
  return (c.recording.mode != "off" ? 1 : 0) + 1 + kTransitionReserve;
}

}  // namespace

std::optional<SessionBudgetExceeded> checkSessionBudget(const nvr::dto::Camera& before, const nvr::dto::Camera& after) {
  const int need = needed(after);
  if (need == 0) return std::nullopt;
  // 쓰는 세션이 늘지 않고 관리자 한도도 그대로인 저장은 보지 않는다 — 실측 한도가 내려가 이미 넘친 카메라의 이름 · 보존 기간
  // 고침은 막지 않는다. 켜기 · 녹화 off → 켜기(리뷰 b444 F1) · 한도 바꾸기는 잰다.
  if (need <= needed(before) && before.max_sessions == after.max_sessions) return std::nullopt;
  SessionBudgetExceeded r{effectiveMaxSessions(after), need};
  if (r.needed <= r.max_sessions) return std::nullopt;
  return r;
}

}  // namespace nvr::server::ingest
