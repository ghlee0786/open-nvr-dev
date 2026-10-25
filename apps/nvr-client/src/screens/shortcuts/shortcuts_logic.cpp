#include "screens/shortcuts/shortcuts_logic.h"

#include <algorithm>
#include <utility>

#include <QRegularExpression>
#include <QSet>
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
  // 작업 공간 진입은 "재생 작업 공간으로"(와이어프레임 qdefs)
  e.label = a.id.startsWith(QLatin1String("workspace.")) ? a.name + toParticle(a.name) : a.name;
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

// ---------------------------------------------------------------- 키맵 표의 행

namespace {

struct GroupDef {
  QString id, name;
  QStringList members;
};

QStringList numbered(const char* pattern, int n) {
  QStringList out;
  for (int i = 1; i <= n; ++i) out << QString::fromLatin1(pattern).arg(i);
  return out;
}

// 와이어프레임 defs 의 묶음 줄(레지스트리 id 로)
const QList<GroupDef>& groupDefs() {
  static const QList<GroupDef> g = {
      {QStringLiteral("grid.layout"), QStringLiteral("분할 프리셋 1~8번째"), numbered("grid.layout.%1x%1", 8)},
      {QStringLiteral("tab.goto"), QStringLiteral("탭 1~9로 이동"), numbered("tab.goto.%1", 9)},
      {QStringLiteral("tile.select"), QStringLiteral("타일 선택 이동"),
       {QStringLiteral("tile.select.up"), QStringLiteral("tile.select.down"), QStringLiteral("tile.select.left"),
        QStringLiteral("tile.select.right")}},
      {QStringLiteral("window.detach"), QStringLiteral("다음 · 이전 모니터로 보내기"),
       {QStringLiteral("window.detach.next"), QStringLiteral("window.detach.prev")}},
      {QStringLiteral("ptz.move"), QStringLiteral("팬 · 틸트"),
       {QStringLiteral("ptz.up"), QStringLiteral("ptz.down"), QStringLiteral("ptz.left"), QStringLiteral("ptz.right")}},
      {QStringLiteral("ptz.zoom"), QStringLiteral("줌"), {QStringLiteral("ptz.zoom_in"), QStringLiteral("ptz.zoom_out")}},
      {QStringLiteral("ptz.preset"), QStringLiteral("프리셋 이동"), numbered("ptz.preset.%1", 9)},
      {QStringLiteral("playback.jkl"), QStringLiteral("역재생 · 정지 · 재생"),
       {QStringLiteral("playback.reverse"), QStringLiteral("playback.stop"), QStringLiteral("playback.forward")}},
      {QStringLiteral("playback.frame"), QStringLiteral("이전 · 다음 프레임"),
       {QStringLiteral("playback.frame.prev"), QStringLiteral("playback.frame.next")}},
      {QStringLiteral("playback.speed"), QStringLiteral("배속 내림 · 올림"),
       {QStringLiteral("playback.speed.down"), QStringLiteral("playback.speed.up")}},
      {QStringLiteral("playback.event"), QStringLiteral("이전 · 다음 이벤트"),
       {QStringLiteral("playback.event.prev"), QStringLiteral("playback.event.next")}},
      {QStringLiteral("playback.day"), QStringLiteral("처음 · 끝"),
       {QStringLiteral("playback.day.start"), QStringLiteral("playback.day.end")}},
      {QStringLiteral("timeline.zoom"), QStringLiteral("타임라인 축척"),
       {QStringLiteral("timeline.zoom_in"), QStringLiteral("timeline.zoom_out")}},
  };
  return g;
}

// 와이어프레임 이름(레지스트리 이름과 다른 것만)
const QHash<QString, QString>& wireframeNames() {
  static const QHash<QString, QString> n = {
      {QStringLiteral("help.shortcuts"), QStringLiteral("도움말")},
      {QStringLiteral("app.lock"), QStringLiteral("잠금 (관제석 = 조작 잠금)")},
      {QStringLiteral("tab.rotation.toggle"), QStringLiteral("탭 순환 켜기 · 끄기")},
      {QStringLiteral("live.replay"), QStringLiteral("인스턴트 리플레이 30초")},
      {QStringLiteral("live.audio"), QStringLiteral("오디오 켜기 · 끄기")},
      {QStringLiteral("grid.merge"), QStringLiteral("선택 병합")},
      {QStringLiteral("grid.unmerge"), QStringLiteral("병합 해제")},
      {QStringLiteral("playback.toggle"), QStringLiteral("재생 · 정지")},
      {QStringLiteral("playback.date"), QStringLiteral("날짜 고르기")},
      {QStringLiteral("playback.snapshot_panel"), QStringLiteral("이벤트 스냅샷 패널")},
  };
  return n;
}

QKeySequence chord(QKeyCombination a) { return QKeySequence(a); }

bool isDigitKey(Qt::Key k) { return k >= Qt::Key_0 && k <= Qt::Key_9; }

// 기본 키가 수식 키 + 1, 2, … n 인 묶음(Ctrl+1…8 · Alt+1…9 · Ctrl+1…9)
bool isDigitSeries(const QList<QKeySequence>& keys) {
  if (keys.size() < 2) return false;
  for (qsizetype i = 0; i < keys.size(); ++i)
    if (keys[i].count() != 1 || keys[i][0].key() != Qt::Key(Qt::Key_1 + i) ||
        keys[i][0].keyboardModifiers() != keys[0][0].keyboardModifiers())
      return false;
  return true;
}

QString arrowGlyph(const QString& name) {
  if (name == u"Right") return QStringLiteral("→");
  if (name == u"Left") return QStringLiteral("←");
  if (name == u"Up") return QStringLiteral("↑");
  if (name == u"Down") return QStringLiteral("↓");
  return {};
}

// 마지막 '+' 이후(수식 키를 뺀 이름)
QString baseName(const QString& label) {
  const qsizetype plus = label.lastIndexOf(u'+', label.size() - 2);
  return plus >= 0 ? label.mid(plus + 1) : label;
}

}  // namespace

