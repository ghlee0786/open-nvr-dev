# PLAN — t-20261026-024747-5544

## 목표
client-batch(클라이언트 화면 20장 와이어프레임 대조 · 동작 구현 묶음) 브랜치를 main 에 합치기 위한 운반 작업. 코드는 고치지 않는다. 합치기 · 검사는 accept 단계가 한다. 하네스가 main 을 들이다 충돌이 나서 그 충돌만 풀었다.

## 진행
- [x] 브랜치 상태 확인: `git log --oneline main..HEAD | wc -l` → 110 커밋, `git diff --stat main...HEAD` → 539 files changed, 84617 insertions(+), 3909 deletions(-)
- [x] 하네스의 "변경 없음" 알림에도 저장소는 그대로 둠(DECISIONS.md 1 · 3번)
- [x] main 합치기 충돌 해결 — `.dev/failure-log.md` · 시나리오 JSON 5개(s1 · s4 · s6 · s9 · s21) · `scripts/e2e-compare.ps1` · `scripts/e2e.ps1`. 방식은 DECISIONS.md 4 · 5번
- [ ] (accept 몫) 합치기 마무리 · `scripts/check.ps1` 검사

## 확인한 것(명령 · 결과)
- Grep `^(<<<<<<<|=======|>>>>>>>)` (.harness 밖 전체) → `NOTICE` 의 `====` 구분선만 걸림(충돌 표시 아님)
- `git diff main -- scripts/e2e.ps1` → main 과 다른 곳은 `-LockTimeoutSec` 설명 한 줄 · 매개변수 · `Enter-NvrDesktopLock -TimeoutSec $LockTimeoutSec` 세 곳뿐
- `git diff main -- scripts/e2e-compare.ps1` → 이 브랜치의 `-State` 상태 보기 · DOM 먼저 받기 · `finally` 정리가 그대로, 임시 이름은 main 의 `$tmpTag`
- s4 시나리오 단계가 `S4-09-0.5` 를 누름(Grep) → 설명의 0.5× 가 맞음
- s9 시나리오 단계가 `${sim_camera_port_1}` 를 씀(Grep) → 설명도 그 변수로

## 못 한 것
- PowerShell 구문 검사(`[Parser]::ParseFile`) · JSON 파싱(node) · `scripts/check.ps1` 는 이 세션에서 권한 승인이 막혀(승인할 사람이 없음) 돌리지 못했다. JSON 은 고친 머리 부분을 눈으로 확인했다(description 뒤 쉼표 · needs_focus 뒤 쉼표 · s9 는 description 뒤 바로 steps). accept 가 검사를 다시 돌린다.

## 새로 온 사람이 알아야 할 것
- E2E 동시 실행 막기는 main 의 포트 슬롯(`scripts/lib/NvrPortSlot.psm1`) + needs_focus 시나리오만 데스크톱 잠금 방식이다.
- 이 브랜치가 만든 `scripts/e2e/lock.ps1` · `ports.ps1` · `lock-selftest.ps1` 은 e2e.ps1 이 더는 쓰지 않는다(파일은 남겨 둠).

## 남은 일(별도 작업 거리)
- `docs/designs/fidelity/README.md` 22–25줄이 옛 잠금 · 포트 방식(e2e.lock · Get-FreePort)을 설명한다 — 포트 슬롯 방식으로 고칠 것
- 쓰이지 않게 된 `scripts/e2e/lock.ps1` · `ports.ps1` · `lock-selftest.ps1` 정리 여부
