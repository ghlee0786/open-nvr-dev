# PLAN — c2: nvrcore 공용 라이브러리 + nvr-server 빌드 골격 + 시험 카메라 지원

## 목표
factory f-20261023-213639-5880 의 카드 c2. 계약 2(libs/nvrcore) · 계약 3(apps/nvr-server 골격 · tests/support)을 이름 · 시그니처 그대로 구현한다.
계약 전문은 `.git/harness/factory/f-20261023-213639-5880/run.json` 의 `plan.contracts`(작업 프롬프트에서는 잘려 있었다), 명세는 `docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md`(R2.2 · R5.3 · R6 · R8 · R12 · R13).
쓰기 허용 경로: `libs/nvrcore/**`, `vcpkg.json`, `apps/nvr-server/CMakeLists.txt`, `apps/nvr-server/src/common/**`, `apps/nvr-server/tests/support/**`.

## 진행
- [x] libs/nvrcore 헤더 9개 + 구현(`include/nvrcore/*.h`, `src/*.cpp`), 정적 대상 `nvrcore`(nlohmann_json · spdlog PUBLIC)
  - types(Codec · Track · Frame · StreamParams · codecName/codecFromName), uuid(v4 · parse · str · 비교), time(nowUs · dayOf · dayStartUs · isoUtc)
  - encoding(base64 · hex · crc32 zlib 호환), legacy_hash(MD5 · SHA-1 — 프로토콜 호환 전용 주석)
  - nal(splitAnnexB · isKeyframe · ParamSets · collect/has/toAnnexB/prepend(AUD 뒤에 삽입) · spsResolution H.264/H.265 — H.265 는 profile_tier_level 건너뛰고 pic_width/height + conformance window)
  - log(spdlog 회전 10 MiB × 5 + 콘솔, 한 줄 JSON + "ts"), media_protocol(R13 헤더 16B LE · FRAME 머리 16B · Decoder), dto(계약의 모든 구조체 + to_json/from_json · errorJson · nvr::perm)
- [x] libs/nvrcore/tests → `nvrcore_test`(36 case): base64/hex/crc32 알려진 값, MD5 RFC 1321 · SHA-1 FIPS 180(백만 'a' 포함), UUID 왕복, dayOf/dayStartUs, Annex-B 분할(3·4바이트), 실제 SPS(libopenh264 1280x720 · 1920x1080 크롭, libkvazaar H.265 1280x720 · 1920x1080), Media 왕복 · 잘린 입력 · 잘못된 magic · 초과 길이, DTO 왕복(Camera · RoleProfile · LoginResponse 등), 로그 파일 JSON 줄
- [x] apps/nvr-server/CMakeLists.txt: `NVR_SERVER_SRC_DIR`, `nvr_server_module`(SOURCES 없으면 INTERFACE), `nvr_server_test`(gtest_main · nvr_test_support · NVR_SOURCE_DIR · PRE_TEST · TIMEOUT 300), src/* · tests/* 이름순 자동 포함
- [x] src/common: `nvrsrv_common`(INTERFACE) + `common/interfaces.h`(IFrameSink · ILiveChannelControl · ISecretBox)
- [x] tests/support → `nvr_test_support`(헤더 "support/test_support.h"): findNvrDeps · allocatePort · TempDir · Process(Windows CreateProcessW + Job KILL_ON_JOB_CLOSE + 상속 핸들 제한 / POSIX fork·execve + 프로세스 그룹 + PDEATHSIG) · TestCamera(mediamtx + ffmpeg 2개)
- [x] tests/support 시험 → `nvr_test_support_test`(14 case + DISABLED 보조 2개): nvr-deps 찾기 · 없을 때 메시지 · 도구 없을 때 TestCamera 메시지, allocatePort 중복 없음, TempDir 삭제, Process 출력 · env · 종료 코드 · 손자까지 kill · 소멸자 kill, TestCamera H.264 · H.265 /main · /sub 준비(SDP rtpmap 확인), 인증, 게시자 정지/재시작, 두 카메라 다른 포트
- [x] vcpkg.json: 고치지 않음(asio · cpp-httplib · gtest · nlohmann-json · pugixml · spdlog · sqlite3 로 충분)

## 검증(이 세션에서 돌린 명령과 결과)
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, `100% tests passed, 0 tests failed out of 52`(DISABLED 보조 2개는 "Not Run (Disabled)" 로 실패가 아님), ctest 16초
- `ctest --test-dir build/check -C Release -j 12 --timeout 300` 3회 → 모두 52/52 통과(2.5~4초), 끝난 뒤 mediamtx/ffmpeg 프로세스 0개
- `cmake --build build/check --config Release --parallel --clean-first` → 경고 0개(MSVC /W4)
- 수동: kvazaar 게시 스트림을 ffprobe 로 받아 30프레임마다 I(1280x720) 확인

## 발견(뒤 카드가 알아야 할 것)
- 이 PC 의 ffmpeg n8.1 LGPL: libx264 · libx265 없음, `hevc_mf` 는 목록에 있으나 열리지 않음 → H.264=libopenh264, H.265=libkvazaar 가 고른다.
- kvazaar 기본은 길이 16 의 B-GOP(재정렬)라 `-bf 0` · `period=30` 과 맞지 않는다 → `-kvazaar-params preset=ultrafast,period=G,gop=0,open-gop=0,vps-period=1`(IDR 마다 VPS/SPS/PPS). libopenh264 는 IDR 마다 SPS/PPS 를 싣는다.
- mediamtx v1.21.2: `moq`(QUIC 8892/8893) 서버도 기본으로 켜져 있어 함께 끈다. 자격 증명 문자 제한이 있고, 틀린 자격 증명에는 약 2초 뒤 401.
- Windows 에서 `std::filesystem::path::string()` · `path(std::string)` 은 ANSI 코드 페이지다. 소스는 /utf-8 이므로 한글이 섞인 경로를 Process 인자 · 메시지에 넣을 때는 `nvr::test::utf8Path` 를 쓴다.
- TestCamera 준비 시간은 약 1초, mediamtx 를 쓰는 case 는 1~3초.

## 남은 일
- 없음(카드 범위 완료). POSIX 경로(fork/execve)는 Linux 에서 빌드 · 시험하지 못했다 — 이 환경은 Windows 뿐이다.

## 결정
`DECISIONS.md` 참고(LoginResponse.user 는 User 객체, 위치 필드 optional, password 직렬화, UUID 난수원, 인코더 시험 인코딩, 시험 카메라 인증 구성, 공개 도우미 추가, INTERFACE 모듈, 로그 수준).
