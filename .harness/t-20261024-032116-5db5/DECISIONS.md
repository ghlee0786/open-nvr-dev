# DECISIONS — c6 디코딩 파이프라인 · 비디오 위젯 · 지연 오버레이

## 1. 디코더 스레드: 스트림마다 하나 vs 공유 풀
- options: (a) LivePipeline 마다 std::thread 하나 (b) 앱 전체 공유 스레드 풀
- chosen: (a) 스트림(파이프라인)마다 하나
- why: 카드가 둘 다 허용했다. 한 스트림의 느린 디코딩이 다른 타일을 밀지 않고, I-ONLY(T8) 판단도 스트림 단위라 단순하다. FFmpeg 슬라이스 스레딩은 디코더 안에서 따로 돈다.
- effect: 타일 수만큼 스레드가 생긴다(16분할 = 16개). 풀로 바꾸려면 `live_pipeline.cpp` 의 `Impl::run()` 루프를 작업 큐로 옮기면 된다 — 공개 API 는 그대로.

## 2. 표시 경로: QOpenGLWidget + 복사(zero-copy 안 함)
- options: (a) QOpenGLWidget + NV12/YUV420P 셰이더, 하드웨어 프레임은 av_hwframe_transfer_data 로 내려받음 (b) QRhi D3D11 백엔드와 D3D11 장치 공유 zero-copy
- chosen: (a)
- why: 카드가 "zero-copy 는 선택, 복사 경로는 반드시 동작"이라 했다. QRhi 장치 공유는 Qt 비공개 API · 위젯 합성 경로에 묶여 이번 범위에서 위험이 크다.
- effect: 1080p 기준 프레임마다 GPU→CPU→GPU 복사(약 3 MB)가 있다. 나중에 zero-copy 를 하려면 `VideoDecoder` 가 AV_PIX_FMT_D3D11 프레임을 그대로 넘기고 `GlVideoView` 대신 QRhi 렌더러를 두면 된다(VideoFrame 에 텍스처 핸들 필드 추가 필요).

## 3. LatencyStats 에 항목을 더함
- options: (a) 계약 9 의 필드만 (b) 계약 필드 + 오버레이에 필요한 항목(수신→디코딩 · 디코딩 p99 · 디코딩→표시 · fps · 해상도 · 디코더 · I-ONLY · 표본 수)
- chosen: (b) — 계약 필드 이름 · 뜻은 그대로 두고 뒤에 덧붙였다.
- why: 카드의 오버레이 항목(수신→디코딩 · 디코딩 · 디코딩→표시 · 해상도 · fps · 디코더 이름)을 계약 필드만으로는 채울 수 없다.
- effect: 다른 카드는 계약 필드만 써도 된다. 백분위는 nearest-rank, 창은 최근 300 프레임(`LatencyWindow(300)`).

## 4. 라이브 지터 목표 계산식
- options: (a) 도착 간격의 EWMA 분산 (b) RFC 3550 식 |D| 평균 (c) 고정값
- chosen: (a) D = (도착 간격) − (ts 간격), EWMA(α=1/16) 분산 → 목표 = 2σ, 0~80 ms 로 자름. 꺼낼 시각 = ts + (최근 120 프레임의 가장 짧은 수신−ts) + 목표 — 일찍 온 프레임만 기다리고 늦게 온 프레임은 바로 나간다.
- why: 카드 문구("도착 간격 분산(EWMA)"). 같은 지연을 모든 프레임에 더하는 것만으로는 흔들림이 펴지지 않아 ts 기준 재생 시각을 쓴다.
- effect: 상수는 `jitter_buffer.cpp` 앞머리(kAlpha · kSigmas · kTransitWindow · kGapUs). ts 간격이 1초를 넘거나 거꾸로면 기준을 다시 잡는다.

## 5. 200 ms 건너뛰기의 기준 시각
- options: (a) 수신 시각부터 (b) 지터 버퍼가 정한 꺼낼 시각부터
- chosen: (b) 꺼낼 시각(의도한 지터 대기는 뺌). 디코더를 (다시) 열고 첫 프레임까지 디코딩하는 동안 이미 들어와 있던 프레임은 그 시간도 늦음으로 치지 않는다. 표시 쪽(markDisplayed)이 디코딩→표시가 200 ms 를 넘었다고 보면 다음 키 프레임까지 건너뛴다.
- why: (a)면 재생 모드(300 ms 고정 버퍼)에서 모든 프레임이 건너뛰어진다. D3D11VA 장치 · 디코딩 표면 생성(수백 ms)이 첫 GOP 를 통째로 지우면 라이브 시작이 1 GOP 늦어진다.
- effect: `LateFrameGate::kMaxLateUs`, `LivePipeline::Impl::markReady` 참고.

