#pragma once
// 자가 진단(PRD R22.2 · 작업 목록 O13): nvr-server --doctor · GET /api/v1/system/doctor · 시동 진단. 지금은 자리만 있다 —
// 점검 논리는 doctor_checks.h/.cpp(R22.2 표 첫 묶음 8개)와 아래 원격 데스크톱(D5). 라우트 · 시동 진단은 다음 묶음.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "api/api_server.h"
#include "api/route_context.h"
#include "app/config.h"

namespace nvr::server::app {

// 자가 진단 항목 하나(R22.2 표의 행).
struct DoctorItem {
  std::string key;
  std::string result;  // "ok" · "warn" · "fail"
  std::string reason;  // 사람이 읽는 사유(ok 도 무엇을 봤는지 적는다)
};

// 원격 제어 상태(D5 — 34장 1절 가정 "제품은 RDP 등 원격제어 연결이 불가능해야 한다").
struct RemoteDesktopState {
  bool applicable = false;      // 이 플랫폼에서 볼 대상이 있는가
  std::optional<bool> enabled;  // 켜져 있는가. 읽지 못했으면 nullopt
  std::string evidence;         // 판정 근거("fDenyTSConnections=0" · "tcp 3389 수신 대기" …)
};

// Windows 레지스트리 값 → 상태. policy 는 그룹 정책(HKLM\SOFTWARE\Policies\Microsoft\Windows NT\Terminal Services),
// control 은 HKLM\SYSTEM\CurrentControlSet\Control\Terminal Server 의 fDenyTSConnections(없으면 nullopt). 정책 값이
// 있으면 그것이 이긴다. 값 0 = 원격 데스크톱 켜짐.
RemoteDesktopState remoteDesktopFromRegistry(std::optional<uint32_t> policy, std::optional<uint32_t> control);
// Linux /proc/net/tcp · tcp6 본문 → 상태. RDP(xrdp 3389) · VNC(5900~5909) 포트를 수신 대기(LISTEN)하면 켜짐.
RemoteDesktopState remoteDesktopFromProcNetTcp(const std::string& tcp, const std::string& tcp6);
// 이 플랫폼의 실제 조회(doctor_win.cpp · doctor_linux.cpp).
RemoteDesktopState probeRemoteDesktop();
// 상태 → 항목. 켜짐은 인증 구성(product.profile=certified)이면 fail, 일반 구성이면 warn. 확인하지 못하면 warn.
DoctorItem judgeRemoteDesktop(const RemoteDesktopState& s, bool certified);

// nvr-server --doctor [--json]. 종료 코드: 0 fail 항목 없음 · 1 fail 항목 있음 · 2 인자 오류.
int runDoctorCommand(const Config& cfg, const std::vector<std::string>& args);
// registerCoreRoutes 바로 뒤에 부른다.
void registerDoctorRoutes(api::ApiServer& api, api::RouteContext& ctx);
// 서비스 시동 때 진단 — 조립을 마친 뒤 부른다.
void doctorStartup(api::RouteContext& ctx);
// 진단 결과 JSON(아직 없으면 null).
nlohmann::json doctorSnapshot(api::RouteContext& ctx);

}  // namespace nvr::server::app
