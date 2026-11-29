#include "actions/action_registry.h"

#include <utility>

#include <QAbstractSpinBox>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTextEdit>

#include "common/json_util.h"
#include "common/workspace.h"

namespace nvr::client::actions {
namespace {

bool clashes(Scope a, Scope b) { return a == b || a == Scope::Global || b == Scope::Global; }

// 라이브 ⊃ 그리드 ⊃ PTZ 는 한 위계(S15-03) — 물러날 때는 이 위계 안에서도 겹치지 않게 한다
bool related(Scope a, Scope b) {
  const auto nested = [](Scope s) { return s == Scope::Live || s == Scope::Grid || s == Scope::Ptz; };
  return clashes(a, b) || (nested(a) && nested(b));
}

// 기본 키가 바뀐 동작의 옛 기본 키(2026-11-26 설계표 S15 에 맞춤). 저장된 사용자 키가 새 기본 키와 겹치면 사용자 키를 지키고
// 이 동작이 옛 기본 키로 물러난다(applyUserOverrides).
std::optional<QKeySequence> formerDefault(const QString& id) {
  if (id == u"live.latency_overlay") return QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O);
  if (id == u"app.back" || id == u"settings.save") return QKeySequence();  // S15 에서 새로 생긴 동작 — 전에는 키 없음
  if (id == u"playback.snapshot" || id == u"playback.zoom" || id == u"playback.undo") return QKeySequence();  // S4 에서 키맵으로
  static const QString preset = QStringLiteral("ptz.preset.");
  if (id.startsWith(preset) && id.size() == preset.size() + 1)
    return QKeySequence(Qt::CTRL | Qt::Key(Qt::Key_0 + id.back().digitValue()));
  return std::nullopt;
}

// "" = 키 없음. 읽지 못한 키(모르는 이름은 Qt::Key_unknown 으로 남는다)면 nullopt.
std::optional<QKeySequence> parseKey(const QString& text) {
  if (text.isEmpty()) return QKeySequence();
  const QKeySequence key = QKeySequence::fromString(text, QKeySequence::PortableText);
  if (key.isEmpty()) return std::nullopt;
  for (int i = 0; i < key.count(); ++i)
    if (key[i].key() == Qt::Key_unknown) return std::nullopt;
  return key;
}

}  // namespace

bool keysOverlap(const QKeySequence& a, const QKeySequence& b) {
  return !a.isEmpty() && !b.isEmpty() && (a.matches(b) != QKeySequence::NoMatch || b.matches(a) != QKeySequence::NoMatch);
}

QString scopeName(Scope scope) {
  switch (scope) {
    case Scope::Global: return QStringLiteral("전역");
    case Scope::Grid: return QStringLiteral("그리드");
    case Scope::Live: return QStringLiteral("라이브");
    case Scope::Playback: return QStringLiteral("재생");
    case Scope::Ptz: return QStringLiteral("PTZ");
    case Scope::Alarm: return QStringLiteral("알람");
    case Scope::GridEdit: return QStringLiteral("그리드 편집");
    case Scope::Settings: return QStringLiteral("설정");
  }
  return {};
}

ActionRegistry::ActionRegistry(QObject* parent) : QObject(parent) {
  if (qApp) qApp->installEventFilter(this);
}

bool ActionRegistry::eventFilter(QObject* watched, QEvent* event) {
  if (event->type() != QEvent::ShortcutOverride || !watched->isWidgetType()) return QObject::eventFilter(watched, event);
  const auto* w = static_cast<QWidget*>(watched);
  const bool input = qobject_cast<const QComboBox*>(w) || qobject_cast<const QLineEdit*>(w) ||
                     qobject_cast<const QAbstractSpinBox*>(w) || qobject_cast<const QTextEdit*>(w) ||
                     qobject_cast<const QPlainTextEdit*>(w);
  if (!input || !w->isEnabled()) return false;
  const auto* k = static_cast<QKeyEvent*>(event);
  if (k->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) return false;
  switch (k->key()) {
    case Qt::Key_Up: case Qt::Key_Down: case Qt::Key_Left: case Qt::Key_Right:
    case Qt::Key_Home: case Qt::Key_End: case Qt::Key_PageUp: case Qt::Key_PageDown:
    case Qt::Key_Return: case Qt::Key_Enter: case Qt::Key_Space: case Qt::Key_Backspace: case Qt::Key_Delete:
      event->accept();  // 단축키 대신 위젯의 키 입력으로
      return false;
    default:
      return false;
  }
}

