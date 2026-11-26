# S15 단축키 · 명령 팔레트 — 와이어프레임 대조표

- 와이어프레임: `docs/designs/wireframes/Shortcuts.dc.html` (canvas 메모 `n_s15`)
- 설계 표: 스토리보드 문서 S15-01 ~ S15-04 · 기본 키맵 표 · 공통 규칙(화면 상태 6종 · 권한 · 위험 동작)
- 구현: `apps/nvr-client/src/screens/shortcuts/` — `install.cpp` · `shortcuts_page.*`(S15) · `palette_preview.*`(S15-01) ·
  `shortcuts_logic.*`(규칙 · 설계 기본 키맵 `designKeymap`) · `input_devices.*`(S15-04 장치 상태 · 조이스틱 입력)
- 시험: `apps/nvr-client/tests/screens_shortcuts/` — 규칙 14 · 화면 18(offscreen).
  `ctest --test-dir build/check -C Release -R Shortcuts` = 모두 통과 · 건너뜀 0(2026-11-26 기본 키를 설계에 맞춘 뒤)
- 시나리오: `apps/nvr-client/e2e/scenarios/s15-shortcuts.json` (헤디드 · 실서버). **이 카드에서는 돌리지 않았다** — 카드 규칙상
  실서버 · 헤디드 E2E 금지(같은 PC 의 다른 에이전트와 포트 충돌). 3차에서 범위 필터(설정 → 빈 표 안내) · 장치 상태 · 인쇄 아이콘 ·
  4번째 예시 단계를 더하고, 맞지 않던 기대값("변경 없음")을 뺐다.
- 비교 그림(3차):
  - `data/e2e/compare/s15-after3.png` — 조립된 앱의 동작 + **공용 기본값 변경 요청을 반영한** 레지스트리(PTZ 프리셋 P 다음 숫자 ·
    지연 Ctrl+Shift+I). 캔버스와 같은 "충돌 1건"(Ctrl+Shift+S).
  - `data/e2e/compare/s15-after3-current-registry.png` — 지금 공용 기본값 그대로. 충돌 2건(Ctrl+Shift+S · Ctrl+1…8).
  - 클라이언트 그림은 `ShortcutsPageTest.GrabForWireframeCompare` · `…CurrentRegistry` 가 `data/e2e/s15/shortcuts.png` ·
    `shortcuts-current-registry.png` 로 남긴다(`QT_QPA_FONTDIR=C:\Windows\Fonts`). 그림 시험은 내용도 본다(머리 글 · 충돌 띠 ·
    장치 상태 · 팔레트 첫 줄 · 인쇄 아이콘 · 범위 단추 9개 켜짐 · id 칸 폭 ≥ 가장 긴 id).
  - "조립된 앱의 동작" = `registerDefaults` + 다른 화면 모듈이 설치 때 등록하는 동작(client-batch 의 discovery `camera.add` ·
    export `download.open` 등 · multimonitor `monitors.arrange` · `window.detach.new` · `window.send.N` · live `live.undo` ·
    `live.events.toggle` · alarm `alarm.done/false_alarm/next`). 시험 고정물 `registerApp` 이 같은 id · 키 · 범위로 등록한다.
  - 그림에서 다른 화면이 채울 빈 도크(왼쪽 · 오른쪽)는 숨기고 AppBar 자원 배지에 가짜 값을 넣었다.
- 이전 그림: `s15-before.png`(첫 구현) → `s15-after.png`(1차) → `s15-after2.png`(2차).

진입: 설정 작업 공간 › 도구 › 단축키(설정 페이지 `shortcuts`) · 의도 `shortcuts.open` · F1(`help.shortcuts`).

## 요소 대조

