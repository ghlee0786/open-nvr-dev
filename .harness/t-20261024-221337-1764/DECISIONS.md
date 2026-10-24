# 결정 기록 — c4 S1-08 카메라 트리

## 1. 트리를 항목 뷰(QTreeView)로 할지, 행 위젯으로 할지
- options: (a) QTreeView + 모델 + 델리게이트 (b) 행마다 직접 그리는 작은 위젯(QScrollArea 안 세로 목록)
- chosen: (b)
- why: E2E 드라이버는 objectName 으로 찾은 **위젯**의 가운데를 누르고 끈다(`drag from/to`). 항목 뷰의 항목은 위젯이 아니어서 "이 카메라를 그리드로 끌기" 시나리오를 만들 수 없다. 행 위젯이면 `S1-08-row-<표시 순서>` 와 속성(kind · key · label · status · tag)으로 바로 찾고 확인할 수 있다.
- effect: 카메라 수천 대에서는 행 위젯 수만큼 비용이 든다(수백 대는 문제없음). 나중에 가상화가 필요하면 `CameraTree::rebuild` 만 바꾸면 된다 — 행 계산(`tree_model.h` 의 `buildRows`)은 순수 함수라 그대로 쓴다.

## 2. 처음 상태(연결 · 녹화)를 어디서 얻나
- options: (a) SSE 만 (b) 목록 응답의 `camera_state` · `recording_state` 가 있으면 그것으로 시작하고 SSE 로 덮어씀
- chosen: (b)
- why: PRD 는 `GET /cameras` 에 `recording_state` 를 싣는다고 하지만 지금 서버(`cameraOut`)는 싣지 않는다. 있으면 쓰고 없으면 "모름"(회색 점) — 가짜 값을 만들지 않는다.
- effect: 서버가 필드를 넣으면 바로 반영된다. **서버 필요: `GET /api/v1/cameras` 각 항목에 `camera_state`(online · offline · auth_failed · unsupported) · `recording_state`(recording · not_recording · gap)**. 그 전에는 SSE 를 받기 전까지 점이 회색이다.

## 3. "⚑ 이벤트 n" 은 언제 풀리나
- options: (a) 세션 내내 유지 (b) 마지막 이벤트 뒤 일정 시간 (c) 사용자가 확인할 때까지
- chosen: (b) 5분(`CameraTree::kEventHoldMs`), 30초마다 정리
- why: 확인(ack)은 이벤트 패널 쪽 일이고 트리에는 그 신호가 없다. 시간으로 푸는 것이 가장 단순하고 바꾸기 쉽다.
- effect: 상수 하나로 바꾼다.

## 4. 오른쪽 클릭 의도의 처음 시각
- options: 재생 at_us = 지금 / 지금 − 30초 / 마지막 이벤트, 다운로드 구간 = 최근 1시간 / 오늘
- chosen: 재생 `at_us = 지금 − 30초`, 다운로드 `start_us = 지금 − 1시간 · end_us = 지금`
- why: 라이브에서 "방금 본 것" 을 다시 보는 흐름. 받는 화면(재생 · 다운로드)이 구간을 바꿀 수 있다.
- effect: `CameraTree::contextMenu` 의 두 값만 바꾼다. 권한(PLAYBACK · EXPORT)이 없는 카메라는 빼고, 남는 게 없으면 항목을 끈다. 폴더에서는 진단을 끈다(진단은 카메라 하나).

## 5. 그룹 모드에서 그룹에 없는 카메라
- options: (a) 보이지 않음 (b) "그룹 없음" 폴더
- chosen: (a)
- why: 그룹은 사용자가 만든 묶음이라 빠진 카메라는 그 보기의 대상이 아니다(캔버스에도 없음). 지역 모드는 모든 카메라가 어딘가에 속해야 하므로 "지역 없음" 폴더를 둔다.
- effect: `buildRows` 의 Group 갈래에 폴더 하나를 더하면 바뀐다.

## 6. 드롭 결과를 E2E 에서 확인하는 방법
- options: (a) 타일 objectName 으로 카메라 확인 (b) 끌기 성공 + 화면 grab 으로만
- chosen: (b)
- why: 타일(gridview)에는 지금 objectName 이 없고 gridview 는 이 카드의 쓰기 범위 밖이다. 놓은 뒤 칸 채우기 규칙은 offscreen 시험(`FolderDragFillsGridFromEmptyCells` — 트리가 만든 MIME 을 실제 GridView 에 놓아 빈 칸부터 채워지는지)으로 확인한다.
- effect: **바꿀 곳(다른 카드): `gridview/tile_widget` 에 objectName(예 `S1-10-r<r>c<c>`)과 속성 `camera` 를 두면** 시나리오 `s1-tree-drag.json` 에 `state … expect {camera}` 단계를 더할 수 있다.

## 7. 트리 보기 상태(모드 · 접힘)를 레이아웃(`layout.tree`)에 저장할지
- options: (a) 저장 (b) 저장 안 함(실행 동안만)
- chosen: (b)
- why: 카드 명세에 없고, 레이아웃 저장은 다른 PC 와 같이 쓰는 값이라 형식을 정하는 일이 따로 필요하다.
- effect: 나중에 `LayoutModel::setTree` 로 `{mode, collapsed}` 를 쓰고 `replaced` 에 읽으면 된다.

## 8. 되돌려진 첫 시도를 다시 쓰나, 새로 만드나
- options: (a) 첫 시도(237ce2d)의 파일을 그대로 되살린다 (b) 새로 만든다
- chosen: (a)
- why: 통합 검사의 실패 1건은 `onvif_sim_tests`(고정 포트를 쓰는 ONVIF 시뮬레이터 시험)이고 카메라 트리와 관계가 없다. 첫 시도는 단독 검사 678/678 · E2E 두 시나리오를 통과했다.
- effect: 코드 변경 없음. `onvif_sim_tests` 가 다시 흔들리면 그 시험(tools/onvif-sim)의 포트 충돌을 따로 다뤄야 한다 — 이 카드의 쓰기 범위 밖.
