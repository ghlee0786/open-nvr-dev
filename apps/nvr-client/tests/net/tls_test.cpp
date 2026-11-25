// 클라이언트 TLS(net/tls_trust.h) — 시험 CA 로 서명한 서버 인증서를 쓰는 가짜 TLS 서버(QSslServer)에 REST · Media 가
// 붙는다. CA 파일 · 지문 고정 · 처음 보는 지문(TOFU) · 틀린 지문 거부를 본다.
// 인증서는 실행 때 만든다(아래 dataPath).
#include <filesystem>
#include <functional>
#include <optional>

#include <QFile>
#include <QSignalSpy>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslServer>
#include <QSslSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>
#include <nvrtls/test_pki.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509v3.h>

#include "common/paths.h"
#include "media/media_connection.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "net/tls_trust.h"
#include "nvrcore/media_protocol.h"
#include "support/fake_http_server.h"
#include "support/fake_media_server.h"
#include "support/qt_test_util.h"

using namespace nvr::client;
using namespace nvr::client::net;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitUntil;
using nlohmann::json;
namespace proto = nvr::media;

namespace {

constexpr int kWaitMs = 15000;
// 시험 인증서와 다른 지문(전부 0)
const QString kWrongFingerprint = QString(QStringLiteral("00:")).repeated(31) + QStringLiteral("00");

// 시험 PKI — 실행 때 임시 폴더에 만든다(libs/nvrtls 시험용 PKI: P-256 · SAN localhost · 127.0.0.1). 개인 키를 저장소에
// 두지 않는다. 이름: ca.pem(CA) · server.pem(서버 → CA 체인) · server.key(서버 개인 키), 그 밖의 이름은 없는 파일.
QString dataPath(const char* name) {
  static QTemporaryDir dir;
  static const nvr::tls::testing::Pki pki = nvr::tls::testing::makePki(dir.path().toStdWString());
  auto q = [](const std::filesystem::path& p) { return QString::fromStdWString(p.wstring()); };
  const QLatin1String n(name);
  if (n == QLatin1String("ca.pem")) return q(pki.ca_cert);
  if (n == QLatin1String("server.pem")) return q(pki.server.cert);
  if (n == QLatin1String("server.key")) return q(pki.server.key);
  return dir.filePath(n);
}

QString serverFingerprint() {
  return TlsTrust::fingerprintOf(QSslCertificate::fromPath(dataPath("server.pem")).value(0));
}

struct CertKey {
  QSslCertificate cert;
  QSslKey key;
};

// 자체 서명 인증서(P-256 · SAN IP:127.0.0.1) — 유효 기간을 지금에서 from_s ~ to_s 초로. 개인 키는 메모리에만 있다.
CertKey selfSigned(long from_s, long to_s) {
  EVP_PKEY* key = EVP_EC_gen("P-256");
  X509* x = X509_new();
  X509_set_version(x, 2);
  ASN1_INTEGER_set(X509_get_serialNumber(x), 7);
  X509_gmtime_adj(X509_getm_notBefore(x), from_s);
  X509_gmtime_adj(X509_getm_notAfter(x), to_s);
  X509_set_pubkey(x, key);
  X509_NAME* name = X509_get_subject_name(x);
  X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("127.0.0.1"), -1, -1, 0);
  X509_set_issuer_name(x, name);
  X509_EXTENSION* san = X509V3_EXT_conf_nid(nullptr, nullptr, NID_subject_alt_name, "IP:127.0.0.1");
  X509_add_ext(x, san, -1);
  X509_EXTENSION_free(san);
  EXPECT_GT(X509_sign(x, key, EVP_sha256()), 0);
  const auto pem = [](auto write) {
    BIO* b = BIO_new(BIO_s_mem());
    write(b);
    char* p = nullptr;
    const long n = BIO_get_mem_data(b, &p);
    QByteArray out(p, static_cast<qsizetype>(n));
    BIO_free(b);
    return out;
  };
  CertKey out;
  out.cert = QSslCertificate(pem([&](BIO* b) { PEM_write_bio_X509(b, x); }), QSsl::Pem);
  out.key = QSslKey(pem([&](BIO* b) { PEM_write_bio_PrivateKey_traditional(b, key, nullptr, nullptr, 0, nullptr, nullptr); }), QSsl::Ec);
  X509_free(x);
  EVP_PKEY_free(key);
  EXPECT_FALSE(out.cert.isNull());
  EXPECT_FALSE(out.key.isNull());
  return out;
}

