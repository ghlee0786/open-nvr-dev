# S2 그리드 편집 · 셀 병합 · 탭 순환 — 대조 기록

## 1. 기준
- 보드: `GridEditor.dc.html`(canvas.json "S2 그리드 편집 · 셀 병합 · 탭 순환") · 캔버스 1440×900 · 배율 1(offscreen grab 96 dpi)
- 문서: 설계 문서 "S2 그리드 편집"(S2-01~S2-08 · 규칙) · 공통 규칙(화면 상태 · 권한 · 위험 동작 · 색과 의미) ·
  디자인 시스템(버튼 3종 · 토큰 · 아이콘 · 글자 척도) · canvas.json 메모 `n_s2`
- 클라이언트: 브랜치 `cs/s2-grid`. 화면 PNG = `tests/screens_grid_editor/grid_editor_grab_test.cpp`
  (`QT_QPA_PLATFORM=offscreen` · `QT_QPA_FONTDIR=C:\Windows\Fonts` · `NVR_TEST_GRAB_DIR=<폴더>` 로 ctest) — 캔버스 처음 상태와 같은 가짜
  데이터(탭 4개 · 4×4 + 왼쪽 위 2×2 병합 · 카메라 11대 · 가짜 원격에 한 번 저장해 서버 버전 7 · 오른쪽 아래 2×2 자리 선택)를
  1440×900 주 창에 띄운다. 같은 시험이 픽셀 계약(패널 머리 위 · 아래 선 = ln, 숨김 칩 바탕 wb · 테두리 wl, [되돌리기] 테두리 ln2,
  알림이 그리드 아래 가운데 · 서버 버전 줄과 겹치지 않음)을 단언한다.
- 비교: `scripts/e2e-compare.ps1 -Board GridEditor -Client <png> [-State '<캔버스 상태 JSON>']` — 상태마다 캔버스와 같은 판을 만든다(5절).

