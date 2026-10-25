# PLAN — t-20261025-171557-d6e1 · 계약 5: 서버 카메라 검색 대상 설정(유니캐스트 targets · 멀티캐스트 끄기)

factory f-20261025-152126-deaa 의 카드 c07. 다른 카드(포트 슬롯 등)는 다른 작업자가 병렬로 한다 — 이 카드 범위만.

## 목표
- 설정 `onvif.discovery.multicast`(bool, 기본 true) · `onvif.discovery.targets`(`"IPv4[:포트]"` 배열)를 읽는다. 형식 오류 · 설치판에서 쓰면 `std::runtime_error`.
- `discover(timeout_ms, DiscoveryOptions)` 가 멀티캐스트 여부 · 유니캐스트 대상으로 같은 Probe 2회 · 같은 수집(addDiscovered · 상한 R23).
- OnvifManager(server.cpp)가 설정을 넘긴다. 설정이 없으면 지금 동작과 같다.
- PRD R5.1 · 계약 10 에 키를 더한다. 개발 판 설정(apps/nvr-server/config/nvr-server.dev.json)은 바꾸지 않는다.
- 시험: 가짜 장치 두 개 · targets 하나 → 그 하나만, multicast=false 면 그룹에 보내지 않음, 설정 파싱 · 설치판 거부.
- 완료: `scripts/check.ps1` 종료 코드 0.

## 진행
- [x] `apps/nvr-server/src/onvif/discovery.{h,cpp}`: `DiscoveryOptions{multicast, targets}` · `parseDiscoveryOptions(json onvif, const nvr::Edition&)` · `discover(timeout_ms, opts)`(보낼 곳 목록 = 그룹(multicast 일 때) + targets, 각 곳에 Probe 2종을 1초 간격 2회). 내부 `parseTarget` 이 `IPv4[:포트]` 검사(포트 생략 3702, 1..65535).
- [x] `apps/nvr-server/src/app/config.{h,cpp}`: `Config::discovery` · `loadConfig` 가 `parseDiscoveryOptions(j["onvif"], Edition::current())`.
- [x] `apps/nvr-server/src/onvif/onvif_manager.{h,cpp}`: 생성자 세 번째 인자 `DiscoveryOptions discovery = {}`(기존 호출 · 시험은 그대로), `discover()` 가 넘긴다.
- [x] `apps/nvr-server/src/app/server.cpp`: `OnvifManager onvif(*db, &secrets, cfg.discovery)`.
- [x] PRD: R5.1 끝에 문장, 계약 10 설정 예에 `"onvif":{"discovery":{…}}` 와 거부 규칙 한 줄.
- [x] 시험 `apps/nvr-server/tests/onvif/discovery_targets_test.cpp`(새 파일, glob 으로 nvrsrv_onvif_test 에 들어감) · `tests/onvif/CMakeLists.txt` 에 `app/config.cpp` SOURCES · `nvrsrv_record` DEPS.
- [x] check.ps1 종료 코드 0 확인(아래 검증 칸).

## 시험 목록(OnvifDiscoveryTargets.*)
- DefaultIsMulticastOnly — 설정 없음/빈 객체/다른 키 → multicast=true · targets 빔(설치판도 키가 없으면 받음)
- ParsesMulticastAndTargets — 값 읽기
- MalformedValuesAreRejected — 13가지 형식 오류
- InstalledEditionRejectsDiscoverySection — `Edition(EditionKind::Installed)` 로 거부
- LoadConfigReadsDiscovery — 임시 설정 파일 → `loadConfig` → `Config::discovery`(설치판 빌드면 거부를 단언)
- UnicastTargetOnlyWithoutMulticast — allocatePort 로 고른 UDP 포트의 가짜 장치 a · b, targets=[a] · multicast=false → 결과는 a 하나(실제 LAN 카메라가 섞이지 않음), a 는 Probe 4개(Types 2 × 2회, MessageID 2종), b 는 0개. targets=[a,b] → 둘 다.
- MulticastFalseSendsNothingToGroup — 239.255.255.250:3702 에 가입한 수신기. multicast=true 로 그룹 루프백이 되는지 먼저 확인(안 되면 SKIP), 그다음 multicast=false 로 보낸 MessageID 가 그룹에 보이지 않음.

## 결정
DECISIONS.md 참고(파싱 위치 · targets 형식 · 설치판 거부 범위 · 멀티캐스트 부재 시험 방법 · config.cpp 를 시험에 묶기).

## 새로 온 사람을 위한 위치
- 검색: `apps/nvr-server/src/onvif/discovery.cpp` (`discover`), REST `POST /api/v1/discovery/scan` → `OnvifManager::discover`(onvif_manager.cpp).
- 설정: `apps/nvr-server/src/app/config.cpp` `loadConfig`. 판: `libs/nvrcore/include/nvrcore/edition.h`.
- 계약 §2 의 sim_discovery=15(슬롯 오프셋)는 sim · 스크립트 카드 몫 — 이 카드는 서버가 그 주소를 targets 로 받을 수 있게만 한다.

## 검증
1. `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1`(1회째) → EXIT=1. 원인 두 가지:
   - 새 시험의 `#include "test_support.h"` → 이 폴더 관례인 `"support/test_support.h"` 로 고침.
   - `apps/nvr-client/nvrcli.vcxproj` 에서 MSVC 내부 컴파일러 오류(C1001, xstring) — 이 카드가 건드리지 않은 클라이언트 쪽이고 처음부터 빌드하는 부하 중의 일시 오류였다. 2회째에는 나지 않았다.
2. `cmake --build build/check --config Release --target nvrsrv_onvif_test nvr-server` → 성공.
   `build/check/bin/Release/nvrsrv_onvif_test.exe --gtest_filter=OnvifDiscovery*` → 16건 통과(OnvifDiscoveryTargets 7 · OnvifDiscovery 9). `MulticastFalseSendsNothingToGroup` 은 SKIP 이 아니라 OK(이 PC 는 그룹 루프백 수신이 되어 실제로 단언했다).
   `--gtest_filter=OnvifDiscoveryTargets* --gtest_repeat=3` → 3회 모두 7건 통과.
3. `scripts/check.ps1`(2회째) → `100% tests passed, 0 tests failed out of 985`, EXIT=0.

## 남은 일
- 없음. 계약 §2 의 sim_discovery(오프셋 15)로 시뮬레이터 주소를 targets 에 넣는 것은 스크립트 · sim 카드가 설정 파일을 만들 때 한다(이 카드 범위 밖).
- 개발 판 설정(nvr-server.dev.json)은 바꾸지 않았다(목표: 바꾸지 않거나 주석으로만).
