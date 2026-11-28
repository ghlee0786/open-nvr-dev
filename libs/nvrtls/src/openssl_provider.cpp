// TlsProvider 의 OpenSSL 3.x 구현(PRD R17.4).
#include "nvrtls/tls_provider.h"

#include <algorithm>
#include <mutex>
#include <stdexcept>

#include <asio/ssl/context.hpp>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include "ossl.h"

namespace nvr::tls {

using namespace detail;

namespace {

// TLS 1.2: ECDHE 만, ARIA-GCM(RFC 6209) 먼저, 그다음 같은 순서의 AES-GCM. CBC · 정적 RSA · DHE 는 없다.
constexpr const char* kSuites12 =
    "ECDHE-ECDSA-ARIA256-GCM-SHA384:ECDHE-ECDSA-ARIA128-GCM-SHA256:"
    "ECDHE-ARIA256-GCM-SHA384:ECDHE-ARIA128-GCM-SHA256:"
    "ECDHE-ECDSA-AES256-GCM-SHA384:ECDHE-ECDSA-AES128-GCM-SHA256:"
    "ECDHE-RSA-AES256-GCM-SHA384:ECDHE-RSA-AES128-GCM-SHA256";
// TLS 1.3(allow_tls13 일 때만): AES-GCM 만.
constexpr const char* kSuites13 = "TLS_AES_256_GCM_SHA384:TLS_AES_128_GCM_SHA256";

// 검증 콜백이 공급자 설정(allowed_node_ids)을 찾는 SSL_CTX ex_data 자리.
int providerIndex() {
  static const int idx = SSL_CTX_get_ex_new_index(0, nullptr, nullptr, nullptr, nullptr);
  return idx;
}

}  // namespace

struct TlsProvider::Impl {
  bool mtls = false;
  bool verify_peer = true;
  bool allow_tls13 = false;
  mutable std::mutex allowed_mu;  // allowed_node_ids(핸드셰이크 스레드가 읽고 allowNodeId 가 더한다)
  std::vector<std::string> allowed_node_ids;
  std::function<void(const std::string&, const std::optional<std::string>&)> on_peer_rejected;
  std::function<bool()> enroll_open;
  std::vector<X509Ptr> chain;  // [0] = 끝 인증서
  PkeyPtr key;
  std::vector<X509Ptr> cas;
  std::unique_ptr<asio::ssl::context> server;
  std::unique_ptr<asio::ssl::context> client;

  // 체인 검증의 끝 인증서(depth 0)에서 node_id 가 피어 목록에 있는지 본다. CA 검증 결과(ok)는 그대로 따른다.
  static int verify(int ok, X509_STORE_CTX* store) {
    auto* ssl = static_cast<SSL*>(X509_STORE_CTX_get_ex_data(store, SSL_get_ex_data_X509_STORE_CTX_idx()));
    auto* self = ssl ? static_cast<Impl*>(SSL_CTX_get_ex_data(SSL_get_SSL_CTX(ssl), providerIndex())) : nullptr;
    if (ok != 1 && self && self->on_peer_rejected)
      self->on_peer_rejected(std::string("cert_untrusted: ") + X509_verify_cert_error_string(X509_STORE_CTX_get_error(store)),
                             std::nullopt);
    if (ok != 1 || X509_STORE_CTX_get_error_depth(store) != 0) return ok;
    if (!self) return ok;
    const auto id = nodeIdOf(X509_STORE_CTX_get_current_cert(store));
    {
      std::lock_guard lk(self->allowed_mu);
      if (self->allowed_node_ids.empty()) return ok;
      if (id && std::find(self->allowed_node_ids.begin(), self->allowed_node_ids.end(), *id) !=
                    self->allowed_node_ids.end())
        return 1;
    }
    if (self->on_peer_rejected) self->on_peer_rejected("not_listed", id);
    X509_STORE_CTX_set_error(store, X509_V_ERR_APPLICATION_VERIFICATION);
    return 0;
  }

  // 서버가 CertificateRequest 를 보내기 전(ClientHello 처리 뒤) 연결마다 부른다 — 등록이 열려 있으면 이 연결만
  // 인증서 없음을 받게 낮춘다(낸 인증서는 verify 가 그대로 본다). 닫혀 있으면 문맥의 PEER | FAIL_IF_NO_PEER_CERT 그대로.
  static int enrollGate(SSL* ssl, void*) {
    auto* self = static_cast<Impl*>(SSL_CTX_get_ex_data(SSL_get_SSL_CTX(ssl), providerIndex()));
    if (self && self->enroll_open && self->enroll_open()) SSL_set_verify(ssl, SSL_VERIFY_PEER, &Impl::verify);
    return 1;
  }

  bool configure(SSL_CTX* ctx, bool is_server) {
    if (!ctx) return false;
    if (is_server && chain.empty()) return false;
    if (SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION) != 1 ||
        SSL_CTX_set_max_proto_version(ctx, allow_tls13 ? TLS1_3_VERSION : TLS1_2_VERSION) != 1 ||
        SSL_CTX_set_cipher_list(ctx, kSuites12) != 1 || SSL_CTX_set_ciphersuites(ctx, kSuites13) != 1)
      return false;
    // 보안 수준 2 = 112비트 이상(공통보안요구사항 8.1.1). 서버 순서 · 압축 끔 · 재협상 끔.
    SSL_CTX_set_security_level(ctx, 2);
    SSL_CTX_set_options(ctx, SSL_OP_CIPHER_SERVER_PREFERENCE | SSL_OP_NO_COMPRESSION | SSL_OP_NO_RENEGOTIATION);

