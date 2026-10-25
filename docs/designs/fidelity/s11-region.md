# S11 지역 · 그룹 — 와이어프레임 대조표

- 캔버스: `docs/designs/wireframes/RegionGroup.dc.html`(canvas.json 메모 `n_s11`)
- 설계 표: `docs/designs/2026-10-23-nvr-클라이언트-와이어프레임-및-스토리보드.md` S11-01 ~ S11-05 · 공통 규칙
- 구현: `apps/nvr-client/src/screens/region_group/`(objectName `S11`, 설정 페이지 `region_group`)
- 시험: `apps/nvr-client/tests/screens_region_group/`(`region_group_page_test.cpp` 핸들러 · `region_group_fidelity_test.cpp` 화면 찍기)
- E2E 시나리오: `apps/nvr-client/e2e/scenarios/s11-region-group.json`(SB1 3/5 단계, 헤디드 — 이 카드에서는 돌리지 않음)

## 비교 이미지 만드는 법

```powershell
$env:NVR_S11_SHOT_DIR = "<폴더>"   # 없으면 찍기만 확인
ctest --test-dir build/check -C Release -R RegionGroupFidelity --output-on-failure
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e-compare.ps1 -Board S11 -Client <폴더>/s11-base.png
```

`s11-base.png`(기본 · 정문 선택 · 마법사 3/5) · `s11-move.png`(이동 확인) · `s11-delete.png`(삭제 확인) · `s11-savefail.png`(저장 실패 띠).
offscreen 은 시스템 글꼴을 찾지 않아 시험이 `%WINDIR%/Fonts` 의 맑은 고딕 등을 그 프로세스에만 싣는다. 그래도 ✓ ✕ ⚠ 기호는 offscreen 에서 네모로 나온다(실제 Windows 창에서는 글꼴 대체로 보인다).

## 요소 대조

