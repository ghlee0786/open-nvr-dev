// P2-3 · PRD R22.3 「클라이언트 로컬 데이터」 — 세션 토큰 · resume_secret · 미디어 티켓은 메모리만, 비밀번호는 저장하지 않는다.
// 로그인 → 화면 잠금 · 해제(비밀번호 다시 입력) → 레이아웃 저장 → 로그아웃 → 앱 종료 뒤, 이 PC 에 남는 곳 전부
// (클라이언트 데이터 폴더 전체 · Qt 표준 폴더 · 레지스트리 HKCU\Software\<조직>)를 훑어 비밀 문자열이 0 인지 본다.
// 비밀은 시험마다 무작위라 다른 기록과 우연히 겹치지 않는다. UTF-8 · UTF-16LE · Base64 · 16진 모양을 모두 찾는다.
#include <QApplication>
#include <QDirIterator>
#include <QFile>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>
#include <gtest/gtest.h>

#include "app/app_controller.h"
#include "common/json_util.h"
#include "common/paths.h"
#include "layout/layout_model.h"
#include "net/session_manager.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/main_window.h"

using namespace nvr::client;
using nlohmann::json;
using test::FakeHttpServer;
using test::waitFor;
using Response = FakeHttpServer::Response;
using State = net::SessionManager::State;

namespace {

constexpr int kWaitMs = 30000;

QString secret(const char* kind) {
  return QStringLiteral("%1-%2").arg(QLatin1StringView(kind), QUuid::createUuid().toString(QUuid::Id128));
}

// 한 비밀의 여러 모양(그대로 · UTF-16LE · Base64 · 16진)
QList<QByteArray> shapes(const QString& s) {
  const QByteArray u8 = s.toUtf8();
  QByteArray u16(reinterpret_cast<const char*>(s.utf16()), s.size() * 2);
  return {u8, u16, u8.toBase64(QByteArray::OmitTrailingEquals), u8.toHex()};
}

// root 아래 모든 파일에서 needle 들을 찾는다 — 찾은 "파일: 비밀 종류" 목록
QStringList scanDir(const QString& root, const QMap<QString, QString>& secrets) {
  QStringList hits;
  if (root.isEmpty() || !QFileInfo(root).isDir()) return hits;
  QDirIterator it(root, QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
  while (it.hasNext()) {
    const QString path = it.next();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) continue;
    const QByteArray bytes = f.readAll();
    for (auto s = secrets.begin(); s != secrets.end(); ++s)
      for (const QByteArray& needle : shapes(s.value()))
        if (bytes.contains(needle)) hits << path + QStringLiteral(": ") + s.key();
  }
  return hits;
}

// 레지스트리(Windows) · 그 밖의 플랫폼은 Qt 기본 설정 파일 — 조직 아래 전부
QStringList scanNativeSettings(const QMap<QString, QString>& secrets) {
  QStringList hits;
  QSettings native(QSettings::NativeFormat, QSettings::UserScope, QCoreApplication::organizationName());
  for (const QString& key : native.allKeys()) {
    const QByteArray v = key.toUtf8() + '=' + native.value(key).toString().toUtf8();
    for (auto s = secrets.begin(); s != secrets.end(); ++s)
      if (v.contains(s.value().toUtf8())) hits << QStringLiteral("설정 ") + key + QStringLiteral(": ") + s.key();
  }
  return hits;
}

}  // namespace

