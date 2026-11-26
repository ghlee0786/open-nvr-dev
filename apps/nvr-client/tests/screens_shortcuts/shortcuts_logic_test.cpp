// S15 단축키 규칙 시험 — 범위 위계 · 위계 경로 · 키 이름 · 충돌(위계 · 나란한 범위 · Esc 예외) · 고칠 쪽 · 덮어쓰기 ·
// 기본 키맵 검사 · 표의 줄(묶음 · 줄 키 이름 · 와이어프레임 이름) · 고르기 · 눌러서 바꾸기 · 시각 표현 ·
// 명령 팔레트 무리(카메라 재생 · 지역 · 북마크 · 시각 · 순환 · 화면 진입 · 결과 없음) · 팔레트 의도.
#include <algorithm>

#include <QSet>
#include <QTimeZone>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "screens/shortcuts/shortcuts_logic.h"

using namespace nvr::client;
using namespace nvr::client::screens::shortcuts;
using actions::ActionDef;
using actions::Scope;

namespace {

QKeySequence ks(const char* s) { return QKeySequence::fromString(QLatin1StringView(s), QKeySequence::PortableText); }

QHash<QString, QKeySequence> defaults(const QList<ActionDef>& defs) {
  QHash<QString, QKeySequence> out;
  for (const ActionDef& d : defs) out.insert(d.id, d.default_key);
  return out;
}

const QTimeZone kSeoul(QByteArrayLiteral("Asia/Seoul"));
QDateTime seoul(int y, int mo, int d, int h, int mi, int s = 0) { return QDateTime(QDate(y, mo, d), QTime(h, mi, s), kSeoul); }

PaletteSources sources() {
  PaletteSources src;
  // 화면이 넘기는 이름 = displayName(와이어프레임 이름)
  src.actions = {{QStringLiteral("workspace.playback"), QStringLiteral("재생 작업 공간"), Scope::Global, ks("Ctrl+Shift+P"), true},
                 {QStringLiteral("playback.toggle"), QStringLiteral("재생 · 정지"), Scope::Playback, ks("Space"), false},
                 {QStringLiteral("playback.goto_time"), QStringLiteral("시각으로 이동"), Scope::Playback, ks("Ctrl+G"), false},
                 {QStringLiteral("tab.rotation.toggle"), QStringLiteral("탭 순환 켜기 · 끄기"), Scope::Grid, ks("Ctrl+R"), true}};
  src.cameras = {{QStringLiteral("c6"), QStringLiteral("주차 BulletCam6"), QStringLiteral("10.0.0.6"), QStringLiteral("주차장 › 지상 A구역")},
                 {QStringLiteral("c7"), QStringLiteral("주차 BulletCam7"), QStringLiteral("10.0.0.7"), QStringLiteral("주차장 › 지상 A구역")},
                 {QStringLiteral("c1"), QStringLiteral("정문 PTZ-09"), QStringLiteral("10.0.0.9"), QStringLiteral("본관")}};
  src.groups = {{QStringLiteral("g1"), QStringLiteral("주차 관제"), {QStringLiteral("c6"), QStringLiteral("c7"), QStringLiteral("c1")}}};
  src.tabs = {{QStringLiteral("t1"), QStringLiteral("정문 감시"), false, 15, ks("Alt+1")},
              {QStringLiteral("t2"), QStringLiteral("주차장"), true, 15, ks("Alt+2")},
              {QStringLiteral("t3"), QStringLiteral("야간 순찰"), true, 30, ks("Alt+3")}};
  src.grid_cameras = {QStringLiteral("c1"), QStringLiteral("c6"), QStringLiteral("c7"), QStringLiteral("c9")};
  src.now = seoul(2026, 10, 23, 14, 33);
  return src;
}

QStringList labels(const PaletteGroup& g) {
  QStringList out;
  for (const PaletteEntry& e : g.entries) out << e.label;
  return out;
}

}  // namespace

