# 결정 기록 — c9 S2 그리드 편집

## 1. 편집 화면을 어디에 띄우나
- options: (a) 주 창 위 덮개(AppBar 아래 전체) (b) 별도 모달 대화 상자 (c) 라이브 작업 공간 페이지를 잠시 바꿔 끼움
- chosen: (a) — `ScreenHost::overlayParent()` 의 자식으로 AppBar(menuWidget) 아래를 모두 덮고, 창 크기가 바뀌면 따라간다.
- why: 캔버스가 AppBar 아래를 통째로 편집 화면으로 그린다. ScreenHost 공개 API(overlayParent)만으로 된다.
- effect: 편집 중에도 AppBar 의 작업 공간 전환은 눌린다(덮개 아래에서 바뀜). 막아야 하면 `GridEditor::open()` 에서 AppBar 를 끄거나 workspaceChanged 에 닫으면 된다.

## 2. 숨김 카메라를 어디에 남기나
- options: (a) 탭 JSON 의 모르는 키 `hidden`(카메라 id 배열) (b) 클라이언트 로컬 설정 (c) 남기지 않고 버림(라이브 프리셋처럼 알림만)
- chosen: (a) `live.tabs[].hidden`. layout.h 가 모르는 탭 키를 보존하므로 서버 · 다른 PC 에 그대로 간다. 빈 칸이 생기면(행열 늘림 · 병합 해제 · 프리셋) 행 우선으로 다시 들어가고, 다 들어가면 키를 지운다.
- why: 설계 문서 "자리가 없으면 탭에 숨김으로 남기고 알림" · 캔버스 "⚠ 숨김 n대". Layout 구조체에는 자리가 없고 layout/ 는 이 카드 범위가 아니다.
- effect: 라이브 화면(c6)은 아직 이 키를 읽지 않는다(라이브 프리셋의 넘친 카메라는 여전히 알림만). 정식 필드로 올리려면 layout.h 의 Tab 에 `hidden` 을 더하고 `GridDraft::hiddenOf` · `applyTo` 만 바꾸면 된다. 서버는 레이아웃 JSON 을 그대로 저장하므로 서버 변경은 필요 없다(확인 필요: 서버가 모르는 키를 버리지 않는지).

## 3. 순환 규칙 "입력 30초 동안 멈춤" · "분리 창도 각자 순환" 저장 자리
- options: (a) `live` 의 모르는 키 `pause_on_input` · `rotate_windows` (b) 고정 표시(끌 수 없음) (c) 화면에서 빼기
- chosen: (a). "이벤트가 오면 멈춤" 은 기존 `rotation.pause_on_event`, "미처리 심각 알람 중엔 재개 안 함" 은 캔버스대로 늘 켜진 비활성 체크.
- why: 캔버스에서 앞의 둘은 바꿀 수 있는 체크다. `rotation` 객체의 모르는 키는 fromJson 이 버리므로 보존되는 `live` 아래에 둔다.
- effect: 라이브의 TabRotation(c6)은 아직 이 두 값을 읽지 않는다 — 읽게 하려면 `layout().extra["live"]` 의 두 키를 보면 된다. 정식 필드로 옮기면 GridDraft 생성자 · applyTo 두 곳만 고친다.

## 4. 적용 = 모델에 바로 넣고 LayoutSync 로 올림, 실패 판정은 시간 초과
- options: (a) `LayoutModel::replace(작업본을 덮은 지금 판)` → `LayoutSync::flush()` → `saved` 오면 닫음, 8초 안에 안 올라가면(dirty 그대로) 실패 줄 + [다시 시도] (b) 화면이 직접 PUT 하고 성공하면 모델에 넣음
- chosen: (a). 409 는 LayoutSync 가 탭 단위로 합쳐 다시 올리므로 `conflictMerged` 를 기억했다가 닫을 때 "다른 PC 에서 먼저 바꿔 탭 단위로 합쳤다" 토스트.
- why: 목표가 "LayoutModel → LayoutSync(PUT /me/layout)". LayoutSync 는 실패 신호가 없어(오프라인이면 조용히 dirty 로 남김) 시간 초과로 판정한다.
- effect: 실패해도 모델 · 로컬 캐시에는 이미 들어가 있어 연결되면 LayoutSync 가 올리고, 그때 `saved` 를 받아 편집 화면이 닫힌다. 실패 상태에서 [취소] 해도 모델의 변경은 남는다(되돌리지 않음). LayoutSync 에 실패 신호가 생기면 `GridEditor::startSave` 의 타이머 대신 그 신호를 쓰면 된다. 시간은 `GridEditor::kSaveTimeoutMs`.

## 5. 작업본을 지금 모델 판에 덮을 때의 범위
- options: (a) 편집한 탭의 이름 · 순환 포함 · 머무는 시간 · 그리드 · hidden + 탭 순서 + 순환 규칙만 덮음 (b) 편집 시작 때 판 전체로 바꿈
- chosen: (a) — 편집하는 동안 다른 탭 · 카메라 드롭 등 다른 곳의 변경은 살린다. 그 사이 새로 생긴 탭은 순서 끝에, 지워진 탭은 되살리지 않는다.
- why: 다른 PC 의 변경(LayoutSync 병합)이 편집 중에 들어올 수 있다.
- effect: `GridDraft::applyTo` 한 곳.

## 6. 병합 시 왼쪽 위가 빈 칸일 때
- options: (a) 합친 칸도 빈 칸 — 옮기는 카메라가 행 우선으로 빈 칸(합친 칸 포함)에 들어감 (b) 첫 카메라를 합친 칸에
- chosen: (a) `grid_engine::mergeKeeping`. 보통은 합친 칸이 가장 앞 빈 칸이라 (b) 와 같아진다.
- why: 규칙 문장("왼쪽 위 칸의 카메라 유지 · 나머지는 빈 칸으로 이동")을 그대로 따른다.
- effect: `mergeKeeping` 한 곳.

## 7. 칸 선택 끌기의 뜻
- options: (a) 누른 칸과 지금 칸을 감싸는 사각형을 누르기 전 선택에 더함 (b) 선택을 그 사각형으로 바꿈
- chosen: (a). 그냥 누르기(끌지 않음)는 그 칸을 넣거나 뺀다. 키보드는 칸에 포커스 후 Space.
- why: 캔버스는 누르기만 토글이고 끌기 동작은 정하지 않았다. 더하기가 누르기 토글과 섞어 쓰기 편하다.
- effect: `GridCanvas::cellMoved`.
