#pragma once
// TLS 인증서 저장소(PRD R17.4 · R12.5 `/system/tls/*`). 한 폴더(<data>/tls 등)에 인증서 한 벌과 선택적인 클러스터 CA 를 둔다.
//   pending.pem — CSR 용으로 만든 대기 키(감싼 키만)
//   staged.pem  — 검사를 마친 대기 인증서 체인 + 감싼 키
//   active.pem  — 새 연결이 쓰는 인증서 체인 + 감싼 키
//   ca.pem      — 클러스터 CA 인증서(+ 이 노드가 CA 면 감싼 CA 키)
// 개인 키는 노드 안에서 OpenSSL 로 만들고 IKeyWrap(KEK)으로 감싼 바이트만 디스크에 쓴다. 인증서와 감싼 키를 한 파일에
// 두어 activate(파일 이름 바꾸기)가 원자적이다. 오류는 std::runtime_error. 스레드 안전하지 않다(호출자가 직렬화).
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <kcrypto/secret_bytes.hpp>

#include "nvrtls/tls_provider.h"

namespace nvr::tls {

// 개인 키 PEM 을 감싸고 푼다(구현은 서버의 KEK — PRD R1.5 의 AAD "nvr-tls-key/2/<node_id>/<용도>").
struct IKeyWrap {
  virtual ~IKeyWrap() = default;
  virtual std::vector<uint8_t> wrap(std::span<const uint8_t> plain) = 0;
  // 풀 수 없으면 던진다.
  virtual kcrypto::SecretBytes unwrap(std::span<const uint8_t> wrapped) = 0;
};

// 인증서 요청 내용. san 은 "DNS:" · "IP:" · "URI:" 접두를 붙이거나, 없으면 IP 주소 → IP, "urn:" → URI, 그 밖은 DNS.
struct CertRequest {
  std::string common_name;
  std::vector<std::string> san;
};

// 디스크에 쓰기 전의 인증서 체인 + 평문 키(가져오기 · 자체 서명 결과). stage() 로 넘긴다.
struct CertBundle {
  std::string chain_pem;
  kcrypto::SecretBytes key_pem;
};

struct CertInfo {
  std::string subject;
  std::string issuer;
  std::vector<std::string> san;  // "DNS:…" · "IP:…" · "URI:…"
  int64_t not_before_us = 0;     // UTC epoch µs
  int64_t not_after_us = 0;
  std::array<uint8_t, 32> sha256{};  // 끝 인증서 DER
  bool self_signed = false;
};

class CertStore {
 public:
  CertStore(std::filesystem::path dir, IKeyWrap& wrap);

  // ECDSA P-256 대기 키를 새로 만든다(이전 대기 키는 버린다).
  void generateKey();
  // 대기 키로 CSR(PEM, SHA-256 서명). 대기 키가 없으면 던진다.
  std::string makeCsr(const CertRequest& req);
  // 새 P-256 키로 자체 서명 인증서(1 ≤ days ≤ 825).
  CertBundle selfSign(const CertRequest& req, int days);
  // 인증서 체인 PEM 을 가져온다. key_pem 이 비면 대기 키(CSR 로 서명받은 경우)와 짝을 맞춘다.
  CertBundle importPem(std::string_view chain_pem, std::span<const uint8_t> key_pem = {});
  CertBundle importPkcs12(std::span<const uint8_t> pkcs12, std::string_view password);
  // 키 쌍 일치 · 유효기간 · 서명 SHA-256 이상 · 키 종류(P-256 또는 RSA 3072 이상)를 검사하고 staged 로 둔다.
  CertInfo stage(const CertBundle& bundle);
  // 체인 PEM 의 끝 인증서 정보(검사 · 저장 없이). 인증서가 없으면 던진다.
  static CertInfo describe(std::string_view chain_pem);
  // staged 를 active 로 바꾼다(새 연결부터). staged 가 없으면 던진다.
  CertInfo activate();
  // active 인증서의 만료 시각(UTC epoch µs). active 가 없으면 nullopt.
  std::optional<int64_t> expiry() const;
  std::optional<CertInfo> active() const;
  std::optional<CertInfo> staged() const;
  std::optional<CertInfo> clusterCa() const;

  // 이 노드를 클러스터 CA 로 만든다(P-256, CA 키는 감싸서 ca.pem). 이미 있으면 덮어쓴다.
  CertInfo createClusterCa(std::string_view name, int days = 3650);
  // 클러스터 CA 인증서 PEM(새 노드에 넘길 것). 없으면 빈 문자열.
  std::string clusterCaPem() const;
  // 다른 노드가 만든 클러스터 CA 인증서를 신뢰한다(키 없음).
  void trustClusterCa(std::string_view ca_pem);
  // 클러스터 CA 로 노드 인증서를 발급한다: CSR 의 공개 키 · URI SAN "urn:nvr:node:<node_id>" · serverAuth+clientAuth.
  // 반환은 끝 인증서 + CA 인증서 PEM. 이 노드에 CA 키가 없으면 던진다.
  std::string issueNodeCert(std::string_view csr_pem, std::string_view node_id, int days = 365);

  // 감싼 키가 있는 모든 파일(pending · staged · active · ca)의 키를 풀어 IKeyWrap 으로 다시 감싸 쓴다(KEK 교체 — 파일마다
  // 임시 이름 → fsync → 이름 바꾸기라 중간에 끊겨도 다시 하면 된다). 다시 감싼 파일 수. 풀 수 없는 키가 있으면 던진다.
  int rewrapKeys();

  // 지금 IKeyWrap 으로 풀 수 없는 대기 키 · 대기 인증서(pending.pem · staged.pem — 옛 KEK 로 감싼 채 남은 것)를
  // <이름>.unreadable-<UTC> 로 옮기고 옮긴 경로를 돌려준다(지우지 않는다). 새 인증서(--gen-cert · --import-cert)와 KEK 교체가
  // 그 파일에 막히지 않게 하는 복구(PRD R1.5, 결정 J).
  std::vector<std::filesystem::path> quarantineUnreadable();
  // 대기 키(pending.pem) · 대기 인증서(staged.pem)를 지운다(없으면 그대로) — 실패한 합류가 남긴 것을 치운다. active · ca 는 둔다.
  void discardUnactivated();

  // active 인증서 · 키 · 클러스터 CA(있으면 ca_pem)로 TlsConfig 를 만든다. mtls 등 정책 값은 호출자가 채운다.
  TlsConfig loadActive() const;

 private:
  std::filesystem::path dir_;
  IKeyWrap& wrap_;
};

}  // namespace nvr::tls
