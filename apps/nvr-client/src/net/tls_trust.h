#pragma once
// 서버 TLS 신뢰(PRD R17.4) — REST · SSE · Media 가 함께 쓰는 프로세스 전역 설정.
//   https · tls 연결의 서버 인증서는 다음으로 믿는다.
//   0) Media(7081) 는 자기 host:port 에 기억한 지문이 없으면, 그 주소를 알린 같은 호스트의 REST 서버에서 확인한 지문을 쓴다
//      (setMediaRest). 물려받은 지문은 "발급자를 모름" 만 넘어간다 — 만료 · 이름 불일치는 지문이 같아도 거절한다.
//   1) 지문 고정(SHA-256): 서버(host:port)마다 기억한 지문(appDataDir()/known_servers.json — 로그인 때 처음 보는 지문을
//      사용자가 확인한 것, TOFU) 또는 전역 지문(--fingerprint). 고정된 지문이 있으면 CA 검증 결과와 상관없이 지문이
//      같아야 한다(같으면 자체 서명 · 이름 불일치도 받는다).
//   2) 고정된 지문이 없으면 CA 검증 — 설정한 CA 파일(PEM, --ca)이 있으면 그 CA 만, 없으면 시스템 CA.
//   믿지 못한 연결은 끊고 lastUntrusted() 에 (host:port, 지문)을 남긴다 — 로그인 대화상자가 이것으로 확인받는다.
// 공용 함수는 어느 스레드에서 불러도 된다(Media 연결은 자기 스레드에서 돈다).
#include <functional>
#include <optional>

#include <QHash>
#include <QList>
#include <QMutex>
#include <QSslConfiguration>
#include <QSslError>
#include <QString>

class QNetworkReply;
class QSslCertificate;
class QSslSocket;

namespace nvr::client::net {

class TlsTrust {
 public:
  struct Untrusted {
    QString host_port;    // "host:port"
    QString fingerprint;  // 표시용 "AB:CD:…"
  };

  static TlsTrust& instance();

  // PEM 파일의 CA 인증서만 믿는다. 빈 경로면 시스템 CA 로 돌아간다. 읽지 못했거나 인증서가 없으면 false(바꾸지 않음).
  bool setCaFile(const QString& pem_path);
  // 모든 서버에 쓰는 지문(서버마다 기억한 지문이 먼저다). 콜론 · 공백 · 대소문자는 가리지 않는다. 빈 값이면 해제.
  void setPinnedFingerprint(const QString& fingerprint);
  // 사용자가 확인한 지문을 기억한다(known_servers.json 에 쓴다).
  void trust(const QString& host_port, const QString& fingerprint);
  std::optional<Untrusted> lastUntrusted() const;
  // 그 서버(host:port)에서 마지막으로 본 믿지 못한 지문(없으면 빈 값) — 다른 서버 · Media 의 실패와 섞이지 않는다.
  QString untrustedFingerprint(const QString& host_port) const;
  // 시험용 — CA · 전역 지문 · 마지막 불신 기록 · Media 표를 지운다(기억한 지문 파일은 그대로).
  void reset();

  // Media 주소를 알린 REST 서버(SessionManager 가 media-endpoint · 노드 media 주소를 읽을 때 적는다) — 같은 호스트면 그 서버에서
  // 확인해 고정한 지문을 이 Media 주소에도 쓴다(PRD R17.4). 비우거나 다른 호스트면 물려받지 않는다.
  void setMediaRest(const QString& host, quint16 port, const QString& rest_host_port = {});

  QSslConfiguration configuration() const;
  // REST · SSE 응답에 신뢰 규칙을 붙인다. 믿지 못해 끊으면 reply 의 동적 속성 "nvrTlsError" 에 오류 코드
  // (tls_untrusted | tls_mismatch)를 둔다 — tlsErrorOf 로 읽는다.
  void attach(QNetworkReply* reply);
  static QString tlsErrorOf(const QNetworkReply* reply);
  // Media 소켓에 CA 설정과 신뢰 규칙을 붙인다. 핸드셰이크가 끝나면 encrypted(고정 지문과 맞는가)를 부른다 — false 면
  // 부른 쪽이 끊는다. 믿지 못한 인증서는 핸드셰이크가 실패해 errorOccurred(SslHandshakeFailedError)로 온다.
  void attach(QSslSocket* socket, const QString& host_port, std::function<void(bool trusted)> encrypted);

  // 오류가 모두 "발급자를 믿을 수 없음"(자체 서명 · 모르는 CA) 뿐인가 — 만료 · 이름 불일치 등이 하나라도 있으면 거짓.
  static bool onlyUntrustedIssuer(const QList<QSslError>& errors);
  // 만료 · 아직 유효하지 않음이 있나(결정 M — 지문이 같아도 거절, 확인 대상으로 올리지 않음)
  static bool hasValidityError(const QList<QSslError>& errors);
  // 그 서버의 마지막 신뢰 실패 코드(tls_untrusted · tls_mismatch · tls_expired · tls_name), 없으면 빈 값
  QString lastErrorCode(const QString& host_port) const;

  // "AB:CD:…"(대문자 · 콜론 — openssl x509 -fingerprint -sha256 과 같은 꼴)
  static QString fingerprintOf(const QSslCertificate& cert);
  static QString hostPort(const QString& host, quint16 port);

 private:
  TlsTrust() = default;
  enum class Use { Rest, Media };
  struct Pin {
    QString fingerprint;     // 정규화한 지문(소문자 hex) 또는 ""
    bool inherited = false;  // Media 가 REST 서버에서 물려받은 것
  };
  // 오류가 있는 핸드셰이크를 받아 줄지(고정 지문이 맞을 때만).
  bool acceptErrors(const QSslCertificate& peer, const QString& host_port, const QList<QSslError>& errors, Use use);
  // 끝난 핸드셰이크가 고정 지문과 맞는지(고정이 없으면 참). 틀리면 error 에 코드를 둔다.
  bool checkPinned(const QSslCertificate& peer, const QString& host_port, QString* error, Use use);
  Pin pinFor(const QString& host_port, Use use);
  void loadKnown();                          // mu_ 를 잡은 채 부른다

  mutable QMutex mu_;
  QList<QSslCertificate> ca_;
  QString global_pin_;
  QString known_path_;  // known_ 을 읽은 파일 — appDataDir 가 바뀌면(시험) 다시 읽는다
  QHash<QString, QString> known_;
  QHash<QString, QString> media_rest_;  // Media host:port → 알린 REST host:port(같은 호스트만)
  std::optional<Untrusted> last_untrusted_;
  QHash<QString, QString> error_code_;  // host:port → 마지막 실패 코드
  QHash<QString, QString> untrusted_;  // host:port → 표시용 지문
};

}  // namespace nvr::client::net
