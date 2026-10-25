#pragma once
// 카메라 세션 예산의 설정 검사(PRD R20.2 · R12.2): 이중 녹화 · 서브 녹화를 켜는 저장은
// 평상시 사용(라이브 단계 0) + 전이 예비 1 ≤ max_sessions 여야 한다. 넘으면 PUT /cameras/{id}/recording 이 409 session_budget.
#include "nvrcore/dto.h"

namespace nvr::server::ingest {

struct BudgetCheck {
  bool ok = true;
  int max_sessions = 0;  // live::effectiveMaxSessions(cam)
  int needed = 0;        // 저장하려는 설정이 쓰는 세션 수(전이 예비 포함)
};

// cam 은 저장 전 카메라(지금 녹화 설정 · 한도), next 는 저장하려는 녹화 설정.
// peer_sessions 는 다른 노드가 이 카메라에 연 세션 수(하트비트 camera_sessions, 단일 구성이면 0).
BudgetCheck checkSessionBudget(const nvr::dto::Camera& cam, const nvr::dto::RecordingSettings& next, int peer_sessions);

}  // namespace nvr::server::ingest
