#include "support/fake_http_server.h"

#include <QHostAddress>
#include <QTcpSocket>
#include <QTimer>

#include "support/qt_test_util.h"
#include "support/test_tls.h"

namespace nvr::client::test {

using nlohmann::json;

QByteArray FakeHttpServer::Request::header(const QByteArray& name) const {
  auto it = headers.find(name.toLower());
  return it == headers.end() ? QByteArray() : it->second;
}

json FakeHttpServer::Request::json() const {
  return nlohmann::json::parse(body.begin(), body.end(), nullptr, false);
}

FakeHttpServer::Response FakeHttpServer::Response::json(int status, const nlohmann::json& body) {
  Response r;
  r.status = status;
  r.headers = {{"Content-Type", "application/json; charset=utf-8"}};
  const std::string s = body.dump();
  r.body = QByteArray(s.data(), static_cast<qsizetype>(s.size()));
  return r;
}

FakeHttpServer::Response FakeHttpServer::Response::error(int status, const QString& code, const QString& message) {
  return json(status, {{"error", {{"code", code.toStdString()}, {"message", message.toStdString()}}}});
}

FakeHttpServer::Response FakeHttpServer::Response::sseStream() {
  Response r;
  r.sse = true;
  return r;
}

FakeHttpServer::FakeHttpServer(QObject* parent) : QObject(parent), server_(new TlsTcpServer(this)) {
  connect(server_, &QTcpServer::newConnection, this, [this] {
    while (QTcpSocket* s = server_->nextPendingConnection()) {
      conns_[s];
      connect(s, &QTcpSocket::readyRead, this, [this, s] { onReadyRead(s); });
      connect(s, &QTcpSocket::disconnected, this, [this, s] {
        conns_.erase(s);
        s->deleteLater();
      });
    }
  });
  // 실제 서버(sse_hub)처럼 보낼 것이 없어도 2초마다 주석 줄 — 클라이언트의 무수신 감시(5초)가 끊지 않게
  keepalive_ = new QTimer(this);
  keepalive_->setInterval(2000);
  connect(keepalive_, &QTimer::timeout, this, [this] {
    if (sse_keepalive_) pushSseRaw(": keepalive\n\n");
  });
  keepalive_->start();
}

FakeHttpServer::~FakeHttpServer() { close(); }

bool FakeHttpServer::listen(quint16 port) {
  if (!listenLocal(*server_, port)) return false;
  port_ = server_->serverPort();
  if (!server_->plain()) trustTestServers();
  return true;
}

void FakeHttpServer::setPlain() { server_->setPlain(true); }

void FakeHttpServer::close() {
  server_->close();
  auto conns = std::move(conns_);
  conns_.clear();
  for (auto& [s, c] : conns) {
    s->disconnect(this);
    s->abort();
    s->deleteLater();
  }
}

bool FakeHttpServer::restart() { return listen(port_); }

bool FakeHttpServer::isListening() const { return server_->isListening(); }

QUrl FakeHttpServer::url() const {
  return QUrl(QStringLiteral("%1://127.0.0.1:%2").arg(server_->plain() ? QStringLiteral("http") : QStringLiteral("https")).arg(port_));
}

void FakeHttpServer::route(const QByteArray& method, const QString& path, Handler handler, bool prefix) {
  routes_.prepend({method, path, prefix, std::move(handler)});
}

QList<FakeHttpServer::Request> FakeHttpServer::requests(const QByteArray& method, const QString& path) const {
  QList<Request> out;
  for (const auto& r : requests_)
    if (r.method == method && r.path == path) out.push_back(r);
  return out;
}

void FakeHttpServer::onReadyRead(QTcpSocket* s) {
  auto it = conns_.find(s);
  if (it == conns_.end()) return;
  Conn& c = it->second;
  c.buf += s->readAll();
  while (!c.sse) {
    const qsizetype end = c.buf.indexOf("\r\n\r\n");
    if (end < 0) return;
    const QList<QByteArray> lines = c.buf.left(end).split('\n');
    Request req;
    const QList<QByteArray> first = lines.value(0).trimmed().split(' ');
    req.method = first.value(0);
    const QUrl target(QStringLiteral("http://x") + QString::fromUtf8(first.value(1)));
    req.path = target.path();
    req.query = QUrlQuery(target);
    for (qsizetype i = 1; i < lines.size(); ++i) {
      const qsizetype colon = lines[i].indexOf(':');
      if (colon > 0) req.headers[lines[i].left(colon).trimmed().toLower()] = lines[i].mid(colon + 1).trimmed();
    }
    const qsizetype len = req.header("Content-Length").toLongLong();
    if (c.buf.size() < end + 4 + len) return;
    req.body = c.buf.mid(end + 4, len);
    c.buf.remove(0, end + 4 + len);
    requests_.push_back(req);
    respond(s, req);
    if (!conns_.count(s)) return;
  }
}

void FakeHttpServer::respond(QTcpSocket* s, const Request& req) {
  Response resp;
  bool found = false;
  for (const auto& r : routes_) {
    if (r.method != req.method) continue;
    if (r.prefix ? req.path.startsWith(r.path) : req.path == r.path) {
      resp = r.handler(req);
      found = true;
      break;
    }
  }
  if (!found) resp = Response::error(404, QStringLiteral("not_found"), QStringLiteral("없는 경로"));

  QByteArray out = "HTTP/1.1 " + QByteArray::number(resp.status) + " Fake\r\n";
  for (const auto& [k, v] : resp.headers) out += k + ": " + v + "\r\n";
  if (resp.sse) {
    conns_[s].sse = true;
    out += "Content-Type: text/event-stream\r\nCache-Control: no-cache\r\nTransfer-Encoding: chunked\r\n\r\n";
    if (sse_keepalive_) out += "d\r\n: keepalive\n\n\r\n";  // 연결 직후 한 번(13바이트 청크)
    s->write(out);
    return;
  }
  const bool close = req.header("Connection").toLower() == "close";
  out += "Content-Length: " + QByteArray::number(resp.body.size()) + "\r\n";
  out += close ? "Connection: close\r\n\r\n" : "Connection: keep-alive\r\n\r\n";
  out += resp.body;
  auto send = [s, out, close] {
    s->write(out);
    if (close) s->disconnectFromHost();
  };
  // 처리기가 늦게 답하는 노드를 흉내 낸다. 그사이 연결이 끊기면 s 가 지워지며 타이머도 사라진다.
  if (resp.delay_ms > 0) QTimer::singleShot(resp.delay_ms, s, send);
  else send();
}

void FakeHttpServer::pushSse(const QString& event, const json& data, const QString& id) {
  QByteArray b = "event: " + event.toUtf8() + "\n";
  if (!id.isEmpty()) b += "id: " + id.toUtf8() + "\n";
  b += "data: " + QByteArray::fromStdString(data.dump()) + "\n\n";
  pushSseRaw(b);
}

void FakeHttpServer::pushSseRaw(const QByteArray& bytes) {
  for (auto& [s, c] : conns_)
    if (c.sse) s->write(QByteArray::number(bytes.size(), 16) + "\r\n" + bytes + "\r\n");
}

int FakeHttpServer::sseClientCount() const {
  int n = 0;
  for (const auto& [s, c] : conns_) n += c.sse ? 1 : 0;
  return n;
}

void FakeHttpServer::dropSseClients() {
  for (auto it = conns_.begin(); it != conns_.end();) {
    if (!it->second.sse) {
      ++it;
      continue;
    }
    QTcpSocket* s = it->first;
    it = conns_.erase(it);
    s->disconnect(this);
    s->write("0\r\n\r\n");  // chunked 끝 — 클라이언트에는 스트림이 정상으로 끝난 것으로 보인다
    s->disconnectFromHost();
    connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
  }
}

}  // namespace nvr::client::test
