# c10 — S3 분리 창 · 멀티 모니터 배치 (다시 시도)

> 앞 시도 t-20261025-033517-650d(커밋 6ad0029)가 factory 통합 가지에 병합된 뒤 검사 1건 실패로 되돌려졌다(3dfb446).
> 이번 시도: 그 파일들을 `git show 6ad0029:<경로>` 로 그대로 되살리고, 시간에 민감한 시험 대기를 조건 대기로 바꿨다(DECISIONS 9).
> 아래 "진행" 이하는 앞 시도의 기록이며 코드는 같다. 이번 세션 검증은 맨 아래 "이번 시도 검증".

## 목표
`monitors.arrange` 의도 · Ctrl+Shift+W 가 여는 창 배치 화면(objectName `S3`)을 캔버스 `docs/designs/wireframes/MultiMonitor.dc.html` 과
설계 문서 S3 대로 만든다. S3-01 모니터 배치도 · S3-02 창 목록(이번 실행 결과) · S3-03 탭 오른쪽 클릭 메뉴용 동작을 ActionRegistry 에 등록.
기존 monitors/ 의 WindowManager · ScreenSource 공개 API 를 쓰고 부족한 것을 더한다(기존 시험 유지).

## 진행
- [x] 기존 코드 · 캔버스 · 설계 문서 읽기
- [x] WindowManager 에 `sendTab(tab, screen, fullscreen)` · `forgetScreens()` · `windows()`(WindowState) · `screenSource()` 추가. `detachTab` 은 sendTab 위로 다시 씀(동작 같음, step 0 = 메인 창 모니터)
- [x] `screens/multimonitor/arrange_logic` — 모니터 번호(연결 → 기억만 하는 화면) · 해상도 글자 · 결과 글자(시리얼/이름/좌표 일치 · 못 찾음 → 주 모니터 · 창 모드 · 이번 실행에 분리 · 기억 지움)
- [x] `monitor_map` — 배치도(가상 좌표 비율 그대로, 점선 + 빗금 = 연결 안 됨, 창 상자 끌기, 식별 번호)
- [x] `window_actions` — S3-03 동작 등록
- [x] `arrange_screen` — 화면(머리 · 기억 지우기 확인 · 주 모니터로 옮김 알림 · 배치도 · 창 목록 · 모니터 정보 · 탭 메뉴), install.cpp
- [x] 시험 `tests/monitors`(4개 추가) · `tests/screens_multimonitor`(6개)
- [x] E2E 시나리오 `e2e/scenarios/s3-arrange.json`(비교 이미지 S3) · `s3-tab-menu.json`
- [x] offscreen 화면을 캔버스와 나란히 비교 → `.harness/t-20261025-042840-20ab/compare-S3-offscreen.png`(앞 시도에서 만든 것을 옮겨 둠)
- [ ] 헤디드 E2E 실행 · `data/e2e/compare/s3-arrange-S3.png` — 돌리지 않음(남은 일)

## S3-03 동작 id(탭 바 메뉴는 c6 이 id 로 붙인다)
| id | 이름 | 키 | 범위 |
|---|---|---|---|
| `window.detach.new` | 현재 탭을 새 창으로 분리(메인 창 모니터) | Ctrl+Shift+N | 그리드 |
| `window.send.1` … `window.send.4` | 현재 탭을 모니터 N 으로 보내기 | — | 그리드 |
| `window.send.fullscreen` | 보낸 뒤 전체 화면(체크형, client.ini) | — | 전역 |
| `monitors.arrange` | 창 배치(의도 monitors.arrange) | Ctrl+Shift+W | 전역 |
| (기존) `window.detach.next` · `window.detach.prev` · `tab.rename` | 다음/이전 모니터로 분리 · 이름 바꾸기 | Ctrl+Shift+→/← · F2 | 그리드 |
- 대상 탭: `QAction::data()` 의 탭 id(쓰고 나면 비움), 없으면 활성 탭.
- `window.send.N` 동적 속성 `connected`(bool) · `monitorName` — 메뉴는 connected 가 거짓이면 흐리게 + "연결 안 됨".
- 그리드 편집 · 순환에서 빼기는 c6 메뉴에 이미 있다(의도 grid.edit · LayoutModel::setTabInRotation).

## 코드 위치 · objectName
- `apps/nvr-client/src/monitors/window_manager.{h,cpp}` — 새 API.
- `apps/nvr-client/src/screens/multimonitor/` — arrange_logic · monitor_map · window_actions · arrange_screen · install.cpp.
- objectName: `S3` · `S3-head`(`-monitors` `-windows`) · `S3-close` · `S3-01`(배치도, 속성 monitorCount) · `S3-01-<n>`(속성 connected · primary · windows)
  · `S3-01-<n>-no`(식별 큰 번호) · `S3-01-win-main` · `S3-01-win-<창 id>`(속성 tab · moved) · `S3-01-identify` · `S3-identify-<n>`(실제 모니터 위 번호 창)
  · `S3-01-detail-name|state|serial|res|windows` · `S3-02`(속성 windows · results) · `S3-02-table` · `S3-03`(메뉴) · `S3-03-tab|detach|send-<n>|send-<n>-note|fullscreen|rename|edit|rotation`
  · `S3-04`(주 모니터로 옮김 알림) · `S3-04-text|detail` · `S3-06-forget|confirm|cancel|yes|save`.
