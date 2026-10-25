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
- 1턴: 목표("바로 끝낸다")에 따라 검사를 돌리지 않았다.
- 2턴: 하네스가 ".harness/ 밖 변경 없음" 을 지적했다. 목표상 저장소 파일 변경은 필요 없다(DECISIONS.md 1번). 근거를 남기려고 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` 을 돌렸다.
  - 결과: 빌드 뒤 ctest 가 1011개 중 753번(`fuzz.rtsp_response.corpus`)까지 진행됐다. 남은 출력 범위에서는 모두 Passed 였다.
  - 754번 `fuzz.sdp.corpus` 를 도는 중에 백그라운드 시간 한도(약 20분)로 강제 종료됐다. `EXIT=1` 은 이 강제 종료 때문이다.
  - 따라서 전체 통과는 확인하지 못했다. 목표가 검사를 accept 에 맡기므로 다시 돌리지 않았다.

## 남은 일
- accept: main 으로 합치기, 충돌 해결, `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` 실행.
