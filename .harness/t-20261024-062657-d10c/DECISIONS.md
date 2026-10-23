# DECISIONS — 카드 c05(작업 목록 M1 · M2 · M4)

## 1. 옛 API(`kMaxPayload` · `decodeFrame(payload)`)를 어떻게 하나
- options: ① 지운다 ② `[[deprecated]]` 어댑터로 남긴다
- chosen: ② — `kMaxPayload`(= `kMaxS2CPayload`)와 `decodeFrame(std::span)`(헤더 flags 를 0 으로 보는 옛 해석)을 `[[deprecated]]` 로 남겼다.
- why: 공통 규칙 "라이브러리 API 를 바꾸는 카드는 소유하지 않은 호출부가 그대로 컴파일되도록 옛 API 를 [[deprecated]] 어댑터로 남긴다". 이 작업 트리 안의 호출부는 모두 이 카드가 옮겼지만, 다른 factory 가 만드는 apps/nvr-client 가 nvrcore 를 쓸 수 있다.
- effect: 삭제는 c38(정리). 서버의 `encodeLiveFrame` · `decodeFrameMessage` · `DecodedFrame` · `kMsgFlagFrameTimes` · `kFrameCatchUp` 은 카드 지시대로 지웠다(서버 밖 호출부 없음 — 통합 시험은 이 카드가 옮김).

## 2. 서버 Connection 의 C→S Decoder 상한(4 KiB → 64 KiB)을 이 카드에서 거나
- options: ① 이 카드에서 `dec_.setMaxPayload(kMaxPreAuthPayload)` · HELLO_OK 뒤 `kMaxC2SPayload` 를 건다 ② T4 에 맡긴다
- chosen: ② — nvrcore 에 상수 · `Decoder::setMaxPayload` 만 만들고, 서버 `Connection` 은 기본 상한(16 MiB)을 그대로 쓴다.
- why: 작업 목록 T4 의 할 일이 "인증 전 4 KiB · 뒤 64 KiB(M1)" 와 `payload_too_large` 응답 · 완료 기준 "인증 전 5 KiB → 끊김" 을 갖는다. 같은 `Connection::read` · `handle` 을 T4 가 TLS 로 다시 쓰므로 여기서 미리 고치면 충돌만 생긴다.
- effect: T4 가 `Connection` 생성 시 `dec_.setMaxPayload(proto::kMaxPreAuthPayload)`, HELLO_OK 뒤 `kMaxC2SPayload` 를 부르면 된다. 그 전까지 서버는 옛 판(32 MiB)보다 작은 16 MiB 를 받는다.

## 3. 클라이언트 stream_id 범위(1 ~ 0x00FFFFFF) 검사를 이 카드에서 하나
- options: ① `streamIdFree` 에 범위 검사를 더한다 ② T4 에 맡긴다
- chosen: ② — 하위 번호 식(`0x80000000 + 부모 × 16 + i`)과 `parent_stream_id` 만 바꿨다.
- why: 범위 검사는 T4 의 할 일("클라이언트 번호 1 ~ 0x00FFFFFF")이고 같은 함수를 T4 가 고친다. M4 의 완료 기준(라이브 1001 · 재생 1 이 섞이지 않음)은 식만으로 맞는다.
- effect: T4 전까지는 부모 번호가 0x08000000 이상이면 하위 번호가 넘쳐 감길 수 있다(옛 `×1000` 식도 같은 문제였다). T4 가 범위를 막으면 사라진다.

## 4. "시스템 시계를 바꿔도 값이 튀지 않음" 시험을 어떻게 하나
- options: ① 시험 중 시스템 시계를 실제로 바꾼다 ② rx · tx 가 시험 앞뒤의 `nvr::monotonicUs()` 사이에 있고 `steady_clock` 과 같은 값임을 본다
- chosen: ② — `Time.MonotonicUsIsSteadyClock`(nvrcore) · `MediaServerTest.InjectedRxUsDrivesLiveLatencyDistribution`(rx · tx 가 단조 시계 범위 안).
- why: 시계 변경은 관리자 권한이 필요하고, 같은 PC 에서 도는 다른 빌드 · 시험 · 서비스(인증서 만료 · 세션 · 녹화 시각)를 흔든다. 지연 값이 벽시계를 쓰지 않음을 보이면 같은 결론이 나온다.
- effect: 시계 주입 훅이 생기면(예: `nvr::setClockForTest`) ① 로 바꿀 수 있다.
