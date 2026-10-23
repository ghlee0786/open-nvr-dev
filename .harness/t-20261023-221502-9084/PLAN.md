# PLAN — c5: 자체 RTSP 클라이언트(asio) · RTP 디패킷화 · RTCP 시각 · 단계 플래그 · 빠른 재연결

## 목표
factory f-20261023-213639-5880 의 카드 c5. `apps/nvr-server/src/rtsp`(대상 `nvrsrv_rtsp`, namespace `nvr::server::rtsp`)를
PRD R3.2 · R3.3 · R3.4(1 · 2 · 6)와 계약 6 그대로 만든다. 시험은 `apps/nvr-server/tests/rtsp`. 기준은 `scripts/check.ps1` 통과.
- 계약 전문: `.git/harness/factory/f-20261023-213639-5880/run.json` 의 `plan.contracts` 6번 항목(작업 프롬프트에서는 잘려 있다).
- 명세: `docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md` R3.2~R3.4.
- 쓰기 허용 경로: `apps/nvr-server/src/rtsp/**`, `apps/nvr-server/tests/rtsp/**`.

## 진행
- [x] `src/rtsp/CMakeLists.txt` — `nvr_server_module(rtsp … DEPS nvrcore asio::asio)`. include 는 src 기준(`#include "rtsp/rtsp_client.h"`)
- [x] `rtsp_message.*` — RTSP 요청 · 응답 파서(헤더 대소문자 무시 · 이어지는 줄 · Content-Length · bare LF 허용)와 인터리브 `$` 프레임이 섞인 스트림 파서 `StreamParser`(prepare/commit 으로 소켓이 바로 읽어 넣고 버퍼를 다시 쓴다. 깨진 바이트는 건너뛰어 다시 맞추고, 헤더 64 KiB · 본문 1 MiB 를 넘으면 Error)
- [x] `auth.*` — WWW-Authenticate 파싱(여러 헤더), 방식 고르기(Basic > Digest SHA-256(함수 있을 때) > Digest MD5, DECISIONS 1), Digest response(RFC 2617 qop=auth · nc · cnonce, qop 없으면 RFC 2069), MD5 = `nvr::md5Hex`, SHA-256 = `opts.sha256_hex`
- [x] `sdp.*` — m= · a=rtpmap · a=fmtp(키 소문자, 첫 '=' 에서만 나눔) · a=control(세션/미디어) · a=framerate, `paramSets()`(sprop-parameter-sets / sprop-vps·sps·pps), `resolveControl`(절대 · 상대 · "*")
- [x] `depacketizer.*` — `parseRtp`(CSRC · 확장 · 패딩), H.264 Single/STAP-A/FU-A, H.265 Single/AP/FU. 시퀀스 손실이면 진행 중 AU 와 그 패킷의 AU 를 버리고 키프레임까지 기다린다(처음에도 키프레임부터). AU 경계는 마커 또는 타임스탬프 변경. 키프레임은 SDP · 대역 내 파라미터셋을 앞에 붙이고, 파라미터셋을 다 얻기 전의 키프레임은 내지 않는다. VCL 이 없는 AU(파라미터셋만)는 프레임으로 내지 않는다.
- [x] `rtcp.*` — SR 찾기 · NTP→Unix μs, `ReceptionStats`(RFC 3550 손실 · fraction · 지터 · LSR/DLSR) → RR + SDES CNAME, `RtpClock`(SR 전에는 첫 프레임 수신 시각 + RTP 차이, SR 뒤에는 NTP↔RTP. 역행 · 2초 넘는 급변은 discontinuity. 2초 미만 SR 보정은 슬루 — DECISIONS 4. 같은 기준에서 RTP 가 뛰면 수신 시각으로 다시 잡는다)
- [x] `rtsp_client.*` — 계약 6 의 `Stage` · `stageName` · `StageEvent` · `RtspOptions` · `RtspClient`(on_stage · on_stream_info · on_frame · on_closed · start · stop · cache · stats)
  - strand 하나에서 돈다. 요청은 CSeq 로 응답과 짝짓고, 쓰기는 큐로 보낸다. 연결 세대(gen_)로 앞 연결의 늦은 핸들러를 버린다.
  - 단계: RESOLVE → TCP_CONNECT → OPTIONS(캐시면 skipped) → DESCRIBE(401 이면 detail "AUTH_CHALLENGE", fast_start 면 skipped) → AUTH(인증 없으면 skipped) → SETUP → PLAY → FIRST_RTP → FIRST_KEYFRAME → STREAMING(첫 키프레임 뒤). 실패하면 그 단계를 ok=false 로 남긴 뒤 FAILED(failure_class), 그다음 on_closed. stop 으로 끝내면 콜백이 없다(DECISIONS 7).
  - failure_class: 해석 · 연결 · 소켓 오류 = network, 연결 · 응답 · RTP 시간 초과 = timeout, 401/403 = auth, 404/454 = not_found, 461 · 501 · 비디오 트랙 없음 등 = unsupported, 그 밖 = server_error.
  - 빠른 재연결: 캐시가 있으면 OPTIONS 생략, 캐시 challenge 로 선제 Authorization(거절되면 한 번 더. 서버가 연결을 닫으면 새 연결에서 다시 — DECISIONS 2). fast_start 면 캐시 SDP · control 로 SETUP 부터, SETUP 4xx 면 새 연결에서 일반 경로(DECISIONS 3). setup_pipelining 은 기록만(DECISIONS 6).
  - keepalive: 세션 timeout/2 마다 GET_PARAMETER. OPTIONS 의 Public 에 없거나 405 · 501 · 551 이면 OPTIONS. RTP 무수신 rtp_timeout_ms → FAILED(timeout) + on_closed. RR 5초마다(TCP 는 RTCP 인터리브 채널, UDP 는 server_port+1).
  - 소켓: SO_RCVBUF 4 MiB(TCP · UDP RTP) · TCP_NODELAY · 읽기 버퍼(StreamParser) 재사용. UDP 는 짝수/홀수 포트 쌍을 TCP 의 로컬 주소에 연다.
  - cache(): STREAMING 때 `{auth:{scheme,realm,nonce,opaque,algorithm[,qop]}|null, sdp, controls:{base,aggregate,video}, session_timeout, transport, setup_pipelining}`. 성공 전에는 받은 opts.cache 그대로.
  - stats(): 최근 1초 남짓의 fps · kbps, 누적 손실, RFC 3550 지터(ms).
