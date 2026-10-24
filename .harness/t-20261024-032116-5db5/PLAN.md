# PLAN — c6 디코딩 파이프라인(D3D11VA · 저지연 · 지터 버퍼) · 비디오 위젯 · 지연 오버레이 (factory f-20261024-002920-8040)

## 목표
apps/nvr-client/src/video/ 에 계약 9(`nvr::client::video`)를 구현하고(PRD R18.3 · R18.4 클라이언트 항목),
tests/support/sample_video.h/.cpp 와 tests/video/ 시험을 만든다. 쓰기 범위: `src/video/**` · `tests/video/**` · `tests/support/sample_video.{h,cpp}`.

계약 9 원문은 이 작업 프롬프트에서 잘려 있었다 — 계획 세션 기록
`C:\Users\lsiri\.claude\projects\D--workspace-cpp-nvr--harness-worktrees-f-20261024-002920-8040-plan\*.jsonl` 의 "contracts" 필드 "## 9." 에서 읽었다:
VideoFrame · FrameSlot · LatencyStats · LivePipeline(Mode · setStreamInfo · pushFrame · reset · slot · hardwareActive · decoderName · iOnly · latency · markDisplayed, 신호 frameReady · decoderChanged · overloadChanged · firstFrame · decodeError) · VideoWidget(setPipeline · setOverlayVisible · overlayVisible · setHoldLastFrame · setDimmed · lastFrameImage).
c10(gridview)의 LiveHandle 이 `video::LivePipeline*` 를 들고 있게 된다.

## 진행
- [x] `src/video/video_frame.h/.cpp` — VideoFrame(NV12 · YUV420P · BGRA) · FrameSlot(뮤텍스, 최신 하나 · serial, put(nullptr)=비움) · `toImage`(swscale → QImage RGB32)
- [x] `src/video/jitter_buffer.h/.cpp` — 순수 계산 세 개: JitterBuffer(라이브 0~80 ms 적응 · 재생 300 ms · catch_up 우회 · dueBacklog) · LateFrameGate(200 ms 초과 → 다음 키 프레임까지 건너뜀) · OverloadGuard(I-ONLY 진입/복귀)
- [x] `src/video/latency_stats.h/.cpp` — LatencyStats(계약 필드 + 오버레이 항목) · percentile(nearest-rank) · LatencyWindow(최근 300) · formatLatencyOverlay
- [x] `src/video/video_decoder.h/.cpp` — FFmpeg 디코더 하나: D3D11VA 우선(av_hwdevice_ctx_create + get_format) · 실패하면 소프트웨어 · LOW_DELAY · FF_THREAD_SLICE · FAST 안 씀 · extradata · 하드웨어 프레임 → av_hwframe_transfer_data(NV12) · 그 밖 형식 → BGRA · HwFault 주입
- [x] `src/video/live_pipeline.h/.cpp` — 스트림마다 디코더 스레드 하나(std::thread + condition_variable). pushFrame → JitterBuffer → (꺼낼 시각) → 키 대기/I-ONLY 거르기 → 디코딩 → catch_up 은 슬롯에 안 넣음 → LateFrameGate → FrameSlot → frameReady. 하드웨어 오류 3번 연속 → 소프트웨어 + decoderChanged.
- [x] `src/video/video_widget.h/.cpp` — GL 가능하면 안쪽 GlVideoView(QOpenGLWidget, NV12/YUV420P/BGRA 셰이더, frameSwapped 뒤 markDisplayed), 아니면 QPainter + toImage. 종횡비 유지 · 배경 vid · hold(T7) · dim(T4) · 오버레이(QPainter, 두 경로 공용)
- [x] `tests/support/sample_video.h/.cpp` — makeSampleStream(codec, w, h, frames, gop): pickEncoder · encoderArgs · TempDir · Process 로 testsrc 를 Annex-B 로 인코딩, AU 로 자르고 key 프레임에 파라미터셋을 붙임(계약 2). 프로세스 안 캐시. 실패는 예외 → 시험 실패(건너뛰지 않음)
- [x] `tests/video/jitter_buffer_test.cpp`(11) · `tests/video/pipeline_test.cpp`(11) — 실행 파일 nvr_client_video_test, 22개
- [x] GL 경로 손 확인(아래 "검증")
- [x] 전체 scripts/check.ps1 — 결과는 아래 "검증"