TEST(ShortcutsScope, HierarchyAndPath) {
  EXPECT_EQ(scopeChain(Scope::Ptz), (QList<Scope>{Scope::Ptz, Scope::Grid, Scope::Live, Scope::Global}));
  EXPECT_EQ(scopeChain(Scope::Playback), (QList<Scope>{Scope::Playback, Scope::Global}));
  EXPECT_TRUE(scopesRelated(Scope::Live, Scope::Grid));
  EXPECT_TRUE(scopesRelated(Scope::Ptz, Scope::Live));
  EXPECT_TRUE(scopesRelated(Scope::Alarm, Scope::Global));
  EXPECT_FALSE(scopesRelated(Scope::Live, Scope::Playback));  // 나란한 범위
  EXPECT_FALSE(scopesRelated(Scope::Ptz, Scope::Playback));
  EXPECT_FALSE(scopesRelated(Scope::Alarm, Scope::Grid));
  EXPECT_EQ(scopePath(Scope::Global), QStringLiteral("전역"));
  EXPECT_EQ(scopePath(Scope::Grid), QStringLiteral("라이브 › 그리드"));
  EXPECT_EQ(scopePath(Scope::Ptz), QStringLiteral("라이브 › 그리드 › PTZ"));
  EXPECT_EQ(scopePath(Scope::Playback), QStringLiteral("재생"));
  EXPECT_EQ(scopeFilterNames().size(), 9);
  EXPECT_EQ(scopeFromName(QStringLiteral("PTZ")), Scope::Ptz);
  EXPECT_FALSE(scopeFromName(QStringLiteral("전체")).has_value());
  EXPECT_EQ(scopeFromName(QStringLiteral("그리드 편집")), Scope::GridEdit);  // 결정 G
  EXPECT_EQ(scopePath(Scope::GridEdit), QStringLiteral("그리드 편집"));
  EXPECT_EQ(scopeFromName(QStringLiteral("설정")), Scope::Settings);  // S15 — 설정 범위(설정 저장 Ctrl+S)
}

TEST(ShortcutsKeys, Labels) {
  EXPECT_EQ(keyLabel(QKeySequence()), QStringLiteral("키 없음"));
  EXPECT_EQ(keyLabel(ks("Ctrl+Shift+S")), QStringLiteral("Ctrl+Shift+S"));
  EXPECT_EQ(keyLabel(ks("Return")), QStringLiteral("Enter"));
  EXPECT_EQ(keyLabel(ks("Ctrl+Return")), QStringLiteral("Ctrl+Enter"));
  EXPECT_EQ(keyLabel(ks("PgDown")), QStringLiteral("PgDn"));
  EXPECT_EQ(keyLabel(QKeySequence(Qt::KeypadModifier | Qt::Key_8)), QStringLiteral("숫자패드 8"));
  EXPECT_TRUE(isStepwise(ks("Esc")));
  EXPECT_FALSE(isStepwise(ks("Shift+Esc")));
}

TEST(ShortcutsKeys, ConflictsFollowHierarchy) {
  const QList<ActionDef> defs = {{QStringLiteral("ws.settings"), QStringLiteral("설정 작업 공간"), ks("Ctrl+Shift+S"), Scope::Global},
                                 {QStringLiteral("live.snapshot"), QStringLiteral("스냅샷"), ks("S"), Scope::Live},
                                 {QStringLiteral("grid.s"), QStringLiteral("그리드 S"), ks("Q"), Scope::Grid},
                                 {QStringLiteral("pb.snapshot"), QStringLiteral("재생 스냅샷"), ks("S"), Scope::Playback},
                                 {QStringLiteral("tile.restore"), QStringLiteral("복원"), ks("Esc"), Scope::Grid},
                                 {QStringLiteral("app.back"), QStringLiteral("뒤로"), ks("Esc"), Scope::Global}};
  QHash<QString, QKeySequence> keys = defaults(defs);
  // 라이브 S 와 재생 S 는 나란한 범위 · Esc 는 단계별 — 충돌 없음
  EXPECT_TRUE(findConflicts(defs, keys).isEmpty());

  keys[QStringLiteral("live.snapshot")] = ks("Ctrl+Shift+S");  // 전역과 부딪힘
  const QList<KeyConflict> c = findConflicts(defs, keys);
  ASSERT_EQ(c.size(), 1);
  EXPECT_EQ(c[0], (KeyConflict{QStringLiteral("ws.settings"), QStringLiteral("live.snapshot"), ks("Ctrl+Shift+S")}));
  EXPECT_EQ(deeperOf(defs, c[0]), QStringLiteral("live.snapshot"));

  // 그리드는 라이브 안 — 같은 키 금지
  keys[QStringLiteral("live.snapshot")] = ks("S");
  keys[QStringLiteral("grid.s")] = ks("S");
  ASSERT_EQ(findConflicts(defs, keys).size(), 1);
  EXPECT_EQ(deeperOf(defs, findConflicts(defs, keys)[0]), QStringLiteral("grid.s"));
  EXPECT_EQ(conflictsFor(defs, keys, QStringLiteral("grid.s"), ks("S")), QStringList{QStringLiteral("live.snapshot")});
  EXPECT_TRUE(conflictsFor(defs, keys, QStringLiteral("grid.s"), QKeySequence()).isEmpty());
  EXPECT_TRUE(conflictsFor(defs, keys, QStringLiteral("pb.snapshot"), ks("S")).isEmpty());  // 재생은 나란하다
}

