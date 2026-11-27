#pragma once
// PTZ 제어 REST(PRD R12.2 `/cameras/{id}/ptz` · R15 「PTZ 제한 · 기록」 · S22 P2).
// GET  — {camera_id, supported, presets:[{token, name}](허용 프리셋만), limits(ptz_limits), controller{user, priority}|null, locked}
// POST {action: move{pan, tilt} | zoom{zoom} | stop | home | preset{preset}} — 속도는 −1~1(ONVIF 일반 속도 공간).
// 카메라 PTZ 권한(비트 8)이 있어야 한다. 제어 세션은 카메라마다 한 사람이고 마지막 조작 뒤 session_us 가 지나면 놓는다.
// 우선순위는 그 카메라에 PTZ 를 준 프로파일의 ptz_priority 최댓값(R8.3). 더 높으면 곧바로 가져가고, 같거나 낮으면
// 409 conflict{controller}(카메라에 보내지 않음).
// ptz_limits: 허용 프리셋 밖은 403 forbidden{reason:"preset_not_allowed"}. 범위를 제한했는데 아직 카메라에 내려보내지 못하므로
// (S22 P3 전) 이동 · 줌은 403 forbidden{reason:"move_not_allowed"} — 프리셋 · 멈춤만 한다. 홈은 home_preset 이 있으면 그
// 프리셋(GotoPreset), 없으면 범위 · 프리셋을 좁힌 카메라에서 403 home_not_allowed, 제한이 없을 때만 GotoHomePosition.
// 거부는 감사 ptz.limit_violation.
// 감사: ptz.session(시작 ok · 끝 ok{reason: preempted · timeout — 만료는 다음 조작 때 남긴다} · 다른 사람이 쥐고 있어 거절
// denied) · ptz.preset(프리셋 이동). 조작 잠금 세션은 ApiServer 가 423.
#include <cstdint>
#include <functional>
#include <memory>

#include "api/api_server.h"
#include "auth/permissions.h"
#include "onvif/onvif_manager.h"

namespace nvr::server::onvif {

struct PtzOptions {
  std::function<int64_t()> now_us;  // 비면 nvr::nowUs
  int64_t session_us = 30'000'000;   // 제어 세션 — 마지막 조작 뒤 30초(S22 결정 ①)
};

// 홈 복귀(S22 P3a · R15): 마지막 조작 뒤 ptz_limits.home_return_s(0 = 안 함)가 지난 카메라를 조작마다 한 번 홈으로 보낸다 —
// home_preset 이 있으면 GotoPreset, 없으면 제한 없는 카메라만 GotoHomePosition(범위 · 프리셋을 좁힌 카메라는 보내지 않음).
// 감사 ptz.preset{home_return:true}(시스템). 서버는 1초마다 부른다.
class PtzControl {
 public:
  virtual ~PtzControl() = default;
  virtual void returnHome() = 0;
};

std::shared_ptr<PtzControl> registerPtzRoutes(api::ApiServer& api, OnvifManager& mgr, auth::PermissionEvaluator& perms,
                                              PtzOptions opts = {});

}  // namespace nvr::server::onvif