TEST(LocalSecrets, NothingSecretIsLeftOnThisPc) {
  const QString data_dir = test::tempDataDir();
  const QMap<QString, QString> secrets = {{QStringLiteral("password"), secret("pw")},
                                          {QStringLiteral("token"), secret("tok")},
                                          {QStringLiteral("resume_secret"), secret("rs")},
                                          {QStringLiteral("ticket"), secret("tk")}};
  const QString password = secrets[QStringLiteral("password")];

  FakeHttpServer http;
  ASSERT_TRUE(http.listen());
  json store = json::parse(R"({"version": 1, "live": {"active_tab": "t1", "tabs": [{"id": "t1", "name": "정문",
                               "grid": {"rows": 1, "cols": 1, "cells": [{"r":0,"c":0,"camera":"cam1"}]}}]}})");
  int unlocks = 0;
  http.route("POST", "/api/v1/auth/login", [&](const FakeHttpServer::Request& r) {
    if (r.json().value("password", "") != ss(password)) return Response::error(401, "unauthorized", QStringLiteral("틀림"));
    return Response::json(200, {{"token", ss(secrets[QStringLiteral("token")])},
                                {"resume_secret", ss(secrets[QStringLiteral("resume_secret")])},
                                {"user", {{"id", "u1"}, {"username", "admin"}}},
                                {"permissions", json::array()},
                                {"cluster", {{"nodes", json::array({{{"id", "A"}, {"url", ss(http.url().toString())},
                                                                     {"media", ""}, {"role", "active"}}})}}}});
  });
  http.route("POST", "/api/v1/auth/unlock", [&](const FakeHttpServer::Request& r) {
    ++unlocks;
    if (r.json().value("password", "") != ss(password)) return Response::error(401, "unauthorized", QStringLiteral("틀림"));
    return Response::json(200, json::object());
  });
  http.route("POST", "/api/v1/auth/logout", [](const auto&) { return Response::json(200, json::object()); });
  http.route("POST", "/api/v1/auth/activity", [](const auto&) { return Response::json(200, json::object()); });
  http.route("GET", "/api/v1/events/stream", [](const auto&) { return Response::sseStream(); });
  http.route("GET", "/api/v1/cameras", [](const auto&) { return Response::json(200, json::array({{{"id", "cam1"}, {"name", "정문"}}})); });
  http.route("GET", "/api/v1/cameras/", [&](const FakeHttpServer::Request&) {
    return Response::json(200, {{"endpoints", json::array()}, {"ticket", ss(secrets[QStringLiteral("ticket")])}});
  }, true);
  http.route("GET", "/api/v1/me/layout", [&](const auto&) { return Response::json(200, store); });
  http.route("PUT", "/api/v1/me/layout", [&](const FakeHttpServer::Request& r) {
    store = r.json();
    store["version"] = store.value("version", int64_t{1}) + 1;
    return Response::json(200, store);
  });

  {
    app::AppController app(app::AppController::Options{});
    app.start({http.url().toString()}, QStringLiteral("admin"), password);
    ASSERT_TRUE(waitFor([&] { return app.session()->state() == State::Online && app.screensInstalled(); }, kWaitMs));

    // 화면 잠금 → 비밀번호를 다시 넣어 해제
    app.screenHost()->invoke(QStringLiteral("session.lock"));
    ASSERT_TRUE(waitFor([&] { return app.locked(); }, kWaitMs));
    auto* field = app.window()->findChild<QLineEdit*>(QStringLiteral("S0-06-password"));
    auto* unlock = app.window()->findChild<QPushButton*>(QStringLiteral("S0-06-unlock"));
    ASSERT_NE(field, nullptr);
    ASSERT_NE(unlock, nullptr);
    field->setText(password);
    unlock->click();
    ASSERT_TRUE(waitFor([&] { return unlocks == 1 && !app.locked(); }, kWaitMs));

    // 레이아웃을 바꿔 캐시 · 서버 저장을 거치게
    app.model()->addTab(QStringLiteral("주차장"));
    // 레이아웃 판 번호는 보지 않는다 — 서버 저장(PUT)을 거쳤는지만
    ASSERT_TRUE(waitFor([&] { return !http.requests("PUT", QStringLiteral("/api/v1/me/layout")).isEmpty(); }, kWaitMs)) << [&] {
      std::string seen;  // 실패하면 서버가 받은 요청을 보인다
      for (const auto& r : http.requests()) seen += r.method.toStdString() + " " + r.path.toStdString() + "\n";
      return seen + store.dump().substr(0, 400);
    }();

    app.session()->logout();
    ASSERT_TRUE(waitFor([&] { return app.session()->state() == State::LoggedOut; }, kWaitMs));
  }  // 앱 종료
  QCoreApplication::processEvents();

  QStringList hits = scanDir(data_dir, secrets);
  ASSERT_FALSE(QDir(data_dir).isEmpty()) << "데이터 폴더가 비었다 — 훑을 것이 없으면 시험이 아무것도 재지 않는다";
  for (const auto loc : {QStandardPaths::AppLocalDataLocation, QStandardPaths::AppDataLocation, QStandardPaths::CacheLocation,
                         QStandardPaths::AppConfigLocation})
    hits << scanDir(QStandardPaths::writableLocation(loc), secrets);
  hits << scanNativeSettings(secrets);
  EXPECT_TRUE(hits.isEmpty()) << hits.join(QLatin1Char('\n')).toStdString();
}
