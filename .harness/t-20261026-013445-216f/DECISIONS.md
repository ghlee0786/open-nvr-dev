# DECISIONS — t-20261026-013445-216f

## 1. 하네스가 ".harness/ 밖 변경 없음" 을 지적했을 때 저장소 파일을 고칠지
- options: (a) 지적에 맞추려고 `.harness/` 밖 파일(문서 · 코드)을 손댄다 / (b) 목표대로 저장소 파일은 그대로 두고, 운반 작업이 끝났음을 기록한다 / (c) BLOCKED.md 를 쓰고 멈춘다
- chosen: (b)
- why: 목표가 "코드는 고치지 말고 바로 끝낸다(합치기와 충돌 해결 · 검사는 accept 가 한다)" 라고 못박는다. 브랜치에는 factory 통합 커밋(c1~c3)이 이미 실려 있어 운반에 필요한 변경이 이미 존재한다. 억지 변경은 동시에 도는 t-20261026-013442-53ce 와 충돌할 위험만 키운다. 작업이 불가능한 것도 아니므로 BLOCKED 는 맞지 않다. (pattern: follow-recommended, autonomy)
- effect: `.harness/` 밖 diff 는 없다. 운반할 내용은 `cd6bbb0` 까지의 기존 커밋이다. 바꾸려면 accept 단계에서 필요한 수정을 하면 된다.

## 2. 검사(`scripts/check.ps1`)를 이 작업에서 돌릴지
- options: 돌리지 않음(accept 에 맡김) / 돌려서 결과를 PLAN.md 에 남김
- chosen: 돌려서 결과를 남김
- why: 코드는 바꾸지 않지만, accept 전에 브랜치 상태 근거를 남겨 두면 합치기 판단에 도움이 된다. (pattern: verify)
- effect: 결과는 PLAN.md 의 '검증' 절에 있다.
