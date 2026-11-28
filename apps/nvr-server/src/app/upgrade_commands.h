#pragma once
// 설치판이 부르는 업그레이드 명령(PRD R22.12 업그레이드 1 · 5, R22.6). 결과는 out 에 JSON 한 개, 종료 코드 0 진행 · 1 멈춤.
#include <cstdint>
#include <ostream>
#include <string>

#include "app/config.h"

namespace nvr::server::app {

// --migrate: <data>/nvr.db 를 이 판의 스키마로 이전한다(서비스를 멈춘 뒤 — 설치판 5단계). {from, to, applied}.
// nvr.db 가 없으면 1(no_database), 실행 파일이 아는 것보다 새 스키마면 손대지 않고 1(newer_schema — 낮은 판으로 덮어 깔기),
// 이전이 실패하면 1(failed — 마이그레이션은 하나씩 되돌린다).
int runMigrateCommand(const Config& cfg, std::ostream& out);

// --upgrade-precheck 판정 재료
struct PrecheckFacts {
  std::string cluster_role;  // member · witness · archive
  bool clustered = false;    // peers 나 witness 가 있다(아니면 단일 구성)
  std::string last_state;    // 도는 노드가 남긴 마지막 상태(nvr.db 로컬 값 cluster.last_state 의 state, 없으면 "")
  int64_t db_schema = 0;     // nvr.db 에 적용된 가장 큰 마이그레이션 번호(0 = 새 설치)
  int64_t binary_schema = 0; // 새 실행 파일이 아는 가장 큰 번호
  std::string db_version;     // 도는 노드가 시작할 때 남긴 제품 판(로컬 값 product.version, 없으면 "")
  std::string binary_version; // 새 실행 파일의 제품 판
};
struct PrecheckResult {
  bool ok = false;
  std::string reason;   // ok 면 "" 또는 state_unknown(경고) · 멈추면 active_node · newer_schema · version_gap
  std::string message;  // 설치판이 보이는 글
};
// 단일 구성 · 증인 · 이중화 Standby 는 진행, 이중화 Active 는 멈춤(먼저 S14 수동 전환 — 롤링 R22.6), 새 판보다 새 스키마는 멈춤.
// 이중화 member 인데 상태 기록이 없으면(기록을 남기기 전 판) 경고와 함께 진행한다. 제품 판은 바로 앞 판(N-1, major.minor —
// 같은 major 의 minor +1 까지, 또는 다음 major 의 x.0)에서만 올린다(R22.6) — 판 기록이 없으면 보지 않는다.
PrecheckResult upgradePrecheck(const PrecheckFacts& f);

// --upgrade-precheck: 도는 옛 서버의 nvr.db 를 읽기 전용으로 열어(이전 · 시드 · 만들기 없음) 판정한다. 출력 {ok, reason, message,
// facts}. nvr.db 가 없으면(새 설치) 진행.
int runUpgradePrecheckCommand(const Config& cfg, std::ostream& out);

// 이 실행 파일의 제품 판(X.Y.Z) — 서버가 시작할 때 로컬 값 product.version 으로 남긴다
std::string binaryProductVersion();
inline constexpr char kProductVersionKey[] = "product.version";

}  // namespace nvr::server::app