// 연결마다 받은 바이트를 on_read 로 넘기는 TLS 서버 — 127.0.0.1 의 빈 포트(0)에서 듣는다.
class TlsServer {
 public:
  using OnRead = std::function<void(QSslSocket*)>;
  explicit TlsServer(OnRead on_read, const QHostAddress& address = QHostAddress::LocalHost, const std::optional<CertKey>& own = {}) {
    QSslConfiguration c = QSslConfiguration::defaultConfiguration();
    c.setLocalCertificateChain(own ? QList<QSslCertificate>{own->cert} : QSslCertificate::fromPath(dataPath("server.pem")));
    QFile key(dataPath("server.key"));
    EXPECT_TRUE(key.open(QIODevice::ReadOnly));
    c.setPrivateKey(own ? own->key : QSslKey(&key, QSsl::Ec));
    c.setPeerVerifyMode(QSslSocket::VerifyNone);
    server_.setSslConfiguration(c);
    QObject::connect(&server_, &QSslServer::pendingConnectionAvailable, &server_, [this, on_read] {
      while (auto* s = qobject_cast<QSslSocket*>(server_.nextPendingConnection())) {
        QObject::connect(s, &QSslSocket::readyRead, s, [s, on_read] { on_read(s); });
        QObject::connect(s, &QSslSocket::disconnected, s, &QObject::deleteLater);
      }
    });
    EXPECT_TRUE(address == QHostAddress::LocalHost ? test::listenLocal(server_) : server_.listen(address));
  }
  quint16 port() const { return server_.serverPort(); }
  QUrl url() const { return QUrl(QStringLiteral("https://127.0.0.1:%1").arg(port())); }
  QString hostPort() const { return TlsTrust::hostPort(QStringLiteral("127.0.0.1"), port()); }

 private:
  QSslServer server_;
};

// 요청 머리를 다 받으면 200 {"ok":true} 로 답하고 닫는다.
void answerHttp(QSslSocket* s) {
  const QByteArray buf = s->property("buf").toByteArray() + s->readAll();
  s->setProperty("buf", buf);
  if (!buf.contains("\r\n\r\n")) return;
  const QByteArray body = R"({"ok":true})";
  s->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " +
           QByteArray::number(body.size()) + "\r\n\r\n" + body);
  s->disconnectFromHost();
}

// HELLO 를 받으면 HELLO_OK 로 답한다(한 번에 다 온다 — 시험 HELLO 는 작다).
void answerHello(QSslSocket* s) {
  const QByteArray in = s->readAll();
  proto::Decoder dec;
  dec.feed(reinterpret_cast<const uint8_t*>(in.data()), static_cast<size_t>(in.size()));
  while (auto m = dec.next()) {
    if (m->header.type != proto::MsgType::Hello) continue;
    const auto out = proto::encodeJson(proto::MsgType::HelloOk, 0, {{"session", "tls-session"}});
    s->write(reinterpret_cast<const char*>(out.data()), static_cast<qint64>(out.size()));
  }
}

ApiResult get(const QUrl& base) {
  RestClient rest;
  rest.setBaseUrl(base);
  std::optional<ApiResult> out;
  rest.get(QStringLiteral("/api/v1/ping"), [&](ApiResult r) { out = std::move(r); });
  EXPECT_TRUE(waitUntil([&] { return out.has_value(); }, kWaitMs));
  return out.value_or(ApiResult{});
}

class TlsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();  // 시험마다 새 known_servers.json
    TlsTrust::instance().reset();
  }
  void TearDown() override { TlsTrust::instance().reset(); }
};

}  // namespace

TEST_F(TlsTest, RestTrustsConfiguredCaFile) {
  TlsServer srv(answerHttp);
  ASSERT_TRUE(TlsTrust::instance().setCaFile(dataPath("ca.pem")));
  const ApiResult r = get(srv.url());
  EXPECT_TRUE(r.ok) << r.error.code.toStdString() << " " << r.error.message.toStdString();
  EXPECT_EQ(r.body, json({{"ok", true}}));
}

TEST_F(TlsTest, CaFileMustHoldCertificates) {
  EXPECT_FALSE(TlsTrust::instance().setCaFile(dataPath("server.key")));
  EXPECT_FALSE(TlsTrust::instance().setCaFile(dataPath("no-such.pem")));
}

TEST_F(TlsTest, RestRejectsUnknownServerThenTrustsConfirmedFingerprint) {
  TlsServer srv(answerHttp);
  ApiResult r = get(srv.url());
  EXPECT_FALSE(r.ok);
  EXPECT_EQ(r.error.code, QStringLiteral("tls_untrusted"));
  const auto u = TlsTrust::instance().lastUntrusted();
  ASSERT_TRUE(u);
  EXPECT_EQ(u->host_port, srv.hostPort());
  EXPECT_EQ(u->fingerprint, serverFingerprint());

  // 로그인 대화상자에서 확인받은 지문을 기억하면 다음부터 붙는다 — 파일로 남아 다음 실행에도 쓴다.
  TlsTrust::instance().trust(u->host_port, u->fingerprint);
  EXPECT_TRUE(QFile::exists(appDataDir() + QStringLiteral("/known_servers.json")));
  r = get(srv.url());
  EXPECT_TRUE(r.ok) << r.error.code.toStdString();
  TlsTrust::instance().reset();  // 메모리를 비워도 파일에서 다시 읽는다
  r = get(srv.url());
  EXPECT_TRUE(r.ok) << r.error.code.toStdString();
}

