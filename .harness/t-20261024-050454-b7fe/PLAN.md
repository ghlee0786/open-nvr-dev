# PLAN — 카드 c04: libs/nvrtls — TlsProvider · CertStore · OpenSSL 3.x(작업 목록 T1)

## 목표
명세: PRD = `git show 46f7450:docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md`(기술 선택 · R17.4 · R12.5 · R1.5 그림),
작업 목록 = `git show 46f7450:docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md` 의 T1. 계약(factory run 의 plan.contracts) "TLS(libs/nvrtls…)" 절.
쓰기 범위: `libs/nvrtls/**` · `vcpkg.json`. `nvr-server --gen-cert` · `--import-cert` 연결은 c15 몫.

## 진행
- [x] `vcpkg.json`: `openssl` 의존 + `overrides` 3.5.4(LTS), `cpp-httplib` 에 `openssl` 기능(DECISIONS 1)
- [x] `nvr-deps/vcpkg`(얕은 클론)에 3.5.4 포트 트리 객체 fetch(DECISIONS 1)
- [x] 공개 헤더 `include/nvrtls/tls_provider.h` · `cert_store.h` · `test_pki.h` — OpenSSL 타입 없음(`asio::ssl::context` 는 전방 선언)
- [x] `src/openssl_provider.cpp`: 최소 1.2 · 1.2 스위트(ARIA-GCM → AES-GCM, ECDHE 만) · 서버 우선 · 압축/재협상 끔 · 보안 수준 2 · `allow_tls13` 기본 false(켜면 AES-GCM 1.3 만) · mTLS(`VERIFY_PEER|FAIL_IF_NO_PEER_CERT`, client CA 목록) · `allowed_node_ids` 검사(검증 콜백, depth 0) · `sessionInfo`(version · suite · 피어 SHA-256 · URI SAN node_id)
- [x] `src/cert_store.cpp`: P-256 키 생성(OpenSSL) · CSR · 자체 서명 · PEM/PKCS#12 가져오기 · stage(키 쌍 · 유효기간 · 서명 ≥ SHA-256 · 키 종류 검사) · activate(원자적 이름 바꾸기) · 만료 · 클러스터 CA 생성/신뢰 · 노드 인증서 발급 · loadActive
- [x] `src/test_pki.cpp` → 대상 `nvrtls_testing`(시험 빌드만, DECISIONS 5)
- [x] 시험 `tests/tls_provider_test.cpp` · `tests/cert_store_test.cpp`(메모리 BIO 쌍 핸드셰이크 — 포트 없음, 하나만 asio 루프백 127.0.0.1:0)
- [x] 빌드 · nvrtls 시험 · 전체 `scripts/check.ps1`(아래 "검증")

## 코드 지도
| 파일 | 내용 |
|---|---|
| `libs/nvrtls/CMakeLists.txt` | 대상 `nvrtls`(STATIC, PUBLIC kcrypto · asio · OpenSSL::SSL/Crypto) · `nvrtls_testing` |
| `include/nvrtls/tls_provider.h` | `TlsConfig` · `TlsSessionInfo` · `TlsProvider`(계약 그대로) |
| `include/nvrtls/cert_store.h` | `IKeyWrap` · `CertRequest` · `CertBundle` · `CertInfo` · `CertStore`. 파일 모양은 헤더 머리말 |
| `include/nvrtls/test_pki.h` | `testing::makePki(dir, node_ids)` · `testing::loadConfig(pair, ca)` |
| `src/ossl.h/.cpp` | 구현 전용 OpenSSL 도구(RAII · PEM · makeCert · SAN · 원자적 파일 쓰기) |
| `src/openssl_provider.cpp` | 정책 상수 `kSuites12` · `kSuites13`, `Impl::configure` · `Impl::verify` |
| `src/cert_store.cpp` | 슬롯 파일 읽기/쓰기(`NVR WRAPPED KEY` 블록) · 검사 `validate` |
| `tests/tls_test_util.h` | `handshake(server_ctx, client_ctx)`(BIO 쌍) · `TempDir` |