## 동작 요약(새로 오는 사람용)
- 시각: 모두 클라이언트 `monoUs()`. FrameTiming: recv_us(수신 — c5 가 넣고, 0 이면 pushFrame 때 지금) · decode_start_us · decoded_us · displayed_us(markDisplayed). 서버 tx−rx 는 따로 모은다(빼거나 더하지 않음).
- 지터 버퍼: 꺼낼 시각 = ts + 최근 120 프레임의 최소(수신−ts) + 목표. 목표 = 2σ(D 의 EWMA 분산, α=1/16), 0~80 ms. 재생은 300 ms. catch_up 은 꺼낼 시각 = 수신(바로), 통계 · 밀림 계산에서 뺀다. FIFO 라 순서는 도착 순.
- 건너뛰기: 디코딩 직후 지금 − 꺼낼 시각 > 200 ms 면 그 프레임부터 다음 키 프레임 전까지 표시하지 않음(skipped++). 디코더를 여는 동안 들어와 있던 프레임은 기준을 "열고 첫 디코딩을 마친 시각"으로 옮긴다(DECISIONS 5). markDisplayed 에서 디코딩→표시가 200 ms 를 넘어도 같은 상태로 간다.
- I-ONLY: DECISIONS 6. 바뀔 때 overloadChanged, latency().i_only, 오버레이에 "I-ONLY(디코더 과부하)".
- decoderChanged: 처음 열 때도 한 번 나온다(이름 예 "h264 D3D11VA" · "hevc SW").
- reset(): 대기 프레임 · 디코더 · 통계 · 카운터를 버리고 슬롯을 비운다. firstFrame 은 reset 뒤 다시 한 번 나온다.
- 위젯: frameReady → update()(Qt 가 합침). 그릴 때 슬롯의 최신만 보고, 새 프레임이면 표시 직후 markDisplayed(같은 프레임은 한 번만 센다).
- 오프스크린 · minimal 플랫폼은 GL 을 시도하지 않는다(`openGlAvailable`). 시험은 늘 소프트웨어 경로를 탄다.

## 알아 둘 것
- 빌드: CMake 는 VS 내장(`C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe`). tests/video 를 처음 더하면 `cmake -S . -B build/check` 로 다시 구성해야 대상이 생긴다.
- 시험 실행: PATH 에 `D:\workspace_cpp\nvr-deps\ffmpeg\bin` 과 `nvr-deps\Qt\6.*\msvc2022_64\bin`, QT_QPA_PLATFORM=offscreen.
- 이 PC 에서는 D3D11VA 가 실제로 열린다(H.264 · HEVC 모두 "… D3D11VA"). GPU 가 없는 PC 에서는 자동으로 SW — 시험은 둘 다 통과하게 짜여 있다.
- 부모 위젯의 `QWidget::grab()` 은 GL 자식(QOpenGLWidget)의 이전 내용을 돌려줄 수 있다 — GL 경로를 눈으로 볼 때는 `QScreen::grabWindow` 를 쓴다.
- GL 에서 텍스처 업로드 뒤 GL_UNPACK_ALIGNMENT 를 4 로 되돌려야 QPainter 글자가 깨지지 않는다(실제로 깨졌던 것을 고침).
- 범위 밖 필요한 변경: StreamInfo 에 reorder 필드(DECISIONS 11).

## 검증(이 세션에서 돌린 것)
- `cmake -S . -B build/check -G "Visual Studio 17 2022" -A x64 -DNVR_DEPS=D:/workspace_cpp/nvr-deps` → 구성 성공.
- `cmake --build build/check --config Release --parallel --target nvr_client_video_test` → 경고 0 · 오류 0.
- `build/check/bin/Release/nvr_client_video_test.exe --gtest_shuffle` 3회 → 3회 모두 22/22 통과.
- 같은 실행 파일 4개를 동시에(부하 상태) `--gtest_shuffle` → 4개 모두 22/22 통과. (그 전 판에서는 부하 때 LateFramesAreSkipped · PipelinePutsLatestFrameInSlot/H265 가 흔들려 DECISIONS 5 의 "여는 동안 들어온 프레임만 기준 이동"과 시험 단언(슬롯 + 건너뜀 = 표시용 프레임 수)으로 고쳤다.)
- GL 경로 손 확인: `QT_QPA_PLATFORM=windows` 로 VideoWidget 시험을 돌려 usesOpenGl()=true, 영상 색 · 종횡비 띠 · markDisplayed(frameSwapped) 확인. 흐림 · 오버레이는 `QScreen::grabWindow` 캡처로 확인(오버레이 글자가 깨져 GL_UNPACK_ALIGNMENT 복원으로 고친 뒤 정상). 이 확인용 캡처 코드는 지웠다.
- 전체 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0. 빌드 경고(warning C/LNK) 0, ctest "100% tests passed, 0 tests failed out of 370"(비활성 2개 Not Run — 기존). 이 카드의 22개(#144–#165) 모두 Passed.

## 남은 일
- 없음(카드 범위 안). 범위 밖으로 필요한 변경은 DECISIONS 11(StreamInfo.reorder). zero-copy(D3D11 공유)는 선택 항목이라 하지 않았다(DECISIONS 2).
