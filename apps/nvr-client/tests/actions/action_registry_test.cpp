// src/actions ActionRegistry 시험 — 기본 등록 · R10 키 · 충돌 규칙 · 덮어쓰기 왕복 · 범위 전환
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QLineEdit>
#include <QVBoxLayout>
#include <QSignalSpy>
#include <QTest>
#include <QWidget>
#include <gtest/gtest.h>

#include "actions/action_registry.h"

using namespace nvr::client::actions;

namespace {

QKeySequence k(const char* portable) { return QKeySequence::fromString(QLatin1StringView(portable)); }

QString portable(const QKeySequence& key) { return key.toString(QKeySequence::PortableText); }

struct Defaults : ::testing::Test {
  void SetUp() override { registerDefaults(reg); }
  ActionRegistry reg;
};

}  // namespace

TEST_F(Defaults, AllContractIdsWithR10Keys) {
  // 전역 12 · 그리드 34 · 라이브 5 · 재생 22 · PTZ 15 · 알람 2 · 설정 1(S15 — app.back · settings.save · S4 — 재생 스냅샷 · 줌 · 되돌리기)
  EXPECT_EQ(reg.all().size(), 91);
  EXPECT_TRUE(reg.conflicts().isEmpty());

  EXPECT_EQ(portable(reg.key("app.palette")), "Ctrl+K");
  EXPECT_EQ(portable(reg.key("workspace.live")), "Ctrl+Shift+L");
  EXPECT_EQ(portable(reg.key("grid.layout.4x4")), "Ctrl+4");
  EXPECT_EQ(portable(reg.key("tab.goto.3")), "Alt+3");
  EXPECT_EQ(portable(reg.key("app.fullscreen")), "F11");
  EXPECT_EQ(portable(reg.key("playback.toggle")), "Space");
  EXPECT_EQ(reg.key("ptz.up"), QKeySequence(Qt::KeypadModifier | Qt::Key_8));
  EXPECT_EQ(portable(reg.key("ptz.up")), "Num+8");
  EXPECT_EQ(portable(reg.key("ptz.preset.9")), "P, 9");  // 디자인 S15 — P 다음 숫자
  EXPECT_EQ(portable(reg.key("live.latency_overlay")), "Ctrl+Shift+I");
  EXPECT_EQ(portable(reg.key("window.detach.next")), "Ctrl+Shift+Right");
  EXPECT_TRUE(reg.key("alarm.ack_all").isEmpty());
  EXPECT_TRUE(reg.key("없는.동작").isEmpty());

  QAction* palette = reg.action("app.palette");
  ASSERT_NE(palette, nullptr);
  EXPECT_EQ(palette->objectName(), "app.palette");
  EXPECT_EQ(palette->text(), "명령 팔레트");
  EXPECT_EQ(palette->shortcut(), k("Ctrl+K"));
  EXPECT_EQ(palette->shortcutContext(), Qt::ApplicationShortcut);
  EXPECT_EQ(reg.action("grid.merge")->shortcutContext(), Qt::WindowShortcut);
  // 결정 G: 병합 · 병합 해제는 그리드 편집 범위(디자인 S15 표 · S15-03 — 전역 바로 아래, 라이브 그리드와 나란함)
  EXPECT_EQ(reg.def("grid.merge").scope, Scope::GridEdit);
  EXPECT_EQ(reg.def("grid.unmerge").scope, Scope::GridEdit);
  EXPECT_EQ(scopeName(Scope::GridEdit), "그리드 편집");
  for (const ActionDef& d : reg.all()) EXPECT_FALSE(d.name.isEmpty()) << d.id.toStdString();
}

TEST_F(Defaults, GroupedByScopeForHelp) {
  const auto groups = reg.groupedByScope();
  ASSERT_EQ(groups.size(), 8);  // 결정 G — 그리드 편집, S15 — 설정
  EXPECT_EQ(groups[0].first, "전역");
  EXPECT_EQ(groups[4].first, "PTZ");
  EXPECT_EQ(groups[0].second.size(), 12);
  EXPECT_EQ(groups[1].second.size(), 32);  // 병합 · 해제 둘이 그리드 편집으로
  EXPECT_EQ(groups[6].first, "그리드 편집");
  EXPECT_EQ(groups[6].second.size(), 2);
  EXPECT_EQ(groups[5].second.size(), 2);
  EXPECT_EQ(groups[7].first, "설정");
  EXPECT_EQ(groups[7].second.size(), 1);
  qsizetype total = 0;
  for (const auto& g : groups) total += g.second.size();
  EXPECT_EQ(total, reg.all().size());
}

