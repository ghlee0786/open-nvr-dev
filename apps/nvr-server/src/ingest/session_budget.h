#pragma once
// 카메라 세션 예산(PRD R20.2)의 한도와 설정 검사.
// - 한도 max_sessions: ① 관리자 값(Camera.max_sessions) ② 실측 rtsp_cache.observed_max_sessions ③ 기본 3.
//   capabilities.encoder_instances 같은 ONVIF 값은 세션 수가 아니라 쓰지 않는다.
// - 이중 녹화를 켜는 저장(또는 켜진 채 쓰는 세션을 늘리거나 관리자 한도를 바꾸는 저장)은
//   평상시 사용(녹화 주 1 + 이중 녹화 1, 라이브 단계 0) + 전이 예비 1 ≤ max_sessions 가 아니면 409 session_budget.
//   서브 녹화(recording.secondary_stream)는 아직 dto 에 없어 세지 않는다.
#include <optional>

#include "nvrcore/dto.h"

namespace nvr::server::ingest {

inline constexpr int kDefaultMaxSessions = 3;
inline constexpr int kTransitionReserve = 1;  // 재배치 겹침(make-before-break) 몫

int effectiveMaxSessions(const nvr::dto::Camera& cam);

struct SessionBudgetExceeded {
  int max_sessions = 0;
  int needed = 0;  // 저장하려는 설정의 평상시 사용 + 전이 예비
};

// before 는 저장 전 카메라, after 는 저장하려는 카메라(한도 · 녹화 설정 모두 after 기준으로 잰다). 넘으면 그 값.
std::optional<SessionBudgetExceeded> checkSessionBudget(const nvr::dto::Camera& before, const nvr::dto::Camera& after);

}  // namespace nvr::server::ingest
