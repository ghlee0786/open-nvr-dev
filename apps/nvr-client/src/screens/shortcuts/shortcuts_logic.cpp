#include "screens/shortcuts/shortcuts_logic.h"

#include <algorithm>
#include <utility>

#include <QRegularExpression>
#include <QTimeZone>

#include "actions/command_palette.h"
#include "common/json_util.h"

namespace nvr::client::screens::shortcuts {

using actions::ActionDef;
using actions::Scope;

namespace {

constexpr qint64 kUsPerMs = 1000;
constexpr int kEventWindowS = 5 * 60;  // "그 시각 ±5분"

// 빈 검색어일 때 보이는 자주 쓰는 동작(명령 팔레트와 같은 순서)
constexpr const char* kFrequent[] = {"workspace.live", "workspace.playback", "workspace.events", "workspace.settings",
                                     "tree.search",    "app.fullscreen",     "help.shortcuts",   "theme.toggle"};

const ActionDef* findDef(const QList<ActionDef>& defs, const QString& id) {
  for (const ActionDef& d : defs)
    if (d.id == id) return &d;
  return nullptr;
}

QKeySequence keyOf(const QHash<QString, QKeySequence>& keys, const QString& id) { return keys.value(id); }

bool clash(const ActionDef& a, const QKeySequence& ka, const ActionDef& b, const QKeySequence& kb) {
  return a.id != b.id && !ka.isEmpty() && ka == kb && !isStepwise(ka) && scopesRelated(a.scope, b.scope);
}

qint64 toUs(const QDateTime& t) { return t.toMSecsSinceEpoch() * kUsPerMs; }

// "주차장으로" · "정문으로" · "로비로" — 끝 글자에 받침이 있으면(ㄹ 받침 제외) "으로"
QString toParticle(const QString& word) {
  if (word.isEmpty()) return QStringLiteral("로");
  const char16_t u = word.back().unicode();
  if (u < 0xAC00 || u > 0xD7A3) return QStringLiteral("(으)로");
  const int jong = (u - 0xAC00) % 28;
  return jong != 0 && jong != 8 ? QStringLiteral("으로") : QStringLiteral("로");
}

// n 대를 담는 가장 작은 정사각 분할("2×2")
QString gridLabel(int n) {
  int k = 1;
  while (k * k < n) ++k;
  return QStringLiteral("%1×%1").arg(k);
}

QList<actions::PaletteItem> asItems(const QList<PaletteSources::Action>& src) {
  QList<actions::PaletteItem> out;
  for (const auto& a : src) {
    actions::PaletteItem it{actions::PaletteItem::Kind::Action, a.id, a.name, actions::scopeName(a.scope), {}};
    it.enabled = a.enabled;
    out << it;
  }
  return out;
}

PaletteEntry actionEntry(const PaletteSources::Action& a) {
  PaletteEntry e;
  e.kind = PaletteEntry::Kind::Action;
  e.id = a.id;
  e.label = a.name;
  e.meta = a.scope == Scope::Global ? QString() : actions::scopeName(a.scope);
  e.key = a.key;
  e.enabled = a.enabled;
  return e;
}

const PaletteSources::Action* findAction(const PaletteSources& src, const QString& id) {
  for (const auto& a : src.actions)
    if (a.id == id) return &a;
  return nullptr;
}

// 검색어로 동작을 찾아 out 에 더한다(이미 있는 id 는 건너뛴다)
void addActions(QList<PaletteEntry>& out, const QString& q, const PaletteSources& src, int limit) {
  for (const actions::PaletteItem& it : actions::search(q, asItems(src.actions), limit)) {
    if (std::any_of(out.begin(), out.end(), [&](const PaletteEntry& e) { return e.kind == PaletteEntry::Kind::Action && e.id == it.id; }))
      continue;
    if (const auto* a = findAction(src, it.id)) out << actionEntry(*a);
  }
}

}  // namespace

// ---------------------------------------------------------------- 범위 위계

std::optional<Scope> parentScope(Scope s) {
  switch (s) {
    case Scope::Global: return std::nullopt;
    case Scope::Live: return Scope::Global;
    case Scope::Grid: return Scope::Live;
    case Scope::Ptz: return Scope::Grid;
    case Scope::Playback: return Scope::Global;
    case Scope::Alarm: return Scope::Global;
  }
  return Scope::Global;
}

QList<Scope> scopeChain(Scope s) {
  QList<Scope> out{s};
  for (auto p = parentScope(s); p; p = parentScope(*p)) out << *p;
  return out;
}

bool scopesRelated(Scope a, Scope b) { return a == b || scopeChain(a).contains(b) || scopeChain(b).contains(a); }

QString scopePath(Scope s) {
  if (s == Scope::Global) return actions::scopeName(s);
  QList<Scope> chain = scopeChain(s);
  std::reverse(chain.begin(), chain.end());
  QStringList names;
  for (Scope x : chain)
    if (x != Scope::Global) names << actions::scopeName(x);
  return names.join(QStringLiteral(" › "));
}

QList<Scope> scopeOrder() { return {Scope::Global, Scope::Live, Scope::Grid, Scope::Ptz, Scope::Playback, Scope::Alarm}; }

QStringList scopeFilterNames() {
  return {QStringLiteral("전체"), QStringLiteral("전역"),     QStringLiteral("라이브"),
          QStringLiteral("그리드"), QStringLiteral("PTZ"),    QStringLiteral("재생"),
          QStringLiteral("그리드 편집"), QStringLiteral("알람"), QStringLiteral("설정")};
}

std::optional<Scope> scopeFromName(const QString& name) {
  for (Scope s : scopeOrder())
    if (actions::scopeName(s) == name) return s;
  return std::nullopt;
}

// ---------------------------------------------------------------- 키

bool isStepwise(const QKeySequence& key) { return key == QKeySequence(Qt::Key_Escape); }

QString keyLabel(const QKeySequence& key) {
  if (key.isEmpty()) return QStringLiteral("키 없음");
  QString t = key.toString(QKeySequence::PortableText);
  t.replace(QStringLiteral("Num+"), QStringLiteral("숫자패드 "));
  // 이름만 바꾼다(조합 키 안의 같은 이름도)
  static const QRegularExpression ret(QStringLiteral("\\bReturn\\b"));
  static const QRegularExpression pgdn(QStringLiteral("\\bPgDown\\b"));
  t.replace(ret, QStringLiteral("Enter"));
  t.replace(pgdn, QStringLiteral("PgDn"));
  return t;
}

QList<KeyConflict> findConflicts(const QList<ActionDef>& defs, const QHash<QString, QKeySequence>& keys) {
  QList<KeyConflict> out;
  for (qsizetype i = 0; i < defs.size(); ++i) {
    const QKeySequence ki = keyOf(keys, defs[i].id);
    for (qsizetype j = i + 1; j < defs.size(); ++j)
      if (clash(defs[i], ki, defs[j], keyOf(keys, defs[j].id))) out.append({defs[i].id, defs[j].id, ki});
  }
  return out;
}

QStringList conflictsFor(const QList<ActionDef>& defs, const QHash<QString, QKeySequence>& keys, const QString& id,
                         const QKeySequence& key) {
  QStringList out;
  const ActionDef* self = findDef(defs, id);
  if (!self) return out;
  for (const ActionDef& d : defs)
    if (clash(*self, key, d, keyOf(keys, d.id))) out << d.id;
  return out;
}

QString deeperOf(const QList<ActionDef>& defs, const KeyConflict& c) {
  const ActionDef* a = findDef(defs, c.a);
  const ActionDef* b = findDef(defs, c.b);
  if (!a || !b) return c.b;
  return scopeChain(b->scope).size() >= scopeChain(a->scope).size() ? c.b : c.a;
}

std::map<std::string, std::string> overridesFrom(const QList<ActionDef>& defs, const QHash<QString, QKeySequence>& keys) {
  std::map<std::string, std::string> out;
  for (const ActionDef& d : defs) {
    const QKeySequence k = keys.value(d.id, d.default_key);
    if (k != d.default_key) out[ss(d.id)] = ss(k.toString(QKeySequence::PortableText));
  }
  return out;
}

int changedCount(const QList<ActionDef>& defs, const QHash<QString, QKeySequence>& keys) {
  return int(overridesFrom(defs, keys).size());
}

QString summaryHtml(const QList<ActionDef>& defs, const QHash<QString, QKeySequence>& keys) {
  auto esc = [](const QString& s) { return s.toHtmlEscaped(); };
  QString html = QStringLiteral("<h2>단축키</h2><table cellspacing=\"0\" cellpadding=\"4\" border=\"1\">"
                                "<tr><th>범위</th><th>동작</th><th>키</th></tr>");
  for (Scope s : scopeOrder())
    for (const ActionDef& d : defs)
      if (d.scope == s)
        html += QStringLiteral("<tr><td>%1</td><td>%2</td><td>%3</td></tr>")
                    .arg(esc(scopePath(s)), esc(d.name), esc(keyLabel(keys.value(d.id, d.default_key))));
  return html + QStringLiteral("</table>");
}

// ---------------------------------------------------------------- 시각 표현

std::optional<QDateTime> parseTimeExpression(const QString& text, const QDateTime& now) {
  const QString t = text.simplified();
  if (t.isEmpty()) return std::nullopt;
  const QTimeZone zone = now.timeZone();
  auto at = [&](const QDate& d, int h, int m, int s) -> std::optional<QDateTime> {
    const QTime time(h, m, s);
    if (!d.isValid() || !time.isValid()) return std::nullopt;
    return QDateTime(d, time, zone);
  };
  auto num = [](const QRegularExpressionMatch& m, int i) { return m.captured(i).isEmpty() ? 0 : m.captured(i).toInt(); };

  static const QRegularExpression rel(QStringLiteral("^-(\\d{1,4})\\s*(s|m|h|초|분|시간)$"));
  if (const auto m = rel.match(t); m.hasMatch()) {
    const QString u = m.captured(2);
    const qint64 n = m.captured(1).toLongLong();
    const qint64 secs = (u == u"s" || u == u"초") ? n : (u == u"m" || u == u"분") ? n * 60 : n * 3600;
    return now.addSecs(-secs);
  }
  static const QRegularExpression day(QStringLiteral("^(오늘|어제|그제)\\s*(\\d{1,2}):(\\d{2})(?::(\\d{2}))?$"));
  if (const auto m = day.match(t); m.hasMatch()) {
    const int back = m.captured(1) == u"오늘" ? 0 : m.captured(1) == u"어제" ? 1 : 2;
    return at(now.date().addDays(-back), num(m, 2), num(m, 3), num(m, 4));
  }
  static const QRegularExpression clock(QStringLiteral("^(\\d{1,2}):(\\d{2})(?::(\\d{2}))?$"));
  if (const auto m = clock.match(t); m.hasMatch()) return at(now.date(), num(m, 1), num(m, 2), num(m, 3));
  static const QRegularExpression md(QStringLiteral("^(\\d{1,2})/(\\d{1,2})\\s+(\\d{1,2}):(\\d{2})(?::(\\d{2}))?$"));
  if (const auto m = md.match(t); m.hasMatch()) {
    auto r = at(QDate(now.date().year(), num(m, 1), num(m, 2)), num(m, 3), num(m, 4), num(m, 5));
    if (r && *r > now) r = at(QDate(now.date().year() - 1, num(m, 1), num(m, 2)), num(m, 3), num(m, 4), num(m, 5));
    return r;
  }
  static const QRegularExpression full(
      QStringLiteral("^(\\d{4})-(\\d{1,2})-(\\d{1,2})(?:\\s+(\\d{1,2}):(\\d{2})(?::(\\d{2}))?)?$"));
  if (const auto m = full.match(t); m.hasMatch())
    return at(QDate(num(m, 1), num(m, 2), num(m, 3)), num(m, 4), num(m, 5), num(m, 6));
  return std::nullopt;
}

// ---------------------------------------------------------------- 명령 팔레트 미리보기

QList<PaletteGroup> paletteGroups(const QString& query, const PaletteSources& src, int per_group) {
  QList<PaletteGroup> out;
  const QString q = query.simplified();
  auto push = [&](const QString& title, QList<PaletteEntry> entries) {
    if (entries.size() > per_group) entries = entries.mid(0, per_group);
    if (!entries.isEmpty()) out.append({title, entries});
  };

  if (q.isEmpty()) {
    QList<PaletteEntry> freq;
    for (const char* id : kFrequent)
      if (const auto* a = findAction(src, QString::fromLatin1(id))) freq << actionEntry(*a);
    push(QStringLiteral("자주 쓰는 동작"), freq);
    return out;
  }

  if (const auto at = parseTimeExpression(q, src.now)) {
    PaletteEntry play;
    play.kind = PaletteEntry::Kind::TimePlayback;
    play.label = at->toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) + QStringLiteral(" 재생");
    play.meta = src.grid_cameras.isEmpty() ? QStringLiteral("카메라 고르기")
                                           : QStringLiteral("그리드 카메라 %1대").arg(src.grid_cameras.size());
    play.at = *at;
    play.cameras = src.grid_cameras;
    PaletteEntry events = play;
    events.kind = PaletteEntry::Kind::TimeEvents;
    events.label = QStringLiteral("그 시각 ±5분 이벤트 검색");
    events.meta = QStringLiteral("이벤트 검색");
    push(QStringLiteral("시각"), {play, events});
    QList<PaletteEntry> acts;
    if (const auto* a = findAction(src, QStringLiteral("playback.goto_time"))) acts << actionEntry(*a);
    push(QStringLiteral("동작"), acts);
    return out;
  }