| ID | 요소 | 와이어프레임 | 구현(objectName) | 상태 |
|---|---|---|---|---|
| S15-01 | 명령 팔레트 머리 | "명령 팔레트" + ? | `S15-01-head` · `S15-01-title` · HelpButton(같은 문구) | ✓ |
| S15-01 | 영상 바탕 위 팔레트 틀 | #05070A 바탕 + 2px 간격 3×2 타일(35%) · 틀 최대 500 · r10 · ln3 | `S15-01-backdrop`: 바탕 = vbg.darker(280), 타일 = vbg.lighter(112~142) 35% — 타일 무늬가 보인다(3차) · `S15-01-frame` | ✓ |
| S15-01 | 검색 줄 | 돋보기 · 입력(15px) · ✕ 고스트(툴팁 "닫기 (Esc)") | `S15-01-glass` · `S15-01-input` · `S15-01-close` | ✓ |
| S15-01 | 결과 무리 | 무리 제목(tx4 11) · 행(이름 · 설명 · 키 kbd) · 고른 행 acb/act | `S15-01-group-N` · `S15-01-row-N(-label/-meta/-key)` · property `sel` | ✓ |
| S15-01 | 결과 없음 | "결과 없음" + "이름 · IP · 시각으로 찾아 보세요" | `S15-01-empty` | ✓ |
| S15-01 | 예시 줄 | 예시 + 칩 4(주차 재생 · 어제 14:30 · 순환 · 정문 PTZ-09) | `S15-01-example-N` · property `on`. 4번째는 고정 글 "정문 PTZ-09" — 권한이 없으면 서버가 걸러 결과 없음(와이어프레임 qdefs[3] = 빈 결과) | ✓ |
| S15-01 | 지역 · 북마크 결과 | 동작 · 카메라 · 그룹 · 지역 · 탭 · 북마크 · 시각 | 카메라 무리에 지역(`RegionPlayback`), 북마크 무리 | ✓ |
| S15-01 | 불러오는 중 · 오류 | 공통 규칙 | `S15-01-loading`(rs 막대 3줄) · `S15-01-source`(✕ 카메라 목록을 받지 못함) + `S15-01-retry` | ✓ |
| S15-02 | 머리 | 단축키 · "동작 n · 바꾼 키 n"(mono) · ? · 저장 상태 · 인쇄 아이콘(printer) · [기본값으로] · [저장] | `S15-02-head` · `-count` · `-status`(property `saveState`) · `-print`(Phosphor printer, property `iconName=printer`) · `-reset` · `-save` | ✓ (3차: 인쇄 아이콘 property 를 `icon` 에서 `iconName` 으로 — `icon` 은 QToolButton 의 QIcon 속성이라 이름 표시가 들어가지 않았다) |
| S15-02 | 키 바꾸기 띠 | sel 바탕 · ac 아래선 · 동작 이름 · "키를 누르세요 · 또는 고르기" · 고르기 칩 · [닫기] | `S15-02-edit` · `-edit-name` · `-edit-hint` · `-opt-N` · `-edit-close` | ✓ 고르기 = 기본 · 설계 기본 키(등록 기본과 다르면 — 지연 Ctrl+Shift+I · PTZ 프리셋 P 다음 숫자 · PTZ 줌 숫자패드 + −) · 설계 대안 · 지금 키 · 키 없음 |
| S15-02 | 범위 필터 | 전체 + 8개, 고른 것 on | `S15-02-scope-0..8` 모두 켜짐(3차). 레지스트리에 없는 범위(그리드 편집 · 설정)는 머리줄 + `S15-02-empty` "이 범위에 등록된 동작 없음 — 설계: 선택 병합 Ctrl+M · …" + 단추 툴팁 | ✓ |
| S15-02 | 키맵 표 | 범위(위계 경로) · 동작 · 키(단추) · id(mono tx4) | `S15-02-table` · `S15-02-key-<줄 id>`(property `keyState`). 3차: 범위 · 키 · id = 내용 폭(id 가 다 보인다), 남는 폭 = 동작 이름(좁으면 말줄임 + 툴팁) | ✓ |
| S15-02 | 줄 순서 | defs 순서(전역: 팔레트 · 작업 공간 4 · 창 배치 · 카메라 검색 · 녹화 다운로드 · 트리 검색 · 전체 화면 · 도움말 · 잠금 · 뒤로 …) | 범위 → `designKeymap` 순서 → 등록 순서(설계에 없는 줄은 그 범위 끝) | ✓ (3차) |
| S15-02 | 줄 이름 | 와이어프레임 이름 | `displayName`: 다른 화면이 등록한 동작도 설계 이름(카메라 추가 → 카메라 검색 · 녹화 다운로드… → 녹화 다운로드 · live.undo → 레이아웃 되돌리기 · alarm.done → 조치 완료 (메모 필수) …) | ✓ |
| S15-02 | 묶음 줄 | "분할 프리셋 1~8번째 · Ctrl+1…8" 처럼 한 줄 | `KeymapEntry` 묶음(grid.layout · tab.goto · tile.select · window.detach · window.send · ptz.move · ptz.zoom · ptz.preset · playback.* · timeline.zoom) | ✓ |
| S15-02 | 충돌 행 | bb 바탕 · ⚠ 키 단추(bl · rect) | 대리자가 bb 를 칠함 · triangle-fill 아이콘 + rect 글자 | ✓ |
| S15-02 | Esc 행 | "Esc · 단계별" | 같은 글자 · 충돌 검사 제외 | ✓ |
| S15-03 | 충돌 띠 | ⚠ 충돌 n건 · 저장할 수 없음 · ? · 행(키 a ↔ b) [바꾸기] | `S15-03-conflicts` · `-head` · `-key-N` · `-a-N` · `-b-N` · `-fix-N` | ✓ 캔버스 처음 상태에서 1건(공용 기본값 변경 반영 시) |
| S15-03 | 충돌 없음 | ✓ 충돌 없음(okt) | `S15-03-ok` | ✓ |
| S15-03 | 기본값 확인 띠 | wb 바탕 · "⚠ 바꾼 키 n개를 기본값으로 되돌릴까요?" · [취소] [되돌리기] | `S15-03-reset` · `-reset-text` · `-reset-cancel` · `-reset-apply` | ✓ + 되돌리기 토스트 |
| S15-04 | 입력 장치 | 행(이름 · 쓰임 · ● 연결됨 / ○ 연결 안 됨 / ● 사용) | `S15-04-row-N(-name/-use/-status)` — 상태 글은 설계의 세 가지만(3차: "찾지 못함" 없앰). 조이스틱 = winmm `joyGetPosEx`, 마우스 = Qt 입력 장치 목록, 보이는 동안 2초마다 다시 봄 | ✓ (CCTV 키보드는 늘 "○ 연결 안 됨" — 남은 차이 5) |
| S15-04 | 조이스틱 입력 | 스틱 = 팬 · 틸트, 비틀기 = 줌, 버튼 = 프리셋 | `JoystickInput`(`install.cpp` 가 앱 전체에 하나, objectName `S15-04-joystick`): 문턱(0.5)을 넘는 순간 ptz.left/right/up/down · ptz.zoom_in/out, 버튼 1~9 = ptz.preset.1~9. 같은 QAction 을 실행하므로 범위 밖이면 무시 | ✓ (3차) |

