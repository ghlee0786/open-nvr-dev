#include "app/audit_syslog.h"

#include <asio.hpp>
#include <asio/ssl.hpp>

#include <optional>
#include <stdexcept>

#include "nvrtls/tls_provider.h"

namespace nvr::server::app {

using asio::ip::tcp;

struct SyslogTlsTransport::Impl {
  std::string host;
  uint16_t port;
  std::chrono::milliseconds timeout;
  std::shared_ptr<nvr::tls::TlsProvider> tls;
  asio::io_context io;
  std::optional<asio::ssl::stream<tcp::socket>> stream;

  // 걸어 둔 비동기 작업을 timeout 안에 끝낸다. 넘으면 소켓을 닫아 작업을 거두고 timed_out 을 돌려준다.
  asio::error_code run(asio::error_code& ec, bool& done) {
    io.restart();
    io.run_for(timeout);
    if (!done) {
      asio::error_code ignored;
      stream->lowest_layer().close(ignored);
      io.restart();
      io.run();
      return asio::error::timed_out;
    }
    return ec;
  }

  bool connect(std::string* error) {
    stream.reset();
    asio::error_code ec;
    tcp::resolver resolver(io);
    const auto endpoints = resolver.resolve(host, std::to_string(port), ec);
    if (ec) {
      *error = "resolve: " + ec.message();
      return false;
    }
    stream.emplace(io, tls->asioClientContext());
    asio::ip::make_address(host, ec);
    if (ec) SSL_set_tlsext_host_name(stream->native_handle(), host.c_str());  // 이름이면 SNI
    stream->set_verify_callback(asio::ssl::host_name_verification(host));
    bool done = false;
    asio::async_connect(stream->lowest_layer(), endpoints, [&](const asio::error_code& e, const tcp::endpoint&) {
      ec = e;
      done = true;
    });
    if (auto r = run(ec, done)) {
      *error = "connect: " + r.message();
      stream.reset();
      return false;
    }
    done = false;
    stream->async_handshake(asio::ssl::stream_base::client, [&](const asio::error_code& e) {
      ec = e;
      done = true;
    });
    if (auto r = run(ec, done)) {
      *error = "tls: " + r.message();
      stream.reset();
      return false;
    }
    return true;
  }

  bool write(const std::string& frame, std::string* error) {
    asio::error_code ec;
    bool done = false;
    asio::async_write(*stream, asio::buffer(frame), [&](const asio::error_code& e, size_t) {
      ec = e;
      done = true;
    });
    if (auto r = run(ec, done)) {
      *error = "write: " + r.message();
      stream.reset();
      return false;
    }
    return true;
  }
};

SyslogTlsTransport::SyslogTlsTransport(std::string host, uint16_t port, const std::string& ca_pem,
                                       std::chrono::milliseconds timeout)
    : impl_(std::make_unique<Impl>()) {
  impl_->host = std::move(host);
  impl_->port = port;
  impl_->timeout = timeout;
  nvr::tls::TlsConfig cfg;
  cfg.ca_pem = ca_pem;
  impl_->tls = nvr::tls::TlsProvider::create(cfg);
}

SyslogTlsTransport::~SyslogTlsTransport() = default;

bool SyslogTlsTransport::send(const std::string& frame, std::string* error) {
  std::lock_guard lk(mu_);
  // 체크포인트는 드물다(1,000행 · 10분) — 보낼 때마다 연결해 쓰고 닫는다. 열어 둔 연결이 상대 쪽에서 닫힌 것을 쓰기가
  // 늦게 알아채 체크포인트를 말없이 잃는 일을 피한다.
  if (!impl_->connect(error) || !impl_->write(frame, error)) return false;
  asio::error_code ignored;
  impl_->stream->lowest_layer().shutdown(tcp::socket::shutdown_both, ignored);
  impl_->stream->lowest_layer().close(ignored);
  impl_->stream.reset();
  return true;
}

}  // namespace nvr::server::app
