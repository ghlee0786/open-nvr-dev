# DECISIONS — 카드 c04(작업 목록 T1, libs/nvrtls)

## 1. OpenSSL 을 어느 판으로 고정하나
- options: ① 기준선(baseline 23b8a8e)의 openssl 3.6.5 그대로 ② `overrides` 로 3.5.x LTS(vcpkg 레지스트리의 마지막 3.5 판 = 3.5.4)
- chosen: ② `"overrides": [{"name": "openssl", "version": "3.5.4"}]`
- why: PRD 기술 선택 · R17.4 가 "OpenSSL 3.5 LTS(지원 종료 2030-04-08)" 로 정했고, 카드 goal 도 "3.x LTS 버전 고정 · overrides". 3.6 은 LTS 가 아니다. vcpkg 레지스트리에는 3.5.4 다음 3.5.x 가 없다(2025-10 에 3.6.0 으로 넘어감).
- effect: vcpkg 가 3.5.4 포트 트리(git-tree 737382595bac…)를 읽어야 하는데 `nvr-deps/vcpkg` 는 얕은 클론이라 그 객체가 없었다. 이 작업에서 `git -C nvr-deps/vcpkg fetch --depth=1 origin a0b74c122a9e955e0a2f5404ddcad04659cd85e7`("[openssl] Update to 3.5.4" 커밋)로 객체를 더했다(작업 트리 · HEAD 는 그대로). **새 PC 에서 nvr-deps 를 만들 때도 이 fetch(또는 전체 클론)가 필요하다** — README 의 '개발 환경' 절이나 nvr-deps 준비 스크립트에 적어야 한다(이 카드의 쓰기 범위 밖). 3.5 의 더 새 보안 패치(3.5.5 이후)가 필요하면 overlay 포트(vcpkg.json 의 `vcpkg-configuration.overlay-ports`)로 올린다. 판을 바꾸면 R21.6 보안기능 변경(S1)이다.

## 2. TlsConfig::key_pem 의 형식
- options: ① `std::string` ② `kcrypto::SecretBytes`
- chosen: ② — 계약 문구 "key_pem(복호된 PEM, SecretBytes 로 보관)" 그대로
- why: 평문 개인 키를 잠긴 · 지워지는 버퍼에 둔다(R1.5). 그 결과 `TlsConfig` 는 이동만 된다(복사 불가).
- effect: 호출자는 `TlsConfig` 를 값으로 옮기거나 `const&` 로 넘긴다. `TlsProvider::create` 는 키를 EVP_PKEY 로만 남기고 PEM 을 복사하지 않는다.

## 3. CertStore 의 디스크 모양 · 한 폴더 = 인증서 한 벌
- options: ① 폴더 하나에 용도별 슬롯(server · node …) 여럿 ② 폴더 하나 = 인증서 한 벌(pending · staged · active) + 선택 클러스터 CA, 용도마다 폴더를 따로
- chosen: ② — `pending.pem`(감싼 대기 키) · `staged.pem` · `active.pem`(인증서 체인 + `NVR WRAPPED KEY` PEM 블록) · `ca.pem`(CA 인증서 + 이 노드가 CA 면 감싼 CA 키)
- why: 계약 시그니처(`CertStore(dir, IKeyWrap&)` · `loadActive()->TlsConfig`)가 슬롯 인자를 받지 않는다. 인증서와 감싼 키를 한 파일에 두면 activate 가 파일 이름 바꾸기 하나라 원자적이다.
- effect: 서버가 REST 인증서(7443)와 노드 인증서(7444)를 함께 쓰면 `<data>/tls/` 아래 폴더 둘(예: `api/` · `peer/`)로 CertStore 를 두 개 만든다 — 폴더 이름은 c15 · T3 카드가 정한다. `loadActive()` 는 같은 폴더의 클러스터 CA 를 `ca_pem` 에 넣는다.