## 2. 요소 대조표
| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` 도움말 | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| AppBar 위치 | crumb | 있음 | 같음 | — | "관제센터 A › 그리드 편집" | tx3 | — | — | 고침 | 열 때 "› 그리드 편집" 을 붙이고 닫을 때 되돌린다(AppBar::setCrumb, 공용 파일 수정 없음) |
| S2-08 | 머리(제목 · 탭 칩 · 요약 · 숨김 · ? · 바꾼 내용 · 되돌리기 · 취소 · 적용) | 있음 | 같음 | 44 | 요약 글이 다름(4절) | tb · ln · tx3 · ac | — | 있음 — "S2 그리드 편집 · S2-08 머리 · 저장" | 같음 | |
| S2-08-tab | 탭 칩 | 있음 | 같음 | 높이 20 · 모서리 10(알약) · 안쪽 0 9 | "탭 · 정문 감시" | tx2 · ln2 | — | — | 고침 | 줄 높이로 늘어나 둥근 사각형으로 보이던 것 — 높이 고정 + 세로 가운데 |
| S2-08-hidden | 숨김 칩 | 있음 | 같음 | 높이 20 · 알약 | "숨김 n대" | wb 바탕 · wl 테두리 · evt 글자 | ⚠(warning 아이콘 12) + 글자 | 머리 ? 자세히 | 고침 | 공용 Badge 의 objectName 을 바꿔 바탕 · 테두리가 사라지고 ▲ 이던 것 → 화면 칩 |
| S2-08-confirm | 취소 확인 줄 | 있음 | 머리 아래 | 44 | "바꾼 내용 n건을 버릴까요?" · [계속 편집] [버리고 닫기] | wb · wl · evt | ⚠(warning) + 글자 | — | 같음 | |
| S2-08-error | 저장 실패 줄 | 있음(공통 규칙) | 머리 아래 | 44 | "저장 실패 · 바꾼 내용 n건 유지 · 연결되면 다시 올립니다" · [버리기] [다시 시도] | bb · bl · rect | ✕(x-circle-fill) + 글자 | 머리 ? 자세히 | 같음 | |
| S2-08-switching | 서버 전환 중 줄 | 있음(공통 규칙) | 머리 아래 | 44 | "서버 전환 중 · 편집 잠김 · 전환이 끝나면 다시 고칠 수 있습니다"(적용 뒤 "… 적용한 내용은 전환이 끝나면 보냅니다") | wb · wl · evt | ⟳(arrows-clockwise) + 글자 | — | 고침 | 편집 컨트롤 잠금(3절) |
| S2-03-names-error | 카메라 이름 오류 줄 | 있음(공통 규칙 '오류') | 머리 아래 | 44 | "카메라 이름을 받지 못함 · <원인> · 칸에는 카메라 id 를 보입니다" · [다시 시도] | bb · bl · rect | ✕ + 글자 | — | 고침 | 새로 만듦 |
| S2-08-foot | 서버 버전 | 있음 | 오른쪽 패널 맨 아래 | 36 | "서버 버전 n · HH:MM 저장"(올린 적 없으면 "HH:MM 받음" · 올리는 중 "저장 대기") | tx3 · okt · ln | ✓ check-circle-fill 12 · ⟳ 저장 대기 · ✕ 저장 실패 | — | 고침 | 저장 시각을 설치(install.cpp)가 LayoutSync::saved 로 기억 — 새로 열어도 시각이 보인다 |
| S2-01 | 프리셋 9종 | 있음 | 왼쪽 200 | 버튼 36 · 간격 6 | 1 · 2×2 · … · 2+8 + 썸네일 36×22 | pn · ln2 · acb/ac/act(켜짐) | 켜짐 = 채움 + 굵게 | 있음 "S2-01 프리셋" | 같음 | |
| S2-01-head · S2-05 · S2-06 · S2-07-head | 패널 머리(.ph) | 있음 | 같음 | 안쪽 10 12 · 간격 8 | 프리셋 · 탭 · 순환 + "이 사용자 전체" · 순서 | 제목 13/600 tx · 선 ln | — | 각 머리 오른쪽 끝 | 고침 | 공용 SectionHeader(15) 대신 화면 머리: 제목 13/600, 선은 픽셀 시험으로 확인(오른쪽 패널 선이 그려지지 않던 것), "이 사용자 전체" 는 제목 바로 뒤(간격 8) |
| S2-02 | 행 · 열 | 있음 | 가운데 줄 왼쪽 | 28 정사각 | − 값 + | ln2 · tx | 끝(1 · 8)에서 비활성 | 있음 "S2-02 행 · 열" | 같음 | |
| S2-03 | 칸 그리드 · 선택 · 병합 | 있음 | 가운데 | 그리드 간격 4 · 칸 모서리 5 | "R1 C1" · "2×2"(고정폭 11) · 카메라 이름 · "빈 칸" | rs · ln · pn · sel · ac(선택 2px) · ln3(병합) · tx4 | 선택 = 테두리 + 접근 이름 "· 선택됨" · 이름 받는 중 = 회색 막대 + "이름 불러오는 중" | 있음 "S2-03 칸 선택 · 병합" | 고침 | 불러오는 중 자리 표시 더함 |
| S2-03-merge · S2-04 · S2-03-count | 병합 · 병합 해제 · 선택 해제 · 선택 n칸 | 있음 | 같음 | 28 | 같음 | 2칸 이상이면 병합 = 주 버튼 | 비활성 | S2-03 ? | 같음 | |
| S2-05 · S2-06 · S2-07 | 탭 설정 · 순환 규칙 · 순환 순서 | 있음 | 오른쪽 300 | 입력 28 · 줄 32 · 간격 6 | 같음 | pn · bg · ln3 · ac(편집 중) · 점선(제외) | 제외 = 점선 + "제외" | 각 ? | 같음 | |
| S2-toast | 되돌리기 알림 | 있음 | 그리드 아래 가운데(캔버스와 같음) | 안쪽 6 8 6 12 · 간격 10 · 모서리 8 | "<작업> 함" + [되돌리기](작은 보조 버튼 24 · 테두리 ln2) + ✕ 24(알림 닫기) | pn · ln3 · sh 그림자 | — | — | 고침 | 공용 Toast(오른쪽 아래 · 서버 버전 줄을 가림 · 고스트 [되돌리기] · ✕ 없음) 대신 화면 알림 |

### 핸들러 대조(DCLogic 14개 → 클라이언트)
| 캔버스 핸들러 | 상태 전환 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|
| `c.toggle` | 칸의 자리 전부를 넣거나 뺌 | `GridCanvas::toggle`(누르기 · Space · 끌기) | 됨 | CanvasClickTogglesAndDragSelectsRectangle |
| `p.pick` | 켜진 모양이 아니면 commit · "프리셋 X 적용함" · sel=[] · confirm=false / 켜진 것이면 아무것도 안 함(확인 줄도 그대로) | `applyPreset` | 됨(3차: 켜진 프리셋이 확인 줄을 닫던 것 고침) | HandlersMatchCanvasLogic(글 · 선택 비움 · 켜진 프리셋 다시 누르면 기록 · 알림 · 확인 줄 그대로) |
| `rowsUp/rowsDown/colsUp/colsDown` | 1~8 · 같은 크기면 return · commit · "행 R · 열 C (· 병합 n개 풀림)" · sel=[] · confirm=false | `resizeGrid` | 됨(3차: 같은 크기 요청이 확인 줄을 닫던 것 고침) | HandlersMatchCanvasLogic("행 3 · 열 2" · "행 3 · 열 3" · "행 1 · 열 3 · 병합 1개 풀림" · 선택 비움 · no-op 은 확인 줄 그대로) |
| `merge` | 감싸는 직사각형 · 걸친 병합 흡수 · "R×C 로 병합함" · sel=[] | `mergeSelection` · Ctrl+M | 됨(밀려난 카메라는 "· 카메라 n대 숨김") | HandlersMatchCanvasLogic("1×2 로 병합함") · 그랩 시험("2×2 로 병합함 · 카메라 1대 숨김") |
| `unmerge` | 걸친 병합 풀기 · "병합 n개 해제함" · sel=[] | `unmergeSelection` · Ctrl+Shift+M | 됨 | HandlersMatchCanvasLogic("병합 1개 해제함") |
| `clearSel` | sel=[] | `S2-04-clear` | 됨 | HandlersMatchCanvasLogic |
| `undo` | 앞 판 · hist-1 · sel=[] · toast='' · confirm 은 그대로 | `undo` · Ctrl+Z · 알림 [되돌리기] | 됨(3차: 확인 줄을 닫던 것 → 그대로 두고 건수만 줄임. 바꾼 내용이 0건이 되면 물을 것이 없어 닫음) | HandlersMatchCanvasLogic(S2-toast-undo 클릭 · 알림 닫힘 · 확인 줄 "2건 → 1건" 유지 · 0건이면 닫힘) |
| `closeToast` | toast='' | 알림 ✕(`S2-toast-close`) → `UndoNote::close` | 고침(새로 만듦) | HandlersMatchCanvasLogic(알림만 닫히고 바꾼 내용 · Ctrl+Z 는 그대로) · 그랩 시험 |
| `askCancel` | confirm=true(바꾼 게 없으면 바로 닫기 링크) | `requestCancel` · Esc | 됨 | HandlersMatchCanvasLogic · IntentOpens… |
| `keepEditing` | confirm=false | `S2-08-keep` · 확인 중 Esc | 됨 | HandlersMatchCanvasLogic · EditWithButtons… |
| `setTheme` | 테마 | AppBar(공용) | 됨 | 그랩 시험(밝은 테마 머리 선 픽셀) |
| 버리고 닫기(링크) | 라이브로 | `S2-08-discard` → `closed(false)` | 됨 | SaveFailureDropAsksAndRevertsModel |
| 적용(링크) | 라이브로 | `apply` · Ctrl+Enter → LayoutSync 저장 → 닫힘 | 됨 | ApplySaves… · ApplyWithoutSync… |
| 취소(링크, 바꾼 것 없을 때) | 라이브로 | `requestCancel` → 바로 닫힘 | 됨 | IntentOpens… |

## 3. 화면 상태 대조표
| 상태 | 클라이언트에서 띄운 방법 | 같음/다름 | 판정 | 메모 · 시험 |
|---|---|---|---|---|
| 불러오는 중 | 편집은 받아 둔 레이아웃 모델로 바로 열리고, 카메라 이름(`GET /api/v1/cameras`)을 받는 동안 칸 이름 자리에 회색 막대(ln2) · 접근 이름 "이름 불러오는 중" | 캔버스에 상태 보기 없음 · 공통 규칙대로 | 고침 | CameraNamesLoadingAndErrorWithRetry(가짜 HTTP 서버 listen(0)) |
| 빈 상태 | 카메라 없는 칸 = "빈 칸"(tx4) · 탭이 없으면 열지 않고 알림 "편집할 탭이 없다" | 같음 | 같음 | |
| 오류 | 카메라 이름을 못 받으면 ✕ 줄에 원인(서버 error.message · 연결 실패 · HTTP 상태) + [다시 시도], 칸에는 id · 편집은 계속 | 공통 규칙대로 | 고침 | CameraNamesLoadingAndErrorWithRetry(500 → 원인 글 → 다시 시도 성공 → 줄 닫힘 · 이름) |
| 권한 없음 | 해당 없음 — S2 는 본인 레이아웃(설계 문서 화면 표 "본인 레이아웃") | — | 같음 | |
| 서버 전환 중 | SessionManager Reconnecting → ⟳ 줄 · 편집 잠김(프리셋 · 행열 · 칸 · 탭 설정 · 규칙 · 순서 · 되돌리기 꺼짐, 작업본은 유지, "편집 잠김 · 바꾼 내용 n건") · [적용] 은 받아 두고 "전환 뒤 보냄"(제한 시간 멈춤) · Online 이 되면 바로 보냄 | 공통 규칙 46 "변경 잠김 · 전환 뒤 다시 보냄" | 고침 | ServerSwitchingLocksEditsAndDefersSaveUntilSwitchEnds — 가짜 서버에 로그인한 실제 SessionManager 를 서버를 닫아 Reconnecting, 다시 열어 Online 으로 보낸다 |
| 저장 실패 | 끊긴 채 적용 → 제한 시간 뒤 ✕ 줄 · [다시 시도] · [버리기](확인 줄 → 적용 전 판) · 바닥 ✕ | 공통 규칙대로 | 같음 | ApplySaves…Retry · SaveFailureDropAsksAndRevertsModel |
| 위험 동작 | 레이아웃 변경은 확인 대신 10초 되돌리기 알림 + Ctrl+Z · 편집 버리기만 확인 줄 | 같음 | 같음 | |

## 4. 남긴 차이와 이유
| 요소 ID | 차이 | 이유 |
|---|---|---|
| S2-08-summary | 캔버스 "칸 13 · 병합 1", 클라이언트 "4×4 · 칸 13 · 병합 1" · 본문 글꼴 tabular(캔버스 mono) | 설계 문서 S2-08 "요약(행 · 열 · 병합 · 칸)" · 공통 규칙 "바뀌는 숫자는 본문 글꼴 tabular" · E2E s2-grid-merge 계약 |
| S2-02 값 · S2-07 머무는 시간 | 캔버스 mono, 클라이언트 tabular 본문 | 같은 공통 규칙(바뀌는 숫자) |
| S2-08 제목 · 칩 글자 | 제목 캔버스 14 → 15(t-md), 칩 11.5 → 11(t-xs) | 디자인 시스템 글자 척도에 14 · 11.5 없음 |
| S2-01 자세히 | 캔버스 "라이브 툴바", 클라이언트 "라이브 도구줄" | 디자인 시스템 용어(도구줄) |
| S2-01 | 썸네일과 글자 사이 캔버스 10, 클라이언트 약 4 | QPushButton 아이콘-글자 간격은 QSS 로 못 정함(공용 버튼 부품) |
| S2-05 · S2-06 체크 상자 | 캔버스 브라우저 상자, 클라이언트 ✓ 표시(꺼진 상자 테두리가 어두운 테마에서 흐림) | 공용 부품 — 앱 QSS 의 QCheckBox::indicator |
| S2-08-undo | 아이콘을 화면이 직접 그림 | 공용 부품 — 아이콘 모음에 되돌리기(arrow-u-up-left) 없음 |
| S2-toast 글 | 병합으로 밀려난 카메라가 있으면 "· 카메라 n대 숨김" 을 붙임(캔버스는 "2×2 로 병합함" 만) | S2-03 자세히 "빈 칸이 없으면 탭에 숨김으로 남기고 알림을 띄웁니다" — 비교 이미지는 캔버스 상태에 같은 글을 넣어 맞췄다 |
| S2-toast 자리 | 디자인 시스템의 토스트(오른쪽 아래)가 아니라 캔버스대로 그리드 아래 가운데 | 보드가 이 화면의 알림 자리를 정함 · 오른쪽 아래면 서버 버전 줄을 가림 |
| S2-03 병합 뒤 카메라 자리 | 캔버스는 칸 순서대로 이름을 다시 매기고, 클라이언트는 카메라를 제자리에 두고 밀려난 것만 빈 칸으로 | 설계 문서 S2-03 "합친 칸은 왼쪽 위 칸의 카메라를 유지하고, 나머지 카메라는 빈 칸으로 옮깁니다" |
| 머리 | 캔버스 상단 바 "NVR Client", 클라이언트 "Open NVR" · 배지 값 | 공용 부품 — AppBar(제목 · 리소스 값은 실행 환경) |
| S2-08-foot 시각 | 캔버스 고정 "14:31", 클라이언트 실제 저장 시각 · 올린 적 없이 받은 판이면 "받음" | 서버 계약(R11)에 저장 시각이 없어 이 PC 가 저장 · 받은 시각을 쓴다 |
| S2-08-confirm(undo 뒤) | 캔버스는 되돌려 hist 가 0 이 되어도 "바꾼 내용 0건을 버릴까요?" 를 남기고, 클라이언트는 0건이 되면 확인 줄을 닫는다 | 버릴 것이 없는 확인은 위험 동작 규칙(되돌릴 수 없는 일만 묻는다)에 맞지 않음 — 1건 이상이면 캔버스와 같다 |
| S2-02 끝 | 캔버스는 1 · 8 에서도 −/+ 를 누를 수 있고(no-op), 클라이언트는 비활성 | 공통 규칙 "할 수 없는 동작은 비활성" |

## 5. 전후 이미지(왼쪽 캔버스 · 오른쪽 클라이언트, 같은 판)
3차(2026-10-26)에 네 장을 모두 다시 만들어 Read 로 보았다 — 처음 · 병합+알림 · 확인 줄(어두운 · 밝은) 모두 위치 · 크기 · 글 · 토큰 색이
캔버스와 같고, 남은 것은 4절의 차이뿐이다. 주의: `-State` JSON 은 `powershell -File` 로 넘기면 따옴표가 벗겨지므로 같은 셸에서
`& .\scripts\e2e-compare.ps1 -State $json` 으로 부른다.

- `img/s2-grid/GridEditor-start-before.png` — 처음 상태(첫 카드 고치기 전)
- `img/s2-grid/GridEditor-start-after.png` — 처음 상태 · `-State` 없음
- `img/s2-grid/GridEditor-merged-after.png` — 오른쪽 아래 2×2 병합 + 알림 · `-State '{"merges":[[0,0,2,2],[2,2,2,2]],"hist":[{"rows":4,"cols":4,"merges":[[0,0,2,2]]}],"sel":[],"toast":"2×2 로 병합함 · 카메라 1대 숨김"}'`
- `img/s2-grid/GridEditor-confirm-after.png` — 같은 판에서 알림 ✕ → [취소] → 확인 줄 · `-State '{…같은 merges · hist · sel…,"toast":"","confirm":true}'`
- `img/s2-grid/GridEditor-confirm-light-after.png` — 같은 판 밝은 테마 · 위에 `"theme":"light"`

## 6. 다룬 SB 흐름 · 시나리오(헤디드 — 이 카드에서는 돌리지 않음: 실서버 · 더미 카메라 · 실제 창이 필요하고 같은 PC 에서 다른 작업이 함께 돈다)
- SB2 — `apps/nvr-client/e2e/scenarios/s2-grid-merge.json`(프리셋 → 끌어 고르기 → 병합 → Ctrl+Z → Ctrl+M → 적용 → 라이브 반영)
- SB2 — `apps/nvr-client/e2e/scenarios/s2-grid-cancel.json`(취소 확인 줄 · ⚠ 기호 · 계속 편집 · 확인 줄이 뜬 채 되돌리기(건수만 줄음) · 버리고 닫기)
- 3차: 두 SB2 시나리오의 고정 `pause` 를 조건 대기(확인 줄 글 · S2-toast 보임)로 바꿨다.
- SB8 — `apps/nvr-client/e2e/scenarios/s2-sb8-rotation.json` — 순환 설정 바꾸기 · Ctrl+Z · 적용 · 다시 열어 확인 · 되돌려 적용, 그리고
  새 빈 탭(순환 포함 · 15초)으로 순환을 켜(S1-05) 머무는 시간 뒤 다음 탭으로 넘어가고(S1-13 사라짐) 한 바퀴 돌아오는지 조건 대기로
  확인한 뒤 순환을 끄고 탭을 닫는다. 고정 pause 없음. 이벤트 · 입력 멈춤과 분리 창 순환은 라이브 순환(S1, 공용) 쪽 시험 몫으로 이 시나리오에 없다.