TEST_F(TlsTest, RestAcceptsPinnedFingerprintWithoutCa) {
  TlsServer srv(answerHttp);
  TlsTrust::instance().setPinnedFingerprint(serverFingerprint().toLower().remove(QLatin1Char(':')));
  const ApiResult r = get(srv.url());
  EXPECT_TRUE(r.ok) << r.error.code.toStdString();
}

TEST_F(TlsTest, RestRejectsWrongFingerprintEvenWhenCaVerifies) {
  TlsServer srv(answerHttp);
  TlsTrust::instance().setPinnedFingerprint(kWrongFingerprint);
  ApiResult r = get(srv.url());
  EXPECT_FALSE(r.ok);
  EXPECT_EQ(r.error.code, QStringLiteral("tls_mismatch"));
  // CA 로 검증되는 인증서라도 고정한 지문과 다르면 끊는다.
  ASSERT_TRUE(TlsTrust::instance().setCaFile(dataPath("ca.pem")));
  r = get(srv.url());
  EXPECT_FALSE(r.ok);
  EXPECT_EQ(r.error.code, QStringLiteral("tls_mismatch"));
}

TEST_F(TlsTest, MediaConnectsOverTlsWhenAddressSaysTls) {
  TlsServer srv(answerHello);
  ASSERT_TRUE(TlsTrust::instance().setCaFile(dataPath("ca.pem")));
  TlsTrust::instance().setMediaRest(QStringLiteral("127.0.0.1"), srv.port());
  media::MediaConnection c;
  QSignalSpy ready(&c, &media::MediaConnection::ready);
  c.connectTo(QStringLiteral("127.0.0.1"), srv.port(), {QString(), QStringLiteral("tok")});
  ASSERT_TRUE(waitUntil([&] { return ready.count() == 1; }, kWaitMs));
  EXPECT_EQ(ready.at(0).at(0).toString(), QStringLiteral("tls-session"));
}

TEST_F(TlsTest, MediaRejectsWrongFingerprint) {
  TlsServer srv(answerHello);
  TlsTrust::instance().setPinnedFingerprint(kWrongFingerprint);
  TlsTrust::instance().setMediaRest(QStringLiteral("127.0.0.1"), srv.port());
  media::MediaConnection c;
  QSignalSpy ready(&c, &media::MediaConnection::ready);
  QSignalSpy disc(&c, &media::MediaConnection::disconnected);
  c.connectTo(QStringLiteral("127.0.0.1"), srv.port(), {QString(), QStringLiteral("tok")});
  ASSERT_TRUE(waitUntil([&] { return disc.count() >= 1; }, kWaitMs));
  EXPECT_EQ(ready.count(), 0);
  EXPECT_TRUE(disc.at(0).at(0).toString().contains(QStringLiteral("인증서"))) << disc.at(0).at(0).toString().toStdString();
}

// tls:// 로 알린 주소의 서버가 TLS 를 말하지 않아도 평문으로 물러서지 않는다(PRD R17.4 · 1998행 — 내려가기 공격).
// 다시 붙지 않고, 토큰 · 티켓은 한 바이트도 평문으로 나가지 않는다.
TEST_F(TlsTest, MediaNeverFallsBackToPlain) {
  test::FakeMediaServer plain;
  plain.setPlain();
  ASSERT_TRUE(plain.listen());
  plain.setAllowedTokens({QStringLiteral("tok")});
  TlsTrust::instance().setMediaRest(QStringLiteral("127.0.0.1"), plain.port());
  media::MediaConnection c;
  QSignalSpy ready(&c, &media::MediaConnection::ready);
  QSignalSpy disc(&c, &media::MediaConnection::disconnected);
  c.connectTo(QStringLiteral("127.0.0.1"), plain.port(), {QString(), QStringLiteral("tok")});
  c.openLive(QStringLiteral("cam1"));
  ASSERT_TRUE(waitUntil([&] { return disc.count() >= 1 || ready.count() >= 1; }, kWaitMs));
  QTest::qWait(500);  // 다시 붙는 일이 있다면 나타날 시간
  EXPECT_EQ(ready.count(), 0);
  EXPECT_EQ(disc.count(), 1);
  EXPECT_TRUE(plain.receivedOf(proto::MsgType::Hello).empty());
  EXPECT_TRUE(plain.receivedOf(proto::MsgType::OpenLive).empty());
}

