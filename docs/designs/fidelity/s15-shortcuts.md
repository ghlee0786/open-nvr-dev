# S15 단축키 · 명령 팔레트 — 와이어프레임 대조표

- 와이어프레임: `docs/designs/wireframes/Shortcuts.dc.html` (canvas 메모 `n_s15`)
- 설계 표: 스토리보드 문서 S15-01 ~ S15-04 · 기본 키맵 표 · 공통 규칙(화면 상태 6종 · 권한 · 위험 동작)
- 구현: `apps/nvr-client/src/screens/shortcuts/` — `install.cpp` · `shortcuts_page.*`(S15) · `palette_preview.*`(S15-01) · `shortcuts_logic.*`(규칙)
- 시험: `apps/nvr-client/tests/screens_shortcuts/` — 규칙 12 · 화면 12(offscreen) · `ctest -R Shortcuts` 24/24 통과(2차)
- 시나리오: `apps/nvr-client/e2e/scenarios/s15-shortcuts.json` (헤디드 · 실서버 — 이 카드에서는 돌리지 않음)
- 비교 그림: `data/e2e/compare/s15-before.png`(첫 구현) → `data/e2e/compare/s15-after.png`(1차) → `data/e2e/compare/s15-after2.png`(2차 — 묶음 줄 · 열 폭). 클라이언트 그림은
  `ShortcutsPageTest.GrabForWireframeCompare` 가 `data/e2e/s15/shortcuts.png` 로 남긴다(offscreen 은 글꼴이 없으므로
  `QT_QPA_FONTDIR=C:\Windows\Fonts` 를 주고 돌린다).

진입: 설정 작업 공간 › 도구 › 단축키(설정 페이지 `shortcuts`) · 의도 `shortcuts.open` · F1(`help.shortcuts`).
처음 구현 상태: `install.cpp` 가 빈 함수였다(화면 없음). Ctrl+K 팔레트는 공용 `actions::CommandPalette` 로만 있었다.

## 요소 대조

