# DECISIONS — t-20261026-013447-ccc8

## 1. 하네스는 ".harness/ 밖의 변경이 없다" 고 하는데, 목표는 "코드는 고치지 말고 바로 끝낸다" 이다
- options: (a) 저장소 코드를 고쳐 변경을 만든다 · (b) 변경 없이 운반만 하고 끝낸다 · (c) BLOCKED.md 를 쓰고 멈춘다
- chosen: (b) 변경 없이 끝낸다
- why: 목표가 코드 수정을 금지하고, 합치기 · 충돌 해결 · 검사를 accept 단계에 맡겼다. 이 작업이 넘길 결과물은 브랜치에 이미 있는 factory 커밋 `936f501` 이다. 목표가 하네스의 기본 기대보다 우선한다. 일을 할 수 없는 상황이 아니므로 BLOCKED 도 아니다. (pattern: follow-recommended, autonomy)
- effect: 브랜치 내용은 그대로이고 accept 가 main 으로 합친다. 코드 수정이 필요해지면 별도 작업으로 연다.