// 인증서를 보내기 전에 끊는 서버(미인증 상한 · 접속 차단 · 공격자) — 연결은 한 번뿐이고 받은 바이트에 토큰 · 티켓이 없다
TEST_F(TlsTest, MediaSendsNoCredentialsWhenServerClosesBeforeCertificate) {
  for (const bool wait_hello : {false, true}) {
    QTcpServer server;
    QByteArray got;
    int connections = 0;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
      while (QTcpSocket* s = server.nextPendingConnection()) {
        ++connections;
        QObject::connect(s, &QTcpSocket::readyRead, s, [&got, s, wait_hello] {
          got += s->readAll();
          if (wait_hello) s->disconnectFromHost();  // ClientHello 를 받고 끊는다
        });
        QObject::connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
        if (!wait_hello) s->disconnectFromHost();  // 받자마자 끊는다
      }
    });
    ASSERT_TRUE(test::listenLocal(server));
    TlsTrust::instance().setMediaRest(QStringLiteral("127.0.0.1"), server.serverPort());
    media::MediaConnection c;
    QSignalSpy disc(&c, &media::MediaConnection::disconnected);
    c.connectTo(QStringLiteral("127.0.0.1"), server.serverPort(), {QStringLiteral("SECRET-TICKET"), QStringLiteral("SECRET-TOKEN")});
    ASSERT_TRUE(waitUntil([&] { return disc.count() >= 1 || connections >= 2; }, kWaitMs));
    QTest::qWait(500);
    EXPECT_EQ(connections, 1) << wait_hello;
    EXPECT_FALSE(got.contains("SECRET-TICKET")) << wait_hello;
    EXPECT_FALSE(got.contains("SECRET-TOKEN")) << wait_hello;
    EXPECT_FALSE(got.contains("nvr-client")) << wait_hello;  // 평문 HELLO 자체가 없다
  }
}

// 로그인 때 확인한 자체 서명 지문(REST 주소)은 그 서버가 알린 같은 호스트의 Media 주소에도 쓴다(PRD R17.4 · 1997행)
TEST_F(TlsTest, MediaUsesFingerprintConfirmedForItsRestServer) {
  TlsServer srv(answerHello);
  const QString host = QStringLiteral("127.0.0.1"), rest = host + QStringLiteral(":7443");
  const auto connects = [&] {
    media::MediaConnection c;
    QSignalSpy ready(&c, &media::MediaConnection::ready);
    QSignalSpy disc(&c, &media::MediaConnection::disconnected);
    c.connectTo(host, srv.port(), {QString(), QStringLiteral("tok")});
    EXPECT_TRUE(waitUntil([&] { return ready.count() + disc.count() >= 1; }, kWaitMs));
    return ready.count() == 1;
  };
  TlsTrust& trust = TlsTrust::instance();
  trust.setMediaRest(host, srv.port(), rest);
  EXPECT_FALSE(connects());  // 아직 확인하지 않았다

  trust.trust(rest, serverFingerprint());
  EXPECT_TRUE(connects());
  trust.reset();  // 파일에서 다시 읽어도(다음 실행) 같다
  trust.setMediaRest(host, srv.port(), rest);
  EXPECT_TRUE(connects());

  // 지문이 다르면 거절 — CA 로 검증되는 인증서라도(고정한 지문이 바뀐 것)
  trust.trust(rest, kWrongFingerprint);
  EXPECT_FALSE(connects());
  ASSERT_TRUE(trust.setCaFile(dataPath("ca.pem")));
  EXPECT_FALSE(connects());
  // Media 주소에 직접 기억한 지문이 있으면 그것이 먼저다
  trust.trust(srv.hostPort(), serverFingerprint());
  EXPECT_TRUE(connects());
}

// 넓어지지 않는 것 — 다른 호스트가 알린 주소 · 알리지 않은 포트 · 다른 REST 포트의 지문 · REST 연결 자체
TEST_F(TlsTest, ConfirmedFingerprintDoesNotSpreadFurther) {
  TlsServer media(answerHello), other_media(answerHello), other_rest(answerHttp);
  const QString host = QStringLiteral("127.0.0.1"), rest = host + QStringLiteral(":7443");
  const auto connects = [&](quint16 port) {
    media::MediaConnection c;
    QSignalSpy ready(&c, &media::MediaConnection::ready);
    QSignalSpy disc(&c, &media::MediaConnection::disconnected);
    c.connectTo(host, port, {QString(), QStringLiteral("tok")});
    EXPECT_TRUE(waitUntil([&] { return ready.count() + disc.count() >= 1; }, kWaitMs));
    return ready.count() == 1;
  };
  TlsTrust& trust = TlsTrust::instance();
  trust.trust(rest, serverFingerprint());
  trust.setMediaRest(host, media.port(), rest);
  EXPECT_TRUE(connects(media.port()));

  // 그 REST 서버가 알리지 않은 포트(같은 인증서라도)
  trust.setMediaRest(host, other_media.port());
  EXPECT_FALSE(connects(other_media.port()));
  // 다른 호스트의 REST 서버가 알린 주소
  trust.trust(QStringLiteral("10.0.0.9:7443"), serverFingerprint());
  trust.setMediaRest(host, other_media.port(), QStringLiteral("10.0.0.9:7443"));
  EXPECT_FALSE(connects(other_media.port()));
  // 같은 호스트의 다른 REST 포트(확인하지 않은 서버)가 알린 주소
  trust.setMediaRest(host, other_media.port(), host + QStringLiteral(":9443"));
  EXPECT_FALSE(connects(other_media.port()));
  // REST 는 그대로 — 다른 포트의 REST 서버는 따로 확인해야 한다(Media 로 알린 포트여도)
  EXPECT_EQ(get(other_rest.url()).error.code, QStringLiteral("tls_untrusted"));
  trust.setMediaRest(host, other_rest.port(), rest);
  EXPECT_EQ(get(other_rest.url()).error.code, QStringLiteral("tls_untrusted"));
  // REST 없이 다시 알리면 물려받은 것도 지워진다
  trust.setMediaRest(host, media.port());
  EXPECT_FALSE(connects(media.port()));
}

