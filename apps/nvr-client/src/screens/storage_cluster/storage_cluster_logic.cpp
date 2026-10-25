#include "screens/storage_cluster/storage_cluster_logic.h"

#include <algorithm>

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
  v.capacity_bytes = jnum(j, "capacity_bytes");
  v.used_bytes = jnum(j, "used_bytes");
  v.max_use_pct = static_cast<int>(jint(j, "max_use_pct", 95));
  v.reserve_gb = static_cast<int>(jint(j, "reserve_gb", 20));
  v.state_us = jint(j, "state_us");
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

bool isLastRecordVolume(const QList<Volume>& all, const QString& id) {
  int writable = 0;
  bool self = false;
  for (const Volume& v : all)
    if (v.role == QLatin1String("record") && v.state == QLatin1String("active")) {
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
  // 용량을 모르면(볼륨 목록이 없음) 줄이지 않는다 — 예상은 설정과 같다
  const double ratio = e.shortfall ? usable / e.need : 1.0;
  for (const RetentionInput& c : cams) e.est_days << (c.kbps > 0 ? c.days * ratio : -1.0);
  return e;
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

}  // namespace nvr::client::screens::storage_cluster
