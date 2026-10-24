# PLAN — c9 멀티 모니터 창 관리(탭 분리 · 화면 식별 · 복원) · 계약 12

## 목표
`apps/nvr-client/src/monitors/` 에 PRD R9.6 · R11 windows[] 를 구현한다: 화면 식별(ScreenRef · resolveScreen) ·
WindowSpec JSON · WindowManager(탭 분리 · 되붙임 · 복원 · 모니터 빠짐/돌아옴 · 300 ms 디바운스 windowsChanged).
시험은 `apps/nvr-client/tests/monitors/`(실행 파일 `nvr_client_monitors_test`).

## 진행
- [x] 명세 읽기(`git show main:docs/prds/…` R9.6 · R10 · R11, 디자인 S3 · SB7), c7 레이아웃 코드 관례 확인
- [x] `monitors/screen_ref.h/.cpp` — ScreenRef · WindowSpec · describe · resolveScreen · JSON
- [x] `monitors/screen_source.h/.cpp` — ScreenSource(얇은 추상, 시험에서 가짜 목록) · QtScreenSource
- [x] `monitors/window_manager.h/.cpp` — WindowManager
- [x] `tests/monitors/monitors_test.cpp`
- [x] 빌드(/W4 경고 0) · 시험 통과 · 전체 check.ps1

## 구조(새로 온 사람용)
- `ScreenRef{serial,name,index,geometry,extra}` ↔ `{"serial","name","index","geometry":[x,y,w,h]}` — 빈 값은 쓰지 않는다, 모르는 키 보존.
- `WindowSpec{id,kind,tab,screen,fullscreen,rect?,extra}` ↔ R11 windows[] 원소. `rect` 는 선택 키(창 모드 자리, 가상 데스크톱 좌표).
- `resolveScreen(want, screens, primary)` → `{index, match}`: Serial → Name(여럿이면 index → 중심 거리) → Geometry(정확히 같음) → Primary(못 찾음).
- `WindowManager(ScreenSource*, QWidget* main, ContentFactory)`:
  - `detachTab(tab, ±1)` 새 창 = 메인 창 화면 기준 다음/이전(순환), 이미 분리 = 그 창 화면 기준으로 옮김. 새 창은 대상 화면 80% 가운데 창 모드.
  - `reattach(tab)` / 사용자가 창 닫음 → `tabReattached(tab)`.
  - `restore(json)` → resolveScreen 으로 같은 화면 · rect(화면 기준 오프셋으로 옮김) · fullscreen. 못 찾으면 주 모니터 창 모드 + displaced(spec 은 원래 값 유지).
  - `ScreenSource::changed`(screenAdded/Removed) → 기억한 화면이 없어진 창은 주 모니터로(displaced), 돌아오면 원래대로.
  - 창 Move/Resize/WindowStateChange · 되붙임 → 300 ms 뒤 `refresh()`(창 위치로 spec 갱신, displaced 가 주 모니터에 있으면 건드리지 않음) → `windowsChanged()`.
- 결정 사항은 `DECISIONS.md`.

## 조립(c11)에 알릴 것
- `QtScreenSource screens; WindowManager mgr(&screens, mainWindow, factory)`; 시작 때 `mgr.restore(model->layout().windows)`,
  `windowsChanged → model->setWindows(mgr.toJson())`, `tabReattached` → 메인 창에서 그 탭을 다시 보여 줌.
  `Ctrl+Shift+→/←` = `detachTab(현재 탭, ±1)`.
- 분리 창은 `WA_QuitOnClose=false` — 메인 창을 닫으면 앱이 끝나고 분리 창은 WindowManager 소멸자에서 지워진다(신호 없음 → 기억 유지).
  `QApplication::closeAllWindows()` 로 끝내면 분리 창마다 Close → tabReattached 가 나가 기억이 지워지므로 쓰지 않는다.

## 검증(이 세션에서 돌린 것)
- 변경 전 기준 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 8, "98% tests passed, 6 tests failed out of 389"
  (MediaServerTest.LiveLatencyP99IsRecorded · PlaybackTest.TwoCamerasShareOneClock · RtspClientAuth 2개 · RtspClientClose.PublisherStopClosesSession · RtspClientUdp.StreamsOverUdp — 서버 쪽, 이 카드와 무관).
- `cmake -S . -B build/check -G "Visual Studio 17 2022" -A x64 -DNVR_DEPS=D:/workspace_cpp/nvr-deps` 뒤
  `cmake --build build/check --config Release --parallel --target nvr_client_monitors_test` → 오류 0 · `warning C` 0.
- `build/check/bin/Release/nvr_client_monitors_test.exe`(PATH 에 Qt · ffmpeg bin, QT_QPA_PLATFORM=offscreen) → 15/15 통과.
  `--gtest_repeat=10 --gtest_shuffle` → 10회 모두 15/15.
- 변경 뒤 전체 check.ps1 → 종료 코드 8, `warning C` 0, "99% tests passed, 1 tests failed out of 404". 기준 때 실패한 6개는 모두 통과.
  실패 1개 `LivePipeline.ResetClearsSlotAndCounters`(c6 video, pipeline_test.cpp:199 디코딩 10초 대기 시간 초과)는 기준 때 통과했고
  이 카드가 건드리지 않는 코드다. 혼자 `--gtest_repeat=10` → 10/10 통과, ctest `-R "ResolveScreen|WindowSpecJson|WindowManagerTest|FakeScreensTest|LivePipeline|JitterBuffer"` → 26/26 통과
  → 병렬 ctest 부하에서의 흔들림으로 본다.

## 남은 일
- 2차 범위: kind "panel" 창 · 모니터 배치도(S3-01) · 해상도 비율 보정(S3-04) · 알람 모니터(S3-05).
