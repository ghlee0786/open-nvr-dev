// ECDH P-256(NIST SP 800-56A Rev.3 ECC CDH, 곡선 FIPS 186-4 D.1.2.3). kcrypto 내부와 kcrypto 시험만 쓴다.
// 키 생성의 난수 · 쌍 일치 시험은 모듈(kc_ecdh_p256_keygen)이 한다 — 여기는 결정적 연산만.
// 개인키 · 좌표 · 공유 비밀은 모두 빅 엔디언 32바이트, 공개키는 비압축 형식 0x04 || x || y(65바이트).
#pragma once

#include <cstdint>

namespace kcrypto::p256 {

// d 가 [1, n-1] 안인지(n = 곡선 위수).
bool validPrivateKey(const uint8_t d[32]);
// SP 800-56A 5.6.2.3.4 ECC 부분 공개키 검증: 비압축 형식 · 좌표 < p · 곡선 위의 점.
// P-256 은 보조인수가 1 이라 위수 검사(nQ = O)는 따로 하지 않아도 완전 검증과 같다.
bool validPublicKey(const uint8_t pub[65]);
// Q = d·G. d 가 범위 밖이면 false(pub 은 0).
bool publicKey(const uint8_t d[32], uint8_t pub[65]);
// Z = x(d·Q). d · Q 가 검증에 실패하거나 결과가 무한원점이면 false(z 는 0).
bool sharedSecret(const uint8_t d[32], const uint8_t peer[65], uint8_t z[32]);

}  // namespace kcrypto::p256
