#pragma once
// 시험용 작은 HTTP/1.1 서버(c4 · c11) — #include "support/fake_http_server.h"
// 127.0.0.1 시험 포트 · TLS(support/test_tls.h — 제품은 평문으로 붙지 않는다) · keep-alive · Content-Length. 라우트 처리기가 응답을 정하고, 받은 요청은 모두 기록한다.
// SSE 응답은 연결을 열어 둔 채 pushSse 로 이벤트를 흘린다(chunked). close()/restart() 로 노드 장애를 흉내 낸다.
// 실제 서버처럼 SSE 연결 직후 한 번 · 그 뒤 2초마다 ": keepalive" 를 보낸다(setSseKeepalive(false) 면 조용히 열어만 둔다).
#include <functional>
#include <map>

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>
#include <QUrl>
#include <QUrlQuery>
#include <nlohmann/json.hpp>

class QTimer;

class QTcpSocket;

namespace nvr::client::test {

class TlsTcpServer;

class FakeHttpServer : public QObject {
  Q_OBJECT
 public:
  struct Request {
    QByteArray method;
    QString path;  // 쿼리 없는 경로
    QUrlQuery query;
    std::map<QByteArray, QByteArray> headers;  // 이름은 소문자
    QByteArray body;
    // 없으면 빈 값. name 은 대소문자를 가리지 않는다.
    QByteArray header(const QByteArray& name) const;
    nlohmann::json json() const;  // JSON 이 아니면 discarded
  };
  struct Response {
    int status = 200;
    QList<QPair<QByteArray, QByteArray>> headers;
    QByteArray body;
    int delay_ms = 0;  // 이만큼 늦게 보낸다(시간 초과 시험)
    bool sse = false;  // true 면 200 text/event-stream 머리만 보내고 연결을 열어 둔다

    static Response json(int status, const nlohmann::json& body);
    static Response error(int status, const QString& code, const QString& message);
    static Response sseStream();
  };
  using Handler = std::function<Response(const Request&)>;

  explicit FakeHttpServer(QObject* parent = nullptr);
  ~FakeHttpServer() override;

  // 127.0.0.1 의 port 에서 듣는다. 0 이면 포트 슬롯 블록 포트(listenLocal).
  bool listen(quint16 port = 0);
  // listen 전에 부르면 평문으로 듣는다(url() 은 http).
  void setPlain();
  // 듣기를 멈추고 열린 연결을 모두 끊는다(노드 장애). 라우트 · 기록 · 포트는 남는다.
  void close();
  // close 뒤 같은 포트로 다시 듣는다.
  bool restart();
  bool isListening() const;
  quint16 port() const { return port_; }
  QUrl url() const;

  // 나중에 더한 라우트가 먼저 맞춰진다(시험 중간에 덮어쓰기). prefix=true 면 path 로 시작하는 모든 경로.
  // 맞는 라우트가 없으면 404 {"error":{"code":"not_found",…}}.
  void route(const QByteArray& method, const QString& path, Handler handler, bool prefix = false);

  QList<Request> requests() const { return requests_; }
  // method · path 가 같은 요청들(path 는 정확히)
  QList<Request> requests(const QByteArray& method, const QString& path) const;
  void clearRequests() { requests_.clear(); }

  // 열린 SSE 연결 모두에 이벤트 하나를 보낸다. id 가 비면 id: 줄을 쓰지 않는다.
  void pushSse(const QString& event, const nlohmann::json& data, const QString& id = {});
  // 이미 SSE 형식으로 만든 바이트를 그대로 보낸다(여러 줄 data · 주석 시험).
  void pushSseRaw(const QByteArray& bytes);
  int sseClientCount() const;
  // SSE 연결만 끊는다(서버는 계속 듣는다).
  void dropSseClients();
  void setSseKeepalive(bool on) { sse_keepalive_ = on; }

 private:
  struct Conn {
    QByteArray buf;
    bool sse = false;
  };
  void onReadyRead(QTcpSocket* s);
  void respond(QTcpSocket* s, const Request& req);

  TlsTcpServer* server_;
  quint16 port_ = 0;
  struct Route {
    QByteArray method;
    QString path;
    bool prefix;
    Handler handler;
  };
  QList<Route> routes_;
  QList<Request> requests_;
  std::map<QTcpSocket*, Conn> conns_;
  QTimer* keepalive_ = nullptr;
  bool sse_keepalive_ = true;
};

}  // namespace nvr::client::test