TEST(ShortcutsKeys, OverridesAndCount) {
  const QList<ActionDef> defs = {{QStringLiteral("a"), QStringLiteral("A"), ks("Ctrl+A"), Scope::Global},
                                 {QStringLiteral("b"), QStringLiteral("B"), ks("B"), Scope::Live}};
  QHash<QString, QKeySequence> keys = defaults(defs);
  EXPECT_EQ(changedCount(defs, keys), 0);
  keys[QStringLiteral("a")] = ks("Ctrl+Shift+A");
  keys[QStringLiteral("b")] = QKeySequence();
  const auto o = overridesFrom(defs, keys);
  EXPECT_EQ(o, (std::map<std::string, std::string>{{"a", "Ctrl+Shift+A"}, {"b", ""}}));
  EXPECT_EQ(changedCount(defs, keys), 2);
  const QString html = summaryHtml(defs, keys);
  EXPECT_TRUE(html.contains(QStringLiteral("Ctrl+Shift+A")));
  EXPECT_TRUE(html.contains(QStringLiteral("키 없음")));
}

// 기본 키맵도 같은 검사를 단위 시험으로(S15-03 · 스토리보드 "기본 키맵 — 범위 안에서 겹치는 키 없음").
// 설계 기본 키맵(와이어프레임 defs 56줄 + 스토리보드의 지연 표시 Ctrl+Shift+I)에는 충돌이 없어야 한다.
TEST(ShortcutsKeys, DesignDefaultKeymapHasNoConflicts) {
  const QList<DesignRow>& rows = designKeymap();
  EXPECT_EQ(rows.size(), 57);
  QSet<QString> ids;
  for (const DesignRow& r : rows) {
    EXPECT_FALSE(ids.contains(r.id)) << r.id.toStdString();
    ids.insert(r.id);
    EXPECT_FALSE(r.keys.isEmpty()) << r.id.toStdString();
    EXPECT_TRUE(scopeFilterNames().contains(r.scope)) << r.id.toStdString();
  }
  const QList<DesignConflict> none = findDesignConflicts(rows);
  for (const DesignConflict& c : none) ADD_FAILURE() << c.a.toStdString() << " <-> " << c.b.toStdString();

  // 와이어프레임 처음 상태(pick live.snapshot = 1 → Ctrl+Shift+S)는 충돌 1건 — 전역 · 설정 작업 공간 ↔ 라이브 · 스냅샷
  const QList<DesignConflict> one = findDesignConflicts(rows, {{QStringLiteral("live.snapshot"), {ks("Ctrl+Shift+S")}}});
  ASSERT_EQ(one.size(), 1);
  EXPECT_EQ(one[0].a, QStringLiteral("ws.settings"));
  EXPECT_EQ(one[0].b, QStringLiteral("live.snapshot"));
  // 위계: 그리드 편집 · 설정은 전역 바로 아래, 그리드(라이브 안)와 나란하다(ge.undo Ctrl+Z ↔ layout.undo Ctrl+Z 허용)
  EXPECT_EQ(designScopeChain(QStringLiteral("PTZ")),
            (QStringList{QStringLiteral("PTZ"), QStringLiteral("그리드"), QStringLiteral("라이브"), QStringLiteral("전역")}));
  EXPECT_EQ(designScopeChain(QStringLiteral("그리드 편집")), (QStringList{QStringLiteral("그리드 편집"), QStringLiteral("전역")}));
  EXPECT_FALSE(designScopesRelated(QStringLiteral("그리드 편집"), QStringLiteral("그리드")));
  EXPECT_TRUE(designScopesRelated(QStringLiteral("설정"), QStringLiteral("전역")));
  // 그리드 분할을 PTZ 프리셋과 같은 Ctrl+숫자로 두면 위계 충돌(PTZ 는 그리드 안)
  QList<QKeySequence> ctrl_digits;
  for (int i = 1; i <= 9; ++i) ctrl_digits << QKeySequence(Qt::CTRL | Qt::Key(Qt::Key_0 + i));
  const QList<DesignConflict> ptz = findDesignConflicts(rows, {{QStringLiteral("ptz.preset"), ctrl_digits}});
  ASSERT_EQ(ptz.size(), 1);
  EXPECT_EQ(ptz[0].a, QStringLiteral("grid.layout"));
}