// S15: 설정 범위 · 설정 저장(Ctrl+S) · 닫기 · 한 단계 뒤로(Esc) — 둘 다 처리 안 된 키 동작이라 단축키로 걸지 않는다.
// 타일 복원은 Esc 를 app.back 에 넘기고 키가 없다(최대화 · 복원은 Enter 토글, 디자인 S15 표).
TEST_F(Defaults, SettingsScopeSaveAndStepBack) {
  EXPECT_EQ(scopeName(Scope::Settings), "설정");
  EXPECT_EQ(reg.def("settings.save").scope, Scope::Settings);
  EXPECT_EQ(portable(reg.key("settings.save")), "Ctrl+S");
  EXPECT_EQ(reg.def("app.back").scope, Scope::Global);
  EXPECT_EQ(portable(reg.key("app.back")), "Esc");
  EXPECT_TRUE(reg.key("tile.restore").isEmpty());
  EXPECT_TRUE(reg.conflicts().isEmpty());
  QAction* back = reg.action("app.back");
  ASSERT_NE(back, nullptr);
  EXPECT_TRUE(back->shortcut().isEmpty());  // QShortcut 이 아니다 — 팝업 · 편집의 Esc 를 가로채지 않는다
  EXPECT_EQ(back->property(kMenuKeyProperty).value<QKeySequence>(), k("Esc"));  // 메뉴에는 키가 보인다
  EXPECT_TRUE(reg.action("settings.save")->shortcut().isEmpty());

  EXPECT_EQ(reg.unhandledAction(QKeyCombination(Qt::Key_Escape)), back);
  EXPECT_EQ(reg.unhandledAction(QKeyCombination(Qt::ControlModifier, Qt::Key_S)), nullptr);  // 설정 범위가 꺼져 있다
  reg.setActiveScopes({Scope::Settings});
  EXPECT_EQ(reg.unhandledAction(QKeyCombination(Qt::ControlModifier, Qt::Key_S)), reg.action("settings.save"));
  EXPECT_EQ(reg.unhandledAction(QKeyCombination(Qt::ControlModifier, Qt::Key_K)), nullptr);  // 보통 단축키 동작은 아니다
  ASSERT_TRUE(reg.setUserKey("app.back", k("Backspace")));
  EXPECT_EQ(reg.unhandledAction(QKeyCombination(Qt::Key_Backspace)), back);
  EXPECT_EQ(reg.unhandledAction(QKeyCombination(Qt::Key_Escape)), nullptr);
}

// S4: 재생 화면의 스냅샷(S) · 디지털 줌(Z) · 레이아웃 되돌리기(Ctrl+Z)도 키맵 동작이다 — 재생 범위 · 사용자 재정의 · 충돌 검사.
TEST_F(Defaults, PlaybackSnapshotZoomUndoInKeymap) {
  for (const auto& [id, key] : {std::pair{"playback.snapshot", "S"}, std::pair{"playback.zoom", "Z"}, std::pair{"playback.undo", "Ctrl+Z"}}) {
    ASSERT_NE(reg.action(QString::fromLatin1(id)), nullptr) << id;
    EXPECT_EQ(reg.def(QString::fromLatin1(id)).scope, Scope::Playback) << id;
    EXPECT_EQ(portable(reg.key(QString::fromLatin1(id))), key) << id;
    EXPECT_EQ(reg.action(QString::fromLatin1(id))->shortcut(), k(key)) << id;  // 보통 단축키(처리 안 된 키 동작이 아니다)
  }
  EXPECT_TRUE(reg.conflicts().isEmpty());  // 라이브 S · Z · 그리드 Ctrl+Z 와는 범위가 달라 겹치지 않는다
  EXPECT_EQ(portable(reg.key("live.snapshot")), "S");

  // 같은 재생 범위 안에서는 충돌 — 거절하고 상대를 알려 준다
  QString other;
  EXPECT_FALSE(reg.setUserKey("playback.zoom", k("S"), &other));
  EXPECT_EQ(other, "playback.snapshot");
  EXPECT_FALSE(reg.setUserKey("playback.undo", k("Space"), &other));
  EXPECT_EQ(other, "playback.toggle");

  // 사용자 재정의는 layout.shortcuts 로 저장되고 다시 읽힌다
  ASSERT_TRUE(reg.setUserKey("playback.snapshot", k("Shift+S")));
  EXPECT_EQ(portable(reg.key("playback.snapshot")), "Shift+S");
  const auto saved = reg.userOverrides();
  ASSERT_EQ(saved.count("playback.snapshot"), 1u);
  EXPECT_EQ(saved.at("playback.snapshot"), "Shift+S");
  ActionRegistry again;
  registerDefaults(again);
  EXPECT_TRUE(again.applyUserOverrides(saved).isEmpty());
  EXPECT_EQ(portable(again.key("playback.snapshot")), "Shift+S");
  EXPECT_TRUE(again.isCustomized("playback.snapshot"));
}

