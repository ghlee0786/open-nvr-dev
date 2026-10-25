# c1 — 공용 부품 K1–K11 대조 · E2E 잠금 · 포트

factory f-20261025-212453-57f8 의 카드 c1. 다른 카드(화면별)가 동시에 돈다 — 공용 부품의 공개 API 는 더하기만 한다.

## 목표
1. scripts/e2e.ps1: 배타 잠금(%LOCALAPPDATA%\nvr-dev\e2e.lock, -LockTimeoutSec, finally 해제) + scripts/e2e/ports.ps1 의 Get-FreePort.
   자가 시험 scripts/e2e/lock-selftest.ps1. e2e-compare.ps1 -State 로 캔버스 '상태 보기' 고르기(dc-render.js).
2. 디자인 시스템(docs/designs/2026-10-24-nvr-디자인-시스템.md) 토큰 · 글자 · 간격 · 버튼 · 배지 · 아이콘 · 포커스 링 · K1–K11 과
   src/ui · ui/kit · gridview · timeline 대조 → 다른 곳 고침. 새 이름은 docs/designs/fidelity/README.md '화면 카드가 쓸 이름'.
3. 헤디드 S1 스모크 → e2e-compare -Board AppBar / Tile / Help / Tokens → docs/designs/fidelity/common.md(대조표 · 전후 이미지).
4. docs/designs/fidelity/README.md 에 문서 양식.
시험: tests/ui · kit · gridview · timeline 에 토큰 값 · 버튼 종류 · 배지 기호+글자 · 포커스 링 · 타일 상태 표시. check.ps1 종료 코드 0.

## 진행
- [x] e2e-compare.ps1: 실행마다 다른 임시 HTML · 브라우저 프로필(병렬 실행 충돌 — 같은 프로필 폴더면 Chrome 이 실패했다),
      -State 를 '상태 보기 이름/별칭' 또는 JSON 으로, DOM 을 먼저 받아 런타임 오류를 종료 코드 1 로.
- [x] dc-render.js: DC_VIEW(상태 보기 이름 · 별칭 loading/empty/error/denied/switching/savefail) → 보드의 {label,pick} 목록에서 골라 pick()
- [x] scripts/e2e/ports.ps1(Get-FreePort -Exclude) · lock.ps1(Enter-E2ELock/Exit-E2ELock) · lock-selftest.ps1 — 자가 시험 통과
- [x] e2e.ps1: 잠금(빌드 뒤 · 서버 띄우기 전부터 끝까지) · 포트는 잠금 뒤 고름 · 생성기 자동(VS 2026 만 있는 PC 에서 프리셋의 VS 2022 덮어쓰기)
- [ ] 아이콘 추가(x · warning · info · lock-simple · caret-down · check-circle-fill · bookmark-simple-fill) — 복사함, 시험 남음
- [ ] metrics.h · theme QSS · kit buttons · help_button · app_bar · main_window(상태 표시줄) · tile_widget · timeline 대조 수정
- [ ] 시험 추가 · check.ps1
- [ ] 헤디드 S1 스모크 전/후 · 비교 이미지 · common.md · README.md

## 발견
- 프리셋 e2e 는 생성기를 "Visual Studio 17 2022" 로 적어 두어 VS 2026 만 있는 이 PC 에서 구성이 실패했다(MSB8020 v143).
  e2e.ps1 이 check.ps1 과 같은 규칙으로 생성기를 골라 `--preset e2e -G <생성기>` 로 덮어쓴다(캐시 생성기가 다르면 --fresh).
- 기준 check(수정 전, e2e 빌드와 동시에)는 ctest 의 gtest 목록 수집(nvrcore_test.exe, 5초 제한)이 시간 초과로 실패했다(EXIT=8).
  빌드가 겹친 부하 탓으로 보인다 — 한가할 때 다시 돌려 확인한다.
- 기존 시험(tests/ui/shell_test.cpp)이 AppBar 의 scopeThisPc · scopeServer · themeToggle · mainMenuButton · paletteButton ·
  ws_diagnostics 와 HelpButton 의 helpMore([자세히] 접기)를 쓴다 — 시험을 고치지 않으므로 이 객체들은 남긴다.
- tests/gridview 가 타일 배지 글(I-ONLY · MAIN 은 상단 배지) · 가운데 글("끊김 · network · 3회차 · 5초 후 재시도")을 고정한다.

## 검증 기록
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e/lock-selftest.ps1` → 모두 통과(기다림 3353 ms · 한도 2초 실패 · 예외/강제 종료 해제 · 빈 포트)
- e2e-compare 4개 보드 + Main -State switching 동시 실행 → 모두 생성, 없는 상태 이름 → 종료 코드 1 + "있는 것: …"

## 남은 일
위 체크 안 된 항목.