  // 끝말 모드
  enum class Mode { None, Live, Playback } mode = Mode::None;
  QString base = q, mode_word;
  for (const auto& [suffix, m] : {std::pair{QStringLiteral(" 재생"), Mode::Playback}, std::pair{QStringLiteral(" 라이브"), Mode::Live}})
    if (q.endsWith(suffix) && q.size() > suffix.size()) {
      mode = m;
      base = q.left(q.size() - suffix.size()).trimmed();
      mode_word = suffix.trimmed();
    }

  // 카메라 · 그룹
  QList<PaletteEntry> cams;
  QList<actions::PaletteItem> cam_items;
  for (const auto& c : src.cameras)
    cam_items.push_back({actions::PaletteItem::Kind::Camera, c.id, c.name,
                         QStringList{c.address, c.region}.join(u' ').trimmed(), {}});
  for (const actions::PaletteItem& it : actions::search(base, cam_items, per_group)) {
    const auto c = std::find_if(src.cameras.begin(), src.cameras.end(), [&](const auto& x) { return x.id == it.id; });
    PaletteEntry e;
    e.id = it.id;
    e.cameras = {it.id};
    e.meta = !c->region.isEmpty() ? c->region : c->address;
    if (mode == Mode::Playback) {
      e.kind = PaletteEntry::Kind::CameraPlayback;
      e.label = c->name + QStringLiteral(" · 재생 (오늘)");
      e.at = QDateTime(src.now.date(), QTime(0, 0), src.now.timeZone());
    } else {
      e.kind = PaletteEntry::Kind::CameraLive;
      e.label = mode == Mode::Live ? c->name + QStringLiteral(" · 라이브") : c->name;
    }
    cams << e;
  }
  QList<actions::PaletteItem> group_items;
  for (const auto& g : src.groups) group_items.push_back({actions::PaletteItem::Kind::Camera, g.id, g.name, {}, {}});
  for (const actions::PaletteItem& it : actions::search(base, group_items, per_group)) {
    const auto g = std::find_if(src.groups.begin(), src.groups.end(), [&](const auto& x) { return x.id == it.id; });
    PaletteEntry e;
    e.kind = PaletteEntry::Kind::GroupPlayback;
    e.id = g->id;
    e.label = QStringLiteral("그룹 %1 · 재생 %2").arg(g->name, gridLabel(int(g->members.size())));
    e.meta = QStringLiteral("%1대").arg(g->members.size());
    e.cameras = g->members;
    e.at = QDateTime(src.now.date(), QTime(0, 0), src.now.timeZone());
    cams << e;
  }
  push(QStringLiteral("카메라"), cams);

