# 퍼징 결과 기록(PRD R22.7 · R23)

신뢰할 수 없는 입력을 읽는 파서마다 libFuzzer 대상을 두고, 대상마다 **ASan 을 켠 채 연속 8시간 충돌 · 시간 초과 · 메모리 초과 0**
을 1단계 후속 완료 기준으로 기록한다(출시 전: 대상마다 누적 24시간 0). 8시간 기록은 사람이 돌리고 이 폴더에 남긴다.

- 대상 코드: [`apps/nvr-server/tests/fuzz/`](../../../apps/nvr-server/tests/fuzz/) — `<대상>/fuzz.cpp`(진입 함수 `LLVMFuzzerTestOneInput`) · `<대상>/corpus/`(씨앗 · 회귀 입력)
- 상한 표: PRD R23(입력 상한) · R13.4(Media). 상한 경계 시험은 각 모듈 단위 시험(`*LimitBoundary`)에 있다.

## 대상

| 대상 | 퍼징하는 코드 | 입력 형식 | 씨앗 |
|---|---|---|---|
| `rtsp_response` | `rtsp/rtsp_message.cpp` `StreamParser` · `rtsp/auth.cpp` 도전 파서 | 카메라 → NVR TCP 바이트(응답 · 인터리브) | `corpus/`(mediamtx 와의 OPTIONS → DESCRIBE 401 → DESCRIBE → SETUP → PLAY → RTP/RTCP 순서) |
| `sdp` | `rtsp/sdp.cpp` `parseSdp` · nvrcore `nal.cpp` SPS 해상도 | DESCRIBE 본문 | `corpus/`(mediamtx H.264 · H.265+AAC · MJPEG) |
| `depacketizer` | `rtsp/depacketizer.cpp` `parseRtp` · `Depacketizer`(H.264 · H.265) | `[코덱 1B] (u16 길이 BE · RTP 패킷)*` | `corpus/`(STAP-A · FU-A · 손실 · AP · FU · CSRC · 확장 · 패딩) |
| `rtcp` | `rtsp/rtcp.cpp` `findSenderReport` · `RtpClock` · `ReceptionStats` | RTCP 복합 패킷 | `corpus/`(SR+SDES · RR+SR · NTP 0 SR) |
| `soap` | `onvif/soap.cpp` 상한 · `parseFault` · `onvif/parsers.cpp` 응답 파서 전부 | SOAP 응답 본문 | `corpus/`(Fault) + `tests/onvif/data/{axis,dahua,hikvision}`(제조사 응답) |
| `ws_discovery` | `onvif/discovery.cpp` `parseProbeMatches` · `addDiscovered` | UDP 데이터그램(64 KiB 이하) | `corpus/` + `tests/onvif/data/discovery` |
| `nvb_reader` | nvrstore `block.cpp` 공개 `BlockReader`(peekHeader · 생성자(헤더 검사) · nextRecord · readRecordAt) | `.nvb` 파일 전체(고정 시험 키 `nvb_reader/fuzz_key.h`) | `corpus/seed.nvb`(`fuzz_nvb_make_seed` 로 만든 세그먼트 2개) — `.nvb` 형식이 바뀌면(S1 · v2) 이 도구로 다시 만든다 |
| `media_framing` | nvrcore `media_protocol.cpp` `Decoder` · `decodeFrame` · 제어 JSON | `[상한 선택 1B] [조각 크기 1B] 스트림` | `corpus/`(인증 전 HELLO · C→S OPEN/PING/CLOSE · S→C STREAM_INFO/FRAME/GAP) |
| `media_request` | `media/media_request.cpp` `parseHello` · `parseOpenLive` · `parseOpenPlayback`(Connection 이 쓰는 HELLO · OPEN 제어 JSON 읽기) | `[인증 뒤 여부 1B] [조각 크기 1B] C→S 스트림` | `corpus/`(티켓 · 토큰 HELLO · OPEN_LIVE(tile_px · ticket) · OPEN_PLAYBACK(tickets)) |
| `media_ticket` | `media/ticket.cpp` `verifyTicket`(+ 받아들인 티켓의 다시 발급 → 검증 일치) | `[0 문자열 그대로 · 1 본문을 고정 시험 키로 서명] 나머지` | `corpus/`(바른 · 만료 · 서명 틀림 · 본문 타입 틀림 · sid 없음) |
| `rest_dto` | nvrcore `dto.cpp` `from_json`(LoginRequest · Camera · User · RoleProfile — 새로 만들기 · merged 덮기 · to_json 왕복 일치) | `[대상 1B] 요청 본문 JSON` | `corpus/`(대상마다 정상 본문 하나) |

R23 퍼징 목록 가운데 내보내기 묶음은 아직 대상이 없다.

## 돌리는 법

**코퍼스 재생(기본 빌드, `scripts/check.ps1` 에 포함)** — 같은 진입 함수로 씨앗을 한 번씩 재생한다(대상마다 1초 안팎).

```powershell
ctest --test-dir build/check -C Release -L fuzz_corpus --output-on-failure
```

**libFuzzer + ASan(`fuzz` 프리셋)** — MSVC `/fsanitize=fuzzer /fsanitize=address`(clang-cl 이면 `-fsanitize=fuzzer,address`).
퍼징 실행 파일은 파서 소스만 다시 컴파일해 계측한다(다른 실행 파일은 계측하지 않는다).

