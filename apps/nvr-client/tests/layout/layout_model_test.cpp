// src/layout LayoutModel 시험 — 변경마다 해당 신호 + changed() 한 번, 같은 값 · 없는 대상은 신호 없음
#include <QSignalSpy>
#include <gtest/gtest.h>

#include "layout/layout_model.h"

using namespace nvr::client::layout;
using nlohmann::json;

namespace {

struct Spies {
  explicit Spies(LayoutModel& m)
      : changed(&m, &LayoutModel::changed),
        tabs(&m, &LayoutModel::tabsChanged),
        grid(&m, &LayoutModel::gridChanged),
        active(&m, &LayoutModel::activeTabChanged),
        windows(&m, &LayoutModel::windowsChanged),
        shortcuts(&m, &LayoutModel::shortcutsChanged),
        replaced(&m, &LayoutModel::replaced) {}
  void clear() {
    for (QSignalSpy* s : {&changed, &tabs, &grid, &active, &windows, &shortcuts, &replaced}) s->clear();
  }
  int total() const {
    return int(changed.size() + tabs.size() + grid.size() + active.size() + windows.size() + shortcuts.size() +
               replaced.size());
  }
  QSignalSpy changed, tabs, grid, active, windows, shortcuts, replaced;
};

}  // namespace

TEST(LayoutModel, TabsAndActiveTab) {
  LayoutModel m;
  Spies s(m);
  const QString t1 = m.addTab("하나");
  EXPECT_TRUE(t1.startsWith('t'));
  EXPECT_EQ(s.tabs.size(), 1);
  EXPECT_EQ(s.active.size(), 1);  // 처음 탭은 활성이 된다
  EXPECT_EQ(s.changed.size(), 1);
  EXPECT_EQ(m.layout().active_tab, t1.toStdString());
  ASSERT_NE(m.tab(t1), nullptr);
  EXPECT_EQ(m.tab(t1)->name, "하나");
  EXPECT_EQ(m.tab(t1)->grid.cells.size(), 1u);

  const QString t2 = m.addTab("둘");
  const QString t3 = m.addTab("셋");
  EXPECT_NE(t1, t2);
  s.clear();
  m.setActiveTab(t2);
  EXPECT_EQ(s.active.size(), 1);
  EXPECT_EQ(s.active.at(0).at(0).toString(), t2);
  EXPECT_EQ(s.changed.size(), 1);

  s.clear();
  m.setActiveTab(t2);         // 같은 값
  m.setActiveTab("t-없음");  // 없는 탭
  m.renameTab("t-없음", "x");
  m.renameTab(t1, "하나");
  m.setTabDwell(t1, 0);  // 잘못된 값
  EXPECT_EQ(s.total(), 0);

  m.renameTab(t1, "첫째");
  m.setTabDwell(t1, 30);
  m.setTabInRotation(t1, false);
  m.moveTab(t3, 0);
  EXPECT_EQ(s.tabs.size(), 4);
  EXPECT_EQ(s.changed.size(), 4);
  EXPECT_EQ(m.tab(t1)->dwell_s, 30);
  EXPECT_FALSE(m.tab(t1)->in_rotation);
  EXPECT_EQ(m.layout().tabs[0].id, t3.toStdString());

  // 순서 t3 t1 t2. 활성 탭(t1, 가운데)을 지우면 같은 자리의 다음 탭(t2)
  m.setActiveTab(t1);
  s.clear();
  m.removeTab(t1);
  EXPECT_EQ(s.tabs.size(), 1);
  EXPECT_EQ(s.active.size(), 1);
  EXPECT_EQ(s.changed.size(), 1);
  EXPECT_EQ(m.layout().active_tab, t2.toStdString());
  // 끝 탭이면 앞 탭
  m.removeTab(t2);
  EXPECT_EQ(m.layout().active_tab, t3.toStdString());
  // 활성이 아닌 탭은 활성을 건드리지 않는다
  const QString t4 = m.addTab("넷");
  s.clear();
  m.removeTab(t4);
  EXPECT_EQ(s.active.size(), 0);
  m.removeTab(t3);
  EXPECT_EQ(m.layout().active_tab, "");
  EXPECT_TRUE(m.layout().tabs.empty());
}

TEST(LayoutModel, RotationWindowsShortcutsTreePlayback) {
  LayoutModel m;
  Spies s(m);
  m.setRotation(true, false);
  EXPECT_EQ(s.changed.size(), 1);
  m.setRotation(true, false);
  EXPECT_EQ(s.changed.size(), 1);

  m.setWindows(json::array({{{"id", "w2"}}}));
  EXPECT_EQ(s.windows.size(), 1);
  m.setWindows(json::object());  // 배열이 아니면 무시
  EXPECT_EQ(s.windows.size(), 1);
  m.setShortcuts({{"grid.merge", "Ctrl+M"}});
  EXPECT_EQ(s.shortcuts.size(), 1);
  m.setTree({{"mode", "group"}});
  m.setPlayback({{"scale", "1h"}});
  m.setTree(json::array());
  EXPECT_EQ(s.changed.size(), 5);
  EXPECT_EQ(m.layout().tree["mode"], "group");
  EXPECT_EQ(m.layout().playback["scale"], "1h");
}

