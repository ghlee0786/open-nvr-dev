#include "net/tls_trust.h"

#include <QCryptographicHash>
#include <QFile>
#include <QMutexLocker>
#include <QNetworkReply>
#include <QSaveFile>
#include <QSslCertificate>
#include <QSslSocket>

#include "common/json_util.h"
#include "common/paths.h"

namespace nvr::client::net {

using nlohmann::json;

namespace {

constexpr const char* kErrorProp = "nvrTlsError";

QString knownPath() { return appDataDir() + QStringLiteral("/known_servers.json"); }

// 비교용 — 콜론 · 공백을 빼고 소문자 hex.
QString normalized(const QString& fingerprint) {
  QString s = fingerprint.toLower();
  s.remove(QLatin1Char(':'));
  s.remove(QLatin1Char(' '));
  return s;
}

}  // namespace

TlsTrust& TlsTrust::instance() {
  static TlsTrust t;
  return t;
}

QString TlsTrust::fingerprintOf(const QSslCertificate& cert) {
  return QString::fromLatin1(cert.digest(QCryptographicHash::Sha256).toHex(':').toUpper());
}

QString TlsTrust::hostPort(const QString& host, quint16 port) {
  return QStringLiteral("%1:%2").arg(host.toLower()).arg(port);
}

bool TlsTrust::setCaFile(const QString& pem_path) {
  QList<QSslCertificate> certs;
  if (!pem_path.isEmpty()) {
    certs = QSslCertificate::fromPath(pem_path, QSsl::Pem);
    if (certs.isEmpty()) return false;
  }
  QMutexLocker lock(&mu_);
  ca_ = certs;
  return true;
}

void TlsTrust::setPinnedFingerprint(const QString& fingerprint) {
  QMutexLocker lock(&mu_);
  global_pin_ = normalized(fingerprint);
}

void TlsTrust::loadKnown() {
  const QString path = knownPath();
  if (path == known_path_) return;
  known_path_ = path;
  known_.clear();
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return;
  auto j = parseJson(f.readAll());
  if (!j || !j->is_object()) return;
  for (auto it = j->begin(); it != j->end(); ++it)
    if (it.value().is_string()) known_.insert(qs(it.key()), normalized(qs(it.value().get<std::string>())));
}

void TlsTrust::trust(const QString& host_port, const QString& fingerprint) {
  QMutexLocker lock(&mu_);
  loadKnown();
  known_.insert(host_port.toLower(), normalized(fingerprint));
  json j = json::object();
  for (auto it = known_.cbegin(); it != known_.cend(); ++it) j[ss(it.key())] = ss(it.value());
  QSaveFile f(known_path_);
  if (f.open(QIODevice::WriteOnly)) {
    f.write(toBytes(j));
    f.commit();
  }
  untrusted_.remove(host_port.toLower());
  if (last_untrusted_ && last_untrusted_->host_port == host_port.toLower()) last_untrusted_.reset();
}

std::optional<TlsTrust::Untrusted> TlsTrust::lastUntrusted() const {
  QMutexLocker lock(&mu_);
  return last_untrusted_;
}

QString TlsTrust::untrustedFingerprint(const QString& host_port) const {
  QMutexLocker lock(&mu_);
  return untrusted_.value(host_port.toLower());
}

void TlsTrust::reset() {
  QMutexLocker lock(&mu_);
  ca_.clear();
  global_pin_.clear();
  known_path_.clear();
  known_.clear();
  media_rest_.clear();
  last_untrusted_.reset();
  untrusted_.clear();
}

bool TlsTrust::onlyUntrustedIssuer(const QList<QSslError>& errors) {
  for (const QSslError& e : errors) switch (e.error()) {
      case QSslError::SelfSignedCertificate:
      case QSslError::SelfSignedCertificateInChain:
      case QSslError::UnableToGetIssuerCertificate:
      case QSslError::UnableToGetLocalIssuerCertificate:
      case QSslError::UnableToVerifyFirstCertificate:
      case QSslError::CertificateUntrusted: break;
      default: return false;
    }
  return true;
}

void TlsTrust::setMediaRest(const QString& host, quint16 port, const QString& rest_host_port) {
  const QString hp = hostPort(host, port), rest = rest_host_port.toLower();
  QMutexLocker lock(&mu_);
  if (rest.section(QLatin1Char(':'), 0, -2) == host.toLower())
    media_rest_.insert(hp, rest);
  else
    media_rest_.remove(hp);
}

QSslConfiguration TlsTrust::configuration() const {
  QSslConfiguration c = QSslConfiguration::defaultConfiguration();
  c.setProtocol(QSsl::TlsV1_2OrLater);
  QMutexLocker lock(&mu_);
  if (!ca_.isEmpty()) c.setCaCertificates(ca_);
  return c;
}

TlsTrust::Pin TlsTrust::pinFor(const QString& host_port, Use use) {
  QMutexLocker lock(&mu_);
  loadKnown();
  if (const QString pin = known_.value(host_port); !pin.isEmpty()) return {pin, false};
  if (use == Use::Media)
    if (const QString pin = known_.value(media_rest_.value(host_port)); !pin.isEmpty()) return {pin, true};
  return {global_pin_, false};
}

bool TlsTrust::hasValidityError(const QList<QSslError>& errors) {
  return std::any_of(errors.begin(), errors.end(), [](const QSslError& e) {
    return e.error() == QSslError::CertificateExpired || e.error() == QSslError::CertificateNotYetValid;
  });
}

QString TlsTrust::lastErrorCode(const QString& host_port) const {
  QMutexLocker lock(&mu_);
  return error_code_.value(host_port.toLower());
}

// 한 판정(결정 M · PRD R17.4) — REST · SSE · Media 가 같다:
//   만료 · 아직 유효하지 않음 → 지문이 같아도 거절(tls_expired), 확인(TOFU) 대상으로 올리지 않는다.
//   고정 지문(자기 지문 · 물려받은 지문 · 전역)이 있으면 지문이 같고 오류가 발급자 모름 계열 · 이름 불일치뿐일 때만 받는다.
//   고정 지문이 없으면 받지 않는다. 체인은 CA 파일 · OS 저장소로 검증되는데 이름만 다르면 tls_name 으로 거절하고 확인 대상으로
//   올리지 않는다(CA 방식은 이름 + 체인 — 확인해 고정하면 그 뒤로 이름을 보지 않게 되므로). 그 밖(발급자 모름)은 확인 대상(TOFU).
bool TlsTrust::acceptErrors(const QSslCertificate& peer, const QString& host_port, const QList<QSslError>& errors, Use use) {
  const Pin pin = pinFor(host_port, use);
  const QString fp = fingerprintOf(peer);
  const auto fail = [&](const char* code) {
    QMutexLocker lock(&mu_);
    error_code_.insert(host_port, QString::fromLatin1(code));
    return false;
  };
  if (hasValidityError(errors)) return fail("tls_expired");
  if (!pin.fingerprint.isEmpty()) {
    QList<QSslError> rest;
    for (const QSslError& e : errors)
      if (e.error() != QSslError::HostNameMismatch) rest << e;
    if (normalized(fp) == pin.fingerprint && onlyUntrustedIssuer(rest)) return true;
    return fail("tls_mismatch");
  }
  const bool chain_ok = std::none_of(errors.begin(), errors.end(), [](const QSslError& e) { return onlyUntrustedIssuer({e}); });
  const bool name_bad = std::any_of(errors.begin(), errors.end(), [](const QSslError& e) { return e.error() == QSslError::HostNameMismatch; });
  if (chain_ok && name_bad) return fail("tls_name");
  // 고정된 지문이 없는 서버 — 사용자가 확인할 수 있도록 남긴다(TOFU).
  QMutexLocker lock(&mu_);
  error_code_.insert(host_port, QStringLiteral("tls_untrusted"));
  last_untrusted_ = Untrusted{host_port, fp};
  untrusted_.insert(host_port, fp);
  return false;
}

bool TlsTrust::checkPinned(const QSslCertificate& peer, const QString& host_port, QString* error, Use use) {
  const QString pin = pinFor(host_port, use).fingerprint;
  if (pin.isEmpty() || normalized(fingerprintOf(peer)) == pin) return true;
  *error = QStringLiteral("tls_mismatch");
  return false;
}

void TlsTrust::attach(QNetworkReply* reply) {
  if (reply->url().scheme() != QLatin1String("https")) return;
  const QString hp = hostPort(reply->url().host(), static_cast<quint16>(reply->url().port(443)));
  QObject::connect(reply, &QNetworkReply::sslErrors, reply, [this, reply, hp](const QList<QSslError>& errors) {
    const QSslCertificate peer = reply->sslConfiguration().peerCertificate();
    if (acceptErrors(peer, hp, errors, Use::Rest)) return reply->ignoreSslErrors();
    reply->setProperty(kErrorProp, lastErrorCode(hp));
  });
  // CA 로 검증된 연결도 고정 지문과 다르면 끊는다(sslErrors 가 오지 않는 경우).
  QObject::connect(reply, &QNetworkReply::encrypted, reply, [this, reply, hp] {
    QString error;
    if (checkPinned(reply->sslConfiguration().peerCertificate(), hp, &error, Use::Rest)) return;
    reply->setProperty(kErrorProp, error);
    reply->abort();
  });
}

QString TlsTrust::tlsErrorOf(const QNetworkReply* reply) { return reply->property(kErrorProp).toString(); }

void TlsTrust::attach(QSslSocket* socket, const QString& host_port, std::function<void(bool)> encrypted) {
  socket->setSslConfiguration(configuration());
  QObject::connect(socket, &QSslSocket::sslErrors, socket, [this, socket, host_port](const QList<QSslError>& errors) {
    if (acceptErrors(socket->peerCertificate(), host_port, errors, Use::Media)) socket->ignoreSslErrors();
  });
  QObject::connect(socket, &QSslSocket::encrypted, socket, [this, socket, host_port, encrypted = std::move(encrypted)] {
    QString error;
    encrypted(checkPinned(socket->peerCertificate(), host_port, &error, Use::Media));
  });
}

}  // namespace nvr::client::net
