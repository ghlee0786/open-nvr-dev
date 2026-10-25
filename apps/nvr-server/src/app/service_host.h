#pragma once
// 서비스 호스트(PRD R22.1 · 작업 목록 O12): 서비스 등록 · 해제 명령과 서버 수명 훅. 지금은 자리만 있다 — 본문은 O12 카드가
// 채운다(플랫폼 부분은 service_host_win.cpp · service_host_linux.cpp).
#include <string>
#include <vector>

#include "api/route_context.h"
#include "app/config.h"

namespace nvr::server::app {

// verb 는 "--install-service" 또는 "--uninstall-service", args 는 그 뒤의 인자. 종료 코드를 돌려준다.
int runServiceCommand(const Config& cfg, const std::string& verb, const std::vector<std::string>& args);
// runServer 맨 앞에서 부른다. 0 이면 계속하고, 아니면 그 값을 종료 코드로 돌려준다.
int servicePreflight(const Config& cfg);
// 모든 서비스를 조립하고 라우트를 등록한 뒤 부른다.
void serviceStarted(api::RouteContext& ctx);
// runServer 의 대기 루프가 매 반복마다 부른다.
void serviceTick();
// 정상 종료를 시작할 때 부른다.
void serviceStopping();

}  // namespace nvr::server::app