// 같은 검사를 지금 레지스트리 기본값(registerDefaults)에 — 위계 충돌 0
TEST(ShortcutsKeys, RegistryDefaultKeymapHasNoConflicts) {
  actions::ActionRegistry registry;
  actions::registerDefaults(registry);
  const QList<ActionDef> defs = registry.all();
  EXPECT_TRUE(registry.conflicts().isEmpty());  // 레지스트리 자체의 (좁은) 규칙
  const QList<KeymapEntry> entries = keymapEntries(defs);
  for (const EntryConflict& c : findEntryConflicts(entries, defaults(defs)))
    ADD_FAILURE() << c.a.toStdString() << " <-> " << c.b.toStdString() << " " << conflictKeyLabel(c.keys).toStdString();
  // 이번에 맞춘 두 줄은 설계와 키가 같다
  for (const DesignGap& g : designGaps(entries, defs))
    if (g.kind == DesignGap::Kind::Key) {
      EXPECT_NE(g.row, QStringLiteral("ptz.preset")) << g.detail.toStdString();
      EXPECT_NE(g.row, QStringLiteral("live.latency")) << g.detail.toStdString();
    }
}

// 한 글자 키와 그 키로 시작하는 묶음(P ↔ P 다음 숫자)도 충돌로 보인다
TEST(ShortcutsKeys, PrefixOverlapIsConflict) {
  actions::ActionRegistry registry;
  actions::registerDefaults(registry);
  const QList<ActionDef> defs = registry.all();
  const QList<KeymapEntry> entries = keymapEntries(defs);
  QHash<QString, QKeySequence> keys = defaults(defs);
  keys[QStringLiteral("live.snapshot")] = ks("P");
  const QList<EntryConflict> ec = findEntryConflicts(entries, keys);
  ASSERT_EQ(ec.size(), 1);
  EXPECT_EQ(ec[0].a, QStringLiteral("live.snapshot"));
  EXPECT_EQ(ec[0].b, QStringLiteral("ptz.preset"));
  EXPECT_EQ(conflictKeyLabel(ec[0].keys), QStringLiteral("P"));
  EXPECT_EQ(deeperEntry(entries, ec[0]), QStringLiteral("ptz.preset"));
  EXPECT_EQ(findConflicts(defs, keys).size(), 9);
  EXPECT_EQ(conflictsFor(defs, defaults(defs), QStringLiteral("live.snapshot"), ks("P")).size(), 9);
  EXPECT_EQ(entryConflictsFor(entries, defaults(defs), QStringLiteral("live.snapshot"), {ks("P")}), QStringList{QStringLiteral("ptz.preset")});
  // 나란한 범위는 그대로 허용
  EXPECT_TRUE(entryConflictsFor(entries, defaults(defs), QStringLiteral("playback.export"), {ks("P")}).isEmpty());
  const QList<DesignConflict> dc = findDesignConflicts(designKeymap(), {{QStringLiteral("live.snapshot"), {ks("P")}}});
  ASSERT_EQ(dc.size(), 1);
  EXPECT_EQ(dc[0].b, QStringLiteral("ptz.preset"));
}

// 설계와 레지스트리의 차이 — 없는 동작 · 다른 기본 키 · 다른 범위
TEST(ShortcutsKeys, DesignGaps) {
  QList<ActionDef> defs;
  for (int i = 1; i <= 9; ++i)
    defs << ActionDef{QStringLiteral("ptz.preset.%1").arg(i), QStringLiteral("프리셋"), QKeySequence(Qt::CTRL | Qt::Key(Qt::Key_0 + i)), Scope::Ptz};
  defs << ActionDef{QStringLiteral("app.palette"), QStringLiteral("명령 팔레트"), ks("Ctrl+K"), Scope::Global}
       << ActionDef{QStringLiteral("tab.rotation.toggle"), QStringLiteral("순환"), ks("Ctrl+R"), Scope::Grid};
  const QList<DesignGap> gaps = designGaps(keymapEntries(defs), defs);
  auto has = [&](DesignGap::Kind k, const char* row) {
    return std::any_of(gaps.begin(), gaps.end(), [&](const DesignGap& g) { return g.kind == k && g.row == QLatin1String(row); });
  };
  EXPECT_TRUE(has(DesignGap::Kind::Key, "ptz.preset"));
  EXPECT_TRUE(has(DesignGap::Kind::Scope, "live.rotate"));  // 설계 라이브 · 등록 그리드
  EXPECT_TRUE(has(DesignGap::Kind::Missing, "app.back"));
  EXPECT_FALSE(has(DesignGap::Kind::Missing, "app.palette"));
  EXPECT_FALSE(has(DesignGap::Kind::Key, "app.palette"));
}


