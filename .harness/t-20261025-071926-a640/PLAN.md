# PLAN — c14 재시도: S8 카메라 검색(Discovery) · S9 기능 조사 · 채널 선택

## 목표
Discovery.dc.html · Probe.dc.html · 설계 문서 S8 · S9 대로 camera.add 의도 · Ctrl+Shift+D 가 여는 마법사(objectName S8 → S9)와
설정 페이지 discovery(addSettingsPage). 검색(자동 · IP 범위 · 직접 입력) → 결과 표 → 공통 계정 → 기능 조사(단계 · 프로파일 · 코덱 · 기능)
→ 채널(녹화 · 라이브 프로파일) 선택 → 등록 → settings.open {page:"region_group"}. 서버에 없는 것은 서버 준비 중.

앞선 시도(t-20261025-055454-f8c6, 커밋 37ae937)는 혼자서는 검사를 통과했지만 통합 브랜치에 합친 뒤 3건이 실패해 되돌려졌다(dd268ec).
이번 작업은 그 결과물을 되살리고 실패를 확인한 뒤, E2E 에서 새로 찾은 버그를 고쳤다. 화면 설계 · 서버 계약 · 코드 위치 설명은
앞선 PLAN(`git show 37ae937:.harness/t-20261025-055454-f8c6/PLAN.md`)에 있고, 결정 1~8 은 이 폴더의 DECISIONS.md 에 옮겨 두었다.

## 코드 위치
- `apps/nvr-client/src/screens/discovery/` — discovery_logic(순수 함수) · discovery_wizard(위젯) · install(설정 페이지 · 의도 · 동작)
- `apps/nvr-client/tests/screens_discovery/` — discovery_logic_test(9) · discovery_wizard_test(8 + 설치 1)
- `apps/nvr-client/e2e/scenarios/s8-discovery.json` · `s9-probe.json`

## 진행
- [x] 37ae937 의 파일 9개를 `git show` 로 되살림
- [x] 전체 검사로 실패 재현 시도 → 재현 안 됨(788/788 두 번). 부하 아래 반복 시험도 통과(DECISIONS 9)
- [x] E2E 다시 실행 → S8 비교 이미지에서 버그 발견: 등록된 더미 카메라 10대의 비고가 모두 "등록됨 · Warehouse Door"
  - 원인: 서버 검색이 camera_id 를 IP 만 보고 붙임(모두 127.0.0.1). `markRegistered` 가 서버 값을 목록과 다시 맞춰 보게 고침 + 시험 `ServerCameraIdRecheckedByHostPort`(DECISIONS 10)
- [x] E2E 다시 → 줄마다 제 이름(Server Room · HQ Lobby …)
- [x] 고친 뒤 전체 검사(아래)

## 검증(이 세션)
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` (되살린 직후) → exit 0, `100% tests passed, 0 tests failed out of 788`
- `ctest --test-dir build/check -C Release -LE perf` 다시 → 788/788
- 부하(PowerShell 작업 8개로 CPU 부하) 아래 `nvr_client_screens_discovery_test --gtest_repeat=30` → 모두 통과, `nvr_client_app_test --gtest_repeat=10` → 모두 통과
- E2E: `cmake --preset e2e` · `cmake --build --preset e2e`(NVR_DEPS=D:\workspace_cpp\nvr-deps),
  `scripts/e2e.ps1 -NoBuild -Scenario "apps/nvr-client/e2e/scenarios/s[89]-*.json" -ApiPort 27680 -MediaPort 27681 -DriverPort 27690`
  → s8-discovery 28/28 · s9-probe 36/36 (고치기 전 · 뒤 모두)
- 고친 뒤 `nvr_client_screens_discovery_test` → 18/18
- 고친 뒤 전체 검사 → (결과는 아래 '최종')

## 비교 이미지(직접 열어 봄): data/e2e/compare/s8-discovery-S8.png · s9-probe-S9.png
- S8: 이번 PC 에서는 서버 자동 검색이 더미 카메라 10대를 모두 찾았고 모두 등록됨(신규 0)이라 '등록됨 숨기기' 를 끈 화면에 10줄이 보인다. 캔버스는 신규 · 경고가 섞인 9줄.
  왼쪽에 설정 목록이 함께 보임(결정 1), 상태 미리보기 칩 없음(캔버스 전용), 검색 위치는 '서버' 하나로 꺼짐(서버 준비 중), Basic 허용은 꺼진 체크, 제조사 · MAC 은 검색 응답에 없어 '—'.
- S9: 실서버 조사 값(10단계 ✓, Profile_main · sub · third, 자동 녹화/라이브, 기능 요약, 원본 JSON). 단계 칸 아래 ms 없음(서버가 주지 않음),
  프로파일 고르기가 라디오 대신 체크 칸, 3단계는 서버 준비 중, 더미 카메라는 권고가 없어 '권고 없음', 인증 실패 띠는 실패가 없어 숨김.

## 남은 일
- 서버 필요(DECISIONS 3 · 5 · 6 · 10): NIC 목록 · Basic 허용 필드 · 3단계 프로파일 필드 · 인코더/NTP 적용 · 조사 진행 · 잠김 응답 · video source 별 프로파일 · 범위 검색 · 검색 camera_id 의 포트 비교.
- tests/app 의 하위 메뉴 수 단언이 풀리면 "카메라" 메뉴에 camera.add(DECISIONS 2).
- 마법사 3 · 4 · 5단계(지역 · 그룹 · 녹화 설정 · 완료)는 region_group 등 다른 카드.

## 최종
- 고친 뒤 `scripts/check.ps1` → exit 0, `100% tests passed, 0 tests failed out of 789`(새 시험 1건 포함).