| ID | 요소 | 와이어프레임 | 구현(objectName) | 상태 |
|---|---|---|---|---|
| S15-01 | 명령 팔레트 머리 | "명령 팔레트" + ? | `S15-01-head` · `S15-01-title` · HelpButton(같은 문구) | ✓ |
| S15-01 | 영상 바탕 위 팔레트 틀 | 어두운 바탕 + 흐린 3×2 타일 · 틀 최대 500 · r10 · ln3 | `S15-01-backdrop`(vbg 고정색) · `S15-01-frame` | ✓ |
| S15-01 | 검색 줄 | 돋보기 · 입력(15px) · ✕ 고스트(툴팁 "닫기 (Esc)") | `S15-01-glass` · `S15-01-input` · `S15-01-close` | ✓ |
| S15-01 | 결과 무리 | 무리 제목(tx4 11) · 행(이름 · 설명 · 키 kbd) · 고른 행 acb/act | `S15-01-group-N` · `S15-01-row-N(-label/-meta/-key)` · property `sel` | ✓ |
| S15-01 | 고른 행 키 | 키 없으면 Enter | 같은 규칙 | ✓ |
| S15-01 | 결과 없음 | "결과 없음" + "이름 · IP · 시각으로 찾아 보세요" | `S15-01-empty` | ✓ |
| S15-01 | 예시 줄 | 예시 + 칩 4(고른 것 on) | `S15-01-example-N` · property `on` | ✓ (4번째는 받은 첫 카메라 이름) |
| S15-01 | 지역 · 북마크 결과 | 설계: 동작 · 카메라 · 그룹 · 지역 · 탭 · 북마크 · 시각 | 카메라 무리에 지역(`RegionPlayback`, 경로 "주차장 › 지상 A구역"), 북마크 무리 | ✓ (2차) |
| S15-01 | 불러오는 중 | 공통 규칙 "행 자리표시" | `S15-01-loading`(rs 막대 3줄, 결과 · 결과 없음 숨김) | ✓ (2차) |
| S15-01 | 카메라 불러오기 실패 | — | `S15-01-source`(✕ 카메라 목록을 받지 못함) + `S15-01-retry` | 추가(화면 상태) |
| S15-02 | 머리 | 단축키 · "동작 n · 바꾼 키 n"(mono) · ? · 저장 상태 · 인쇄 아이콘 · [기본값으로] · [저장] | `S15-02-head` · `-count` · `-status`(property `saveState`) · `-print` · `-reset` · `-save` | ✓ (인쇄 아이콘은 `list` — printer 아이콘 없음) |
| S15-02 | 키 바꾸기 띠 | sel 바탕 · ac 아래선 · 동작 이름 · "키를 누르세요 · 또는 고르기" · 고르기 칩 · [닫기] | `S15-02-edit` · `-edit-name` · `-edit-hint` · `-opt-N` · `-edit-close` | ✓ (고르기 = 기본 · 지금 키 · 키 없음) |
| S15-02 | 범위 필터 | 전체 + 8개, 고른 것 on | `S15-02-scope-0..8` | ✓ (그리드 편집 · 설정은 레지스트리에 범위가 없어 꺼짐 + 툴팁) |
| S15-02 | 키맵 표 | 범위(위계 경로) · 동작 · 키(단추) · id(mono tx4) | `S15-02-table` · `S15-02-key-<줄 id>`(property `keyState`). 동작 이름은 내용 폭, 남는 폭은 id(말줄임 + 툴팁 · 가로 스크롤 없음) | ✓ |
| S15-02 | 묶음 줄 | "분할 프리셋 1~8번째 · Ctrl+1…8" 처럼 한 줄 | `KeymapEntry`(grid.layout · tab.goto · ptz.move · ptz.zoom · ptz.preset · playback.jkl …) — 키 이름 "Ctrl+1…8" · "Alt+1…9" · "방향키" · "P 다음 숫자" | ✓ (2차) |
| S15-02 | 충돌 행 | bb 바탕 · ⚠ 키 단추(bl · rect) | 대리자가 bb 를 칠함 · triangle-fill 아이콘 + rect 글자 | ✓ |
| S15-02 | Esc 행 | "Esc · 단계별" | 같은 글자 · 충돌 검사 제외 | ✓ |
| S15-03 | 충돌 띠 | ⚠ 충돌 n건 · 저장할 수 없음 · ? · 행(키 ↔) [바꾸기] | `S15-03-conflicts` · `-head` · `-key-N` · `-a-N` · `-b-N` · `-fix-N` · `-more`(3건 넘으면 "외 n건") | ✓ |
| S15-03 | 충돌 없음 | ✓ 충돌 없음(okt) | `S15-03-ok` | ✓ |
| S15-03 | 기본값 확인 띠 | wb 바탕 · "⚠ 바꾼 키 n개를 기본값으로 되돌릴까요?" · [취소] [되돌리기] | `S15-03-reset` · `-reset-text` · `-reset-cancel` · `-reset-apply` | ✓ + 되돌리기 토스트 |
| S15-04 | 입력 장치 | 머리 + ? · 행(이름 · 쓰임 · ● 연결됨/○ 연결 안 됨) | `S15-04-head` · `S15-04-row-N(-name/-use/-status)` | △ 조이스틱 · CCTV 키보드는 입력 연결이 없어 "○ 연결 안 됨", 마우스는 OS 장치 목록으로 판정 |

## 핸들러(DCLogic) 대조