```powershell
cmake --preset fuzz
cmake --build build/fuzz --config RelWithDebInfo --target fuzz_sdp        # 대상 하나, 또는 fuzz_<대상> 여럿
ctest --test-dir build/fuzz -C RelWithDebInfo -L "^fuzz$"                  # 대상마다 60초(fuzz.<대상>.run60)
```

8시간 연속 실행(한 대상). MSVC ASan 런타임 DLL(`clang_rt.asan_dynamic-x86_64.dll`)이 있는 `cl.exe` 폴더를 PATH 앞에 둔다.
새 입력은 첫 폴더(작업 폴더)에 쌓이므로 저장소의 `corpus/` 를 첫 폴더로 주지 않는다.

```powershell
$env:PATH = "<VS>\VC\Tools\MSVC\<버전>\bin\Hostx64\x64;" + $env:PATH
$t = "sdp"; $src = "apps/nvr-server/tests/fuzz"
New-Item -ItemType Directory -Force build/fuzz/work/$t, build/fuzz/artifacts | Out-Null
build/fuzz/bin/RelWithDebInfo/fuzz_$t.exe -max_total_time=28800 -timeout=10 -rss_limit_mb=2048 -print_final_stats=1 `
  -artifact_prefix=build/fuzz/artifacts/$t- build/fuzz/work/$t $src/$t/corpus 2>&1 | Tee-Object build/fuzz/$t-8h.log
```

`soap` 은 `apps/nvr-server/tests/onvif/data/axis` · `dahua` · `hikvision` 을, `ws_discovery` 는 `.../onvif/data/discovery` 를 씨앗 폴더로 더 준다
(`apps/nvr-server/tests/fuzz/CMakeLists.txt` 의 `CORPUS` 와 같다).

- **누수**: Windows 의 MSVC ASan 에는 LeakSanitizer 가 없다. Windows 기록에서는 `-rss_limit_mb` 초과 0 과 마지막 통계의 rss 가 시작 대비
  늘지 않음으로 판정하고, 누수 0 판정이 필요하면 같은 대상을 Linux clang(`-fsanitize=fuzzer,address`, LSan 기본 켬)으로 돌려 함께 남긴다.
- **컨테이너 주석**: MSVC 는 계측하지 않은 라이브러리와 섞으면 링크가 멈춰 퍼징 실행 파일에서 `_DISABLE_STRING_ANNOTATION` ·
  `_DISABLE_VECTOR_ANNOTATION` 을 켠다 — std::vector · std::string 의 남는 용량 안쪽 접근은 잡지 못한다(힙 경계 넘침은 잡는다).
- **찾은 입력**: `artifacts/` 의 `crash-*` · `timeout-*` · `oom-*` 는 고친 뒤 `<대상>/corpus/regress-<짧은 설명>` 으로 넣어 회귀 재생에 남긴다.
- **씨앗 다시 만들기**: `python -I apps/nvr-server/tests/fuzz/gen_corpus.py`(텍스트 · 패킷 씨앗), `.nvb` 형식이 바뀌면
  `cmake --build build/check --config Release --target fuzz_nvb_make_seed` 뒤 `build/check/bin/Release/fuzz_nvb_make_seed.exe apps/nvr-server/tests/fuzz/nvb_reader/corpus/seed.nvb`.

## 결과 기록 양식

실행마다 `docs/cert/fuzz/<yyyy-mm-dd>.md` 를 하나 만든다(형상 관리 대상 — 커밋한다). 아래를 복사해 채운다.

```markdown
# 퍼징 기록 <yyyy-mm-dd>

- 빌드: 커밋 <git sha> · 프리셋 fuzz(RelWithDebInfo) · 컴파일러 <MSVC 14.xx / clang-cl x.y> · `nvr_buildinfo.h` NVR_BUILD_NUMBER <n>
- 장비: <CPU · 코어 · 메모리 · OS> · 동시에 돈 작업: <없음 / …>
- 실행 옵션: `-max_total_time=28800 -timeout=10 -rss_limit_mb=2048`
- 실행한 사람: <이름>

| 대상 | 시작(UTC) | 끝(UTC) | 연속 시간 | 실행 수(execs) | exec/s | cov · ft | 코퍼스(개 · 바이트) | 최대 rss(MB) | 충돌 | 시간 초과 | 메모리 초과 | 누수(LSan) | 판정 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| rtsp_response | | | 8h | | | | | | 0 | 0 | 0 | 해당 없음(MSVC) | 통과 |
| sdp | | | | | | | | | | | | | |
| depacketizer | | | | | | | | | | | | | |
| rtcp | | | | | | | | | | | | | |
| soap | | | | | | | | | | | | | |
| ws_discovery | | | | | | | | | | | | | |
| nvb_reader | | | | | | | | | | | | | |
| media_framing | | | | | | | | | | | | | |

## 찾은 문제

| 대상 | 산출물(crash-… 등) | 원인 | 고친 커밋 | 회귀 코퍼스 파일 |
|---|---|---|---|---|

## 첨부

- 대상마다 마지막 통계(`-print_final_stats=1` 출력)와 로그 파일 경로
```
