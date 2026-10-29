#pragma once
// 감사 체크포인트를 syslog(TLS, RFC 5425)로 보내는 전송(PRD R8.11 "노드 밖 앵커" ②). auth::SyslogCheckpointSink 가 만든
// octet-counting 틀을 그대로 쓴다. 보낼 때마다 연결해 쓰고 닫는다. 감사 쓰기 경로에서 불리므로 연결 · 핸드셰이크 · 쓰기마다
// timeout 을 넘기지 않는다.
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

namespace nvr::server::app {

class SyslogTlsTransport {
 public:
  // ca_pem 으로 서버 인증서와 host(이름 또는 IP)를 검증한다. TLS 문맥을 만들지 못하면 std::runtime_error.
  SyslogTlsTransport(std::string host, uint16_t port, const std::string& ca_pem,
                     std::chrono::milliseconds timeout = std::chrono::seconds(3));
  ~SyslogTlsTransport();
  SyslogTlsTransport(const SyslogTlsTransport&) = delete;
  SyslogTlsTransport& operator=(const SyslogTlsTransport&) = delete;

  bool send(const std::string& frame, std::string* error);

 private:
  struct Impl;
  std::mutex mu_;
  std::unique_ptr<Impl> impl_;
};

}  // namespace nvr::server::app