- 끌기: 실제 마우스는 놓기가 잡은 창 상자로 와서 전역 좌표 아래 모니터를 찾고, 시험 드라이버의 합성 끌기는 놓기가 모니터 상자로 온다 — 둘 다 받는다.
- 결정은 `DECISIONS.md`(메뉴 미등록 · 보내기 동작 4개 · data 로 탭 · 전체 화면 기억 · 기억 지우기 뜻 · 역할 빠짐 · 저장 글자 · 메인 결과).

## 검증(이 세션에서 돌린 것)
- 빌드: `$TEMP/build.ps1`(cmake 구성 + `cmake --build build/check --config Release --target …`).
- `build/check/bin/Release/nvr_client_monitors_test.exe` → 19개 통과(기존 15 + 새 4).
- `build/check/bin/Release/nvr_client_screens_multimonitor_test.exe` → 6개 통과.
- 주의: offscreen 플랫폼은 전체 화면 창을 가짜 화면이 아니라 자기 화면에 둔다 — 위치 검사는 창 모드로, 전체 화면은 isFullScreen 만 본다.
- 화면 비교: 임시 시험으로 1440×900 주 창(캔버스와 같은 데이터: DELL 주 · LG 연결 · Samsung 기억만, w2 주차장 3×3 → LG, w3 야간 순찰 → 못 찾음)을 찍고
  `scripts/e2e-compare.ps1 -Board S3 -Client $TEMP/s3-offscreen.png -Out $TEMP/compare-S3.png -Scale 1` → 열어 봄. 임시 시험은 지웠다.
  - 같음: 머리(창 배치 · 모니터 2/3 연결 · 창 3 · ? · 저장 글자 · ? · 식별 · 기억 지우기 · 닫기) · 주황 알림 줄(⚠ 분리 창 1개를 주 모니터로 옮김 + 자세히)
    · 배치도(주 모니터 상자 강조 테두리 · 메인 · w3 점선 창 상자 · LG 상자 w2 · Samsung 점선 주황 + 빗금 · 연결 상태 줄) · 창 목록(메인/w2/w3, w3 줄 주황 배경 · 결과 ⚠)
    · 오른쪽 모니터 정보(상태 · 시리얼 · 해상도 · 창) · 탭 메뉴(새 창으로 분리 · 모니터 N 로 보내기 + 이름/연결 안 됨 · 보낸 뒤 전체 화면 ✓ · 이름 바꾸기 · 그리드 편집 · 순환에서 빼기).
  - 다름: ① 오른쪽 "역할 [일반][알람 모니터]" 없음(DECISIONS 6). ② 배치도 상자가 캔버스보다 크다(영역에 맞춰 비율 확대). ③ 메인 줄 결과 "—"(캔버스 ✓ 시리얼 일치, DECISIONS 8).
    ④ 캔버스의 "⚑ 알람" 태그 없음(역할 빠짐). ⑤ offscreen 글꼴은 네모라 글자 폭은 헤디드에서 다시 봐야 한다. ⑥ w2 는 전체 화면 대신 창 모드로 찍었다(offscreen 제약).
- 전체 검사: 아래.

## 전체 검사
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → exit 0, `100% tests passed, 0 tests failed out of 740`(새 시험 포함, 끌어 옮기기 끝 수정 · 임시 비교 시험 삭제 뒤에 돌림).

## 남은 일
- 헤디드 E2E: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e.ps1 -Scenario "apps/nvr-client/e2e/scenarios/s3-*.json"` → `data/e2e/compare/s3-arrange-S3.png` 를 열어 본다.
  돌리지 않은 이유: e2e 프리셋 전체 빌드 · 데모 서버 · 더미 카메라 · 실제 창이 필요하고 본 체크아웃에서 돌고 있는 서비스와 겹칠 수 있다(c6 · c9 와 같음).
  시나리오는 실제로 분리하지 않는다 — 분리 창은 서버 레이아웃에 남아 다음 시나리오에 섞인다(드라이버에 창 닫기 명령이 생기면 분리 · 끌기 시나리오를 더한다).
- c6: 탭 바 메뉴에 위 동작 id 를 `setData(tab)` 해서 붙이기(DECISIONS 3).
- app_test 단언이 풀리면 "창" 메뉴에 `monitors.arrange`(DECISIONS 1).
- 모니터 역할 · 알람 모니터(DECISIONS 6), 복원 때 "분리 창 n개를 주 모니터로 옮김" 알림(지금은 이 화면의 알림 줄에만).

## 이번 시도 검증(t-20261025-042840-20ab)
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → exit 0, `100% tests passed, 0 tests failed out of 740`
  (병합 판과 같은 트리 + 시험 대기 수정). 즉 병합 뒤 실패는 이 트리에서 재현되지 않았다.
- 부하 시험 `bash .harness/t-20261025-042840-20ab/stress.sh` — monitors · screens_multimonitor 시험을 각 6개 동시 × `--gtest_repeat=5`
  → 실패 0, 모든 로그 PASSED 5회.
- 바꾼 곳: `tests/screens_multimonitor/multimonitor_test.cpp` — "창 2" 글자와 끌어 놓은 창 상자 부모를 `test::waitFor` 로, 끌기 전에 `windowsChanged` 를 `QSignalSpy` 로 기다림.
- 헤디드 E2E 는 이번에도 돌리지 않았다(위 "남은 일" 과 같은 이유).
