#include "screens/roles/roles_logic.h"

#include <algorithm>
#include <functional>

#include <QHash>
#include <QRegularExpression>
#include <QSet>

#include "common/json_util.h"

namespace nvr::client::screens::roles {

using nlohmann::json;

namespace {

QString jstr(const json& j, const char* key) {
  return j.is_object() && j.contains(key) && j.at(key).is_string() ? qs(j.at(key).get<std::string>()) : QString();
}
int jint(const json& j, const char* key, int def) {
  return j.is_object() && j.contains(key) && j.at(key).is_number() ? j.at(key).get<int>() : def;
}
QStringList jstrings(const json& j, const char* key) {
  QStringList out;
  if (j.is_object() && j.contains(key) && j.at(key).is_array())
    for (const json& v : j.at(key))
      if (v.is_string()) out << qs(v.get<std::string>());
  return out;
}

// 전체(all) 규칙은 target 과 관계없이 모든 카메라에 맞는다 — 서버 판정과 같게 scope 만 본다
bool sameScope(const Rule& rule, const QString& scope, const QString& target) {
  return rule.scope == scope && (scope == QLatin1String("all") || rule.target == target);
}

Mark ownMark(const RoleDraft& r, const MatrixRow& row, int bit) {
  if (r.denyOf(row.scope, row.target) & permBit(bit)) return Mark::Deny;
  if (r.allowOf(row.scope, row.target) & permBit(bit)) return Mark::Allow;
  return Mark::None;
}

QString playbackName(int hours) { return hours <= 0 ? QStringLiteral("제한 없음") : QStringLiteral("최근 %1시간").arg(hours); }
QString limitName(int n) { return n <= 0 ? QStringLiteral("제한 없음") : QString::number(n); }
// 0 = 제한 없음. 새 값이 더 좁으면 축소
bool tighter(int from, int to) { return to > 0 && (from <= 0 || to < from); }

}  // namespace

QString permName(int bit) {
  static const char* const names[kPermCount] = {"라이브", "재생", "내보내기", "PTZ", "오디오", "말하기", "이벤트", "설정", "마스킹 해제", "북마크"};
  return bit >= 0 && bit < kPermCount ? QString::fromUtf8(names[bit]) : QString();
}

quint32 RoleDraft::allowOf(const QString& scope, const QString& target) const {
  quint32 bits = 0;
  for (const Rule& rule : rules)
    if (sameScope(rule, scope, target)) bits |= rule.allow;
  return bits;
}

quint32 RoleDraft::denyOf(const QString& scope, const QString& target) const {
  quint32 bits = 0;
  for (const Rule& rule : rules)
    if (sameScope(rule, scope, target)) bits |= rule.deny;
  return bits;
}

RoleDraft roleFromJson(const json& j) {
  RoleDraft r;
  r.id = jstr(j, "id");
  r.name = jstr(j, "name");
  r.builtin = j.is_object() && j.contains("builtin") && j.at("builtin").is_boolean() && j.at("builtin").get<bool>();
  r.global = jstrings(j, "global");
  r.global.sort();
  if (j.is_object() && j.contains("camera_rules") && j.at("camera_rules").is_array()) {
    for (const json& c : j.at("camera_rules")) {
      Rule rule{jstr(c, "scope"), jstr(c, "target"), static_cast<quint32>(jint(c, "allow", 0)), static_cast<quint32>(jint(c, "deny", 0))};
      if (rule.scope == QLatin1String("all")) rule.target.clear();
      // 같은 대상의 규칙이 여럿이면 하나로 합친다(서버도 합쳐서 판정한다)
      auto it = std::find_if(r.rules.begin(), r.rules.end(), [&](const Rule& x) { return sameScope(x, rule.scope, rule.target); });
      if (it == r.rules.end()) {
        r.rules << rule;
      } else {
        it->allow |= rule.allow;
        it->deny |= rule.deny;
      }
    }
  }
  r.playback_limit_hours = jint(j, "playback_limit_hours", 0);
  r.ptz_priority = jint(j, "ptz_priority", 50);
  r.session_limit = jint(j, "session_limit", 0);
  r.allowed_ips = jstrings(j, "allowed_ips");
  if (hasLockPolicy(j)) {
    r.lock.lock_mode = jstr(j, "lock_mode");
    r.lock.idle_lock_minutes = jint(j, "idle_lock_minutes", 30);
    if (j.contains("work_hours")) r.lock.work_hours = jstr(j, "work_hours");
  }
  return r;
}

json roleToJson(const RoleDraft& r, bool with_lock) {
  json rules = json::array();
  for (const Rule& rule : r.rules)
    rules.push_back({{"scope", ss(rule.scope)}, {"target", ss(rule.target)}, {"allow", rule.allow}, {"deny", rule.deny}});
  json global = json::array();
  for (const QString& g : r.global) global.push_back(ss(g));
  json ips = json::array();
  for (const QString& ip : r.allowed_ips) ips.push_back(ss(ip));
  json out = {{"name", ss(r.name)},
              {"global", global},
              {"camera_rules", rules},
              {"playback_limit_hours", r.playback_limit_hours},
              {"ptz_priority", r.ptz_priority},
              {"session_limit", r.session_limit},
              {"allowed_ips", ips}};
  if (with_lock) {
    out["lock_mode"] = ss(r.lock.lock_mode);
    out["idle_lock_minutes"] = r.lock.idle_lock_minutes;
    out["work_hours"] = ss(r.lock.work_hours);
  }
  return out;
}

bool hasLockPolicy(const json& role) { return role.is_object() && role.contains("lock_mode"); }

QList<MatrixRow> buildRows(const json& regions, const json& groups, const json& cameras) {
  QList<MatrixRow> rows;
  rows << MatrixRow{QStringLiteral("all"), QString(), QStringLiteral("전체 카메라"), 0, {}};

  auto sorted = [](const json& list) {
    std::vector<json> v;
    if (list.is_array()) v.assign(list.begin(), list.end());
    std::stable_sort(v.begin(), v.end(), [](const json& a, const json& b) {
      const int sa = jint(a, "sort", 0), sb = jint(b, "sort", 0);
      return sa != sb ? sa < sb : jstr(a, "name") < jstr(b, "name");
    });
    return v;
  };
  const std::vector<json> region_list = sorted(regions);
  const std::vector<json> camera_list = sorted(cameras);
  QSet<QString> region_ids;
  for (const json& r : region_list) region_ids.insert(jstr(r, "id"));

  // 카메라 → 소속 그룹(그룹 구성원 목록이 기준)
  QHash<QString, QStringList> groups_of;
  const std::vector<json> group_list = sorted(groups);
  for (const json& g : group_list)
    for (const QString& cam : jstrings(g, "members")) groups_of[cam] << jstr(g, "id");

  QList<int> camera_rows;
  auto addCameras = [&](const QString& region, int depth, const QList<int>& parents) {
    for (const json& c : camera_list) {
      const QString cr = jstr(c, "region_id");
      const bool here = region.isEmpty() ? (cr.isEmpty() || !region_ids.contains(cr)) : cr == region;
      if (!here) continue;
      camera_rows << rows.size();
      rows << MatrixRow{QStringLiteral("camera"), jstr(c, "id"), jstr(c, "name"), depth, parents};
    }
  };
  QSet<QString> seen;  // 부모 관계가 돌아도 멈춘다
  std::function<void(const QString&, int, QList<int>)> addRegion = [&](const QString& parent, int depth, QList<int> parents) {
    for (const json& r : region_list) {
      const QString id = jstr(r, "id");
      const QString pid = jstr(r, "parent_id");
      const bool child = parent.isEmpty() ? (pid.isEmpty() || !region_ids.contains(pid)) : pid == parent;
      if (!child || seen.contains(id)) continue;
      seen.insert(id);
      const int index = rows.size();
      rows << MatrixRow{QStringLiteral("region"), id, jstr(r, "name"), depth, parents};
      QList<int> mine = parents;
      mine.prepend(index);
      addRegion(id, depth + 1, mine);
      addCameras(id, depth + 1, mine);
    }
  };
  addRegion(QString(), 1, {0});
  addCameras(QString(), 1, {0});

  QHash<QString, int> group_row;
  for (const json& g : group_list) {
    group_row[jstr(g, "id")] = rows.size();
    rows << MatrixRow{QStringLiteral("group"), jstr(g, "id"), QStringLiteral("그룹 · %1").arg(jstr(g, "name")), 0, {0}};
  }
  for (int i : camera_rows)
    for (const QString& g : groups_of.value(rows[i].target))
      if (group_row.contains(g)) rows[i].parents << group_row.value(g);
  return rows;
}

Decision decide(const RoleDraft& r, const QList<MatrixRow>& rows, int row, int bit) {
  if (row < 0 || row >= rows.size()) return {};
  QList<int> chain{row};
  chain << rows[row].parents;
  for (int k : chain)
    if (ownMark(r, rows[k], bit) == Mark::Deny) return {Mark::Deny, k};
  for (int k : chain)
    if (ownMark(r, rows[k], bit) == Mark::Allow) return {Mark::Allow, k};
  return {};
}

Cell cellOf(const RoleDraft& r, const QList<MatrixRow>& rows, int row, int bit) {
  Cell c;
  if (row < 0 || row >= rows.size()) return c;
  c.own = ownMark(r, rows[row], bit);
  for (Mark want : {Mark::Deny, Mark::Allow})
    for (int k : rows[row].parents)
      if (c.inherited == Mark::None && ownMark(r, rows[k], bit) == want) c.inherited = want;
  return c;
}

void cycleCell(RoleDraft& r, const MatrixRow& row, int bit) {
  const Mark now = ownMark(r, row, bit);
  auto it = std::find_if(r.rules.begin(), r.rules.end(), [&](const Rule& x) { return sameScope(x, row.scope, row.target); });
  if (it == r.rules.end()) {
    r.rules << Rule{row.scope, row.scope == QLatin1String("all") ? QString() : row.target, 0, 0};
    it = r.rules.end() - 1;
  }
  const quint32 b = permBit(bit);
  it->allow &= ~b;
  it->deny &= ~b;
  if (now == Mark::None) it->allow |= b;
  else if (now == Mark::Allow) it->deny |= b;
  if (it->allow == 0 && it->deny == 0) r.rules.erase(it);
}

Effective effective(const QList<RoleDraft>& profiles, const QList<MatrixRow>& rows, int row, int bit) {
  Effective out;
  for (int i = 0; i < profiles.size(); ++i) {
    const Decision d = decide(profiles[i], rows, row, bit);
    if (d.mark == Mark::Deny) return {Mark::Deny, i, d.source};
    if (d.mark == Mark::Allow && out.mark == Mark::None) out = {Mark::Allow, i, d.source};
  }
  return out;
}

QString markName(Mark m) {
  switch (m) {
    case Mark::Allow: return QStringLiteral("허용");
    case Mark::Deny: return QStringLiteral("거부");
    case Mark::None: break;
  }
  return QStringLiteral("없음");
}

QList<Change> diff(const RoleDraft& base, const RoleDraft& draft, const QList<MatrixRow>& rows) {
  QList<Change> out;
  QStringList all = base.global + draft.global;
  all.removeDuplicates();
  all.sort();
  for (const QString& g : all) {
    const bool was = base.global.contains(g), now = draft.global.contains(g);
    if (was != now)
      out << Change{QStringLiteral("전역 권한 · %1").arg(g), was ? QStringLiteral("있음") : QStringLiteral("없음"),
                    now ? QStringLiteral("있음") : QStringLiteral("없음"), was, now ? Mark::Allow : Mark::None};
  }
  for (int i = 0; i < rows.size(); ++i) {
    for (int bit = 0; bit < kPermCount; ++bit) {
      const Mark from = ownMark(base, rows[i], bit), to = ownMark(draft, rows[i], bit);
      if (from == to) continue;
      out << Change{QStringLiteral("%1 · %2").arg(rows[i].label, permName(bit)), markName(from), markName(to),
                    from == Mark::Allow || to == Mark::Deny, to};
    }
  }
  if (base.playback_limit_hours != draft.playback_limit_hours)
    out << Change{QStringLiteral("재생 범위"), playbackName(base.playback_limit_hours), playbackName(draft.playback_limit_hours),
                  tighter(base.playback_limit_hours, draft.playback_limit_hours)};
  if (base.ptz_priority != draft.ptz_priority)
    out << Change{QStringLiteral("PTZ 우선순위"), QString::number(base.ptz_priority), QString::number(draft.ptz_priority), false};
  if (base.session_limit != draft.session_limit)
    out << Change{QStringLiteral("동시 로그인"), limitName(base.session_limit), limitName(draft.session_limit),
                  tighter(base.session_limit, draft.session_limit)};
  if (base.allowed_ips != draft.allowed_ips) {
    auto ips = [](const QStringList& l) { return l.isEmpty() ? QStringLiteral("제한 없음") : l.join(QStringLiteral(", ")); };
    out << Change{QStringLiteral("허용 IP"), ips(base.allowed_ips), ips(draft.allowed_ips), !draft.allowed_ips.isEmpty()};
  }
  auto lockName = [](const QString& m) { return m == QLatin1String("operation") ? QStringLiteral("조작 잠금") : QStringLiteral("화면 잠금"); };
  auto idleName = [](int min) { return min <= 0 ? QStringLiteral("안 함") : QStringLiteral("%1분").arg(min); };
  auto hoursName = [](const QString& h) { return h == QLatin1String("shift") ? QStringLiteral("교대 근무표 연동") : QStringLiteral("항상"); };
  if (base.lock.lock_mode != draft.lock.lock_mode)
    out << Change{QStringLiteral("잠금 방식"), lockName(base.lock.lock_mode), lockName(draft.lock.lock_mode), false};
  if (base.lock.idle_lock_minutes != draft.lock.idle_lock_minutes)
    out << Change{QStringLiteral("유휴 잠금"), idleName(base.lock.idle_lock_minutes), idleName(draft.lock.idle_lock_minutes), false};
  if (base.lock.work_hours != draft.lock.work_hours)
    out << Change{QStringLiteral("근무 시간"), hoursName(base.lock.work_hours), hoursName(draft.lock.work_hours),
                  draft.lock.work_hours == QLatin1String("shift")};
  return out;
}

bool reduces(const QList<Change>& changes) {
  return std::any_of(changes.begin(), changes.end(), [](const Change& c) { return c.reduces; });
}

QStringList splitIps(const QString& text) {
  static const QRegularExpression sep(QStringLiteral("[,\\s]+"));
  return text.split(sep, Qt::SkipEmptyParts);
}

}  // namespace nvr::client::screens::roles