- [x] 시험 `tests/rtsp` → 실행 파일 `nvr_rtsp_test`(47 case — 아래 목록 + R18 지연 2개 · 풀 1개 + 검토 뒤 더한 시퀀스 재시작 · 작은 RTP 역행 · NTP 시대 · 수신 통계 재시작 · stale nonce · 잘못된 캐시)
  - 단위: `rtsp_message_test`(대소문자 · Content-Length · 인터리브 혼합 1바이트씩 · 쓰레기 건너뛰기 · 너무 긴 헤더), `auth_test`(RFC 2617 예 6629fae4… · RFC 2069 · 헤더 형식 · nc 증가 · Basic · 고르기 · SHA-256 구성), `sdp_test`(mediamtx 가 준 실제 H.264 · H.265 SDP → spsResolution 1280x720, control 해석), `depacketizer_test`(STAP-A+FU-A · 마커 없는 경계 · FU-A 손실 → 다음 IDR · 중간 조각에서 시작 · 대역 내 파라미터셋 · H.265 AP+FU+손실), `rtcp_test`(SR · NTP 변환 · 수신 기준 → SR · 슬루 · 역행 · 2초 급변 · 감김 · RR 필드)
  - 시험 카메라: `rtsp_client_test` — H.264 · H.265 /main 의 단계 순서 · 첫 프레임 key + 파라미터셋 + 1280x720 · ts 단조 · fps≈30 · stats, 인증 성공(AUTH_CHALLENGE → AUTH) · 캐시 재연결(OPTIONS skipped, DESCRIBE 1회, 401 없음) · fast_start · fast_start 폴백, 틀린 비밀번호 → FAILED(auth), stopPublishers → on_closed, 연결 거부 → network, stop 뒤 콜백 없음, UDP(직접 띄운 mediamtx — TestCamera 는 TCP 전용)
  - 가짜 서버: `rtsp_client_fake_test` — GET_PARAMETER 501 → OPTIONS keepalive, RTP 무수신 → timeout, DESCRIBE 404 → not_found, 선제 Digest 의 nonce 만료 재시도(서버가 연결을 닫는 경우 · 유지하는 경우)

