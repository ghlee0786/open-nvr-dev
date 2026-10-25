#include "screens/login/login_rules.h"

#include <QFile>
#include <QSettings>

#include "common/json_util.h"
#include "common/paths.h"

using nlohmann::json;

namespace nvr::client::screens::login {

namespace {

QString clientIni() { return appDataDir() + QStringLiteral("/client.ini"); }

// 서버 오류 형식 {"error":{"code","message","details":{…}}} 의 details 필드(맨 위 · error 바로 아래도 읽는다)
const json* detail(const json& body, const char* name) {
  if (!body.is_object()) return nullptr;
  if (auto e = body.find("error"); e != body.end() && e->is_object()) {
    if (auto d = e->find("details"); d != e->end() && d->is_object() && d->contains(name)) return &(*d)[name];
    if (e->contains(name)) return &(*e)[name];
  }
  return body.contains(name) ? &body[name] : nullptr;
}

}  // namespace

LoginFailure classifyFailure(int http_status, const QString& code, const QString& message, const json& body) {
  LoginFailure f;
  f.message = message;
  if (code == QLatin1String("tls_mismatch") || code == QLatin1String("tls_untrusted")) {
    f.kind = LoginFailure::Kind::Fingerprint;
  } else if (code == QLatin1String("account_locked") || code == QLatin1String("locked") || http_status == 423) {
    f.kind = LoginFailure::Kind::Locked;
    for (const char* name : {"locked_until_us", "locked_until"})
      if (const json* u = detail(body, name); u && u->is_number_integer()) f.locked_until_us = u->get<qint64>();
  } else if (code == QLatin1String("invalid_credentials") || code == QLatin1String("bad_credentials") ||
             http_status == 401) {
    f.kind = LoginFailure::Kind::BadCredentials;
    if (const json* r = detail(body, "remaining"); r && r->is_number_integer()) f.remaining = r->get<int>();
  } else {
    f.kind = LoginFailure::Kind::Other;
  }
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
  if (!j || !j->is_object() || !j->contains("nodes") || !(*j)["nodes"].is_array()) return out;
  for (const json& n : (*j)["nodes"])
    if (n.is_object())
      out.push_back({qs(n.value("id", std::string())), qs(n.value("url", std::string())), qs(n.value("role", std::string()))});
  return out;
}

std::optional<int> idleLockMinutesOverride() {
  const QVariant v = QSettings(clientIni(), QSettings::IniFormat).value(QStringLiteral("lock/idle_minutes"));
  bool ok = false;
  const int m = v.toInt(&ok);
  if (!v.isValid() || !ok) return std::nullopt;
  return qMax(0, m);
}

}  // namespace nvr::client::screens::login
