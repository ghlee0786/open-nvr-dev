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

std::optional<SessionBudgetExceeded> checkSessionBudget(const nvr::dto::Camera& before, const nvr::dto::Camera& after) {
  if (!after.recording.dual_record) return std::nullopt;
  // 검사는 켜는 저장 · 한도를 바꾸는 저장에만 — 실측 한도가 내려가 이미 넘친 카메라의 이름 · 보존 기간 고침은 막지 않는다.
  if (before.recording.dual_record && before.max_sessions == after.max_sessions) return std::nullopt;
  const int main = after.recording.mode != "off" ? 1 : 0;
  SessionBudgetExceeded r{effectiveMaxSessions(after), main + 1 + kTransitionReserve};
  if (r.needed <= r.max_sessions) return std::nullopt;
  return r;
}

}  // namespace nvr::server::ingest
