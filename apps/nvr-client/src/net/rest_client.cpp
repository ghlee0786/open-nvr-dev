#include "net/rest_client.h"

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QTimer>

#include "common/json_util.h"
#include "net/tls_trust.h"

namespace nvr::client::net {

using nlohmann::json;

struct RestClient::Call {
  QByteArray method;
  QString path;
  std::optional<json> body;
  std::optional<QByteArray> raw;  // postRaw — 본문 그대로(Content-Type 은 content_type)
  QByteArray content_type;
  Done done;
  Headers headers;
  int attempt = 0;
};

namespace {

// 응답 → ApiResult. 2xx 가 아니면 {"error":{"code","message"}} 를 읽고, 그 형식이 아니면 HTTP 상태로 채운다.
ApiResult toResult(int status, const QByteArray& bytes) {
  ApiResult r;
  r.status = status;
  std::optional<json> body = bytes.trimmed().isEmpty() ? std::optional<json>(json()) : parseJson(bytes);
  if (!body) {
    r.error = {status, QStringLiteral("bad_json"), QStringLiteral("서버 응답이 JSON 이 아니다(HTTP %1)").arg(status)};
    return r;
  }
  r.body = std::move(*body);
  if (status >= 200 && status < 300) {
    r.ok = true;
    return r;
  }
  r.error = {status, QStringLiteral("http_%1").arg(status), QStringLiteral("서버 오류(HTTP %1)").arg(status)};
  if (r.body.is_object() && r.body.contains("error") && r.body["error"].is_object()) {
    const json& e = r.body["error"];
    if (e.contains("code") && e["code"].is_string()) r.error.code = qs(e["code"].get<std::string>());
    if (e.contains("message") && e["message"].is_string()) r.error.message = qs(e["message"].get<std::string>());
  }
  return r;
}

}  // namespace

RestClient::RestClient(QObject* parent) : QObject(parent), nam_(new QNetworkAccessManager(this)) {
  nam_->setAutoDeleteReplies(true);
}

QUrl normalizedBaseUrl(const QUrl& url) {
  QString s = url.toString();
  while (s.endsWith(QLatin1Char('/'))) s.chop(1);
  return QUrl(s);
}

void RestClient::setBaseUrl(const QUrl& url) { base_ = normalizedBaseUrl(url); }

void RestClient::request(const QByteArray& method, const QString& path_and_query, std::optional<json> body, Done done,
                         Headers headers) {
  auto call = std::make_shared<Call>();
  call->method = method;
  call->path = path_and_query;
  call->body = std::move(body);
  call->done = std::move(done);
  call->headers = std::move(headers);
  send(std::move(call));
}

void RestClient::get(const QString& p, Done done, Headers h) { request("GET", p, std::nullopt, std::move(done), std::move(h)); }
void RestClient::post(const QString& p, const json& b, Done done, Headers h) { request("POST", p, std::make_optional<json>(b), std::move(done), std::move(h)); }
void RestClient::put(const QString& p, const json& b, Done done, Headers h) { request("PUT", p, std::make_optional<json>(b), std::move(done), std::move(h)); }
void RestClient::del(const QString& p, Done done, Headers h) { request("DELETE", p, std::nullopt, std::move(done), std::move(h)); }

void RestClient::send(std::shared_ptr<Call> call) {
  const QUrl sent_base = base_;
  QNetworkRequest req(QUrl(base_.toString() + call->path));
  if (base_.scheme() == QLatin1String("https")) req.setSslConfiguration(TlsTrust::instance().configuration());
  req.setRawHeader("Accept", "application/json");
  if (!token_.isEmpty()) req.setRawHeader("Authorization", "Bearer " + token_.toUtf8());
  for (const auto& [k, v] : call->headers) req.setRawHeader(k, v);
  QNetworkReply* reply;
  if (call->raw) {
    req.setHeader(QNetworkRequest::ContentTypeHeader, call->content_type);
    reply = nam_->sendCustomRequest(req, call->method, *call->raw);
  } else if (call->body) {
    req.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/json"));
    reply = nam_->sendCustomRequest(req, call->method, toBytes(*call->body));
  } else {
    reply = nam_->sendCustomRequest(req, call->method);
  }
  TlsTrust::instance().attach(reply);

  // QNetworkRequest::setTransferTimeout 은 '데이터가 오가지 않은 시간' 이라 요청 전체 시간을 재려고 따로 둔다.
  auto timed_out = std::make_shared<bool>(false);
  auto* timer = new QTimer(reply);
  timer->setSingleShot(true);
  connect(timer, &QTimer::timeout, reply, [reply, timed_out] {
    *timed_out = true;
    reply->abort();
  });
  timer->start(timeout_ms_);

  connect(reply, &QNetworkReply::finished, this, [this, reply, call, timed_out, sent_base] {
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    ApiResult r;
    const QString tls_error = TlsTrust::tlsErrorOf(reply);
    if (status == 0 && !tls_error.isEmpty()) {
      r.error = {0, tls_error,
                 tls_error == QLatin1String("tls_expired")
                     ? QStringLiteral("서버 인증서가 만료되었거나 아직 유효하지 않다 — 서버 관리자에게 알린다")
                 : tls_error == QLatin1String("tls_name")
                     ? QStringLiteral("서버 인증서의 이름이 접속한 주소와 다르다 — CA 로 발급한 인증서는 이름이 맞는 주소로 붙는다")
                 : tls_error == QLatin1String("tls_mismatch")
                     ? QStringLiteral("서버 인증서 지문이 기억한 것과 다르다 — 인증서가 바뀌었거나 다른 서버다")
                     : QStringLiteral("서버 인증서를 믿을 수 없다(설정한 CA 로 검증되지 않고 지문도 확인하지 않았다)")};
    } else if (status == 0 && reply->error() == QNetworkReply::SslHandshakeFailedError) {
      r.error = {0, QStringLiteral("tls_failed"), QStringLiteral("서버와 TLS 연결을 맺지 못했다: %1").arg(reply->errorString())};
    } else if (status == 0) {
      r.error = *timed_out ? ApiError{0, QStringLiteral("timeout"), QStringLiteral("서버 응답 시간이 지났다")}
                           : ApiError{0, QStringLiteral("network"),
                                      QStringLiteral("서버에 연결할 수 없다: %1").arg(reply->errorString())};
    } else if (const QString type = reply->header(QNetworkRequest::ContentTypeHeader).toString();
               status / 100 == 2 && (type.startsWith(QLatin1String("application/octet-stream")) ||
                                     type.startsWith(QLatin1String("application/zip")))) {
      // 파일 응답(설정 백업 등 V7a · 진단 패키지 zip) — 바이트 그대로와 Content-Disposition 의 filename
      r.ok = true;
      r.status = status;
      r.bytes = reply->readAll();
      const QString disposition = QString::fromUtf8(reply->rawHeader("Content-Disposition"));
      const qsizetype at = disposition.indexOf(QLatin1String("filename=\""));
      if (at >= 0) {
        const qsizetype from = at + 10, to = disposition.indexOf(QLatin1Char('"'), from);
        if (to > from) r.filename = disposition.mid(from, to - from);
      }
    } else {
      r = toResult(status, reply->readAll());
    }
    // 아래 신호를 받은 쪽이 이 객체를 지울 수 있으므로 done 을 먼저 부르지 않고 QPointer 로 확인한다.
    QPointer<RestClient> self(this);
    if (status == 0) {
      if (sent_base == base_) emit connectionLost(r.error);
    } else if (status == 503 && r.error.code == QLatin1String("not_active")) {
      emit notActive(r.error);
    } else if (status == 423 && r.error.code == QLatin1String("session_locked")) {
      emit sessionLocked();
    } else if (status == 401) {
      emit unauthorized();
      if (self && call->attempt == 0 && recovery_) {
        ++call->attempt;
        const bool taken = recovery_([self, call, r](std::optional<ApiError> err) {
          if (!self) return;
          if (!err) return self->send(call);
          ApiResult failed = r;
          failed.error = *err;
          call->done(failed);
        });
        if (taken) return;
      }
    }
    if (self && call->done) call->done(std::move(r));
  });
}

void RestClient::postRaw(const QString& p, const QByteArray& body, const QByteArray& content_type, Done done) {
  auto call = std::make_shared<Call>();
  call->method = "POST";
  call->path = p;
  call->raw = body;
  call->content_type = content_type;
  call->done = std::move(done);
  send(std::move(call));
}

}  // namespace nvr::client::net
