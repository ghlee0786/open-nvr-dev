# PLAN — t-20261026-013447-ccc8

## 목표
factory f-20261025-175150-8545 의 통합 브랜치(카드 c2 — H1-b 임대 · 자기 펜싱 · 시작은 Standby · force-active)를 main 에 합치기 위한 운반 작업.
목표 문구대로 코드는 고치지 않고 바로 끝낸다. 합치기 · 충돌 해결 · 검사(`scripts/check.ps1`)는 accept 단계가 맡는다.

## 진행
- [x] 작업 트리 상태 확인: 브랜치 `harness/t-20261026-013447-ccc8`, 시작 시 clean, 최신 커밋 `936f501`(factory c2 다시 적용)
- [x] 코드 변경 없음(목표가 금지)
- [x] 이 PLAN.md 만 남김

## 결정
- 갈림길 없음 → DECISIONS.md 는 만들지 않음.

## 검증
- 코드 변경이 없으므로 이 작업에서 검사를 돌리지 않았다. 목표가 "검사는 accept 가 한다" 고 정했다.
- 참고: 이전 커밋 `11fc4a7` 기록에 따르면 c2 재적용 직후 `scripts/check.ps1` 이 종료 코드 0 이 아니었다. accept 단계에서 이 점을 확인해야 한다.

## 남은 일
- accept: main 으로 합치기, 충돌 해결, `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` 실행.
- 같은 시각 비슷한 운반 작업 t-20261026-013442-53ce, t-20261026-013445-216f 가 돌고 있으니 합치는 순서에 따라 충돌이 날 수 있다.