## 핸들러(DCLogic) 대조

| 핸들러 | 와이어프레임 상태 전환 | 구현 | 시험 |
|---|---|---|---|
| `k.edit` (키 칸) | `edit = id` → 바꾸기 띠 · 행 sel · 키 단추 ac | `startEdit(id)` — 줄 id · 띠 표시 · 포커스 · `keyState=editing` | EditBandCapturesKeysAndOptions |
| (키 누르기) | "키 칸을 누르고 새 키를 누르면 바뀜" | 띠가 ShortcutOverride 를 가로채 `keysFromPress`(숫자 묶음 = 수식 키 + 1…n). 수식 키만은 무시, Tab 은 포커스 이동 | 같은 시험 · RegistryPtzPresetConflictCanBeFixed · ShortcutsKeymap.ChoicesAndKeyPress |
| `op.pick` (고르기) | `pick[id] = i`, `saved = false` | `pickOption(i)` — 기본 · 설계 기본 · 설계 대안(스냅샷 Ctrl+Shift+S · 순환 Ctrl+Shift+R · 탭 닫기 Ctrl+F4) · 지금 키 · 키 없음 | TableListsEveryActionWithScopePath(스냅샷 → Ctrl+Shift+S → 충돌 1건 → S) · EditBand… |
| `stopEdit` ([닫기]) | `edit = ''` | `stopEdit()` · Esc 도 같다 | EditBand… · EscClosesOneStepAndIsStepwise |
| `cf.fix` ([바꾸기]) | `edit = 더 깊은 범위 쪽` | `startEdit(deeperEntry(...))` | TableLists…(라이브 · 스냅샷) · RegistryPtzPreset…(PTZ 프리셋) |
| `sb.pick` (범위 필터) | `scope = v` (9개) | `setScopeFilter(name)` — 단추 9개 모두 켜짐, 레지스트리에 없는 범위는 빈 표 + 안내 | ScopeFilter(9개를 차례로 눌러 그 범위 줄 · 그 단추만 on · 빈 안내) |
| `askReset` | 바꾼 키가 있을 때만 `resetAsk = true` | 같음(없으면 단추 꺼짐 · 불러도 띠 안 열림) | ResetAsksThenUndoToast(changed = 0 에서 askReset 직접 호출 포함) |
| `cancelReset` | `resetAsk = false` | 같음 | 같은 시험 |
| `doReset` | `pick = {}`, `resetAsk = false`, `edit = ''`, `saved = false` | 같음 + 10초 되돌리기 토스트. 확인 없이 부르면 아무것도 안 함 | 같은 시험 |
| `save` | 충돌 없을 때 `saved = true`, `edit = ''` | 레지스트리 `applyUserOverrides` + `layout.shortcuts` → LayoutSync → "✓ 저장됨 HH:MM" | SaveWithoutSync… · SaveThroughLayoutSync… |
| (저장 실패) | "실패하면 이 PC 임시 적용 + 다시 시도" | `S15-02-failed` · [다시 시도] · [버리기] | SaveThroughLayoutSyncFailRetryDiscard |
| (서버 전환 중) | 공통 규칙 | 변경 잠금 + 툴팁 · 전환 뒤 다시 보냄 | SwitchingLocksChanges |
| `qq.pick` (예시) | `q = i` → 결과 무리(4번째는 결과 없음) | `pickExample(i)` | PalettePreviewSearchAndActivate · FourthExampleShowsNoResults(서버가 정문 PTZ-09 를 거름 → 결과 없음 → 예시 0 으로 돌아가면 결과) |
| (팔레트 ↑↓ · Enter) | 화살표로 고르고 Enter 로 실행 | 동작 = QAction trigger · 카메라 · 지역 · 시각 · 화면 진입 · 탭 의도 | PalettePreviewSearchAndActivate · InstallOpensSettingsPageAndF1 |
| ✕ (팔레트 닫기) · Esc | 닫기 (Esc) | 검색어 비움 | PalettePreview… · EscClosesOneStepAndIsStepwise |
| 인쇄 아이콘 | (핸들러 없음) | 누르면 인쇄용 요약 대화 상자(HTML 표 · 복사 · 닫기) | SummaryAndDevices(단추를 눌러 대화 상자가 뜨고 닫힘 · 아이콘이 list 와 다른 그림) |
| `setTheme` | 테마 전환 | 공용 AppBar `themeToggle` → ThemeManager → 이 화면 다시 칠함 | AppBarThemeToggleRepaintsScreen(AppBar 단추 클릭 → 충돌 행 bb 라이트 · 다크) · SummaryAndDevices |
| (장치) | devices 행 | `deviceRows(probe)` · `refreshDevices` · `JoystickInput::poll` | SummaryAndDevices · JoystickTriggersPtzActions |

