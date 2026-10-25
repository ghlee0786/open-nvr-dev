# 결정

## 1. camera.basic_auth 감사의 계약 — 차터(켜고 끌 때 모두)인가, PRD 감사 표(켤 때만)인가
- options: (a) 차터대로 켤 때 · 끌 때 모두 감사를 남기고 PRD 표를 고친다 (b) PRD 표대로 켤 때만 남기고 시험 · 차터를 고친다
- chosen: (a)
- why: 시험자가 결함으로 확인 · 재현했고, 목표가 "원인을 고친다" 이다. 평문 인증이 허용된 기간(켠 시각 ~ 끈 시각)은 끈 기록이 있어야 감사 기록만으로 알 수 있다. 앞 작업(t-20261025-175732-ee15 결정 2)은 목표 문구를 좁게 읽었을 뿐이다. pattern: follow-recommended · broad.
- effect: `ingest/audio_policy.cpp` `cameraSecurityAudits` 가 `before != after` 일 때 행을 만들고 detail 은 `{before, after}` 실제 값이다. 경고 로그는 켤 때만(끄는 것은 위험을 줄이는 쪽). PRD 감사 표 `camera.basic_auth` 행 설명을 "켜거나 끔" 으로 고쳤다. 되돌리려면 조건을 `!b && after` 로 돌리고 PRD 행을 되돌린다.