// S4 의 새 기본 키(S · Z · Ctrl+Z)를 전에 다른 재생 동작에 저장해 둔 사용자는 그 키를 지킨다 — 새 동작이 키 없음으로(결정 K)
TEST_F(Defaults, UserKeyOnPlaybackNewDefaultIsKept) {
  ASSERT_NE(reg.action("playback.snapshot"), nullptr);
  EXPECT_TRUE(reg.applyUserOverrides({{"playback.bookmark", "S"}, {"playback.export", "Ctrl+Z"}}).isEmpty());
  EXPECT_EQ(portable(reg.key("playback.bookmark")), "S");
  EXPECT_EQ(portable(reg.key("playback.export")), "Ctrl+Z");
  EXPECT_TRUE(reg.key("playback.snapshot").isEmpty());
  EXPECT_TRUE(reg.key("playback.undo").isEmpty());
  EXPECT_EQ(portable(reg.key("playback.zoom")), "Z");
  EXPECT_TRUE(reg.conflicts().isEmpty());
}

// 새 기본 키(Esc · Ctrl+S)를 전에 다른 동작에 저장해 둔 사용자는 그 키를 지킨다 — 새 동작이 키 없음으로 물러난다(결정 K)
TEST_F(Defaults, UserKeyOnNewDefaultIsKept) {
  ASSERT_NE(reg.action("app.back"), nullptr);
  EXPECT_TRUE(reg.applyUserOverrides({{"playback.stop", "Esc"}, {"theme.toggle", "Ctrl+S"}}).isEmpty());
  EXPECT_EQ(portable(reg.key("playback.stop")), "Esc");
  EXPECT_EQ(portable(reg.key("theme.toggle")), "Ctrl+S");
  EXPECT_TRUE(reg.key("app.back").isEmpty());
  EXPECT_TRUE(reg.key("settings.save").isEmpty());
  EXPECT_TRUE(reg.conflicts().isEmpty());
}

TEST_F(Defaults, SameScopeConflictRejected) {
  QSignalSpy spy(&reg, &ActionRegistry::keysChanged);
  QString other;
  EXPECT_FALSE(reg.setUserKey("tab.new", k("Ctrl+W"), &other));
  EXPECT_EQ(other, "tab.close");
  EXPECT_EQ(reg.key("tab.new"), k("Ctrl+T"));
  EXPECT_EQ(spy.size(), 0);
  EXPECT_FALSE(reg.setUserKey("없는.동작", k("Ctrl+Q")));
}

TEST_F(Defaults, GlobalClashesWithEveryScope) {
  QString other;
  EXPECT_FALSE(reg.setUserKey("live.snapshot", k("Ctrl+K"), &other));
  EXPECT_EQ(other, "app.palette");
  EXPECT_FALSE(reg.setUserKey("app.lock", k("S"), &other));
  EXPECT_EQ(other, "live.snapshot");
  EXPECT_FALSE(reg.setUserKey("theme.toggle", k("Ctrl+M"), &other));
  EXPECT_EQ(other, "grid.merge");
}

// 결정 G: 그리드 편집이 켜져 있지 않은 라이브 작업 공간에서는 병합 단축키가 눌리지 않는다. 그리드 편집 범위는 라이브 위계 밖이라
// 라이브 · 그리드의 같은 키와 함께 쓸 수 있다.
TEST_F(Defaults, GridEditScopeIsOutsideLiveHierarchy) {
  reg.setActiveScopes({Scope::Grid, Scope::Live});
  EXPECT_FALSE(reg.action("grid.merge")->isEnabled());
  reg.setActiveScopes({Scope::Grid, Scope::Live, Scope::GridEdit});
  EXPECT_TRUE(reg.action("grid.merge")->isEnabled());
  EXPECT_TRUE(reg.setUserKey("live.snapshot", k("Ctrl+M")));  // 라이브 동작과 같은 키 — 범위가 나란하다
  QString other;
  EXPECT_FALSE(reg.setUserKey("theme.toggle", k("Ctrl+Shift+M"), &other));  // 전역과는 여전히 충돌
  EXPECT_EQ(other, "grid.unmerge");
}

