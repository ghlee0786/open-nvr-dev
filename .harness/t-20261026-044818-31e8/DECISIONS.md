# DECISIONS

## 1. 조작 잠금 띠(S1-18)의 단계를 누가 가질까 — LockManager 와 ControlLockBand 가 둘 다 구현해 충돌
- options: (a) ControlLockBand 가 LockManager 의 단계(`S1-18-open` ↔ `S1-18-form`)를 따라가고 겉모양만 바꾼다 / (b) LockManager 의 단계를 되돌려 옛 구조로 / (c) 띠가 계속 자기 상태를 들고 폼을 늘 보이게 강제
- chosen: (a)
- why: s1-live.md 의 "공용 변경 요청" 이 바로 "단계를 LockManager 가 직접" 이었고 login 카드가 그걸 했다(login_test 가 그 구조를 판정). (b) 는 login_test 를 깨고, (c) 는 `{on:false}`(LockManager 의 openUnlock) 길에서 두 상태가 어긋난다. pattern: follow-recommended · reuse
- effect: 띠는 LockManager 버튼을 눌러 여닫고 폼 표시 이벤트로 상태를 맞춘다. LockManager 아이콘에 `S1-18-icon` 이름을 줬다. 바꾸려면 `live_lock_band.cpp` 의 openUnlock · closeUnlock · eventFilter 만 손보면 된다.

## 2. ResourceMetric::value 자리 — 시험의 집합 초기화가 밀림
- options: (a) `value` 를 구조체 맨 끝으로 / (b) 시험 초기화에 value 칸을 끼움
- chosen: (a)
- why: 필드를 중간에 끼우면 다른 집합 초기화도 컴파일 오류 없이 조용히 밀린다(QString 이 `QLatin1String(first,last)` 로 받아 버림). 코드 쪽 수정이라 시험을 고치지 않는다. pattern: follow-recommended
- effect: `.value =` 로만 쓰므로 다른 영향 없음. 되돌리려면 필드 순서만 바꾸면 된다.

## 3. 옛 동작을 가정한 시험 2건(AppTest 배지 · S6 ? 이름)을 어떻게 맞출까
- options: (a) 설계 문서 기준으로 판정만 지금 동작에 맞추고 시험의 뜻은 유지 / (b) 코드를 시험에 맞춰 되돌림
- chosen: (a)
- why: AppTest — docs/designs/fidelity/shared.md T3 줄 "평상 '녹화 상태 모름' 은 이벤트에 자리를 내준다" · GridViewTest T3 대조가 이미 그 규칙을 판정. 대신 "중립(모름) · 녹화 안 됨 아님" 은 recordingState 와 배지로 그대로 본다. S6 — docs/designs/fidelity/README.md "상태 표시줄 ? 의 이름은 statusHelp(E2E 가 구분)" · gallery_test · e2e 시나리오가 그 이름을 쓴다. 지름 판정은 모두에 남겼다. pattern: verify
- effect: 시험 판정이 약해지지 않았다(AppTest 는 판정 3개로 늘었다). 규칙이 바뀌면 같은 줄만 고치면 된다.

## 4. S6 시험의 글꼴 — 오프스크린에 글꼴이 없어 폭이 틀어짐
- options: (a) 시험 시작에 앱 글꼴을 addApplicationFont(다른 대조 시험의 관례) / (b) ctest 환경에 QT_QPA_FONTDIR 를 줌 / (c) 칩 · 알약 폭 계산을 바꿈
- chosen: (a)
- why: emap · audit · region_group · export_grab 대조 시험이 이미 같은 방식. (b) 는 클라이언트 시험 전체의 배치를 바꿔 다른 시험을 흔들 수 있고, (c) 는 실제 창(맑은 고딕)에서 맞는 배치를 네모 글꼴에 맞춰 망친다. pattern: reuse
- effect: 이 시험 프로세스에만 글꼴이 올라간다. Windows 글꼴이 없으면(그대로) 이전과 같다.