QString displayName(const ActionDef& d) {
  if (const auto it = wireframeNames().constFind(d.id); it != wireframeNames().constEnd()) return *it;
  static const QString ws = QStringLiteral("작업 공간: ");
  if (d.name.startsWith(ws)) return d.name.mid(ws.size()) + QStringLiteral(" 작업 공간");
  return d.name;
}

QList<KeymapEntry> keymapEntries(const QList<ActionDef>& defs) {
  QHash<QString, const ActionDef*> by_id;
  for (const ActionDef& d : defs) by_id.insert(d.id, &d);
  QHash<QString, const GroupDef*> group_of;  // 멤버 id → 묶음
  QHash<QString, QStringList> present;       // 묶음 id → 등록된 멤버(묶음 순서)
  for (const GroupDef& g : groupDefs()) {
    QStringList m;
    for (const QString& id : g.members)
      if (const ActionDef* d = by_id.value(id); d && (m.isEmpty() || d->scope == by_id.value(m.front())->scope)) m << id;
    if (m.size() < 2) continue;
    present.insert(g.id, m);
    for (const QString& id : m) group_of.insert(id, &g);
  }
  QList<KeymapEntry> out;
  QSet<QString> emitted;
  for (const ActionDef& d : defs) {
    if (const GroupDef* g = group_of.value(d.id)) {
      if (emitted.contains(g->id)) continue;
      emitted.insert(g->id);
      out.append({g->id, g->name, d.scope, present.value(g->id)});
    } else {
      out.append({d.id, displayName(d), d.scope, {d.id}});
    }
  }
  return out;
}

QString entryIdOf(const QList<KeymapEntry>& entries, const QString& action_id) {
  for (const KeymapEntry& e : entries)
    if (e.id == action_id || e.members.contains(action_id)) return e.id;
  return {};
}

const KeymapEntry* findEntry(const QList<KeymapEntry>& entries, const QString& id) {
  for (const KeymapEntry& e : entries)
    if (e.id == id) return &e;
  return nullptr;
}

QList<QKeySequence> entryKeys(const KeymapEntry& e, const QHash<QString, QKeySequence>& keys) {
  QList<QKeySequence> out;
  for (const QString& id : e.members) out << keys.value(id);
  return out;
}