TEST_F(Defaults, DifferentNonGlobalScopesMayShareKey) {
  QSignalSpy spy(&reg, &ActionRegistry::keysChanged);
  EXPECT_TRUE(reg.setUserKey("live.snapshot", k("Ctrl+1")));  // 그리드의 Ctrl+1 과 범위가 다르다
  EXPECT_EQ(reg.key("live.snapshot"), k("Ctrl+1"));
  EXPECT_EQ(spy.size(), 1);
  EXPECT_TRUE(reg.conflicts().isEmpty());
  // 빈 키 = 키 없음
  EXPECT_TRUE(reg.setUserKey("tab.close", QKeySequence()));
  EXPECT_TRUE(reg.key("tab.close").isEmpty());
  EXPECT_TRUE(reg.setUserKey("tab.new", k("Ctrl+W")));  // 비운 키는 다시 쓸 수 있다
}

TEST_F(Defaults, OverridesRoundTrip) {
  ASSERT_TRUE(reg.setUserKey("tab.close", QKeySequence()));
  ASSERT_TRUE(reg.setUserKey("tree.search", k("Ctrl+Shift+Alt+F")));
  ASSERT_TRUE(reg.setUserKey("ptz.up", k("Ctrl+Up")));
  ASSERT_TRUE(reg.setUserKey("live.zoom", k("Z")));  // 기본 키와 같으면 덮어쓰기가 아니다
  const auto saved = reg.userOverrides();
  const std::map<std::string, std::string> expected{
      {"ptz.up", "Ctrl+Up"}, {"tab.close", ""}, {"tree.search", "Ctrl+Alt+Shift+F"}};
  EXPECT_EQ(saved, expected);

  ActionRegistry other;
  registerDefaults(other);
  QSignalSpy spy(&other, &ActionRegistry::keysChanged);
  EXPECT_TRUE(other.applyUserOverrides(saved).isEmpty());
  EXPECT_EQ(spy.size(), 1);
  EXPECT_EQ(other.userOverrides(), saved);
  EXPECT_TRUE(other.key("tab.close").isEmpty());
  EXPECT_EQ(other.key("ptz.up"), k("Ctrl+Up"));
  EXPECT_EQ(other.action("tree.search")->shortcut(), k("Ctrl+Shift+Alt+F"));

  // 바꿔 넣으면 앞의 덮어쓰기는 사라진다. 두 동작의 키 맞바꾸기도 받아들인다.
  EXPECT_TRUE(other.applyUserOverrides({{"tab.new", "Ctrl+W"}, {"tab.close", "Ctrl+T"}}).isEmpty());
  EXPECT_EQ(other.key("ptz.up"), QKeySequence(Qt::KeypadModifier | Qt::Key_8));
  EXPECT_EQ(other.key("tab.new"), k("Ctrl+W"));
  EXPECT_EQ(other.key("tab.close"), k("Ctrl+T"));
}

TEST_F(Defaults, InvalidOverridesIgnored) {
  const QStringList ignored = reg.applyUserOverrides({
      {"no.such.action", "Ctrl+Q"},
      {"tab.rename", "Ctrl+Nope"},     // 모르는 키 이름
      {"tab.new", "Ctrl+W"},           // tab.close 와 같은 범위 충돌
      {"live.audio", "Ctrl+Shift+L"},  // 전역 workspace.live 와 충돌
      {"grid.merge", "Ctrl+Alt+M"},    // 이것만 받아들인다
  });
  EXPECT_EQ(QSet<QString>(ignored.begin(), ignored.end()),
            (QSet<QString>{"no.such.action", "tab.rename", "tab.new", "live.audio"}));
  EXPECT_EQ(reg.key("grid.merge"), k("Ctrl+Alt+M"));
  EXPECT_EQ(reg.key("tab.rename"), k("F2"));
  EXPECT_EQ(reg.key("tab.new"), k("Ctrl+T"));
  EXPECT_EQ(reg.key("live.audio"), k("A"));
  EXPECT_EQ(reg.userOverrides(), (std::map<std::string, std::string>{{"grid.merge", "Ctrl+Alt+M"}}));
  EXPECT_TRUE(reg.conflicts().isEmpty());
}