  // 동작(모드 낱말의 첫 동작 → 검색어 전체) + 이름이 맞는 탭으로 이동
  QList<PaletteEntry> acts;
  if (mode != Mode::None) addActions(acts, mode_word, src, 1);
  addActions(acts, q, src, per_group);
  for (const auto& t : src.tabs)
    if (!base.isEmpty() && t.name.contains(base, Qt::CaseInsensitive)) {
      PaletteEntry e;
      e.kind = PaletteEntry::Kind::Tab;
      e.id = t.id;
      e.label = QStringLiteral("탭 %1%2 이동").arg(t.name, toParticle(t.name));
      e.meta = QStringLiteral("탭");
      e.key = t.key;
      acts << e;
    }
  push(QStringLiteral("동작"), acts);

  // "순환" — 순환에 든 탭
  if (q.contains(QStringLiteral("순환"))) {
    QList<PaletteEntry> tabs;
    for (const auto& t : src.tabs)
      if (t.in_rotation) {
        PaletteEntry e;
        e.kind = PaletteEntry::Kind::Tab;
        e.id = t.id;
        e.label = t.name;
        e.meta = QStringLiteral("순환 · %1초").arg(t.dwell_s);
        e.key = t.key;
        tabs << e;
      }
    push(QStringLiteral("탭"), tabs);
  }
  return out;
}

QPair<QString, QVariantMap> paletteIntent(const PaletteEntry& e) {
  switch (e.kind) {
    case PaletteEntry::Kind::Action:
    case PaletteEntry::Kind::Tab: return {};
    case PaletteEntry::Kind::CameraLive: return {QStringLiteral("live.focusCamera"), {{QStringLiteral("camera"), e.id}}};
    case PaletteEntry::Kind::CameraPlayback:
    case PaletteEntry::Kind::GroupPlayback:
    case PaletteEntry::Kind::TimePlayback:
      return {QStringLiteral("playback.open"), {{QStringLiteral("cameras"), e.cameras}, {QStringLiteral("at_us"), toUs(e.at)}}};
    case PaletteEntry::Kind::TimeEvents:
      return {QStringLiteral("events.search"),
              {{QStringLiteral("cameras"), e.cameras},
               {QStringLiteral("from_us"), toUs(e.at.addSecs(-kEventWindowS))},
               {QStringLiteral("to_us"), toUs(e.at.addSecs(kEventWindowS))}}};
  }
  return {};
}

}  // namespace nvr::client::screens::shortcuts
