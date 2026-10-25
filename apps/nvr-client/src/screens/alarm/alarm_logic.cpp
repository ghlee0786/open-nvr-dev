#include "screens/alarm/alarm_logic.h"

#include <algorithm>
#include <map>

#include "common/json_util.h"

namespace nvr::client::screens::alarm {

using nlohmann::json;

namespace {

QString jstr(const json& j, const char* key) {
  auto it = j.find(key);
  return it != j.end() && it->is_string() ? qs(it->get<std::string>()) : QString();
}

qint64 ji64(const json& j, const char* key) {
  auto it = j.find(key);
  return it != j.end() && it->is_number() ? it->get<qint64>() : 0;
}

const json* listIn(const json& body, std::initializer_list<const char*> keys) {
  if (body.is_array()) return &body;
  if (!body.is_object()) return nullptr;
  for (const char* k : keys)
    if (auto it = body.find(k); it != body.end() && it->is_array()) return &*it;
  return nullptr;
}

int rank(int severity) { return static_cast<int>(severityOf(severity)); }

}  // namespace

std::optional<Alarm> alarmFromJson(const json& j) {
  if (!j.is_object()) return std::nullopt;
  Alarm a;
  a.id = jstr(j, "id");
  if (a.id.isEmpty()) return std::nullopt;
  a.event_id = jstr(j, "event_id");
  if (!a.event_id.isEmpty()) a.event_ids = {a.event_id};
  a.camera = jstr(j, "camera_id");
  if (a.camera.isEmpty()) a.camera = jstr(j, "camera");
  a.type = jstr(j, "type");
  a.rule = jstr(j, "rule_id");
  a.severity = static_cast<int>(ji64(j, "severity"));
  if (const QString s = jstr(j, "state"); !s.isEmpty()) a.state = s;
  a.owner = jstr(j, "owner");
  a.memo = jstr(j, "memo");
  a.opened_us = ji64(j, "opened_us");
  if (a.opened_us == 0) a.opened_us = ji64(j, "start_us");
  a.closed_us = ji64(j, "closed_us");
  a.count = std::max<int>(1, static_cast<int>(ji64(j, "count")));
  // 담당자가 있으면 이미 누군가 확인한 것이다(소리 · 깜빡임을 내지 않는다)
  a.acked = !a.owner.isEmpty();
  return a;
}

QList<Alarm> alarmsFromJson(const json& body) {
  QList<Alarm> out;
  if (const json* list = listIn(body, {"items", "alarms"}))
    for (const json& j : *list)
      if (auto a = alarmFromJson(j)) out << *a;
  return out;
}

QList<Alarm> alarmsFromEvents(const json& events) {
  struct Ev {
    QString id, camera, type;
    int severity;
    qint64 at;
  };
  std::vector<Ev> evs;
  if (const json* list = listIn(events, {"events"}))
    for (const json& j : *list) {
      if (!j.is_object() || ji64(j, "acked_us") > 0) continue;
      Ev e{jstr(j, "id"), jstr(j, "camera_id"), jstr(j, "type"), static_cast<int>(ji64(j, "severity")), ji64(j, "start_us")};
      if (!e.id.isEmpty() && !e.camera.isEmpty()) evs.push_back(e);
    }
  std::stable_sort(evs.begin(), evs.end(), [](const Ev& a, const Ev& b) { return a.at < b.at; });
  QList<Alarm> out;
  std::map<std::pair<QString, QString>, qsizetype> open;  // (카메라, 유형) → 지금 묶음의 out 위치
  for (const Ev& e : evs) {
    const auto key = std::make_pair(e.camera, e.type);
    auto it = open.find(key);
    if (it != open.end() && e.at - out[it->second].opened_us <= kGroupWindowUs) {
      Alarm& g = out[it->second];
      g.event_ids << e.id;
      g.count = static_cast<int>(g.event_ids.size());
      g.severity = std::max(g.severity, e.severity);
      continue;
    }
    Alarm a;
    a.id = a.event_id = e.id;
    a.event_ids = {e.id};
    a.camera = e.camera;
    a.type = e.type;
    a.severity = e.severity;
    a.opened_us = e.at;
    open[key] = out.size();
    out << a;
  }
  return out;
}

QList<Alarm> historyFromEvents(const json& events) {
  QList<Alarm> out;
  if (const json* list = listIn(events, {"events"}))
    for (const json& j : *list) {
      const qint64 acked = ji64(j, "acked_us");
      if (!j.is_object() || acked <= 0) continue;
      Alarm a;
      a.id = a.event_id = jstr(j, "id");
      a.camera = jstr(j, "camera_id");
      a.type = jstr(j, "type");
      a.severity = static_cast<int>(ji64(j, "severity"));
      a.state = QStringLiteral("resolved");
      a.owner = jstr(j, "acked_by");
      a.memo = jstr(j, "ack_memo");
      a.opened_us = ji64(j, "start_us");
      a.closed_us = acked;
      a.acked = true;
      if (!a.id.isEmpty()) out << a;
    }
  return out;
}

Severity severityOf(int s) {
  if (s >= 3) return Severity::Critical;
  if (s == 2) return Severity::High;
  return Severity::Normal;
}

QString severitySymbol(int s) {
  switch (severityOf(s)) {
    case Severity::Critical: return QStringLiteral("◆");
    case Severity::High: return QStringLiteral("▲");
    default: return QStringLiteral("●");
  }
}

QString severityName(int s) {
  switch (severityOf(s)) {
    case Severity::Critical: return QStringLiteral("심각");
    case Severity::High: return QStringLiteral("높음");
    default: return QStringLiteral("보통");
  }
}

bool isClosed(const Alarm& a) {
  return a.state == QLatin1String("resolved") || a.state == QLatin1String("false_alarm") || a.state == QLatin1String("closed");
}

void sortQueue(QList<Alarm>& queue) {
  std::stable_sort(queue.begin(), queue.end(), [](const Alarm& a, const Alarm& b) {
    if (rank(a.severity) != rank(b.severity)) return rank(a.severity) < rank(b.severity);
    if (a.opened_us != b.opened_us) return a.opened_us < b.opened_us;
    return a.id < b.id;
  });
}

bool escalated(const Alarm& a, qint64 now_us) {
  if (a.state == QLatin1String("escalated")) return true;
  return a.owner.isEmpty() && a.opened_us > 0 && now_us - a.opened_us >= kAutoEscalateUs;
}

QString waitText(qint64 opened_us, qint64 now_us) {
  const qint64 s = std::max<qint64>(0, (now_us - opened_us) / 1'000'000);
  if (s < 60) return QStringLiteral("대기 %1초").arg(s);
  if (s < 3600) return QStringLiteral("대기 %1분 %2초").arg(s / 60).arg(s % 60);
  return QStringLiteral("대기 %1시간 %2분").arg(s / 3600).arg(s % 3600 / 60);
}

QString typeName(const QString& type) {
  static const std::map<QString, QString> names = {
      {QStringLiteral("motion"), QStringLiteral("모션 감지")},
      {QStringLiteral("line_crossing"), QStringLiteral("라인 통과")},
      {QStringLiteral("intrusion"), QStringLiteral("침입 감지")},
      {QStringLiteral("tamper"), QStringLiteral("탬퍼링(가림)")},
      {QStringLiteral("video_loss"), QStringLiteral("영상 끊김")},
      {QStringLiteral("io"), QStringLiteral("비상벨 IO 입력")},
      {QStringLiteral("digital_input"), QStringLiteral("비상벨 IO 입력")},
      {QStringLiteral("recording.gap"), QStringLiteral("녹화 공백")},
      {QStringLiteral("recording.integrity"), QStringLiteral("녹화 무결성")},
      {QStringLiteral("camera.online"), QStringLiteral("카메라 연결")},
      {QStringLiteral("camera.offline"), QStringLiteral("연결 끊김")},
      {QStringLiteral("camera.auth_failed"), QStringLiteral("카메라 인증 실패")},
      {QStringLiteral("camera.clock_skew"), QStringLiteral("카메라 시각 어긋남")},
  };
  auto it = names.find(type);
  return it != names.end() ? it->second : type;
}

QString resultName(const QString& state) {
  if (state == QLatin1String("false_alarm")) return QStringLiteral("오경보");
  if (state == QLatin1String("escalated")) return QStringLiteral("상위 보고");
  if (state == QLatin1String("resolved")) return QStringLiteral("조치 완료");
  return QStringLiteral("확인됨");
}

bool memoValid(const QString& memo) { return !memo.trimmed().isEmpty(); }

int countMine(const QList<Alarm>& queue, const QString& me) {
  if (me.isEmpty()) return 0;
  return static_cast<int>(std::count_if(queue.begin(), queue.end(), [&](const Alarm& a) { return a.owner == me; }));
}

AckAllImpact ackAllImpact(const QList<Alarm>& queue, const QString& me) {
  AckAllImpact out;
  for (const Alarm& a : queue) {
    if (a.acked && (a.owner.isEmpty() || a.owner == me)) continue;
    if (!a.owner.isEmpty() && a.owner != me) {
      ++out.skipped;
      continue;
    }
    ++out.targets;
    if (severityOf(a.severity) == Severity::Critical) ++out.critical;
  }
  return out;
}

QString ackAllImpactText(const AckAllImpact& i) {
  QString s = QStringLiteral("확인 안 한 알람 %1건(◆ 심각 %2건)을 확인하고 내 담당으로 둡니다. 소리 · 깜빡임이 멈춥니다.")
                  .arg(i.targets)
                  .arg(i.critical);
  if (i.skipped > 0) s += QStringLiteral(" 다른 사람 담당 %1건은 그대로 둡니다.").arg(i.skipped);
  return s;
}

std::pair<qint64, qint64> historyRange(const HistoryFilter& f, qint64 now_us, qint64 today_start_us) {
  switch (f.range) {
    case HistoryFilter::Range::Today: return {today_start_us, now_us + 1};
    case HistoryFilter::Range::Day: return {now_us - 24LL * 3600 * 1'000'000, now_us + 1};
    case HistoryFilter::Range::Week: return {now_us - 7LL * 24 * 3600 * 1'000'000, now_us + 1};
  }
  return {today_start_us, now_us + 1};
}

bool matchesHistory(const Alarm& a, const HistoryFilter& f, const QString& camera_name) {
  if (!f.state.isEmpty() && a.state != f.state) return false;
  const QString t = f.text.trimmed();
  if (t.isEmpty()) return true;
  for (const QString& field : {camera_name, a.camera, typeName(a.type), a.type, a.memo, a.owner})
    if (field.contains(t, Qt::CaseInsensitive)) return true;
  return false;
}

}  // namespace nvr::client::screens::alarm
