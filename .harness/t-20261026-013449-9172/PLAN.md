# PLAN — t-20261026-013449-9172

## 목표
factory f-20261025-175151-03a8 의 통합 브랜치(현재 브랜치 `harness/t-20261026-013449-9172`)를 main 에 합치기 위한 운반 작업. 코드는 고치지 않는다. 합치기 · 충돌 해결 · 검사(`scripts/check.ps1`)는 accept 단계가 맡는다.

## 진행
- [x] 브랜치 상태 확인: 시작 시점 작업 트리 깨끗함(clean), HEAD = `3561d64` (fix-f3 — allow_basic_auth 를 끌 때 camera.basic_auth 감사 기록)
- [x] 코드 변경 없음 — 이 PLAN.md 만 추가

## 결정
- 목표가 "코드는 고치지 말고 바로 끝낸다" 이므로 검사 실행도 하지 않았다(accept 가 실행). 갈림길이 없어 DECISIONS.md 는 만들지 않았다.

## 남은 일
- accept 단계: main 과 합치기, 충돌 해결, `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` 실행.
- 같은 시각 다른 factory 통합 브랜치 운반 작업(t-20261026-013442-53ce, -013445-216f, -013447-ccc8)이 함께 돌고 있으니 accept 순서에 따라 충돌이 날 수 있다.
