#include "support/test_tls.h"

#include <QFile>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QTemporaryDir>
#include <gtest/gtest.h>
#include <nvrtls/test_pki.h>

#include "net/tls_trust.h"

namespace nvr::client::test {

namespace {

const QSslConfiguration& serverConfiguration() {
  static const QSslConfiguration config = [] {
    QTemporaryDir dir;
    const auto pki = nvr::tls::testing::makePki(dir.path().toStdWString());
    QFile key(QString::fromStdWString(pki.server.key.wstring()));
    EXPECT_TRUE(key.open(QIODevice::ReadOnly));
    QSslConfiguration c = QSslConfiguration::defaultConfiguration();
    c.setLocalCertificateChain(QSslCertificate::fromPath(QString::fromStdWString(pki.server.cert.wstring())));
    c.setPrivateKey(QSslKey(&key, QSsl::Ec));
    c.setPeerVerifyMode(QSslSocket::VerifyNone);
    EXPECT_FALSE(c.localCertificate().isNull());
    EXPECT_FALSE(c.privateKey().isNull());
    return c;
  }();
  return config;
}

}  // namespace

void TlsTcpServer::incomingConnection(qintptr descriptor) {
  if (plain_) return QTcpServer::incomingConnection(descriptor);
  auto* s = new QSslSocket(this);
  s->setSslConfiguration(serverConfiguration());
  if (!s->setSocketDescriptor(descriptor)) {
    delete s;
    return;
  }
  s->startServerEncryption();
  addPendingConnection(s);
}

void trustTestServers() {
  net::TlsTrust::instance().setPinnedFingerprint(net::TlsTrust::fingerprintOf(serverConfiguration().localCertificate()));
}

}  // namespace nvr::client::test