| 요소 ID | 캔버스 | 구현(objectName) | 전(2026-10-25 처음) | 후 |
|---|---|---|---|---|
| S11 머리 | 제목 · ? · "카메라 추가 3/5" · "✓ 저장됨 14:31" · [이전] [다음: 녹화 설정] | `S11-title` · `S11-help` · `S11-wizard` · `S11-status` · `S11-prev` · `S11-next` | ? 가 오른쪽 끝 · 저장 상태가 칩 · 마법사 표시 없음 | ? 를 제목 뒤로 · 저장 상태는 기호 + 글자(12 · 600 · 토큰 색) · 마법사 3/5 로 열리면(`region_group.wizard`) 칩 · [이전] · [다음] |
| 상태 미리보기 | 기본 · 이동 확인 · 삭제 확인 · 저장 실패 | — | — | 캔버스 전용 장치(앱에 두지 않음). 각 상태는 실제 동작으로 보인다 |
| 저장 실패 띠 | ✕ 저장 실패 · 무엇 → 어디 · 원인 · 시각 · ? · [다시 시도] [변경 버리기] | `S11-failed` · `S11-failed-what` · `S11-failed-text` · `S11-retry` · `S11-discard` | 같음(버튼 28) | 버튼 작게(24) · ? 안내를 캔버스 문장으로(전환 뒤 자동 재전송 포함) |
| S11-01 지역 트리 | [유형 배지] 이름 · 하위 포함 수 · 고른 행 왼쪽 2px 강조 · [+ 하위 지역] | `S11-01` · `S11-01-tree` · `S11-01-add` | 배지 없음 · 막대 없음 | 배지(사이트 pu · 건물 ac · 층 okt · 구역 evt · 호실 tx2 · 카메라 tx3, 글자 + 테두리 ln3) — 서버가 `type` 을 줄 때만 · 고른 행 2px `--ac` 막대 · 수 11px tx4 |
| S11-02 그룹 | ▾ 이름 · 설명 · 수 / 카메라 · 지역 경로 · [+ 그룹] | `S11-02` · `S11-02-tree` · `S11-02-add` | 설명 · 경로 없음 | 그룹 `description` 을 "· 정문 감시" 로, 카메라 뒤에 "· 정문 › 101호"(tx4). 아래 [카메라 배정…] [그룹 삭제] 는 끌기의 키보드 대안(WCAG 2.5.7)으로 남김 |
| S11-03 미배치 | 수(evt) · 카드(이름 · IP 고정폭 11) · 제안 칩 + [제안대로] · "✕ 조사 실패 · 배치만"(rect) | `S11-03` · `S11-03-count` · `S11-03-list` · `S11-03-assign` | 행 목록 · IP 는 오른쪽 열 · 제안 없음 | 카드 그리기(고르면 `--ac` 테두리 + `--sel`) · 제안 칩 + [제안대로](좁으면 칩 말줄임) · Enter = 제안대로 · [고른 지역에 배치…] 는 키보드 대안 |
| S11-04 지역 상세 | [유형] 이름(16) · 경로 · ? · [지역 삭제] · 이름 · 유형 · 카메라 · 평면도 · 권한 규칙 "3개 · 보기" · 이 지역의 카메라(● 이름 · 어디 · [다른 지역으로]) | `S11-04-badge` · `S11-04-title` · `S11-04-path` · `S11-05` · `S11-04-edit` · `S11-04-type` · `S11-04-count` · `S11-04-map` · `S11-04-rules` · `S11-04-rules-open` · `S11-04-move-n` | 배지 없음 · 유형 늘 꺼짐 · 평면도 고정 "서버 준비 중" · 보기 = 고스트 버튼 · 상태 점 없음 | 배지 · 유형 고르기(PUT `type`) · 평면도 `map_name`(없으면 "없음", 필드가 없으면 서버 준비 중) · "3개 ·" + 링크 [보기] · 상태 점(서버 `state` 가 있을 때만, 툴팁 · 접근 설명에 글자) · [다른 지역으로] 작게(24) |
| S11-04 이동 확인 | 카메라 이동 · ? · ✕ / 이름 · 옛 경로 → 새 지역 / − 볼 수 없게 됨 n(bb/bl) · + 새로 볼 수 있음 n(okb/ok) · = 그대로 n명 / [취소] [옮기기] | `S11-04-dialog` · `S11-04-dialog-close` · `S11-04-target-name` · `S11-04-target` · `S11-04-lose` · `S11-04-gain` · `S11-04-same` · `S11-04-impact` · `S11-04-dialog-cancel` · `S11-04-dialog-ok` | 늘 "서버 준비 중" 카드 · ✕ 없음 · 옮길 곳 늘 목록 | `GET /cameras/{id}/access-preview?region_id=` 로 − · + · = 상자(사람 · 역할 · 규칙). 서버에 없으면(404 · 405 · 501) 서버 준비 중 카드, 오류면 원인. 끌어 놓은 경우 옮길 곳은 굵은 이름, [다른 지역으로]는 목록(지금 지역에서 시작) · 너비 480 · 머리 아래 선 · 바닥 위 선 |
| S11-05 지역 삭제 | 지역 삭제 · 이름 · ? · ✕ / 안에 있는 것 · 옮길 곳 · 권한 규칙 ⚠ · 볼 수 있는 사람 − n · + n · 평면도 / "되돌릴 수 없음을 확인했습니다" 체크 / [취소] [옮기고 삭제](체크 전 꺼짐 + "확인란을 먼저 체크하세요") | `S11-05-dialog` · `S11-05-title` · `S11-05-close` · `S11-05-inside` · `S11-05-target` · `S11-05-rules` · `S11-05-lose` · `S11-05-gain` · `S11-05-map` · `S11-05-ok` · `S11-05-cancel` · `S11-05-execute` | 공용 DangerConfirm(대상 이름 입력 · 한 덩어리 글) | 캔버스대로 칸 표 + 체크(S11-05 표 "되돌릴 수 없음 체크")로 바꿈 · `GET /regions/{id}/access-preview` 로 − · + · 기본 버튼 = 취소 · 실행 버튼은 위험 모양(디자인 시스템 11절 — 캔버스는 주 버튼) |

## 핸들러 대조(DCLogic)

