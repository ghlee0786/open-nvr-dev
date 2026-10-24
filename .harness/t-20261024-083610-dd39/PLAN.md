# PLAN — c10 입력 상한 · 퍼징(작업 목록 O16)

## 목표
PRD R23 표의 입력 상한을 RTSP 메시지 · SDP · 디패킷화 · ONVIF SOAP · WS-Discovery 에 넣고(상한 통과 · 상한 + 1 거절 시험),
R23 퍼징 대상 8개(RTSP 응답 · SDP · RTP depacketizer · RTCP · SOAP · WS-Discovery · .nvb BlockReader · Media 프레이밍 Decoder)를
`apps/nvr-server/tests/fuzz/<대상>/` 에 libFuzzer 대상 + 씨앗 코퍼스로 둔다. 기본 빌드는 같은 진입 함수로 코퍼스를 재생하는 ctest,
`NVR_FUZZ=ON`(fuzz 프리셋)은 libFuzzer + ASan 실행 파일. 결과 기록 양식은 `docs/cert/fuzz/README.md`.

명세: PRD(main 커밋 46f7450) R23 · R22.7 · R13.4, 작업 목록 O16(`git show 46f7450:docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md`).

## 진행
- [x] `src/rtsp/rtsp_message.*` — `kMaxRtspHead` 16 KiB(시작 줄 + 헤더 + 빈 줄) · `kMaxRtspHeaders` 100 · `kMaxRtspBody` 64 KiB. 머리 끝은 상한 안에서만 찾는다(상한을 넘는 머리가 한꺼번에 와도 거절 — 예전엔 한꺼번에 오면 통과했다). 헤더 101개 이상 → Error.
- [x] `src/rtsp/sdp.*` — `kMaxSdpLine` 4 KiB(줄바꿈 빼고) · `kMaxSdpMedia` 16 · `kMaxSdpParamSet` 1 KiB · `kMaxSdpParamSetsTotal` 4 KiB(트랙 단위, sprop-parameter-sets · vps · sps · pps). 넘으면 nullopt → rtsp_client 가 `unsupported`.
- [x] `src/rtsp/depacketizer.*` — `kMaxAuBytes` 16 MiB − 32 · `kMaxAuNals` 1,024 → `markBroken`(AU 버림 · 다음 키프레임까지).
- [x] `src/onvif/soap.*` — `kMaxSoapBytes` 1 MiB(httplib `set_payload_max_length`, 받는 중 끊음) · `kMaxXmlDepth` 64 · `kMaxXmlElements` 100,000(`withinXmlLimits`, pugixml traverse). 넘으면 `ok=false` · 본문 비움.
- [x] `src/onvif/discovery.*` — `kMaxDiscoveredDevices` 1,024(메시지 하나 · 스캔 전체 `addDiscovered`) · `kMaxDiscoveryXAddrs` 10 · `kMaxDiscoveryScopesBytes` 4 KiB, 메시지 XML 은 SOAP 깊이 · 요소 상한.
- [x] 경계 시험 — `tests/rtsp/rtsp_message_test.cpp`(HeadLimitBoundary · HeaderCountLimitBoundary · BodyLimitBoundary) · `sdp_test.cpp`(Line · MediaCount · ParamSet · ParamSetTotal) · `depacketizer_test.cpp`(AuSize · NalCount) · `tests/onvif/soap_test.cpp`(XmlDepthAndElement · ResponseLimit — httplib 가짜 서버) · `discovery_test.cpp`(Device · XAddrs · Scopes · DeepMessageIsDropped).
- [x] `tests/fuzz/` — `CMakeLists.txt`(`nvr_fuzz_target`), `replay_main.cpp`, 대상 8개 `fuzz.cpp`, `corpus/`(`gen_corpus.py` 로 생성 · nvb 는 `fuzz_nvb_make_seed`), `nvb_reader/fuzz_key.h` · `make_seed.cpp`.
- [x] `docs/cert/fuzz/README.md` — 대상 표 · 돌리는 법 · 8시간 기록 양식(사람이 채움).
- [x] fuzz 프리셋 빌드로 libFuzzer 대상 컴파일 · 짧은 실행 확인(아래 "검증") — MSVC 컨테이너 주석 불일치(LNK2038)를 `_DISABLE_*_ANNOTATION` 으로 풀었다(DECISIONS 10).
- [x] `scripts/check.ps1` 전체 실행(아래 "검증")

