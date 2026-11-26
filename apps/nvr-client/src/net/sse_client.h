#pragma once
// SSE 수신(net 내부) — GET /api/v1/events/stream(text/event-stream).
// 서버에는 아직 없으므로 표준 형식(event:/data:/id:/주석 ':'/빈 줄로 끝)으로 가정한다.
#include <QByteArray>
#include <QMetaType>
#include <QObject>
#include <QString>
#include <QUrl>
#include <nlohmann/json.hpp>

class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

namespace nvr::client::net {

struct SseEvent {
  QString event;        // event: 가 없으면 "message"
  nlohmann::json data;  // JSON 이 아니면 문자열
  QString id;           // 이 이벤트까지의 마지막 id
};

class SseClient : public QObject {
  Q_OBJECT
 public:
  explicit SseClient(QObject* parent = nullptr);

  void setBaseUrl(const QUrl& url);
  void setToken(const QString& token) { token_ = token; }
  // 무수신 감시(R7.7): 서버는 2초마다 ": keepalive" 를 보낸다. 연결된 뒤 이만큼 아무 바이트도 못 받으면 끊김으로 본다.
  static constexpr int kIdleMs = 5000;

  // 연결을 연다. 끊기면 Last-Event-ID 를 실어 1→2→5초(그 뒤 5초) 간격으로 다시 연다.
  void start();
  void stop();
  bool isConnected() const { return connected_; }
  QString lastEventId() const { return last_id_; }

 signals:
  void event(const nvr::client::net::SseEvent& ev);
  void connected();
  // 열려 있던 스트림이 끊겼거나 연결 자체가 안 됨(네트워크). HTTP 오류 응답은 내지 않고 조용히 다시 시도한다.
  void disconnected(const QString& reason);

 private:
  void open();
  void checkConnected();
  void onReadyRead();
  void onFinished();
  void handleLine(QByteArray line);
  void scheduleRetry();
  void onIdle();

  QNetworkAccessManager* nam_;
  QNetworkReply* reply_ = nullptr;
  QTimer* retry_;
  QTimer* idle_;
  bool idle_hit_ = false;  // 무수신으로 끊었다 — 끊김 사유
  QUrl base_;
  QString token_;
  bool running_ = false, connected_ = false;
  int failures_ = 0;
  QByteArray buf_;
  QString ev_type_, last_id_;
  QByteArray data_;
  bool has_data_ = false;
};

}  // namespace nvr::client::net

Q_DECLARE_METATYPE(nvr::client::net::SseEvent)