TEST(LayoutModel, GridEdits) {
  LayoutModel m;
  const QString t = m.addTab("그리드");
  Spies s(m);
  auto expectOne = [&](const char* what) {
    EXPECT_EQ(s.grid.size(), 1) << what;
    if (!s.grid.isEmpty()) EXPECT_EQ(s.grid.at(0).at(0).toString(), t) << what;
    EXPECT_EQ(s.changed.size(), 1) << what;
    EXPECT_EQ(s.total(), 2) << what;
    s.clear();
  };

  EXPECT_TRUE(m.setGridSize(t, 2, 2).isEmpty());
  expectOne("setGridSize");
  m.setCellCamera(t, 0, 0, QString("a"));
  expectOne("setCellCamera");
  m.setCellCamera(t, 0, 0, QString("a"));
  m.setCellCamera(t, 5, 5, QString("a"));
  m.setCellCamera("t-없음", 0, 0, QString("a"));
  m.clearCell(t, 1, 1);  // 이미 빈 칸
  EXPECT_EQ(s.total(), 0);
  EXPECT_EQ(m.dropCameras(t, 0, 1, {"b", "c", "d", "e"}), QStringList{"e"});
  expectOne("dropCameras");
  m.swapCells(t, 0, 0, 1, 1);
  expectOne("swapCells");
  EXPECT_EQ(m.tab(t)->grid.cells[0].camera, "d");
  m.dropTile(t, 0, 0, 0, 1, false);
  expectOne("dropTile");
  EXPECT_FALSE(m.tab(t)->grid.cells[0].camera.has_value());
  m.clearCell(t, 0, 1);
  expectOne("clearCell");

  // 병합 · 불가 · 해제
  m.setCellCamera(t, 0, 0, QString("x"));
  s.clear();
  EXPECT_EQ(m.mergeCells(t, QRect(0, 0, 2, 2)), 2);  // x 남고 c a 버림
  expectOne("mergeCells");
  EXPECT_EQ(m.tab(t)->grid.cells.size(), 1u);
  EXPECT_EQ(m.mergeCells(t, QRect(0, 0, 2, 2)), -1);
  EXPECT_EQ(m.mergeCells("t-없음", QRect(0, 0, 2, 2)), -1);
  EXPECT_EQ(s.total(), 0);
  m.unmergeCell(t, 1, 1);
  expectOne("unmergeCell");
  m.unmergeCell(t, 1, 1);
  EXPECT_EQ(s.total(), 0);

  // 프리셋: 카메라를 다시 채우고 넘친 것을 돌려준다
  m.dropCameras(t, 0, 0, {"a", "b", "c", "d"});
  m.setGridSize(t, 3, 3);
  m.dropCameras(t, 1, 1, {"e", "f", "g", "h", "i"});
  s.clear();
  EXPECT_EQ(m.applyPreset(t, "1+5"), (QStringList{"g", "h", "i"}));
  expectOne("applyPreset");
  EXPECT_EQ(m.tab(t)->grid.cells[0].rs, 2);
  EXPECT_TRUE(m.applyPreset(t, "9+9").isEmpty());
  EXPECT_EQ(s.total(), 0);
  EXPECT_EQ(m.setGridSize(t, 1, 2), (QStringList{"c", "d", "e", "f"}));
  expectOne("setGridSize shrink");
}

// U-046 시연 결함 2 · 디자인 S1-03: 분할을 줄여 넘친 카메라는 탭에 숨김으로 남고(hidden), 다시 늘리면 빈 칸에 차례로 돌아온다.
// hidden 은 레이아웃 JSON(PRD R11)의 탭 키 — 비면 쓰지 않는다
TEST(LayoutModel, ShrinkKeepsOverflowHiddenAndGrowRefills) {
  LayoutModel m;
  const QString t = m.addTab("탭");
  m.setGridSize(t, 2, 2);
  m.dropCameras(t, 0, 0, {"a", "b", "c"});
  EXPECT_EQ(m.setGridSize(t, 1, 1), (QStringList{"b", "c"}));
  EXPECT_EQ(m.tab(t)->hidden, (std::vector<std::string>{"b", "c"}));
  EXPECT_TRUE(m.setGridSize(t, 2, 2).isEmpty());
  std::vector<std::string> shown;
  for (const Cell& c : m.tab(t)->grid.cells)
    if (c.camera) shown.push_back(*c.camera);
  EXPECT_EQ(shown, (std::vector<std::string>{"a", "b", "c"}));
  EXPECT_TRUE(m.tab(t)->hidden.empty());

  m.setGridSize(t, 1, 1);
  const nlohmann::json j = tabToJson(*m.tab(t));
  EXPECT_EQ(j["hidden"], nlohmann::json::array({"b", "c"}));
  Layout l = fromJson({{"live", {{"tabs", nlohmann::json::array({j})}}}});
  ASSERT_EQ(l.tabs.size(), 1u);
  EXPECT_EQ(l.tabs[0].hidden, (std::vector<std::string>{"b", "c"}));
  EXPECT_FALSE(l.tabs[0].extra.contains("hidden"));
  m.setGridSize(t, 2, 2);
  EXPECT_FALSE(tabToJson(*m.tab(t)).contains("hidden"));
}

TEST(LayoutModel, ReplaceNormalizesAndSetVersionIsSilent) {
  LayoutModel m;
  Spies s(m);
  Layout l;
  l.version = 4;
  Tab t;
  t.id = "t1";
  t.grid = Grid{2, 2, {Cell{0, 0, 1, 1, "a"}}};
  l.tabs.push_back(t);
  l.active_tab = "nope";
  m.replace(l);
  EXPECT_EQ(s.replaced.size(), 1);
  EXPECT_EQ(s.changed.size(), 1);
  EXPECT_EQ(m.layout().active_tab, "t1");
  EXPECT_EQ(m.tab("t1")->grid.cells.size(), 4u);
  s.clear();
  m.setVersion(9);
  EXPECT_EQ(m.layout().version, 9);
  EXPECT_EQ(s.total(), 0);
}
