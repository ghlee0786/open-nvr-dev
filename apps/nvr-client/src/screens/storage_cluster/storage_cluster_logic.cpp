#include "screens/storage_cluster/storage_cluster_logic.h"

#include <algorithm>
#include <utility>

#include <QHash>
#include <QLocale>
#include <QUrl>

#include "common/json_util.h"

namespace nvr::client::screens::storage_cluster {

using nlohmann::json;

QString jstr(const json& j, const char* key) {
  if (!j.is_object() || !j.contains(key)) return {};
  const json& v = j.at(key);
  if (v.is_string()) return qs(v.get<std::string>());
  if (v.is_number_integer()) return QString::number(v.get<qint64>());  // 볼륨 id 는 정수(recindex.db)
  return {};
}
double jnum(const json& j, const char* key, double def) {
  return j.is_object() && j.contains(key) && j.at(key).is_number() ? j.at(key).get<double>() : def;
}
qint64 jint(const json& j, const char* key, qint64 def) {
  return j.is_object() && j.contains(key) && j.at(key).is_number() ? j.at(key).get<qint64>() : def;
}
json field(const json& j, const char* key) { return j.is_object() && j.contains(key) ? j.at(key) : json(); }

Volume volumeFromJson(const json& j) {
  Volume v;
  v.id = jstr(j, "id");
  v.path = jstr(j, "path");
  v.role = jstr(j, "role");
  v.state = jstr(j, "state");
  if (v.state.isEmpty()) v.state = QStringLiteral("active");
  v.node = jstr(j, "node");
  // 서버 GET /storage/volumes 는 total_bytes · free_bytes(routes_storage.cpp — 용량을 못 읽으면 null). capacity_bytes ·
  // used_bytes 는 디자인 캔버스 · 앞선 가짜 서버 모양이다.
  if (const double total = jnum(j, "total_bytes"); total > 0) {
    v.capacity_bytes = total;
    if (const double free = jnum(j, "free_bytes", -1); free >= 0) v.used_bytes = total - free;
  } else {
    v.capacity_bytes = jnum(j, "capacity_bytes");
    v.used_bytes = jnum(j, "used_bytes");
  }
  v.max_use_pct = static_cast<int>(jint(j, "max_use_pct", 95));
  v.reserve_gb = static_cast<int>(jint(j, "reserve_gb", 20));
  v.state_us = jint(j, "state_us");
  v.pruning = j.is_object() && j.contains("pruning") && j.at("pruning").is_boolean() && j.at("pruning").get<bool>();
  v.write_bps = jnum(j, "write_bps");
  v.queued = jint(j, "queued", -1);
  if (j.is_object() && j.contains("cameras") && j.at("cameras").is_array())
    for (const json& c : j.at("cameras")) {
      if (c.is_string()) v.cameras << qs(c.get<std::string>());
      else if (c.is_number_integer()) v.cameras << QString::number(c.get<qint64>());
    }
  v.raid = jstr(j, "raid");
  return v;
}

QList<Volume> volumesFromJson(const json& arr) {
  QList<Volume> out;
  if (!arr.is_array()) return out;
  for (const json& j : arr) out << volumeFromJson(j);
  return out;
}

QString volumeRoleName(const QString& role) {
  if (role == QLatin1String("record")) return QStringLiteral("녹화");
  if (role == QLatin1String("event")) return QStringLiteral("이벤트");
  if (role == QLatin1String("spare")) return QStringLiteral("핫 스페어");
  return role;
}

QString volumeStateText(const QString& state) {
  if (state == QLatin1String("active")) return QStringLiteral("✓ 정상");
  if (state == QLatin1String("draining")) return QStringLiteral("▲ 비우는 중");
  if (state == QLatin1String("drained")) return QStringLiteral("○ 쓰기 멈춤");
  if (state == QLatin1String("offline")) return QStringLiteral("✕ 연결 안 됨");
  if (state == QLatin1String("failed")) return QStringLiteral("✕ 고장");
  return state;
}

double usedPct(const Volume& v) {
  if (v.capacity_bytes <= 0) return 0;
  return std::clamp(v.used_bytes * 100.0 / v.capacity_bytes, 0.0, 100.0);
}

namespace {

// 한 단위 안의 숫자 — 1 미만은 소수 둘째, 100 미만은 첫째, 그 위는 정수. 끝의 0 은 뗀다(36.0 → 36)
QString compact(double n) {
  QString s = QString::number(n, 'f', n < 1 ? 2 : n < 100 ? 1 : 0);
  if (s.contains(QLatin1Char('.'))) {
    while (s.endsWith(QLatin1Char('0'))) s.chop(1);
    if (s.endsWith(QLatin1Char('.'))) s.chop(1);
  }
  return s;
}

std::pair<double, QString> unitFor(double bytes) {
  if (bytes >= 1e12) return {1e12, QStringLiteral("TB")};
  if (bytes >= 1e9) return {1e9, QStringLiteral("GB")};
  return {1e6, QStringLiteral("MB")};
}

}  // namespace

VolumeStatus volumeStatus(const Volume& v) {
  if (v.state == QLatin1String("offline")) return {QStringLiteral("○ 알 수 없음"), QStringLiteral("idle")};
  if (v.state == QLatin1String("failed")) return {QStringLiteral("✕ 고장"), QStringLiteral("bad")};
  if (v.state == QLatin1String("draining")) return {QStringLiteral("▲ 비우는 중 · 열린 파일 닫는 중"), QStringLiteral("warn")};
  if (v.state == QLatin1String("drained")) return {QStringLiteral("○ 쓰기 멈춤 · 읽기 전용"), QStringLiteral("idle")};
  if (v.state != QLatin1String("active")) return {v.state, QStringLiteral("idle")};
  if (v.role == QLatin1String("spare")) return {QStringLiteral("○ 대기 · 고장 시 자동 전환"), QStringLiteral("idle")};
  if (v.pruning || (v.capacity_bytes > 0 && usedPct(v) >= v.max_use_pct))
    return {QStringLiteral("▲ 오래된 것부터 삭제 중"), QStringLiteral("warn")};
  QString text = QStringLiteral("● 정상");
  if (v.write_bps > 0) text += QStringLiteral(" · 쓰기 %1 MB/s").arg(compact(v.write_bps / 1e6));
  if (v.queued >= 0) text += QStringLiteral(" · 수신 대기 %1").arg(v.queued);
  return {text, QStringLiteral("ok")};
}

QString volumeRoleLine(const Volume& v) {
  if (!v.raid.isEmpty()) return QStringLiteral("%1 · %2").arg(volumeRoleName(v.role), v.raid);
  if (v.capacity_bytes <= 0) return volumeRoleName(v.role);
  const auto [div, unit] = unitFor(v.capacity_bytes);
  return QStringLiteral("%1 · %2 %3").arg(volumeRoleName(v.role), compact(v.capacity_bytes / div), unit);
}

QString volumeUsageText(const Volume& v) {
  if (v.capacity_bytes <= 0) return QStringLiteral("용량 모름");
  if (v.role == QLatin1String("spare") && v.used_bytes <= 0) return QStringLiteral("대기");
  const auto [div, unit] = unitFor(v.capacity_bytes);
  return QStringLiteral("%1 / %2 %3 · %4%").arg(compact(v.used_bytes / div), compact(v.capacity_bytes / div), unit).arg(usedPct(v), 0, 'f', 0);
}

QStringList volumeNodes(const QList<Volume>& all) {
  QStringList out;
  for (const Volume& v : all)
    if (!v.node.isEmpty() && !out.contains(v.node)) out << v.node;
  return out;
}

bool nodeOffline(const QList<Volume>& all, const QString& node) {
  bool any = false;
  for (const Volume& v : all) {
    if (v.node != node) continue;
    if (v.state != QLatin1String("offline")) return false;
    any = true;
  }
  return any;
}

QString groupedNumber(qint64 n) { return QLocale(QLocale::English).toString(n); }

bool isLastRecordVolume(const QList<Volume>& all, const QString& id) {
  // 노드마다 따로 녹화한다 — 같은 노드의 녹화 볼륨만 센다
  QString node;
  for (const Volume& v : all)
    if (v.id == id) node = v.node;
  int writable = 0;
  bool self = false;
  for (const Volume& v : all)
    if (v.node == node && v.role == QLatin1String("record") && v.state == QLatin1String("active")) {
      ++writable;
      self = self || v.id == id;
    }
  return self && writable == 1;
}

QString formatBytes(double bytes) {
  if (bytes >= 1e12) return QStringLiteral("%1 TB").arg(bytes / 1e12, 0, 'f', 2);
  if (bytes >= 1e9) return QStringLiteral("%1 GB").arg(bytes / 1e9, 0, 'f', 1);
  return QStringLiteral("%1 MB").arg(bytes / 1e6, 0, 'f', 0);
}

double bytesPerDay(double kbps) { return kbps * 1000.0 / 8.0 * 86400.0; }

double usableRecordBytes(const QList<Volume>& all) {
  double sum = 0;
  for (const Volume& v : all)
    if (v.role == QLatin1String("record") && v.state == QLatin1String("active"))
      sum += v.capacity_bytes * v.max_use_pct / 100.0;
  return sum;
}

RetentionEstimate estimateRetention(const QList<RetentionInput>& cams, double usable) {
  RetentionEstimate e;
  e.usable = usable;
  for (const RetentionInput& c : cams) {
    const double day = bytesPerDay(c.kbps);
    e.per_day += day;
    e.need += day * c.days;
  }
  e.shortfall = usable > 0 && e.need > usable;
  // 예상 = 설정 일수 × (쓸 수 있는 용량 / 필요량) — 넉넉하면 설정보다 길고(✓ 34일), 모자라면 짧다(▲ 26일).
  // 용량을 모르면(볼륨 목록이 없음) 설정과 같게 둔다.
  const double ratio = usable > 0 && e.need > 0 ? usable / e.need : 1.0;
  for (const RetentionInput& c : cams) e.est_days << (c.kbps > 0 ? c.days * ratio : -1.0);
  return e;
}

RetentionEstimate estimateRetention(const QList<RetentionInput>& cams, const QList<Volume>& volumes) {
  // 녹화 볼륨 묶음 — 배정 목록이 있는 볼륨은 저마다 하나, 없는 볼륨은 모두 함께(pool)
  struct Group {
    double usable = 0, write_day = 0;
    QList<int> members;
  };
  QList<Group> groups;
  Group pool;
  QHash<QString, int> owner;
  for (const Volume& v : volumes) {
    if (v.role != QLatin1String("record") || v.state != QLatin1String("active")) continue;
    const double usable = v.capacity_bytes * v.max_use_pct / 100.0;
    const double write_day = std::max(0.0, v.write_bps) * 86400.0;
    if (v.cameras.isEmpty()) {
      pool.usable += usable;
      pool.write_day += write_day;
      continue;
    }
    for (const QString& c : v.cameras)
      if (!owner.contains(c)) owner.insert(c, static_cast<int>(groups.size()));
    groups << Group{usable, write_day, {}};
  }
  for (int i = 0; i < cams.size(); ++i) {
    const auto it = owner.constFind(cams[i].camera);
    if (it != owner.cend()) groups[*it].members << i;
    else pool.members << i;
  }
  RetentionEstimate e;
  e.usable = usableRecordBytes(volumes);
  // 배정을 모르는 카메라가 있는데 배정 목록 없는 녹화 볼륨이 없으면 — 녹화 용량 전체를 함께 쓴다고 본다(어림)
  if (!pool.members.isEmpty() && pool.usable <= 0 && !groups.isEmpty()) {
    pool.usable = e.usable;
    pool.write_day = 0;
  }
  groups << pool;
  for (int i = 0; i < cams.size(); ++i) e.est_days << -1.0;
  for (const Group& g : groups) {
    if (g.members.isEmpty()) continue;
    double day_sum = 0, need = 0;
    for (int i : g.members) {
      const double d = bytesPerDay(cams[i].kbps);
      day_sum += d;
      need += d * cams[i].days;
    }
    // 볼륨의 실측 쓰기 속도가 카메라 비트레이트 합보다 크면 그것이 실제 채움 속도다
    if (g.write_day > day_sum) {
      if (day_sum > 0) need *= g.write_day / day_sum;
      day_sum = g.write_day;
    }
    e.per_day += day_sum;
    e.need += need;
    if (g.usable > 0 && need > g.usable) e.shortfall = true;
    const double ratio = g.usable > 0 && need > 0 ? g.usable / need : 1.0;
    for (int i : g.members) e.est_days[i] = cams[i].kbps > 0 ? cams[i].days * ratio : -1.0;
  }
  return e;
}

QString sessionLinkText(const QString& node, const QString& url) {
  const QUrl u(url);
  const bool tls = u.scheme() == QLatin1String("https");
  return QStringLiteral("%1 · %2").arg(node.isEmpty() ? u.host() : node, tls ? QStringLiteral("TLS") : QStringLiteral("평문(개발)"));
}

// ---------------------------------------------------------------- 이중화

QList<NodeView> nodesFromStatus(const json& status) {
  QList<NodeView> out;
  if (!status.is_object()) return out;
  NodeView self;
  self.id = jstr(status, "node");
  self.name = jstr(status, "name");
  self.role = jstr(status, "role");
  self.url = jstr(status, "url");
  self.epoch = jint(status, "epoch");
  self.oplog_seq = jint(status, "oplog_seq");
  self.self = true;
  self.raw = status;
  out << self;
  if (status.contains("peers") && status.at("peers").is_array())
    for (const json& p : status.at("peers")) {
      NodeView n;
      n.id = jstr(p, "node");
      n.name = jstr(p, "name");
      n.role = jstr(p, "role");
      n.url = jstr(p, "url");
      n.epoch = jint(p, "epoch");
      n.oplog_seq = jint(p, "oplog_seq");
      n.last_ok_us = jint(p, "last_ok_us");
      n.raw = p;
      out << n;
    }
  return out;
}

QString nodeRoleText(const QString& role) {
  if (role == QLatin1String("active")) return QStringLiteral("● ACTIVE");
  if (role == QLatin1String("standby")) return QStringLiteral("○ STANDBY");
  if (role == QLatin1String("candidate")) return QStringLiteral("↻ CANDIDATE");
  if (role == QLatin1String("fenced")) return QStringLiteral("◇ FENCED");
  if (role == QLatin1String("syncing")) return QStringLiteral("↻ SYNCING");
  return role.isEmpty() ? QStringLiteral("? 모름") : QStringLiteral("? %1").arg(role.toUpper());
}

double replicationLagSeconds(const json& status, qint64 now_us) {
  const json repl = status.is_object() && status.contains("replication") ? status.at("replication") : json();
  if (repl.is_object() && repl.contains("lag_ms") && repl.at("lag_ms").is_number()) return repl.at("lag_ms").get<double>() / 1000.0;
  // Active 는 스스로 당겨 오지 않는다 — 지연은 피어의 seq 차이로만 본다
  if (jstr(status, "role") != QLatin1String("standby")) return -1;
  const qint64 ok = jint(repl, "last_ok_us");
  if (ok <= 0) return -1;
  return std::max<double>(0, (now_us - ok) / 1e6);
}

qint64 replicationLagSeq(const json& status) {
  if (!status.is_object()) return -1;
  if (jstr(status, "role") == QLatin1String("standby")) {
    const json repl = status.contains("replication") ? status.at("replication") : json();
    return repl.is_object() && repl.contains("lag_seq") && repl.at("lag_seq").is_number() ? repl.at("lag_seq").get<qint64>() : -1;
  }
  qint64 worst = -1;
  const qint64 own = jint(status, "oplog_seq");
  if (status.contains("peers") && status.at("peers").is_array())
    for (const json& p : status.at("peers"))
      if (jstr(p, "role") == QLatin1String("standby")) worst = std::max(worst, std::max<qint64>(0, own - jint(p, "oplog_seq")));
  return worst;
}

QList<HistoryRow> historyFromJson(const json& arr) {
  QList<HistoryRow> out;
  if (!arr.is_array()) return out;
  for (const json& j : arr) {
    HistoryRow r;
    r.at_us = jint(j, "at_us");
    r.kind = jstr(j, "kind");
    r.mode = jstr(j, "mode");
    r.from = jstr(j, "from");
    r.to = jstr(j, "to");
    r.cause = jstr(j, "cause");
    r.epoch = jint(j, "epoch");
    r.detect_ms = static_cast<int>(jint(j, "detect_ms"));
    r.resume_ms = static_cast<int>(jint(j, "resume_ms"));
    r.gap_cameras = static_cast<int>(jint(j, "gap_cameras"));
    r.gap_avg_ms = static_cast<int>(jint(j, "gap_avg_ms"));
    out << r;
  }
  // 최근 것이 위
  std::sort(out.begin(), out.end(), [](const HistoryRow& a, const HistoryRow& b) { return a.at_us > b.at_us; });
  return out;
}

QString historyKindText(const HistoryRow& r) {
  const QString dir = QStringLiteral("%1→%2").arg(r.from, r.to);
  if (r.kind == QLatin1String("failover")) return QStringLiteral("자동 장애 조치 %1").arg(dir);
  if (r.kind == QLatin1String("force")) return QStringLiteral("강제 단독 운영 %1").arg(dir);
  if (r.mode == QLatin1String("immediate")) return QStringLiteral("수동 · 즉시 넘기기 %1").arg(dir);
  return QStringLiteral("수동 · 겹쳐 넘기기 %1").arg(dir);
}

QString historyGapText(const HistoryRow& r) {
  if (r.gap_cameras <= 0) return QStringLiteral("✓ 0초");
  return QStringLiteral("▲ %1대 · 평균 %2초").arg(r.gap_cameras).arg(r.gap_avg_ms / 1000.0, 0, 'f', 1);
}

QList<GapRow> switchoverGapRows(const json& placement, bool overlap) {
  const bool known = placement.is_object();
  auto count = [&](const char* key) { return known && placement.contains(key) ? static_cast<int>(jint(placement, key)) : -1; };
  const int dual = count("dual"), failover = count("failover"), limited = count("session_limited");
  // 겹쳐 넘기기: 새 노드가 먼저 녹화를 시작한다(공백 0). 카메라 세션 한도로 겹칠 수 없는 카메라만 즉시 옮긴다(연결 + 첫 I-frame).
  if (overlap)
    return {{QStringLiteral("이중 녹화"), dual, QStringLiteral("✓ 0초"), false},
            {QStringLiteral("장애 조치 · 겹침 가능"), failover >= 0 && limited >= 0 ? failover - limited : -1, QStringLiteral("✓ 0초"), false},
            {QStringLiteral("세션 한도로 즉시 이전"), limited, QStringLiteral("▲ 1.5~2.5초"), true}};
  return {{QStringLiteral("이중 녹화"), dual, QStringLiteral("✓ 0초"), false},
          {QStringLiteral("장애 조치"), failover, QStringLiteral("▲ 1.5~2.5초"), true},
          {QStringLiteral("GOP 2초 카메라"), count("gop_long"), QStringLiteral("▲ 최대 3초"), true}};
}

QString switchoverAckText(const json& placement, bool overlap) {
  const int n = static_cast<int>(jint(placement, overlap ? "session_limited" : "failover", -1));
  const QString who = n >= 0 ? QStringLiteral("%1대에").arg(n) : QStringLiteral("일부 카메라에");
  return overlap ? QStringLiteral("%1 최대 2.5초 공백이 생기는 것을 확인했습니다").arg(who)
                 : QStringLiteral("%1 최대 3초 공백이 생기는 것을 확인했습니다").arg(who);
}

}  // namespace nvr::client::screens::storage_cluster
