# 결정 기록 — c2 테마 토큰 · 메인 창 셸 · AppBar · HelpButton

## 1. main 판 디자인 문서에 'AppBar' · 'Help' 절이 없음
- options: 멈추고 BLOCKED / 카드 목표 · 계약 4·5 문구와 디자인 문서 '공통 규칙'으로 맞춤
- chosen: 카드 목표 · 계약 문구 + 공통 규칙(색만으로 구분하지 않기 — ▲/● 글자 병기, 작업 공간 이름)으로 구현
- why: `git show main:docs/designs/2026-10-23-nvr-클라이언트-와이어프레임-및-스토리보드.md` 에 AppBar · Help 절이 아직 없다(와이어프레임 재작업 중). 카드 목표에 필요한 요소가 모두 적혀 있다.
- effect: 문서에 절이 생기면 app_bar.cpp · help_button.cpp 의 배치 · 문구만 고치면 된다(공개 API 는 계약 그대로).

## 2. client.ini 에서 테마를 다시 읽는 공개 함수 `ThemeManager::restore()` 를 더함(계약 밖)
- options: instance() 첫 생성 때만 복원(시험 불가) / 공개 생성자 / `restore()` 공개
- chosen: `restore()` 공개 — instance() 첫 생성 때도 이것을 부른다
- why: 싱글턴은 프로세스에 하나라 '다음 실행 때 복원'을 같은 프로세스 시험에서 확인하려면 다시 읽는 입구가 필요하다. 계약의 다른 시그니처는 바꾸지 않는다.
- effect: 저장 값이 없거나 모르는 값이면 다크. 없애려면 생성자 안으로 다시 넣고 시험을 바꾼다.

## 3. 같은 테마로 setTheme 할 때
- options: 다시 적용하고 신호 / 아무것도 하지 않음
- chosen: 아무것도 하지 않음(themeChanged 안 나옴)
- why: "setTheme 뒤 themeChanged 가 한 번" — 바뀔 때만 한 번이 받는 쪽(다시 칠하기)에 맞다. 처음 적용은 instance() 생성 때 restore() 가 한다.
- effect: theme.cpp setTheme 첫 줄.

## 4. 리소스 배지 색을 칠하는 방법
- options: 앱 QSS 에 `[level="warn"]` 속성 선택자 + 다시 polish / 배지마다 `color:` 스타일시트를 ThemeManager::color 로 넣음
- chosen: 배지마다 `color: <토큰 색>` (위험 rec · 주의 ev · 측정 불가 tx4 · 보통 tx2), themeChanged 에 다시 칠함
- why: 색이 토큰에서 오고(하드코딩 없음) 시험에서 결정적으로 확인된다. 속성 선택자는 polish 시점에 따라 팔레트 반영이 달라 시험이 불안정하다.
- effect: `badgeColorToken()` 한 곳에서 바꾼다.

## 5. 배지 퍼센트 표시 — 반올림 대신 버림
- options: 반올림(69.6 → "70%") / 버림(69.6 → "69%")
- chosen: 버림
- why: 반올림하면 "70%" 인데 levelOf 는 Normal 이라 ▲ 가 없는 어긋난 표시가 생긴다.
- effect: `badgeText()` 한 줄.

## 6. 오른쪽 도크 제목
- options: 계약에 제목 없음 → "이벤트" / "패널" / 빈 제목
- chosen: "이벤트"(S1-14 실시간 이벤트 패널이 오른쪽)
- why: 화면 세부(S0–S23)는 2차라 내용이 없지만 제목 없는 도크는 접기 · 떼기 손잡이가 비어 보인다.
- effect: 조립(c11)이 `rightDock()->setWindowTitle()` 로 바꿀 수 있다.
