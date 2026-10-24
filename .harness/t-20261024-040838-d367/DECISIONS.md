# DECISIONS — c8 동작 · 단축키 · 명령 팔레트

## 1. 켜진 비전역 범위끼리 같은 키(예: 그리드 Ctrl+1 · PTZ 프리셋 Ctrl+1)일 때 누가 키를 갖나
- options: (a) Scope 열거 순서가 뒤인(더 좁은 상황) 범위가 갖고 앞쪽은 단축키를 뗀다 (b) 앞쪽이 갖는다 (c) 둘 다 비활성
- chosen: (a) — 우선순위 Alarm > Ptz > Playback > Live > Grid. 진 쪽은 setEnabled(true) 그대로 두고 QAction 단축키만 비운다(key() 는 그대로).
- why: PTZ 조작 중이면 Ctrl+1 은 프리셋이 맞다. 동작 자체는 팔레트 · 메뉴로 여전히 실행할 수 있어야 한다.
- effect: `ActionRegistry::applyState` 의 `other > e.def.scope` 비교 한 곳. 우선순위를 바꾸려면 그 비교나 Scope 순서를 바꾼다.

## 2. 범위 밖 동작을 어떻게 끄나 · 처음 켜진 범위
- options: (a) setEnabled(false)만(키는 메뉴 표시용으로 남김) (b) 단축키도 뗌
- chosen: (a). 처음 활성 범위는 비어 있다(Global 은 늘 켜짐) — 조립(c11)이 작업 공간 · 선택 상태에 따라 setActiveScopes 를 부른다.
- why: QShortcutMap 은 꺼진 항목을 매칭에서 건너뛰므로 모호한 단축키가 생기지 않고, 메뉴에 키 힌트가 남는다.
- effect: 처음부터 그리드 범위를 켜려면 c11 이 `setActiveScopes({Scope::Grid})` 를 부른다.

## 3. applyUserOverrides 의 의미(합치기 vs 바꾸기) · 충돌 판정 시점
- options: (a) 지금 덮어쓰기를 모두 버리고 받은 목록으로 바꿈 (b) 기존에 덧붙임 / 충돌: (가) 하나씩 넣으며 판정 (나) 모두 넣은 최종 키로 판정
- chosen: (a) + (나). 충돌한 덮어쓰기는 기본 키로 되돌리고 무시 목록에 넣으며, 되돌린 기본 키가 또 충돌하면 바뀌지 않을 때까지 되풀이.
- why: layout.shortcuts 는 서버 판 전체이므로 왕복(userOverrides ↔ applyUserOverrides)이 같아야 한다. 하나씩 넣으면 두 동작의 키 맞바꾸기가 중간 상태에서 충돌로 걸린다.
- effect: 기본 키와 같은 덮어쓰기는 저장하지 않는다(userOverrides 에 안 나옴).

## 4. PaletteItem 에 계약 밖 필드 추가
- options: (a) `bool enabled = true; int boost = 0;` 를 끝에 더함 (b) search 는 그대로 두고 팔레트가 따로 다시 정렬
- chosen: (a). `kind` 에도 기본값(Action)을 줬다.
- why: "비활성은 뒤로 · 최근 가산" 을 공개 함수 search 가 그대로 시험 가능하게 하려면 항목에 정보가 있어야 한다. 끝에 기본값으로 더해 계약의 `{kind, id, title, subtitle, key_hint}` 집합 초기화는 그대로 된다.
- effect: 다른 카드(c11)는 두 필드를 몰라도 된다.

## 5. 검색 점수 · 대상
- options: 제목만 / 제목 + 부제 + id
- chosen: 제목에 대해 부분 문자열(3000 − 위치) > 단어 시작(2000, 예 "전화" → "전체 화면") > 퍼지(1000 − 간격), 제목에 맞지 않고 부제에 부분 문자열로 맞으면 500. id 는 검색하지 않는다. 한글 초성 자모는 그 음절과 같은 글자로 본다(섞어 쓰기 '정ㅁ' 도 됨). 최근 가산은 90, 80, … 10(단계를 넘지 않음).
- why: 화면에 보이는 한국어 제목이 기준이어야 결과가 예측 가능하다. 단계 간격 1000 으로 가산이 단계 순서를 깨지 않는다.
- effect: `command_palette.cpp` 의 `score()` · 상수 4개.

## 6. 최근 실행 · 자주 쓰는 동작 저장
- options: (a) 메모리에만 (b) client.ini 에 저장
- chosen: (a) 최근 9개를 메모리에. 빈 입력은 최근 항목 → 고정 목록(작업 공간 4개 · 트리 검색 · 전체 화면 · 도움말 · 테마 · 잠금).
- why: 요청에 저장 요구가 없다. 고정 목록이면 첫 실행부터 쓸모 있다.
- effect: 저장하려면 `recent_` 를 QSettings 로 읽고 쓰면 된다.

## 7. Ctrl+K 연결
- options: (a) 팔레트가 만들 때 app.palette 의 triggered 에 popup 을 잇는다 (b) c11 이 잇는다
- chosen: (a) — 만들 때 동작이 있을 때만(registerDefaults 뒤에 만들어야 한다). c11 이 따로 이어도 popup 은 두 번 불려도 같다.
- why: Ctrl+K = 팔레트는 이 카드의 계약. 조립 코드를 줄인다.
- effect: 팔레트는 app.palette 자신을 목록에 넣지 않는다.
