#pragma once
// nvrtls 구현 전용 OpenSSL 도구(공개 헤더에 넣지 않는다). 실패는 OpenSSL 오류 대기열을 붙여 std::runtime_error 로 던진다.
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <openssl/evp.h>
#include <openssl/x509.h>

#include <kcrypto/secret_bytes.hpp>

namespace nvr::tls::detail {

struct Free {
  void operator()(X509* p) const { X509_free(p); }
  void operator()(EVP_PKEY* p) const { EVP_PKEY_free(p); }
  void operator()(BIO* p) const { BIO_free(p); }
};
using X509Ptr = std::unique_ptr<X509, Free>;
using PkeyPtr = std::unique_ptr<EVP_PKEY, Free>;
using BioPtr = std::unique_ptr<BIO, Free>;

// what 에 OpenSSL 오류 대기열을 붙여 던진다(대기열은 비운다).
[[noreturn]] void fail(const std::string& what);

PkeyPtr generateP256();
// 개인 키 PEM(PKCS#8) → EVP_PKEY. 잘못되면 던진다.
PkeyPtr readKey(std::span<const uint8_t> pem);
// 개인 키 → PKCS#8 PEM. 중간 버퍼는 지워지는 메모리 BIO 를 쓴다.
kcrypto::SecretBytes keyToPem(EVP_PKEY* key);

// PEM 안의 인증서를 순서대로(다른 PEM 블록은 건너뛴다). 하나도 없으면 빈 벡터.
std::vector<X509Ptr> readCerts(std::string_view pem);
std::string certToPem(X509* cert);
std::array<uint8_t, 32> certSha256(X509* cert);
// SAN 을 "DNS:…" · "IP:…" · "URI:…" 문자열로.
std::vector<std::string> sanOf(X509* cert);
// URI SAN "urn:nvr:node:<id>" 의 <id>.
std::optional<std::string> nodeIdOf(X509* cert);
// ASN1_TIME → UTC epoch µs.
int64_t timeUs(const ASN1_TIME* t);

enum class CertKind { Leaf, NodeLeaf, Ca };

// X.509 v3 인증서를 만든다. issuer 가 nullptr 이면 자체 서명(sign_key 가 subject_key 의 짝이어야 한다).
// san 은 접두("DNS:" · "IP:" · "URI:")가 없으면 IP 주소 → IP, "urn:" → URI, 그 밖은 DNS 로 본다.
// 유효 기간은 (지금 - backdate_s) 부터 days 일.
X509Ptr makeCert(EVP_PKEY* subject_key, const std::string& common_name, const std::vector<std::string>& san,
                 X509* issuer, EVP_PKEY* sign_key, int days, CertKind kind, long backdate_s = 300);
// "DNS:a,IP:b" 형식(OpenSSL v3 설정 문자열). 쉼표 · 줄바꿈이 든 이름은 던진다.
std::string sanConfig(const std::vector<std::string>& san);

std::string readFile(const std::filesystem::path& path);
// 임시 파일(<path>.tmp)에 쓰고 디스크에 내린 뒤 이름을 바꾼다(같은 이름 파일을 원자적으로 바꾼다 — 정전으로 중간에 끊겨도
// 옛 내용이나 새 내용 중 하나가 온전히 남는다). step 은 단계마다 부른다(시험이 순서 · 끊김을 본다).
enum class WriteStep { TempDurable, Renamed };
void writeFileAtomic(const std::filesystem::path& path, std::string_view data,
                     const std::function<void(WriteStep)>& step = {});

}  // namespace nvr::tls::detail