QList<QKeySequence> entryDefaults(const KeymapEntry& e, const QList<ActionDef>& defs) {
  QList<QKeySequence> out;
  for (const QString& id : e.members) {
    const ActionDef* d = findDef(defs, id);
    out << (d ? d->default_key : QKeySequence());
  }
  return out;
}

QString entryKeyLabel(const QList<QKeySequence>& keys) {
  if (keys.size() == 1) return keyLabel(keys.front());
  if (std::all_of(keys.begin(), keys.end(), [](const QKeySequence& k) { return k.isEmpty(); })) return keyLabel({});
  QStringList labels;
  for (const QKeySequence& k : keys) labels << keyLabel(k);
  if (labels == QStringList{QStringLiteral("Up"), QStringLiteral("Down"), QStringLiteral("Left"), QStringLiteral("Right")})
    return QStringLiteral("방향키");
  // P, 1 · P, 2 … = "P 다음 숫자"
  const bool then_digit = std::all_of(keys.begin(), keys.end(), [&](const QKeySequence& k) {
    return k.count() == 2 && k[0] == keys.front()[0] && k[1].keyboardModifiers() == Qt::NoModifier;
  });
  if (then_digit) {
    bool seq = true;
    for (qsizetype i = 0; i < keys.size(); ++i) seq = seq && keys[i][1].key() == Qt::Key(Qt::Key_1 + i);
    if (seq) return keyLabel(chord(keys.front()[0])) + QStringLiteral(" 다음 숫자");
  }
  // 같은 수식 키 앞말("Ctrl+" · "Ctrl+Shift+" · "숫자패드 ")
  QString prefix = labels.front();
  for (const QString& l : labels) {
    qsizetype n = 0;
    while (n < prefix.size() && n < l.size() && prefix[n] == l[n]) ++n;
    prefix.truncate(n);
  }
  static const QString keypad = QStringLiteral("숫자패드 ");
  if (prefix.startsWith(keypad))
    prefix = keypad;
  else
    prefix.truncate(prefix.lastIndexOf(u'+') + 1);
  const bool usable = !prefix.isEmpty() && std::all_of(labels.begin(), labels.end(), [&](const QString& l) { return l.size() > prefix.size(); });
  if (!usable) return labels.join(u' ');
  QStringList rest;
  for (const QString& l : labels) rest << l.mid(prefix.size());
  bool digits = true;
  for (qsizetype i = 0; i < rest.size(); ++i) digits = digits && rest[i] == QString::number(rest.front().toInt() + i) && rest[i].size() == 1;
  if (digits) return prefix + rest.front() + QStringLiteral("…") + rest.back();
  QStringList arrows;
  for (const QString& r : rest) arrows << arrowGlyph(r);
  if (!arrows.contains(QString())) return prefix + arrows.join(QStringLiteral(" / "));
  return prefix + rest.join(u' ');
}

QList<EntryConflict> findEntryConflicts(const QList<KeymapEntry>& entries, const QHash<QString, QKeySequence>& keys) {
  QList<EntryConflict> out;
  QList<QList<QKeySequence>> all;
  for (const KeymapEntry& e : entries) all << entryKeys(e, keys);
  for (qsizetype i = 0; i < entries.size(); ++i)
    for (qsizetype j = i + 1; j < entries.size(); ++j) {
      if (!scopesRelated(entries[i].scope, entries[j].scope)) continue;
      QList<QKeySequence> shared;
      for (const QKeySequence& k : all[i])
        if (!k.isEmpty() && !isStepwise(k) && all[j].contains(k) && !shared.contains(k)) shared << k;
      if (!shared.isEmpty()) out.append({entries[i].id, entries[j].id, shared});
    }
  return out;
}

