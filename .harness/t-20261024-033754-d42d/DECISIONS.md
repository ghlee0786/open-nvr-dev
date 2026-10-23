# DECISIONS — c7 레이아웃 모델 · 그리드 엔진 · DnD MIME · 서버 동기화

## 1. 크기 바꾸기(setGridSize)에서 카메라를 어떻게 남기나
- options: (a) 칸 모양을 새로 만들고 카메라를 행 우선 순서로 다시 채움 · (b) 범위 안 카메라는 제자리, 밖 카메라만 빈 칸으로 옮김
- chosen: (a) + 새 범위 안에 다 들어가는 병합 칸은 남김(디자인 S2-02 "줄이면 범위 밖 병합은 해제")
- why: 목표 문구 "카메라를 행 우선 순서로 보존" 과 디자인 S1-03 "카메라는 순서대로 다시 채움, 넘치는 카메라는 … 알림" 을 그대로 따른다. 프리셋 적용도 같은 refill 을 쓴다.
- effect: 2×2 → 3×3 이면 (1,0) 카메라가 (0,2) 로 간다. 바꾸려면 `grid_engine.cpp` 의 `resize` 만 고치면 된다(시험 `GridEngine.ResizeKeepsRowMajorOrder`).

## 2. 409 병합에서 "한쪽은 지웠고 다른 쪽은 바꾼" 탭
- options: (a) 로컬 우선 규칙을 그대로(로컬이 지웠으면 지움) · (b) 바꾼 쪽을 살림
- chosen: (b) — 살리고 conflictMerged 에 그 탭 id 를 넣는다
- why: 목표는 "한쪽에서 지웠고 다른 쪽이 안 바꿨으면 지움" 만 정하고 지움 대 바꿈은 정하지 않았다. 데이터를 잃지 않는 쪽이 되돌리기 쉽다(사용자가 다시 지우면 된다).
- effect: `layout_merge.cpp` 의 `pick` 마지막 줄(`return l ? l : s;`)을 `return l;` 로 바꾸면 (a).

## 3. 탭 밖 섹션의 "키 단위" 병합 깊이
- options: (a) 섹션(rotation · playback · tree · shortcuts · windows) 통째로 한 키 · (b) 섹션이 객체이면 그 안의 키마다
- chosen: (b) 한 단계 — 셋이 모두 객체이면 안의 키마다, 아니면 통째로. windows 는 배열이라 통째로. active_tab · 모르는 최상위 키도 같은 규칙.
- why: 단축키 하나 · 트리 펼침 상태처럼 서로 다른 키를 두 PC 가 바꾼 경우를 잃지 않는다. 탭 밖 충돌은 conflictMerged 에 넣지 않는다(신호가 "탭" 목록이므로).
- effect: `layout_merge.cpp` 의 `mergeValue`.

## 4. 계약 밖에 더한 LayoutModel 함수
- options: (a) 계약 함수만 · (b) 필요한 최소 함수를 더함
- chosen: (b) `setVersion(int64_t)`(신호 없음) · `dropCameras(tab,r,c,QStringList)` · `dropTile(tab,…,swap)`
- why: 목표가 "200 → 모델 version 갱신(모델의 내용은 덮지 않음)" 을 요구하는데 replace() 는 replaced() 로 화면 전체를 다시 그리게 한다 → 판 번호만 고치는 함수가 필요. 드롭 규칙은 그리드 엔진에 있지만 GridView(c10)가 모델을 통해 쓸 수 있어야 한다.
- effect: 더하기만 했으므로 다른 카드에 영향 없음.

## 5. MIME 함수의 모양
- options: (a) QByteArray 를 만들고 읽음 · (b) QMimeData* 를 만들고 const QMimeData* 에서 읽음
- chosen: (b)
- why: QDrag::setMimeData · dropEvent->mimeData() 에 바로 쓰이고, 형식 이름을 부르는 쪽이 틀릴 일이 없다.
- effect: `layout/mime.h`. 바이트가 필요하면 `mime->data(kCameraMimeType)`.

## 6. 409 가 계속 되풀이될 때
- chosen: 연속 3번 넘게 409 면 멈추고 dirty 로 남긴다(다음 변경 · 재접속 · flush 때 다시). Error(서버 오류)도 dirty 로 남기고 자동 재시도는 하지 않는다.
- why: 다른 PC 가 쉬지 않고 저장하거나 서버가 잘못돼도 put 이 끝없이 돌지 않게. 목표가 재시도 주기를 정하지 않았다.
- effect: `layout_sync.cpp` 의 `kMaxConflictsInRow`.

## 7. 모르는 키 보존 범위
- chosen: 최상위 · live · 탭 · grid 의 모르는 키를 보존(Layout.extra["live"] · Tab.extra["grid"] 에 넣었다 다시 씀). 칸(cell) 안의 모르는 키와 rotation 안의 모르는 키는 보존하지 않는다.
- why: 계약의 struct 에 extra 가 Layout · Tab 에만 있다. live 와 grid 는 펼쳐 담으므로 그 안의 모르는 키를 extra 아래 같은 이름의 객체로 둔다. 칸은 정규화 때 새로 만들어지는 일이 많아 보존 의미가 약하다.
- effect: `layout.cpp` 의 `fromJson` · `tabFromJson`.
