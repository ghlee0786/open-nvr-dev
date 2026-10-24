# PLAN — c7 레이아웃 모델 · 그리드 엔진 · DnD MIME · 서버 동기화 (factory f-20261024-002920-8040)

## 목표
`apps/nvr-client/src/layout/` 에 계약 10(PRD R11)을 구현하고 `apps/nvr-client/tests/layout/` 에 시험을 둔다.
쓰기 범위: `apps/nvr-client/src/layout/**`, `apps/nvr-client/tests/layout/**`.

계약 전문은 작업 프롬프트에서 잘려 있었다 — `D:/workspace_cpp/nvr/.git/harness/factory/f-20261024-002920-8040/run.json` 의
`plan.contracts` 필드("## 10. 레이아웃(c7)", "## 3. src/common" 의 `common/layout_remote.h`)에서 읽었다.
PRD R11 은 `git show main:docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md` 의 "### R11", 디자인 S1-03 · S1-13 · S2-01~04 · T9.

## 진행
- [x] `layout/layout.h/.cpp` — Cell · Grid · Tab · Layout(계약 그대로, `operator==` 기본), `fromJson` · `toJson` · `tabToJson` · `newTabId`("t"+6자리 16진).
  모르는 키: 최상위 → `Layout.extra`, live 안 → `extra["live"]`, 탭 → `Tab.extra`, grid 안 → `Tab.extra["grid"]`.
  정규화: version 정수 아님 → 0, dwell_s ≤ 0 → 15, 빈 · 겹친 탭 id → 새 id, active_tab 없으면 첫 탭, playback/tree 객체 아님 → {}, windows 배열 아님 → [], shortcuts 문자열 값만.
- [x] `layout/grid_engine.h/.cpp` — normalize(1~16, 범위 밖 버림 · rs/cs 자름 · 겹침 제거(왼쪽 위가 비면 1×1 로 살림) · 빈자리 1×1 · 행 우선 정렬) · cellAt(인덱스) · canMerge · merge(→ 버린 카메라 수 | nullopt) · unmerge · refill · resize(→ 잘린 카메라) · preset 4종 · cellRects(정수 경계 등분, 마지막 칸이 영역 끝) · dropCameras(바꾸기, 넘친 카메라 반환) · dropTile(이동 / swap 교환). 행열 영역 QRect = (x 열, y 행, w 열 수, h 행 수).
- [x] `layout/mime.h/.cpp` — 형식 상수 3개, make*(QMimeData*) / parse*(const QMimeData* → optional). 잘못된 JSON · 필드 → nullopt.
- [x] `layout/layout_model.h/.cpp` — 계약 함수 전부 + `setVersion`(신호 없음) · `dropCameras` · `dropTile`. 실제로 바뀐 때만 해당 신호 + `changed()` 한 번. 탭 삭제 시 active_tab 을 같은 자리(없으면 앞) 탭으로.
- [x] `layout/layout_merge.h/.cpp` — `mergeLayouts(base, local, server)` 탭 단위 3-way + 탭 밖 키 단위.
- [x] `layout/layout_sync.h/.cpp` — 캐시 로드 → fetch → 디바운스 put(If-Match=base.version) → 200/409/Offline/Error 처리, QSaveFile 원자 캐시, 저장 중 변경은 끝난 뒤 한 번 더.
- [x] 시험 `tests/layout/` 4파일 38개(실행 파일 `nvr_client_layout_test`).
- [x] 전체 check.ps1 (결과는 아래 "검증")

## 알아 둘 것(다른 카드 · 다음 사람)
- c11(조립): `LayoutSync(model, restLayoutRemote, QDir(appDataDir()).filePath("layout-cache.json"))` → `start()`. 종료 직전 `flush()`.
- c10(GridView): 칸 배치는 `cellRects(grid, size, gap)`(cells 순서), 드롭은 `parse*Mime` → `model->dropCameras` / `dropTile` / `swapCells`, 탭을 넘는 이동은 `setCellCamera` + `clearCell`.
- `LayoutModel::replace` 는 `fromJson(toJson(l))` 로 정규화한 뒤 `replaced()` · `changed()` 를 낸다. LayoutSync 가 서버 판을 넣을 때의 changed() 는 저장 트리거로 치지 않는다(applying_).
- 409 병합 결과의 conflictMerged 는 409 를 겪을 때마다 낸다(빈 목록일 수 있음) — UI 는 "다른 PC 의 변경과 합쳤습니다" 알림에 쓰고, 목록의 탭은 로컬 판을 고른 탭이다.
- VS 생성기에서 tests/layout 같은 새 폴더를 더하면 `cmake -S . -B build/check` 로 다시 구성해야 대상이 생긴다.

## 검증(이 세션에서 돌린 것)
- 변경 전 기준 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 8, "99% tests passed, 1 tests failed out of 329" — 실패는 `Permissions.RegionInheritanceDenyAndPlaybackLimitOnRestAndMedia`(서버 통합 시험, 이 카드와 무관, 원래 있던 실패).
- `cmake -S . -B build/check -G "Visual Studio 17 2022" -A x64 -DNVR_DEPS=D:/workspace_cpp/nvr-deps` → 구성 성공.
- `cmake --build build/check --config Release --parallel --target nvr_client_layout_test` → 오류 0 · `warning C` 0.
- `build/check/bin/Release/nvr_client_layout_test.exe`(PATH 에 Qt · ffmpeg bin, QT_QPA_PLATFORM=offscreen) → 38/38 통과. `--gtest_repeat=10 --gtest_shuffle` → 10회 모두 38/38.
- 변경 뒤 전체 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, `warning C` 0, "100% tests passed, 0 tests failed out of 367"(layout 38개 포함, ProcessHelper 2개는 원래 Disabled). 기준 때 실패했던 `Permissions.RegionInheritance…` 는 이번엔 3.1초에 통과 — 앞의 실패(54.8초)는 흔들림으로 보인다.

## 남은 일
없음(이 카드 범위). 레이아웃 편집 화면(S2) · 그리드 뷰(c10) · 조립(c11)은 다른 카드.