| 핸들러 | 와이어프레임 상태 전환 | 구현 | 구현 여부 | 시험 |
|---|---|---|---|---|
| `k.edit` (키 칸) | `edit = id` → 바꾸기 띠 · 행 sel · 키 단추 ac | `startEdit(id)` — 줄 id(묶음이면 묶음) · 띠 표시 · 포커스 · `keyState=editing` | ✓ | EditBandCapturesKeysAndOptions |
| (키 누르기) | 설계: "키 칸을 누르고 새 키를 누르면 바뀜" | 띠가 ShortcutOverride 를 가로채 `keysFromPress` 로 줄 키(숫자 묶음은 수식 키 + 1…n)를 초안에 넣음. 수식 키만은 무시, Tab 은 포커스 이동 | ✓ | 같은 시험 · ShortcutsKeymap.ChoicesAndKeyPress |
| `op.pick` (고르기) | `pick[id] = i`, `saved = false` | `pickOption(i)` — 기본 · 설계 대안(opts) · 지금 키 · 키 없음, 충돌 대안은 " · 충돌" | ✓ | 같은 시험 |
| `stopEdit` ([닫기]) | `edit = ''` | `stopEdit()` · Esc 도 같다 · 포커스를 키 단추로 | ✓ | 같은 시험 |
| `cf.fix` ([바꾸기]) | `edit = 더 깊은 범위 쪽` | `startEdit(deeperEntry(...))` | ✓ | TableListsEveryActionWithScopePath |
| `sb.pick` (범위 필터) | `scope = v` | `setScopeFilter(name)` → 표 다시 만들기 · on | ✓ | ScopeFilter |
| `askReset` | 바꾼 키가 있을 때만 `resetAsk = true` | 같음(없으면 단추 꺼짐 + 툴팁) | ✓ | ResetAsksThenUndoToast |
| `cancelReset` | `resetAsk = false` | 같음 | ✓ | 같은 시험 |
| `doReset` | `pick = {}`, `resetAsk = false`, `edit = ''`, `saved = false` | 같음 + 10초 되돌리기 토스트(초안 복원) | ✓ | 같은 시험 |
| `save` | 충돌 없을 때 `saved = true`, `edit = ''` | 레지스트리 `applyUserOverrides` + `layout.shortcuts` → LayoutSync 저장 → "✓ 저장됨 HH:MM" | ✓ | SaveWithoutSync… · SaveThroughLayoutSync… |
| (저장 실패) | 설계: "실패하면 이 PC 임시 적용 + 다시 시도" | 8초 안에 서버 저장이 안 끝나면 `S15-02-failed` 띠 · [다시 시도] · [버리기](마지막 서버 판으로) | ✓ | SaveThroughLayoutSyncFailRetryDiscard |
| (서버 전환 중) | 공통 규칙 | 세션 Reconnecting → 키 칸 · [기본값으로] · [저장] 꺼짐 + 툴팁, 띠 닫힘, 전환 뒤 풀림 · 못 올린 저장 다시 보냄 | ✓ (2차) | SwitchingLocksChanges |
| `qq.pick` (예시) | `q = i` → 결과 무리 바뀜 | `pickExample(i)` → 검색어 · 결과 다시 계산. 검색어가 예시와 같으면 그 칩 on, 손으로 고치면 풀림 | ✓ | PalettePreviewSearchAndActivate |
| (팔레트 ↑↓ · Enter) | 설계: 화살표로 고르고 Enter 로 실행 | 동작 = QAction trigger · 카메라 = `live.focusCamera` / `playback.open` · 지역 = `playback.open` · 시각 = `playback.open` / `events.search` · 순환 규칙 편집 = `grid.edit` · 탭 = 라이브 작업 공간 + 활성 탭 | ✓ | 같은 시험 · InstallOpensSettingsPageAndF1 |
| ✕ (팔레트 닫기) | 핸들러 없음 | 검색어 비움(자주 쓰는 동작) | ✓ | 같은 시험 |
| [다시 시도] (카메라 목록) | — (화면 상태) | 카메라 · 그룹 · 지역 다시 받기 | ✓ | PaletteSourceErrorAndRetry |
| 인쇄 아이콘 | 핸들러 없음 | 인쇄용 요약 대화 상자(HTML 표 · 복사, 표와 같은 줄 단위) | ✓ | SummaryAndDevices |
| `setTheme` | 테마 전환 | 공용 AppBar · 화면은 themeChanged 로 다시 칠함 | ✓ | SummaryAndDevices |

## 화면 상태 6종 · 권한 · 위험 동작