    if (!chain.empty()) {
      if (SSL_CTX_use_certificate(ctx, chain[0].get()) != 1) return false;
      SSL_CTX_clear_chain_certs(ctx);
      for (size_t i = 1; i < chain.size(); ++i)
        if (SSL_CTX_add1_chain_cert(ctx, chain[i].get()) != 1) return false;
      if (SSL_CTX_use_PrivateKey(ctx, key.get()) != 1 || SSL_CTX_check_private_key(ctx) != 1) return false;
    }

    if (!cas.empty()) {
      X509_STORE* store = X509_STORE_new();
      if (!store) return false;
      for (const auto& c : cas) X509_STORE_add_cert(store, c.get());
      SSL_CTX_set_cert_store(ctx, store);  // 소유권이 ctx 로 넘어간다
    } else if (!is_server && SSL_CTX_set_default_verify_paths(ctx) != 1) {
      return false;
    }

    if (SSL_CTX_set_ex_data(ctx, providerIndex(), this) != 1) return false;
    if (is_server) {
      if (mtls) {
        STACK_OF(X509_NAME)* names = sk_X509_NAME_new_null();
        for (const auto& c : cas) sk_X509_NAME_push(names, X509_NAME_dup(X509_get_subject_name(c.get())));
        SSL_CTX_set_client_CA_list(ctx, names);
        SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, &Impl::verify);
        if (enroll_open) SSL_CTX_set_cert_cb(ctx, &Impl::enrollGate, nullptr);
      } else {
        SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, nullptr);
      }
    } else if (verify_peer) {
      // 클라이언트는 서버 인증서를 검증한다(신뢰는 ca_pem, 없으면 OpenSSL 기본 저장소).
      SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, &Impl::verify);
    } else {
      // 지문 판정은 호출자가 핸드셰이크 뒤에 한다(TlsConfig::verify_peer).
      SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, nullptr);
    }
    return true;
  }
};

std::shared_ptr<TlsProvider> TlsProvider::create(const TlsConfig& config) {
  auto impl = std::make_unique<Impl>();
  impl->mtls = config.mtls;
  impl->allow_tls13 = config.allow_tls13;
  impl->verify_peer = config.verify_peer;
  impl->allowed_node_ids = config.allowed_node_ids;
  impl->on_peer_rejected = config.on_peer_rejected;
  impl->enroll_open = config.enroll_open;
  impl->chain = readCerts(config.cert_pem);
  impl->cas = readCerts(config.ca_pem);
  if (!config.key_pem.empty()) impl->key = readKey(config.key_pem.span());
  if (impl->chain.empty() != !impl->key) throw std::runtime_error("nvrtls: 인증서와 개인 키는 함께 준다");
  if (impl->key && X509_check_private_key(impl->chain[0].get(), impl->key.get()) != 1)
    fail("인증서와 개인 키가 짝이 아니다");
  if (config.mtls && impl->cas.empty()) throw std::runtime_error("nvrtls: mTLS 에는 ca_pem 이 필요하다");

  if (!impl->chain.empty()) {
    impl->server = std::make_unique<asio::ssl::context>(asio::ssl::context::tls_server);
    if (!impl->configure(impl->server->native_handle(), true)) fail("서버 TLS 문맥 구성 실패");
  }
  impl->client = std::make_unique<asio::ssl::context>(asio::ssl::context::tls_client);
  if (!impl->configure(impl->client->native_handle(), false)) fail("클라이언트 TLS 문맥 구성 실패");
  return std::shared_ptr<TlsProvider>(new TlsProvider(std::move(impl)));
}

TlsProvider::TlsProvider(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
TlsProvider::~TlsProvider() = default;

bool TlsProvider::configureServer(void* ssl_ctx) { return impl_->configure(static_cast<SSL_CTX*>(ssl_ctx), true); }
bool TlsProvider::configureClient(void* ssl_ctx) { return impl_->configure(static_cast<SSL_CTX*>(ssl_ctx), false); }

asio::ssl::context& TlsProvider::asioServerContext() {
  if (!impl_->server) throw std::logic_error("nvrtls: 인증서 없이 만든 공급자에는 서버 문맥이 없다");
  return *impl_->server;
}

asio::ssl::context& TlsProvider::asioClientContext() { return *impl_->client; }

void TlsProvider::allowNodeId(const std::string& node_id) {
  std::lock_guard lk(impl_->allowed_mu);
  auto& ids = impl_->allowed_node_ids;
  if (std::find(ids.begin(), ids.end(), node_id) == ids.end()) ids.push_back(node_id);
}

TlsSessionInfo TlsProvider::sessionInfo(void* ssl) {
  auto* s = static_cast<SSL*>(ssl);
  TlsSessionInfo info;
  info.version = SSL_get_version(s);
  if (const SSL_CIPHER* c = SSL_get_current_cipher(s)) info.suite = SSL_CIPHER_get_name(c);
  if (X509* peer = SSL_get0_peer_certificate(s)) {
    info.peer_cert_sha256 = certSha256(peer);
    info.peer_node_id = nodeIdOf(peer);
  }
  if (const long v = SSL_get_verify_result(s); v != X509_V_OK) info.verify_error = X509_verify_cert_error_string(v);
  return info;
}

}  // namespace nvr::tls