| 핸들러 | 캔버스 상태 전환 | 구현 | 시험 | 구현 여부 |
|---|---|---|---|---|
| `setTheme` | theme 전환 | AppBar(공용) | — | 공용 |
| `views[].pick` | view = base/move/delete/savefail | 캔버스 전용 미리보기 — 실제 동작으로 같은 상태 | Fidelity 찍기 4장 | 해당 없음 |
| `region[n].pick` | 지역이면 sel = id(카메라 행은 무시) → 상세 갱신 | `currentItemChanged` → `selectRegion` | `PickRegionShowsTypeBadgeAndSavesType` | ✓ |
| `detailCams[].move` | view = move | [다른 지역으로] → `askMoveCamera(id, "")` | `MoveDialogShowsAccessChangeAndClosesWithoutWrite` | ✓ |
| `acceptAxis` | axis = false(카드 빠짐 · 미배치 4→3 · 외곽 · 후문 수 +1) | [제안대로] · Enter → `acceptSuggestion` → PUT `/cameras/{id}` `{region_id}` | `AcceptSuggestionMovesUnassignedCamera` | ✓ |
| `retrySave`(다시 시도) | view = base | `retry` — 남은 요청부터 다시 | `SaveFailureKeepsChangeUntilRetryOrDiscard` | ✓ |
| `retrySave`(변경 버리기) | view = base | `discard` — 남은 요청 버리고 다시 받기 | 같음 | ✓ |
| `openDelete` | view = delete, delOk = false | [지역 삭제] · Delete → `askDeleteRegion` | `DeleteRegionNeedsCheckAndMovesContentsFirst` · `DeleteDialogShowsPeopleChangeAndCloses` | ✓ |
| `closeDialog` | view = base | ✕ · [취소] · Esc = reject(보내지 않음) | 두 창 모두 ✕ · 취소 후 쓰기 0 | ✓ |
| `confirmMove` | view = base | [옮기기] → PUT `/cameras/{id}` | `MoveCameraAsksAndSendsOnePut` · `MoveDialog…` | ✓ |
| `confirmDelete` | view = base, sel = 상위 | [옮기고 삭제] → 하위 지역 옮기기 → 카메라 옮기기 → DELETE, 상위 지역 고름 | `DeleteRegionNeedsCheck…` | ✓ |
| `toggleDelOk` | delOk 토글, 꺼진 버튼 툴팁 | 체크 ↔ 실행 버튼 켜짐 · 툴팁 | `DeleteRegionNeedsCheck…` | ✓ |
| (+ 하위 지역 · + 그룹) | 캔버스 핸들러 없음 | POST 후 새 항목 고르고 이름 칸 | `AddRegionUnderSelectedAndRename` · `GroupsAddAssignReorderAndDelete` | ✓ |
| (이전 · 다음: 녹화 설정) | 링크(Probe · CameraSettings) | settings.open discovery · camera, 마법사 표시 끔 | `WizardStepShowsNavigation` · `RegionGroupInstall` | ✓ |

## 2차 맞춤(2026-10-26, 재부팅 뒤 재개)

| 항목 | 캔버스 | 구현 | 시험 | 구현 여부 |
|---|---|---|---|---|
| 끄는 중 · 여기 놓기 | 끄는 행 흐림 + "끄는 중" 태그 · 놓을 행 `--acb` 바탕 + 점선 + "여기 놓기" | DropTree `startDrag` 가 끄는 행을 두고 델리게이트가 흐림 + 태그(카드는 아랫줄 "· 끄는 중"), `dragMoveEvent` 가 놓을 행에 바탕 · 점선 · 태그, 앞 · 뒤는 2px 줄. 다시 그려도 엉뚱한 행을 가리키지 않게 `QPersistentModelIndex` | `DragTagsMarkSourceAndDropTarget` | ✓ |
| 그룹 안 그룹(1단계) | Group 아래 하위 그룹 | 서버 그룹 JSON 에 `parent_id` 가 있으면 그룹 가운데에 놓아 넣기(PUT `parent_id`) · 2단계 금지 · 그룹 삭제 시 하위는 최상위로 | `NestedGroupsOneLevel` · `GroupNestingNeedsServerField` | ✓(서버 필드 있을 때) |
| 미배치 제안 칩 | 칩 + [제안대로] 한 줄 | 좁은 열에서는 칩 아래 줄로 [제안대로] | `SuggestionWrapsInNarrowColumn` | ✓ |
| 미배치 순서 | 새로 등록한 것이 위 | 서버 목록 순서(`server_order_`) | `AcceptSuggestion…` | ✓ |
| 이 지역의 카메라 줄 | ● 이름 · 어디 · [다른 지역으로] | 좁은 열(설정 목록 · 도크 옆 약 340px)에서 이름 · 어디가 말줄임(…)으로 줄고 전체는 툴팁 — [다른 지역으로] 가 잘리지 않고 가로 막대 없음 | `DetailFitsNarrowColumn` | ✓ |
| 마법사 3/5 진입 | 카메라 추가 마법사에서 옴 | `region_group.wizard` 의도 + 마법사 페이지의 `settings.open {page: region_group}` 을 들어 켬 | `DiscoveryWizardOpensStepThree` | ✓ |

비교 이미지(2차): `build/s11shots/after2/cmp-base.png` · `cmp-savefail.png` — 머리줄 · 네 열 · 상세 · 저장 실패 띠가 캔버스와 같은 배치. 남은 차이는 아래 표(공용 설정 목록 · 도크 폭).

## 화면 상태 6종 · 권한 · 위험 동작

