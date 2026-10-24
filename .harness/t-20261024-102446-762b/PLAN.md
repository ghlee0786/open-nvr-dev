# PLAN — c14 제품 무결성 매니페스트 라이브러리 · nvr-sign(작업 목록 O6 의 라이브러리 · 도구 부분)

## 목표
- 새 `libs/nvrintegrity`(대상 `nvrintegrity`, 헤더 `nvrintegrity/integrity_service.h`): `manifest.json` + `manifest.sig`(ECDSA P-256) 검증.
  해시는 `kc_sha256`, 서명은 `kc_ecdsa_p256_verify`. `IntegrityService::verifyInstall(dir) → Report{ok, failures[]}`.
  공개키 내장(출시 키 · 개발 키). 개발 키 서명은 strict 판정(`kc_module_info` 끝 낱말)에서 거부.
- 서명 도구 `apps/nvr-sign`(출시 머신 전용, OpenSSL 서명). 개발 키는 저장소 시험 자료, 출시 키는 저장소 밖 경로 인자.
- 서버 배선(시동 · 하루 1회 · `POST /api/v1/integrity/verify` · `integrity.failed`)은 c36 — 이 카드 범위 밖.

## 진행
- [x] 명세 읽기: 작업 목록 O6, PRD R21.7 · R21.8(`git show 46f7450:…`)
- [x] `libs/nvrintegrity` 라이브러리 · 헤더 · CMakeLists
- [x] `apps/nvr-sign` 도구 · 개발 키 `apps/nvr-sign/testdata/dev_signing_key.pem`
- [x] 시험 `libs/nvrintegrity/tests/integrity_service_test.cpp`(8건) — 통과
- [x] 전체 `scripts/check.ps1` — 종료 코드 0(아래 "검증")

## 어디에 무엇이 있나
- `libs/nvrintegrity/include/nvrintegrity/integrity_service.h` — API(`TrustedKey` · `Mode` · `modeFromModuleInfo` · `embeddedKeys` · `keyId` · `IntegrityService`).
- `libs/nvrintegrity/src/integrity_service.cpp` — 검증 순서: kcrypto APPROVED 확인 → manifest.json(≤16MiB) · manifest.sig(정확히 64B) 읽기 →
  SHA-256(매니페스트 바이트) 에 대해 믿는 키를 다 대 봄 → strict 이고 개발 키면 거부 → JSON 해석(format 1 · channel = 키 쓰임 · key_id = 키 · product_version = NVR_PRODUCT_VERSION)
  → 파일마다 경로 안전 · 중복 · 존재 · 크기 · SHA-256 → 폴더를 훑어 매니페스트에 없는 파일은 실패.
- 개발 키 공개키는 소스 상수 `kDevPubHex`, 출시 키 공개키는 CMake 캐시 `NVR_RELEASE_SIGN_PUBKEY`(기본 빈 값 → 개발 키만 내장).
- `apps/nvr-sign/src/main.cpp` — 사용법 · 매니페스트 형식은 머리 주석. `--channel release` 인데 키가 저장소(`CMAKE_SOURCE_DIR`) 안이면 거부.
- 시험 출시 키: `libs/nvrintegrity/tests/data/test_release_key.pem`(공개키는 시험 소스 `kTestReleasePubHex`). 시험은 이 키를 임시 폴더로 복사해 release 서명한다(저장소 안 경로 거부를 피해서 — 그 거부 자체도 시험한다).
- 키는 `openssl ecparam -name prime256v1 -genkey -noout` 로 만들었다. 공개키 hex: `openssl ec -in k.pem -pubout -outform DER | tail -c 65 | xxd -p -c 65`.

## 결정 · 발견
- 결정은 `DECISIONS.md`(위치 apps/nvr-sign · 새 라이브러리 · 출시 공개키 캐시 변수 · 미등록 파일 실패 · 키 고르기 · sig 형식 · 도구 해시 · 버전 검사).
- 발견: OpenSSL DLL 에 `FILE*` 를 넘기면(`PEM_read_PrivateKey`) "OPENSSL_Uplink … no OPENSSL_Applink" 로 죽는다 → 메모리 BIO(`PEM_read_bio_PrivateKey`)로 바꿨다.
- 발견: kcrypto C API 에는 이어 계산하는 SHA-256 이 없어 큰 파일(Qt · FFmpeg DLL)도 통째로 읽어 해시한다. 메모리 부담이 크면
  PRD 변경 필요: R1.3 · 큰 파일 무결성 검증의 메모리 · 제안 `kc_sha256_init/update/final`(또는 컨텍스트형) 추가.
- 발견: 멀티 구성 생성기라 출력은 `build/check/bin/Release/`.

## 검증(이 세션에서 돌린 명령과 결과)
- `cmake -S . -B build/check -G "Visual Studio 17 2022" -A x64 -DNVR_DEPS=D:\workspace_cpp\nvr-deps` → 0
- `cmake --build build/check --config Release --target nvrintegrity_test nvr-sign --parallel` → 0(내 파일 경고 없음)
- `ctest --test-dir build/check -C Release -R IntegrityTest --output-on-failure` → 8/8 통과
  (DevSignedInstallVerifiesInDevMode · OneByteTamperOfExeDllResourceFails · SignatureOrManifestTamperFails · MissingOrExtraFileFails ·
   StrictModeRejectsDevKeySignature · DefaultServiceFollowsModuleInfo · ChannelAndVersionMustMatch · SignToolRefusesReleaseKeyInsideRepository)
- 전체 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1`
  - 1회차: 종료 코드 8 — 428건 중 1건 실패 `ClusterTest.PromotesWhenActiveStopsAndWitnessVisible`(cluster_test.cpp:275, 승격 시간 613ms < 하한 700ms).
    내 변경과 무관(클러스터 코드 · 시간 하한)하고 따로 다시 돌리면 통과. 다른 카드 소유라 손대지 않았다.
  - nvr-sign 에 개인키 PEM 지우기(OPENSSL_cleanse)를 더한 뒤 2회차: **종료 코드 0**, `100% tests passed, 0 tests failed out of 428`(IntegrityTest 8건 포함).

## 남은 일(다른 카드)
- c36: 서버 시동 · 하루 1회 · `POST /api/v1/integrity/verify` 배선, 실패 시 기동 중단 · `integrity.failed`. 빌드 후 설치 폴더 서명 단계(개발 빌드 = 개발 키).
- 출시 키 생성(출시 머신) · release 프리셋에 `NVR_RELEASE_SIGN_PUBKEY` 넣기(CMakePresets.json 소유 카드).
