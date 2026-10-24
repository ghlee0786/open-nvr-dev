# PLAN — c10 입력 상한 · 퍼징(작업 목록 O16) — 재시도

## 목표
PRD R23 표의 입력 상한을 RTSP 메시지 · SDP · 디패킷화 · ONVIF SOAP · WS-Discovery 에 넣고(상한 통과 · 상한 + 1 거절 시험),
R23 퍼징 대상 8개(RTSP 응답 · SDP · RTP depacketizer · RTCP · SOAP · WS-Discovery · .nvb BlockReader · Media 프레이밍 Decoder)를
`apps/nvr-server/tests/fuzz/<대상>/` 에 libFuzzer 대상 + 씨앗 코퍼스로 둔다. 기본 빌드는 같은 진입 함수로 코퍼스를 재생하는 ctest,
`NVR_FUZZ=ON`(fuzz 프리셋)은 libFuzzer + ASan 실행 파일. 결과 기록 양식은 `docs/cert/fuzz/README.md`.

명세: PRD(main 커밋 46f7450) R23 · R22.7 · R13.4, 작업 목록 O16(`git show 46f7450:docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md`).

## 배경 — 이전 시도
- 이전 작업 t-20261024-083610-dd39(커밋 0d07e8f)가 O16 을 다 구현했고 그 작업 트리의 check.ps1 은 종료 0 이었다.
  통합 브랜치에 병합(8b23f09)한 뒤 검사에서 1건이 실패해 되돌려졌다(5a5bb42). 하네스가 준 출력은 vcpkg 단계에서 잘려
  어느 시험이 실패했는지 알 수 없다.
- 이번 작업: 8b23f09 의 내용(소유 경로 안 51개 파일)을 `git show 8b23f09:<경로> > <경로>` 로 그대로 되살리고(DECISIONS 12),
  전체 검사로 실패 원인을 찾는다.

## 진행
- [x] 8b23f09 의 소유 경로 파일 51개 복원(src/rtsp · src/onvif · tests/rtsp · tests/onvif · tests/fuzz/** · docs/cert/fuzz/README.md).
      `git diff --ignore-cr-at-eol 8b23f09 -- apps/nvr-server/src apps/nvr-server/tests/onvif apps/nvr-server/tests/rtsp` → 차이 없음.
- [x] `scripts/check.ps1` 1회차 → 종료 1(빌드 실패): `nvb_reader/fuzz_key.h` C2039 'DataKey' — 이전 시도가 되돌려진 c06 의 nvrstore API 를 썼다(= 병합 후 실패 원인, DECISIONS 14).
- [x] `nvb_reader/fuzz_key.h` · `fuzz.cpp` · `make_seed.cpp` 를 지금 API(`BlockReader(path, AeadContext*)` · `BlockWriter(path, info, aead, fsync)`)로 다시 씀, `seed.nvb` 다시 만듦.
- [x] 코퍼스 바이트 보존: `tests/fuzz/.gitattributes`(`*/corpus/** -text`) + `gen_corpus.py` 로 다시 만듦(DECISIONS 13).
- [x] README 의 nvb_reader 줄을 지금 API 에 맞춤.
- [x] `scripts/check.ps1` 2회차 → **종료 0**.

## 구현 요약(이전 시도와 같음)
- `src/rtsp/rtsp_message.*` — `kMaxRtspHead` 16 KiB(시작 줄 + 헤더 + 빈 줄) · `kMaxRtspHeaders` 100 · `kMaxRtspBody` 64 KiB. 머리 끝은 상한 안에서만 찾는다.
- `src/rtsp/sdp.*` — `kMaxSdpLine` 4 KiB · `kMaxSdpMedia` 16 · `kMaxSdpParamSet` 1 KiB · `kMaxSdpParamSetsTotal` 4 KiB(트랙 단위). 넘으면 nullopt → `unsupported`.
- `src/rtsp/depacketizer.*` — `kMaxAuBytes` 16 MiB − 32 · `kMaxAuNals` 1,024 → `markBroken`.
- `src/onvif/soap.*` — `kMaxSoapBytes` 1 MiB(httplib `set_payload_max_length`) · `kMaxXmlDepth` 64 · `kMaxXmlElements` 100,000(`withinXmlLimits`).
- `src/onvif/discovery.*` — `kMaxDiscoveredDevices` 1,024 · `kMaxDiscoveryXAddrs` 10 · `kMaxDiscoveryScopesBytes` 4 KiB, 메시지 XML 은 SOAP 깊이 · 요소 상한.
- 경계 시험(`*LimitBoundary` 등): tests/rtsp 의 rtsp_message · sdp · depacketizer, tests/onvif 의 soap · discovery.
- `tests/fuzz/` — `nvr_fuzz_target` 함수, `replay_main.cpp`, 대상 8개, `corpus/`(`gen_corpus.py` · `fuzz_nvb_make_seed`).

## 새로 온 사람을 위한 안내
- 상한 상수는 각 모듈 헤더의 `inline constexpr`. 시험 이름은 `*LimitBoundary`.
- 퍼징 대상 추가: `tests/fuzz/<대상>/fuzz.cpp`(LLVMFuzzerTestOneInput) + `corpus/` + `tests/fuzz/CMakeLists.txt` 에 `nvr_fuzz_target(...)` 한 줄.
- 기본 빌드 ctest `fuzz.<대상>.corpus`(라벨 `fuzz_corpus`), fuzz 프리셋 `fuzz_<대상>` · `fuzz.<대상>.run60`(라벨 `fuzz`).
- `tests/fuzz` 는 `apps/nvr-server/CMakeLists.txt` 의 `nvr_server_add_subdirs(tests)` 가 자동 포함.

## 검증(이 세션)
- `scripts/check.ps1`(복원 직후) → 종료 1, `fuzz_nvb_reader_replay` 컴파일 오류(C2039 'DataKey'). 다른 컴파일 오류 없음.
- `cmake --build build/check --config Release --target fuzz_nvb_reader_replay fuzz_nvb_make_seed` → 성공.
- `build/check/bin/Release/fuzz_nvb_make_seed.exe apps/nvr-server/tests/fuzz/nvb_reader/corpus/seed.nvb` → 0(5,574 B).
- `ctest --test-dir build/check -C Release -R ^fuzz\.` → 8/8 통과(2.4초).
- `nvr_rtsp_test --gtest_filter=*Limit*:RtspMessage.*:Sdp.*:Depacketizer.*` → 25개 통과.
- `nvrsrv_onvif_test --gtest_filter=OnvifSoap.*:OnvifDiscovery.*` → 18개 통과.
- `scripts/check.ps1` 2회차 → **종료 0**, "100% tests passed, 0 tests failed out of 418"(비활성 4개 제외, fuzz_corpus 8개 포함).
- fuzz 프리셋(`cmake --preset fuzz`) 빌드는 이번 세션에서 다시 돌리지 않았다 — 이전 시도에서 8개 대상 빌드 · 20초 실행을 확인했고, 이번에 바뀐 것은 nvb_reader 의 fuzz.cpp(재생 실행 파일과 같은 소스)뿐이다.

## 남은 일 · 범위 밖
- 대상마다 8시간 연속 기록(R22.7) — 사람이 `docs/cert/fuzz/README.md` 양식으로 남긴다.
- `verifyTicket` · REST DTO · 내보내기 묶음 퍼징은 이 카드의 대상 목록 밖.
- `scripts/check.ps1` 에서 대상마다 60초 실행 — DECISIONS 8.
- RTCP 복합 패킷 상한 — rtcp.cpp 소유 밖. 퍼징 대상만 둔다.