// 물려받은 지문은 "발급자를 모름" 만 넘어간다 — 이름 불일치 · 만료는 지문이 같아도 거절
TEST_F(TlsTest, InheritedFingerprintStillRequiresNameAndValidity) {
  const QHostAddress address(QStringLiteral("127.0.0.2"));  // 시험 인증서 SAN(localhost · 127.0.0.1)에 없는 이름
  TlsServer srv(answerHello, address);
  const QString host = address.toString(), rest = host + QStringLiteral(":7443");
  TlsTrust::instance().trust(rest, serverFingerprint());
  TlsTrust::instance().setMediaRest(host, srv.port(), rest);
  media::MediaConnection c;
  QSignalSpy ready(&c, &media::MediaConnection::ready);
  QSignalSpy disc(&c, &media::MediaConnection::disconnected);
  c.connectTo(host, srv.port(), {QString(), QStringLiteral("tok")});
  ASSERT_TRUE(waitUntil([&] { return ready.count() + disc.count() >= 1; }, kWaitMs));
  EXPECT_EQ(ready.count(), 0);

  // 자체 서명이라도 유효하면 붙고, 만료됐거나 아직 유효하지 않으면 지문이 같아도 거절한다
  const auto tryCert = [](long from_s, long to_s) {
    const CertKey own = selfSigned(from_s, to_s);
    TlsServer server(answerHello, QHostAddress::LocalHost, own);
    const QString local = QStringLiteral("127.0.0.1"), rest_addr = local + QStringLiteral(":7443");
    TlsTrust::instance().trust(rest_addr, TlsTrust::fingerprintOf(own.cert));
    TlsTrust::instance().setMediaRest(local, server.port(), rest_addr);
    media::MediaConnection conn;
    QSignalSpy ok(&conn, &media::MediaConnection::ready);
    QSignalSpy bad(&conn, &media::MediaConnection::disconnected);
    conn.connectTo(local, server.port(), {QString(), QStringLiteral("tok")});
    EXPECT_TRUE(waitUntil([&] { return ok.count() + bad.count() >= 1; }, kWaitMs));
    return ok.count() == 1;
  };
  EXPECT_TRUE(tryCert(-3600, 86400));
  EXPECT_FALSE(tryCert(-86400 * 3, -86400));
  EXPECT_FALSE(tryCert(86400, 86400 * 3));

  using E = QSslError;
  EXPECT_TRUE(TlsTrust::onlyUntrustedIssuer({E(E::SelfSignedCertificate)}));
  EXPECT_TRUE(TlsTrust::onlyUntrustedIssuer({E(E::UnableToGetLocalIssuerCertificate), E(E::UnableToVerifyFirstCertificate)}));
  for (const E::SslError e : {E::CertificateExpired, E::CertificateNotYetValid, E::HostNameMismatch, E::CertificateRevoked,
                              E::InvalidPurpose, E::CertificateSignatureFailed, E::NoPeerCertificate, E::UnspecifiedError}) {
    EXPECT_FALSE(TlsTrust::onlyUntrustedIssuer({E(e)})) << int(e);
    EXPECT_FALSE(TlsTrust::onlyUntrustedIssuer({E(E::SelfSignedCertificate), E(e)})) << int(e);
  }
}

