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
# 캔버스도 같은 상태로 그린다(-State) — 저장 실패 장면은 반드시 view=savefail
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e-compare.ps1 -Board S11 -Client <폴더>/s11-base.png -State '{\"view\":\"base\"}'
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e-compare.ps1 -Board S11 -Client <폴더>/s11-savefail.png -State '{\"view\":\"savefail\"}'
# 확인 창은 캔버스만 그려(-Client 없이 -State view=move · delete) 창 자리를 잘라 s11-move.png · s11-delete.png 와 나란히 본다
```

`s11-base.png`(기본 · 정문 선택 · 마법사 3/5 · 미배치 첫 카드를 Group1 로 끄는 중) · `s11-move.png`(이동 확인 — [다른 지역으로] 길) ·
`s11-delete.png`(삭제 확인) · `s11-savefail.png`(BulletCam1 → 별관동 저장 실패 띠 · 변경 유지). `-wide` 가 붙은 것은 같은 장면에서
공용 설정 목록 · 빈 도크를 숨긴 것(캔버스는 설정 목록 없이 화면 전체 — 요소끼리 대조용, 실제 창 모습은 `-wide` 없는 것).
가짜 데이터는 캔버스 값: 접힌 지역 수(101호 1 · 102호 1 · 1층 로비 2 · 2층 복도 3 · 별관동 6 · 지상 A구역 8 · 지하 B1 6 · 후문 2) ·
그룹 수(3 · 3 · 8 · 5) · 미배치 4 · 권한 규칙 3 · 정문 평면도 `본관동_1F.png`. 캔버스의 펼친 지역 수(캠퍼스 48 · 본관동 12 · 정문 4 ·
외곽 4)는 보이는 하위의 합과 맞지 않는 목업 값이라 합(30 · 8 · 3 · 2)으로 둔다 — 상세 "하위 포함 3대" · 카메라 3줄(BulletCam2 102호
포함)도 같은 까닭(캔버스 상세는 102호 카메라를 빼고 "4대").
offscreen 은 시스템 글꼴을 찾지 않아 시험이 `%WINDIR%/Fonts` 의 맑은 고딕 등을 그 프로세스에만 싣는다. 그래도 ✓ ✕ ⚠ 기호는 offscreen 에서 네모로 나온다(실제 Windows 창에서는 글꼴 대체로 보인다).

## 요소 대조

| 요소 ID | 캔버스 | 구현(objectName) | 전(2026-10-25 처음) | 후 |
|---|---|---|---|---|
| S11 머리 | 제목 · ? · "카메라 추가 3/5" · "✓ 저장됨 14:31" · [이전] [다음: 녹화 설정] | `S11-title` · `S11-help` · `S11-wizard` · `S11-status` · `S11-prev` · `S11-next` | ? 가 오른쪽 끝 · 저장 상태가 칩 · 마법사 표시 없음 | ? 를 제목 뒤로 · 저장 상태는 기호 + 글자(12 · 600 · 토큰 색) · 마법사 3/5 로 열리면(`region_group.wizard`) 칩 · [이전] · [다음] |
| 상태 미리보기 | 기본 · 이동 확인 · 삭제 확인 · 저장 실패 | — | — | 캔버스 전용 장치(앱에 두지 않음). 각 상태는 실제 동작으로 보인다 |
| 저장 실패 띠 | ✕ 저장 실패 · 무엇 → 어디 · 원인 · 시각 · ? · [다시 시도] [변경 버리기] (flex-wrap) | `S11-failed` · `S11-failed-what` · `S11-failed-text` · `S11-retry` · `S11-discard` | 같음(버튼 28) · 전체 경로 · 줄 넘김 없음 | 버튼 작게(24) · ? 안내를 캔버스 문장으로(전환 뒤 자동 재전송 포함) · 무엇 → 어디는 짧은 이름("BulletCam1 → 별관동", 전체 경로는 툴팁) · 줄을 넘기는 배치(FlowLayout, 버튼은 줄 오른쪽 끝) |
| S11-01 지역 트리 | [유형 배지] 이름 · 하위 포함 수 · 고른 행 왼쪽 2px 강조 · [+ 하위 지역] | `S11-01` · `S11-01-tree` · `S11-01-add` | 배지 없음 · 막대 없음 | 배지(사이트 pu · 건물 ac · 층 okt · 구역 evt · 호실 tx2 · 카메라 tx3, 글자 + 테두리 ln3) — 서버가 `type` 을 줄 때만 · 고른 행 2px `--ac` 막대 · 수 11px tx4(두 자리 수도 잘리지 않게 수 열 폭 = 글자 + 그리는 여백) · 카메라 행을 눌러도 강조 · 막대는 지역 행에(`setSelectableKinds("r")`) |
| S11-02 그룹 | ▾ 이름 · 설명 · 수 / 카메라 · 지역 경로 · [+ 그룹] · 끄는 중 "＋ 이름 놓는 중"(구성원 맨 아래, 점선 · --ac 글자) | `S11-02` · `S11-02-tree` · `S11-02-add` | 설명 · 경로 없음 · 머리 행에 점선 + "여기 놓기" · 바닥 [카메라 배정…] [그룹 삭제] | 그룹 `description` 을 "· 정문 감시" 로, 카메라 뒤에 "· 정문 › 101호"(tx4). 끄는 동안 놓을 그룹 맨 아래에 자리표시 줄(`DropTree::setPlaceholder`, 접힌 그룹은 잠시 펼침), 머리 행은 꾸미지 않음. 바닥 버튼 없앰 — 맥락 메뉴 · 키(아래 3차) · 그룹은 미리 고르지 않음(캔버스에 강조 없음) |
| S11-03 미배치 | 수(evt) · 카드(이름 · IP 고정폭 11) · 제안 칩 + [제안대로] · "✕ 조사 실패 · 배치만"(rect) | `S11-03` · `S11-03-count` · `S11-03-list` | 행 목록 · IP 는 오른쪽 열 · 제안 없음 · 바닥 [고른 지역에 배치…] | 카드 그리기(고르면 `--ac` 테두리 + `--sel`) · 제안 칩 + [제안대로](좁으면 다음 줄) · Enter = 제안대로 · 바닥 버튼 없앰 — 맥락 메뉴 [◯◯에 배치…] · Ctrl+Enter |
| S11-04 지역 상세 | [유형] 이름(16) · 경로 · ? · [지역 삭제] · 이름 · 유형 · 카메라 · 평면도 · 권한 규칙 "3개 · 보기" · 이 지역의 카메라(● 이름 · 어디 · [다른 지역으로]) | `S11-04-badge` · `S11-04-title` · `S11-04-path` · `S11-05` · `S11-04-edit` · `S11-04-type` · `S11-04-count` · `S11-04-map` · `S11-04-rules` · `S11-04-rules-open` · `S11-04-move-n` | 배지 없음 · 유형 늘 꺼짐 · 평면도 고정 "서버 준비 중" · 보기 = 고스트 버튼 · 상태 점 없음 | 배지 · 유형 고르기(PUT `type`) · 평면도 `map_name` 링크(`S11-04-map-open` → `emap.open`, 없으면 "없음", 필드가 없으면 서버 준비 중) · "3개 ·" + 링크 [보기] · 상태 점(서버 `state` 가 있을 때만, 툴팁 · 접근 설명에 글자) · [다른 지역으로] 작게(24) |
| S11-04 이동 확인 | 카메라 이동 · ? · ✕ / 이름 · 옛 경로 → 새 지역 / − 볼 수 없게 됨 n(bb/bl) · + 새로 볼 수 있음 n(okb/ok) · = 그대로 n명 / [취소] [옮기기] | `S11-04-dialog` · `S11-04-dialog-close` · `S11-04-target-name` · `S11-04-target` · `S11-04-lose` · `S11-04-gain` · `S11-04-same` · `S11-04-impact` · `S11-04-dialog-cancel` · `S11-04-dialog-ok` | 늘 "서버 준비 중" 카드 · ✕ 없음 · 옮길 곳 늘 목록 | `GET /cameras/{id}/access-preview?region_id=` 로 − · + · = 상자(사람 · 역할 · 규칙). 서버에 없으면(404 · 405 · 501) 서버 준비 중 카드, 오류면 원인. 옮길 곳은 늘 굵은 이름 — [다른 지역으로] 는 캔버스처럼 정해진 곳(`defaultMoveTarget`: 가장 위에서 형제가 있는 단계의 다음 형제, 캔버스 BulletCam1 → 별관동)으로 열어 − · + · = 상자가 곧바로 보이고 [옮기기] 가 켜짐. 그 길에만 링크 [바꾸기](`S11-04-target-change`)로 목록을 연다 · 너비 480 · 머리 아래 선 · 바닥 위 선 |
| S11-05 지역 삭제 | 지역 삭제 · 이름 · ? · ✕ / 안에 있는 것 · 옮길 곳 · 권한 규칙 ⚠ · 볼 수 있는 사람 − n · + n · 평면도 / "되돌릴 수 없음을 확인했습니다" 체크 / [취소] [옮기고 삭제](체크 전 꺼짐 + "확인란을 먼저 체크하세요") | `S11-05-dialog` · `S11-05-title` · `S11-05-close` · `S11-05-inside` · `S11-05-target` · `S11-05-rules` · `S11-05-lose` · `S11-05-gain` · `S11-05-map` · `S11-05-ok` · `S11-05-cancel` · `S11-05-execute` | 공용 DangerConfirm(대상 이름 입력 · 한 덩어리 글) | 캔버스대로 칸 표 + 체크(S11-05 표 "되돌릴 수 없음 체크") · 공통 규칙 위험 동작의 **사유** 칸(`S11-05-reason`, 필수, DELETE 본문 `{reason}` → 서버 감사) 추가 — 사유 + 체크가 모두 있어야 실행 켜짐(툴팁이 빠진 것을 말함) · `GET /regions/{id}/access-preview` 로 − · + · 기본 버튼 = 취소 · 실행 버튼은 위험 모양(디자인 시스템 11절 — 캔버스는 주 버튼) |

## 핸들러 대조(DCLogic)

| 핸들러 | 캔버스 상태 전환 | 구현 | 시험 | 구현 여부 |
|---|---|---|---|---|
| `setTheme` | theme 전환 | AppBar(공용) | — | 공용 |
| `views[].pick` | view = base/move/delete/savefail | 캔버스 전용 미리보기 — 실제 동작으로 같은 상태 | Fidelity 찍기 4장 | 해당 없음 |
| `region[n].pick` | 지역이면 sel = id(카메라 행은 무시 — 강조 그대로) → 상세 갱신 | `currentItemChanged` → `selectRegion`, 카메라 행은 `selectionCommand` 가 NoUpdate(현재 항목만 옮김) | `PickRegionShowsTypeBadgeAndSavesType`(지역 행 강조 · 2px 막대 화소) | ✓ |
| `detailCams[].move` | view = move(옮길 곳 별관동 · 상자 보임) | [다른 지역으로] → `askMoveCamera(id, "", choose=true)` — 정해진 곳 + [바꾸기] | `MoveDialogShowsAccessChangeAndClosesWithoutWrite` · Fidelity `s11-move.png` | ✓ |
| `acceptAxis` | axis = false(카드 빠짐 · 미배치 4→3 · 외곽 · 후문 수 +1) | [제안대로] · Enter → `acceptSuggestion` → PUT `/cameras/{id}` `{region_id}` | `AcceptSuggestionMovesUnassignedCamera` | ✓ |
| `retrySave`(다시 시도) | view = base | `retry` — 남은 요청부터 다시 | `SaveFailureKeepsChangeUntilRetryOrDiscard` | ✓ |
| `retrySave`(변경 버리기) | view = base | `discard` — 남은 요청 버리고 다시 받기 | 같음 | ✓ |
| `openDelete` | view = delete, delOk = false | [지역 삭제] · Delete → `askDeleteRegion` | `DeleteRegionNeedsCheckAndMovesContentsFirst` · `DeleteDialogShowsPeopleChangeAndCloses` | ✓ |
| `closeDialog` | view = base | ✕ · [취소] · Esc = reject(보내지 않음) | 두 창 모두 ✕ · 취소 · Esc 후 쓰기 0(`MoveDialog…` · `DeleteDialog…`) | ✓ |
| `confirmMove` | view = base | [옮기기] → PUT `/cameras/{id}` | `MoveCameraAsksAndSendsOnePut` · `MoveDialog…` | ✓ |
| `confirmDelete` | view = base, sel = 상위 | [옮기고 삭제] → 하위 지역 옮기기 → 카메라 옮기기 → DELETE `{reason}`, **모두 성공했을 때만** 상위 지역 고름(일부만 되면 지역이 남아 그대로) | `DeleteRegionNeedsCheck…` · `DeleteFailureKeepsRegionSelected` | ✓ |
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

2차 비교 이미지의 저장 실패 쪽 캔버스는 기본 상태로 찍혀(-State 없음) 띠가 대조되지 않았다 — 3차에서 다시 찍음.

## 3차 맞춤(2026-10-26, 독립 검토 차이 반영)

| 검토 차이 | 고친 것 | 시험 |
|---|---|---|
| 저장 실패 비교 이미지가 캔버스 기본 상태 | `e2e-compare.ps1 -State '{"view":"savefail"}'` 로 캔버스를 같은 상태로. 장면도 캔버스와 같은 BulletCam1 → 별관동 실패 | Fidelity `s11-savefail(-wide).png` |
| 그룹 열 끄는 중 표시 방식 | 머리 행 점선 · "여기 놓기" → 구성원 맨 아래 자리표시 줄 "＋ 주차 XNO-8082R 놓는 중"(점선 · --ac). 자리표시 위에 놓아도 그 그룹 | `GroupDropShowsPlaceholderRow` · Fidelity(hoverAt 길) |
| 캔버스에 없는 바닥 버튼 | [카메라 배정…] [그룹 삭제] [고른 지역에 배치…] 없앰. 끌기 대안(WCAG 2.5.7)은 세 열의 맥락 메뉴(오른쪽 단추 · 메뉴 키 · Shift+F10: 하위 지역 추가 · 이름 바꾸기 · 지역 삭제 · 다른 지역으로 · 카메라 배정 · 그룹에서 빼기 · 그룹 삭제 · ◯◯에 배치 · 제안대로, 권한 없으면 꺼짐 + "권한: … 필요")과 키(Ctrl+Enter = 다른 지역으로 · 고른 지역에 배치 · 카메라 배정, Delete, Enter = 제안대로) | `ContextMenusReplaceFooterButtons` · `KeyboardAlternativesToDrag` · `ReadOnlyWithoutPermission` |
| S11-04-path 말줄임 없이 잘림 | `ElideLabel`(… + 전체는 툴팁 · 접근 이름) | `DetailFitsNarrowColumn`(긴 경로가 "…" 로 끝나고 열 안) |
| 카메라 행을 누르면 강조가 옮겨 감 | 지역 트리는 지역만 고름(`setSelectableKinds`), 끌기는 누른(현재) 항목으로(`startDrag`) | `PickRegionShowsTypeBadgeAndSavesType`(화소) |
| [다른 지역으로] 가 목록 · [옮기기] 꺼짐 · 상자 없음 | 정해진 곳(굵은 이름) + 상자 + [옮기기] 켜짐, [바꾸기] 로 목록 | `MoveDialog…` · Fidelity |
| 고정 자료가 캔버스와 다름 · 평면도 링크 대조 안 됨 | 접힌 지역 · 그룹 · 미배치 수를 캔버스 값으로, 정문 평면도 `본관동_1F.png` → 링크 버튼(`S11-04-map-open` → `emap.open {region_id}`) | Fidelity(수 · 링크 확인) · `PickRegion…`(의도) |
| 띠 "무엇 → 어디" 전체 경로 · 줄 넘김 없음 | 짧은 이름 + 툴팁 전체, FlowLayout | `FailBandWrapsInNarrowWindow` · `SaveFailure…` |
| 저장 실패 "변경 유지" | 실패해 남은 변경을 서버 JSON 위에 덮어(`applyOps`) 트리 · 그룹 · 미배치 · 상세에 보임. [변경 버리기] 는 곧바로 서버 값으로 되돌리고 다시 받음. POST(새 지역 · 그룹)는 서버 id 가 없어 덮지 않음 | `SaveFailureKeepsChangeUntilRetryOrDiscard`(트리 · 미배치 수 · 버리기 후 되돌림) · `ApplyOpsOverlaysFailedChanges` |
| 오류 "직전 값 흐리게 유지" | 이미 불러온 뒤의 실패는 ScreenState 가 내용을 흐리게(비활성) 두고 띠 + [다시 시도] — 시험이 없던 것을 더함, 잘못된 주석 고침 | `ReloadFailureKeepsPreviousValuesDimmed` |
| 지역 삭제에 사유 없음 | 사유 칸(필수) + 체크(2차 확인) + DELETE `{reason}`(감사는 서버) | `DeleteRegionNeedsCheck…` |
| confirmDelete 가 실패해도 상위를 고름 | 묶음이 모두 성공했을 때만(`done`) 상위를 고름 | `DeleteFailureKeepsRegionSelected` |
| 시험 약점 — 끌기 표시 | 놓을 자리는 dragMoveEvent 와 같은 `hoverAt` 으로, 끄는 행이 흐려지고(밝기) "끄는 중" 태그가 그려지는지(--ac 화소) 확인 | `DragTagsMarkSourceAndDropTarget` |

비교 이미지(3차): `build/s11shots/after3/cmp-base.png` · `cmp-base-wide.png`(기본 = 캔버스 view=base) · `cmp-savefail.png` ·
`cmp-savefail-wide.png`(캔버스 view=savefail) · `side-move.png` · `side-delete.png`(캔버스 view=move · delete 의 창 자리를 잘라 나란히).
머리줄 · 띠 · 네 열 · 상세 · 끄는 중 표시(카드 "· 끄는 중" · Group1 맨 아래 자리표시) · 두 확인 창이 캔버스와 같은 배치. 남은 차이는 아래 표.

## 화면 상태 6종 · 권한 · 위험 동작

| 항목 | 구현 | 시험 |
|---|---|---|
| 불러오는 중 | ScreenState Loading | (모든 시험의 처음) |
| 빈 상태 | 지역 없음 → "지역이 없습니다" + [지역 추가] | `EmptyRegionsOffersAdd` |
| 오류 | 처음 불러오기 실패 → 원인 + 다시 시도 카드. 불러온 뒤 다시 불러오기 실패(열 때 · 저장 뒤) → 직전 값을 흐리게 두고 띠 + [다시 시도] | `LoadingThenErrorOffersRetry` · `ReloadFailureKeepsPreviousValuesDimmed` |
| 권한 없음 | 카메라 403 → 권한 없음 카드, region/group.manage 없음 → 읽기 전용(버튼 꺼짐 + 툴팁 "권한: … 필요", 미배치 숨김) | `ReadOnlyWithoutPermission` · `CameraListForbiddenShowsNoPermission` |
| 서버 전환 중 | 세션 Reconnecting → "⟳ 서버 전환 중 · 변경 잠김", 모든 변경 · 확인 창 막음, 응답 없음 실패는 전환 뒤 한 번 자동 재전송 | `SwitchingLocksAndResendsAfterFailover` |
| 저장 실패 | 띠 + 변경 유지(실패한 변경을 화면에 덮어 보임) + 다시 시도 · 버리기(곧바로 서버 값으로), 409 는 최신 다시 받기 + 알림. 실패가 남아도 다른 편집은 계속 보낸다(캔버스 저장 실패 상태) — 실패한 변경은 묶음(Batch) 목록으로 남고, 같은 대상의 같은 칸을 다시 바꾸면 새 변경으로 갈음 | `SaveFailure…` · `SaveFailureKeepsEditingAndSupersedes` · `ConflictReloadsLatest` · `FailBandWrapsInNarrowWindow` |
| 서버 준비 중 | GET /regions 404 → 서버 준비 중 카드, type · map_name · access-preview 없으면 그 칸만 | `ServerPendingWhenRegionsMissing` · `LoadsTree…` |
| 위험 동작 | 지역 삭제 = 영향 범위 칸 + 사유(필수, DELETE `{reason}` → 서버 감사) + 2차 확인(되돌릴 수 없음 체크) + 기본 버튼 취소, 그룹 삭제 = DangerConfirm(이름 입력), 카메라 이동 = 볼 수 있는 사람 변화 확인 | 위 시험들 |
| 권한 | 버튼 · 맥락 메뉴 동작이 꺼지고 툴팁 "권한: region.manage 필요" 등 | `ReadOnlyWithoutPermission` |

## 서버 계약(클라이언트가 먼저 만든 것 — PRD 에 아직 없음)

- 지역 JSON `type`(site · building · floor · zone · room, null 가능) · `map_name`(문자열) — 키가 하나라도 오면 지원으로 본다. PUT `/regions/{id}` `{type}`.
- 카메라 JSON `state`(streaming · connected · online · recording = 연결) · `suggested_region_id`(Scopes location 제안).
- 그룹 JSON `description` · `parent_id`(하위 그룹 1단계, PRD "그룹과 하위 그룹 1단계" — 키가 오면 끌어 넣기를 켠다). PUT `/groups/{id}` `{parent_id, sort}`.
- `GET /api/v1/cameras/{id}/access-preview?region_id=` → `{lose:[{user, role, rule}], gain:[…], same, same_note}`.
- `GET /api/v1/regions/{id}/access-preview` → `{lose:[…], gain:[…]}`(삭제 시 볼 수 있는 사람 변화).
- `DELETE /api/v1/regions/{id}` 본문 `{reason}` — 서버가 감사(`region.delete`)에 남긴다.
- 의도 `emap.open {region_id}` — 평면도 링크. E-map(S17) 화면이 등록하기 전에는 "준비 중" 알림.

## 남은 차이

| 차이 | 까닭 · 요청 |
|---|---|
| 화면 폭 — 클라이언트는 설정 목록(왼쪽 약 150px)과 빈 도크 두 개 때문에 S11 이 약 1000px 에 들어가 열이 좁다(경로 · 자리표시 글이 말줄임) | 공용(MainWindow 설정 작업 공간 · 빈 도크 dockLeft · dockRight). 요청: 설정 작업 공간에서 빈 도크 숨기기. 이 화면은 좁은 폭에서도 넘치지 않게(말줄임 · 띠 줄 넘김 · 제안 줄 넘김) 맞췄고, 요소 대조는 `-wide` 장면으로 |
| 머리줄 ? · 휴지통 · ✕ 아이콘 | 이 화면이 그린다 — ? 는 원 모양을 위젯에 직접(공용 QSS 는 objectName helpButton 에만), 휴지통 · ✕ 는 캔버스 SVG 경로를 토큰 색으로 그린 선 아이콘. 공용 요청: Toolbar "제목 뒤 ?" 자리, `res/icons` 에 `trash.svg` · `x.svg` |
| 캔버스 상태 미리보기(기본 · 이동 확인 · 삭제 확인 · 저장 실패) | 캔버스 전용 장치 — 앱에는 두지 않고 실제 동작으로 같은 상태 |
| 펼친 지역 수(캠퍼스 48 · 본관동 12 · 정문 4 · 외곽 4) · 상세 "하위 포함 4대" · 카메라 2줄 | 캔버스 목업 값이 보이는 하위의 합과 맞지 않는다 — 클라이언트는 실제 합(30 · 8 · 3 · 2 · "3대" · 102호 카메라 포함 3줄) |
| 이동 확인 창의 [바꾸기] 링크 | 캔버스에 없음 — [다른 지역으로] 로 연 경우 옮길 곳을 고를 길이 있어야 해 그 길에만 둔다(끌어 놓기 · 배치는 없음) |
| 지역 삭제 창의 사유 칸 | 캔버스 · S11-05 표에 없음 — 공통 규칙 위험 동작(지역 삭제 명시: 영향 범위 + 사유 + 2차 확인 + 감사)을 따름 |
| 저장 실패 장면의 트리 | 캔버스 savefail 은 트리를 기본 배치로 그린다 — 클라이언트는 공통 규칙 "변경 유지" 대로 실패한 변경(BulletCam1 → 별관동, 101호 0 · 별관동 7)을 보인다 |
| 그룹 열 · 미배치 열의 맥락 메뉴 · 키 | 캔버스에 없는 바닥 버튼 대신(화면에 보이지 않음). ? 도움말에 안내 |
| 카메라 추가 마법사가 `settings.open region_group` 으로 연다 | 이 화면의 install.cpp 가 discovery 페이지의 `intentRequested` 를 이름으로 들어 3/5 로 켠다(`DiscoveryWizardOpensStepThree`). 공용 정리는 discovery_wizard.cpp:1432 를 `region_group.wizard` 로 바꾸는 한 줄 — 요청으로 남김 |
| 실행 버튼 색 | 캔버스는 주 버튼, 디자인 시스템 11절의 위험 확인 = 위험 버튼(`--rec`)을 따름 |
