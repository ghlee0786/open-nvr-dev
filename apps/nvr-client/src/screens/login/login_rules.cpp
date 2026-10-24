#include "screens/login/login_rules.h"

#include <QDateTime>
#include <QFile>
#include <QSettings>

#include "common/json_util.h"
#include "common/paths.h"

using nlohmann::json;

namespace nvr::client::screens::login {

namespace {

QString clientIni() { return appDataDir() + QStringLiteral("/client.ini"); }

const json* field(const json& body, const char* name) {
  if (body.is_object()) {
    auto e = body.find("error");
    if (e != body.end() && e->is_object() && e->contains(name)) return &(*e)[name];
    if (body.contains(name)) return &body[name];
  }
  return nullptr;
}

qint64 parseTimeUs(const json& v) {
  if (v.is_number()) return v.get<qint64>();
  if (v.is_string()) {
    const QDateTime t = QDateTime::fromString(qs(v.get<std::string>()), Qt::ISODateWithMs);
    if (t.isValid()) return t.toMSecsSinceEpoch() * 1000;
  }
  return 0;
}

QString takenPassword;

}  // namespace

LoginFailure classifyLoginFailure(int http_status, const json& body, const QString& message) {
  LoginFailure f;
  f.message = message;
  const json* code = field(body, "code");
  const QString c = code && code->is_string() ? qs(code->get<std::string>()) : QString();
  if (http_status == 423 || c == QLatin1String("locked")) {
    f.kind = LoginFailure::Kind::Locked;
    if (const json* u = field(body, "locked_until")) f.locked_until_us = parseTimeUs(*u);
    return f;
  }
  if (http_status == 401) {
    f.kind = LoginFailure::Kind::BadCredentials;
    if (const json* r = field(body, "remaining"); r && r->is_number_integer()) f.remaining = r->get<int>();
    return f;
  }
  f.kind = LoginFailure::Kind::Other;
  return f;
}

QString badCredentialsText(int remaining) {
  if (remaining < 0) return QStringLiteral("✕ 비밀번호가 맞지 않습니다");
  return QStringLiteral("✕ 비밀번호가 맞지 않습니다 (%1/%2)").arg(qMax(0, kMaxAttempts - remaining)).arg(kMaxAttempts);
}

QString remainingText(qint64 until_us, qint64 now_us) {
  const qint64 s = qMax<qint64>(0, (until_us - now_us + 999'999) / 1'000'000);  // 남은 초는 올림 — 0:00 은 풀린 뒤에만
  if (s >= 3600)
    return QStringLiteral("%1:%2:%3").arg(s / 3600).arg(s / 60 % 60, 2, 10, QLatin1Char('0')).arg(s % 60, 2, 10, QLatin1Char('0'));
  return QStringLiteral("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QLatin1Char('0'));
}

PasswordRules checkPasswordRules(const QString& password, const QString& confirm) {
  PasswordRules r;
  r.length = password.size() >= 9;
  bool letter = false, digit = false, special = false;
  for (const QChar ch : password) {
    if (ch.isLetter())
      letter = true;
    else if (ch.isDigit())
      digit = true;
    else if (!ch.isSpace())
      special = true;
  }
  r.kinds = letter && digit && special;
  r.match = !password.isEmpty() && password == confirm;
  return r;
}

QStringList recentServers() {
  return QSettings(clientIni(), QSettings::IniFormat).value(QStringLiteral("login/recent_servers")).toStringList();
}

void rememberServers(const QStringList& servers) {
  if (servers.isEmpty()) return;
  const QString entry = servers.join(QStringLiteral(", "));
  QStringList list = recentServers();
  list.removeAll(entry);
  list.prepend(entry);
  while (list.size() > kMaxRecent) list.removeLast();
  QSettings(clientIni(), QSettings::IniFormat).setValue(QStringLiteral("login/recent_servers"), list);
}

QList<KnownNode> knownNodes() {
  QList<KnownNode> out;
  QFile f(appDataDir() + QStringLiteral("/nodes.json"));
  if (!f.open(QIODevice::ReadOnly)) return out;
  const auto j = parseJson(f.readAll());
  if (!j || !j->is_object() || !(*j)["nodes"].is_array()) return out;
  for (const json& n : (*j)["nodes"])
    if (n.is_object())
      out.push_back({qs(n.value("id", std::string())), qs(n.value("url", std::string())), qs(n.value("role", std::string()))});
  return out;
}

LockMode lockMode() {
  const QString m = QSettings(clientIni(), QSettings::IniFormat).value(QStringLiteral("lock/mode")).toString();
  return m == QLatin1String("console") ? LockMode::Console : LockMode::Screen;
}

int idleLockMinutes() {
  bool ok = false;
  const int m = QSettings(clientIni(), QSettings::IniFormat).value(QStringLiteral("lock/idle_minutes"), 30).toInt(&ok);
  return ok && m > 0 ? m : 0;
}

void stashLoginPassword(const QString& password) { takenPassword = password; }

QString takeLoginPassword() {
  QString out = takenPassword;
  takenPassword.fill(QChar(0));
  takenPassword.clear();
  return out;
}

}  // namespace nvr::client::screens::login
