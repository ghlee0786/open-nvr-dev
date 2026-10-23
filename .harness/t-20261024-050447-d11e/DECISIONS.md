# 결정 기록 — c10 카메라 타일 · 그리드 뷰(계약 13)

## 1. 계약에 모양이 없는 `CameraLabel` 의 필드
- options: (a) 이름 · 지역 경로만 (b) 이름 · 지역 경로 · 볼 권한(can_view)
- chosen: (b) `struct CameraLabel { QString name, area_path; bool can_view = true; }`
- why: 목표가 "칸에 카메라가 있고 권한이 있으면 open" · "T6 권한 없음(영상 요청 안 함)"을 요구하는데, 계약 13 의 GridView 에는 권한을 넣을 다른 통로가 없다. setCameraInfo 가 카메라마다 부르는 함수라 권한도 같이 싣는 것이 가장 작다.
- effect: 조립(c11)이 `setCameraInfo` 에서 `nvr::perm::LIVE` 를 보고 can_view 를 채운다. 이름이 비어 있으면 카메라 id 를 보인다. 서버가 열기를 거절하면 소스가 `LiveStatus::Conn::Forbidden` 을 넣어도 같은 T6 이 된다.

## 2. LiveHandle 소유권 · close 뒤 정리
- options: (a) 소스가 지운다 (b) GridView 가 close 뒤 deleteLater (c) owner(타일)가 사라질 때까지 둔다
- chosen: (b) — GridView 가 `QPointer` 로 감싸 close 를 부르고, 아직 살아 있으면 deleteLater. 소스가 close 안에서 직접 지워도 안전하다.
- why: 계약은 open 이 owner 를 받는다는 것만 정한다. 어느 쪽 구현이든 이중 해제 없이 동작하게 하는 것이 바꾸기 쉽다.
- effect: `gridview/live_source.h` 주석에 적었다. 파이프라인은 LiveHandle 이 자식으로 만든다(`LiveHandle(QObject* parent)`).

## 3. 카메라 여러 개 드롭 순서("여러 개면 빈 칸부터 차례로")
- options: (a) grid_engine `dropCameras`(놓은 칸부터 행 우선으로 덮어쓰기) (b) 놓은 칸에 첫 카메라, 나머지는 그 뒤의 빈 칸에 행 우선 · 끝에 닿으면 앞으로 돈다 (c) 그리드 전체의 빈 칸에 처음부터
- chosen: (b), 칸마다 `LayoutModel::setCellCamera`
- why: 목표 문구(setCellCamera · 빈 칸부터)와 S1-08("폴더를 끌면 빈 칸부터 차례로 채움"), T9(놓은 칸은 바꾸기)를 함께 만족한다. 기존 카메라를 덮지 않는다.
- effect: 자리가 모자라 남은 카메라는 버린다(알림 없음). 바꾸려면 `GridView::dropCameras` 한 곳.

## 4. 스트림을 여는 시점
- options: (a) 만들자마자(기본 크기 640×480 기준) (b) 뷰가 보인 뒤 실제 칸 크기로
- chosen: (b) — `isVisible()` 이 참일 때만 열고 showEvent · resizeEvent 배치 때 연다.
- why: 보이기 전 크기로 단계를 받으면 곧바로 다시 요청(resize)하게 된다(R20.1 낭비).
- effect: 숨긴 페이지의 GridView 는 보일 때 연다. 이미 연 뒤 숨겨도 닫지는 않는다.

## 5. 히스테리시스 기준 · 최대화 중 다른 타일
- options: 높이만 / 너비 · 높이 모두, 최대화 때 숨은 타일 연결 유지 / 닫기
- chosen: `needsRestep` 은 높이만 본다(줄면 바로, 커지면 20% 초과일 때). 최대화 중 숨은 타일은 연결을 그대로 두고 크기 재요청만 건너뛴다.
- why: 서버가 `tile_px.h` 로 단계를 고른다(R20.1). 복원(Esc)할 때 다시 연결하는 지연이 없게.
- effect: 디코딩 부하를 줄이려면 나중에 숨은 타일을 close 하도록 `layoutTiles` 에서 바꾼다.

## 6. 화면 시각 표기 시간대
- options: 시스템 시간대 / 서버 표준시 설정 / 고정 Asia/Seoul
- chosen: Asia/Seoul 고정(없으면 UTC) — 디자인 공통 규칙의 기본값.
- why: 서버 표준시 설정을 읽는 통로가 아직 없다.
- effect: `tile_widget.cpp` 의 `formatTs` 한 곳을 설정 값으로 바꾸면 된다.

## 7. 영상 위 색
- options: 지금 테마 토큰 / 다크 토큰 고정
- chosen: 카메라가 있는 칸(영상 위 글 · 배지 · 테두리)은 `themeColor(Theme::Dark, …)` 고정, 빈 칸 · 칸 사이 간격은 지금 테마(`ThemeManager::color`).
- why: 디자인 "영상 위 글자 · 배지 · 테두리는 두 테마 모두 어두운 고정색", VideoWidget 도 vid 를 다크 값으로 쓴다.
- effect: 테마 전환 때 빈 칸 · 간격만 색이 바뀌고(다시 칠함), 영상 칸 덧그림은 그대로다.
