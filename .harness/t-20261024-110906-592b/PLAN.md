# PLAN — c14 제품 무결성 매니페스트 라이브러리 · nvr-sign(작업 목록 O6 의 라이브러리 · 도구 부분) — 2회차

## 목표
- 새 `libs/nvrintegrity`(대상 `nvrintegrity`, 헤더 `nvrintegrity/integrity_service.h`): `manifest.json` + `manifest.sig`(ECDSA P-256) 검증.
  해시는 `kc_sha256`, 서명은 `kc_ecdsa_p256_verify`. `IntegrityService::verifyInstall(dir) → Report{ok, failures[]}`.
  공개키 내장(출시 키 · 개발 키). 개발 키 서명은 strict 판정(`kc_module_info` 끝 낱말)에서 거부.
- 서명 도구 `apps/nvr-sign`(출시 머신 전용, OpenSSL 서명). 개발 키는 저장소 시험 자료, 출시 키는 저장소 밖 경로 인자.
- 서버 배선(시동 · 하루 1회 · `POST /api/v1/integrity/verify` · `integrity.failed`)은 c36 — 이 카드 범위 밖.

## 1회차가 병합되지 못한 이유와 2회차에서 고친 것
- 통합 작업 트리 `.harness-worktrees/f-20261024-041346-92f1-int/build/check/Testing/Temporary/LastTest.log` 를 보니
  실패 8건 = IntegrityTest 8건 전부, 모두 SetUp 의 `copy_file: … libs/nvrintegrity/tests/data/test_release_key.pem` 경로 없음.
- 1회차 커밋(178df58)에 `.pem` 두 개(개발 키 · 시험 출시 키)가 들어가지 않았다(하네스가 키 파일을 거른 것으로 보임). 코드 결함이 아니다.
- 2회차: 1회차 파일을 `git archive 178df58 libs/nvrintegrity apps/nvr-sign` 로 되살리고
  - 개발 키 → `apps/nvr-sign/testdata/dev_signing_key.hex`(같은 키의 PKCS#8 DER hex, 내장 공개키 변경 없음)
  - 시험 출시 키 → 시험 소스 상수 `kTestReleaseKeyHex`, 시험마다 임시 폴더에 쓴다(`tests/data/` 폴더 없앰)
  - nvr-sign 이 PEM(`-----BEGIN` 이 있으면)과 DER hex 를 둘 다 읽는다(`d2i_AutoPrivateKey`)
  - "저장소 안 출시 키 거부" 시험은 개발 키 파일 경로로 release 서명을 시도한다.
  결정은 DECISIONS.md 9번(1~8번은 1회차 결정 그대로).

## 진행
- [x] 1회차 실패 원인 확인(위)
- [x] 1회차 파일 복원 · 키 형식 변경 · 시험 수정
- [x] `nvrintegrity_test` 8건 통과
- [x] nvr-sign 수동 확인: 저장소 밖 PEM 으로 release 서명 rc=0, 개발 키 hex 로 dev 서명 rc=0
- [x] 전체 `scripts/check.ps1` — 종료 코드 0(아래 "검증")

## 어디에 무엇이 있나
- `libs/nvrintegrity/include/nvrintegrity/integrity_service.h` — API(`TrustedKey` · `Mode` · `modeFromModuleInfo` · `embeddedKeys` · `keyId` · `IntegrityService`).
- `libs/nvrintegrity/src/integrity_service.cpp` — 검증 순서: kcrypto APPROVED 확인 → manifest.json(≤16MiB) · manifest.sig(정확히 64B) 읽기 →
  SHA-256(매니페스트 바이트) 에 대해 믿는 키를 다 대 봄 → strict 이고 개발 키면 거부 → JSON 해석(format 1 · channel = 키 쓰임 · key_id = 키 · product_version = NVR_PRODUCT_VERSION)
  → 파일마다 경로 안전 · 중복 · 존재 · 크기 · SHA-256 → 폴더를 훑어 매니페스트에 없는 파일은 실패.
- 개발 키 공개키는 소스 상수 `kDevPubHex`, 출시 키 공개키는 CMake 캐시 `NVR_RELEASE_SIGN_PUBKEY`(기본 빈 값 → 개발 키만 내장).
- `apps/nvr-sign/src/main.cpp` — 사용법 · 매니페스트 형식은 머리 주석. `--channel release` 인데 키가 저장소(`CMAKE_SOURCE_DIR`) 안이면 거부.
- 시험: `libs/nvrintegrity/tests/integrity_service_test.cpp` — 실제 exe(nvr-sign.exe 사본) · dll(kcrypto.dll 사본) · 리소스(json)로 가짜 설치 폴더를 만들고 nvr-sign 으로 서명.
- 서명 도구를 apps/nvr-sign 에 두는 이유: 루트 CMakeLists.txt 가 `libs/*` · `apps/*` 만 자동으로 넣고 루트는 아무도 고치지 않는다(DECISIONS 1).

## 발견
- OpenSSL DLL 에 `FILE*` 를 넘기면 "OPENSSL_Uplink … no OPENSSL_Applink" 로 죽는다 → 메모리 BIO 사용(1회차).
- PRD 변경 필요: R1.3 · kcrypto C API 에 이어 계산하는 SHA-256 이 없어 큰 파일도 통째로 읽어 해시한다 · 제안 `kc_sha256_init/update/final` 추가(1회차).
- `.pem` 파일은 하네스 커밋에서 빠진다 — 키 시험 자료는 hex 텍스트나 소스 상수로 둔다.
- 이 PC 의 PowerShell 에는 cmake 가 PATH 에 없다 — `C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe`.

## 검증(이 세션에서 돌린 명령과 결과)
- `cmake -S . -B build/check -G "Visual Studio 17 2022" -A x64 -DNVR_DEPS=D:\workspace_cpp\nvr-deps` → 0
- `cmake --build build/check --config Release --target nvrintegrity_test nvr-sign --parallel` → 0
- `ctest --test-dir build/check -C Release -R IntegrityTest --output-on-failure` → 8/8 통과
- nvr-sign 수동: `%TEMP%\pemchk\k.pem`(PEM) `--channel release` → rc=0, `apps\nvr-sign\testdata\dev_signing_key.hex` `--channel dev` → rc=0
- 전체 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1`
  - 1회: 종료 코드 8 — 428건 중 1건 실패 `Codecs/RtspClientCodec.StagesFirstKeyframeTimestampsAndFps/h265`(RTSP 수집 시험, 내 변경과 무관 · 다른 작업 트리 기록에서도 자주 흔들린 시험). 그 시험만 다시 돌리면 2/2 통과.
  - 2회: **종료 코드 0**, `100% tests passed, 0 tests failed out of 428`(IntegrityTest 8건 포함).

## 남은 일(다른 카드)
- c36: 서버 시동 · 하루 1회 · `POST /api/v1/integrity/verify` 배선, 실패 시 기동 중단 · `integrity.failed`. 빌드 후 설치 폴더 서명 단계(개발 빌드 = 개발 키).
- 출시 키 생성(출시 머신) · release 프리셋에 `NVR_RELEASE_SIGN_PUBKEY` 넣기(CMakePresets.json 소유 카드).