## 다음 카드가 알아야 할 것
- c15(REST TLS): `httplib::SSLServer` 의 `setup_ssl_ctx_callback` 안에서 `provider->configureServer(&ctx)`. 공급자(shared_ptr)는 서버보다 오래 살아야 한다(SSL_CTX ex_data 가 공급자를 가리킴). 시험 env 는 `nvrtls_testing` 링크 + `makePki`. 키 감싸기 어댑터는 `IKeyWrap` 를 구현한다(DECISIONS 4).
- T3(노드 간 mTLS): `TlsConfig{mtls=true, allowed_node_ids=피어 목록}` → 핸드셰이크에서 CA · node_id 를 모두 거른다. 처리 앞에서 `TlsProvider::sessionInfo(ssl).peer_node_id` 를 다시 볼 수 있다.
- T4(Media TLS): `asio::ssl::stream<tcp::socket>(io, provider->asioServerContext())`, `<asio/ssl.hpp>` 를 직접 include.
- OpenSSL 기본 스위트 목록에는 ARIA 가 없다 — 보통 클라이언트(브라우저 · 기본 OpenSSL)는 1.2 에서 AES-GCM 으로 붙는다. ARIA 를 먼저 쓰려면 클라이언트도 `TlsProvider::configureClient` 를 거친다(클라이언트 앱 · nvr-export).
- 새 PC 의 nvr-deps 는 3.5.4 포트 트리를 위해 vcpkg fetch 가 필요하다(DECISIONS 1).
- cpp-httplib 이 이제 `CPPHTTPLIB_OPENSSL_SUPPORT` 로 빌드된다(vcpkg 기능이 대상 정의로 붙인다) — 기존 평문 `httplib::Server/Client` 는 그대로 동작한다.

## 검증(이 세션에서 돌린 명령과 결과)
- `vcpkg install --dry-run`(임시 manifest, overrides 3.5.4): fetch 전에는 "vcpkg was cloned as a shallow repository" 오류 → `git -C nvr-deps/vcpkg fetch --depth=1 origin a0b74c1…` 뒤 `openssl:x64-windows@3.5.4` · `cpp-httplib[brotli,core,openssl]` 로 풀림
- `cmake -S . -B build/check …`(check.ps1 과 같은 인자): openssl 3.5.4 원본 빌드 12분(바이너리 캐시에 올라감 — 다음부터 빠름), "Found OpenSSL … version 3.5.4", 구성 성공
- `cmake --build build/check --config Release --target nvrtls_test` → 성공, `warning C` 0
- `build/check/bin/Release/nvrtls_test.exe` → 처음 2건 실패를 고침:
  ① 만료 인증서가 stage 를 통과 — `makeCert` 의 notAfter 가 '지금 + days' 라 backdate 가 반영되지 않았다 → '(지금 - backdate) + days'
  ② `Tls13NotNegotiatedUnlessAllowed` 의 시험 클라이언트가 OpenSSL 기본 목록(ARIA 없음)을 써서 AES 가 골라짐 — 서버는 맞게 동작, 시험 클라이언트가 AES · ARIA 를 함께 내게 고침
  → **15/15 통과**, `--gtest_repeat=20` 두 번 실패 0
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 8: 348 중 347 통과, 실패 1 = `MediaServerTest.LiveLatencyP99IsRecorded`(프레임 142/300 — 5초 대기 안에 프레임이 안 옴, 다른 빌드와 겹친 부하). 이 카드와 무관(media 코드 · 시험 미변경), `ctest -R LiveLatencyP99IsRecorded` 를 혼자 세 번 → 3/3 통과(4.8초). nvrtls 시험 15개 모두 통과, 빌드 경고는 기존 C4996 1건(nvrstore `hmacSha256` 어댑터)뿐.
- 원인 확인: 전체 ctest 재실행에서도 같은 시험만 실패(113/300). 그러나 `ctest -R MediaServerTest`(10/10) · `ctest -I 150,221`(72/72) · `ctest -I 1,221`(221/221, 161초) 는 모두 통과 — 실패한 두 번은 다른 작업의 빌드와 겹쳐 전체가 13~15분 걸리던 때였다. 이 시험은 TLS · httplib 를 쓰지 않는 평문 Media 경로다.
- **마지막 `scripts/check.ps1` → 종료 코드 0, ctest 348/348 통과**(922초).

## 남은 일 · 한계
- 세션 티켓 키 하루 교체(R17.4)는 T1 '할 일' 밖 — 하지 않음(DECISIONS 8).
- RSA 3072 키 생성(R12.5 `key: "rsa-3072"`)은 하지 않음 — 카드가 P-256 만 요구. 가져오기 · stage 는 RSA 3072 이상을 받는다.
- `nvrtls_bench`(R17.4 측정)는 이 카드 밖.