| 항목 | 구현 | 시험 |
|---|---|---|
| 불러오는 중 | ScreenState Loading | (모든 시험의 처음) |
| 빈 상태 | 지역 없음 → "지역이 없습니다" + [지역 추가] | `EmptyRegionsOffersAdd` |
| 오류 | 카메라 목록 실패 → 원인 + 다시 시도 | `LoadingThenErrorOffersRetry` |
| 권한 없음 | 카메라 403 → 권한 없음 카드, region/group.manage 없음 → 읽기 전용(버튼 꺼짐 + 툴팁 "권한: … 필요", 미배치 숨김) | `ReadOnlyWithoutPermission` · `CameraListForbiddenShowsNoPermission` |
| 서버 전환 중 | 세션 Reconnecting → "⟳ 서버 전환 중 · 변경 잠김", 모든 변경 · 확인 창 막음, 응답 없음 실패는 전환 뒤 한 번 자동 재전송 | `SwitchingLocksAndResendsAfterFailover` |
| 저장 실패 | 띠 + 변경 유지 + 다시 시도 · 버리기, 409 는 최신 다시 받기 + 알림. 실패가 남아도 다른 편집은 계속 보낸다(캔버스 저장 실패 상태) — 실패한 변경은 묶음(Batch) 목록으로 남고, 같은 대상의 같은 칸을 다시 바꾸면 새 변경으로 갈음 | `SaveFailure…` · `SaveFailureKeepsEditingAndSupersedes` · `ConflictReloadsLatest` |
| 서버 준비 중 | GET /regions 404 → 서버 준비 중 카드, type · map_name · access-preview 없으면 그 칸만 | `ServerPendingWhenRegionsMissing` · `LoadsTree…` |
| 위험 동작 | 지역 삭제 = 영향 범위 칸 + 되돌릴 수 없음 체크 + 기본 버튼 취소, 그룹 삭제 = DangerConfirm(이름 입력), 카메라 이동 = 볼 수 있는 사람 변화 확인 | 위 시험들 |

## 서버 계약(클라이언트가 먼저 만든 것 — PRD 에 아직 없음)

- 지역 JSON `type`(site · building · floor · zone · room, null 가능) · `map_name`(문자열) — 키가 하나라도 오면 지원으로 본다. PUT `/regions/{id}` `{type}`.
- 카메라 JSON `state`(streaming · connected · online · recording = 연결) · `suggested_region_id`(Scopes location 제안).
- 그룹 JSON `description` · `parent_id`(하위 그룹 1단계, PRD "그룹과 하위 그룹 1단계" — 키가 오면 끌어 넣기를 켠다). PUT `/groups/{id}` `{parent_id, sort}`.
- `GET /api/v1/cameras/{id}/access-preview?region_id=` → `{lose:[{user, role, rule}], gain:[…], same, same_note}`.
- `GET /api/v1/regions/{id}/access-preview` → `{lose:[…], gain:[…]}`(삭제 시 볼 수 있는 사람 변화).

## 남은 차이

| 차이 | 까닭 · 요청 |
|---|---|
| 화면 폭 — 클라이언트는 설정 목록(왼쪽 200px)과 빈 도크 두 개 때문에 S11 이 약 1000px 에 들어가 열이 좁다 | 공용(MainWindow 설정 작업 공간 · 도크). 캔버스는 설정 목록 없이 화면 전체 |
| 머리줄 ? 가 원 없이 "?" 로 보인다 | 공용 Toolbar 가 addWidget 한 HelpButton 을 다르게 칠한다(Toolbar::setHelp 는 오른쪽 끝에만) — Toolbar 에 "제목 뒤 ?" 자리 요청 |
| [지역 삭제] 앞 휴지통 아이콘 없음 | `res/icons` 에 `trash.svg`(Phosphor) 없음 — 공용 아이콘 추가 요청 |
| 확인 창 ✕ 가 글자 "✕" 고스트 버튼 | `res/icons` 에 `x.svg` 없음 — 공용 아이콘 추가 요청 |
| 카메라 추가 마법사가 `settings.open region_group` 으로 연다 | 이 화면의 install.cpp 가 discovery 페이지의 `intentRequested` 를 이름으로 들어 3/5 로 켠다(`DiscoveryWizardOpensStepThree`). 공용 정리는 discovery_wizard.cpp:1432 를 `region_group.wizard` 로 바꾸는 한 줄 — 요청으로 남김 |
| 실행 버튼 색 | 캔버스는 주 버튼, 디자인 시스템 11절의 위험 확인 = 위험 버튼(`--rec`)을 따름 |
