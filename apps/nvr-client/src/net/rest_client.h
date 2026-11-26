#pragma once
// REST 클라이언트(계약 7) — Bearer 토큰 · JSON 본문 · 시간 제한 · 오류 형식 {"error":{"code","message"}}.
#include <functional>
#include <memory>
#include <optional>

#include <QByteArray>
#include <QList>
#include <QMetaType>
#include <QObject>
#include <QPair>
#include <QString>
#include <QUrl>
#include <nlohmann/json.hpp>

class QNetworkAccessManager;

namespace nvr::client::net {

// 끝 '/' 를 모두 뗀다 — 뒤에 "/api/…" 를 붙이고 같은 노드 주소끼리 비교하려고.
// (QUrl::StripTrailingSlash 는 경로가 "/" 하나뿐이면 남긴다.)
QUrl normalizedBaseUrl(const QUrl& url);

struct ApiError {
  int http_status = 0;  // 0 = 연결 실패
  QString code;         // 서버 error.code 또는 network|timeout|bad_json(|offline — SessionManager 가 붙임)
  QString message;
};

struct ApiResult {
  bool ok = false;
  int status = 0;
  nlohmann::json body;  // 본문이 비었으면 null
  ApiError error;
  // 2xx 가 application/octet-stream 이면(설정 백업 파일 등) 받은 바이트 그대로 · Content-Disposition 의 파일 이름(V7a)
  QByteArray bytes;
  QString filename;
};

class RestClient : public QObject {
  Q_OBJECT
 public:
  using Headers = QList<QPair<QByteArray, QByteArray>>;
  using Done = std::function<void(ApiResult)>;
  // 401 을 받았을 때 부른다. true 를 돌려주면 호출자가 resume 을 맡는다:
  // resume(nullopt) = 같은 요청을 지금 토큰 · 주소로 한 번 다시 보냄, resume(err) = err 로 끝냄.
  using Resume = std::function<void(std::optional<ApiError>)>;
  using AuthRecovery = std::function<bool(Resume)>;

  explicit RestClient(QObject* parent = nullptr);

  void setBaseUrl(const QUrl& url);
  QUrl baseUrl() const { return base_; }
  void setToken(const QString& token) { token_ = token; }
  QString token() const { return token_; }
  void setTimeoutMs(int ms) { timeout_ms_ = ms; }
  int timeoutMs() const { return timeout_ms_; }
  void setAuthRecovery(AuthRecovery recovery) { recovery_ = std::move(recovery); }

  // path_and_query 는 "/api/v1/…?…" — baseUrl 뒤에 붙는다. done 은 늘 한 번 불린다(이 객체가 살아 있는 동안).
  void request(const QByteArray& method, const QString& path_and_query, std::optional<nlohmann::json> body,
               Done done, Headers headers = {});
  void get(const QString& path_and_query, Done done, Headers headers = {});
  void post(const QString& path_and_query, const nlohmann::json& body, Done done, Headers headers = {});
  // 본문을 그대로 보낸다(설정 복원의 multipart 등, V7b). 응답은 post 와 같이 읽는다.
  void postRaw(const QString& path_and_query, const QByteArray& body, const QByteArray& content_type, Done done);
  void put(const QString& path_and_query, const nlohmann::json& body, Done done, Headers headers = {});
  void del(const QString& path_and_query, Done done, Headers headers = {});

 signals:
  void unauthorized();
  // 연결 실패 · 시간 초과(http_status 0). 요청을 보낸 뒤 baseUrl 이 바뀌었으면(이미 다른 노드로 옮김) 내지 않는다.
  void connectionLost(const nvr::client::net::ApiError& error);
  // 503 not_active — 이 노드가 활성이 아니다(장애 조치 신호).
  void notActive(const nvr::client::net::ApiError& error);
  // 423 session_locked — 서버가 이 세션을 잠갔다(R8.6).
  void sessionLocked();

 private:
  struct Call;
  void send(std::shared_ptr<Call> call);

  QNetworkAccessManager* nam_;
  QUrl base_;
  QString token_;
  int timeout_ms_ = 10000;
  AuthRecovery recovery_;
};

}  // namespace nvr::client::net

Q_DECLARE_METATYPE(nvr::client::net::ApiError)
