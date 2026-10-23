# PLAN — c10 카메라 타일(T1–T9) · 그리드 뷰 · 드래그 앤 드롭 · 스트림 사다리 정책(계약 13) — 재시도

## 목표
`apps/nvr-client/src/gridview/` 에 계약 13 을 구현하고 `apps/nvr-client/tests/gridview/` 에 오프스크린 시험을 둔다.
디자인 문서(main 판) '카메라 타일 상태 T1–T9' · S1-10 · 공통 규칙을 따른다.

## 배경
- 첫 시도(t-20261024-050447-d11e, 커밋 3c11569 → 7e0677b)는 통합 브랜치에 합친 뒤 검사 3건 실패로 되돌려졌다(2e3b37d).
  어느 시험이 실패했는지는 프롬프트에 잘려 있어 알 수 없다. 첫 시도 기록에서는 서버 시험 2건
  (`LiveHub.UnsubscribeFromInsideConsumer` · `MediaServerTest.LiveLatencyP99IsRecorded`)이 부하 때문에 흔들렸다
  — 이 카드가 건드리지 않는 코드다.
- 이번에는 첫 시도 코드(7e0677b 의 gridview 7개 파일)를 그대로 되살리고, 이 카드 시험 가운데 시간에 기대는
  확인 하나를 부하에 강하게 고쳤다. 설계 · 결정은 첫 시도와 같다(DECISIONS.md 1–7, 첫 시도에서 옮김).

## 파일
- `src/gridview/live_source.h/.cpp` — TileState · LiveStatus · LiveHandle · ILiveSource · CameraLabel.
- `src/gridview/tile_widget.h/.cpp` — 순수 함수 `tileStates(LiveStatus, TileFlags)`, TileWidget(VideoWidget + 덧그림 TileOverlay).
- `src/gridview/grid_view.h/.cpp` — GridView, 순수 함수 `needsRestep(QSize current_req, QSize new_px)`.
- `tests/gridview/grid_view_test.cpp` — 시험 13개(가짜 ILiveSource 가 sample_video 프레임을 파이프라인에 넣는다).
  자세한 동작 설명은 첫 시도 PLAN(`git show 3c11569:.harness/t-20261024-050447-d11e/PLAN.md`)과 같다.

## 진행
- [x] 7e0677b 의 `src/gridview/*` · `tests/gridview/grid_view_test.cpp` 복원
- [x] `ResizeIsDebouncedWithHysteresis` 의 "디바운스 전엔 아직 안 알림" 확인을, 실제로 지난 시간(QElapsedTimer)이
      디바운스보다 짧을 때만 하도록 고침 — 병렬 부하로 `qWait(250)` 이 0.5초를 넘기면 거짓 실패가 나던 자리.
- [x] 전체 검사 · gridview 시험 반복 실행

## 확인한 명령 · 결과
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1`(새 build/check, 수정한 시험 포함 빌드) →
  종료 코드 0, `100% tests passed, 0 tests failed out of 434`(비활성 2개 제외). gridview #120–#132 모두 통과.
  빌드 로그의 `warning C` 0개.
- `cmake --build build/check --config Release --target nvr_client_gridview_test` → 이미 최신(시험 exe 가 수정 시각보다 새로움).
- `build/check/bin/Release/nvr_client_gridview_test.exe --gtest_repeat=5 --gtest_brief=1`
  (PATH 에 nvr-deps/ffmpeg/bin · Qt/6.x/msvc2022_64/bin, QT_QPA_PLATFORM=offscreen) → 5회 모두 13/13 통과.

## 남은 일 · 이어받는 사람에게
- 첫 시도의 통합 실패 3건이 무엇이었는지는 알 수 없다. 이 작업 트리에서는 재현되지 않았다. 다시 실패하면 실패한
  시험 이름을 보고, gridview 시험이면 시간 대기(`qWait` · `waitFor`) 자리를 먼저 본다.
- 조립(c11)이 할 일: ILiveSource 구현(Media 연결 · OPEN_LIVE{stream:"auto", tile_px} · STREAM_INFO → LiveStatus ·
  재연결 상태), setCameraInfo(이름 · 지역 경로 · perm::LIVE), SSE recording_state → setRecording, event → flashEvent,
  ActionRegistry 동작 → 슬롯(병합 · 해제 · 비우기 · 오버레이).
- 범위 밖: T0 · T3s · T10–T13, 되돌리기 토스트, 끌기 미리보기 그림, 분리 창 사이 타일 이동(window 필드는 늘 "main").