## 새로 온 사람을 위한 안내
- 상한 상수는 모두 각 모듈 헤더에 `inline constexpr` 로 있다(위 목록). 시험 이름은 `*LimitBoundary`.
- 퍼징 대상 추가: `apps/nvr-server/tests/fuzz/<대상>/fuzz.cpp`(LLVMFuzzerTestOneInput) + `corpus/` 를 만들고 `tests/fuzz/CMakeLists.txt` 에 `nvr_fuzz_target(<대상> LIBS … INSTRUMENT <계측할 파서 소스> [CORPUS <기존 시험 자료 폴더>])` 한 줄.
- 기본 빌드: ctest `fuzz.<대상>.corpus`(라벨 `fuzz_corpus`). fuzz 프리셋: 실행 파일 `fuzz_<대상>` · ctest `fuzz.<대상>.run60`(라벨 `fuzz`, 60초).
- `tests/fuzz` 는 `apps/nvr-server/CMakeLists.txt` 의 `nvr_server_add_subdirs(tests)` 가 자동으로 포함한다(NVR_BUILD_TESTS).

## 검증(이 세션에서 돌린 것)
- 기반: `scripts/check.ps1`(변경 중간 상태) → 종료 8, 421 중 1 실패 `MediaServerTest.LiveLatencyP99IsRecorded`(p99 227 ms > 100 ms — 라이브 지연 부하 시험, 앞 작업 t-20261024-072743 기록에도 같은 실패. RTSP · ONVIF 와 무관).
- `cmake --build build/check --config Release --target nvr_rtsp_test nvrsrv_onvif_test fuzz_*_replay fuzz_nvb_make_seed` → 성공.
- `nvr_rtsp_test --gtest_filter=*Limit*` → 9개 통과. `nvr_rtsp_test --gtest_filter=RtspMessage.*:Sdp.*:Depacketizer.*` → 25개 통과.
- `nvrsrv_onvif_test --gtest_filter=OnvifSoap.*:OnvifDiscovery.*` → 18개 통과.
- `ctest --test-dir build/check -C Release -R ^fuzz\.` → 8/8 통과(합 4.4초).
- 작은 예제로 MSVC 14.42 `cl /fsanitize=fuzzer /fsanitize=address` + 별도 `link /INCREMENTAL:NO` → 링크 · 실행 성공(라이브러리 자동 추론).
- `cmake --preset fuzz` + `cmake --build build/fuzz --config RelWithDebInfo --target fuzz_<8개>` → 첫 시도 LNK2038(annotate_string/vector) → 정의 추가 후 8개 모두 빌드.
- 대상마다 `fuzz_<대상>.exe -max_total_time=20 -timeout=10 -rss_limit_mb=2048 <작업 폴더> <corpus> [onvif data]` → 8개 모두 종료 0, 충돌 0.
  ft 증가: rtsp_response 779→2708 · sdp 986→3423 · depacketizer 589→1778 · rtcp 225→291 · soap 4556→5701 · ws_discovery 1687→3602 · nvb_reader 1303→1764 · media_framing 1380→4450.
  (nvb_reader 의 INITED ft 1303 은 씨앗이 헤더 태그를 통과해 레코드 경로까지 들어갔음을 뜻한다.)
- `ctest --test-dir build/fuzz -N -L fuzz` → `fuzz.<대상>.corpus` · `fuzz.<대상>.run60` 16개 등록 확인.
- `scripts/check.ps1` 1회차 → 종료 8, 444 중 1 실패 `RtspClientAuth.CredentialsAndFastReconnectCache`(mediamtx SETUP 응답 10초 시간 초과 — 파서 Error 가 아님). 단독 `ctest -R "RtspClientAuth|RtspClientFake" --repeat until-fail:3` → 13개 × 3회 모두 통과.
- `scripts/check.ps1` 2회차 → **종료 0**(444 중 비활성 4 빼고 전부 통과, fuzz_corpus 8개 포함).

## 남은 일 · 범위 밖
- 대상마다 8시간 연속 기록(R22.7) — 사람이 `docs/cert/fuzz/README.md` 양식으로 남긴다.
- R23 목록 중 `verifyTicket` · REST DTO 역직렬화 · 내보내기 묶음 퍼징은 이 카드의 대상 목록 밖.
- `scripts/check.ps1` 에서 대상마다 60초 실행 — DECISIONS 8(check.ps1 소유 카드가 세 줄 추가).
- RTCP 복합 패킷 상한(2 KiB · 64 KiB) — rtcp.cpp 는 이 카드 소유 밖(카드 goal 의 상한 목록에도 없음). 퍼징 대상만 둔다.
