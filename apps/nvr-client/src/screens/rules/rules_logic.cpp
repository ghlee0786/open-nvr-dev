#include "screens/rules/rules_logic.h"

#include <algorithm>
#include <functional>

#include <QDateTime>
#include <QRegularExpression>
#include <QUrl>

#include "common/json_util.h"

namespace nvr::client::screens::rules {

using nlohmann::json;

namespace {

QString jstr(const json& j, const char* key) {
  auto it = j.find(key);
  return it != j.end() && it->is_string() ? qs(it->get<std::string>()) : QString();
}
qint64 ji64(const json& j, const char* key, qint64 def = 0) {
  auto it = j.find(key);
  return it != j.end() && it->is_number() ? it->get<qint64>() : def;
}
bool jbool(const json& j, const char* key, bool def) {
  auto it = j.find(key);
  return it != j.end() && it->is_boolean() ? it->get<bool>() : def;
}
QStringList jlist(const json& j, const char* key) {
  QStringList out;
  auto it = j.find(key);
  if (it != j.end() && it->is_array())
    for (const json& v : *it)
      if (v.is_string()) out << qs(v.get<std::string>());
  return out;
}
json toArray(const QStringList& list) {
  json a = json::array();
  for (const QString& s : list) a.push_back(ss(s));
  return a;
}

// "HH:MM" ↔ 분
int minutesOf(const QString& hhmm, int def) {
  const QStringList p = hhmm.split(QLatin1Char(':'));
  bool ok1 = false, ok2 = false;
  if (p.size() != 2) return def;
  const int h = p[0].toInt(&ok1), m = p[1].toInt(&ok2);
  return ok1 && ok2 && h >= 0 && h < 24 && m >= 0 && m < 60 ? h * 60 + m : def;
}
QString hhmm(int minutes) { return QStringLiteral("%1:%2").arg(minutes / 60, 2, 10, QLatin1Char('0')).arg(minutes % 60, 2, 10, QLatin1Char('0')); }

const json* listIn(const json& body, std::initializer_list<const char*> keys) {
  if (body.is_array()) return &body;
  if (!body.is_object()) return nullptr;
  for (const char* k : keys)
    if (auto it = body.find(k); it != body.end() && it->is_array()) return &*it;
  return nullptr;
}

QString dayName(int d) {
  static const char* names[] = {"월", "화", "수", "목", "금", "토", "일"};
  return d >= 1 && d <= 7 ? QString::fromUtf8(names[d - 1]) : QString();
}

// 일정 안인가(자정을 넘는 구간은 시작한 요일 기준)
bool inSchedule(const Schedule& s, const QDateTime& local) {
  if (s.always) return true;
  const int minute = local.time().hour() * 60 + local.time().minute();
  const int day = local.date().dayOfWeek();
  if (s.from_min == s.to_min) return s.days.contains(day);  // 종일
  if (s.from_min < s.to_min) return s.days.contains(day) && minute >= s.from_min && minute < s.to_min;
  if (minute >= s.from_min) return s.days.contains(day);
  const int yesterday = day == 1 ? 7 : day - 1;
  return minute < s.to_min && s.days.contains(yesterday);
}

}  // namespace

QString prioritySymbol(int priority) {
  return priority >= kPriorityCritical ? QStringLiteral("◆") : priority == kPriorityHigh ? QStringLiteral("▲") : QStringLiteral("●");
}

QString priorityLabel(int priority) {
  return priority >= kPriorityCritical ? QStringLiteral("◆ 심각")
         : priority == kPriorityHigh   ? QStringLiteral("▲ 높음")
                                       : QStringLiteral("● 보통");
}

QString priorityId(int priority) {
  return priority >= kPriorityCritical ? QStringLiteral("critical")
         : priority == kPriorityHigh   ? QStringLiteral("high")
                                       : QStringLiteral("normal");
}

const QList<TriggerKind>& triggerCatalog() {
  // 카메라 트리거의 토픽은 ONVIF 표준 토픽(디자인 캔버스와 같다). 서버 트리거 type 은 서버 이벤트 이름 그대로 —
  // 지금 서버가 실제로 내는 것은 camera.online · camera.offline · camera.auth_failed · recording.integrity 다.
  static const QList<TriggerKind> list = {
      {QStringLiteral("camera.motion"), QStringLiteral("모션 감지"), QStringLiteral("tns1:VideoSource/MotionAlarm")},
      {QStringLiteral("camera.intrusion"), QStringLiteral("침입 감지"), QStringLiteral("tns1:RuleEngine/FieldDetector/ObjectsInside")},
      {QStringLiteral("camera.line"), QStringLiteral("라인 통과"), QStringLiteral("tns1:RuleEngine/LineDetector/Crossed")},
      {QStringLiteral("camera.tamper"), QStringLiteral("탬퍼 · 장면 변경"), QStringLiteral("tns1:VideoSource/GlobalSceneChange/ImagingService")},
      {QStringLiteral("camera.io"), QStringLiteral("IO 입력"), QStringLiteral("tns1:Device/Trigger/DigitalInput")},
      {QStringLiteral("camera.offline"), QStringLiteral("카메라 끊김"), {}},
      {QStringLiteral("camera.online"), QStringLiteral("카메라 연결"), {}},
      {QStringLiteral("camera.auth_failed"), QStringLiteral("카메라 인증 실패"), {}},
      {QStringLiteral("recording.integrity"), QStringLiteral("녹화 실패 · 공백"), {}},
      {QStringLiteral("storage.volume_failed"), QStringLiteral("디스크 장애"), {}},
      {QStringLiteral("auth.login_failed"), QStringLiteral("로그인 실패"), {}},
      {QStringLiteral("webhook.received"), QStringLiteral("웹훅 수신"), {}},
      {QStringLiteral("user.button"), QStringLiteral("사용자 버튼"), {}},
  };
  return list;
}

TriggerKind triggerKind(const QString& type) {
  for (const TriggerKind& k : triggerCatalog())
    if (k.type == type) return k;
  return {type, type, {}};
}

QStringList actionTypes() {
  return {QStringLiteral("alarm"),  QStringLiteral("record"),  QStringLiteral("preset"), QStringLiteral("relay"),
          QStringLiteral("layout"), QStringLiteral("webhook"), QStringLiteral("notify"), QStringLiteral("audit")};
}

bool ruleTriggerSupported(const QString& type) {
  static const QStringList list = {QStringLiteral("camera.motion"),  QStringLiteral("camera.io"),          QStringLiteral("camera.offline"),
                                   QStringLiteral("camera.online"),  QStringLiteral("camera.auth_failed"), QStringLiteral("recording.integrity")};
  return list.contains(type);
}

bool ruleActionSupported(const QString& type) { return type == QLatin1String("audit") || type == QLatin1String("webhook"); }

QString ruleRejectionText(const QString& server_message) {
  static const QRegularExpression re(QStringLiteral("^아직 실행하지 않는 (트리거|동작): ([^\\s(]+)"));
  const QRegularExpressionMatch m = re.match(server_message);
  if (!m.hasMatch()) return {};
  const bool trigger = m.captured(1) == QStringLiteral("트리거");
  const QString type = m.captured(2);
  QStringList usable;
  if (trigger) {
    for (const TriggerKind& k : triggerCatalog())
      if (ruleTriggerSupported(k.type)) usable << k.label;
  } else {
    for (const QString& a : actionTypes())
      if (ruleActionSupported(a)) usable << actionLabel(a);
  }
  return trigger ? QStringLiteral("「%1」 트리거는 서버가 아직 실행하지 않습니다 — 지금 쓸 수 있는 트리거: %2").arg(triggerKind(type).label, usable.join(QStringLiteral(" · ")))
                 : QStringLiteral("「%1」 동작은 서버가 아직 실행하지 않습니다 — 지금 쓸 수 있는 동작: %2").arg(actionLabel(type), usable.join(QStringLiteral(" · ")));
}

QString actionLabel(const QString& type) {
  if (type == QLatin1String("alarm")) return QStringLiteral("알람 콘솔");
  if (type == QLatin1String("record")) return QStringLiteral("이벤트 녹화");
  if (type == QLatin1String("preset")) return QStringLiteral("PTZ 프리셋");
  if (type == QLatin1String("relay")) return QStringLiteral("릴레이 출력");
  if (type == QLatin1String("layout")) return QStringLiteral("알람 모니터 화면 전환");
  if (type == QLatin1String("webhook")) return QStringLiteral("웹훅");
  if (type == QLatin1String("notify")) return QStringLiteral("메일 · SMS");
  if (type == QLatin1String("audit")) return QStringLiteral("감사 경보");
  return type;
}

QStringList notifyChannels() { return {QStringLiteral("mail"), QStringLiteral("sms"), QStringLiteral("mail_sms")}; }

QString channelLabel(const QString& channel) {
  if (channel == QLatin1String("sms")) return QStringLiteral("SMS");
  if (channel == QLatin1String("mail_sms")) return QStringLiteral("메일 · SMS");
  return QStringLiteral("메일");
}

QString actionTitle(const Action& a, const Directory& dir) {
  const QString t = a.type;
  if (t == QLatin1String("record")) return a.clip ? QStringLiteral("이벤트 녹화 + 클립") : QStringLiteral("이벤트 녹화만");
  if (t == QLatin1String("preset"))
    return a.camera.isEmpty() ? actionLabel(t) : QStringLiteral("%1 프리셋 %2").arg(dir.cameraName(a.camera), a.preset).trimmed();
  if (t == QLatin1String("relay")) {
    const QString base = QStringLiteral("릴레이 %1").arg(a.output).trimmed();
    return a.output_name.isEmpty() ? base : QStringLiteral("%1 — %2").arg(base, a.output_name);
  }
  if (t == QLatin1String("webhook")) {
    const QString to = !a.target.isEmpty() ? a.target : QUrl(a.url).host();
    return to.isEmpty() ? actionLabel(t) : QStringLiteral("웹훅 → %1").arg(to);
  }
  if (t == QLatin1String("notify")) return QStringLiteral("%1 %2").arg(channelLabel(a.channel), a.to).trimmed();
  return actionLabel(t);
}

QString actionShort(const Action& a) {
  const QString t = a.type;
  if (t == QLatin1String("alarm")) return QStringLiteral("알람");
  if (t == QLatin1String("record")) return a.clip ? QStringLiteral("녹화") : QStringLiteral("이벤트 녹화만");
  if (t == QLatin1String("preset")) return QStringLiteral("PTZ 프리셋");
  if (t == QLatin1String("relay")) return QStringLiteral("릴레이");
  if (t == QLatin1String("layout")) return QStringLiteral("화면 전환");
  if (t == QLatin1String("webhook")) return QStringLiteral("웹훅");
  if (t == QLatin1String("notify")) return QStringLiteral("%1 %2").arg(channelLabel(a.channel), a.to).trimmed();
  if (t == QLatin1String("audit")) return QStringLiteral("감사 경보");
  return t;
}

QStringList lineDirections() { return {QStringLiteral("a_to_b"), QStringLiteral("b_to_a"), QStringLiteral("both")}; }

QString lineDirectionLabel(const QString& dir) {
  if (dir == QLatin1String("b_to_a")) return QStringLiteral("B→A");
  if (dir == QLatin1String("both")) return QStringLiteral("양방향");
  return QStringLiteral("A→B");
}

QString triggerLabel(const Rule& r, const QString& type) {
  if (type == QLatin1String("camera.line")) return QStringLiteral("라인 통과 — 방향 %1").arg(lineDirectionLabel(r.line_direction));
  if (type == QLatin1String("camera.io")) return QStringLiteral("IO 입력 %1").arg(r.io_input).trimmed();
  return triggerKind(type).label;
}

int Rule::sopCount() const {
  if (sop_json.isEmpty()) return 0;
  const json j = json::parse(sop_json.toStdString(), nullptr, false);
  return j.is_array() ? static_cast<int>(j.size()) : 0;
}

QString triggerShort(const QString& type) {
  static const QHash<QString, QString> names = {
      {QStringLiteral("camera.motion"), QStringLiteral("모션")},          {QStringLiteral("camera.intrusion"), QStringLiteral("침입")},
      {QStringLiteral("camera.line"), QStringLiteral("라인")},            {QStringLiteral("camera.tamper"), QStringLiteral("탬퍼")},
      {QStringLiteral("camera.io"), QStringLiteral("IO 입력")},           {QStringLiteral("camera.offline"), QStringLiteral("끊김")},
      {QStringLiteral("camera.online"), QStringLiteral("연결")},          {QStringLiteral("camera.auth_failed"), QStringLiteral("인증 실패")},
      {QStringLiteral("recording.integrity"), QStringLiteral("녹화 실패")}, {QStringLiteral("storage.volume_failed"), QStringLiteral("디스크")},
      {QStringLiteral("auth.login_failed"), QStringLiteral("로그인 실패")}, {QStringLiteral("webhook.received"), QStringLiteral("웹훅 수신")},
      {QStringLiteral("user.button"), QStringLiteral("사용자 버튼")}};
  return names.value(type, triggerKind(type).label);
}

QStringList extraConditions() {
  return {QStringLiteral("object"), QStringLiteral("duration"), QStringLiteral("suppress"), QStringLiteral("armed")};
}

QString extraLabel(const QString& key) {
  if (key == QLatin1String("object")) return QStringLiteral("객체");
  if (key == QLatin1String("duration")) return QStringLiteral("지속");
  if (key == QLatin1String("suppress")) return QStringLiteral("억제");
  if (key == QLatin1String("armed")) return QStringLiteral("무장");
  return key;
}

bool hasExtra(const Rule& r, const QString& key) {
  if (key == QLatin1String("object")) return !r.object.isEmpty();
  if (key == QLatin1String("duration")) return r.min_duration_s > 0;
  if (key == QLatin1String("suppress")) return r.suppress_s > 0;
  if (key == QLatin1String("armed")) return !r.armed.isEmpty();
  return false;
}

void clearExtra(Rule& r, const QString& key) {
  if (key == QLatin1String("object")) r.object.clear();
  if (key == QLatin1String("duration")) r.min_duration_s = 0;
  if (key == QLatin1String("suppress")) r.suppress_s = 0;
  if (key == QLatin1String("armed")) r.armed.clear();
}

void addExtra(Rule& r, const QString& key) {
  if (hasExtra(r, key)) return;
  if (key == QLatin1String("object")) r.object = QStringLiteral("person");
  if (key == QLatin1String("duration")) r.min_duration_s = 3;
  if (key == QLatin1String("suppress")) r.suppress_s = 60;
  if (key == QLatin1String("armed")) r.armed = QStringLiteral("야간 경계");
}

QStringList objectKinds() { return {QStringLiteral("person"), QStringLiteral("vehicle")}; }

QString objectLabel(const QString& kind) {
  if (kind == QLatin1String("person")) return QStringLiteral("사람");
  if (kind == QLatin1String("vehicle")) return QStringLiteral("차량");
  return kind;
}

QString extraText(const Rule& r, const QString& key) {
  if (key == QLatin1String("object")) return objectLabel(r.object);
  if (key == QLatin1String("duration")) return QStringLiteral("%1초 이상").arg(r.min_duration_s);
  if (key == QLatin1String("suppress")) return QStringLiteral("같은 카메라 %1초 묶음").arg(r.suppress_s);
  if (key == QLatin1String("armed")) return QStringLiteral("%1 모드일 때").arg(r.armed);
  return {};
}

Action defaultAction(const QString& type) {
  Action a;
  a.type = type;
  if (type == QLatin1String("relay")) a.output = QStringLiteral("1");
  return a;
}

Rule ruleFromJson(const json& j) {
  Rule r;
  if (!j.is_object()) return r;
  r.id = jstr(j, "id");
  r.name = jstr(j, "name");
  r.enabled = jbool(j, "enabled", true);
  r.priority = std::clamp<int>(static_cast<int>(ji64(j, "priority", kPriorityHigh)), kPriorityNormal, kPriorityCritical);
  r.updated_us = ji64(j, "updated_us", 0);
  if (auto it = j.find("sop"); it != j.end() && it->is_array() && !it->empty()) r.sop_json = qs(it->dump());
  if (auto it = j.find("triggers"); it != j.end() && it->is_array())
    for (const json& t : *it) {
      const QString type = t.is_string() ? qs(t.get<std::string>()) : jstr(t, "type");
      if (type.isEmpty()) continue;
      r.triggers << type;
      if (!t.is_object()) continue;
      if (const QString d = jstr(t, "direction"); type == QLatin1String("camera.line") && lineDirections().contains(d)) r.line_direction = d;
      if (const QString in = jstr(t, "input"); type == QLatin1String("camera.io") && !in.isEmpty()) r.io_input = in;
    }
  const json cond = j.value("conditions", json::object());
  if (cond.is_object()) {
    const json cams = cond.value("cameras", json::object());
    if (cams.is_object()) {
      r.scope.regions = jlist(cams, "regions");
      r.scope.groups = jlist(cams, "groups");
      r.scope.cameras = jlist(cams, "cameras");
      r.scope.all = jbool(cams, "all", r.scope.regions.isEmpty() && r.scope.groups.isEmpty() && r.scope.cameras.isEmpty());
    }
    const json sch = cond.value("schedule", json());
    if (sch.is_object()) {
      r.schedule.always = false;
      r.schedule.days.clear();
      if (auto it = sch.find("days"); it != sch.end() && it->is_array())
        for (const json& d : *it)
          if (d.is_number_integer() && d.get<int>() >= 1 && d.get<int>() <= 7) r.schedule.days.insert(d.get<int>());
      r.schedule.from_min = minutesOf(jstr(sch, "from"), 0);
      r.schedule.to_min = minutesOf(jstr(sch, "to"), 0);
      r.schedule.holidays = jbool(sch, "holidays", false);
    }
    r.object = jstr(cond, "object");
    r.min_duration_s = std::max(0, static_cast<int>(ji64(cond, "min_duration_s")));
    r.suppress_s = std::max(0, static_cast<int>(ji64(cond, "suppress_s")));
    r.armed = jstr(cond, "armed");
  }
  if (auto it = j.find("actions"); it != j.end() && it->is_array())
    for (const json& x : *it) {
      if (!x.is_object()) continue;
      Action a = defaultAction(jstr(x, "type"));
      if (a.type.isEmpty()) continue;
      a.pre_s = static_cast<int>(ji64(x, "pre_s", a.pre_s));
      a.post_s = static_cast<int>(ji64(x, "post_s", a.post_s));
      a.clip = jbool(x, "clip", a.clip);
      a.camera = jstr(x, "camera");
      a.preset = jstr(x, "preset");
      a.preset_name = jstr(x, "preset_name");
      a.home_s = std::max(0, static_cast<int>(ji64(x, "home_s", a.home_s)));
      if (const QString o = jstr(x, "output"); !o.isEmpty()) a.output = o;
      a.output_name = jstr(x, "output_name");
      a.seconds = static_cast<int>(ji64(x, "seconds", a.seconds));
      a.url = jstr(x, "url");
      a.target = jstr(x, "name");
      a.retries = std::max(0, static_cast<int>(ji64(x, "retries", a.retries)));
      if (const QString ch = jstr(x, "channel"); notifyChannels().contains(ch)) a.channel = ch;
      a.to = jstr(x, "to");
      a.address = jstr(x, "address");
      a.delay_min = std::max(0, static_cast<int>(ji64(x, "delay_min", 0)));
      r.actions << a;
    }
  return r;
}

json ruleToJson(const Rule& r) {
  json triggers = json::array();
  for (const QString& t : r.triggers) {
    const TriggerKind k = triggerKind(t);
    json o = {{"type", ss(t)}, {"source", k.camera() ? "camera" : "server"}};
    if (k.camera()) o["topic"] = ss(k.topic);
    if (t == QLatin1String("camera.line")) o["direction"] = ss(r.line_direction);
    if (t == QLatin1String("camera.io")) o["input"] = ss(r.io_input);
    triggers.push_back(o);
  }
  json cams = {{"all", r.scope.all}};
  if (!r.scope.all) {
    cams["regions"] = toArray(r.scope.regions);
    cams["groups"] = toArray(r.scope.groups);
    cams["cameras"] = toArray(r.scope.cameras);
    cams["include_children"] = true;  // 지역은 늘 하위 포함(설계 S19-03)
  }
  json cond = {{"cameras", cams}};
  if (!r.schedule.always) {
    QList<int> days(r.schedule.days.begin(), r.schedule.days.end());
    std::sort(days.begin(), days.end());
    json d = json::array();
    for (int x : days) d.push_back(x);
    cond["schedule"] = {{"days", d}, {"from", ss(hhmm(r.schedule.from_min))}, {"to", ss(hhmm(r.schedule.to_min))}};
    if (r.schedule.holidays) cond["schedule"]["holidays"] = true;
  }
  if (!r.object.isEmpty()) cond["object"] = ss(r.object);
  if (r.min_duration_s > 0) cond["min_duration_s"] = r.min_duration_s;
  if (r.suppress_s > 0) cond["suppress_s"] = r.suppress_s;
  if (!r.armed.isEmpty()) cond["armed"] = ss(r.armed);
  json actions = json::array();
  for (const Action& a : r.actions) {
    json o = {{"type", ss(a.type)}};
    if (a.type == QLatin1String("record")) o.update({{"pre_s", a.pre_s}, {"post_s", a.post_s}, {"clip", a.clip}});
    if (a.type == QLatin1String("preset")) {
      o.update({{"camera", ss(a.camera)}, {"preset", ss(a.preset)}, {"home_s", a.home_s}});
      if (!a.preset_name.isEmpty()) o["preset_name"] = ss(a.preset_name);
    }
    if (a.type == QLatin1String("relay")) {
      o.update({{"camera", ss(a.camera)}, {"output", ss(a.output)}, {"seconds", a.seconds}});
      if (!a.output_name.isEmpty()) o["output_name"] = ss(a.output_name);
    }
    if (a.type == QLatin1String("webhook")) {
      o.update({{"url", ss(a.url)}, {"retries", a.retries}});
      if (!a.target.isEmpty()) o["name"] = ss(a.target);
    }
    if (a.type == QLatin1String("notify")) {
      o.update({{"channel", ss(a.channel)}, {"to", ss(a.to)}, {"delay_min", a.delay_min}});
      if (!a.address.isEmpty()) o["address"] = ss(a.address);
    }
    actions.push_back(o);
  }
  json j = {{"name", ss(r.name.trimmed())}, {"enabled", r.enabled}, {"priority", r.priority},
            {"triggers", triggers}, {"conditions", cond}, {"actions", actions}};
  if (!r.id.isEmpty()) j["id"] = ss(r.id);
  // 대응 절차는 이 화면이 고치지 않는다 — 받은 그대로 돌려보내 PUT 이 지우지 않게
  if (!r.sop_json.isEmpty())
    if (json sop = json::parse(r.sop_json.toStdString(), nullptr, false); sop.is_array()) j["sop"] = sop;
  return j;
}

QList<Rule> rulesFromJson(const json& body) {
  QList<Rule> out;
  if (const json* list = listIn(body, {"items", "rules"}))
    for (const json& j : *list) {
      Rule r = ruleFromJson(j);
      if (!r.id.isEmpty()) out << r;
    }
  return out;
}

Rule newRule() {
  Rule r;
  r.name = QStringLiteral("새 규칙");
  r.actions = {defaultAction(QStringLiteral("alarm"))};
  return r;
}

// ---------------------------------------------------------------- 카메라 범위

Directory Directory::fromJson(const json& regions, const json& groups, const json& cameras) {
  Directory d;
  QList<Item> flat;
  if (regions.is_array())
    for (const json& r : regions) {
      if (!r.is_object() || jstr(r, "id").isEmpty()) continue;
      flat << Item{jstr(r, "id"), jstr(r, "name"), jstr(r, "parent_id"), 0};
    }
  // 트리 순서 — 부모 다음에 자식(서버 목록 순서를 유지). 부모가 목록에 없으면 뿌리로 본다.
  QSet<QString> ids;
  for (const Item& i : flat) ids.insert(i.id);
  std::function<void(const QString&, int)> walk = [&](const QString& parent, int depth) {
    for (const Item& i : flat) {
      const QString p = ids.contains(i.parent) ? i.parent : QString();
      if (p != parent) continue;
      Item copy = i;
      copy.depth = depth;
      d.regions << copy;
      if (depth < 32) walk(i.id, depth + 1);  // 서버가 순환을 막지만 혹시 모를 순환에서 멈춘다
    }
  };
  walk(QString(), 0);
  if (groups.is_array())
    for (const json& g : groups) {
      if (!g.is_object() || jstr(g, "id").isEmpty()) continue;
      d.groups << Item{jstr(g, "id"), jstr(g, "name"), {}, 0};
      d.members.insert(jstr(g, "id"), jlist(g, "members"));
    }
  if (cameras.is_array())
    for (const json& c : cameras) {
      if (!c.is_object() || jstr(c, "id").isEmpty()) continue;
      d.cameras << Item{jstr(c, "id"), jstr(c, "name"), jstr(c, "region_id"), 0};
    }
  return d;
}

namespace {
QString nameIn(const QList<Directory::Item>& list, const QString& id) {
  for (const auto& i : list)
    if (i.id == id) return i.name.isEmpty() ? id : i.name;
  return id;
}
}  // namespace

QString Directory::cameraName(const QString& id) const { return nameIn(cameras, id); }
QString Directory::regionName(const QString& id) const { return nameIn(regions, id); }
QString Directory::groupName(const QString& id) const { return nameIn(groups, id); }

QSet<QString> Directory::regionWithChildren(const QString& id) const {
  QSet<QString> out{id};
  bool grew = true;
  while (grew) {
    grew = false;
    for (const Item& r : regions)
      if (!out.contains(r.id) && out.contains(r.parent)) out.insert(r.id), grew = true;
  }
  return out;
}

QSet<QString> camerasIn(const Scope& s, const Directory& dir) {
  QSet<QString> out;
  if (s.all) {
    for (const auto& c : dir.cameras) out.insert(c.id);
    return out;
  }
  QSet<QString> regions;
  for (const QString& r : s.regions) regions.unite(dir.regionWithChildren(r));
  for (const auto& c : dir.cameras)
    if (regions.contains(c.parent)) out.insert(c.id);
  for (const QString& g : s.groups)
    for (const QString& c : dir.members.value(g)) out.insert(c);
  for (const QString& c : s.cameras) out.insert(c);
  return out;
}

bool scopeIncludes(const Scope& s, const Directory& dir, const QString& camera) {
  return s.all || camerasIn(s, dir).contains(camera);
}

QString scopeText(const Scope& s, const Directory& dir) {
  const int n = static_cast<int>(camerasIn(s, dir).size());
  if (s.all) return QStringLiteral("전체 카메라 %1대").arg(n);
  if (s.empty()) return QStringLiteral("고른 카메라 없음");
  QStringList names;
  for (const QString& r : s.regions) names << dir.regionName(r);
  for (const QString& g : s.groups) names << dir.groupName(g);
  for (const QString& c : s.cameras) names << dir.cameraName(c);
  if (names.size() == 1)
    return s.regions.size() == 1 ? QStringLiteral("%1 (하위 포함 %2대)").arg(names.front()).arg(n)
                                 : QStringLiteral("%1 · %2대").arg(names.front()).arg(n);
  return QStringLiteral("%1 외 %2곳 · %3대").arg(names.front()).arg(names.size() - 1).arg(n);
}

QString scheduleText(const Schedule& s) {
  if (s.always) return QStringLiteral("항상");
  QList<int> days(s.days.begin(), s.days.end());
  std::sort(days.begin(), days.end());
  QString d;
  if (days.size() == 7) d = QStringLiteral("매일");
  else if (days == QList<int>{1, 2, 3, 4, 5}) d = QStringLiteral("월–금");
  else if (days == QList<int>{6, 7}) d = QStringLiteral("토 · 일");
  else {
    QStringList names;
    for (int x : days) names << dayName(x);
    d = names.join(QStringLiteral(" · "));
  }
  const QString text = s.from_min == s.to_min ? QStringLiteral("%1 종일").arg(d) : QStringLiteral("%1 %2 ~ %3").arg(d, hhmm(s.from_min), hhmm(s.to_min));
  return s.holidays ? text + QStringLiteral(" · 공휴일 종일") : text;
}

QString actionDetail(const Action& a, const Directory& dir) {
  Q_UNUSED(dir);
  const QString t = a.type;
  if (t == QLatin1String("alarm")) return QStringLiteral("S16");
  if (t == QLatin1String("audit")) return QStringLiteral("S20");
  if (t == QLatin1String("record")) return QStringLiteral("−%1초 · +%2초").arg(a.pre_s).arg(a.post_s);
  if (t == QLatin1String("preset")) {
    if (a.camera.isEmpty()) return QStringLiteral("카메라 고르기");
    QStringList parts;
    if (!a.preset_name.isEmpty()) parts << a.preset_name;
    if (a.home_s > 0) parts << QStringLiteral("%1초 후 홈").arg(a.home_s);
    return parts.isEmpty() ? QStringLiteral("그대로") : parts.join(QStringLiteral(" · "));
  }
  if (t == QLatin1String("relay")) return a.camera.isEmpty() ? QStringLiteral("장치 고르기") : QStringLiteral("%1초").arg(a.seconds);
  if (t == QLatin1String("layout")) return QStringLiteral("없으면 주 창 팝업");
  if (t == QLatin1String("webhook")) return a.retries > 0 ? QStringLiteral("재시도 %1회").arg(a.retries) : QStringLiteral("재시도 없음");
  if (t == QLatin1String("notify"))
    return a.delay_min > 0 ? QStringLiteral("%1분 미처리 시").arg(a.delay_min) : !a.address.isEmpty() ? a.address : QStringLiteral("즉시");
  return {};
}

QString summary(const Rule& r) {
  QStringList t, a;
  for (const QString& x : r.triggers) t << (x == QLatin1String("camera.io") ? triggerLabel(r, x) : triggerShort(x));
  for (const Action& x : r.actions) a << actionShort(x);
  const QString left = t.isEmpty() ? QStringLiteral("트리거 없음") : t.join(QStringLiteral(" · "));
  const QString right = a.isEmpty() ? QStringLiteral("동작 없음") : a.join(QStringLiteral(" · "));
  return QStringLiteral("%1 → %2").arg(left, right);
}

bool matches(const Rule& r, const QString& text) {
  const QString q = text.trimmed();
  return q.isEmpty() || r.name.contains(q, Qt::CaseInsensitive) || summary(r).contains(q, Qt::CaseInsensitive);
}

// ---------------------------------------------------------------- 검증

QList<Issue> validate(const Rule& r, const QList<Rule>& others) {
  QList<Issue> out;
  const QString name = r.name.trimmed();
  if (name.isEmpty()) out << Issue{QStringLiteral("name"), QStringLiteral("이름을 입력하세요")};
  else if (name.size() > 64) out << Issue{QStringLiteral("name"), QStringLiteral("이름은 64자까지입니다")};
  else
    for (const Rule& o : others)
      if (o.id != r.id && o.name.trimmed().compare(name, Qt::CaseInsensitive) == 0) {
        out << Issue{QStringLiteral("name"), QStringLiteral("같은 이름의 규칙이 이미 있습니다")};
        break;
      }
  if (r.triggers.isEmpty()) out << Issue{QStringLiteral("triggers"), QStringLiteral("트리거를 하나 이상 고르세요")};
  if (r.scope.empty()) out << Issue{QStringLiteral("scope"), QStringLiteral("카메라 범위를 고르세요")};
  if (!r.schedule.always) {
    if (r.schedule.days.isEmpty()) out << Issue{QStringLiteral("schedule"), QStringLiteral("요일을 하나 이상 고르세요")};
  }
  if (r.actions.isEmpty()) out << Issue{QStringLiteral("actions"), QStringLiteral("동작을 하나 이상 더하세요")};
  for (int i = 0; i < r.actions.size(); ++i) {
    const Action& a = r.actions[i];
    const QString field = QStringLiteral("action-%1").arg(i);
    const QString where = QStringLiteral("동작 %1 %2: ").arg(i + 1).arg(actionLabel(a.type));
    if ((a.type == QLatin1String("preset") || a.type == QLatin1String("relay")) && a.camera.isEmpty())
      out << Issue{field, where + QStringLiteral("카메라를 고르세요")};
    if (a.type == QLatin1String("preset") && a.preset.trimmed().isEmpty()) out << Issue{field, where + QStringLiteral("프리셋 번호를 입력하세요")};
    if (a.type == QLatin1String("relay") && a.output.trimmed().isEmpty()) out << Issue{field, where + QStringLiteral("출력 번호를 입력하세요")};
    if (a.type == QLatin1String("record") && (a.pre_s < 0 || a.post_s < 1))
      out << Issue{field, where + QStringLiteral("사후 녹화는 1초 이상입니다")};
    if (a.type == QLatin1String("webhook")) {
      const QUrl u(a.url.trimmed(), QUrl::StrictMode);
      if (!u.isValid() || u.host().isEmpty() || (u.scheme() != QLatin1String("https") && u.scheme() != QLatin1String("http")))
        out << Issue{field, where + QStringLiteral("주소는 https://… 형식이어야 합니다")};
    }
    if (a.type == QLatin1String("notify") && a.to.trimmed().isEmpty()) out << Issue{field, where + QStringLiteral("받는 사람을 입력하세요")};
  }
  return out;
}

// ---------------------------------------------------------------- 시험 실행

TestEvent pickTestEvent(const Rule& r, const json& events, const Directory& dir, qint64 now_us) {
  const json* list = listIn(events, {"events", "items"});
  const TestEvent* best_type = nullptr;
  TestEvent type_only;
  if (list) {
    // 서버는 최근 것부터 준다고 가정하지 않는다 — 가장 늦은 시각을 고른다
    TestEvent best;
    for (const json& j : *list) {
      if (!j.is_object()) continue;
      TestEvent e;
      // 서버 이벤트 이름 → 규칙 트리거 이름(서버 rule_engine canonical 과 같은 대응: motion → camera.motion · input → camera.io)
      e.type = jstr(j, "type");
      if (e.type == QLatin1String("motion")) e.type = QStringLiteral("camera.motion");
      else if (e.type == QLatin1String("input")) e.type = QStringLiteral("camera.io");
      e.camera = jstr(j, "camera_id");
      e.object = jstr(j.value("data", json::object()), "object");  // 객체는 이벤트 data.object(PRD 이벤트 규칙 줄)
      e.at_us = ji64(j, "start_us");
      if (const qint64 end = ji64(j, "end_us", 0); end > e.at_us) e.duration_us = end - e.at_us;
      e.real = true;
      if (!r.triggers.contains(e.type)) continue;
      if (scopeIncludes(r.scope, dir, e.camera)) {
        if (e.at_us >= best.at_us) best = e;
      } else if (e.at_us >= type_only.at_us) {
        type_only = e;
        best_type = &type_only;
      }
    }
    if (best.real) return best;
  }
  if (best_type) return *best_type;
  TestEvent made;
  made.type = r.triggers.isEmpty() ? QString() : r.triggers.front();
  QList<QString> cams = camerasIn(r.scope, dir).values();
  std::sort(cams.begin(), cams.end(), [&dir](const QString& a, const QString& b) { return dir.cameraName(a) < dir.cameraName(b); });
  made.camera = cams.isEmpty() ? QString() : cams.front();
  made.at_us = now_us;
  return made;
}

QString testEventText(const TestEvent& ev, const Directory& dir, const QTimeZone& zone) {
  QStringList parts;
  parts << (ev.camera.isEmpty() ? QStringLiteral("카메라 없음") : dir.cameraName(ev.camera));
  parts << (ev.type.isEmpty() ? QStringLiteral("트리거 없음") : triggerShort(ev.type));
  if (!ev.object.isEmpty()) parts << objectLabel(ev.object);
  if (ev.duration_us >= 0) parts << QStringLiteral("%1초").arg((ev.duration_us + 500'000) / 1'000'000);
  parts << QDateTime::fromMSecsSinceEpoch(ev.at_us / 1000, zone).toString(QStringLiteral("HH:mm"));
  return parts.join(QStringLiteral(" · "));
}

QString savedAtText(qint64 at_us, qint64 now_us, const QTimeZone& zone) {
  if (at_us <= 0) return {};
  const QDateTime at = QDateTime::fromMSecsSinceEpoch(at_us / 1000, zone);
  const QDateTime now = QDateTime::fromMSecsSinceEpoch(now_us / 1000, zone);
  return at.date() == now.date() ? at.toString(QStringLiteral("HH:mm")) : at.toString(QStringLiteral("MM-dd HH:mm"));
}

TestResult dryRun(const Rule& r, const TestEvent& ev, const Directory& dir, const QTimeZone& zone) {
  TestResult out;
  const bool trig = !ev.type.isEmpty() && r.triggers.contains(ev.type);
  out.steps << TestStep{QStringLiteral("트리거 일치"), ev.type.isEmpty() ? QStringLiteral("트리거 없음") : triggerKind(ev.type).label, trig};
  const bool cam = !ev.camera.isEmpty() && scopeIncludes(r.scope, dir, ev.camera);
  out.steps << TestStep{QStringLiteral("카메라"),
                        QStringLiteral("%1 · %2").arg(ev.camera.isEmpty() ? QStringLiteral("—") : dir.cameraName(ev.camera), scopeText(r.scope, dir)),
                        cam};
  const QDateTime local = QDateTime::fromMSecsSinceEpoch(ev.at_us / 1000, zone);
  const bool when = inSchedule(r.schedule, local);
  out.steps << TestStep{QStringLiteral("시간"),
                        QStringLiteral("%1 %2 · %3")
                            .arg(dayName(local.date().dayOfWeek()), local.toString(QStringLiteral("HH:mm")), scheduleText(r.schedule)),
                        when};
  bool extras = true;
  for (const QString& key : extraConditions()) {
    if (!hasExtra(r, key)) continue;
    TestStep s{extraLabel(key), extraText(r, key), true};
    if (key == QLatin1String("object") && !ev.object.isEmpty()) {
      s.ok = ev.object == r.object;
      s.note = QStringLiteral("%1 · 이벤트 %2").arg(extraText(r, key), objectLabel(ev.object));
    } else if (key == QLatin1String("duration") && ev.duration_us >= 0) {
      s.ok = ev.duration_us >= qint64(r.min_duration_s) * 1'000'000;
      s.note = QStringLiteral("%1 · 이벤트 %2초").arg(extraText(r, key)).arg(ev.duration_us / 1'000'000);
    } else if (key == QLatin1String("armed")) {
      // 무장 상태는 관제석이 켜는 모드라 클라이언트가 지금 값을 모른다 — 시험에서만 통과로 보고 ▲ 로 표시한다
      s.warn = true;
      s.note = QStringLiteral("지금 꺼짐 · 시험에서만 통과");
      out.warned = true;
    }
    extras = extras && s.ok;
    out.steps << s;
  }
  out.pass = trig && cam && when && extras;
  if (!out.pass) out.warned = false;
  return out;
}

QHash<QString, RuleStats> statsFromAlarms(const json& body, qint64 from_us) {
  QHash<QString, RuleStats> out;
  const json* list = listIn(body, {"alarms", "items"});
  if (!list) return out;
  for (const json& a : *list) {
    if (!a.is_object()) continue;
    const QString rule = jstr(a, "rule_id");
    if (rule.isEmpty() || ji64(a, "opened_us", from_us) < from_us) continue;
    RuleStats& s = out[rule];
    ++s.alarms;
    s.fired += std::max<int>(1, static_cast<int>(ji64(a, "count", 1)));
    if (jstr(a, "state") == QLatin1String("false_alarm")) ++s.falses;
  }
  return out;
}

}  // namespace nvr::client::screens::rules
