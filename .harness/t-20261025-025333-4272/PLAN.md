# c9 — S2 그리드 편집 · 셀 병합 · 탭 순환

## 목표
`grid.edit {tab}` 의도가 여는 편집 화면(objectName `S2`)을 캔버스 `docs/designs/wireframes/GridEditor.dc.html` 과 설계 문서 S2 대로 만든다.
S2-01 프리셋 9종 · S2-02 행/열 1~8 · S2-03 칸 선택 · 병합(최소 직사각형 · 안쪽 병합 흡수) · S2-04 병합 해제 · S2-05 탭 설정 ·
S2-06/07 순환 규칙 · 순서 · S2-08 머리(요약 · 숨김 n대 · 바꾼 내용 n건 · [취소][적용] · 서버 버전) · 병합 시 카메라 규칙.
적용은 LayoutModel → LayoutSync(PUT /me/layout), 실패 시 편집 유지 + 다시 시도.

## 진행
- [x] 기존 코드 · 캔버스 · 설계 문서 읽기
- [x] grid_engine 순수 함수 3개 추가: `mergeArea`(최소 병합 영역) · `fillEmpty`(빈 칸 채우기) · `mergeKeeping`(왼쪽 위 유지 · 나머지 빈 칸으로) + 시험 3개
- [x] `screens/grid_editor/grid_draft.*` — 작업본(되돌리기 목록 = 바꾼 내용 n건, 숨김 카메라, 모델에 덮어쓰기 applyTo)
- [x] `screens/grid_editor/grid_canvas.*` — 칸 위젯(`S2-03-<행>-<열>`, 속성 selected · camera · span) · 누르기/끌기/Space 선택
- [x] `screens/grid_editor/grid_editor.*` — 화면 전체(머리 · 확인 줄 · 실패 줄 · 프리셋 · 행열 · 병합 · 탭 설정 · 순환 규칙 · 순서 · 서버 버전 · 키)
- [x] `install.cpp` — `grid.edit` 의도 등록(탭 비면 활성 탭, 이미 열려 있으면 그것을 앞으로)
- [x] 시험 `tests/screens_grid_editor/grid_editor_test.cpp` 9개
- [x] E2E 시나리오 `e2e/scenarios/s2-grid-merge.json` · `s2-grid-cancel.json`
- [x] offscreen 화면을 캔버스와 나란히 비교(아래)
- [ ] 헤디드 E2E 실행 · `data/e2e/compare/s2-*-S2.png` — 돌리지 않음(남은 일)

## 코드 위치 · 구조
- `apps/nvr-client/src/layout/grid_engine.{h,cpp}` — 새 순수 함수(기존 함수 · 시험은 그대로).
- `apps/nvr-client/src/screens/grid_editor/`
  - `grid_draft` — 위젯 없는 편집 상태. 바꾸는 함수마다 앞 판을 쌓는다. 프리셋 9종 표(`editorPresets`)도 여기.
  - `grid_canvas` — 칸 그리기 · 선택. 시험 드라이버의 끌기(press 는 from, release 는 to 로 감)와 실제 마우스(잡기) 둘 다 받는다.
  - `grid_editor` — 화면. 주 창(overlayParent)의 자식으로 AppBar 아래를 덮는다. 키는 ShortcutOverride 로 주 창의 같은 키 동작(live.undo Ctrl+Z)보다 먼저 받는다.
  - `install.cpp` — 의도 등록.
- objectName: `S2` · `S2-08`(머리) · `S2-08-tab|summary|hidden|dirty|undo|cancel|apply|confirm|keep|discard|error|retry|version`
  · `S2-01`, `S2-01-<1|2x2|3x3|4x4|5x5|1+5|1+7|1+12|2+8>` · `S2-02-rows|cols|rows-up|rows-down|cols-up|cols-down`
  · `S2-03`(칸 그리드) · `S2-03-<r>-<c>` · `S2-03-merge` · `S2-03-count` · `S2-04`(병합 해제) · `S2-04-clear`
  · `S2-05`(머리) · `S2-05-name|rotation|dwell` · `S2-06`, `S2-06-event|input|windows|alarm` · `S2-07`(순서 목록).