// S4: 설계의 재생 스냅샷(S) · 디지털 줌(Z) 줄이 등록된 키맵 동작과 이어진다(없는 동작 · 다른 키 · 다른 범위 없음)
TEST(ShortcutsKeys, PlaybackSnapshotZoomMatchDesign) {
  actions::ActionRegistry registry;
  actions::registerDefaults(registry);
  const QList<ActionDef> defs = registry.all();
  for (const DesignGap& g : designGaps(keymapEntries(defs), defs))
    if (g.row == QLatin1String("pb.snapshot") || g.row == QLatin1String("pb.zoom")) ADD_FAILURE() << g.detail.toStdString();
  const QList<KeymapEntry> entries = keymapEntries(defs);
  for (const char* id : {"playback.snapshot", "playback.zoom", "playback.undo"})
    EXPECT_TRUE(std::any_of(entries.begin(), entries.end(), [&](const KeymapEntry& e) { return e.id == QLatin1String(id); })) << id;
}

// 결정 G: 실제 기본 키맵에서 그리드 편집의 병합 · 해제는 설계 범위와 같다(범위 차이 없음)
TEST(ShortcutsKeys, GridEditScopeMatchesDesign) {
  actions::ActionRegistry registry;
  actions::registerDefaults(registry);
  const QList<ActionDef> defs = registry.all();
  for (const DesignGap& g : designGaps(keymapEntries(defs), defs))
    if (g.row == QLatin1String("ge.merge") || g.row == QLatin1String("ge.unmerge")) ADD_FAILURE() << g.detail.toStdString();
  EXPECT_EQ(scopeChain(Scope::GridEdit), (QList<Scope>{Scope::GridEdit, Scope::Global}));
  EXPECT_TRUE(scopeOrder().contains(Scope::GridEdit));
  EXPECT_EQ(scopeFromName(QStringLiteral("그리드 편집")), Scope::GridEdit);
}

// 키맵 표의 줄 — 묶음(분할 프리셋 · 탭 이동 · 방향키 · 팬 틸트 · JKL …)과 줄 키 이름, 와이어프레임 이름
TEST(ShortcutsKeymap, EntriesGroupMembersAndLabelKeys) {
  actions::ActionRegistry registry;
  actions::registerDefaults(registry);
  const QList<ActionDef> defs = registry.all();
  const QList<KeymapEntry> entries = keymapEntries(defs);
  const QHash<QString, QKeySequence> keys = defaults(defs);
  auto label = [&](const char* id) {
    const KeymapEntry* e = findEntry(entries, QString::fromLatin1(id));
    return e ? entryKeyLabel(entryKeys(*e, keys)) : QStringLiteral("(없음)");
  };
  auto name = [&](const char* id) {
    const KeymapEntry* e = findEntry(entries, QString::fromLatin1(id));
    return e ? e->name : QStringLiteral("(없음)");
  };
  EXPECT_LT(entries.size(), defs.size());
  EXPECT_EQ(findEntry(entries, QStringLiteral("grid.layout"))->members.size(), 8);
  EXPECT_EQ(entryIdOf(entries, QStringLiteral("grid.layout.3x3")), QStringLiteral("grid.layout"));
  EXPECT_EQ(entryIdOf(entries, QStringLiteral("live.snapshot")), QStringLiteral("live.snapshot"));
  EXPECT_EQ(label("grid.layout"), QStringLiteral("Ctrl+1…8"));
  EXPECT_EQ(label("tab.goto"), QStringLiteral("Alt+1…9"));
  EXPECT_EQ(label("tile.select"), QStringLiteral("방향키"));
  EXPECT_EQ(label("window.detach"), QStringLiteral("Ctrl+Shift+→ / ←"));
  EXPECT_EQ(label("ptz.move"), QStringLiteral("숫자패드 8 2 4 6"));
  EXPECT_EQ(label("playback.jkl"), QStringLiteral("J K L"));
  EXPECT_EQ(label("playback.frame"), QStringLiteral(", ."));
  EXPECT_EQ(label("playback.speed"), QStringLiteral("[ ]"));
  EXPECT_EQ(label("playback.event"), QStringLiteral("PgUp PgDn"));
  EXPECT_EQ(label("playback.day"), QStringLiteral("Home End"));
  EXPECT_EQ(label("tile.maximize"), QStringLiteral("Enter"));
  EXPECT_EQ(name("grid.layout"), QStringLiteral("분할 프리셋 1~8번째"));
  EXPECT_EQ(name("workspace.playback"), QStringLiteral("재생 작업 공간"));
  EXPECT_EQ(name("tab.rotation.toggle"), QStringLiteral("탭 순환 켜기 · 끄기"));
  EXPECT_EQ(name("help.shortcuts"), QStringLiteral("도움말"));
  // "P 다음 숫자"
  QList<QKeySequence> p;
  for (int i = 1; i <= 9; ++i) p << QKeySequence(Qt::Key_P, Qt::Key(Qt::Key_0 + i));
  EXPECT_EQ(entryKeyLabel(p), QStringLiteral("P 다음 숫자"));
  EXPECT_EQ(entryKeyLabel(QList<QKeySequence>(4)), QStringLiteral("키 없음"));
  // 바꾼 줄 수 — 묶음은 멤버를 여럿 바꿔도 한 줄
  QHash<QString, QKeySequence> changed = keys;
  changed[QStringLiteral("grid.layout.1x1")] = QKeySequence();
  changed[QStringLiteral("grid.layout.2x2")] = QKeySequence();
  EXPECT_EQ(changedEntryCount(entries, defs, changed), 1);
  EXPECT_TRUE(summaryHtml(defs, keys).contains(QStringLiteral("Ctrl+1…8")));
}