## 6. I-ONLY 진입 · 복귀 조건
- options: 대기 프레임 수만 / 디코딩 시간만 / 둘을 섞음
- chosen: 진입 = 꺼낼 시각이 지난 catch_up 아닌 프레임이 3개 이상인 상태가 0.5초 이어짐. 복귀 = 밀림 0 이고 디코딩 시간 EWMA(α=0.25)가 프레임 간격의 절반 아래인 상태가 2초 이어짐. 복귀 뒤 P 프레임은 다음 키 프레임부터. I-ONLY 중에는 catch_up 이 달린 키 프레임도 표시한다(PRD R18.3-3).
- why: 네트워크 몰림 · GOP 캐시 한꺼번에 도착 같은 순간적인 쌓임에 I-ONLY 로 떨어지지 않게 하고, 복귀가 진입보다 느려 오락가락하지 않게.
- effect: `OverloadGuard` 의 상수 세 개로 조정한다.

## 7. 하드웨어 실패 뒤 소프트웨어 유지 범위
- options: (a) 파이프라인이 살아 있는 동안 소프트웨어 유지 (b) reset 마다 하드웨어 재시도
- chosen: (a) 하드웨어 디코딩이 3번 연달아 실패하면 소프트웨어로 다시 열고, 그 파이프라인은 reset() 뒤에도 소프트웨어다. 장치를 못 만들거나 get_format 이 D3D11 을 내주지 않으면(프로파일 미지원) 처음부터 소프트웨어.
- why: 오류를 되풀이하는 장치로 다시 돌아가 화면이 끊기는 것을 막는다.
- effect: 새 LivePipeline 을 만들면 다시 하드웨어를 시도한다.

## 8. 시험 주입점을 공개 API 에 더함
- options: (a) LivePipeline 에 `setDecodeDelayForTest(ms)` · `setHwFaultForTest(HwFault)` (b) 디코더 인터페이스를 주입
- chosen: (a)
- why: 카드가 "디코더를 느리게 흉내 내는 주입점"과 "하드웨어 실패 흉내"를 요구했다. 인터페이스 주입은 계약에 없는 추상화가 늘어난다.
- effect: 제품 코드는 부르지 않는다. `HwFault` 는 `VideoDecoder::HwFault` 의 별칭.

## 9. reset() 이 슬롯을 비움
- options: (a) reset 이 슬롯을 비우고 위젯이 hold 로 이전 화면 유지 (b) reset 이 슬롯을 그대로 둠
- chosen: (a)
- why: setHoldLastFrame(T7) 의 뜻(새 단계 첫 화면까지 이전 화면 유지)이 위젯 쪽에 있으므로 슬롯은 "지금 스트림의 최신 프레임"만 뜻하게 했다.
- effect: hold 가 꺼진 위젯은 reset 뒤 다음 그리기 때 배경(vid)만 그린다.

## 10. 색 변환 · 그 밖의 픽셀 형식
- chosen: 두 경로 모두 BT.601 제한 범위(swscale 기본과 같음). NV12 · YUV420P(J) 가 아닌 출력(10비트 P010 · 4:2:2 등)은 디코더에서 swscale 로 BGRA 로 바꿔 넘긴다.
- why: StreamInfo 에 색 공간 정보가 없다. 표시 쪽 셰이더 경로를 셋(NV12 · YUV420P · BGRA)으로 묶어 둔다.
- effect: HD 카메라(BT.709)는 색이 아주 조금 다를 수 있다. 바꾸려면 셰이더 계수와 `toImage` 의 sws_setColorspaceDetails 를 함께 바꾼다.

## 11. (범위 밖 — 필요한 변경) StreamInfo 에 reorder 가 없음
- options: 기록만
- chosen: 디코더는 늘 LOW_DELAY(재정렬 0)로 연다.
- why: PRD R18.3-1 은 `STREAM_INFO.reorder` 가 0 이 아니면 그만큼 재정렬을 허용하라고 하지만, 공용 타입 `apps/nvr-client/src/common/media_types.h`(c1 소유)의 StreamInfo 에 그 필드가 없고 이 카드의 쓰기 범위 밖이다.
- effect: B 프레임 카메라는 LOW_DELAY 때문에 화면이 어긋날 수 있다. common/media_types.h 의 StreamInfo 에 `int reorder = 0` 을 더하고(c5 가 STREAM_INFO 에서 채움) `VideoDecoder::open` 이 reorder > 0 이면 LOW_DELAY 를 끄도록 바꾸면 된다.
