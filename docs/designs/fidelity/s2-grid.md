# S2 그리드 편집 · 셀 병합 · 탭 순환 — 대조 기록

## 1. 기준
- 보드: `GridEditor.dc.html`(canvas.json "S2 그리드 편집 · 셀 병합 · 탭 순환") · 캔버스 1440×900 · 배율 1(offscreen grab 96 dpi)
- 문서: 설계 문서 "S2 그리드 편집"(S2-01~S2-08 · 규칙) · 공통 규칙(화면 상태 · 권한 · 위험 동작 · 색과 의미) ·
  디자인 시스템(버튼 3종 · 토큰 · 아이콘 · 글자 척도) · canvas.json 메모 `n_s2`
- 클라이언트: 브랜치 `cs/s2-grid`(기준 client-batch e27a3c7). 화면 PNG = `tests/screens_grid_editor/grid_editor_grab_test.cpp`
  (`QT_QPA_PLATFORM=offscreen` · `QT_QPA_FONTDIR=C:\Windows\Fonts` · `NVR_TEST_GRAB_DIR=<폴더>` 로 ctest) — 캔버스 처음 상태와 같은 가짜
  데이터(탭 4개 · 4×4 + 왼쪽 위 2×2 병합 · 카메라 11대 · 서버 버전 7 · 오른쪽 아래 2×2 자리 선택)를 1440×900 주 창에 띄운다.
- 비교: `scripts/e2e-compare.ps1 -Board GridEditor -Client <png> [-State '{"confirm":true,…}']`

