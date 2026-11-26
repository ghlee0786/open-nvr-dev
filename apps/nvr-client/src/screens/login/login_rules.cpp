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
  if (code == QLatin1String("tls_expired")) {
    f.kind = LoginFailure::Kind::Expired;  // 무시 · 새로 고정할 수 없다(결정 M)
  } else if (code == QLatin1String("tls_mismatch") || code == QLatin1String("tls_untrusted")) {
    f.kind = LoginFailure::Kind::Fingerprint;
  } else if (code == QLatin1String("account_locked") || code == QLatin1String("locked") || http_status == 423) {
    f.kind = LoginFailure::Kind::Locked;
    for (const char* name : {"locked_until_us", "locked_until"})
      if (const json* u = detail(body, name); u && u->is_number_integer()) f.locked_until_us = u->get<qint64>();
  } else if (code == QLatin1String("login_failed")) {
    f.kind = LoginFailure::Kind::LoginFailed;  // V2 · R8.7 — 사유(계정 · 비밀번호 · 잠김 · IP)를 모른다
  } else if (code == QLatin1String("invalid_credentials") || code == QLatin1String("bad_credentials") ||
             http_status == 401) {
    f.kind = LoginFailure::Kind::BadCredentials;
    if (const json* r = detail(body, "remaining"); r && r->is_number_integer()) f.remaining = r->get<int>();
  } else if (http_status == 0 && (code == QLatin1String("network") || code == QLatin1String("timeout"))) {
    f.kind = LoginFailure::Kind::Unreachable;
  } else {
    f.kind = LoginFailure::Kind::Other;
  }
  return f;
}

QString badCredentialsText(int remaining) {
  if (remaining < 0) return QStringLiteral("✕ 비밀번호가 맞지 않습니다");
  return QStringLiteral("✕ 비밀번호가 맞지 않습니다 (%1/%2)").arg(qMax(0, kMaxAttempts - remaining)).arg(kMaxAttempts);
}

QString loginFailedText() {
  return QStringLiteral("✕ 로그인할 수 없습니다. 입력을 확인하거나 관리자에게 문의하세요(여러 번 틀리면 계정이 잠길 수 있습니다)");
}

QString remainingText(qint64 until_us, qint64 now_us) {
  const qint64 s = qMax<qint64>(0, (until_us - now_us + 999'999) / 1'000'000);  // 남은 초는 올림 — 0:00 은 풀린 뒤에만
  if (s >= 3600)
    return QStringLiteral("%1:%2:%3").arg(s / 3600).arg(s / 60 % 60, 2, 10, QLatin1Char('0')).arg(s % 60, 2, 10, QLatin1Char('0'));
  return QStringLiteral("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QLatin1Char('0'));
}

namespace {

bool sequential3(QChar a, QChar b, QChar c) {
  const char16_t x = a.toLower().unicode(), y = b.toLower().unicode(), z = c.toLower().unicode();
  const auto digit = [](char16_t ch) { return ch >= u'0' && ch <= u'9'; };
  const auto alpha = [](char16_t ch) { return ch >= u'a' && ch <= u'z'; };
  const bool same_kind = (digit(x) && digit(y) && digit(z)) || (alpha(x) && alpha(y) && alpha(z));
  if (same_kind && ((y == x + 1 && z == y + 1) || (y + 1 == x && z + 1 == y))) return true;
  // 키보드 가로 줄(정방향 · 역방향)
  const QChar fwd_chars[] = {QChar(x), QChar(y), QChar(z)}, back_chars[] = {QChar(z), QChar(y), QChar(x)};
  const QString fwd(fwd_chars, 3), back(back_chars, 3);
  for (const char* row : {"1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm"}) {
    const QString r = QString::fromLatin1(row);
    if (r.contains(fwd) || r.contains(back)) return true;
  }
  return false;
}

}  // namespace

QStringList passwordViolations(const QString& password, const QString& username) {
  const QList<uint> cp = password.toUcs4();
  bool upper = false, lower = false, digit = false, special = false;
  for (uint c : cp) {
    if (c >= 'A' && c <= 'Z')
      upper = true;
    else if (c >= 'a' && c <= 'z')
      lower = true;
    else if (c >= '0' && c <= '9')
      digit = true;
    else if (c > 0x20 && c < 0x7f)
      special = true;
  }
  QStringList v;
  if (cp.size() < 9 || cp.size() > 64) v << QStringLiteral("length");
  if (!upper) v << QStringLiteral("upper");
  if (!lower) v << QStringLiteral("lower");
  if (!digit) v << QStringLiteral("digit");
  if (!special) v << QStringLiteral("special");
  if (username.size() >= 3 && password.contains(username, Qt::CaseInsensitive)) v << QStringLiteral("user_id");
  bool repeat = false, sequence = false;
  for (qsizetype i = 0; i + 2 < password.size(); ++i) {
    repeat = repeat || (password[i] == password[i + 1] && password[i] == password[i + 2]);
    sequence = sequence || sequential3(password[i], password[i + 1], password[i + 2]);
  }
  if (repeat) v << QStringLiteral("repeat");
  if (sequence) v << QStringLiteral("sequence");
  return v;
}

QString violationText(const QString& code) {
  if (code == QLatin1String("length")) return QStringLiteral("9자 이상");
  if (code == QLatin1String("too_long")) return QStringLiteral("64자 이하");
  if (code == QLatin1String("upper") || code == QLatin1String("lower") || code == QLatin1String("digit") ||
      code == QLatin1String("special") || code == QLatin1String("kinds"))
    return QStringLiteral("대문자 · 소문자 · 숫자 · 특수문자 각 1개 이상");
  if (code == QLatin1String("user_id")) return QStringLiteral("사용자 ID 를 넣을 수 없음");
  if (code == QLatin1String("repeat")) return QStringLiteral("같은 글자 3번 연속 안 됨");
  if (code == QLatin1String("sequence")) return QStringLiteral("연속 글자 3자 안 됨(abc · 321 · qwe)");
  if (code == QLatin1String("reuse")) return QStringLiteral("최근 3개 비밀번호는 다시 쓸 수 없음");
  return code;
}

QString changeNote(bool temporary, qint64 changed_us, qint64 now_us) {
  if (temporary) return QStringLiteral("임시 비밀번호 · 바꿔야 들어갈 수 있습니다");
  if (changed_us <= 0 || changed_us > now_us) return QStringLiteral("마지막 변경 90일 넘음");
  constexpr qint64 kDayUs = 24LL * 3600 * 1'000'000;
  return QStringLiteral("마지막 변경 %1일 전").arg((now_us - changed_us) / kDayUs);
}

QStringList violationsOf(const json& body) {
  QStringList out;
  if (const json* v = detail(body, "violations"); v && v->is_array())
    for (const json& c : *v)
      if (c.is_string()) out << qs(c.get<std::string>());
  return out;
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
