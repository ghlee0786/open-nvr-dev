# PLAN — t-20261026-013445-216f

## 목표
factory f-20261025-175155-3c17 의 통합 브랜치(이 브랜치)를 main 에 합치기 위한 운반 작업.
코드는 고치지 않고 바로 끝낸다. 합치기 · 충돌 해결 · 검사(`scripts/check.ps1`)는 accept 단계가 한다.

## 진행
- [x] 브랜치 상태 확인: `harness/t-20261026-013445-216f`, 작업 트리 깨끗함(clean), 최신 커밋 `cd6bbb0` (factory c3 — O6 서버 무결성 · 프로파일 · 쓰기 제한 · REST · PRD)
- [x] 이 PLAN.md 작성 외에 코드 변경 없음

## 맥락
- 브랜치에 실린 내용(커밋 기준): c1 O6 라이브러리 · nvr-sign 매니페스트 검사, c2 O7 설정값 MAC(ConfigMacGuard · --reseal-config), c3 O6 서버 시동 · 하루 1회 · 수동 무결성 검사, `product.profile` · `--set-profile`, 쓰기 제한, REST, PRD.
- 같은 성격의 운반 작업 t-20261026-013442-53ce(factory f-20261025-175149-08dd)가 다른 worktree 에서 동시에 돈다 — 겹치는 파일을 건드리지 않으려고 이 작업은 `.harness/t-20261026-013445-216f/` 아래만 쓴다.

## 검증
- 목표가 "코드를 고치지 말고 바로 끝낸다" 이므로 이 턴에서 빌드 · `scripts/check.ps1` 은 돌리지 않았다. 코드 변경이 없어 검사 결과가 이 작업으로 나빠질 수 없고, 검사는 accept 단계에서 돈다.

## 남은 일
- accept: main 으로 합치기, 충돌 해결, `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` 실행.
