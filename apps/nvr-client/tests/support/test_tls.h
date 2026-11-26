#pragma once
// 시험용 TLS 서버 — #include "support/test_tls.h"
// 가짜 서버(FakeHttpServer · FakeMediaServer)는 제품처럼 TLS 로 듣는다. 인증서는 프로세스마다 시험 PKI 로 만들고(개인 키를
// 저장소에 두지 않는다), 듣기 시작할 때 그 지문을 TlsTrust 의 전역 지문으로 고정한다.
#include <QTcpServer>

namespace nvr::client::test {

class TlsTcpServer : public QTcpServer {
  Q_OBJECT
 public:
  using QTcpServer::QTcpServer;
  // 평문으로 듣는다 — TLS 를 말하지 않는 서버 · 가짜 서버 자체의 포트 시험
  void setPlain(bool plain) { plain_ = plain; }
  bool plain() const { return plain_; }

 protected:
  void incomingConnection(qintptr descriptor) override;

 private:
  bool plain_ = false;
};

// 시험 서버 인증서의 지문을 전역 지문으로 고정한다.
void trustTestServers();

}  // namespace nvr::client::test