QAction* ActionRegistry::add(const ActionDef& def) {
  if (QAction* existing = action(def.id)) return existing;
  auto* a = new QAction(def.name, this);
  a->setObjectName(def.id);
  a->setShortcutContext(def.scope == Scope::Global ? Qt::ApplicationShortcut : Qt::WindowShortcut);
  index_.insert(def.id, int(entries_.size()));
  entries_.push_back({def, a, std::nullopt});
  applyState();
  return a;
}

QAction* ActionRegistry::action(const QString& id) const {
  const auto it = index_.find(id);
  return it == index_.end() ? nullptr : entries_[size_t(*it)].action;
}

QList<ActionDef> ActionRegistry::all() const {
  QList<ActionDef> out;
  for (const Entry& e : entries_) out << e.def;
  return out;
}

QKeySequence ActionRegistry::effective(int index) const {
  const Entry& e = entries_[size_t(index)];
  return e.user ? *e.user : e.yielded ? *e.yielded : e.def.default_key;
}

void ActionRegistry::deriveYields() {
  const int n = int(entries_.size());
  std::vector<QKeySequence> keys;
  for (const Entry& e : entries_) keys.push_back(e.user ? *e.user : e.def.default_key);
  // 기본 키가 바뀐 동작은 겹치는 사용자 키에 자리를 내준다(옛 기본 키로, 그것도 쓰이고 있으면 키 없음)
  std::vector<int> yielded;
  for (int i = 0; i < n; ++i) {
    Entry& e = entries_[size_t(i)];
    e.yielded.reset();
    if (e.user || !formerDefault(e.def.id)) continue;
    for (int j = 0; j < n; ++j)
      if (j != i && entries_[size_t(j)].user && keysOverlap(*entries_[size_t(j)].user, e.def.default_key) &&
          related(e.def.scope, entries_[size_t(j)].def.scope)) {
        yielded.push_back(i);
        keys[size_t(i)] = QKeySequence();
        break;
      }
  }
  for (const int i : yielded) {
    const ActionDef& d = entries_[size_t(i)].def;
    const auto free = [&](const QKeySequence& key) {
      for (int j = 0; j < n; ++j)
        if (j != i && keysOverlap(keys[size_t(j)], key) && related(d.scope, entries_[size_t(j)].def.scope)) return false;
      return true;
    };
    keys[size_t(i)] = free(d.default_key) ? d.default_key : free(*formerDefault(d.id)) ? *formerDefault(d.id) : QKeySequence();
    if (keys[size_t(i)] != d.default_key) entries_[size_t(i)].yielded = keys[size_t(i)];
  }
}

std::vector<QKeySequence> ActionRegistry::effectiveKeys() const {
  std::vector<QKeySequence> keys;
  for (int i = 0; i < int(entries_.size()); ++i) keys.push_back(effective(i));
  return keys;
}

QKeySequence ActionRegistry::key(const QString& id) const {
  const auto it = index_.find(id);
  return it == index_.end() ? QKeySequence() : effective(*it);
}

int ActionRegistry::findConflict(int index, const QKeySequence& key, const std::vector<QKeySequence>& keys, bool exact) const {
  if (key.isEmpty()) return -1;
  const Scope scope = entries_[size_t(index)].def.scope;
  for (int j = 0; j < int(entries_.size()); ++j)
    if (j != index && (exact ? keys[size_t(j)] == key : keysOverlap(keys[size_t(j)], key)) &&
        clashes(scope, entries_[size_t(j)].def.scope))
      return j;
  return -1;
}

bool ActionRegistry::setUserKey(const QString& id, const QKeySequence& key, QString* conflict_with) {
  const auto it = index_.find(id);
  if (it == index_.end()) return false;
  const int i = *it;
  if (const int j = findConflict(i, key, effectiveKeys()); j >= 0) {
    if (conflict_with) *conflict_with = entries_[size_t(j)].def.id;
    return false;
  }
  Entry& e = entries_[size_t(i)];
  const QKeySequence before = effective(i);
  const std::vector<QKeySequence> all_before = effectiveKeys();
  if (key == e.def.default_key)
    e.user.reset();
  else
    e.user = key;
  deriveYields();
  if (effective(i) != before || effectiveKeys() != all_before) {
    applyState();
    emit keysChanged();
  }
  return true;
}