QStringList entryConflictsFor(const QList<KeymapEntry>& entries, const QHash<QString, QKeySequence>& keys,
                              const QString& entry_id, const QList<QKeySequence>& candidate) {
  QStringList out;
  const KeymapEntry* self = findEntry(entries, entry_id);
  if (!self) return out;
  for (const KeymapEntry& e : entries) {
    if (e.id == entry_id || !scopesRelated(self->scope, e.scope)) continue;
    const QList<QKeySequence> other = entryKeys(e, keys);
    if (std::any_of(candidate.begin(), candidate.end(),
                    [&](const QKeySequence& k) { return !k.isEmpty() && !isStepwise(k) && other.contains(k); }))
      out << e.id;
  }
  return out;
}

QString conflictKeyLabel(const QList<QKeySequence>& keys) {
  QStringList labels;
  for (const QKeySequence& k : keys) labels << keyLabel(k);
  if (labels.size() > 2) return labels.front() + QStringLiteral("…") + baseName(labels.back());
  return labels.join(QStringLiteral(" · "));
}

QString deeperEntry(const QList<KeymapEntry>& entries, const EntryConflict& c) {
  const KeymapEntry* a = findEntry(entries, c.a);
  const KeymapEntry* b = findEntry(entries, c.b);
  if (!a || !b) return c.b;
  return scopeChain(b->scope).size() >= scopeChain(a->scope).size() ? c.b : c.a;
}

int changedEntryCount(const QList<KeymapEntry>& entries, const QList<ActionDef>& defs,
                      const QHash<QString, QKeySequence>& keys) {
  int n = 0;
  for (const KeymapEntry& e : entries)
    if (entryKeys(e, keys) != entryDefaults(e, defs)) ++n;
  return n;
}

QList<KeyChoice> keyChoices(const KeymapEntry& e, const QList<ActionDef>& defs) {
  const QList<QKeySequence> def = entryDefaults(e, defs);
  QList<KeyChoice> out{{def, true}};
  auto add = [&](const QList<QKeySequence>& keys) {
    if (std::none_of(out.begin(), out.end(), [&](const KeyChoice& c) { return c.keys == keys; })) out.append({keys, false});
  };
  static const QHash<QString, QKeySequence> single = {
      {QStringLiteral("live.snapshot"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S)},
      {QStringLiteral("tab.rotation.toggle"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R)},
      {QStringLiteral("tab.close"), QKeySequence(Qt::CTRL | Qt::Key_F4)},
  };
  if (!e.isGroup()) {
    if (const auto it = single.constFind(e.id); it != single.constEnd()) add({*it});
  } else if (e.id == u"ptz.preset") {
    QList<QKeySequence> p;
    for (qsizetype i = 0; i < e.members.size(); ++i) p << QKeySequence(Qt::Key_P, Qt::Key(Qt::Key_1 + i));
    add(p);
  }
  return out;
}

bool acceptsKeyPress(const KeymapEntry& e, const QList<ActionDef>& defs) {
  return !e.isGroup() || isDigitSeries(entryDefaults(e, defs));
}

std::optional<QList<QKeySequence>> keysFromPress(const KeymapEntry& e, const QList<ActionDef>& defs, QKeyCombination press) {
  if (!e.isGroup()) return QList<QKeySequence>{chord(press)};
  if (!isDigitSeries(entryDefaults(e, defs))) return std::nullopt;
  QList<QKeySequence> out;
  const Qt::KeyboardModifiers mods = press.keyboardModifiers() & ~Qt::KeypadModifier;
  for (qsizetype i = 0; i < e.members.size(); ++i) {
    const Qt::Key digit = Qt::Key(Qt::Key_1 + i);
    if (isDigitKey(press.key()))
      out << chord(QKeyCombination(mods, digit));
    else
      out << QKeySequence(press, QKeyCombination(digit));
  }
  return out;
}

