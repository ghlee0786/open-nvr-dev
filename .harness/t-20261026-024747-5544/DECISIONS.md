# DECISIONS — t-20261026-024747-5544

## 1. 하네스가 ".harness/ 밖 변경 없음" 을 볼 때 저장소 파일을 고칠지
- options: (a) 변경 없이 끝낸다 / (b) 무언가 고친다
- chosen: (a)
- why: 목표가 "코드는 고치지 말고 바로 끝낸다" 이고 이전 운반 작업들도 같은 선택으로 받아들여졌다 (pattern: follow-recommended, speed)
- effect: 브랜치 내용 그대로 accept 로 넘어간다. 고칠 일이 생기면 별도 작업에서 한다.

## 2. `scripts/check.ps1` 를 이 작업에서 돌릴지
- options: 돌린다 / accept 에 맡긴다
- chosen: accept 에 맡긴다
- why: 목표가 "합치기 · 충돌 해결은 accept 가 한다" 이고 검사는 accept 때 main 과 합친 결과로 돌아야 의미가 있다 (pattern: speed)
- effect: 검사 결과는 accept 기록에 남는다. 필요하면 accept 전에 수동으로 돌리면 된다.

## 3. 하네스가 다시 ".harness/ 밖 변경 없음 — 아직 아무것도 안 했다" 고 알렸을 때 저장소를 고칠지
- options: (a) 변경 없이 끝낸다 / (b) 저장소 파일을 일부러 바꾼다
- chosen: (a)
- why: 이 목표의 일은 운반뿐이고 "코드는 고치지 말고 바로 끝낸다" 고 못박았다. 이전 운반 작업(t-20261026-013442-53ce 등)도 같은 알림에 (a) 로 끝내 받아들여졌다 (pattern: follow-recommended)
- effect: 브랜치 내용 그대로 accept 로 간다. 바꿀 일이 생기면 별도 작업에서 한다.