| 항목 | 구현 |
|---|---|
| 불러오는 중 | 키맵은 로컬 레지스트리라 즉시. 팔레트 카메라 · 그룹 · 지역은 "카메라 불러오는 중…"(`S15-01-source`, sourceState=loading) |
| 빈 상태 | 레지스트리에 동작이 없으면 `S15-state` = empty("등록된 동작이 없습니다") · 팔레트 결과 없음 |
| 오류 | 카메라 목록 실패 → `S15-01-source`(error) + [다시 시도]. 키맵은 서버에서 읽지 않는다(레이아웃 동기화가 넣는다) |
| 권한 없음 | S15 는 권한 없음("-"). 범위 밖 동작은 팔레트에서 흐리게 + 툴팁(지금 화면에서는 쓸 수 없음) |
| 서버 전환 중 | 세션이 Reconnecting 이면 저장 상태 "⟳ 서버 전환 중 · 전환 뒤 저장"(LayoutSync 가 전환 뒤 보낸다) |
| 저장 실패 | `S15-02-failed`: 이 PC 에 적용된 채 [다시 시도] · [버리기] |
| 위험 동작 | [기본값으로] = 확인 띠(2차 확인) + 되돌리기 토스트. 저장은 충돌이 있으면 꺼짐 + 툴팁 "충돌을 먼저 풀어야 저장할 수 있음" |

## 남은 차이

1. **기본 키맵 충돌 1건(묶음 줄)** — 공용 `registerDefaults` 가 PTZ 프리셋을 Ctrl+1~9 로 두어 그리드 분할(Ctrl+1…8)과 위계 충돌한다. 설계는 "P 다음 숫자". 화면은 사실대로 충돌 띠 · 저장 꺼짐을 보이고, [바꾸기] → "P 다음 숫자" 로 풀 수 있다(공용 기본값 변경 요청).
2. **범위 위계** — `ActionRegistry` 의 충돌 규칙은 "같은 범위 · 한쪽 전역" 이라 위계(라이브 ⊃ 그리드 ⊃ PTZ)를 모른다. 화면은 위계로 막으므로 저장된 키맵은 레지스트리 규칙도 통과한다. 그리드 편집 · 설정 범위는 레지스트리에 없어 필터가 꺼져 있다(공용 변경 요청).
3. **동작 목록 · 이름** — 와이어프레임의 id(`ws.live`, `live.rotate`, `app.back` …)와 이름은 레지스트리 실제 값(`workspace.live`, `tab.rotation.toggle` …)으로 보인다. 녹화 수동 시작 · 창 배치 · 카메라 검색 · 녹화 다운로드 · 닫기 한 단계 뒤로 · 지연 오버레이 키(설계 Ctrl+Shift+I, 레지스트리 Ctrl+Shift+O)는 레지스트리 쪽 일.
4. ~~묶음 행~~ — 2차에서 해결(`KeymapEntry` 묶음 줄). 동작 수는 줄 수(48)라 캔버스(56)와 다르다 — 레지스트리에 없는 동작 때문(3번).
5. **창 틀** — 설정 작업 공간의 왼쪽 목록 · 빈 도크 때문에 오른쪽 표가 캔버스보다 좁다. 2차에서 동작 이름을 내용 폭으로 두어 이름은 다 보이고 id 칸이 줄어든다(툴팁). AppBar 위치 글자(도구 › 단축키)는 공용 AppBar.
6. **입력 장치** — 조이스틱 · CCTV 키보드 입력 연결 없음("○ 연결 안 됨").
7. **인쇄 아이콘** — res/icons 에 printer 가 없어 `list` 아이콘.
8. **팔레트 본체(Ctrl+K)** — 공용 `CommandPalette` 는 무리 · 시각 표현 · 그룹을 아직 모른다. 이 화면의 미리보기는 `shortcuts_logic::paletteGroups` 로 그 규칙을 구현했다(공용 팔레트가 같은 함수를 쓰게 옮기는 것은 공용 변경 요청).