// 키 바꾸기 띠의 고르기(와이어프레임 defs[].opts)와 눌러서 바꾸기
TEST(ShortcutsKeymap, ChoicesAndKeyPress) {
  actions::ActionRegistry registry;
  actions::registerDefaults(registry);
  const QList<ActionDef> defs = registry.all();
  const QList<KeymapEntry> entries = keymapEntries(defs);
  const KeymapEntry* snap = findEntry(entries, QStringLiteral("live.snapshot"));
  const KeymapEntry* preset = findEntry(entries, QStringLiteral("ptz.preset"));
  const KeymapEntry* layout = findEntry(entries, QStringLiteral("grid.layout"));
  const KeymapEntry* move = findEntry(entries, QStringLiteral("ptz.move"));
  ASSERT_TRUE(snap && preset && layout && move);

  const QList<KeyChoice> sc = keyChoices(*snap, defs);
  ASSERT_EQ(sc.size(), 2);
  EXPECT_TRUE(sc[0].is_default);
  EXPECT_EQ(sc[0].keys, QList<QKeySequence>{ks("S")});
  EXPECT_EQ(sc[1].keys, QList<QKeySequence>{ks("Ctrl+Shift+S")});
  const QList<KeyChoice> pc = keyChoices(*preset, defs);
  ASSERT_EQ(pc.size(), 1);  // 와이어프레임 opts — P 다음 숫자 하나
  EXPECT_TRUE(pc[0].is_default);
  EXPECT_EQ(entryKeyLabel(pc[0].keys), QStringLiteral("P 다음 숫자"));
  // 분할 프리셋과 부딪히지 않는다
  QHash<QString, QKeySequence> keys = defaults(defs);
  for (qsizetype i = 0; i < preset->members.size(); ++i) keys[preset->members[i]] = pc[0].keys[i];
  EXPECT_TRUE(findEntryConflicts(entries, keys).isEmpty());
  EXPECT_EQ(entryConflictsFor(entries, keys, QStringLiteral("live.snapshot"), {ks("Ctrl+Shift+S")}),
            QStringList{QStringLiteral("workspace.settings")});

  // 하나짜리 줄 = 누른 키, 숫자 묶음 = 같은 수식 키 + 1…n 또는 "그 키 다음 숫자", 방향 묶음 = 고르기만
  EXPECT_TRUE(acceptsKeyPress(*snap, defs));
  EXPECT_TRUE(acceptsKeyPress(*preset, defs));  // P 다음 숫자도 눌러서 바꾼다
  EXPECT_EQ(entryKeyLabel(*keysFromPress(*preset, defs, QKeyCombination(Qt::ControlModifier, Qt::Key_5))), QStringLiteral("Ctrl+1…9"));
  EXPECT_EQ(keysFromPress(*snap, defs, QKeyCombination(Qt::ShiftModifier, Qt::Key_I)), QList<QKeySequence>{ks("Shift+I")});
  const auto alt = keysFromPress(*layout, defs, QKeyCombination(Qt::AltModifier, Qt::Key_1));
  ASSERT_TRUE(alt.has_value());
  EXPECT_EQ(entryKeyLabel(*alt), QStringLiteral("Alt+1…8"));
  const auto then = keysFromPress(*preset, defs, QKeyCombination(Qt::NoModifier, Qt::Key_P));
  ASSERT_TRUE(then.has_value());
  EXPECT_EQ(entryKeyLabel(*then), QStringLiteral("P 다음 숫자"));
  EXPECT_FALSE(acceptsKeyPress(*move, defs));
  EXPECT_FALSE(keysFromPress(*move, defs, QKeyCombination(Qt::NoModifier, Qt::Key_W)).has_value());
}

