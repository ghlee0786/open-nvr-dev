# DECISIONS — T2(REST TLS 7443 · 요청 상한 · 오류 형식 · 피어 CA)

출발점은 앞선 시도 `harness/t-20261024-112115-de86` 의 변경이다(CMakeLists 제외). 그 시도의 결정 1~8 은 그대로 이어받는다
(아래 1~8 은 요약). 9 · 10 이 이번에 새로 정한 것이다.

## 1. 설정에서 TLS 를 "끄는" 방법
- options: ① `"tls":{"enabled":false}` ② `"tls":null` ③ 별도 `insecure_api_port`
- chosen: ① `tls.enabled`(기본 true). false 면 NVR_INSECURE_DEV 빌드는 평문으로 열고 `api_port` 를 안 주면 7080, 그 밖 빌드는 `loadConfig` 가 예외(= 시작 거부).
- why: PRD 설정 예시에 끄는 키가 없다. 객체 안 불 값이 다른 `tls` 필드와 함께 읽히고 바꾸기 쉽다.
- effect: `app/config.cpp` 한 곳.

## 2. `tls.cert` · `tls.key_ref`
- options: ① 읽지 않고 인증서 · 감싼 키는 `<data_dir>/tls` 의 CertStore ② 파일 경로로 읽음
- chosen: ① — `tls.ca` · `tls.allow_tls13` · `tls.enabled` 만 읽는다.
- why: CertStore 는 인증서와 감싼 키를 한 파일(active.pem)에 두어 교체가 원자적이다.
- effect: 인증서는 `nvr-server --gen-cert` · `--import-cert` 로 넣는다.

## 3. 활성 인증서가 없을 때
- chosen: 시작 거부(로그 `server.tls_no_certificate` + 안내). 자동 자체 서명은 하지 않는다.
- effect: `app/server.cpp` runServer. 자동 생성을 원하면 그 자리에서 `runCertCommand` 를 부른다.

## 4. IP 별 동시 연결 64
- chosen: TLS ClientHello 콜백에서 세고 SSL ex_data 해제 콜백에서 줄임 + 스레드 풀 최대 256. 넘으면 핸드셰이크 거절.
- why: httplib 에 accept 훅이 없다. 기본 풀(최대 32)로는 64 에 닿기 전에 풀이 찬다.

## 5. 헤더 16 KiB 상한(431)
- chosen: pre-routing 에서 헤더 합을 재 431(본문 없음). 한 줄 8 KiB 초과는 httplib 이 먼저 400.
- why: `CPPHTTPLIB_HEADER_MAX_LENGTH` 를 한 대상에서만 바꾸면 ODR 위반.

## 6. 옛 `ApiServer(auth)` 생성자
- chosen: [[deprecated]] 평문 어댑터로 남김 — 다른 영역의 프로세스 안 시험이 그대로 쓴다. 옛 API 어댑터 정리 때 지운다.

## 7. 표 밖의 오류 code
- chosen: `sendError` 가 `api.unknown_error_code` 로그를 남기고 상태에 맞는 표 안 code 로 바꿈.

## 8. media_url 을 tls:// 로
- chosen: 계약대로 `tls://…:7081`. Media 리스너 자체의 TLS 는 별도 카드(T4)다.

## 9. 통합 · REST 단위 시험의 인증서를 어디서 만드나(새 결정)
- 상황: 앞선 시도는 `nvrtls_testing`(test_pki.h)을 썼고 그 링크를 tests/api · tests/integration 의 CMakeLists.txt 에 더했다.
  c01 이후 그 CMakeLists 는 이 카드 소유가 아니고, 지금 두 대상은 `nvrtls_testing` 을 링크하지 않는다(통합 시험 대상은 nvrtls 도 링크하지 않는다).
- options: ① CMakeLists 변경을 요청하고 시험은 그때까지 깨진 채로 ② 시험 쪽에서 링크된 것만으로 인증서를 만든다
- chosen: ② — `tests/api/api_test.cpp` 는 nvrsrv_api 가 이미 링크하는 nvrtls 의 `CertStore::selfSign` 을,
  `tests/integration/server_env.cpp` 는 httplib 이 링크하는 OpenSSL 로 자체 서명 P-256 인증서(SAN localhost · 127.0.0.1)를 직접 만든다(`testCert()`).
  자체 서명 인증서 하나를 서버 인증서이자 클라이언트 · 피어가 믿는 CA 로 쓴다.
- why: 소유 범위 안에서 check.ps1 을 통과시키는 유일한 길이고, 서버에는 여전히 운영과 같은 `--import-cert`(KEK 로 감쌈)로 넣는다.
- effect: 나중에 그 CMakeLists 에 `nvrtls_testing` 을 링크하면 `testCert()` 를 `nvr::tls::testing::makePki` 로 바꿀 수 있다.

## 10. 피어 REST 인증서 검증(앞선 시도의 막힘)
- options: ① `ClusterConfig::ca_pem` + `client()` 에서 `load_ca_cert_store` ② 시스템 신뢰 저장소에 CA 설치
- chosen: ① — 목표에 적힌 그대로. `server.cpp` 가 `tls.ca` 파일을 읽어 넘긴다. 비면 시스템 저장소만 쓴다.
  하트비트 · oplog · 스냅숏 · 승격 · http 증인 요청 모두 같은 CA 를 쓴다.
- effect: 노드 간 통신이 7444 상호 인증 TLS 로 옮겨 가면 이 필드와 `tls.ca` 읽기를 지운다(주석에 임시 경로임을 적음).