// REST 로그인을 거친 SessionManager 가 알린 주소에 신뢰가 이어진다(주소를 적는 쪽까지)
TEST_F(TlsTest, SessionMediaEndpointCarriesRestServer) {
  TlsServer media(answerHello);
  const int port = media.port();
  TlsServer rest([port](QSslSocket* s) {
    const QByteArray buf = s->property("buf").toByteArray() + s->readAll();
    s->setProperty("buf", buf);
    const qsizetype head = buf.indexOf("\r\n\r\n");
    if (head < 0) return;
    const qsizetype at = buf.toLower().indexOf("content-length:");
    const qsizetype want = at >= 0 && at < head ? buf.mid(at + 15, buf.indexOf("\r\n", at) - at - 15).trimmed().toLongLong() : 0;
    if (buf.size() < head + 4 + want) return;
    QByteArray body = R"({"token":"tok","user":{"id":"u1","username":"admin"}})";
    if (buf.contains("media-endpoint")) body = QStringLiteral(R"({"endpoints":[{"url":"tls://127.0.0.1:%1"}],"ticket":"t"})").arg(port).toUtf8();
    s->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " +
             QByteArray::number(body.size()) + "\r\n\r\n" + body);
    s->disconnectFromHost();
  });
  TlsTrust::instance().trust(rest.hostPort(), serverFingerprint());
  SessionManager session;
  session.login({rest.url().toString()}, QStringLiteral("admin"), QStringLiteral("pw"));
  ASSERT_TRUE(waitUntil([&] { return session.state() == SessionManager::State::Online; }, kWaitMs));
  std::optional<MediaEndpoint> ep;
  session.fetchMediaEndpoint(QStringLiteral("c1"), QStringLiteral("live"), 0, 0, [&](auto e, auto) { ep = e; });
  ASSERT_TRUE(waitUntil([&] { return ep.has_value(); }, kWaitMs));
  media::MediaConnection c;
  QSignalSpy ready(&c, &media::MediaConnection::ready);
  QSignalSpy disc(&c, &media::MediaConnection::disconnected);
  c.connectTo(ep->host, ep->port, {ep->ticket, ep->token});
  ASSERT_TRUE(waitUntil([&] { return ready.count() + disc.count() >= 1; }, kWaitMs));
  EXPECT_EQ(ready.count(), 1);
}

// ---- 비밀번호 · 토큰은 평문으로 나가지 않는다(PRD 140 · 1743 · 1998 · 3039) ----

constexpr char kSecret[] = "pw-SECRET-3039";

// 받은 바이트를 그대로 모으는 평문 TCP 서버 — 처음 받은 뒤 끊는다(TLS 를 말하지 않는 서버 · 도청자).
class RawServer {
 public:
  RawServer() {
    QObject::connect(&server_, &QTcpServer::newConnection, &server_, [this] {
      while (QTcpSocket* s = server_.nextPendingConnection()) {
        ++connections;
        QObject::connect(s, &QTcpSocket::readyRead, s, [this, s] {
          got += s->readAll();
          s->disconnectFromHost();
        });
        QObject::connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
      }
    });
    EXPECT_TRUE(test::listenLocal(server_));
  }
  quint16 port() const { return server_.serverPort(); }
  QString address() const { return QStringLiteral("127.0.0.1:%1").arg(port()); }
  // 첫 바이트가 TLS 핸드셰이크 레코드(ClientHello)
  bool startsWithClientHello() const { return !got.isEmpty() && got[0] == char(0x16); }
  QByteArray got;
  int connections = 0;

 private:
  QTcpServer server_;
};

// 로그인 · media-endpoint · SSE 에 답하는 TLS REST 서버. nodes 는 로그인 응답의 cluster.nodes.
class LoginServer {
 public:
  explicit LoginServer(json nodes = json::array())
      : nodes_(std::move(nodes)), tls([this](QSslSocket* s) { answer(s); }) {}
  json nodes_;
  int logins = 0;
  int media_status = 200;
  QString media_url;
  TlsServer tls;

 private:
  void answer(QSslSocket* s) {
    const QByteArray buf = s->property("buf").toByteArray() + s->readAll();
    s->setProperty("buf", buf);
    const qsizetype head = buf.indexOf("\r\n\r\n");
    if (head < 0) return;
    const qsizetype at = buf.toLower().indexOf("content-length:");
    const qsizetype want = at >= 0 && at < head ? buf.mid(at + 15, buf.indexOf("\r\n", at) - at - 15).trimmed().toLongLong() : 0;
    if (buf.size() < head + 4 + want) return;
    s->setProperty("buf", QByteArray());
    if (buf.contains("events/stream")) {
      s->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n\r\n");
      return;
    }
    json body = json::object();
    int status = 200;
    if (buf.contains("auth/login")) {
      ++logins;
      body = {{"token", "tok"}, {"user", {{"id", "u1"}, {"username", "admin"}}}, {"cluster", {{"nodes", nodes_}}}};
    } else if (buf.contains("media-endpoint")) {
      status = media_status;
      body = {{"endpoints", {{{"url", media_url.toStdString()}}}}, {"ticket", "t"}};
    }
    const QByteArray out = QByteArray::fromStdString(body.dump());
    s->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " +
             QByteArray::number(out.size()) + "\r\n\r\n" + out);
    s->disconnectFromHost();
  }
};

void writeNodes(const QStringList& urls) {
  json nodes = json::array();
  for (const QString& u : urls) nodes.push_back({{"id", "n"}, {"url", u.toStdString()}, {"role", "active"}});
  QFile f(appDataDir() + QStringLiteral("/nodes.json"));
  ASSERT_TRUE(f.open(QIODevice::WriteOnly));
  f.write(QByteArray::fromStdString(json{{"nodes", nodes}}.dump()));
}

// 로그인해 보고 실패 오류를 돌려준다(성공이면 code 가 빈다).
ApiError loginError(const QStringList& urls) {
  SessionManager session;
  QSignalSpy failed(&session, &SessionManager::loginFailed);
  session.login(urls, QStringLiteral("admin"), QString::fromLatin1(kSecret));
  EXPECT_TRUE(waitUntil([&] { return failed.count() >= 1 || session.state() == SessionManager::State::Online; }, 30000));
  return failed.isEmpty() ? ApiError{} : failed.at(0).at(0).value<ApiError>();
}

