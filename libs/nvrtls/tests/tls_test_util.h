#pragma once
// 시험 도우미: 메모리 BIO 쌍으로 두 SSL_CTX 사이 핸드셰이크(소켓 · 포트 없이)와 시험마다 지우는 임시 폴더.
#include <filesystem>
#include <memory>
#include <random>
#include <string>

#include <openssl/err.h>
#include <openssl/ssl.h>

namespace nvrtls_test {

using CtxPtr = std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)>;
using SslPtr = std::unique_ptr<SSL, decltype(&SSL_free)>;

inline CtxPtr newServerCtx() { return CtxPtr(SSL_CTX_new(TLS_server_method()), &SSL_CTX_free); }
inline CtxPtr newClientCtx() { return CtxPtr(SSL_CTX_new(TLS_client_method()), &SSL_CTX_free); }

struct Handshake {
  bool ok = false;
  int server_reason = 0;  // 서버가 실패했을 때 OpenSSL 오류 이유(ERR_GET_REASON)
  SslPtr server{nullptr, &SSL_free};
  SslPtr client{nullptr, &SSL_free};
};

inline Handshake handshake(SSL_CTX* server_ctx, SSL_CTX* client_ctx) {
  Handshake h;
  h.server.reset(SSL_new(server_ctx));
  h.client.reset(SSL_new(client_ctx));
  BIO* bs = nullptr;
  BIO* bc = nullptr;
  BIO_new_bio_pair(&bs, 0, &bc, 0);
  SSL_set_bio(h.server.get(), bs, bs);
  SSL_set_bio(h.client.get(), bc, bc);
  SSL_set_accept_state(h.server.get());
  SSL_set_connect_state(h.client.get());

  bool server_done = false, client_done = false, failed = false;
  auto step = [&](SSL* ssl, bool& done, bool is_server) {
    if (done || failed) return;
    const int r = SSL_do_handshake(ssl);
    if (r == 1) {
      done = true;
      return;
    }
    const int e = SSL_get_error(ssl, r);
    if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) return;
    if (is_server) h.server_reason = ERR_GET_REASON(ERR_peek_last_error());
    failed = true;
  };
  for (int i = 0; i < 64 && !(server_done && client_done) && !failed; ++i) {
    step(h.client.get(), client_done, false);
    step(h.server.get(), server_done, true);
  }
  // TLS 1.3 에서는 클라이언트가 먼저 끝나고 서버가 클라이언트 인증서를 나중에 거절한다 — 서버 쪽 결과까지 본 뒤 판정.
  ERR_clear_error();
  h.ok = server_done && client_done && !failed;
  return h;
}

// 시험 하나가 쓰는 임시 폴더(소멸 때 지운다).
class TempDir {
 public:
  TempDir() {
    std::random_device rd;
    path_ = std::filesystem::temp_directory_path() / ("nvrtls_test_" + std::to_string(rd()) + std::to_string(rd()));
    std::filesystem::create_directories(path_);
  }
  ~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path_, ec);
  }
  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;
  const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
};

}  // namespace nvrtls_test