QStringList ActionRegistry::forceUserKey(const QString& id, const QKeySequence& key) {
  QStringList cleared;
  const auto it = index_.find(id);
  if (it == index_.end()) return cleared;
  const int i = *it;
  const std::vector<QKeySequence> before = effectiveKeys();
  std::vector<QKeySequence> keys = before;
  for (int j; (j = findConflict(i, key, keys)) >= 0;) {
    Entry& other = entries_[size_t(j)];
    other.user = other.def.default_key.isEmpty() ? std::nullopt : std::optional<QKeySequence>(QKeySequence());
    keys[size_t(j)] = QKeySequence();
    cleared << other.def.id;
  }
  Entry& e = entries_[size_t(i)];
  if (key == e.def.default_key)
    e.user.reset();
  else
    e.user = key;
  deriveYields();
  if (effectiveKeys() != before) {
    applyState();
    emit keysChanged();
  }
  return cleared;
}

bool ActionRegistry::isCustomized(const QString& id) const {
  const auto it = index_.find(id);
  return it != index_.end() && entries_[size_t(*it)].user.has_value();
}

ActionDef ActionRegistry::def(const QString& id) const {
  const auto it = index_.find(id);
  return it == index_.end() ? ActionDef{} : entries_[size_t(*it)].def;
}

void ActionRegistry::resetUserKey(const QString& id) {
  const auto it = index_.find(id);
  if (it == index_.end() || !entries_[size_t(*it)].user) return;
  setUserKey(id, entries_[size_t(*it)].def.default_key);
}

std::map<std::string, std::string> ActionRegistry::userOverrides() const {
  std::map<std::string, std::string> out;
  for (const Entry& e : entries_)
    if (e.user) out[ss(e.def.id)] = ss(e.user->toString(QKeySequence::PortableText));
  return out;
}

QStringList ActionRegistry::applyUserOverrides(const std::map<std::string, std::string>& overrides) {
  QStringList ignored;
  const int n = int(entries_.size());
  std::vector<std::optional<QKeySequence>> user(entries_.size());
  std::vector<QKeySequence> keys;
  for (const Entry& e : entries_) keys.push_back(e.def.default_key);
  std::vector<int> order;
  for (const auto& [id_s, text] : overrides) {
    const QString id = qs(id_s);
    const auto it = index_.find(id);
    const auto key = parseKey(qs(text));
    if (it == index_.end() || !key) {
      ignored << id;
      continue;
    }
    user[size_t(*it)] = *key;
    keys[size_t(*it)] = *key;
    order.push_back(*it);
  }
  // 기본 키가 바뀐 동작은 사용자 키에 자리를 내준다 — 아래 검사가 사용자 키를 버리지 않게 먼저 비운다
  const auto contested = [&](int i, const QKeySequence& key) {
    for (const int j : order)
      if (j != i && user[size_t(j)] && keysOverlap(*user[size_t(j)], key) &&
          related(entries_[size_t(i)].def.scope, entries_[size_t(j)].def.scope))
        return true;
    return false;
  };
  std::vector<int> yielded;
  for (int i = 0; i < n; ++i) {
    const ActionDef& d = entries_[size_t(i)].def;
    if (user[size_t(i)] || !formerDefault(d.id) || !contested(i, d.default_key)) continue;
    keys[size_t(i)] = QKeySequence();
    yielded.push_back(i);
  }
  // 모두 넣은 최종 키로 충돌을 본다 — 하나씩 넣으면 두 동작의 키 맞바꾸기가 중간 상태에서 충돌로 걸린다.
  // 같은 키만 본다 — 전에 저장된 앞부분 겹침은 버리지 않고 conflicts() · 단축키 화면이 보인다.
  // 충돌한 덮어쓰기를 기본 키로 되돌리면 그 기본 키가 또 충돌할 수 있어 바뀌지 않을 때까지 되풀이한다.
  for (bool again = true; again;) {
    again = false;
    for (const int i : order) {
      if (!user[size_t(i)] || findConflict(i, keys[size_t(i)], keys, true) < 0) continue;
      user[size_t(i)].reset();
      keys[size_t(i)] = entries_[size_t(i)].def.default_key;
      ignored << entries_[size_t(i)].def.id;
      again = true;
    }
  }

  // 물러난 동작의 키를 아래 충돌 검사에 쓰고, 실제 값은 deriveYields 가 다시 정한다(저장하지 않는다).
  for (const int i : yielded) {
    const ActionDef& d = entries_[size_t(i)].def;
    const auto free = [&](const QKeySequence& key) {
      for (int j = 0; j < n; ++j)
        if (j != i && keysOverlap(keys[size_t(j)], key) && related(d.scope, entries_[size_t(j)].def.scope)) return false;
      return true;
    };
    keys[size_t(i)] = free(d.default_key) ? d.default_key : free(*formerDefault(d.id)) ? *formerDefault(d.id) : QKeySequence();
  }

  const std::vector<QKeySequence> before = effectiveKeys();
  for (int i = 0; i < n; ++i) {
    Entry& e = entries_[size_t(i)];
    e.user = user[size_t(i)];
    if (e.user && *e.user == e.def.default_key) e.user.reset();
  }
  deriveYields();  // 물러난 키는 저장하지 않는 파생 상태(결정 K)
  if (effectiveKeys() != before) {
    applyState();
    emit keysChanged();
  }
  return ignored;
}