- 결정은 `DECISIONS.md`(덮개 위치 · 숨김 키 `hidden` · 순환 규칙 키 · 적용/실패 판정 · 덮어쓰기 범위 · 병합 빈 왼쪽 위 · 끌기 뜻).

## 검증(이 세션에서 돌린 것)
- 빌드: `$TEMP/build.ps1`(= `cmake --build build/check --config Release --target …`). 새 시험 폴더는 `cmake -S . -B build/check` 다시 구성 후 들어간다.
- `nvr_client_layout_test` → 41개 통과(새 grid_engine 시험 3개 포함).
- `nvr_client_screens_grid_editor_test` → 9개 통과.
- 전체 `scripts/check.ps1` → 결과는 아래 "전체 검사".
- 화면 비교: 임시 시험으로 1440×900 창(캔버스와 같은 데이터: 4×4 · 왼쪽 위 2×2 병합 · 카메라 11대 · 오른쪽 아래 4칸 선택 · 탭 4개 · 서버 버전 7)을 PNG 로 찍고
  `scripts/e2e-compare.ps1 -Board S2 -Client $TEMP/s2-offscreen.png -Out $TEMP/compare-S2.png -Scale 1` 로 나란히 놓고 열어 봄. 임시 시험은 지웠다.
  - 처음 비교에서 순서 목록(S2-07)이 비어 보이는 버그를 찾아 고쳤다(모델 신호를 막은 채 다시 채워 뷰가 행을 몰랐음).
  - 같음: 머리 줄(제목 · 탭 칩 · 요약 · ? · 바뀐 내용 · 되돌리기 · 취소 · 적용) · 왼쪽 프리셋 9종 썸네일 · 행/열 ± · 병합(주 버튼) · 병합 해제 · 선택 해제 · 선택 n칸 · 칸(R C 위치 · 2×2 · 카메라 · 빈 칸 · 선택 테두리) · 오른쪽 탭/순환/순서(점선 = 제외 · 강조 = 편집 중 탭 · 머무는 시간) · 아래 서버 버전.
  - 다름: ① 주 창에 AppBar 아래 메뉴 줄이 있어 편집 영역이 그만큼 낮다. ② 서버 버전 줄은 저장 시각을 이 화면에서 저장했을 때만 붙인다(캔버스 "✓ … 14:31 저장"). ③ 토스트는 공용 Toast 라 오른쪽 아래(캔버스는 그리드 아래 가운데). ④ offscreen 글꼴은 네모라 글자 폭은 헤디드에서 다시 봐야 한다.

## 전체 검사
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → exit 0, `100% tests passed, 0 tests failed out of 697`(Disabled 표시 시험은 원래부터 꺼져 있던 것).

## 남은 일
- 헤디드 E2E: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e.ps1 -Scenario "apps/nvr-client/e2e/scenarios/s2-*.json"` → `data/e2e/compare/s2-grid-merge-S2.png` · `s2-grid-cancel-S2.png` 를 열어 본다.
  이번에는 돌리지 않았다: e2e 프리셋 전체 빌드 · 데모 서버 · 더미 카메라 · 실제 마우스가 필요하고 본 체크아웃에서 돌고 있는 서비스와 겹칠 수 있다(c6 와 같은 이유).
- 라이브(c6)가 `hidden` · `pause_on_input` · `rotate_windows` 를 읽게 하기(DECISIONS 2 · 3).
- 기반 쪽: res/icons 에 되돌리기 아이콘(Phosphor `arrow-u-up-left`)이 생기면 `undoGlyph` 대신 themedIcon. LayoutSync 에 저장 실패 신호가 생기면 시간 초과 대신 그것으로(DECISIONS 4).
- 순서 목록의 키보드 순서 바꾸기(지금은 끌기만).
