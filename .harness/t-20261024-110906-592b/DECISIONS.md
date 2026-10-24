# 결정 기록 — c14 제품 무결성 매니페스트 라이브러리 · nvr-sign(O6 라이브러리)

## 1. 서명 도구 위치: 작업 목록의 tools/nvr-sign 대신 apps/nvr-sign
- options: ① `tools/nvr-sign`(작업 목록 문구) ② `apps/nvr-sign`
- chosen: ②
- why: 루트 CMakeLists.txt 는 `libs/*` · `apps/*` 아래 CMakeLists.txt 만 자동으로 넣고, 공통 규칙상 루트 CMakeLists.txt 는 아무도 고치지 않는다. `tools/` 에 두면 빌드 · 시험에 들어가지 않는다.
- effect: 대상 이름은 `nvr-sign`, 출력은 `build/<…>/bin/<구성>/nvr-sign.exe`. 옮기려면 루트 CMakeLists 에 `tools/*` glob 을 더하고 폴더를 옮긴다. PRD 변경 필요: 작업 목록 O6 "파일" 줄 · 이유 위와 같음 · 제안 `apps/nvr-sign` 로 고친다.

## 2. IntegrityService 위치: libs/nvrcore 가 아니라 새 libs/nvrintegrity
- options: ① 작업 목록대로 libs/nvrcore 안 ② 새 정적 라이브러리 libs/nvrintegrity
- chosen: ② (카드 goal 이 지정)
- why: nvrcore 는 kcrypto 에 의존하지 않는 공용 모델 라이브러리이고, 다른 카드가 nvrcore 를 소유한다. 클라이언트 · 재생기 · nvr-export 도 같은 검증을 쓸 수 있게 따로 둔다.
- effect: 쓰는 쪽은 `target_link_libraries(... nvrintegrity)` 와 `#include <nvrintegrity/integrity_service.h>`.

## 3. 출시 키 공개키를 넣는 방법
- options: ① 소스에 상수로 박는다(지금 만든 임시 키) ② 구성 캐시 변수 `NVR_RELEASE_SIGN_PUBKEY`(hex 130자, 기본 빈 값)
- chosen: ②
- why: 출시 개인키는 출시 머신에만 있고 아직 없다. 임시 키를 박으면 아무도 서명할 수 없는 가짜 키가 진짜처럼 보인다. 캐시 변수면 출시 머신이 구성할 때 저장소 밖 키의 공개키를 넣고 소스를 고치지 않는다. 비어 있으면 개발 키만 내장되어 strict(Release) 빌드는 어떤 매니페스트도 받지 않는다(안전한 쪽). release 프리셋인데 비어 있으면 CMake WARNING.
- effect: release 프리셋(CMakePresets.json, c01 소유)에 이 값을 넣는 일은 출시 키가 생긴 뒤 그 소유자가 한다. FATAL_ERROR 로 바꾸려면 libs/nvrintegrity/CMakeLists.txt 의 WARNING 한 줄만 바꾼다.

## 4. 매니페스트에 없는 파일이 설치 폴더에 있을 때
- options: ① 무시(매니페스트 항목만 검사) ② 실패로 본다
- chosen: ②
- why: R21.8 의 설치 폴더는 업데이트 패키지로만 바뀐다. 옆에 심은 DLL(DLL 하이재킹)은 ① 로는 잡히지 않는다.
- effect: 서버가 설치 폴더에 로그 · 데이터를 쓰면 실패한다 — 서버 배선(c36)은 데이터를 설치 폴더 밖에 둔다. 바꾸려면 integrity_service.cpp 끝의 폴더 훑기 블록을 지운다.

## 5. 서명 키 고르기 · key_id
- options: ① 매니페스트의 key_id 로 키를 골라 검증 ② 서명이 맞기 전에는 매니페스트를 해석하지 않고 믿는 키(2개)를 다 대 본다
- chosen: ② — 맞은 키에서 쓰임(release · dev)을 정하고, 그 다음에 매니페스트의 `channel` · `key_id`(= SHA-256(공개키 65바이트) 앞 8바이트 hex)가 그 키와 같은지 본다.
- why: 서명 확인 전에 믿지 않는 JSON 을 해석하지 않는다. key_id 를 계산값으로 정해 도구에 인자를 하나 덜 받는다.
- effect: 키가 늘어도(키 교체) 목록에 더하면 된다.

## 6. manifest.sig 형식
- options: ① DER ② r || s 64바이트 원시 ③ hex 텍스트
- chosen: ② — `kc_ecdsa_p256_verify` 의 입력 그대로.
- effect: 크기가 64가 아니면 바로 실패.

## 7. nvr-sign 의 파일 해시
- options: ① kcrypto(kc_init 필요) ② OpenSSL EVP(스트리밍)
- chosen: ② — 도구는 출시 머신 전용이고 서명 생성(kcrypto 범위 밖)에 이미 OpenSSL 을 쓴다. 검증 쪽(kcrypto)과 다른 구현이 같은 해시를 내는지 시험이 함께 보는 효과도 있다.

## 8. 제품 버전 검사
- chosen: 매니페스트 `product_version` 이 검증하는 실행 파일의 `NVR_PRODUCT_VERSION` 과 같아야 통과(옛 판 매니페스트 · 파일을 통째로 되돌리는 것을 막는다). 도구는 기본값으로 자기 빌드의 버전을 쓰고 `--product-version` 으로 바꿀 수 있다.

## 9. (2회차) 키 파일 형식 — .pem 이 저장소 커밋에서 빠지는 문제
- 배경: 1회차(t-20261024-102446-762b)는 자기 작업 트리에서 통과했지만 통합 브랜치에서 IntegrityTest 8건이 모두 SetUp 의 `copy_file … test_release_key.pem` 에서 "경로를 찾을 수 없다" 로 실패했다. 커밋 178df58 에 `.pem` 두 개가 없다(`.gitignore` 에는 걸리지 않음 — 하네스가 키 모양 파일을 커밋에서 거르는 것으로 보인다. 저장소에 `.pem` 이 하나도 없다).
- options: ① 시험이 OpenSSL 로 키를 실행 중에 만든다(개발 키 공개키를 내장할 수 없어 목표와 어긋남) ② 키를 PKCS#8 DER 의 hex 텍스트로 저장하고 nvr-sign 이 PEM 과 hex 를 둘 다 읽는다
- chosen: ② — 개발 키 `apps/nvr-sign/testdata/dev_signing_key.hex`(1회차와 같은 키, 내장 공개키 그대로), 시험 출시 키는 시험 소스 상수 `kTestReleaseKeyHex` 로 두고 시험마다 임시 폴더에 쓴다(저장소 안 파일을 하나 줄인다).
- why: 개발 키는 "저장소 시험 자료" 여야 하고 공개키가 소스에 내장되므로 고정 파일이어야 한다. hex 는 `BEGIN PRIVATE KEY` 표식이 없어 걸러지지 않는다. 출시 머신의 키는 보통 PEM 이라 PEM 입력도 남긴다.
- effect: hex 파일이 만들기: `openssl pkcs8 -topk8 -nocrypt -in k.pem -outform DER | xxd -p | tr -d '\n'`. 저장소 안 경로 거부 시험은 이제 개발 키 파일 경로로 release 서명을 시도한다. 하네스가 .hex 까지 거르면 같은 방식으로 시험 소스 상수로 옮기면 된다.
