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
#include <QTemporaryDir>
#include <gtest/gtest.h>
#include <nvrtls/test_pki.h>

#include "common/paths.h"
#include "media/media_connection.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "net/tls_trust.h"
#include "nvrcore/edition.h"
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

// 연결마다 받은 바이트를 on_read 로 넘기는 TLS 서버 — 127.0.0.1 의 빈 포트(0)에서 듣는다.
class TlsServer {
 public:
  using OnRead = std::function<void(QSslSocket*)>;
  explicit TlsServer(OnRead on_read) {
    QSslConfiguration c = QSslConfiguration::defaultConfiguration();
    c.setLocalCertificateChain(QSslCertificate::fromPath(dataPath("server.pem")));
    QFile key(dataPath("server.key"));
    EXPECT_TRUE(key.open(QIODevice::ReadOnly));
    c.setPrivateKey(QSslKey(&key, QSsl::Ec));
    c.setPeerVerifyMode(QSslSocket::VerifyNone);
    server_.setSslConfiguration(c);
    QObject::connect(&server_, &QSslServer::pendingConnectionAvailable, &server_, [this, on_read] {
      while (auto* s = qobject_cast<QSslSocket*>(server_.nextPendingConnection())) {
        QObject::connect(s, &QSslSocket::readyRead, s, [s, on_read] { on_read(s); });
        QObject::connect(s, &QSslSocket::disconnected, s, &QObject::deleteLater);
      }
    });
    EXPECT_TRUE(server_.listen(QHostAddress::LocalHost, 0));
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
  TlsTrust::instance().setMediaTls(QStringLiteral("127.0.0.1"), srv.port(), true);
  media::MediaConnection c;
  QSignalSpy ready(&c, &media::MediaConnection::ready);
  c.connectTo(QStringLiteral("127.0.0.1"), srv.port(), {QString(), QStringLiteral("tok")});
  ASSERT_TRUE(waitUntil([&] { return ready.count() == 1; }, kWaitMs));
  EXPECT_EQ(ready.at(0).at(0).toString(), QStringLiteral("tls-session"));
}

TEST_F(TlsTest, MediaRejectsWrongFingerprint) {
  TlsServer srv(answerHello);
  TlsTrust::instance().setPinnedFingerprint(kWrongFingerprint);
  TlsTrust::instance().setMediaTls(QStringLiteral("127.0.0.1"), srv.port(), true);
  media::MediaConnection c;
  QSignalSpy ready(&c, &media::MediaConnection::ready);
  QSignalSpy disc(&c, &media::MediaConnection::disconnected);
  c.connectTo(QStringLiteral("127.0.0.1"), srv.port(), {QString(), QStringLiteral("tok")});
  ASSERT_TRUE(waitUntil([&] { return disc.count() >= 1; }, kWaitMs));
  EXPECT_EQ(ready.count(), 0);
  EXPECT_TRUE(disc.at(0).at(0).toString().contains(QStringLiteral("인증서"))) << disc.at(0).at(0).toString().toStdString();
}

// tls:// 로 알렸지만 Media 리스너는 평문인 서버(서버 보안 2차의 지금 판) — 개발 판은 인증서를 받기 전에 끊기면
// 평문으로 한 번 다시 붙고, 그 사이 넣은 OPEN 도 잃지 않는다. 설치판은 평문으로 내려가지 않는다.
TEST_F(TlsTest, MediaFallsBackToPlainOnlyInDevWhenServerDoesNotSpeakTls) {
  test::FakeMediaServer plain;
  ASSERT_TRUE(plain.listen());
  plain.setAllowedTokens({QStringLiteral("tok")});
  TlsTrust::instance().setMediaTls(QStringLiteral("127.0.0.1"), plain.port(), true);
  media::MediaConnection c;
  QSignalSpy ready(&c, &media::MediaConnection::ready);
  QSignalSpy disc(&c, &media::MediaConnection::disconnected);
  c.connectTo(QStringLiteral("127.0.0.1"), plain.port(), {QString(), QStringLiteral("tok")});
  c.openLive(QStringLiteral("cam1"));
  if (nvr::Edition::current().isDev()) {
    ASSERT_TRUE(waitUntil([&] { return ready.count() == 1; }, kWaitMs)) << "끊김 " << disc.count();
    EXPECT_FALSE(TlsTrust::instance().mediaTls(QStringLiteral("127.0.0.1"), plain.port()));
    EXPECT_TRUE(waitUntil([&] { return !plain.receivedOf(proto::MsgType::OpenLive).empty(); }, kWaitMs));
  } else {
    ASSERT_TRUE(waitUntil([&] { return disc.count() >= 1; }, kWaitMs));
    EXPECT_EQ(ready.count(), 0);
  }
}

// media-endpoint 주소의 scheme 이 TLS 여부를 정한다(없으면 REST 를 따른다).
TEST_F(TlsTest, MediaEndpointSchemeDecidesTls) {
  FakeHttpServer http;
  ASSERT_TRUE(http.listen());
  QString media_url;
  http.route("POST", "/api/v1/auth/login", [](const auto&) {
    return FakeHttpServer::Response::json(200, {{"token", "tok"}, {"user", {{"id", "u1"}, {"username", "admin"}}}});
  });
  http.route("GET", "/api/v1/events/stream", [](const auto&) { return FakeHttpServer::Response::sseStream(); });
  http.route("GET", "/api/v1/cameras/c1/media-endpoint", [&](const auto&) {
    return FakeHttpServer::Response::json(200, {{"endpoints", {{{"url", media_url.toStdString()}}}}, {"ticket", "t"}});
  });
  SessionManager s;
  s.login({http.url().toString()}, QStringLiteral("admin"), QStringLiteral("pw"));
  ASSERT_TRUE(waitUntil([&] { return s.state() == SessionManager::State::Online; }, kWaitMs));

  auto fetch = [&](const QString& url) {
    media_url = url;
    std::optional<MediaEndpoint> ep;
    bool done = false;
    s.fetchMediaEndpoint(QStringLiteral("c1"), QStringLiteral("live"), 0, 0, [&](auto e, auto) {
      ep = e;
      done = true;
    });
    EXPECT_TRUE(waitUntil([&] { return done; }, kWaitMs));
    return ep;
  };
  auto ep = fetch(QStringLiteral("tls://127.0.0.1:7601"));
  ASSERT_TRUE(ep);
  EXPECT_TRUE(TlsTrust::instance().mediaTls(ep->host, ep->port));
  ep = fetch(QStringLiteral("tcp://127.0.0.1:7602"));
  ASSERT_TRUE(ep);
  EXPECT_FALSE(TlsTrust::instance().mediaTls(ep->host, ep->port));
  ep = fetch(QStringLiteral("127.0.0.1:7603"));  // scheme 없음 + http 서버 → 평문
  ASSERT_TRUE(ep);
  EXPECT_FALSE(TlsTrust::instance().mediaTls(ep->host, ep->port));
}
