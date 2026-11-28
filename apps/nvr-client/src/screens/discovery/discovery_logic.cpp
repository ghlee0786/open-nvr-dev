#include "screens/discovery/discovery_logic.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include <functional>

#include <QDateTime>
#include <QHostAddress>
#include <QLocale>
#include <QUrl>

#include "common/json_util.h"

namespace nvr::client::screens::discovery {

using nlohmann::json;

namespace {

QString str(const json& j, const char* key) {
  if (!j.is_object()) return {};
  auto it = j.find(key);
  return it != j.end() && it->is_string() ? qs(it->get<std::string>()) : QString();
}

int num(const json& j, const char* key, int fallback = 0) {
  if (!j.is_object()) return fallback;
  auto it = j.find(key);
  return it != j.end() && it->is_number() ? it->get<int>() : fallback;
}

QStringList strings(const json& j) {
  QStringList out;
  if (j.is_array())
    for (const auto& v : j)
      if (v.is_string()) out << qs(v.get<std::string>());
  return out;
}

const json& at(const json& j, std::initializer_list<const char*> path) {
  static const json kNull;
  const json* cur = &j;
  for (const char* k : path) {
    if (!cur->is_object() || !cur->contains(k)) return kNull;
    cur = &(*cur)[k];
  }
  return *cur;
}

bool boolField(const json& j, const char* key) {
  if (!j.is_object()) return false;
  auto it = j.find(key);
  return it != j.end() && it->is_boolean() && it->get<bool>();
}

// 초를 사람이 읽게: 정수면 "3초", 아니면 "1.3초"
QString secText(double sec) {
  const double r = std::round(sec);
  if (std::abs(sec - r) < 0.05) return QStringLiteral("%1초").arg(static_cast<qint64>(r));
  return QStringLiteral("%1초").arg(sec, 0, 'f', 1);
}

// onvif://www.onvif.org/<kind>/<값> 들 중 name · location → "name/… · location/…", 그리고 name · location 값
QString readableScopes(const QStringList& scopes, QString* name, QString* location = nullptr) {
  QStringList out;
  for (const QString& s : scopes) {
    const QString base = QStringLiteral("onvif://www.onvif.org/");
    if (!s.startsWith(base)) continue;
    const QString rest = s.mid(base.size());
    const QString kind = rest.section(QLatin1Char('/'), 0, 0);
    if (kind != QLatin1String("name") && kind != QLatin1String("location")) continue;
    const QString value = QUrl::fromPercentEncoding(rest.section(QLatin1Char('/'), 1).toUtf8());
    if (kind == QLatin1String("name") && name && name->isEmpty()) *name = value;
    if (kind == QLatin1String("location") && location && location->isEmpty()) *location = value;
    out << kind + QLatin1Char('/') + value;
  }
  return out.join(QStringLiteral(" · "));
}

const json& steps(const json& probe) { return at(probe, {"steps"}); }

QString stepStatus(const json& probe, int index) {
  const json& s = steps(probe);
  return s.is_array() && index < static_cast<int>(s.size()) ? str(s[index], "status") : QString();
}

// 오차를 사람이 읽게: 1분이 넘으면 분, 아니면 0.1초
QString offsetText(qint64 ms) {
  const QString sign = ms < 0 ? QStringLiteral("−") : QStringLiteral("+");
  const qint64 a = std::llabs(ms);
  if (a >= 60'000) return sign + QStringLiteral("%1분").arg(a / 60'000);
  return sign + QStringLiteral("%1초").arg(a / 1000.0, 0, 'f', 1);
}

QString findCameraName(const json& cameras, const QString& id) {
  if (cameras.is_array())
    for (const auto& c : cameras)
      if (str(c, "id") == id) return str(c, "name");
  return {};
}

}  // namespace

QString hostPort(const Found& f) { return QStringLiteral("%1:%2").arg(f.host).arg(f.port); }

bool selectable(const Found& f) { return f.kind != NoteKind::Registered && f.kind != NoteKind::Bad; }

std::vector<Found> parseScan(const json& body) {
  std::vector<Found> out;
  const json& devices = at(body, {"devices"});
  if (!devices.is_array()) return out;
  for (const auto& d : devices) {
    Found f;
    f.host = str(d, "ip");
    f.endpoint_ref = str(d, "endpoint_ref");
    // 카메라가 알린 주소 중 응답한 IP 와 같은 것을 먼저 — 다른 망 주소를 함께 알리는 카메라가 있다
    const QStringList xaddrs = strings(at(d, {"xaddrs"}));
    for (const QString& x : xaddrs) {
      const QUrl u(x);
      if (!u.isValid() || !u.scheme().startsWith(QLatin1String("http"))) continue;
      if (f.onvif_url.isEmpty() || u.host() == f.host) {
        f.onvif_url = x;
        f.port = u.port(80);
        if (u.host() == f.host) break;
      }
    }
    f.model = str(d, "hardware");
    // 서버가 장치 정보까지 실어 주면(제조사 · MAC) 쓴다 — WS-Discovery 만으로는 비어 있다
    f.vendor = str(d, "vendor");
    if (f.vendor.isEmpty()) f.vendor = str(d, "manufacturer");
    f.mac = str(d, "mac").toUpper();
    f.profiles = strings(at(d, {"profiles"}));
    f.scopes = readableScopes(strings(at(d, {"scopes"})), &f.name, &f.location);
    if (f.name.isEmpty()) f.name = str(d, "name");
    f.camera_id = str(d, "camera_id");
    f.default_password = boolField(d, "default_password");
    f.xaddrs_rejected = strings(at(d, {"xaddrs_rejected"}));
    f.key = f.endpoint_ref.isEmpty() ? hostPort(f) : f.endpoint_ref;
    // 알린 주소를 서버가 모두 뺐으면(응답 IP 와 다름) 응답 IP:80 으로 만들어 조사하지 않는다 — 「응답 없음」 으로 원인이 숨는다
    if (f.onvif_url.isEmpty() && f.xaddrs_rejected.isEmpty())
      f.onvif_url = QStringLiteral("http://%1/onvif/device_service").arg(hostPort(f));
    out.push_back(std::move(f));
  }
  return out;
}

bool reached(const json& probe) {
  const json& s = steps(probe);
  if (!s.is_array()) return false;
  for (const auto& step : s) {
    if (str(step, "status") == QLatin1String("ok")) return true;
    // SOAP 오류 글자는 HTTP 응답을 받았으면 "HTTP <코드>" 로 시작한다 — 연결 실패 · 시간 초과는 그렇지 않다
    if (str(step, "error").startsWith(QLatin1String("HTTP "))) return true;
  }
  return false;
}

Found fromProbe(const QString& host, int port, const json& probe) {
  Found f;
  f.host = host;
  f.port = port;
  f.probe = probe;
  f.onvif_url = str(at(probe, {"services"}), "device");
  if (f.onvif_url.isEmpty()) f.onvif_url = QStringLiteral("http://%1/onvif/device_service").arg(hostPort(f));
  f.vendor = str(probe, "vendor");
  f.model = str(probe, "model");
  f.mac = str(probe, "mac").toUpper();
  f.profiles = strings(at(probe, {"onvif_profiles"}));
  f.scopes = readableScopes(strings(at(probe, {"capabilities", "device", "scopes"})), &f.name, &f.location);
  f.default_password = boolField(probe, "default_password");
  f.key = hostPort(f);
  return f;
}

void markRegistered(std::vector<Found>& rows, const json& cameras) {
  if (!cameras.is_array()) return;
  auto same = [](const Found& f, const json& c) {
    const QString ep = str(c, "endpoint_ref");
    return (!f.endpoint_ref.isEmpty() && ep == f.endpoint_ref) ||
           (str(c, "host") == f.host && num(c, "http_port", 80) == f.port);
  };
  for (Found& f : rows) {
    // 서버 검색이 붙여 주는 camera_id 는 IP 만 보고 정해, 한 IP 에 포트만 다른 카메라가 여럿이면 모두 같은 카메라가 된다
    // — 목록에 그 카메라가 있으면 EPR · host:port 로 다시 맞춰 본다(목록을 못 받았으면 서버 값을 그대로 쓴다)
    if (!f.camera_id.isEmpty()) {
      const auto it = std::find_if(cameras.begin(), cameras.end(), [&](const json& c) { return str(c, "id") == f.camera_id; });
      if (it == cameras.end() || same(f, *it)) continue;
      f.camera_id.clear();
    }
    for (const auto& c : cameras) {
      if (same(f, c)) {
        f.camera_id = str(c, "id");
        break;
      }
    }
  }
}

void noteFor(Found& f, const json& cameras) {
  auto set = [&f](NoteKind k, const QString& text) {
    f.kind = k;
    f.note = text;
  };
  if (!f.camera_id.isEmpty()) {
    const QString name = findCameraName(cameras, f.camera_id);
    return set(NoteKind::Registered, name.isEmpty() ? QStringLiteral("등록됨") : QStringLiteral("등록됨 · ") + name);
  }
  if (f.onvif_url.isEmpty() && !f.xaddrs_rejected.isEmpty()) {
    const QUrl u(f.xaddrs_rejected.front());
    return set(NoteKind::Bad, QStringLiteral("✕ 주소 불일치 · 알린 주소 %1").arg(u.host().isEmpty() ? f.xaddrs_rejected.front() : u.host()));
  }
  if (!f.probe.is_null()) {
    if (!reached(f.probe)) return set(NoteKind::Bad, QStringLiteral("✕ 응답 없음"));
    if (authFailed(f.probe)) return set(NoteKind::Warn, QStringLiteral("⚠ 계정 확인 필요"));
    if (authLocked(f.probe)) return set(NoteKind::Warn, QStringLiteral("⚠ 카메라 잠김"));
  }
  if (f.default_password) return set(NoteKind::Warn, QStringLiteral("⚠ 기본 비밀번호 의심"));
  if (!f.probe.is_null()) {
    const json& off = at(f.probe, {"time_offset_ms"});
    if (off.is_number() && std::llabs(off.get<qint64>()) > kTimeWarnMs)
      return set(NoteKind::Warn, QStringLiteral("⚠ 시각 ") + offsetText(off.get<qint64>()));
    const json& sources = at(f.probe, {"capabilities", "io", "video_sources"});
    if (sources.is_array() && sources.size() > 1)
      return set(NoteKind::Info, QStringLiteral("멀티 센서 → %1대").arg(sources.size()));
  }
  if (f.profiles == QStringList{QStringLiteral("S")}) return set(NoteKind::Info, QStringLiteral("Profile S 만"));
  set(NoteKind::New, QStringLiteral("신규"));
}

void mergeFound(std::vector<Found>& rows, Found f) {
  for (Found& r : rows)
    if (r.key == f.key || (r.host == f.host && r.port == f.port)) {
      // 자동 검색이 준 EPR · 등록 여부는 직접 조사한 줄에도 남긴다(같은 카메라로 알아보는 열쇠)
      if (f.endpoint_ref.isEmpty()) f.endpoint_ref = r.endpoint_ref;
      if (f.camera_id.isEmpty()) f.camera_id = r.camera_id;
      if (f.scopes.isEmpty()) f.scopes = r.scopes;
      if (f.name.isEmpty()) f.name = r.name;
      if (f.location.isEmpty()) f.location = r.location;
      f.default_password = f.default_password || r.default_password;
      // 다시 검색해도 직접 조사한 결과(제조사 · MAC · 조사)는 남긴다
      if (f.probe.is_null()) f.probe = r.probe;
      if (f.vendor.isEmpty()) f.vendor = r.vendor;
      if (f.model.isEmpty()) f.model = r.model;
      if (f.mac.isEmpty()) f.mac = r.mac;
      if (f.profiles.isEmpty()) f.profiles = r.profiles;
      r = std::move(f);
      return;
    }
  rows.push_back(std::move(f));
}

std::optional<QStringList> expandRange(const QString& from, const QString& to) {
  bool ok_a = false, ok_b = false;
  const QHostAddress a(from.trimmed()), b(to.trimmed());
  const quint32 lo = a.toIPv4Address(&ok_a), hi = b.toIPv4Address(&ok_b);
  if (!ok_a || !ok_b || hi < lo || hi - lo >= static_cast<quint32>(kMaxRange)) return std::nullopt;
  QStringList out;
  for (quint32 v = lo; v <= hi; ++v) out << QHostAddress(v).toString();
  return out;
}

QString markText(StepMark m) {
  switch (m) {
    case StepMark::Ok: return QStringLiteral("✓");
    case StepMark::Warn: return QStringLiteral("⚠");
    case StepMark::Fail: return QStringLiteral("✕");
    case StepMark::Skipped: return QStringLiteral("—");
    case StepMark::Running: return QStringLiteral("…");
    case StepMark::Waiting: break;
  }
  return QStringLiteral("·");
}

QString stepName(int index) {
  static const QStringList names = {QStringLiteral("시각"), QStringLiteral("장치"),   QStringLiteral("서비스"),
                                    QStringLiteral("미디어"), QStringLiteral("인코더"), QStringLiteral("PTZ"),
                                    QStringLiteral("영상"), QStringLiteral("이벤트"), QStringLiteral("IO"),
                                    QStringLiteral("녹화G")};
  return index >= 0 && index < names.size() ? names[index] : QString();
}

std::vector<StepMark> stepMarks(const json& probe) {
  std::vector<StepMark> out;
  for (int i = 0; i < kStepCount; ++i) {
    const QString s = stepStatus(probe, i);
    if (s == QLatin1String("ok"))
      out.push_back(StepMark::Ok);
    else if (s == QLatin1String("failed"))
      out.push_back(StepMark::Fail);
    else if (s == QLatin1String("partial") || s == QLatin1String("warning"))
      out.push_back(StepMark::Warn);
    else if (s == QLatin1String("skipped"))
      out.push_back(StepMark::Skipped);
    else if (s == QLatin1String("running") || s == QLatin1String("in_progress"))
      out.push_back(StepMark::Running);
    else
      out.push_back(StepMark::Waiting);
  }
  return out;
}

QString stepError(const json& probe, int index) {
  const json& s = steps(probe);
  return s.is_array() && index < static_cast<int>(s.size()) ? str(s[index], "error") : QString();
}

int stepsDone(const json& probe) {
  int n = 0;
  for (StepMark m : stepMarks(probe)) n += m == StepMark::Waiting || m == StepMark::Running ? 0 : 1;
  return n;
}

QString stepMs(const json& probe, int index) {
  const json& s = steps(probe);
  if (!s.is_array() || index < 0 || index >= static_cast<int>(s.size()) || !s[index].is_object()) return {};
  for (const char* k : {"ms", "elapsed_ms"})
    if (s[index].contains(k) && s[index][k].is_number()) return QString::number(s[index][k].get<qint64>());
  return {};
}

QString stepSub(const json& probe, int index) {
  if (stepStatus(probe, index) == QLatin1String("failed")) {
    // "HTTP 401" · "HTTP 423 Locked" → "401" · "423"(캔버스 칸 아래 글) — 연결 실패 · 시간 초과는 코드가 없다
    const QString e = stepError(probe, index);
    if (e.startsWith(QLatin1String("HTTP "))) {
      const QString code = e.mid(5, 3);
      if (code.size() == 3 && code.toInt() >= 100) return code;
    }
  }
  return stepMs(probe, index);
}

qint64 stepsTotalMs(const json& probe) {
  qint64 total = 0;
  for (int i = 0; i < kStepCount; ++i) total += stepMs(probe, i).toLongLong();
  return total;
}

bool authFailed(const json& probe) {
  if (const json& flag = at(probe, {"auth_failed"}); flag.is_boolean() && flag.get<bool>()) return true;
  if (stepStatus(probe, 1) != QLatin1String("failed")) return false;
  const QString e = stepError(probe, 1);
  return e.startsWith(QLatin1String("HTTP 401")) || e.contains(QLatin1String("NotAuthorized"), Qt::CaseInsensitive);
}

bool authLocked(const json& probe) {
  if (stepStatus(probe, 1) != QLatin1String("failed")) return false;
  const QString e = stepError(probe, 1);
  return e.startsWith(QLatin1String("HTTP 423")) || e.contains(QLatin1String("locked"), Qt::CaseInsensitive);
}

QString lockedUntil(const json& probe) {
  const QDateTime t = QDateTime::fromString(str(probe, "locked_until"), Qt::ISODate);
  return t.isValid() ? t.toString(QStringLiteral("HH:mm")) : QString();
}

bool basicOnly(const json& probe) {
  return boolField(probe, "basic_only") || str(probe, "rtsp_auth").compare(QLatin1String("basic"), Qt::CaseInsensitive) == 0;
}

bool probeRunning(const json& probe) {
  return str(probe, "state") == QLatin1String("running") || str(probe, "probe_state") == QLatin1String("running");
}

std::vector<Profile> profiles(const json& probe) {
  std::vector<Profile> out;
  const json& list = at(probe, {"media_profiles"});
  if (!list.is_array()) return out;
  for (const auto& m : list) {
    Profile p;
    p.token = str(m, "token");
    const QString codec = str(m, "codec").toLower();
    p.codec = codec == QLatin1String("h264")   ? QStringLiteral("H.264")
              : codec == QLatin1String("h265") ? QStringLiteral("H.265")
                                               : codec.toUpper();
    p.width = num(m, "width");
    p.height = num(m, "height");
    p.fps = m.is_object() && m.contains("fps") && m["fps"].is_number() ? m["fps"].get<double>() : 0;
    p.kbps = num(m, "bitrate_kbps");
    p.rate_control = str(m, "rate_control").toUpper();
    if (p.rate_control.isEmpty()) p.rate_control = str(m, "bitrate_mode").toUpper();
    p.gov = num(m, "gov");
    p.usable = codec != QLatin1String("mjpeg") && codec != QLatin1String("jpeg");
    out.push_back(p);
  }
  return out;
}

QString resolution(const Profile& p) { return QStringLiteral("%1×%2").arg(p.width).arg(p.height); }

QString bitrateText(const Profile& p) {
  if (p.kbps <= 0) return QStringLiteral("—");
  QString s = QLocale(QLocale::English).toString(p.kbps) + QStringLiteral(" kbps");
  if (!p.rate_control.isEmpty()) s += QLatin1Char(' ') + p.rate_control;
  return s;
}

void setProfileGov(json& probe, const QString& token, int gov) {
  if (!probe.is_object() || !probe.contains("media_profiles") || !probe["media_profiles"].is_array()) return;
  for (auto& m : probe["media_profiles"])
    if (str(m, "token") == token) m["gov"] = gov;
}

QString gopText(const Profile& p) {
  if (p.gov <= 0) return QStringLiteral("—");
  if (p.fps <= 0) return QString::number(p.gov);
  return QStringLiteral("%1 (%2초)").arg(p.gov).arg(p.gov / p.fps, 0, 'f', 1);
}

QString gopShort(const Profile& p) {
  if (p.gov <= 0) return QStringLiteral("—");
  if (p.fps <= 0) return QString::number(p.gov);
  return QStringLiteral("%1 (%2)").arg(p.gov).arg(secText(p.gov / p.fps));
}

std::pair<QString, QString> autoProfiles(const json& probe) { return {str(probe, "record_profile"), str(probe, "live_profile")}; }

QString autoThird(const json& probe, const QString& record, const QString& live) {
  // 남은 것 중 가장 큰 것(같으면 H.265) — 큰 타일 · 전체 화면용
  const Profile* best = nullptr;
  const auto list = profiles(probe);
  const auto area = [](const Profile& p) { return double(p.width) * p.height + (p.codec == QLatin1String("H.265") ? 0.5 : 0); };
  for (const Profile& p : list)
    if (p.usable && p.token != record && p.token != live && (!best || area(p) > area(*best))) best = &p;
  return best ? best->token : QString();
}

json ladder(const json& probe, const QStringList& tokens) {
  std::vector<Profile> rungs;
  for (const Profile& p : profiles(probe))
    if (p.usable && tokens.contains(p.token)) rungs.push_back(p);
  std::sort(rungs.begin(), rungs.end(), [](const Profile& a, const Profile& b) { return a.width * a.height < b.width * b.height; });
  json out = json::array();
  for (const Profile& p : rungs) {
    json r = {{"profile", ss(p.token)}, {"width", p.width}, {"height", p.height}, {"fps", p.fps}};
    if (p.kbps > 0) r["kbps"] = p.kbps;
    out.push_back(r);
  }
  return out;
}

QString gopAdvice(const Profile& record) {
  if (record.gov <= 0 || record.fps <= 0 || record.gov / record.fps <= kGopWarnSec) return {};
  const int target = static_cast<int>(std::lround(record.fps));
  return QStringLiteral("%1 → %2 (1초)").arg(gopShort(record)).arg(target);
}

QString ntpState(const json& probe) {
  QString type = str(probe, "date_time_type");
  if (type.isEmpty()) type = str(at(probe, {"capabilities", "device"}), "date_time_type");
  if (type.compare(QLatin1String("NTP"), Qt::CaseInsensitive) == 0) return QStringLiteral("NTP 어긋남");
  if (type.compare(QLatin1String("Manual"), Qt::CaseInsensitive) == 0) return QStringLiteral("NTP 없음");
  return QStringLiteral("NTP 확인");  // 카메라가 알리지 않았다 — 없다고 단정하지 않는다
}

QString timeAdvice(const json& probe) {
  const json& off = at(probe, {"time_offset_ms"});
  if (!off.is_number() || std::llabs(off.get<qint64>()) <= kTimeWarnMs) return {};
  return offsetText(off.get<qint64>());
}

std::vector<std::pair<QString, QString>> features(const json& probe) {
  std::vector<std::pair<QString, QString>> out;
  if (!probe.is_object() || !probe.contains("steps")) return out;
  const auto has = [&](std::initializer_list<const char*> path) { return !at(probe, path).is_null(); };
  const auto count = [&](std::initializer_list<const char*> path) {
    const json& j = at(probe, path);
    return j.is_array() ? static_cast<int>(j.size()) : 0;
  };
  const auto flag = [&](std::initializer_list<const char*> path) {
    const json& j = at(probe, path);
    return j.is_boolean() && j.get<bool>();
  };
  // 조사가 진행 중이면 아직 끝나지 않은 단계의 값은 "… 조사 중"(캔버스 Axis '엣지 녹화 … 조사 중')
  const auto marks = stepMarks(probe);
  const bool in_progress =
      probeRunning(probe) || std::find(marks.begin(), marks.end(), StepMark::Running) != marks.end();
  const auto pending = [&](int step) {
    return in_progress && (marks[step] == StepMark::Running || marks[step] == StepMark::Waiting);
  };
  const QString kPending = QStringLiteral("… 조사 중");
  // step = 그 값을 채우는 조사 단계(0부터), shown = 끝났을 때 줄을 둘지
  const auto row = [&](const QString& name, int step, bool shown, const std::function<QString()>& value) {
    if (pending(step))
      out.emplace_back(name, kPending);
    else if (shown)
      out.emplace_back(name, value());
  };
  row(QStringLiteral("장치"), 1, true, [&] {
    QString device = (str(probe, "vendor") + QLatin1Char(' ') + str(probe, "model")).trimmed();
    if (!str(probe, "firmware").isEmpty()) device += QStringLiteral(" · FW ") + str(probe, "firmware");
    return device.isEmpty() ? QStringLiteral("—") : device;
  });
  row(QStringLiteral("S/N"), 1, true, [&] { return str(probe, "serial").isEmpty() ? QStringLiteral("—") : str(probe, "serial"); });
  row(QStringLiteral("Profile"), 2, true, [&] {
    const QStringList prof = strings(at(probe, {"onvif_profiles"}));
    return prof.isEmpty() ? QStringLiteral("—") : prof.join(QStringLiteral(" · "));
  });
  row(QStringLiteral("PTZ"), 5, has({"capabilities", "ptz"}), [&] {
    if (flag({"capabilities", "ptz", "supported"}))
      return QStringLiteral("있음 · 프리셋 %1").arg(count({"capabilities", "ptz", "presets"}));
    return flag({"capabilities", "ptz", "digital"}) ? QStringLiteral("없음 · 디지털만") : QStringLiteral("없음");
  });
  row(QStringLiteral("오디오"), 8, has({"capabilities", "audio"}), [&] {
    if (!flag({"capabilities", "audio", "supported"})) return QStringLiteral("없음");
    QString v = QStringLiteral("입력 %1").arg(count({"capabilities", "audio", "sources"}));
    if (const int outs = count({"capabilities", "audio", "outputs"}); outs > 0) v += QStringLiteral(" · 출력 %1").arg(outs);
    return v + QStringLiteral(" · 녹음 잠금");
  });
  row(QStringLiteral("IO"), 8, has({"capabilities", "io"}), [&] {
    return QStringLiteral("입력 %1 · 릴레이 %2")
        .arg(count({"capabilities", "io", "digital_inputs"}))
        .arg(count({"capabilities", "io", "relay_outputs"}));
  });
  row(QStringLiteral("이벤트"), 7, has({"capabilities", "events"}),
      [&] { return QStringLiteral("토픽 %1").arg(count({"capabilities", "events", "topics"})); });
  row(QStringLiteral("엣지 녹화"), 9, has({"capabilities", "recording"}), [&] {
    if (!flag({"capabilities", "recording", "edge_backfill"})) return QStringLiteral("없음");
    QString v = QStringLiteral("✓ 백필 가능");
    if (const int gb = num(at(probe, {"capabilities", "recording"}), "storage_gb"); gb > 0) v += QStringLiteral(" · SD %1GB").arg(gb);
    return v;
  });
  row(QStringLiteral("메타데이터"), 7, has({"capabilities", "events"}) || has({"capabilities", "metadata"}), [&] {
    // 분석 분류(사람 · 차량 …) — 카메라가 알린 이름을 한국어로
    static const std::pair<const char*, const char*> kNames[] = {
        {"human", "사람"}, {"person", "사람"}, {"vehicle", "차량"}, {"car", "차량"}, {"face", "얼굴"},
        {"plate", "번호판"}, {"lpr", "번호판"}, {"animal", "동물"}, {"bicycle", "자전거"}};
    QStringList names;
    for (const QString& c : strings(at(probe, {"capabilities", "metadata", "classes"}))) {
      QString n = c;
      for (const auto& [en, ko] : kNames)
        if (c.compare(QLatin1String(en), Qt::CaseInsensitive) == 0) n = QString::fromUtf8(ko);
      if (!names.contains(n)) names << n;
    }
    if (!names.isEmpty()) return names.join(QStringLiteral(" · ")) + QStringLiteral(" 분류");
    return flag({"capabilities", "events", "analytics"}) ? QStringLiteral("분석 이벤트 있음") : QStringLiteral("없음");
  });
  return out;
}

// ---- 검색 위치 ----

std::vector<Nic> parseNics(const json& body) {
  std::vector<Nic> out;
  const json& list = body.is_array() ? body : at(body, {"nics"});
  if (!list.is_array()) return out;
  for (const auto& n : list) {
    Nic nic{str(n, "name"), str(n, "cidr"), str(n, "address")};
    if (!nic.name.isEmpty()) out.push_back(nic);
  }
  return out;
}

QStringList cameraSubnets(const json& body) { return strings(at(body, {"camera_subnets"})); }

bool cidrContains(const QString& cidr, const QString& ip) {
  const auto net = QHostAddress::parseSubnet(cidr);
  const QHostAddress a(ip);
  return !a.isNull() && !net.first.isNull() && a.isInSubnet(net);
}

bool cidrOverlaps(const QString& a, const QString& b) {
  const auto na = QHostAddress::parseSubnet(a), nb = QHostAddress::parseSubnet(b);
  if (na.first.isNull() || nb.first.isNull()) return false;
  // 두 대역이 겹치면 짧은 쪽(넓은 대역)이 다른 쪽의 시작 주소를 품는다
  return na.first.isInSubnet(nb) || nb.first.isInSubnet(na);
}

std::optional<NetMismatch> netMismatch(const std::vector<Nic>& nics, const QString& chosen, const QStringList& subnets) {
  const auto it = std::find_if(nics.begin(), nics.end(), [&](const Nic& n) { return n.name == chosen; });
  if (it == nics.end() || it->cidr.isEmpty()) return std::nullopt;
  for (const QString& s : subnets) {
    if (cidrOverlaps(it->cidr, s)) continue;
    NetMismatch m{s, {}};
    for (const Nic& n : nics)
      if (n.name != chosen && cidrOverlaps(n.cidr, s)) {
        m.suggest = n.name;
        break;
      }
    return m;
  }
  return std::nullopt;
}

QString cameraName(const Found& f) {
  if (!f.name.isEmpty()) return f.name;
  const QString vm = (f.vendor + QLatin1Char(' ') + f.model).trimmed();
  return vm.isEmpty() ? f.host : vm;
}

QString displayName(const Found& f, bool twin) {
  if (!f.model.isEmpty()) {
    if (twin && !f.location.isEmpty()) return f.location + QLatin1Char(' ') + f.model;
    if (!f.vendor.isEmpty()) return f.vendor + QLatin1Char(' ') + f.model;
    if (!f.location.isEmpty()) return f.location + QLatin1Char(' ') + f.model;
  }
  if (!f.name.isEmpty()) return f.name;
  return f.model.isEmpty() ? f.host : f.model;
}

bool sameModel(const Found& a, const Found& b) {
  return !a.model.isEmpty() && a.model.compare(b.model, Qt::CaseInsensitive) == 0 &&
         a.vendor.compare(b.vendor, Qt::CaseInsensitive) == 0;
}

json cameraBody(const Found& f, const QString& user, const QString& password, const QString& record, const QString& live,
                const QString& third, bool allow_basic) {
  json body = json::object();
  const QString state = str(f.probe, "probe_state");
  if (f.probe.is_object() && (state == QLatin1String("ok") || state == QLatin1String("partial"))) {
    body = f.probe;
    body.erase("steps");
    if (!record.isEmpty()) body["record_profile"] = ss(record);
    if (!live.isEmpty()) body["live_profile"] = ss(live);
    // 사다리(R20.1) — 녹화 · 라이브 · 3단계(안 쓰면 빼서 카메라 세션 하나를 아낀다)
    QStringList rungs{record, live};
    if (!third.isEmpty() && third != QLatin1String("none")) rungs << third;
    if (json l = ladder(f.probe, rungs); !l.empty()) body["ladder"] = l;
  }
  if (allow_basic) body["allow_basic_auth"] = true;
  body["name"] = ss(cameraName(f));
  body["host"] = ss(f.host);
  body["http_port"] = f.port;
  body["onvif_url"] = ss(f.onvif_url);
  if (!f.endpoint_ref.isEmpty()) body["endpoint_ref"] = ss(f.endpoint_ref);
  if (!user.isEmpty()) body["username"] = ss(user);
  if (!password.isEmpty()) body["password"] = ss(password);
  return body;
}

}  // namespace nvr::client::screens::discovery
