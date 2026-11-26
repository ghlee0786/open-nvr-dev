#include "net/sse_client.h"

#include <algorithm>

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "net/tls_trust.h"

namespace nvr::client::net {

namespace {
constexpr int kRetryMs[] = {1000, 2000, 5000};
}

SseClient::SseClient(QObject* parent)
    : QObject(parent), nam_(new QNetworkAccessManager(this)), retry_(new QTimer(this)), idle_(new QTimer(this)) {
  retry_->setSingleShot(true);
  connect(retry_, &QTimer::timeout, this, &SseClient::open);
  idle_->setSingleShot(true);
  idle_->setInterval(kIdleMs);
  connect(idle_, &QTimer::timeout, this, &SseClient::onIdle);
}

void SseClient::setBaseUrl(const QUrl& url) { base_ = normalizedBaseUrl(url); }

void SseClient::start() {
  stop();
  running_ = true;
  failures_ = 0;
  open();
}

void SseClient::stop() {
  running_ = false;
  connected_ = false;
  retry_->stop();
  idle_->stop();
  if (reply_) {
    QNetworkReply* r = reply_;
    reply_ = nullptr;  // onFinished 가 끊김으로 보지 않도록 먼저 비운다
    r->disconnect(this);
    r->abort();
    r->deleteLater();
  }
}

void SseClient::open() {
  if (!running_) return;
  QNetworkRequest req(QUrl(base_.toString() + QStringLiteral("/api/v1/events/stream")));
  if (base_.scheme() == QLatin1String("https")) req.setSslConfiguration(TlsTrust::instance().configuration());
  req.setRawHeader("Accept", "text/event-stream");
  req.setRawHeader("Cache-Control", "no-cache");
  if (!token_.isEmpty()) req.setRawHeader("Authorization", "Bearer " + token_.toUtf8());
  if (!last_id_.isEmpty()) req.setRawHeader("Last-Event-ID", last_id_.toUtf8());
  buf_.clear();
  data_.clear();
  has_data_ = false;
  ev_type_.clear();
  reply_ = nam_->get(req);
  TlsTrust::instance().attach(reply_);
  // 헤더만 오고 본문이 아직 없어도 연결됨을 알도록 metaDataChanged 도 본다.
  connect(reply_, &QNetworkReply::metaDataChanged, this, &SseClient::checkConnected);
  connect(reply_, &QNetworkReply::readyRead, this, &SseClient::onReadyRead);
  connect(reply_, &QNetworkReply::finished, this, &SseClient::onFinished);
}

void SseClient::checkConnected() {
  if (!reply_ || connected_) return;
  if (reply_->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) return;  // onFinished 가 처리
  connected_ = true;
  failures_ = 0;
  idle_->start();
  emit connected();
}

void SseClient::onReadyRead() {
  checkConnected();
  if (!reply_ || !connected_) return;
  idle_->start();  // keepalive 주석까지 무엇이든 받으면 살아 있다
  buf_ += reply_->readAll();
  qsizetype nl;
  while ((nl = buf_.indexOf('\n')) >= 0) {
    QByteArray line = buf_.left(nl);
    buf_.remove(0, nl + 1);
    if (line.endsWith('\r')) line.chop(1);
    handleLine(std::move(line));
    if (!reply_) return;  // 신호를 받은 쪽이 stop 했다
  }
}

void SseClient::handleLine(QByteArray line) {
  if (line.isEmpty()) {
    if (has_data_) {
      SseEvent ev;
      ev.event = ev_type_.isEmpty() ? QStringLiteral("message") : ev_type_;
      ev.id = last_id_;
      auto j = parseJson(data_);
      ev.data = j ? std::move(*j) : nlohmann::json(data_.toStdString());
      data_.clear();
      has_data_ = false;
      ev_type_.clear();
      emit event(ev);
    }
    ev_type_.clear();
    return;
  }
  if (line.startsWith(':')) return;  // 주석(살아 있음 표시)
  const qsizetype colon = line.indexOf(':');
  const QByteArray field = colon < 0 ? line : line.left(colon);
  QByteArray value = colon < 0 ? QByteArray() : line.mid(colon + 1);
  if (value.startsWith(' ')) value.remove(0, 1);
  if (field == "event") {
    ev_type_ = QString::fromUtf8(value);
  } else if (field == "data") {
    if (has_data_) data_ += '\n';  // 여러 data: 줄은 줄바꿈으로 이어 붙인다
    data_ += value;
    has_data_ = true;
  } else if (field == "id") {
    if (!value.contains('\0')) last_id_ = QString::fromUtf8(value);
  }
}

// 연결이 열린 채 조용하다 — 끊고(onFinished 가 끊김 · 다시 연결을 맡는다) 사유를 남긴다
void SseClient::onIdle() {
  if (!reply_ || !connected_) return;
  idle_hit_ = true;
  reply_->abort();
}

void SseClient::onFinished() {
  QNetworkReply* r = reply_;
  if (!r) return;
  reply_ = nullptr;
  r->deleteLater();
  const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  const bool was_connected = connected_;
  const bool idle = idle_hit_;
  idle_hit_ = false;
  connected_ = false;
  idle_->stop();
  if (!running_) return;
  // 404 = 이 서버에 SSE 가 없다 — 다시 시도해도 같으므로 멈춘다.
  if (status == 404) {
    running_ = false;
    return;
  }
  scheduleRetry();
  if (idle) emit disconnected(QStringLiteral("이벤트 스트림에서 %1초 동안 아무것도 오지 않았다").arg(kIdleMs / 1000));
  else if (was_connected) emit disconnected(QStringLiteral("이벤트 스트림이 끊겼다"));
  else if (status == 0) emit disconnected(QStringLiteral("이벤트 스트림에 연결할 수 없다: %1").arg(r->errorString()));
}

void SseClient::scheduleRetry() {
  const int i = std::min<int>(failures_++, static_cast<int>(std::size(kRetryMs)) - 1);
  retry_->start(kRetryMs[i]);
}

}  // namespace nvr::client::net