TEST(ShortcutsTime, Expressions) {
  const QDateTime now = seoul(2026, 10, 23, 14, 33);
  EXPECT_EQ(parseTimeExpression(QStringLiteral("어제 14:30"), now), seoul(2026, 10, 22, 14, 30));
  EXPECT_EQ(parseTimeExpression(QStringLiteral("오늘 09:05:07"), now), seoul(2026, 10, 23, 9, 5, 7));
  EXPECT_EQ(parseTimeExpression(QStringLiteral("-15m"), now), seoul(2026, 10, 23, 14, 18));
  EXPECT_EQ(parseTimeExpression(QStringLiteral("-2h"), now), seoul(2026, 10, 23, 12, 33));
  EXPECT_EQ(parseTimeExpression(QStringLiteral("10/21 02:41"), now), seoul(2026, 10, 21, 2, 41));
  EXPECT_EQ(parseTimeExpression(QStringLiteral("12/25 10:00"), now), seoul(2025, 12, 25, 10, 0));  // 앞으로의 날짜는 지난해
  EXPECT_EQ(parseTimeExpression(QStringLiteral("2026-10-01 08:00"), now), seoul(2026, 10, 1, 8, 0));
  EXPECT_EQ(parseTimeExpression(QStringLiteral("13:00"), now), seoul(2026, 10, 23, 13, 0));
  EXPECT_FALSE(parseTimeExpression(QStringLiteral("25:00"), now).has_value());
  EXPECT_FALSE(parseTimeExpression(QStringLiteral("정문"), now).has_value());
  EXPECT_FALSE(parseTimeExpression(QString(), now).has_value());
}

TEST(ShortcutsPalette, CameraPlaybackQuery) {
  const QList<PaletteGroup> g = paletteGroups(QStringLiteral("주차 재생"), sources());
  ASSERT_EQ(g.size(), 2);
  EXPECT_EQ(g[0].title, QStringLiteral("카메라"));
  // 와이어프레임 qdefs: Enter 가 여는 첫 항목만 "(오늘)"
  EXPECT_EQ(labels(g[0]), (QStringList{QStringLiteral("주차 BulletCam6 · 재생 (오늘)"), QStringLiteral("주차 BulletCam7 · 재생"),
                                       QStringLiteral("그룹 주차 관제 · 재생 2×2")}));
  EXPECT_EQ(g[0].entries[0].meta, QStringLiteral("주차장 › 지상 A구역"));
  EXPECT_EQ(g[0].entries[2].meta, QStringLiteral("3대"));
  EXPECT_EQ(g[1].title, QStringLiteral("동작"));
  EXPECT_EQ(labels(g[1]), (QStringList{QStringLiteral("재생 작업 공간으로"), QStringLiteral("탭 주차장으로 이동")}));
  EXPECT_EQ(g[1].entries[0].key, ks("Ctrl+Shift+P"));
  EXPECT_EQ(g[1].entries[1].key, ks("Alt+2"));

  const auto [id, args] = paletteIntent(g[0].entries[0]);
  EXPECT_EQ(id, QStringLiteral("playback.open"));
  EXPECT_EQ(args.value(QStringLiteral("cameras")).toStringList(), QStringList{QStringLiteral("c6")});
  EXPECT_EQ(args.value(QStringLiteral("at_us")).toLongLong(), seoul(2026, 10, 23, 0, 0).toMSecsSinceEpoch() * 1000);
}

