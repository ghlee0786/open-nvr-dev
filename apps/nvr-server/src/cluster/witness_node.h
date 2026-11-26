#pragma once
// cluster.role = witness 인 nvr-server(PRD R7.1): 카메라 · 녹화 · 사용자 데이터 없이 증인 라우트만 연다.
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

#include "api/api_server.h"
#include "cluster/witness_service.h"

namespace nvr::server::cluster {

// peer_api(노드 간 리스너 — mTLS, members 의 노드 인증서만)에 WitnessService 와 상태 조회(GET /api/v1/system/health)를
// 붙여 bind:port(peer_port)로 열고 stop 이 설 때까지 돈다. 증인은 노드 간 포트 하나만 연다(R21.5 — REST 7443 · Media 없음).
// 열지 못하면 1, 정상 종료면 0. print_routes 가 있으면 라우트를 등록한 뒤 그것만 부르고 열지 않고 0(--print-routes).
int runWitness(api::ApiServer& peer_api, WitnessConfig cfg, const std::string& bind, uint16_t port,
               const std::atomic<bool>& stop, const std::function<void(const api::ApiServer&)>& print_routes = {});

}  // namespace nvr::server::cluster