// 이번에 기본 키가 바뀐 동작(지연 표시 Ctrl+Shift+I · PTZ 프리셋 P 다음 숫자)과 겹치게 저장해 둔 사용자 키는 버리지 않는다 —
// 사용자 키가 이기고 그 동작이 옛 기본 키(그것도 안 되면 키 없음)로 물러난다.
TEST_F(Defaults, SavedKeysSurviveChangedDefaults) {
  const std::map<std::string, std::string> saved{{"tree.search", "Ctrl+Shift+I"},  // 전역 ↔ 라이브
                                                 {"app.palette", "P, 3"}};         // 전역 ↔ PTZ
  EXPECT_TRUE(reg.applyUserOverrides(saved).isEmpty());
  EXPECT_EQ(reg.key("tree.search"), k("Ctrl+Shift+I"));
  EXPECT_EQ(reg.key("app.palette"), k("P, 3"));
  EXPECT_EQ(reg.key("live.latency_overlay"), k("Ctrl+Shift+O"));  // 옛 기본 키
  EXPECT_TRUE(reg.key("ptz.preset.3").isEmpty());                 // 옛 Ctrl+3 은 그리드 분할과 위계 충돌 → 키 없음
  EXPECT_EQ(reg.key("ptz.preset.4"), k("P, 4"));
  EXPECT_TRUE(reg.conflicts().isEmpty());
  // 뒤에 다른 키를 바꿔 저장해도 사용자 키가 남는다
  ASSERT_TRUE(reg.setUserKey("tab.rename", k("Ctrl+F2")));
  const auto out = reg.userOverrides();
  EXPECT_EQ(out.at("tree.search"), "Ctrl+Shift+I");
  EXPECT_EQ(out.at("app.palette"), "P, 3");
  // 물러난 키는 저장하지 않는다(결정 K — 파생 상태)
  EXPECT_EQ(out.size(), 3u);
  EXPECT_FALSE(out.contains("live.latency_overlay"));
  EXPECT_FALSE(out.contains("ptz.preset.3"));
  // 겹친 사용자 키를 하나씩 지우면(단축키 화면 · setUserKey) 바로 새 기본 키로 돌아온다 — 저장 판을 다시 읽지 않아도
  ASSERT_TRUE(reg.setUserKey("tree.search", k("Ctrl+Shift+F")));
  EXPECT_EQ(reg.key("live.latency_overlay"), k("Ctrl+Shift+I"));
  EXPECT_FALSE(reg.isCustomized("live.latency_overlay"));
  // 새로 고르는 키가 기본 키와 겹치면 전처럼 충돌로 막는다 — 물러남은 저장된 판을 읽을 때만
  EXPECT_FALSE(reg.setUserKey("tree.search", k("Ctrl+Shift+I")));
  EXPECT_TRUE(reg.applyUserOverrides(out).isEmpty());  // 저장 판을 다시 읽으면 다시 물러난다
  EXPECT_EQ(reg.key("live.latency_overlay"), k("Ctrl+Shift+O"));
  reg.resetUserKey("app.palette");
  EXPECT_EQ(reg.key("ptz.preset.3"), k("P, 3"));
  EXPECT_TRUE(reg.conflicts().isEmpty());
  EXPECT_FALSE(reg.userOverrides().contains("ptz.preset.3"));
  ASSERT_TRUE(reg.setUserKey("app.palette", k("P, 3"), nullptr) == false);  // 이제는 새로 바꿀 때 충돌로 막는다
  ASSERT_TRUE(reg.forceUserKey("app.palette", k("P, 3")) == QStringList{"ptz.preset.3"});
  EXPECT_TRUE(reg.key("ptz.preset.3").isEmpty());  // 덮어쓰기로 비운 것은 사용자가 정한 것(저장된다)
  EXPECT_TRUE(reg.userOverrides().contains("ptz.preset.3"));
  // 다시 시작해 그대로 읽어도 같다
  ActionRegistry again;
  registerDefaults(again);
  EXPECT_TRUE(again.applyUserOverrides(out).isEmpty());
  EXPECT_EQ(again.userOverrides(), out);
  EXPECT_EQ(again.key("live.latency_overlay"), k("Ctrl+Shift+O"));

  // 같은 라이브 위계(그리드 안)의 사용자 키도 — 단축키 화면이 충돌로 막지 않게 물러난다
  EXPECT_TRUE(reg.applyUserOverrides({{"tab.new", "Ctrl+Shift+I"}}).isEmpty());
  EXPECT_EQ(reg.key("tab.new"), k("Ctrl+Shift+I"));
  EXPECT_EQ(reg.key("live.latency_overlay"), k("Ctrl+Shift+O"));
  // 나란한 범위(재생)는 같은 키를 써도 되므로 그대로
  EXPECT_TRUE(reg.applyUserOverrides({{"playback.export", "Ctrl+Shift+I"}}).isEmpty());
  EXPECT_EQ(reg.key("live.latency_overlay"), k("Ctrl+Shift+I"));
  // 옛 기본 키도 사용자가 쓰고 있으면 키 없음
  EXPECT_TRUE(reg.applyUserOverrides({{"tree.search", "Ctrl+Shift+I"}, {"live.zoom", "Ctrl+Shift+O"}}).isEmpty());
  EXPECT_EQ(reg.key("tree.search"), k("Ctrl+Shift+I"));
  EXPECT_EQ(reg.key("live.zoom"), k("Ctrl+Shift+O"));
  EXPECT_TRUE(reg.key("live.latency_overlay").isEmpty());
  EXPECT_TRUE(reg.conflicts().isEmpty());
  // 그 동작도 사용자가 정해 두었으면 평소 규칙대로 — 다른 충돌 규칙은 그대로다
  EXPECT_FALSE(reg.applyUserOverrides({{"tree.search", "Ctrl+Alt+Q"}, {"live.latency_overlay", "Ctrl+Alt+Q"}}).isEmpty());
  // 물러난 것은 사용자 키를 지우면 새 기본 키로 돌아온다
  EXPECT_TRUE(reg.applyUserOverrides({}).isEmpty());
  EXPECT_EQ(reg.key("live.latency_overlay"), k("Ctrl+Shift+I"));
  EXPECT_EQ(reg.key("ptz.preset.3"), k("P, 3"));
  EXPECT_TRUE(reg.userOverrides().empty());
}