## 2. 요소 대조표
| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` 도움말 | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| S2-08 | 머리(제목 · 탭 칩 · 요약 · 숨김 · ? · 바꾼 내용 · 되돌리기 · 취소 · 적용) | 있음 | 같음 | 44 | 요약 글이 다름(4절) | tb · ln · tx3 · ac | 숨김 = Badge Warning(▲ 아이콘 + "숨김 n대") | 있음 — 제목 "S2 그리드 편집 · S2-08 머리 · 저장" | 고침 | ? 제목에 요소 ID · 자세히 "이 창에" 로 캔버스와 같게 |
| S2-08-confirm | 취소 확인 줄 | 있음 | 머리 아래 | 44 | "바꾼 내용 n건을 버릴까요?" · [계속 편집] [버리고 닫기] | wb · wl · evt | ⚠(warning 아이콘) + 글자 | — | 고침 | 기호가 없던 것을 더함 |
| S2-08-error | 저장 실패 줄 | 있음(캔버스에 상태 보기 없음 — 공통 규칙) | 머리 아래 | 44 | "저장 실패 · 바꾼 내용 n건 유지 · 연결되면 다시 올립니다" · [버리기] [다시 시도] | bb · bl · rect | ✕(x-circle-fill) + 글자 | 머리 ? 자세히 | 고침 | [버리기] 없던 것을 더함(공통 규칙 "다시 시도 · 버리기") |
| S2-08-switching | 서버 전환 중 줄 | 있음(공통 규칙) | 머리 아래 | 44 | "서버 전환 중 · 적용한 내용은 전환이 끝나면 보냅니다" | wb · wl · evt | ⟳(arrows-clockwise) + 글자 | — | 고침 | 새로 만듦 |
| S2-08-foot | 서버 버전 | 있음 | 오른쪽 패널 맨 아래 | 36 | "서버 버전 n · 시각 저장" | tx3 · okt · ln | ✓ 저장됨(check-circle-fill okt) · ⟳ 저장 대기 · ✕ 저장 실패 | — | 고침 | ✓ 기호가 없었다 |
| S2-01 | 프리셋 9종 | 있음 | 왼쪽 200 | 버튼 36 · 간격 6 | 1 · 2×2 · 3×3 · 4×4 · 5×5 · 1+5 · 1+7 · 1+12 · 2+8 + 썸네일 36×22 | pn · ln2 · acb/ac/act(켜짐) | 켜짐 = 채움 + 굵게 | 있음 "S2-01 프리셋" | 고침 | 버튼 높이 28→36(QSS min/max-height), 머리 여백 · 아래 선 |
| S2-02 | 행 · 열 | 있음 | 가운데 줄 왼쪽 | 28 정사각 | − 값 + | ln2 · tx | 끝(1 · 8)에서 비활성 | 있음 "S2-02 행 · 열" | 고침 | − · + 가 좌우 여백 12 에 잘려 "·" "ı" 로 보이던 것 |
| S2-03 | 칸 그리드 · 선택 · 병합 | 있음 | 가운데 | 그리드 간격 4 · 칸 모서리 5 | "R1 C1" · "2×2"(고정폭 11) · 카메라 이름 · "빈 칸" | rs · ln · pn · sel · ac(선택 2px) · ln3(병합) · tx4 | 선택 = 테두리 + 접근 이름 "· 선택됨" | 있음 "S2-03 칸 선택 · 병합" | 고침 | 칸 자리 글꼴 → monoFont, 자세히 "병합 해제(S2-04)" |
| S2-03-merge | 병합 | 있음 | 같음 | 28 | 병합 | 2칸 이상이면 주 버튼(ac) · 아니면 비활성 | — | — | 같음 | |
| S2-04 | 병합 해제 · 선택 해제 | 있음 | 같음 | 28 | 병합 해제 · 선택 해제(고스트) | ln2 · tx2 | 선택이 없으면 비활성 | S2-03 ? 안 | 같음 | |
| S2-03-count | 선택 n칸 | 있음 | 줄 오른쪽 끝 | — | "선택 n칸" | tx3 | — | — | 같음 | |
| S2-05 | 탭 설정 | 있음 | 오른쪽 300 | 입력 28 | 이름 · 순환에 포함 · 머무는 시간(15초 · 30초 · 1분) | pn · bg · ln3 | — | 있음 "S2-05 탭 설정" | 고침 | 머리 여백 10 · 12 · 아래 선 |
| S2-06 | 순환 규칙 | 있음 | 같음 | — | 4줄 + "이 사용자 전체" | tx · tx3 | 끌 수 없는 규칙은 비활성 체크 | 있음 "S2-06 순환 규칙" | 고침 | 머리 위 · 아래 선 |
| S2-07 | 순환 순서 | 있음 | 같음 | 줄 32 · 간격 6 | 이름 · 머무는 시간 · "제외" | bg · ln · ac(편집 중) · ln3 점선(제외) | 제외 = 점선 + "제외" 글자 | 있음 "S2-07 순환 순서" | 같음 | |
| 토스트 | 되돌리기 토스트 | 있음 | 다름(4절) | 360 | "프리셋 2×2 적용함" 등 + [되돌리기] | pn · ln3 | — | — | 남김 | |

### 핸들러 대조(DCLogic → 클라이언트)
| 캔버스 핸들러 | 상태 전환 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|
| `p.pick` | 같은 모양이 아니면 commit(rows · cols · merges) · 토스트 "프리셋 X 적용함" · sel=[] | `applyPreset` → `GridDraft::applyPreset` | 됨 | EditWithButtonsKeysAndCancelConfirm · PresetAndResize… |
| `rowsUp/rowsDown/colsUp/colsDown` | 1~8 로 맞춰 commit · "행 R · 열 C (· 병합 n개 풀림)" | `resizeGrid` | 됨(끝에서는 버튼 비활성) | HandlersMatchCanvasLogic · PresetAndResize… |
| `c.toggle` | 칸의 자리 전부를 넣거나 뺌 | `GridCanvas::toggle`(누르기 · Space · 끌기) | 됨 | CanvasClickTogglesAndDragSelectsRectangle |
| `merge`(doMerge) | 2칸 이상 → 감싸는 직사각형 · 걸친 병합 흡수 · "R×C 로 병합함" | `mergeSelection` · Ctrl+M | 됨(밀려난 카메라는 "· 카메라 n대 숨김") | MergeUsesMinimalRectangle… · EditWithButtons… |
| `unmerge` | 선택이 걸친 병합 풀기 · "병합 n개 해제함" | `unmergeSelection` · Ctrl+Shift+M | 됨 | EditWithButtons… |
| `clearSel` | sel=[] | `S2-04-clear` | 됨 | HandlersMatchCanvasLogic |
| `undo` | 앞 판 · hist-1 · sel=[] · toast='' | `undo` · Ctrl+Z · 토스트 [되돌리기] | 고침(선택도 비움) | HandlersMatchCanvasLogic |
| `closeToast` | toast='' | Toast ✕ 대신 10초 뒤 · 다음 작업 때 닫힘 | 남김(공용 Toast 에 ✕ 없음) | — |
| `askCancel` | confirm=true(바꾼 게 있을 때만 — 없으면 바로 닫기 링크) | `requestCancel` · Esc | 됨 | HandlersMatchCanvasLogic · IntentOpens… |
| `keepEditing` | confirm=false | `S2-08-keep` · 확인 중 Esc | 됨 | EditWithButtons… |
| 버리고 닫기(링크) | 라이브로 | `S2-08-discard` → `closed(false)` | 됨(저장 실패 뒤면 적용 전 판으로 되돌림) | SaveFailureDropAsksAndRevertsModel |
| 적용(링크) | 라이브로 | `apply` · Ctrl+Enter → LayoutSync 저장 → 닫힘 | 됨 | ApplySaves… · ApplyWithoutSync… |
| `setTheme` | 테마 | AppBar(공용) | 됨 | grab 시험(밝은 테마) |

## 3. 화면 상태 대조표
| 상태 | 클라이언트에서 띄운 방법 | 같음/다름 | 판정 | 메모 · 이미지 |
|---|---|---|---|---|
| 불러오는 중 | 해당 없음 — 편집은 이미 받아 둔 레이아웃 모델로 바로 열린다. 카메라 이름만 `GET /cameras` 로 늦게 채우고 그 전에는 id | — | 같음 | |
| 빈 상태 | 카메라 없는 칸 = "빈 칸"(tx4) · 탭이 없으면 열지 않고 알림 "편집할 탭이 없다" | 같음 | 같음 | |
| 오류 | 카메라 이름을 못 받으면 id 로 보인다(편집은 계속) | — | 같음 | |
| 권한 없음 | 해당 없음 — S2 는 본인 레이아웃(설계 문서 화면 표 "본인 레이아웃") | — | 같음 | |
| 서버 전환 중 | `setServerSwitching(true)`(SessionManager Reconnecting) → ⟳ 띠, 적용하면 "전환 뒤 보냄" · 취소 · 되돌리기 잠김 · 제한 시간 멈춤, 끝나면 바로 flush | 캔버스에 상태 보기 없음 | 고침 | ServerSwitchingDefersSaveUntilSwitchEnds |
| 저장 실패 | 끊긴 채 적용 → 제한 시간 뒤 ✕ 띠 · [다시 시도] · [버리기](확인 줄 → 적용 전 판) · 바닥 ✕ | 캔버스에 상태 보기 없음 | 고침 | ApplySaves…Retry · SaveFailureDropAsksAndRevertsModel |
| 위험 동작 | 레이아웃 변경은 확인 대신 10초 되돌리기 토스트 + Ctrl+Z(공통 규칙) · 편집 버리기만 확인 줄 | 같음 | 같음 | |

## 4. 남긴 차이와 이유
| 요소 ID | 차이 | 이유 |
|---|---|---|
| S2-08-summary | 캔버스 "칸 13 · 병합 1", 클라이언트 "4×4 · 칸 13 · 병합 1" · 본문 글꼴 tabular(캔버스 mono) | 설계 문서 S2-08 "요약(행 · 열 · 병합 · 칸)" · 공통 규칙 "바뀌는 숫자는 본문 글꼴 tabular" · E2E s2-grid-merge 계약 |
| S2-02 값 · S2-07 머무는 시간 | 캔버스 mono, 클라이언트 tabular 본문 | 같은 공통 규칙(바뀌는 숫자) |
| S2-08 제목 | 캔버스 14px, 클라이언트 t-md 15 | 디자인 시스템 글자 척도에 14 없음 |
| S2-01 자세히 | 캔버스 "라이브 툴바", 클라이언트 "라이브 도구줄" | 디자인 시스템 용어(도구줄) |
| S2-01 | 썸네일과 글자 사이 캔버스 10, 클라이언트 Qt 스타일 기본(약 4) | QPushButton 아이콘-글자 간격은 QSS 로 못 정함(공용 버튼 부품) |
| 토스트 | 캔버스는 그리드 아래 가운데 · ✕ 닫기, 클라이언트는 화면 오른쪽 아래 · [되돌리기] 만 | 공용 부품 — Toast: 디자인 시스템 "오른쪽 아래 · 최대 3개" 배치, ✕ 닫기 없음 |
| S2-05 · S2-06 체크 상자 | 캔버스 브라우저 상자, 클라이언트 ✓ 표시 | 공용 부품 — 앱 QSS 의 QCheckBox::indicator |
| S2-08-undo | 아이콘을 화면이 직접 그림 | 공용 부품 — 아이콘 모음에 되돌리기(arrow-u-up-left) 없음 |
| 머리 | 캔버스 상단 바 "NVR Client", 클라이언트 "Open NVR" · 배지 값 | 공용 부품 — AppBar(제목 · 리소스 값은 실행 환경) |

## 5. 전후 이미지
- `img/s2-grid/GridEditor-start-before.png` — 처음 상태(고치기 전: 패널 머리 여백 0 · − + 글자 잘림 · 프리셋 버튼 28 · ✓ 없음)
- `img/s2-grid/GridEditor-start-after.png` — 처음 상태(고친 뒤)
- `img/s2-grid/GridEditor-confirm-after.png` — 병합 1건 뒤 [취소] → 확인 줄(캔버스 `-State '{"confirm":true,"hist":[…],"sel":[]}'`)

## 6. 다룬 SB 흐름 · 시나리오(헤디드 — 이 카드에서는 돌리지 않음)
- SB2 — `apps/nvr-client/e2e/scenarios/s2-grid-merge.json`(프리셋 → 끌어 고르기 → 병합 → Ctrl+Z → Ctrl+M → 적용 → 라이브 반영)
- SB2 — `apps/nvr-client/e2e/scenarios/s2-grid-cancel.json`(취소 확인 줄 · ⚠ 기호 · 계속 편집 · 버리고 닫기) — 기호 · 글 확인 단계 더함
- SB8 — `apps/nvr-client/e2e/scenarios/s2-sb8-rotation.json`(새 — 순환 포함 · 분리 창 순환 · Ctrl+Z · 적용 · 다시 열어 확인 · 되돌려 적용)
