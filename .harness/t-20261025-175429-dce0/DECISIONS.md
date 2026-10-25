# 결정 기록 — S16 알람 콘솔(c7)

## 1. 서버에 알람 API 가 없을 때 무엇을 보일까
- options: (가) 화면 전체를 '서버 준비 중' 으로 둔다 · (나) GET /alarms 가 404 · 405 · 501 이면 미확인 이벤트(GET /api/v1/events?acked=false)를 같은 카메라 · 유형 60초 묶음으로 알람처럼 보이는 "이벤트 대체 모드" · (다) 서버에 /alarms 를 만든다
- chosen: (나). /alarms 가 있으면 PRD 계약(GET /alarms · claim · resolve · escalate · SSE alarm)을 그대로 쓰고, 없을 때만 대체한다. 둘 다 없으면 '서버 준비 중'.
- why: 지금 서버(apps/nvr-server)에는 /alarms · SSE 라우트가 없고 이벤트(GET /events · POST /events/{id}/ack)만 있다. 목표의 E2E("더미 카메라 이벤트로 생긴 알람을 확인하고 종결")는 서버 없이는 (가)로 할 수 없고, (다)는 이 카드의 쓰기 범위(apps/nvr-server/** 금지) 밖이다. PRD 도 노드만 있을 때 "원시 이벤트(규칙 · 담당자 지정 없음)" 를 클라이언트에 준다고 적어 두었다(R7 표). pattern: follow-recommended · broad.
- effect: 대체 모드에서는 머리에 '이벤트 대체' 칩(툴팁에 필요한 엔드포인트), 확인은 이 관제석에서만(소리 · 깜빡임 멈춤), 조치 완료 · 오경보 = 묶음의 이벤트를 모두 POST /events/{id}/ack {memo}(오경보는 메모 앞에 "[오경보] "), 가져오기 · 상위 보고는 비활성 + '서버 준비 중' 툴팁. 서버가 /alarms 를 내면 코드 변경 없이 알람 모드로 바뀐다. 대체를 없애려면 AlarmConsole::loadQueue 의 ServerPending 분기만 지운다.
- 서버에 필요한 것(이 카드 밖): GET /api/v1/alarms · POST /alarms/{id}/claim · resolve · escalate · SSE `alarm` · `event`(R12.4) — 그리고 POST /events/{id}/ack 가 메모를 저장하지 않는다(서버 ack 가 메모를 버림 — 대체 모드 처리 내역에 메모가 비어 보인다).

## 2. '확인(alarm.ack)' 과 '처리 · 종결' 의 뜻
- options: (가) 확인 = 담당하기(claim) — 소리 · 깜빡임을 멈추고 처리할 수 있게 됨, 종결은 메모가 필요한 resolve · escalate · (나) 확인 = 메모가 필요한 resolve(S1-19 와 같은 기록) · (다) 확인 = 이벤트 ack(메모 필요)
- chosen: (가). 모두 확인(alarm.ack_all) = 확인 안 한 것(다른 사람 담당 제외)을 모두 담당 — 영향 범위 · 사유 · 대상 이름 입력(DangerConfirm), 사유는 claim 본문 `reason` 으로 보낸다.
- why: 설계 S16-04 가 "[담당하기] 뒤에만 처리 · 조치 메모 필수" 로 둘을 나눈다. PRD 의 claim 은 메모가 없으니 메모 필수 규칙을 우회하지 않으면서 '확인' 과 '종결' 을 구분할 수 있다. (나)(다)는 확인과 종결이 같아져 목표의 두 항목이 겹친다. pattern: follow-recommended.
- effect: 알람 모드에서 처리 단추는 내 담당일 때만 켜진다. 담당자 지정 = [확인](내 담당) · [가져오기](다른 사람 담당 → 나, 서버 감사). 다른 사용자에게 지정하는 API 는 PRD 에 없어 넣지 않았다 — PRD 에 `POST /alarms/{id}/claim {user}` 같은 계약이 생기면 takeOver 옆에 사용자 고르기를 더한다.

## 3. PRD 에 없는 요청 필드
- options: 오경보 · 모두 확인 사유를 (가) 본문 필드로 보낸다 · (나) 보내지 않는다
- chosen: (가) — 오경보는 `POST /alarms/{id}/resolve {memo, result:"false_alarm"}`, 모두 확인 사유는 `POST /alarms/{id}/claim {reason}`. 처리 내역 · 오늘 처리는 `GET /alarms?state=resolved,false_alarm[,escalated]&from=&to=`.
- why: PRD 는 alarms.state 에 false_alarm 을 두지만 오경보를 어떻게 보내는지 · 목록 필터 이름은 적지 않았다. 모르는 필드는 서버가 무시하므로 지금 해가 없고, 서버를 만들 때 이름만 맞추면 된다. pattern: follow-recommended.
- effect: 서버 구현 때 PRD R12 표에 이 필드들을 적고 이름이 다르면 AlarmConsole::send · loadToday · searchHistory 의 문자열만 바꾼다.

## 4. "창 › 알람 콘솔" 메뉴 항목
- options: (가) host->addToolWindow(“창” 메뉴 항목 포함) · (나) window->addToolWindow(메뉴 없이 창만) + 의도 alarm.console
- chosen: (나)
- why: tests/app 이 주 메뉴의 하위 메뉴 수를 2개로 고정해 두어 메뉴를 더하면 기존 시험이 깨진다. 시스템 상태(S18) · 검색 · 재생 카드도 같은 이유로 메뉴를 넣지 않았다(같은 관례). pattern: reuse.
- effect: 알람 콘솔은 alarm.console · alarm.resolve 의도와 SSE 의 확인 안 한 ◆ 심각 알람으로 열린다. 메뉴 단언이 풀리면 install.cpp 의 window->addToolWindow 를 host->addToolWindow 로 바꾼다(공용 파일 변경 필요 없음).

## 5. 설계 단축키 F9 · F10 · F12
- options: 넣는다 · 넣지 않는다
- chosen: 넣는다 — alarm.done(F9 조치 완료) · alarm.false_alarm(F10 오경보) · alarm.next(F12 다음 알람), Scope::Alarm, install.cpp 에서 ctx.actions->add.
- why: 설계 단축키 표(알람 행)에 있고 공통 규칙이 "새 동작은 자기 install.cpp 에서 등록" 이다. 기본 키와 겹치지 않는다(conflicts() 비어 있음을 시험). pattern: broad.
- effect: 단축키 화면(S15)이 이 동작들을 그대로 보인다. 빼려면 install.cpp 의 add 세 줄을 지운다.

## 6. 범위에서 뺀 설계 요소
- options: S16-03 대응 절차(SOP) · S16-06 교대 인계 · S16-02 인접 카메라 · 알람 모니터 지정(S3-05)까지 넣는다 / 목표에 적힌 것만
- chosen: 목표에 적힌 것만(대기열 · 상세 · 확인 · 모두 확인 · 처리 · 종결 · 담당자 지정 · 이력 필터 · 소리 · 깜빡임 · 의도 · 범위 · 화면 상태).
- why: 목표가 이 카드의 명세이고 "범위를 넓히지 않는다" 고 했다. SOP 는 규칙(S19) · sop_json, 인계는 /handovers, 인접 카메라는 E-map(S17)에 기댄다.
- effect: PLAN.md '남은 일' 에 적었다. 넣을 때는 AlarmConsole::buildSide 에 구역을 더한다.

## 7. 소리 · 깜빡임 설정을 어디에 남길까
- options: (가) 이 PC 의 client.ini(QSettings, 창 배치와 같은 곳) · (나) 서버 사용자 화면 구성(PUT /me/layout) · (다) 남기지 않음
- chosen: (가) — `alarm/sound` · `alarm/blink`
- why: 소리는 관제석(PC) 장치의 성질이라 PC 에 두는 편이 맞고, 레이아웃 스키마(src/layout/**)는 이 카드가 고칠 수 없다. multimonitor 가 이미 client.ini 를 같은 방식으로 쓴다. pattern: reuse.
- effect: 사용자를 따라다니게 하려면 레이아웃 스키마에 필드를 더하고 AlarmConsole 생성자 · saveSettings 를 바꾼다.
