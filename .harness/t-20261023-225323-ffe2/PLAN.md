# PLAN — c11 nvr-export: .nvb 복호화 → MP4 리먹스(FFmpeg) · 무결성 보고

## 목표
`apps/nvr-export`(CMakeLists.txt · src · tests)를 계약 11 대로 만든다. 기준: `scripts/check.ps1` 통과.
명세: PRD `docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md`(R1.5 키 계층 · R2.2 .nvb · 완료 기준 8) + 작업 지시의 계약 11.

## 진행
- [x] 기존 코드 파악: `libs/nvrstore`(BlockReader::peekHeader · KeyStore · RecIndex · KeyRing), `libs/nvrcore/nal.h`, `cmake/NvrDeps.cmake`(nvr_import_ffmpeg), `apps/nvr-server/tests/support`(findNvrDeps · Process · TempDir · pickEncoder · encoderArgs)
- [x] 기준선 `scripts/check.ps1` — 내 변경 전 108/108 통과
- [x] `apps/nvr-export/CMakeLists.txt` — FFmpeg 없으면 FATAL_ERROR, nvr-export 실행 파일(build/bin), FFmpeg DLL 복사
- [x] `apps/nvr-export/src/main.cpp` — 인자 · 키 · 레코드 읽기 · 리먹스 · 보고
- [x] `apps/nvr-export/tests` — nvr_export_test(5 case)
- [x] 수동 확인: ffprobe/ffmpeg 로 결과 mp4 디코딩, PATH 에 FFmpeg 없이 실행
- [x] 전체 `scripts/check.ps1` (아래 "검증" 참고)

## 코드 위치와 흐름
- `apps/nvr-export/src/main.cpp` (파일 하나)
  - `parseArgs`: `[--data-dir d] [--recindex db] [--kek kek.bin] [--passphrase p] [--from us] [--to us] -o out.mp4 [--report json] in.nvb...`
    `--data-dir` 이면 `d/recindex.db` · `d/keys/kek.bin`. 패스프레이즈 없으면 `NVR_KEK_PASSPHRASE`. 보고 기본 `<out>.report.json`.
  - `Keys`: 암호 파일을 처음 만날 때 kek.bin · recindex.db 가 있는지 보고(openOrCreate 가 새 KEK 를 만들지 않게) `KeyStore::openOrCreate` → `RecIndex::open` → `KeyRing::byId`.
  - `readFile`: `peekHeader` → key_id → DEK → `BlockReader` → `nextRecord` 반복. AuthFailed 는 세고 건너뜀, Truncated · BadHeader 는 잘림으로 보고하고 멈춤. FRAME · Video · H264/H265 · [from,to) 만 모은다.
  - `run`: kc_init → 모든 파일 읽기 → ts 로 stable_sort → 첫 키프레임부터 → 첫 키의 SPS/PPS(/VPS) 로 extradata · 해상도 → `writeMp4` → `kc_sha256` 로 결과 해시 → 보고 JSON. 종료 0(문제 없음)/3(무결성 문제, 결과는 씀)/1(실패, 반쯤 쓴 mp4 지움, 보고에 error).
  - `writeMp4`: avformat mp4 muxer, time_base 1/90000, pts=dts=(ts_us-t0)·0.09, Annex-B extradata · 패킷을 그대로 넘기면 movenc 가 avcC/hvcC · 길이 접두로 바꾼다(재인코딩 없음).
- `apps/nvr-export/tests/export_test.cpp`
  - `encodeRaw`: `pickEncoder` · `encoderArgs`(TestCamera 와 같은 우선순위 · 인자)로 lavfi testsrc 640x360 · 90프레임 · GOP 30 → `-f h264|hevc` 원시 파일(코덱별 캐시)
  - `splitAccessUnits`: `nal::splitAnnexB` 로 나눈 NAL 을 AU 로 묶음(첫 슬라이스 · AUD · 파라미터셋 · prefix SEI 가 새 AU 를 연다)
  - `record`: 임시 data-dir 에 KeyStore(반복 1000) · RecIndex · KeyRing(ARIA256-GCM) · BlockWriter 로 .nvb
  - case: `Codecs/ExportCodecTest.RemuxesWithoutReencoding/{h264,h265}`(코덱 · 해상도 · 패킷 90 · 키 3 · NAL 바이트 일치 · 보고 ok · output_sha256),
    `ExportTest.TamperedRecordIsReportedAndRestIsExported`(1바이트 변조 → 종료 3 · auth_failed=1 · 패킷 89),
    `ExportTest.RangeStartsAtFirstKeyframe`(from=프레임10 · to=프레임70 → 30..69, 키 2),
    `ExportTest.WrongPassphraseFails`(종료 1 · mp4 없음 · 보고 error)

## 검증(이 세션에서 돌린 명령과 결과)
- 기준선: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → `100% tests passed, 0 tests failed out of 108`(변경 전)
- `cmake --build build/check --config Release --target nvr_export_test` → 경고 0
- `build/check/bin/Release/nvr_export_test.exe` → `[  PASSED  ] 5 tests.`(전체 약 1.6초)
- 일회성 확인(임시 코드, 되돌림): 결과 mp4 를 ffprobe → `h264/avc1 640x360 duration=3.0 nb_frames=90`, `hevc/hev1 640x360 duration=3.0 nb_frames=90`; `ffmpeg -v error -i out.mp4 -f null -` 종료 0(디코딩 오류 없음)
- PATH 에서 ffmpeg/bin 을 빼고 `nvr-export.exe` 실행 → DLL 로드 성공(인자 오류로 종료 1, 보고 JSON 에 error)
- 전체 check.ps1: 결과는 아래 "최종 결과" 에 적는다.

## 최종 결과
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 0, `100% tests passed, 0 tests failed out of 113`(기준선 108 + nvr_export_test 5), 빌드 경고(C4xxx) 0.

## 남은 일 · 참고
- 서버 REST 내보내기(R12 `/api/v1/exports`)와의 연결은 이 카드 범위 밖이다. 인자 모양은 DECISIONS.md 1.
- `nvr_import_ffmpeg` 가 avcodec → swresample 의존을 달면 CMakeLists 의 swresample DLL 복사 줄을 지울 수 있다(DECISIONS.md 6).
- 결과 해시는 파일 전체를 메모리로 읽어 계산한다(kcrypto 에 증분 SHA-256 없음, DECISIONS.md 7).