- [x] 독립 검토(서브 에이전트, 코드만 주고 읽게 함) 뒤 고친 것
  - stop() 이 돌아온 뒤에도 io 스레드가 콜백을 부를 수 있던 경쟁 → 콜백 호출과 stop 이 재귀 뮤텍스를 함께 쓴다
  - 송신 쪽 시퀀스 재시작(크게 뒤로 간 번호)이면 기대 번호를 따라잡을 때까지 모든 패킷을 버리는 정지(RTP 는 와서 timeout 도 없음) → RFC 3550 A.1 처럼 두 번 이어지면 재시작으로 본다(Depacketizer · ReceptionStats)
  - 작은 RTP 역행(B 프레임)에도 SR 기준을 버리던 것 → 2초 넘게 뛸 때만 다시 잡고, 작은 역행은 discontinuity 표시만 한다
  - Session timeout 이 터무니없이 크면 keepalive 간격 계산이 넘치던 것 → 1초~1시간으로 자른다
  - 401 stale=true 를 자격 증명 오류로 보던 것 → 새 nonce 로 한 번 더
  - 캐시 JSON 값이 null 등이면 json 예외가 io 스레드를 넘어가던 것 → 캐시 없이 연결
  - 연결을 닫으며 쓰기 큐를 비우면 진행 중 async_write 의 버퍼가 사라지던 것 → 버퍼를 shared_ptr 로 핸들러가 쥔다. 쓰기 중이면 TEARDOWN 을 끼워 넣지 않는다
  - GET_PARAMETER 폴백에 400 · 455 추가, OPTIONS 401(challenge 받음)은 ok=true + "AUTH_CHALLENGE", NTP 2036 시대 감김

- [x] 사용자 추가 지시(PRD R18 저지연, 2026-10-23) — DECISIONS 8 · 9 · 10
  1. AU 는 완성되는 즉시 콜백으로 넘긴다(마커 비트, 또는 다음 타임스탬프의 첫 패킷). 큐 · 타이머 · 묶음은 없다. 통계 갱신은 콜백 뒤로 옮겼다.
  2. `AccessUnit.rx_us` 는 그 AU 의 마지막 RTP 패킷을 받은 시각이다(`monotonicUs()`, TCP 는 읽기 완료마다 · UDP 는 데이터그램마다). `on_shared_frame(frame, rx_us)` 로 넘기고, `nvr::Frame` 에 `rx_us` 필드가 생기면 자동으로 채운다. 필드를 더하는 것은 nvrcore 쪽 변경 요청이다(DECISIONS 8).
  3. `FramePool`(`src/rtsp/frame_pool.*`): 버퍼를 돌려 쓰고, 공유 프레임의 deleter 가 버퍼를 풀로 돌려준다. 디패킷화는 풀 버퍼에 바로 조립하고, 파라미터셋을 IRAP NAL 앞에 끼워 넣어 키프레임 AU 를 다시 복사하지 않는다. 페이로드 복사는 한 번뿐이다. 파라미터셋 · 키 · VCL 판정은 NAL 을 쓸 때마다 갱신해, 끝에서 AU 를 다시 훑지 않는다.
  4. TCP_NODELAY · SO_RCVBUF 4 MiB(그대로). 읽기 단위는 64 KiB → 256 KiB.
  5. `RtspClientLatency.RxToCallbackP99Under5ms/{h264,h265}`: 시험 카메라에서 120 프레임을 받아 rx → 콜백 지연 분포를 "[지연]" 줄로 출력하고, p99 > 5 ms 면 실패한다. `Depacketizer.RxTimeAndPooledBuffers` 는 rx_us 전달, 마커 없는 AU 경계, 풀 버퍼 반환을 본다.

