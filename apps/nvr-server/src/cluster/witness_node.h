#pragma once
// cluster.role = witness 인 nvr-server(PRD R7.1): 카메라 · 녹화 · 사용자 데이터 없이 증인 라우트만 연다.
#include <atomic>
#include <cstdint>
#include <string>

#include "api/api_server.h"
#include "cluster/witness_service.h"

namespace nvr::server::cluster {

// api 에 WitnessService 와 상태 조회(GET /api/v1/system/health — 노드 비밀이 있어야 200, 없으면 401)를 붙여 bind:port
// 로 열고 stop 이 설 때까지 돈다. 열지 못하면 1, 정상 종료면 0.
int runWitness(api::ApiServer& api, WitnessConfig cfg, const std::string& bind, uint16_t port,
               const std::atomic<bool>& stop);

}  // namespace nvr::server::cluster
