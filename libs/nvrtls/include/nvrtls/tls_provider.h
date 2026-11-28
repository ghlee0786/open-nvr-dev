#pragma once
// 전송 보호 경계 TlsProvider(PRD R17.4). REST(cpp-httplib) · Media · 노드 간(asio) 모두 이 경계로만 TLS 문맥을 만든다.
// 구현은 OpenSSL 3.5 LTS 이고 이 헤더에는 OpenSSL 타입이 없다 — 검증필 TLS 모듈로 바꿀 때 구현만 바꾼다.
// 문맥 · 세션 인자는 void*(OpenSSL 의 SSL_CTX* · SSL*)로 받는다. asio::ssl 스트림을 쓰는 쪽은
// <asio/ssl.hpp> 를 직접 include 한다(nvrtls 가 OpenSSL 을 PUBLIC 으로 링크한다).
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <kcrypto/secret_bytes.hpp>

namespace asio::ssl {
class context;
}

namespace nvr::tls {

struct TlsConfig {
  std::string cert_pem;          // 자기 인증서(끝 인증서 먼저, 뒤에 중간 CA 체인)
  kcrypto::SecretBytes key_pem;  // 복호된 개인 키 PEM
  std::string ca_pem;            // 피어를 검증할 CA(서버 mTLS: 클라이언트 CA, 클라이언트: 서버 CA)
  bool mtls = false;             // 서버: 클라이언트 인증서를 요구한다. 클라이언트: 서버 인증서 + node_id 를 본다
  bool allow_tls13 = false;      // 1.3 에는 ARIA 스위트가 없다 — 시험기관 답(Q6.5) 전까지 끔
  std::vector<std::string> allowed_node_ids;  // mTLS 에서 받을 피어 node_id. 비면 CA 서명만 본다
  // 클라이언트: false 면 체인 검증 없이 핸드셰이크한다 — 카메라 지문 고정 · TOFU(PRD R15 · V10)처럼 호출자가
  // 핸드셰이크 직후 sessionInfo 의 peer_cert_sha256 으로 판정하고, 맞지 않으면 아무것도 보내지 않고 끊는 경우만 쓴다.
  bool verify_peer = true;
  // 핸드셰이크에서 피어 인증서를 거절할 때 부른다(핸드셰이크 스레드). 까닭: not_listed(allowed_node_ids 밖 — node_id 를 준다) ·
  // "cert_untrusted: <OpenSSL 사유>"(체인 · 기간 · 용도 — 상대의 주장이므로 node_id 를 주지 않는다).
  std::function<void(const std::string& reason, const std::optional<std::string>& node_id)> on_peer_rejected;
  // 서버 mTLS: 있고 참을 돌려주는 동안(조인 토큰이 살아 있는 동안, Q51 · R22.13) 클라이언트 인증서 없는 핸드셰이크도 받는다.
  // 연결마다(ClientHello 처리 때) 묻는다. 인증서를 낸 연결은 그래도 지금 검증 그대로. 받은 쪽은 sessionInfo 의 peer_node_id 가
  // 없는 연결을 등록 경로 하나로만 보내야 한다(ApiServer::requirePeerCert). 비면 지금처럼 인증서 필수.
  std::function<bool()> enroll_open;
};

// 세션마다의 협상 결과.
struct TlsSessionInfo {
  std::string version;                      // "TLSv1.2" · "TLSv1.3"
  std::string suite;                        // OpenSSL 이름(예: "ECDHE-ECDSA-ARIA256-GCM-SHA384")
  std::array<uint8_t, 32> peer_cert_sha256{};  // 피어 인증서(DER) SHA-256. 피어 인증서가 없으면 0
  std::optional<std::string> peer_node_id;  // 피어 인증서의 URI SAN "urn:nvr:node:<id>"
  std::string verify_error;                 // 피어 인증서 체인 검증의 실패 까닭(OpenSSL). 통과면 ""
};

class TlsProvider {
 public:
  // 인증서 · 키 · CA 를 읽어 들인다. PEM 이 잘못됐거나 키와 인증서가 짝이 아니면 std::runtime_error.
  // 키는 OpenSSL 의 EVP_PKEY 로만 남고 config 의 key_pem 은 복사하지 않는다.
  static std::shared_ptr<TlsProvider> create(const TlsConfig& config);
  ~TlsProvider();

  // 남이 만든 SSL_CTX(예: httplib::SSLServer 의 setup_ssl_ctx_callback)에 정책 · 인증서를 건다. 실패하면 false.
  // 검증 콜백이 공급자를 가리키므로 공급자는 그 SSL_CTX 보다 오래 살아야 한다.
  bool configureServer(void* ssl_ctx);
  bool configureClient(void* ssl_ctx);
  // configureServer/Client 를 마친 asio 문맥(공급자 수명 동안 유효). 클라이언트의 호스트 이름 검증은
  // 연결마다 호출자가 건다(asio::ssl::host_name_verification 등) — 노드 간은 node_id 로 본다.
  asio::ssl::context& asioServerContext();
  asio::ssl::context& asioClientContext();

  // 핸드셰이크를 마친 SSL* 의 협상 결과.
  static TlsSessionInfo sessionInfo(void* ssl);

  // 받을 피어 node_id 를 실행 중에 더한다(합류 J2 — 첫 노드를 다시 시작하지 않으려고). 스레드 안전 · 다음 핸드셰이크부터 ·
  // 이미 있으면 그대로. 목록이 비어 있던(CA 서명만 보던) 공급자는 이때부터 목록만 받는다. 다시 시작하면 설정 값(TlsConfig)이다.
  void allowNodeId(const std::string& node_id);

 private:
  struct Impl;
  explicit TlsProvider(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

}  // namespace nvr::tls