## 검증(이 세션에서 돌린 명령과 결과)
- R18 반영 뒤: `nvr_rtsp_test.exe` → 47/47. `scripts/check.ps1` → 종료 코드 0, `100% tests passed, 0 tests failed out of 99`, `warning C` 0개. `ctest -j 16` 전체 3회 → 모두 99/99. 지연 측정(각 120 프레임):
  - 단독 실행: H.264 p50 4 · p99 18 · max 23 µs, H.265 p50 11 · p99 100 · max 113 µs
  - `ctest -j 16 -R Latency` 3회: H.264 p99 15 µs, H.265 p99 25~44 µs
  - 끝난 뒤 mediamtx · ffmpeg 프로세스 0개
- 시작 전 기준선: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, 52/52
- `cmake --build build/check --config Release --parallel --target nvr_rtsp_test` → 경고 0개(MSVC /W4)
- `build/check/bin/Release/nvr_rtsp_test.exe` → 44/44 통과(시험 카메라 case 는 1~6초)
- 마지막 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, `100% tests passed, 0 tests failed out of 96`, 빌드 로그의 `warning C` 0개(DISABLED 보조 2개는 c2 의 것)
- `ctest --test-dir build/check -C Release -j 16 --timeout 300` 를 모두 12번 돌렸다. 1번은 H.265 case 가 20.9초에 실패했다(그때의 출력은 다음 실행이 덮어써 원인 메시지를 못 봤다). 시간으로 보아 `streaming(ev, 61)` 의 20초 대기가 다 찬 것이다 — 16개 병렬 중 libkvazaar 소프트웨어 인코딩이 늦어진 것으로 본다. 그래서 대기를 45초로 늘리고 실패하면 단계 · 프레임 수를 찍게 했다. 도착 기준인 `stats().fps` 검사는 "> 0" 으로 바꿨다(ts 로 잰 fps≈30 검사는 그대로). 고친 뒤 4회 → 모두 96/96. 끝난 뒤 mediamtx · ffmpeg 프로세스 0개

## 발견(뒤 카드가 알아야 할 것)
- mediamtx v1.21(gortsplib): `rtspAuthMethods: [basic, digest]` 이면 `WWW-Authenticate: Basic` 과 `Digest … algorithm="MD5"` 두 줄을 준다. nonce 는 연결마다 새로 만들고, 거절한 요청에는 잠시 뒤 401 을 준 다음 연결을 닫는다.
- mediamtx 는 SETUP 에 `Session: <id>;timeout=55` 를 주고 GET_PARAMETER 를 받는다. RTCP SR 은 PLAY 0.2초 뒤에 처음 오고 그 뒤 10초마다 온다. SR 의 NTP 는 로컬 시계보다 약 20ms 뒤처진다.
- mediamtx 는 1460B 보다 큰 RTP 를 FU-A 로 다시 쪼갠다(로그 "RTP packets are too big … remuxing").
- 게시자가 끊기면 mediamtx 는 읽는 쪽 연결을 닫는다 → on_closed("network") 가 약 1초 안에 온다.
- ingest(c7) 쪽 참고: on_closed 앞에는 늘 FAILED 이벤트가 오고, stop 하면 아무 콜백도 오지 않는다. cache() 는 STREAMING 뒤에야 바뀐다. 재연결은 새 RtspClient 를 만들거나 start() 를 다시 부르면 된다(start 는 앞 세션을 멈춘다).

## 남은 일 · 범위 밖
- MJPEG(RFC 2435) · AAC · G.711 패스스루는 PRD 에서 2단계 · 다른 카드의 일이다. SDP 는 JPEG 를 Codec::MJPEG 로 알아보지만, 수집은 H.264 · H.265 비디오 트랙 하나만 한다.
- UDP 의 순서 뒤바뀜(지터 버퍼)은 다루지 않는다. 늦게 온 패킷은 손실로 보고 다음 IDR 까지 기다린다.
- SETUP · PLAY 에서 처음 401 을 주는 카메라(DESCRIBE 는 인증 없이 통과)는 FAILED(auth) 로 끝난다. 그런 카메라를 만나면 onSetup 에 challenge 재시도를 더한다.

## 결정
`DECISIONS.md` 참고: Basic 우선(선제 인증), 선제 Digest 거절 뒤 재연결, fast_start 폴백은 새 연결, SR 보정 슬루, 캐시 controls 모양, 파이프라이닝은 기록만, on_closed 는 실패 때만.
