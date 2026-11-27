#pragma once
// PTZ 제어 REST(PRD R12.2 `/cameras/{id}/ptz` · R15 「PTZ 제한 · 기록」 · S22 P2).
// GET  — {camera_id, supported, presets:[{token, name}](허용 프리셋만), limits(ptz_limits), controller{user, priority}|null, locked}
// POST {action: move{pan, tilt} | zoom{zoom} | stop | home | preset{preset}} — 속도는 −1~1(ONVIF 일반 속도 공간).
// 카메라 PTZ 권한(비트 8)이 있어야 한다. 제어 세션은 카메라마다 한 사람이고 마지막 조작 뒤 session_us 가 지나면 놓는다.
// 프로파일 ptz_priority 가 더 높으면 곧바로 가져가고, 같거나 낮으면 409 conflict{controller}(카메라에 보내지 않음).
// ptz_limits: 허용 프리셋 밖은 403 forbidden{reason:"preset_not_allowed"}. 범위를 제한했는데 아직 카메라에 내려보내지 못하므로
// (S22 P3 전) 이동 · 줌은 403 forbidden{reason:"move_not_allowed"} — 프리셋 · 홈 · 멈춤만 한다. 두 거부는 감사 ptz.limit_violation.
// 감사: ptz.session(제어 시작 ok · 다른 사람이 쥐고 있어 거절 denied) · ptz.preset(프리셋 이동). 조작 잠금 세션은 ApiServer 가 423.
#include <cstdint>
#include <functional>

#include "api/api_server.h"
#include "auth/permissions.h"
#include "onvif/onvif_manager.h"

namespace nvr::server::onvif {

struct PtzOptions {
  std::function<int64_t()> now_us;  // 비면 nvr::nowUs
  int64_t session_us = 30'000'000;   // 제어 세션 — 마지막 조작 뒤 30초(S22 결정 ①)
};

void registerPtzRoutes(api::ApiServer& api, OnvifManager& mgr, auth::PermissionEvaluator& perms, PtzOptions opts = {});

}  // namespace nvr::server::onvif