QList<QPair<QString, QString>> ActionRegistry::conflicts() const {
  QList<QPair<QString, QString>> out;
  const std::vector<QKeySequence> keys = effectiveKeys();
  for (int i = 0; i < int(entries_.size()); ++i)
    for (int j = i + 1; j < int(entries_.size()); ++j)
      if (keysOverlap(keys[size_t(i)], keys[size_t(j)]) &&
          clashes(entries_[size_t(i)].def.scope, entries_[size_t(j)].def.scope))
        out.append({entries_[size_t(i)].def.id, entries_[size_t(j)].def.id});
  return out;
}

void ActionRegistry::setActiveScopes(QSet<Scope> scopes) {
  active_ = std::move(scopes);
  applyState();
}

void ActionRegistry::setBlocked(const QString& id, bool blocked) {
  if (blocked == blocked_.contains(id)) return;
  if (blocked) blocked_.insert(id);
  else blocked_.remove(id);
  applyState();
}

void ActionRegistry::applyState() {
  const auto isActive = [this](Scope s) { return s == Scope::Global || active_.contains(s); };
  const std::vector<QKeySequence> keys = effectiveKeys();
  for (int i = 0; i < int(entries_.size()); ++i) {
    const Entry& e = entries_[size_t(i)];
    const bool active = isActive(e.def.scope);
    QKeySequence k = keys[size_t(i)];
    // 범위 밖 동작은 비활성만으로 눌리지 않는다(QShortcutMap 은 꺼진 항목을 건너뛴다). 키는 메뉴 표시용으로 남긴다.
    if (active && e.def.scope != Scope::Global && !k.isEmpty()) {
      for (int j = 0; j < int(entries_.size()); ++j) {
        const Scope other = entries_[size_t(j)].def.scope;
        if (j != i && other != Scope::Global && other > e.def.scope && isActive(other) && keys[size_t(j)] == k) {
          k = QKeySequence();
          break;
        }
      }
    }
    e.action->setEnabled(active && !blocked_.contains(e.def.id));
    e.action->setShortcut(e.def.when_unhandled ? QKeySequence() : k);  // 처리 안 된 키 동작은 주 창이 실행한다
    // 메뉴는 떼어진 단축키 대신 이 값(지금 키)을 글자로 보인다(ui::AppBar)
    e.action->setProperty(kMenuKeyProperty, keys[size_t(i)]);
  }
}

QList<QPair<QString, QList<ActionDef>>> ActionRegistry::groupedByScope() const {
  QList<QPair<QString, QList<ActionDef>>> out;
  for (const Scope s : {Scope::Global, Scope::Grid, Scope::Live, Scope::Playback, Scope::Ptz, Scope::Alarm, Scope::GridEdit,
                        Scope::Settings}) {
    QList<ActionDef> defs;
    for (const Entry& e : entries_)
      if (e.def.scope == s) defs << e.def;
    if (!defs.isEmpty()) out.append({scopeName(s), defs});
  }
  return out;
}

QAction* ActionRegistry::unhandledAction(QKeyCombination key) const {
  const std::vector<QKeySequence> keys = effectiveKeys();
  for (size_t i = 0; i < entries_.size(); ++i) {
    const Entry& e = entries_[i];
    if (e.def.when_unhandled && e.action->isEnabled() && keys[i].count() == 1 && keys[i][0] == key) return e.action;
  }
  return nullptr;
}

