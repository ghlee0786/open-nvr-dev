#pragma once
// nvr-server cluster force-active --reason "…"(PRD R7.2 이중 장애 비상 수단): 로컬 콘솔의 OS 관리자만 하고(integrity::checkLocalAdmin),
// 요청에 명령을 친 OS 사용자를 실어 그것을 적용하는 서버가 감사 cluster.force_active 에 남기게 한다. 거부는 여기서 감사에 남긴다.
#include <string>

#include "app/config.h"

namespace nvr::server::app {

// nvr::log::init 이 끝난 뒤 부른다(kc_init 은 거부를 감사할 때만 스스로 부른다 — 성공 경로는 KEK 가 필요 없다).
// 성공 0 · 거부 또는 실패 1 · 사유 없음 2.
int runForceActiveCommand(const Config& cfg, const std::string& reason);

}  // namespace nvr::server::app