## 기본 키맵 검사(S15-03 "기본 키맵도 같은 검사를 단위 시험으로")

| 시험 | 본 것 |
|---|---|
| `ShortcutsKeys.DesignDefaultKeymapHasNoConflicts` | 설계 기본 키맵 57줄(와이어프레임 defs 56 + 스토리보드 지연 표시)에 위계 충돌 0. 캔버스 처음 상태(스냅샷 Ctrl+Shift+S)는 정확히 1건(설정 작업 공간 ↔ 스냅샷). PTZ 프리셋을 Ctrl+숫자로 두면 그리드 분할과 충돌 |
| `ShortcutsKeys.RegistryDefaultKeymapHasNoConflicts` | 지금 `registerDefaults` 에 같은 검사 — 위계 충돌 0, PTZ 프리셋 · 지연 표시 키가 설계와 같음 |
| `ShortcutsKeys.DesignGaps` | 설계 ↔ 등록 차이 찾기(없는 동작 · 다른 기본 키 · 다른 범위) |

## 화면 상태 6종 · 권한 · 위험 동작

| 항목 | 구현 |
|---|---|
| 불러오는 중 | 키맵은 로컬 레지스트리라 즉시. 팔레트 카메라 · 그룹 · 지역은 `S15-01-loading` 자리표시 |
| 빈 상태 | 레지스트리에 동작이 없으면 `S15-state` = empty. 고른 범위에 줄이 없으면 `S15-02-empty`. 팔레트 결과 없음 |
| 오류 | 카메라 목록 실패 → `S15-01-source`(error) + [다시 시도] |
| 권한 없음 | S15 는 권한 없음("-"). 범위 밖 동작은 팔레트에서 흐리게 + 툴팁 |
| 서버 전환 중 | 변경 잠금(키 칸 · 기본값 · 저장 꺼짐 + 툴팁), 전환 뒤 못 올린 저장 다시 보냄 |
| 위험 동작 | [기본값으로] = 확인 띠 + 되돌리기 토스트. 저장은 충돌이 있으면 꺼짐 + 툴팁 |

