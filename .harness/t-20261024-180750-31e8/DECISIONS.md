# DECISIONS — c7 타임라인 위젯

## 1. 계약 자료형에 필드를 더할지(Lane 이름 · Flag 이벤트 id)
- options: (a) 계약 그대로(Lane{camera, spans} · Flag{at_us, type, severity, camera}) (b) 뒤에 기본값 있는 필드 `Lane::label` · `Flag::id` 를 더함
- chosen: (b)
- why: 캔버스의 레인 머리는 카메라 이름을 보이는데 계약에는 서버 camera id 만 있다. 깃발 호버 스냅샷 · 상세는 `/events/{id}` 가 필요한데 서버 응답의 id 를 버리면 다시 찾을 길이 없다. 맨 뒤에 붙인 기본값 필드라 계약대로 쓰는 코드(집합 초기화 포함)는 그대로 컴파일된다.
- effect: label 이 비면 camera 를 보인다. 필요 없으면 두 필드를 지우면 된다.

## 2. severity 문자열 값과 서버 정수 대응
- options: (a) 서버 정수를 그대로 문자열로 (b) "critical" · "warning" · "info" 로 바꿈(3 이상 · 2 · 그 밖)
- chosen: (b)
- why: 캔버스의 기호 셋(◆ 심각 · ▲ 주의 · ● 정보)과 1:1. 서버는 camera.online 1 · offline 2 · auth_failed 3 을 쓴다.
- effect: `severityFromServer` · `severityRank` 한 곳만 바꾸면 된다.

## 3. 공백(Gap) 레인 막대를 어떻게 만드나
- options: (a) 서버가 준 것만 그림(공백 없음) (b) 요청 구간 [from, min(to, 지금)) 안의 녹화 없는 틈을 Gap 으로 채움
- chosen: (b)
- why: 서버 timeline 응답에는 공백 목록이 없다(forbidden · elsewhere 도 아직 안 냄). 계약의 SpanKind::Gap 과 "공백 빗금" 을 그리려면 틈을 계산해야 한다. 지금 뒤(미래)는 공백이 아니라 바탕 줄만 보인다.
- effect: 공백 원인(장애 · 스케줄 외 · 권한 밖 · 다른 노드)은 구분하지 않는다 — 서버 필요: `GET /api/v1/recordings/timeline` 의 `forbidden` · `elsewhere` · 공백 원인 필드. 생기면 SpanKind 를 늘리고 `lanesFromTimeline` 에서 채운다.

## 4. 배율 버튼을 위젯 안에 둘지
- options: (a) 위젯 밖(재생 도구줄)이 만들고 setScale 만 부름 (b) 위젯 위쪽 오른쪽에 배율 버튼 7개를 둠
- chosen: (b)
- why: 목표가 "배율(휠 · 버튼)" 을 이 위젯에 요구하고, 메인 작업 공간 아래 타임라인에는 재생 도구줄이 없다. objectName `timelineScale-<배율>` 로 E2E 가 찾는다.
- effect: 재생 화면이 도구줄에 따로 두고 싶으면 이 버튼 줄을 숨기는 setter 하나를 더하면 된다.

## 5. 재생 헤드 끌기 중 seek 를 언제 보내나
- options: (a) 움직일 때마다 seekRequested (b) 놓을 때 한 번
- chosen: (b)
- why: 끄는 동안 매번 서버 재생 위치를 옮기면 미디어 연결을 계속 다시 연다. 끄는 동안은 보이는 구간을 고정하고(가운데 맞추기로 화면이 미끄러지지 않게), 그 사이 들어온 setPlayhead 는 놓은 뒤에 반영한다.
- effect: 끄는 중 미리 보기가 필요하면 별도 신호(예: scrubbing)를 더하면 된다.

## 6. 북마크 목록 조회를 RecordingIndexClient 에 넣을지
- options: (a) `/bookmarks` 조회도 넣음 (b) 녹화 구간 · 이벤트(timeline)만
- chosen: (b)
- why: 목표의 RecordingIndexClient 범위는 녹화 구간 · 이벤트다. 북마크는 c8 · c12(bookmark.add · bookmark.list)가 다루고, 서버에 `/bookmarks` 가 아직 없다. 위젯은 setBookmarks 로 받기만 한다.
- effect: 필요하면 같은 판정(classifyProbe)으로 fetchBookmarks 를 더한다. 서버 필요: `GET /api/v1/bookmarks?cameras=&from=&to=`.