// 지역(경로) · 북마크 무리 — 도움말 "동작 · 카메라 · 그룹 · 지역 · 탭 · 북마크 · 시각"
TEST(ShortcutsPalette, RegionAndBookmark) {
  PaletteSources src = sources();
  src.regions = {{QStringLiteral("rp"), QStringLiteral("본관"), {QStringLiteral("c1")}}};
  src.bookmarks = {{QStringLiteral("b1"), QStringLiteral("본관 출입 확인"), QStringLiteral("c1"), QStringLiteral("정문 PTZ-09"),
                    seoul(2026, 10, 22, 9, 15)}};
  const QList<PaletteGroup> g = paletteGroups(QStringLiteral("본관"), src);
  ASSERT_GE(g.size(), 2);
  EXPECT_EQ(g[0].title, QStringLiteral("카메라"));
  EXPECT_TRUE(labels(g[0]).contains(QStringLiteral("지역 본관 · 재생 1×1")));
  EXPECT_EQ(g[1].title, QStringLiteral("북마크"));
  EXPECT_EQ(labels(g[1]), QStringList{QStringLiteral("북마크 본관 출입 확인")});
  EXPECT_EQ(g[1].entries[0].meta, QStringLiteral("정문 PTZ-09 · 10-22 09:15"));
  const auto [id, args] = paletteIntent(g[1].entries[0]);
  EXPECT_EQ(id, QStringLiteral("playback.open"));
  EXPECT_EQ(args.value(QStringLiteral("cameras")).toStringList(), QStringList{QStringLiteral("c1")});
  EXPECT_EQ(args.value(QStringLiteral("at_us")).toLongLong(), seoul(2026, 10, 22, 9, 15).toMSecsSinceEpoch() * 1000);
}

TEST(ShortcutsPalette, TimeQuery) {
  const QList<PaletteGroup> g = paletteGroups(QStringLiteral("어제 14:30"), sources());
  ASSERT_EQ(g.size(), 2);
  EXPECT_EQ(g[0].title, QStringLiteral("시각"));
  EXPECT_EQ(labels(g[0]), (QStringList{QStringLiteral("2026-10-22 14:30:00 재생"), QStringLiteral("그 시각 ±5분 이벤트 검색")}));
  EXPECT_EQ(g[0].entries[0].meta, QStringLiteral("그리드 카메라 4대"));
  EXPECT_EQ(labels(g[1]), QStringList{QStringLiteral("시각으로 이동")});

  const auto [id, args] = paletteIntent(g[0].entries[1]);
  EXPECT_EQ(id, QStringLiteral("events.search"));
  const qint64 at = seoul(2026, 10, 22, 14, 30).toMSecsSinceEpoch() * 1000;
  EXPECT_EQ(args.value(QStringLiteral("from_us")).toLongLong(), at - 300'000'000);
  EXPECT_EQ(args.value(QStringLiteral("to_us")).toLongLong(), at + 300'000'000);
  EXPECT_EQ(args.value(QStringLiteral("cameras")).toStringList().size(), 4);
}

TEST(ShortcutsPalette, RotationAndEmpty) {
  const QList<PaletteGroup> g = paletteGroups(QStringLiteral("순환"), sources());
  ASSERT_EQ(g.size(), 2);
  EXPECT_EQ(g[0].title, QStringLiteral("동작"));
  // 동작 + 동작으로 등록되지 않은 화면 진입(순환 규칙 편집 = 그리드 편집 의도)
  EXPECT_EQ(labels(g[0]), (QStringList{QStringLiteral("탭 순환 켜기 · 끄기"), QStringLiteral("순환 규칙 편집")}));
  EXPECT_EQ(g[0].entries[0].meta, QStringLiteral("그리드"));
  EXPECT_EQ(g[0].entries[1].meta, QStringLiteral("그리드 편집"));
  EXPECT_EQ(g[0].entries[1].kind, PaletteEntry::Kind::Screen);
  EXPECT_EQ(paletteIntent(g[0].entries[1]).first, QStringLiteral("grid.edit"));
  EXPECT_EQ(g[1].title, QStringLiteral("탭"));
  EXPECT_EQ(labels(g[1]), (QStringList{QStringLiteral("주차장"), QStringLiteral("야간 순찰")}));
  EXPECT_EQ(g[1].entries[1].meta, QStringLiteral("순환 · 30초"));

  EXPECT_TRUE(paletteGroups(QStringLiteral("없는것zz"), sources()).isEmpty());
  // 빈 검색어 = 자주 쓰는 동작
  const QList<PaletteGroup> empty = paletteGroups({}, sources());
  ASSERT_EQ(empty.size(), 1);
  EXPECT_EQ(labels(empty[0]), QStringList{QStringLiteral("재생 작업 공간으로")});
  // 카메라 이름 · IP
  const QList<PaletteGroup> ip = paletteGroups(QStringLiteral("10.0.0.9"), sources());
  ASSERT_FALSE(ip.isEmpty());
  EXPECT_EQ(labels(ip[0]).value(0), QStringLiteral("정문 PTZ-09"));
  EXPECT_EQ(paletteIntent(ip[0].entries[0]).first, QStringLiteral("live.focusCamera"));
}
