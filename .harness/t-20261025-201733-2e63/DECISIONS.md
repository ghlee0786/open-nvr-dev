# 결정 기록 — S19 이벤트 규칙(factory f-20261025-175157-cdd2 · 카드 c9)

## 1. 서버에 /event-rules 가 없을 때 화면을 어떻게 둘까
- options: (가) 화면 전체를 '서버 준비 중' 카드로 · (나) 목록만 '서버 준비 중', 새 규칙 초안 · 시험 실행(드라이런)은 되고 저장은 '저장 실패 · 서버 준비 중'(편집 유지) · (다) 서버에 /event-rules 를 만든다
- chosen: (나). 클라이언트는 PRD 계약(`GET/POST/PUT/DELETE /api/v1/event-rules[/{id}]`, 권한 event.rule.manage)을 그대로 부르고, 서버가 404 · 405 · 501 이면 목록 상태만 server_pending 이다.
- why: 목표는 "서버에 없는 API 는 PRD 계약대로 만든다" 지만 이 카드의 쓰기 범위는 apps/nvr-client 의 rules 폴더 · 시험 · E2E 뿐이라 apps/nvr-server/** 는 고칠 수 없다(공통 규칙에도 금지). (가)는 실서버 E2E 로 편집기 · 검증 · 드라이런 · 저장 실패를 하나도 확인할 수 없다. (나)는 가짜 데이터 없이(목록은 비어 있음) 실제 동작을 다 보이고, 서버가 API 를 내면 코드 변경 없이 목록 모드로 바뀐다. S16 알람 콘솔의 '이벤트 대체 모드' 와 같은 방향. pattern: follow-recommended · broad.
- effect: 서버 쪽에 필요한 것(이 카드 밖 — 서버 카드/담당 몫):
  - `event_rules(id, name, enabled, priority, triggers_json, conditions_json, actions_json)` 표와 `GET /api/v1/event-rules`(배열) · `POST`(만든 규칙, id 포함) · `PUT /{id}`(고친 규칙) · `DELETE /{id}`(본문 `{reason}`), 모두 event.rule.manage · 감사 `event_rule.*`(PRD R8.11 config 분류, 사유 포함).
  - 검증 오류는 400/422 `{error:{code,message}}` — 화면은 message 를 '저장할 수 없습니다' 띠에 그대로 보인다.
  - 서버 규칙 평가 · 실행(PRD R15 · R19).

## 2. 규칙 JSON 모양(PRD 는 열 이름만 정함)
- options: (가) PRD 열 이름 그대로 `triggers_json` 등 문자열 · (나) `triggers` · `conditions` · `actions` 를 JSON 값으로
- chosen: (나). `{id, name, enabled, priority(3 심각 · 2 높음 · 1 보통), triggers:[{type, source: camera|server, topic?}], conditions:{cameras:{all, regions[], groups[], cameras[], include_children:true}, schedule?:{days[1..7], from:"HH:MM", to:"HH:MM"}}, actions:[{type: alarm|record|preset|relay|webhook|notify, …}]}`. 일정이 없으면 '항상', 카메라 범위가 비면 '전체'.
- why: 다른 REST 계약(roles 의 camera_rules 등)이 모두 JSON 값으로 주고받는다. 트리거 type 은 서버 이벤트 type 이름(camera.offline · camera.online · recording.integrity …)과 같게 해 서버가 그대로 맞춰 볼 수 있게 했다. 우선순위는 서버 이벤트 severity(1~3)와 같은 수. pattern: reuse · follow-recommended.
- effect: 모양은 `rules_logic.cpp` 의 ruleFromJson · ruleToJson 두 함수에만 있다. 서버를 만들 때 PRD R15 표에 이 모양을 적고, 이름이 다르면 두 함수만 고친다.

## 3. 시험 실행(드라이런)을 어디서 판정할까
- options: (가) 서버 시험 API(PRD 에 없음)를 새로 정해 부른다 · (나) 클라이언트가 편집본으로 판정 — 최근 실제 이벤트(GET /api/v1/events) 중 트리거 · 범위에 맞는 것, 없으면 가상 이벤트 — 동작은 보내지 않음
- chosen: (나). 조건별 판정(트리거 · 카메라 · 일정) + 동작 목록은 '모의 · 보내지 않음'. 설계의 '실제 출력 포함' 모드는 넣지 않았다.
- why: 목표가 '시험 실행(드라이런)' 이고, PRD 에 시험 API 가 없다. (나)는 아무것도 서버에 쓰지 않아 읽기 전용 사용자도 쓸 수 있고, 실서버 E2E 에서 더미 카메라의 실제 camera.online 이벤트로 판정된다. 실제 출력(경광등 · 웹훅 · 메일)은 서버만 낼 수 있어 클라이언트가 흉내 낼 수 없다. pattern: follow-recommended.
- effect: 서버에 `POST /event-rules/{id}/test {real:bool}` 같은 계약이 생기면 RulesPage::runTest 에 '실제 출력 포함' 단추(확인 문구 "경광등 · 웹훅 · 메일이 실제로 나갑니다")를 더한다. 감사 '시험' 기록도 그때 서버가 남긴다.

## 4. 조건 · 동작의 범위
- options: 설계 S19-03/04 전체(객체 · 지속 · 억제 · 무장 · 레이아웃 전환 · ONVIF 미지원 토픽 회색 · S19-06 7일 통계 · 전후 비교)까지 / 목표에 적힌 것(이벤트 종류 · 카메라/그룹 · 일정 · 알람 · 녹화 · 프리셋 · 알림 등 PRD 계약)
- chosen: 목표 + PRD 의 동작 목록 — 조건: 트리거(이벤트 종류 13가지 · 카메라 ONVIF 토픽 5 · 서버 8) · 카메라 범위(전체 · 지역 하위 포함 · 그룹 · 카메라, 여러 개) · 일정(요일 + 시각, 자정 넘김). 동작: 알람 콘솔 · 이벤트 녹화(사전 · 사후 초) · PTZ 프리셋 · 릴레이 · 웹훅 · 메일/SMS.
- why: 목표가 이 카드의 명세이고 "범위를 넓히지 않는다". 객체 · 지속 · 억제 · 무장은 서버 평가 모양이 정해지지 않았고, 통계는 서버 집계 API 가 없으며, 카메라별 토픽 지원 여부는 서버가 주지 않는다(가짜 데이터 금지). 릴레이 · 웹훅은 PRD '이벤트 규칙 엔진' 항목의 동작이라 넣었다. pattern: broad(요청과 이어진 PRD 동작은 넣음) · 새 기능 지어내지 않음.
- effect: PLAN.md '남은 일' 에 적었다. 조건을 더할 때는 rules_logic 의 Rule · ruleFromJson/ToJson · dryRun 과 RulesPage::buildConditionCard 를 고친다.

## 5. 권한 없을 때 — 설계 "저장 숨김" vs 목표 "비활성 + 툴팁"
- options: 설계 S19 상태 줄("입력 잠김 · 저장 숨김") / 목표("권한 없음이면 비활성 + 툴팁")
- chosen: 목표 — 입력 · [저장] · [되돌리기] · [+ 규칙] · [규칙 삭제] · [선택 중지] · 행 체크를 숨기지 않고 비활성 + "권한: event.rule.manage 필요" 툴팁. 저장 상태 칩은 '읽기 전용 · event.rule.manage 필요'. 시험 실행은 아무것도 보내지 않으므로 켜 둔다. GET 이 403 이면 화면 전체 '권한 없음' 카드.
- why: 목표가 설계보다 앞서고, 공통 규칙("권한 · 숨기지 않고 비활성 + 툴팁")과도 같다.
- effect: RulesPage::refreshState 한 곳에서 정한다.

## 6. '사용/중지' 를 어디서 바꾸나
- options: (가) 목록 행마다 바로 켜고 끄기(즉시 저장) · (나) 편집기의 [● 사용 / ○ 꺼짐](저장해야 적용 — 캔버스와 같음) + 체크한 규칙 [선택 중지](위험 확인 뒤 즉시 PUT)
- chosen: (나)
- why: 캔버스 EventRules 가 사용 전환을 편집기 단추 + 저장으로 두었고, 여러 규칙을 끄는 것은 범위가 큰 동작이라 공통 규칙(영향 범위 · 사유 · 2차 확인)을 거쳐야 한다. 일괄 중지 확인 입력은 대상 이름 대신 "규칙 n개"(여러 대상이라 이름 하나가 없음). 삭제 확인 창의 [끄기만] 은 캔버스처럼 편집본을 끄고 '저장하면 적용' 으로 둔다. pattern: follow-recommended.
- effect: 행에서 바로 켜기를 원하면 rebuildList 의 행에 단추를 더하고 stopRules 처럼 PUT 한다.

## 7. 메뉴 항목 · 페이지 묶음
- options: host->addMenuAction 으로 "관리" 메뉴에 넣기 / 의도 · 설정 페이지만
- chosen: 설정 페이지 "rules"(제목 '이벤트 규칙', 묶음 '이벤트') + 의도 rules.open. 메뉴 항목은 넣지 않았다.
- why: tests/app 이 주 메뉴 하위 메뉴 수를 고정해 두어 다른 화면 카드(S12 · S15 · S16 · S18)도 메뉴를 넣지 않았다(같은 관례). 명령 팔레트(S15)는 이미 rules.open 을 '이벤트 규칙' 으로 보여 준다. pattern: reuse.
- effect: 메뉴 단언이 풀리면 install.cpp 에 ActionDef 하나 · addMenuAction 한 줄을 더한다.

## 8. rules.open {camera} 의 뜻
- options: (가) 그 카메라가 범위에 드는 규칙만 보이기(거르기 칩) · (나) 그 카메라로 새 규칙 만들기
- chosen: (가). 거르는 중에 [+ 규칙] 을 누르면 새 규칙의 범위가 그 카메라로 시작한다. 고른 규칙이 걸러지면(편집 중이 아니면) 보이는 첫 규칙을 고른다. 칩을 누르면 거르기를 푼다.
- why: 의도 이름이 'open' 이고 rule_id 와 함께 오므로 '보기' 가 기본이 맞다. (나)의 쓰임은 (가)+[+ 규칙] 으로 된다. pattern: follow-recommended.
- effect: install.cpp 의 의도 처리기 한 곳.