// scheme 이 없으면 https — 첫 바이트가 ClientHello 이고 비밀번호가 없다
TEST_F(TlsTest, AddressWithoutSchemeIsHttps) {
  RawServer raw;
  EXPECT_FALSE(loginError({raw.address()}).code.isEmpty());
  EXPECT_GE(raw.connections, 1);
  EXPECT_TRUE(raw.startsWithClientHello()) << raw.got.left(40).toStdString();
  EXPECT_FALSE(raw.got.contains(kSecret));
}

// 명시한 평문 주소는 거절 — 연결조차 하지 않는다. 다른 https 주소와 함께 적어도 같다.
TEST_F(TlsTest, PlainAddressIsRefused) {
  RawServer raw;
  LoginServer good;
  TlsTrust::instance().trust(good.tls.hostPort(), serverFingerprint());
  for (const char* scheme : {"http", "HTTP", "tcp", "ftp"}) {
    const QString plain = QString::fromLatin1(scheme) + QStringLiteral("://") + raw.address();
    EXPECT_EQ(loginError({plain}).code, QStringLiteral("plain_address")) << scheme;
    EXPECT_EQ(loginError({good.tls.url().toString(), plain}).code, QStringLiteral("plain_address")) << scheme;
  }
  EXPECT_EQ(raw.connections, 0);
  EXPECT_EQ(good.logins, 0);
  EXPECT_FALSE(raw.got.contains(kSecret));
}

// 전에 기억한 노드(nodes.json)의 http 주소에는 비밀번호를 보내지 않는다. https 노드는 그대로 쓴다.
TEST_F(TlsTest, RememberedPlainNodesGetNoPassword) {
  RawServer raw;
  QTcpServer closed;
  ASSERT_TRUE(test::listenLocal(closed));
  const QString dead = QStringLiteral("https://127.0.0.1:%1").arg(closed.serverPort());
  closed.close();
  writeNodes({QStringLiteral("http://") + raw.address()});
  EXPECT_EQ(loginError({dead}).code, QStringLiteral("network"));
  EXPECT_EQ(raw.connections, 0);

  LoginServer good;
  TlsTrust::instance().trust(good.tls.hostPort(), serverFingerprint());
  writeNodes({QStringLiteral("http://") + raw.address(), good.tls.url().toString()});
  EXPECT_EQ(loginError({dead}).code, QString());
  EXPECT_EQ(good.logins, 1);
  EXPECT_EQ(raw.connections, 0);
}

// 인증서를 믿지 못하면 거기서 멈춘다 — 다른 후보에 같은 비밀번호를 보내지 않고 그 오류를 보인다
TEST_F(TlsTest, TrustFailureStopsLogin) {
  LoginServer bad, good;
  RawServer raw;
  TlsTrust::instance().trust(good.tls.hostPort(), serverFingerprint());
  writeNodes({QStringLiteral("http://") + raw.address()});
  const QStringList urls{bad.tls.url().toString(), good.tls.url().toString()};
  EXPECT_EQ(loginError(urls).code, QStringLiteral("tls_untrusted"));
  ASSERT_TRUE(TlsTrust::instance().lastUntrusted());
  EXPECT_EQ(TlsTrust::instance().lastUntrusted()->host_port, bad.tls.hostPort());
  TlsTrust::instance().trust(bad.tls.hostPort(), kWrongFingerprint);
  EXPECT_EQ(loginError(urls).code, QStringLiteral("tls_mismatch"));
  // TLS 를 말하지 않는 서버(핸드셰이크가 깨짐)도
  QTcpServer http;
  QObject::connect(&http, &QTcpServer::newConnection, &http, [&http] {
    QTcpSocket* s = http.nextPendingConnection();
    QObject::connect(s, &QTcpSocket::readyRead, s, [s] { s->write("HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n"); });
  });
  ASSERT_TRUE(test::listenLocal(http));
  EXPECT_EQ(loginError({QStringLiteral("https://127.0.0.1:%1").arg(http.serverPort()), good.tls.url().toString()}).code,
            QStringLiteral("tls_failed"));
  EXPECT_EQ(bad.logins, 0);
  EXPECT_EQ(good.logins, 0);
  EXPECT_EQ(raw.connections, 0);
  // 끊긴 노드(연결 실패)는 전처럼 다음 후보로 넘어간다
  QTcpServer closed;
  ASSERT_TRUE(test::listenLocal(closed));
  const QString dead = QStringLiteral("https://127.0.0.1:%1").arg(closed.serverPort());
  closed.close();
  EXPECT_EQ(loginError({dead, good.tls.url().toString()}).code, QString());
  EXPECT_EQ(good.logins, 1);
}