// 앞부분이 겹치는 키(P ↔ P 다음 숫자)도 충돌 — P 가 먼저 눌려 프리셋이 죽는다. 예전에 저장한 한 글자 P 는 지키고 프리셋이 물러난다
TEST_F(Defaults, SingleKeyOverlapsPThenDigit) {
  for (const char* id : {"live.snapshot", "app.palette", "ptz.zoom_in", "tab.new"}) {
    EXPECT_TRUE(reg.applyUserOverrides({{id, "P"}}).isEmpty()) << id;
    EXPECT_EQ(reg.key(id), k("P")) << id;
    for (int n = 1; n <= 8; ++n) EXPECT_TRUE(reg.key(QStringLiteral("ptz.preset.%1").arg(n)).isEmpty()) << id << n;
    EXPECT_EQ(reg.key("ptz.preset.9"), k("Ctrl+9")) << id;  // 옛 기본 키 가운데 겹치지 않는 것
    EXPECT_TRUE(reg.conflicts().isEmpty()) << id;
  }
  // 나란한 범위(재생)의 P 는 겹치지 않는다
  EXPECT_TRUE(reg.applyUserOverrides({{"playback.export", "P"}}).isEmpty());
  EXPECT_EQ(reg.key("ptz.preset.3"), k("P, 3"));
  reg.applyUserOverrides({});

  // 새로 바꿀 때는 충돌로 막는다(양쪽 방향)
  QString other;
  EXPECT_FALSE(reg.setUserKey("theme.toggle", k("P"), &other));
  EXPECT_EQ(other, "ptz.preset.1");
  ASSERT_TRUE(reg.setUserKey("theme.toggle", k("Q")));
  EXPECT_FALSE(reg.setUserKey("ptz.preset.1", k("Q, 1"), &other));
  EXPECT_EQ(other, "theme.toggle");
  EXPECT_TRUE(reg.setUserKey("ptz.preset.1", k("W, 1")));
  // 덮어쓰기는 앞부분이 겹치는 쪽을 비운다
  EXPECT_EQ(reg.forceUserKey("theme.toggle", k("P")).size(), 8);
  EXPECT_TRUE(reg.conflicts().isEmpty());
  reg.applyUserOverrides({});

  // 전에 저장된 앞부분 겹침(사용자 키끼리)은 버리지 않고 충돌로 보인다
  EXPECT_TRUE(reg.applyUserOverrides({{"ptz.preset.1", "Ctrl+K, 1"}}).isEmpty());
  EXPECT_EQ(reg.key("ptz.preset.1"), k("Ctrl+K, 1"));
  const auto conflicts = reg.conflicts();
  ASSERT_EQ(conflicts.size(), 1);
  EXPECT_EQ(conflicts[0], (QPair<QString, QString>{"app.palette", "ptz.preset.1"}));
}

// P 다음 숫자가 실제로 눌린다 — P 만으로는 아무 일도 없고, PTZ 범위가 꺼져 있으면 눌리지 않는다
TEST_F(Defaults, PtzPresetFiresOnPThenDigit) {
  QWidget w;
  for (const ActionDef& d : reg.all()) w.addAction(reg.action(d.id));
  w.show();
  w.activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(&w));
  QSignalSpy p3(reg.action("ptz.preset.3"), &QAction::triggered), g3(reg.action("grid.layout.3x3"), &QAction::triggered);
  reg.setActiveScopes({Scope::Grid, Scope::Live, Scope::Ptz});
  QTest::keyClick(&w, Qt::Key_P);
  EXPECT_EQ(p3.count(), 0);
  QTest::keyClick(&w, Qt::Key_3);
  EXPECT_EQ(p3.count(), 1);
  QTest::keyClick(&w, Qt::Key_3, Qt::ControlModifier);  // Ctrl+3 은 그리드 분할
  EXPECT_EQ(g3.count(), 1);
  EXPECT_EQ(p3.count(), 1);
  reg.setActiveScopes({Scope::Grid, Scope::Live});
  QTest::keyClick(&w, Qt::Key_P);
  QTest::keyClick(&w, Qt::Key_3);
  EXPECT_EQ(p3.count(), 1);
}