QString summaryHtml(const QList<ActionDef>& defs, const QHash<QString, QKeySequence>& keys) {
  auto esc = [](const QString& s) { return s.toHtmlEscaped(); };
  QHash<QString, QKeySequence> full;
  for (const ActionDef& d : defs) full.insert(d.id, keys.value(d.id, d.default_key));
  const QList<KeymapEntry> entries = keymapEntries(defs);
  QString html = QStringLiteral("<h2>단축키</h2><table cellspacing=\"0\" cellpadding=\"4\" border=\"1\">"
                                "<tr><th>범위</th><th>동작</th><th>키</th></tr>");
  for (Scope s : scopeOrder())
    for (const KeymapEntry& e : entries)
      if (e.scope == s)
        html += QStringLiteral("<tr><td>%1</td><td>%2</td><td>%3</td></tr>")
                    .arg(esc(scopePath(s)), esc(e.name), esc(entryKeyLabel(entryKeys(e, full))));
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
      // 첫 항목(Enter 가 여는 것)만 여는 날을 밝힌다
      e.label = c->name + (cams.isEmpty() ? QStringLiteral(" · 재생 (오늘)") : QStringLiteral(" · 재생"));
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
  // 지역(경로 이름) — 그 지역 카메라를 재생 그리드로
  QList<actions::PaletteItem> region_items;
  for (const auto& r : src.regions)
    if (!r.cameras.isEmpty()) region_items.push_back({actions::PaletteItem::Kind::Camera, r.id, r.path, {}, {}});
  for (const actions::PaletteItem& it : actions::search(base, region_items, per_group)) {
    const auto r = std::find_if(src.regions.begin(), src.regions.end(), [&](const auto& x) { return x.id == it.id; });
    PaletteEntry e;
    e.kind = PaletteEntry::Kind::RegionPlayback;
    e.id = r->id;
    e.label = QStringLiteral("지역 %1 · 재생 %2").arg(r->path, gridLabel(int(r->cameras.size())));
    e.meta = QStringLiteral("%1대").arg(r->cameras.size());
    e.cameras = r->cameras;
    e.at = QDateTime(src.now.date(), QTime(0, 0), src.now.timeZone());
    cams << e;
  }
  push(QStringLiteral("카메라"), cams);

  // 북마크(제목 · 카메라 이름) — 그 시각 재생
  QList<PaletteEntry> marks;
  QList<actions::PaletteItem> mark_items;
  for (const auto& b : src.bookmarks)
    mark_items.push_back({actions::PaletteItem::Kind::Camera, b.id, b.title, b.camera_name, {}});
  for (const actions::PaletteItem& it : actions::search(base, mark_items, per_group)) {
    const auto b = std::find_if(src.bookmarks.begin(), src.bookmarks.end(), [&](const auto& x) { return x.id == it.id; });
    PaletteEntry e;
    e.kind = PaletteEntry::Kind::Bookmark;
    e.id = b->id;
    e.label = QStringLiteral("북마크 %1").arg(b->title);
    const QString when = b->at.toTimeZone(src.now.timeZone()).toString(QStringLiteral("MM-dd HH:mm"));
    e.meta = b->camera_name.isEmpty() ? when : b->camera_name + QStringLiteral(" · ") + when;
    e.cameras = {b->camera};
    e.at = b->at;
    marks << e;
  }
  push(QStringLiteral("북마크"), marks);

  // 동작(모드 낱말의 첫 동작 → 검색어 전체) + 동작이 아닌 화면 진입 + 이름이 맞는 탭으로 이동
  QList<PaletteEntry> acts;
  if (mode != Mode::None) addActions(acts, mode_word, src, 1);
  addActions(acts, q, src, per_group);
  {
    // 순환 규칙은 그리드 편집 화면(S2)에서 고친다 — 등록된 동작이 아니라 의도(grid.edit)
    const QList<actions::PaletteItem> screens = {
        {actions::PaletteItem::Kind::Action, QStringLiteral("grid.edit"), QStringLiteral("순환 규칙 편집"), QStringLiteral("그리드 편집"), {}}};
    for (const actions::PaletteItem& it : actions::search(q, screens, 1)) {
      PaletteEntry e;
      e.kind = PaletteEntry::Kind::Screen;
      e.id = it.id;
      e.label = it.title;
      e.meta = it.subtitle;
      acts << e;
    }
  }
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
    case PaletteEntry::Kind::Screen: return {e.id, {}};
    case PaletteEntry::Kind::CameraPlayback:
    case PaletteEntry::Kind::GroupPlayback:
    case PaletteEntry::Kind::RegionPlayback:
    case PaletteEntry::Kind::Bookmark:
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