// 장애 조치도 같다 — 서버가 알린 http 노드로는 가지 않고, 인증서가 바뀌었으면 다른 노드로 이어 가지 않고 알린다
TEST_F(TlsTest, FailoverNeverSendsPasswordInPlain) {
  RawServer raw;
  LoginServer a(json::array({{{"id", "x"}, {"url", "http://" + raw.address().toStdString()}, {"role", "active"}}})), b;
  TlsTrust::instance().trust(a.tls.hostPort(), serverFingerprint());
  TlsTrust::instance().trust(b.tls.hostPort(), serverFingerprint());
  SessionManager session;
  QSignalSpy failed(&session, &SessionManager::loginFailed);
  session.login({a.tls.url().toString(), b.tls.url().toString()}, QStringLiteral("admin"), QString::fromLatin1(kSecret));
  ASSERT_TRUE(waitUntil([&] { return session.state() == SessionManager::State::Online; }, kWaitMs));
  session.reportConnectionLost(QStringLiteral("시험"));
  ASSERT_TRUE(waitUntil([&] { return session.state() == SessionManager::State::Online && a.logins == 2; }, kWaitMs));
  EXPECT_EQ(raw.connections, 0);

  TlsTrust::instance().trust(a.tls.hostPort(), kWrongFingerprint);
  session.reportConnectionLost(QStringLiteral("시험"));
  ASSERT_TRUE(waitUntil([&] { return failed.count() == 1 || b.logins > 0; }, kWaitMs));
  ASSERT_EQ(failed.count(), 1);
  EXPECT_EQ(failed.at(0).at(0).value<ApiError>().code, QStringLiteral("tls_mismatch"));
  EXPECT_EQ(session.state(), SessionManager::State::LoggedOut);
  EXPECT_EQ(a.logins, 2);
  EXPECT_EQ(b.logins, 0);
  EXPECT_EQ(raw.connections, 0);
}

// Media 는 아무도 알리지 않은 주소라도 TLS 로만 붙는다 — 첫 바이트가 ClientHello
TEST_F(TlsTest, MediaIsTlsByDefault) {
  RawServer raw;
  media::MediaConnection c;
  QSignalSpy disc(&c, &media::MediaConnection::disconnected);
  c.connectTo(QStringLiteral("127.0.0.1"), raw.port(), {QStringLiteral("SECRET-TICKET"), QStringLiteral("SECRET-TOKEN")});
  ASSERT_TRUE(waitUntil([&] { return disc.count() >= 1; }, kWaitMs));
  EXPECT_TRUE(raw.startsWithClientHello());
  EXPECT_FALSE(raw.got.contains("SECRET"));
  EXPECT_FALSE(raw.got.contains("nvr-client"));
}

// 서버가 평문(tcp · http · 모르는 scheme) Media 를 알리면 거절한다 — media-endpoint 와 노드의 media 주소 모두
TEST_F(TlsTest, PlainMediaAddressIsRefused) {
  LoginServer rest(json::array({{{"id", "n1"}, {"url", "https://127.0.0.1:1"}, {"role", "active"}, {"media", "tcp://127.0.0.1:7602"}}}));
  TlsTrust::instance().trust(rest.tls.hostPort(), serverFingerprint());
  SessionManager session;
  session.login({rest.tls.url().toString()}, QStringLiteral("admin"), QString::fromLatin1(kSecret));
  ASSERT_TRUE(waitUntil([&] { return session.state() == SessionManager::State::Online; }, kWaitMs));
  const auto fetch = [&](const QString& url) {
    rest.media_url = url;
    std::optional<MediaEndpoint> ep;
    ApiError error;
    bool done = false;
    session.fetchMediaEndpoint(QStringLiteral("c1"), QStringLiteral("live"), 0, 0, [&](auto e, ApiError err) {
      ep = e;
      error = err;
      done = true;
    });
    EXPECT_TRUE(waitUntil([&] { return done; }, kWaitMs));
    EXPECT_NE(ep.has_value(), !error.code.isEmpty());
    return ep ? QStringLiteral("%1:%2").arg(ep->host).arg(ep->port) : error.code;
  };
  for (const char* scheme : {"tcp", "TCP", "http", "https", "ws", "rtsp"})
    EXPECT_EQ(fetch(QString::fromLatin1(scheme) + QStringLiteral("://127.0.0.1:7602")), QStringLiteral("media_plain")) << scheme;
  for (const char* scheme : {"tls", "TLS", "ssl", "tcps"})
    EXPECT_EQ(fetch(QString::fromLatin1(scheme) + QStringLiteral("://127.0.0.1:7601")), QStringLiteral("127.0.0.1:7601")) << scheme;
  EXPECT_EQ(fetch(QStringLiteral("127.0.0.1:7603")), QStringLiteral("127.0.0.1:7603"));  // scheme 없음 = TLS
  rest.media_status = 404;  // media-endpoint 를 모르는 서버 — 노드의 media 주소도 같은 기준
  EXPECT_EQ(fetch({}), QStringLiteral("media_plain"));
}