TEST_F(Defaults, ResetUserKey) {
  ASSERT_TRUE(reg.setUserKey("tab.rename", k("Ctrl+F2")));
  QSignalSpy spy(&reg, &ActionRegistry::keysChanged);
  reg.resetUserKey("tab.rename");
  EXPECT_EQ(reg.key("tab.rename"), k("F2"));
  EXPECT_EQ(reg.action("tab.rename")->shortcut(), k("F2"));
  EXPECT_TRUE(reg.userOverrides().empty());
  EXPECT_EQ(spy.size(), 1);
  reg.resetUserKey("tab.rename");  // 덮어쓰기가 없으면 아무 일도 없다
  EXPECT_EQ(spy.size(), 1);
}

TEST_F(Defaults, ActiveScopesEnableAndDisambiguate) {
  // 기본 키끼리는 겹치지 않는다(PTZ 프리셋 = P 다음 숫자) — 겹치는 범위는 사용자 키로 만든다
  ASSERT_TRUE(reg.setUserKey("ptz.preset.1", k("Ctrl+1")));
  // 처음엔 전역만 켜져 있다
  EXPECT_TRUE(reg.action("app.palette")->isEnabled());
  EXPECT_FALSE(reg.action("grid.layout.1x1")->isEnabled());
  EXPECT_FALSE(reg.action("ptz.preset.1")->isEnabled());

  reg.setActiveScopes({Scope::Grid});
  EXPECT_TRUE(reg.action("grid.layout.1x1")->isEnabled());
  EXPECT_EQ(reg.action("grid.layout.1x1")->shortcut(), k("Ctrl+1"));
  EXPECT_FALSE(reg.action("ptz.preset.1")->isEnabled());
  EXPECT_TRUE(reg.action("app.fullscreen")->isEnabled());

  // 그리드 + PTZ 가 함께 켜지면 Ctrl+1 은 PTZ 프리셋만 갖는다(그리드 동작은 켜져 있지만 단축키를 뗀다)
  reg.setActiveScopes({Scope::Grid, Scope::Ptz});
  EXPECT_TRUE(reg.action("grid.layout.1x1")->isEnabled());
  EXPECT_TRUE(reg.action("grid.layout.1x1")->shortcut().isEmpty());
  EXPECT_EQ(reg.key("grid.layout.1x1"), k("Ctrl+1"));
  EXPECT_EQ(reg.action("ptz.preset.1")->shortcut(), k("Ctrl+1"));
  EXPECT_FALSE(reg.action("grid.merge")->isEnabled());  // 결정 G — 그리드 편집 범위(그리드 · PTZ 가 아님)
  EXPECT_EQ(reg.key("grid.merge"), k("Ctrl+M"));

  // 키를 바꾸면 다시 계산한다
  ASSERT_TRUE(reg.setUserKey("ptz.preset.1", k("Ctrl+Alt+1")));
  EXPECT_EQ(reg.action("grid.layout.1x1")->shortcut(), k("Ctrl+1"));

  reg.setActiveScopes({Scope::Playback});
  EXPECT_FALSE(reg.action("grid.layout.1x1")->isEnabled());
  EXPECT_TRUE(reg.action("playback.toggle")->isEnabled());
  EXPECT_EQ(reg.activeScopes(), QSet<Scope>{Scope::Playback});
}