## 4. IKeyWrap 에 AAD(용도) 인자가 없다
- options: ① 계약 시그니처 `wrap(span)` · `unwrap(span)` 그대로 ② `wrap(aad, span)` 으로 넓힘
- chosen: ① 계약 그대로
- why: 계약의 헤더 · 이름을 그대로 쓰라는 카드 지시. PRD R1.5 그림의 AAD 는 `"nvr-tls-key/2/<node_id>/<용도>"` 인데 CertStore 는 용도를 넘기지 않는다.
- effect: IKeyWrap 구현(c15 의 옛 KEK 어댑터 · c25 의 KeyStore 어댑터)이 CertStore 마다 하나씩 만들어져 `<node_id>/<용도>` 를 생성자에서 묶으면 된다(폴더 = 용도, 결정 3). 한 CertStore 안의 서버 키와 클러스터 CA 키는 같은 AAD 를 쓴다 — 나누려면 IKeyWrap 에 용도 인자를 더하는 계약 변경이 필요하다(보고).

## 5. test_pki 의 대상
- options: ① `nvrtls` 안에 넣는다 ② 시험 빌드에만 있는 대상 `nvrtls_testing`
- chosen: ② `nvrtls_testing`(STATIC, `NVR_BUILD_TESTS` 일 때만, `nvrtls` 를 PUBLIC 링크)
- why: 시험용 평문 키 파일을 쓰는 코드가 운영 바이너리 · release 프리셋 빌드에 들어가지 않게(c38 의 운영 산출물 검사).
- effect: c15 의 통합 시험 env 는 `target_link_libraries(... nvrtls_testing)` 하고 `#include <nvrtls/test_pki.h>`.

## 6. 계약에 없는 CertStore 함수를 조금 더했다
- options: ① 계약 목록만 ② 쓰임새에 꼭 필요한 것만 더함
- chosen: ② `active()` · `staged()` · `clusterCa()`(→ `CertInfo`, GET /system/tls 용) · `createClusterCa` · `clusterCaPem` · `trustClusterCa`(첫 노드가 CA 를 만들고 다른 노드가 CA 인증서를 신뢰)
- why: 계약의 "클러스터 CA 로 노드 인증서 발급" · R12.5 의 조회 응답(`cert{subject, san, issuer, not_before_us, not_after_us, sha256, self_signed}` · `cluster_ca{sha256, not_after_us}`)에 필요하다.
- effect: 계약 목록의 이름 · 뜻은 그대로다. `issueNodeCert(csr_pem, node_id, days=365)` 는 CSR 의 공개 키만 쓰고 신원(CN · URI SAN)은 CA 가 정한다.

## 7. 클라이언트 쪽 검증 · 호스트 이름
- options: ① 공급자가 연결마다 호스트 이름을 건다 ② 문맥에는 CA 검증 · node_id 검사만, 호스트 이름은 연결마다 호출자가
- chosen: ② — 클라이언트 문맥은 늘 `SSL_VERIFY_PEER`(신뢰 = `ca_pem`, 없으면 OpenSSL 기본 저장소), `allowed_node_ids` 가 있으면 끝 인증서의 node_id 도 본다
- why: 계약 API 에 접속 이름이 없고, httplib::SSLClient · asio 가 각자 호스트 이름 검증 수단(`SSL_set1_host` · `host_name_verification`)을 가진다. 노드 간은 호스트 이름이 아니라 node_id 로 본다(R17.4).
- effect: REST 클라이언트(nvr-export 등)는 연결마다 호스트 이름 검증을 켠다. 클라이언트 지문 고정(R17.4)은 클라이언트 앱 몫.

## 8. TLS 보안 수준 · 1.3 스위트
- options: OpenSSL 기본 보안 수준(1) / 2
- chosen: `SSL_CTX_set_security_level(2)`(112비트 이상), 1.3 을 켜면 `TLS_AES_256_GCM_SHA384:TLS_AES_128_GCM_SHA256` 만
- why: 공통보안요구사항 8.1.1 "112비트 이상", PRD R17.4 "1.3 은 AES-GCM 전용".
- effect: RSA 2048 미만 · SHA-1 서명 피어는 핸드셰이크에서 거절된다. 세션 티켓 키 하루 교체(R17.4)는 이 카드의 '할 일' 에 없어 하지 않았다(OpenSSL 기본: 문맥마다 무작위 티켓 키).
