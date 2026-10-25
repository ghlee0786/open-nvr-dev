# DECISIONS — t-20261026-013442-53ce

## 1. 하네스가 ".harness/ 밖 변경 없음" 을 지적했을 때 저장소를 고칠지
- options: (a) 목표대로 저장소를 바꾸지 않고 끝낸다 / (b) 변경을 보이게 하려고 .harness/ 밖 파일(문서 · 코드)을 손댄다 / (c) BLOCKED.md 를 써서 멈춘다
- chosen: (a)
- why: 목표가 "코드는 고치지 말고 바로 끝낸다(합치기와 충돌 해결 · 검사는 accept 가 한다)" 라고 못박고 있다. 이 작업은 factory 통합 브랜치를 main 으로 옮기는 운반 작업이라, .harness/ 밖에 변경이 없는 것이 정상 결과다. (b) 는 범위 밖 변경이라 목표를 어기고, (c) 는 일을 끝낼 수 있는데도 accept 흐름을 막는다. (pattern: follow-recommended, autonomy)
- effect: 브랜치 내용은 factory f-20261025-175149-08dd 통합 결과(`7ef96b0` 까지) 그대로 accept 단계로 넘어간다. 실제로 손볼 것이 생기면 accept 단계나 다음 카드에서 처리하면 된다.