void registerDefaults(ActionRegistry& r) {
  const auto add = [&r](const QString& id, const QString& name, const QKeySequence& key, Scope scope) {
    r.add({id, name, key, scope});
  };
  const auto ks = [](const char* portable) { return QKeySequence::fromString(QLatin1StringView(portable)); };
  const auto workspace = [](Workspace w) { return QStringLiteral("작업 공간: ") + workspaceName(w); };

  // 전역
  add("app.palette", "명령 팔레트", ks("Ctrl+K"), Scope::Global);
  add("workspace.live", workspace(Workspace::Live), ks("Ctrl+Shift+L"), Scope::Global);
  add("workspace.playback", workspace(Workspace::Playback), ks("Ctrl+Shift+P"), Scope::Global);
  add("workspace.events", workspace(Workspace::Events), ks("Ctrl+Shift+E"), Scope::Global);
  add("workspace.settings", workspace(Workspace::Settings), ks("Ctrl+Shift+S"), Scope::Global);
  add("workspace.diagnostics", workspace(Workspace::Diagnostics), {}, Scope::Global);
  add("app.fullscreen", "전체 화면", ks("F11"), Scope::Global);
  add("tree.search", "카메라 트리 검색", ks("Ctrl+Shift+F"), Scope::Global);
  add("help.shortcuts", "단축키 도움말", ks("F1"), Scope::Global);
  add("app.lock", "세션 잠금", ks("Ctrl+Alt+L"), Scope::Global);
  add("theme.toggle", "테마 전환(다크/라이트)", {}, Scope::Global);
  // 닫기 · 한 단계 뒤로(S15-03): 안쪽(팝업 · 그리드 편집 · 최대화한 그리드)이 받지 않은 Esc 만 — 처리 안 된 키 동작
  r.add({QStringLiteral("app.back"), QStringLiteral("닫기 · 한 단계 뒤로"), ks("Esc"), Scope::Global, true});

  // 그리드
  for (int n = 1; n <= 8; ++n)
    add(QStringLiteral("grid.layout.%1x%1").arg(n), QStringLiteral("그리드 %1×%1").arg(n),
        QKeySequence(Qt::CTRL | Qt::Key(Qt::Key_0 + n)), Scope::Grid);
  for (int n = 1; n <= 9; ++n)
    add(QStringLiteral("tab.goto.%1").arg(n), QStringLiteral("%1번 탭으로 이동").arg(n),
        QKeySequence(Qt::ALT | Qt::Key(Qt::Key_0 + n)), Scope::Grid);
  add("tab.next", "다음 탭", ks("Ctrl+Tab"), Scope::Grid);
  add("tab.prev", "이전 탭", ks("Ctrl+Shift+Tab"), Scope::Grid);
  add("tab.new", "새 탭", ks("Ctrl+T"), Scope::Grid);
  add("tab.close", "탭 닫기", ks("Ctrl+W"), Scope::Grid);
  add("tab.rename", "탭 이름 바꾸기", ks("F2"), Scope::Grid);
  add("tab.rotation.toggle", "탭 순환 켜기/끄기", ks("Ctrl+R"), Scope::Grid);
  add("tile.select.up", "위 타일 선택", ks("Up"), Scope::Grid);
  add("tile.select.down", "아래 타일 선택", ks("Down"), Scope::Grid);
  add("tile.select.left", "왼쪽 타일 선택", ks("Left"), Scope::Grid);
  add("tile.select.right", "오른쪽 타일 선택", ks("Right"), Scope::Grid);
  add("tile.maximize", "타일 최대화", ks("Return"), Scope::Grid);
  add("tile.restore", "타일 복원", {}, Scope::Grid);  // Esc 는 app.back 이 단계별로(최대화 · 복원은 Enter 토글)
  add("tile.clear", "타일 비우기", ks("Del"), Scope::Grid);
  // 그리드 편집(S2) 안에서만 — 디자인 S15 표의 범위(결정 G, PRD R10 도 같은 커밋에서 맞춤)
  add("grid.merge", "선택 셀 병합", ks("Ctrl+M"), Scope::GridEdit);
  add("grid.unmerge", "셀 병합 해제", ks("Ctrl+Shift+M"), Scope::GridEdit);
  add("window.detach.next", "현재 탭을 다음 모니터로 분리", ks("Ctrl+Shift+Right"), Scope::Grid);
  add("window.detach.prev", "현재 탭을 이전 모니터로 분리", ks("Ctrl+Shift+Left"), Scope::Grid);

  // 라이브
  add("live.replay", "인스턴트 리플레이(30초 전)", ks("I"), Scope::Live);
  add("live.snapshot", "스냅샷", ks("S"), Scope::Live);
  add("live.audio", "오디오 켜기/끄기", ks("A"), Scope::Live);
  add("live.zoom", "디지털 줌", ks("Z"), Scope::Live);
  add("live.latency_overlay", "지연 측정 오버레이(끔 · 요약 · 자세히)", ks("Ctrl+Shift+I"), Scope::Live);

  // 재생
  add("playback.toggle", "재생/정지", ks("Space"), Scope::Playback);
  add("playback.reverse", "역방향 재생", ks("J"), Scope::Playback);
  add("playback.stop", "정지", ks("K"), Scope::Playback);
  add("playback.forward", "정방향 재생", ks("L"), Scope::Playback);
  add("playback.frame.prev", "이전 프레임", QKeySequence(Qt::Key_Comma), Scope::Playback);
  add("playback.frame.next", "다음 프레임", QKeySequence(Qt::Key_Period), Scope::Playback);
  add("playback.speed.down", "배속 내림", QKeySequence(Qt::Key_BracketLeft), Scope::Playback);
  add("playback.speed.up", "배속 올림", QKeySequence(Qt::Key_BracketRight), Scope::Playback);
  add("playback.event.prev", "이전 이벤트", ks("PgUp"), Scope::Playback);
  add("playback.event.next", "다음 이벤트", ks("PgDown"), Scope::Playback);
  add("playback.day.start", "그날 처음으로", ks("Home"), Scope::Playback);
  add("playback.day.end", "그날 끝으로", ks("End"), Scope::Playback);
  add("playback.goto_time", "시각으로 이동", ks("Ctrl+G"), Scope::Playback);
  add("timeline.zoom_in", "타임라인 확대", QKeySequence(Qt::Key_Plus), Scope::Playback);
  add("timeline.zoom_out", "타임라인 축소", QKeySequence(Qt::Key_Minus), Scope::Playback);
  add("playback.date", "날짜 선택", ks("Ctrl+D"), Scope::Playback);
  add("playback.snapshot_panel", "스냅샷 패널 접기/펴기", ks("N"), Scope::Playback);
  add("playback.bookmark", "북마크", ks("B"), Scope::Playback);
  add("playback.export", "내보내기", ks("X"), Scope::Playback);
  // S4: 화면 안 단축키였던 스냅샷 · 디지털 줌 · 레이아웃 되돌리기 — 키맵에 있으면 재생 화면이 자기 단축키를 끈다(install.cpp)
  add("playback.snapshot", "스냅샷", ks("S"), Scope::Playback);
  add("playback.zoom", "디지털 줌", ks("Z"), Scope::Playback);
  add("playback.undo", "레이아웃 되돌리기", ks("Ctrl+Z"), Scope::Playback);

  // PTZ — 방향은 숫자패드에서만(KeypadModifier), 줌은 +/-, 프리셋은 P 다음 숫자
  add("ptz.up", "PTZ 위로", QKeySequence(Qt::KeypadModifier | Qt::Key_8), Scope::Ptz);
  add("ptz.down", "PTZ 아래로", QKeySequence(Qt::KeypadModifier | Qt::Key_2), Scope::Ptz);
  add("ptz.left", "PTZ 왼쪽으로", QKeySequence(Qt::KeypadModifier | Qt::Key_4), Scope::Ptz);
  add("ptz.right", "PTZ 오른쪽으로", QKeySequence(Qt::KeypadModifier | Qt::Key_6), Scope::Ptz);
  add("ptz.zoom_in", "PTZ 줌 인", QKeySequence(Qt::Key_Plus), Scope::Ptz);
  add("ptz.zoom_out", "PTZ 줌 아웃", QKeySequence(Qt::Key_Minus), Scope::Ptz);
  for (int n = 1; n <= 9; ++n)
    add(QStringLiteral("ptz.preset.%1").arg(n), QStringLiteral("PTZ 프리셋 %1").arg(n),
        QKeySequence(Qt::Key_P, Qt::Key(Qt::Key_0 + n)), Scope::Ptz);

  // 알람(기본 키 없음)
  add("alarm.ack", "알람 확인", {}, Scope::Alarm);
  add("alarm.ack_all", "알람 모두 확인", {}, Scope::Alarm);

  // 설정 — 페이지 안의 Ctrl+S 는 페이지가 먼저 받는다. 받지 않은 것(목록에 포커스)만 지금 페이지의 저장 단추를 누른다
  r.add({QStringLiteral("settings.save"), QStringLiteral("설정 저장"), ks("Ctrl+S"), Scope::Settings, true});
}

}  // namespace nvr::client::actions