// S15 덮어쓰기 — 충돌 상대의 키를 비우고 한 번만 keysChanged. 모르는 id 는 아무것도 바꾸지 않는다.
TEST_F(Defaults, ForceUserKeyClearsConflicts) {
  QSignalSpy changed(&reg, &ActionRegistry::keysChanged);
  EXPECT_TRUE(reg.forceUserKey("nope", k("Ctrl+K")).isEmpty());
  EXPECT_EQ(changed.size(), 0);

  // 전역 Ctrl+K(명령 팔레트)를 그리드 동작에 덮어쓴다
  EXPECT_EQ(reg.forceUserKey("tab.rename", k("Ctrl+K")), QStringList{"app.palette"});
  EXPECT_EQ(changed.size(), 1);
  EXPECT_EQ(portable(reg.key("tab.rename")), "Ctrl+K");
  EXPECT_TRUE(reg.key("app.palette").isEmpty());
  EXPECT_TRUE(reg.isCustomized("app.palette"));  // 기본 키가 있으므로 '키 없음' 덮어쓰기로 남는다
  EXPECT_TRUE(reg.conflicts().isEmpty());
  EXPECT_EQ(reg.userOverrides().at("app.palette"), "");

  // 충돌이 없으면 setUserKey 와 같다 · 기본 키로 덮어쓰면 덮어쓰기를 지운다
  EXPECT_TRUE(reg.forceUserKey("tab.rename", k("F2")).isEmpty());
  EXPECT_FALSE(reg.isCustomized("tab.rename"));
  // 기본 키가 없는 동작이 키를 잃으면 덮어쓰기 없이 기본(키 없음)으로 돌아간다
  ASSERT_TRUE(reg.setUserKey("alarm.ack", k("F9")));
  EXPECT_EQ(reg.forceUserKey("help.shortcuts", k("F9")), QStringList{"alarm.ack"});
  EXPECT_FALSE(reg.isCustomized("alarm.ack"));
  EXPECT_TRUE(reg.key("alarm.ack").isEmpty());
}

TEST_F(Defaults, DefAndIsCustomized) {
  EXPECT_EQ(reg.def("app.fullscreen").name, "전체 화면");
  EXPECT_EQ(portable(reg.def("app.fullscreen").default_key), "F11");
  EXPECT_TRUE(reg.def("nope").id.isEmpty());
  EXPECT_FALSE(reg.isCustomized("app.fullscreen"));
  ASSERT_TRUE(reg.setUserKey("app.fullscreen", k("Ctrl+F11")));
  EXPECT_TRUE(reg.isCustomized("app.fullscreen"));
  EXPECT_EQ(portable(reg.def("app.fullscreen").default_key), "F11");  // def 는 등록한 기본 키 그대로
  reg.resetUserKey("app.fullscreen");
  EXPECT_FALSE(reg.isCustomized("app.fullscreen"));
  EXPECT_FALSE(reg.isCustomized("nope"));
}

// 제품 결함(총괄 23:12 · t183 MINOR · U-064 04 PTZ): 콤보 · 입력 칸에 포커스가 있으면 그 위젯이 쓰는 키(화살표 · Return …)를 위젯이 먼저
// 받는다 — 그리드 단축키(tile.select.* · tile.maximize, 창 WindowShortcut)가 가로채 콤보 값이 안 바뀌고 타일 선택이 움직이면 안 된다.
// 일반 위젯에 포커스가 있으면 단축키는 그대로.
TEST_F(Defaults, InputWidgetsGetTheirKeysBeforeGridShortcuts) {
  reg.setActiveScopes({Scope::Grid, Scope::Live});
  QWidget window;
  auto* lay = new QVBoxLayout(&window);
  auto* combo = new QComboBox;
  combo->addItems({QStringLiteral("정문 진입로"), QStringLiteral("주차장 전경"), QStringLiteral("로비")});
  auto* edit = new QLineEdit;
  auto* plain = new QWidget;
  plain->setFocusPolicy(Qt::StrongFocus);
  lay->addWidget(combo);
  lay->addWidget(edit);
  lay->addWidget(plain);
  for (const char* id : {"tile.select.down", "tile.select.up", "tile.maximize"}) window.addAction(reg.action(QString::fromLatin1(id)));
  window.show();
  window.activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(&window));
  QSignalSpy down(reg.action(QStringLiteral("tile.select.down")), &QAction::triggered);
  QSignalSpy max(reg.action(QStringLiteral("tile.maximize")), &QAction::triggered);

  combo->setFocus();
  ASSERT_TRUE(QTest::qWaitFor([&] { return combo->hasFocus(); }));
  QTest::keyClick(combo, Qt::Key_Down);
  EXPECT_EQ(combo->currentIndex(), 1) << "콤보가 Down 을 받는다";
  EXPECT_EQ(down.size(), 0) << "타일 선택은 움직이지 않는다";

  edit->setFocus();
  ASSERT_TRUE(QTest::qWaitFor([&] { return edit->hasFocus(); }));
  QSignalSpy entered(edit, &QLineEdit::returnPressed);
  QTest::keyClick(edit, Qt::Key_Return);
  EXPECT_EQ(entered.size(), 1) << "입력 칸이 Return 을 받는다";
  EXPECT_EQ(max.size(), 0) << "타일 최대화는 안 눌린다";

  plain->setFocus();
  ASSERT_TRUE(QTest::qWaitFor([&] { return plain->hasFocus(); }));
  QTest::keyClick(plain, Qt::Key_Down);
  EXPECT_EQ(down.size(), 1) << "입력 위젯이 아니면 그리드 단축키 그대로";
}
