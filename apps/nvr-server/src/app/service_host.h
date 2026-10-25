#pragma once
// 서비스 호스트(PRD R22.1 · 작업 목록 O12): 서비스 등록 · 해제 명령과 서버 수명 훅.
// - 등록(--install-service): 가상 서비스 계정 · 지연 자동 시작 · 복구 옵션 · 폴더 ACL · 고정 이름 방화벽 규칙.
// - 수명 훅: 시동 때 실행 계정 확인(LocalSystem 거부) · 와치독 · 정상 종료 표지(다음 시동의 비정상 종료 감사).
// "무엇을 만들지" 는 아래 plan* 순수 함수가 정하고, OS 에 거는 일은 플랫폼 부분(service_host_win.cpp ·
// service_host_linux.cpp)이 한다 — 시험은 계획만 보고 실제 서비스 · 방화벽을 바꾸지 않는다.
#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "api/route_context.h"
#include "app/config.h"
#include "app/host_probe.h"
#include "nvrcore/edition.h"

namespace nvr::server::app {

// verb 는 "--install-service" 또는 "--uninstall-service", args 는 그 뒤의 인자. 종료 코드를 돌려준다.
// --install-service 의 인자: [--client-cidrs <a,b,…>](REST · Media 를 받을 클라이언트 · 관리 단말 대역 — 주지 않으면
// 로컬 서브넷) · [--no-firewall](방화벽 규칙을 만들지 않는다 — 설치 마법사의 Firewall=0).
// 실패하면 0 이 아닌 값이고, 항목별 결과를 표준 출력(성공) · 표준 오류(실패 사유)에 한 줄씩 쓴다.
int runServiceCommand(const Config& cfg, const std::string& verb, const std::vector<std::string>& args);
// runServer 맨 앞에서 부른다. 0 이면 계속하고, 아니면 그 값을 종료 코드로 돌려준다.
int servicePreflight(const Config& cfg);
// 모든 서비스를 조립하고 라우트를 등록한 뒤 부른다.
void serviceStarted(api::RouteContext& ctx);
// runServer 의 대기 루프가 매 반복마다 부른다.
void serviceTick();
// 정상 종료를 시작할 때 부른다.
void serviceStopping();

// ---- 시험 · 자가 진단이 함께 쓰는 부분 ----

// 실행 계정 확인 — LocalSystem 이면 로그 server.localsystem_refused 를 남기고 1.
int servicePreflight(const Config& cfg, IHostProbe& probe);

// 가상 서비스 계정 이름 "NT SERVICE\<serviceName>".
std::string serviceAccountName(const Edition& ed);

// 방화벽 규칙 이름 — 판마다 고정이다(설치 · 해제 · 자가 진단이 같은 이름을 본다). 차례: REST · Media · 노드 간.
std::vector<std::string> expectedFirewallRuleNames(const Edition& ed);

// 방화벽 규칙 계획. 7443 · 7081(설정의 api_port · media_port)은 client_cidrs(비면 "LocalSubnet"), 7444(peer_port)는
// 이중화 구성(피어 또는 증인이 있음)일 때만 그 주소의 IP 로 만든다. IP 가 아닌 피어 · 증인 주소는 errors 에 둔다.
struct FirewallPlan {
  std::vector<FirewallRule> rules;
  std::vector<std::string> errors;
};
FirewallPlan planFirewallRules(const Config& cfg, const Edition& ed, const std::vector<std::string>& client_cidrs,
                               const std::filesystem::path& program);

// 폴더 ACL 계획(R22.1 표). 모두 상속을 끊는다. 부모 → 자식 차례(자식의 보호 ACL 이 부모 전파에 덮이지 않게).
struct FolderAclPlan {
  std::filesystem::path dir;
  std::string owner;  // 비면 바꾸지 않는다
  std::vector<AclEntry> entries;
};
std::vector<FolderAclPlan> planFolderAcls(const Config& cfg, const Edition& ed, const std::filesystem::path& program_dir);

// 정상 종료 표지 파일 <data>/<이것>. serviceStarted 가 만들고 serviceStopping 이 지운다.
inline constexpr const char* kRunMarkerFile = "server.running";

// 와치독 상한. 주 루프는 200 ms 마다 돌지만 역할 전환 · 저장 정리 한 번이 길어질 수 있어 넉넉히 둔다.
// 시험은 setWatchdogForTest 로 줄이고 종료 대신 콜백을 받는다(빈 함수면 기본 — 로그를 남기고 덤프 없이 종료).
inline constexpr std::chrono::seconds kWatchdogLimit{120};
void setWatchdogForTest(std::chrono::milliseconds limit, std::function<void()> on_stall);

// ---- 플랫폼 부분(service_host_win.cpp · service_host_linux.cpp) ----
namespace service_platform {
int install(const Config& cfg, const std::vector<std::string>& args);
int uninstall(const Config& cfg);
// 서비스 관리자에 붙는다(서비스로 시작된 프로세스만 — 콘솔 실행이면 아무것도 하지 않는다).
void attach(const Edition& ed);
void reportRunning();
void reportStopping();
// 덤프 없이 곧바로 끝낸다(서비스 관리자가 실패로 보고 복구 옵션대로 재시작한다).
[[noreturn]] void exitWithoutDump(int code);
}  // namespace service_platform

}  // namespace nvr::server::app