## 남은 차이(이 화면 폴더 밖 — 공용 변경 요청)

1. (해결 2026-11-26) PTZ 프리셋 기본 키 = P 다음 숫자. 앱이 PTZ 범위를 켜는 곳은 아직 없다(선택한 PTZ 타일).
2. (해결 2026-11-26) 지연 표시 기본 키 = Ctrl+Shift+I. 1 · 2 의 새 키와 겹치게 저장해 둔 사용자 키는 지키고 그 동작이 옛 기본 키
   (안 되면 키 없음)로 물러난다(`ActionRegistry::applyUserOverrides`).
3. **레지스트리에 없는 동작 · 범위** — (해결 2026-11-26 S15) 설정 범위 · 설정 저장(Ctrl+S) · 닫기 · 한 단계 뒤로(Esc, `app.back`)는
   처리 안 된 키 동작으로 등록했다(주 창까지 올라온 키만 — 페이지 안 Ctrl+S 는 페이지가 먼저, 저장 단추는 objectName `…-save`).
   (해결 2026-11-26 S4) 재생 스냅샷(S) · 재생 디지털 줌(Z) · 재생 레이아웃 되돌리기(Ctrl+Z)는 재생 범위 동작(playback.snapshot ·
   playback.zoom · playback.undo)으로 등록했다. 남은 설계 줄: 녹화 수동 시작(Ctrl+Shift+R), 그리드 편집 되돌리기(Ctrl+Z) · 적용(Ctrl+Enter), 설정 저장(Ctrl+S).
   범위가 다른 줄: 탭 순환(설계 라이브 · 등록 그리드), 선택 병합 · 병합 해제(설계 그리드 편집 · 등록 그리드). PTZ 줌(설계 숫자패드 + −,
   등록 + −). 그래서 줄 수는 캔버스 56 과 다르다(조립된 앱 61: 설계에 없는 등록 동작 — 진단 작업 공간 · 테마 전환 · 이전 탭 · 타일 복원 ·
   내보내기… · 반출 요청… · 보낸 뒤 전체 화면 · 모니터 n 으로 보내기 · 실시간 이벤트 패널 · 알람 확인 · 모두 확인 — 도 "모든 동작은 이 표에
   빠짐없이" 규칙대로 나온다).
4. **창 틀(공용 MainWindow · AppBar)** — 설정 작업 공간의 왼쪽 목록(220) 때문에 표 영역이 캔버스보다 좁다(3차에서 id 는 내용 폭으로 다
   보이고 동작 이름이 말줄임). AppBar 는 메뉴 줄 · "도구 › 단축키" 위치 글 대신 작업 공간 탭 · 명령 검색이다. 빈 도크는 다른 화면이 채운다.
5. **CCTV 키보드**(카드 S15b — 프로토콜 결정 · 실장치 필요) — 직렬(RS-485) 키보드를 읽는 길이 없어 늘 "○ 연결 안 됨". "장치 버튼도 같은 충돌 검사" 는 조이스틱 버튼이 고정
   (버튼 n = 프리셋 n)이라 아직 없다.
6. **Esc 단계(앱 전체)** — 팝업 · 팔레트 → 그리드 편집 취소 → 타일 최대화 복원 → 전체 화면 해제 순서는 앱 조립(공용)의 일. 라이브에서 최대화가 없으면
   Esc 가 전체 화면을 푼다(2026-11-26, `AppTest.EscRestoresTileThenLeavesFullScreen`). 재생 · 설정 등 다른 작업 공간도 같다
   (S15, `app.back` · `AppTest.EscStepsBackInEveryWorkspace`) — 안쪽이 Esc 를 받으면(accept) 그것이 먼저인 한 단계다. 이 화면 안의
   단계(팔레트 검색어 · 키 바꾸기 띠)만 시험한다(`EscClosesOneStepAndIsStepwise`). 헤디드 E2E(E2E-S15-01..04)는 이 카드에서 돌리지 않았다.
7. **팔레트 본체(Ctrl+K)** — 공용 `CommandPalette` 는 무리 · 시각 표현 · 그룹을 아직 모른다. 이 화면의 미리보기는 `paletteGroups` 로 구현.
