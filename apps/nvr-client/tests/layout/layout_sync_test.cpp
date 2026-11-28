// src/layout 동기화 시험 — 3-way 병합 규칙 · 가짜 ILayoutRemote 로 디바운스 · If-Match · 409 · 오프라인 캐시 · 저장 중 변경
#include <functional>
#include <vector>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QSignalSpy>
#include <QTest>
#include <QTimer>
#include <gtest/gtest.h>

#include "common/json_util.h"
#include "common/layout_remote.h"
#include "layout/layout_merge.h"
#include "layout/layout_model.h"
#include "layout/layout_sync.h"
#include "support/qt_test_util.h"

using namespace nvr::client;
using namespace nvr::client::layout;
using nvr::client::test::waitFor;
using nlohmann::json;
using Status = LayoutRemoteResult::Status;

namespace {

// 서버 흉내: If-Match 가 서버 판과 같으면 저장하고 version+1, 아니면 409 + 서버 판.
// hold 이면 put 응답을 붙잡아 두었다가 release() 때 보낸다(저장 중 변경 시험).
class FakeRemote : public ILayoutRemote {
 public:
  struct Put {
    json layout;
    int64_t if_match;
  };

  json server = json{{"version", 0}};
  bool is_online = true;
  bool hold = false;
  std::vector<Put> puts;
  int fetches = 0;
  int fetch_answers = 0;  // 받기 응답을 보낸 수(fetches 는 요청 때 오른다)

  void fetch(std::function<void(LayoutRemoteResult)> done) override {
    ++fetches;
    QTimer::singleShot(0, this, [this, done] {
      LayoutRemoteResult r;
      r.status = is_online ? Status::Ok : Status::Offline;
      if (is_online) r.layout = server;
      ++fetch_answers;
      done(r);
    });
  }

  void put(const json& layout, int64_t if_match, std::function<void(LayoutRemoteResult)> done) override {
    puts.push_back({layout, if_match});
    auto answer = [this, layout, if_match, done] {
      LayoutRemoteResult r;
      if (!is_online) {
        r.status = Status::Offline;
      } else if (if_match != server.value("version", int64_t{0})) {
        r.status = Status::Conflict;
        r.layout = server;
      } else {
        const int64_t next = server.value("version", int64_t{0}) + 1;
        server = layout;
        server["version"] = next;
        r.status = Status::Ok;
        r.layout = server;
      }
      done(r);
    };
    if (hold)
      held.push_back(answer);
    else
      QTimer::singleShot(0, this, answer);
  }

  bool online() const override { return is_online; }

  void setOnline(bool on) {
    is_online = on;
    emit onlineChanged(on);
  }

  void release() {
    auto pending = std::move(held);
    held.clear();
    for (auto& f : pending) f();
  }

  std::vector<std::function<void()>> held;
};

Tab makeTab(const std::string& id, const std::string& name, std::vector<std::string> cams = {}) {
  Tab t;
  t.id = id;
  t.name = name;
  t.grid.rows = 2;
  t.grid.cols = 2;
  for (size_t i = 0; i < cams.size(); ++i)
    t.grid.cells.push_back(Cell{int(i) / 2, int(i) % 2, 1, 1, cams[i]});
  t.grid = fromJson(json{{"live", {{"tabs", {tabToJson(t)}}}}}).tabs[0].grid;  // 정규화
  return t;
}

Layout makeLayout(int64_t version, std::vector<Tab> tabs) {
  Layout l;
  l.version = version;
  l.tabs = std::move(tabs);
  l.active_tab = l.tabs.empty() ? "" : l.tabs[0].id;
  return fromJson(toJson(l));
}

std::vector<std::string> idsOf(const Layout& l) {
  std::vector<std::string> out;
  for (const Tab& t : l.tabs) out.push_back(t.id);
  return out;
}

const Tab* findTab(const Layout& l, const std::string& id) {
  for (const Tab& t : l.tabs)
    if (t.id == id) return &t;
  return nullptr;
}

// 시험마다 새 캐시 경로
QString cachePath() { return QDir(test::tempDataDir()).filePath("layout-cache.json"); }

json readCache(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return nullptr;
  return parseJson(f.readAll()).value_or(nullptr);
}

}  // namespace

// ---- 3-way 병합 규칙 ----

TEST(LayoutMerge, OneSideChangedTakesThatSide) {
  const Layout base = makeLayout(3, {makeTab("t1", "A"), makeTab("t2", "B")});
  Layout local = base, server = base;
  local.tabs[0] = makeTab("t1", "A-로컬", {"c1"});
  server.tabs[1] = makeTab("t2", "B-서버");
  server.version = 4;
  const MergeResult m = mergeLayouts(base, local, server);
  EXPECT_TRUE(m.conflicts.isEmpty());
  EXPECT_EQ(m.layout.version, 4);
  EXPECT_EQ(idsOf(m.layout), (std::vector<std::string>{"t1", "t2"}));
  EXPECT_EQ(*findTab(m.layout, "t1"), local.tabs[0]);
  EXPECT_EQ(*findTab(m.layout, "t2"), server.tabs[1]);
}

TEST(LayoutMerge, BothChangedLocalWinsAndReported) {
  const Layout base = makeLayout(3, {makeTab("t1", "A"), makeTab("t2", "B")});
  Layout local = base, server = base;
  local.tabs[0] = makeTab("t1", "A-로컬");
  server.tabs[0] = makeTab("t1", "A-서버", {"x"});
  server.version = 5;
  const MergeResult m = mergeLayouts(base, local, server);
  EXPECT_EQ(m.conflicts, QStringList{"t1"});
  EXPECT_EQ(*findTab(m.layout, "t1"), local.tabs[0]);
  EXPECT_EQ(*findTab(m.layout, "t2"), base.tabs[1]);
  // 같게 바꿨으면 충돌이 아니다
  server.tabs[0] = local.tabs[0];
  EXPECT_TRUE(mergeLayouts(base, local, server).conflicts.isEmpty());
}

TEST(LayoutMerge, AddedTabsKeptServerOrderThenLocal) {
  const Layout base = makeLayout(1, {makeTab("t1", "A")});
  Layout local = base, server = base;
  local.tabs.push_back(makeTab("tl1", "로컬 새 탭 1"));
  local.tabs.push_back(makeTab("tl2", "로컬 새 탭 2"));
  server.tabs.insert(server.tabs.begin(), makeTab("ts1", "서버 새 탭"));
  server.version = 2;
  const MergeResult m = mergeLayouts(base, local, server);
  EXPECT_TRUE(m.conflicts.isEmpty());
  EXPECT_EQ(idsOf(m.layout), (std::vector<std::string>{"ts1", "t1", "tl1", "tl2"}));
}

TEST(LayoutMerge, DeletedTabs) {
  const Layout base = makeLayout(1, {makeTab("t1", "A"), makeTab("t2", "B"), makeTab("t3", "C")});
  Layout local = base, server = base;
  // 로컬이 t1 을, 서버가 t2 를 지웠고 상대는 그대로 → 둘 다 지운다
  local.tabs.erase(local.tabs.begin());
  server.tabs.erase(server.tabs.begin() + 1);
  server.version = 2;
  MergeResult m = mergeLayouts(base, local, server);
  EXPECT_TRUE(m.conflicts.isEmpty());
  EXPECT_EQ(idsOf(m.layout), (std::vector<std::string>{"t3"}));
  EXPECT_EQ(m.layout.active_tab, "t3");  // 지워진 활성 탭은 보정

  // 한쪽이 지웠는데 다른 쪽이 바꿨으면 바꾼 쪽을 살리고 알린다
  Layout local2 = base, server2 = base;
  local2.tabs.erase(local2.tabs.begin() + 2);
  server2.tabs[2] = makeTab("t3", "C-서버");
  m = mergeLayouts(base, local2, server2);
  EXPECT_EQ(m.conflicts, QStringList{"t3"});
  ASSERT_NE(findTab(m.layout, "t3"), nullptr);
  EXPECT_EQ(findTab(m.layout, "t3")->name, "C-서버");
}

TEST(LayoutMerge, SectionsMergedByKey) {
  Layout base = makeLayout(1, {makeTab("t1", "A")});
  base.shortcuts = {{"a", "Ctrl+A"}, {"b", "Ctrl+B"}};
  base.tree = {{"mode", "region"}, {"expanded", json::array()}};
  base.playback = {{"scale", "24h"}};
  base.windows = json::array({{{"id", "w1"}}});
  base.extra = {{"future", {{"k", 1}}}};
  Layout local = base, server = base;
  local.shortcuts["a"] = "Ctrl+Shift+A";
  local.shortcuts.erase("b");
  server.shortcuts["c"] = "Ctrl+C";
  local.tree["mode"] = "group";
  server.tree["expanded"] = json::array({"r1"});
  local.rotation_enabled = true;
  server.pause_on_event = false;
  server.windows = json::array({{{"id", "w2"}}});
  local.playback["scale"] = "1h";
  server.playback["scale"] = "6h";  // 둘 다 바꿈 → 로컬
  server.extra["future"]["k"] = 2;
  const MergeResult m = mergeLayouts(base, local, server);
  EXPECT_TRUE(m.conflicts.isEmpty());  // 탭 충돌만 알린다
  EXPECT_EQ(m.layout.shortcuts, (std::map<std::string, std::string>{{"a", "Ctrl+Shift+A"}, {"c", "Ctrl+C"}}));
  EXPECT_EQ(m.layout.tree, (json{{"mode", "group"}, {"expanded", {"r1"}}}));
  EXPECT_TRUE(m.layout.rotation_enabled);
  EXPECT_FALSE(m.layout.pause_on_event);
  EXPECT_EQ(m.layout.windows, server.windows);
  EXPECT_EQ(m.layout.playback["scale"], "1h");
  EXPECT_EQ(m.layout.extra["future"]["k"], 2);
}

// ---- LayoutSync ----

TEST(LayoutSync, StartFetchesServerIntoModel) {
  FakeRemote remote;
  remote.server = toJson(makeLayout(7, {makeTab("t1", "서버", {"a"})}));
  LayoutModel model;
  const QString path = cachePath();
  LayoutSync sync(&model, &remote, path);
  QSignalSpy replaced(&model, &LayoutModel::replaced);
  sync.start();
  ASSERT_TRUE(waitFor([&] { return replaced.size() == 1; }));
  EXPECT_EQ(model.layout().version, 7);
  EXPECT_EQ(model.layout().tabs[0].name, "서버");
  EXPECT_FALSE(sync.dirty());
  QTest::qWait(100);
  EXPECT_TRUE(remote.puts.empty());  // 받아 온 것은 다시 올리지 않는다
  const json cache = readCache(path);
  EXPECT_EQ(cache["base"]["version"], 7);
  EXPECT_EQ(cache["dirty"], false);
}

TEST(LayoutSync, DebounceCoalescesChangesAndUsesIfMatch) {
  FakeRemote remote;
  remote.server = toJson(makeLayout(7, {makeTab("t1", "A")}));
  LayoutModel model;
  LayoutSync sync(&model, &remote, cachePath());  // 기본 500ms
  QSignalSpy saved(&sync, &LayoutSync::saved);
  QSignalSpy pending(&sync, &LayoutSync::pendingChanged);
  sync.start();
  ASSERT_TRUE(waitFor([&] { return remote.fetches == 1 && model.layout().version == 7; }));

  QElapsedTimer clock;
  clock.start();
  model.renameTab("t1", "B");
  QTest::qWait(150);
  model.setCellCamera("t1", 0, 0, QString("cam"));
  QTest::qWait(150);
  model.addTab("새 탭");
  EXPECT_TRUE(sync.dirty());
  EXPECT_TRUE(remote.puts.empty());
  ASSERT_TRUE(waitFor([&] { return saved.size() == 1; }));
  EXPECT_GE(clock.elapsed(), 300 + 450);  // 마지막 변경 뒤 디바운스
  QTest::qWait(700);
  ASSERT_EQ(remote.puts.size(), 1u);
  EXPECT_EQ(remote.puts[0].if_match, 7);
  EXPECT_EQ(remote.puts[0].layout["live"]["tabs"].size(), 2u);
  EXPECT_EQ(saved.at(0).at(0).toLongLong(), 8);
  EXPECT_EQ(model.layout().version, 8);
  EXPECT_FALSE(sync.dirty());
  ASSERT_EQ(pending.size(), 2);
  EXPECT_TRUE(pending.at(0).at(0).toBool());
  EXPECT_FALSE(pending.at(1).at(0).toBool());

  // 다음 저장은 응답의 version 을 If-Match 로
  sync.setDebounceMs(20);
  model.renameTab("t1", "C");
  ASSERT_TRUE(waitFor([&] { return saved.size() == 2; }));
  ASSERT_EQ(remote.puts.size(), 2u);
  EXPECT_EQ(remote.puts[1].if_match, 8);
  EXPECT_EQ(model.layout().version, 9);
}

TEST(LayoutSync, ConflictMergesAndRetriesWithServerVersion) {
  FakeRemote remote;
  remote.server = toJson(makeLayout(3, {makeTab("t1", "A"), makeTab("t2", "B")}));
  LayoutModel model;
  LayoutSync sync(&model, &remote, cachePath());
  sync.setDebounceMs(20);
  QSignalSpy saved(&sync, &LayoutSync::saved);
  QSignalSpy merged(&sync, &LayoutSync::conflictMerged);
  sync.start();
  ASSERT_TRUE(waitFor([&] { return model.layout().version == 3; }));

  // 다른 PC 가 먼저 t1 이름을 바꾸고 t2 에 카메라를 넣고 새 탭 ts 를 저장했다(version 4)
  Layout other = fromJson(remote.server);
  other.version = 4;
  other.tabs[0].name = "A-다른PC";
  other.tabs[1] = makeTab("t2", "B", {"x"});
  other.tabs.push_back(makeTab("ts", "다른 PC 탭"));
  remote.server = toJson(other);

  // 이 PC 는 t1 을 다르게 바꾸고 새 탭을 더했다
  model.renameTab("t1", "A-이PC");
  const QString mine = model.addTab("이 PC 탭");
  ASSERT_TRUE(waitFor([&] { return saved.size() == 1; }));
  ASSERT_EQ(remote.puts.size(), 2u);
  EXPECT_EQ(remote.puts[0].if_match, 3);  // → 409
  EXPECT_EQ(remote.puts[1].if_match, 4);  // 병합 뒤 서버 version 으로
  ASSERT_EQ(merged.size(), 1);
  EXPECT_EQ(merged.at(0).at(0).toStringList(), QStringList{"t1"});

  const Layout& l = model.layout();
  EXPECT_EQ(l.version, 5);
  EXPECT_EQ(idsOf(l), (std::vector<std::string>{"t1", "t2", "ts", mine.toStdString()}));
  EXPECT_EQ(findTab(l, "t1")->name, "A-이PC");                // 둘 다 바꿈 → 로컬
  EXPECT_EQ(findTab(l, "t2")->grid.cells[0].camera, "x");     // 서버만 바꿈
  EXPECT_EQ(fromJson(remote.server).tabs, l.tabs);             // 올라간 것이 병합 결과
  EXPECT_FALSE(sync.dirty());
}

// S6-06: 저장한 필터는 공용 모델로 저장한다 — 다른 배치 변경을 저장해도 남고, 저장은 한 판 번호(If-Match) 줄을 따른다.
// 다른 PC 와 겹쳐도(409) 이 PC 가 더한 필터가 병합 뒤에 남는다.
TEST(LayoutSync, SavedFiltersSurviveOtherSavesAndConflicts) {
  FakeRemote remote;
  Layout first = makeLayout(5, {makeTab("t1", "A")});
  first.extra["saved_filters"] = json::array({{{"id", "f1"}, {"name", "야간 침입"}}});
  remote.server = toJson(first);
  LayoutModel model;
  LayoutSync sync(&model, &remote, cachePath());
  sync.setDebounceMs(20);
  QSignalSpy saved(&sync, &LayoutSync::saved);
  sync.start();
  ASSERT_TRUE(waitFor([&] { return model.layout().version == 5; }));
  EXPECT_EQ(model.savedFilters(), first.extra["saved_filters"]);

  // 필터 저장 → PUT 하나(If-Match 5)
  json two = model.savedFilters();
  two.push_back({{"id", "f2"}, {"name", "정문 모션"}});
  model.setSavedFilters(two);
  ASSERT_TRUE(waitFor([&] { return saved.size() == 1; }));
  ASSERT_EQ(remote.puts.size(), 1u);
  EXPECT_EQ(remote.puts[0].if_match, 5);
  EXPECT_EQ(remote.puts[0].layout["saved_filters"], two);
  // 다른 배치 변경 저장 → saved_filters 가 그대로 실려 간다(판 번호는 이어서 6)
  model.renameTab("t1", "B");
  ASSERT_TRUE(waitFor([&] { return saved.size() == 2; }));
  EXPECT_EQ(remote.puts[1].if_match, 6);
  EXPECT_EQ(remote.puts[1].layout["saved_filters"], two);

  // 다른 PC 가 먼저 탭 이름을 바꿔 저장(version 8) — 이 PC 는 필터를 하나 더 저장 → 409 → 병합 뒤 둘 다 남음
  Layout other = fromJson(remote.server);
  other.version = 8;
  other.tabs[0].name = "다른PC";
  remote.server = toJson(other);
  json three = two;
  three.push_back({{"id", "f3"}, {"name", "후문"}});
  model.setSavedFilters(three);
  ASSERT_TRUE(waitFor([&] { return saved.size() == 3; }));
  EXPECT_EQ(fromJson(remote.server).extra["saved_filters"], three);
  EXPECT_EQ(fromJson(remote.server).tabs[0].name, "다른PC");
  // 배열이 아닌 값은 받지 않는다
  model.setSavedFilters(json::object());
  EXPECT_EQ(model.savedFilters(), three);
}

TEST(LayoutSync, OfflineCachesThenUploadsOnReconnect) {
  const QString path = cachePath();
  FakeRemote remote;
  remote.server = toJson(makeLayout(2, {makeTab("t1", "A")}));
  {
    LayoutModel model;
    LayoutSync sync(&model, &remote, path);
    sync.setDebounceMs(20);
    sync.start();
    ASSERT_TRUE(waitFor([&] { return model.layout().version == 2; }));
    remote.is_online = false;  // 연결이 끊김
    model.renameTab("t1", "오프라인 변경");
    QTest::qWait(150);
    EXPECT_TRUE(remote.puts.empty());
    EXPECT_TRUE(sync.dirty());
    const json cache = readCache(path);
    EXPECT_EQ(cache["dirty"], true);
    EXPECT_EQ(cache["base"]["version"], 2);
    EXPECT_EQ(cache["local"]["live"]["tabs"][0]["name"], "오프라인 변경");
  }
  // 앱을 다시 켰다(아직 오프라인) — 캐시 판이 먼저 모델에 오른다
  LayoutModel model;
  LayoutSync sync(&model, &remote, path);
  sync.setDebounceMs(20);
  QSignalSpy saved(&sync, &LayoutSync::saved);
  sync.start();
  EXPECT_EQ(model.layout().tabs[0].name, "오프라인 변경");
  EXPECT_TRUE(sync.dirty());
  QTest::qWait(100);
  EXPECT_TRUE(remote.puts.empty());

  remote.setOnline(true);
  ASSERT_TRUE(waitFor([&] { return saved.size() == 1; }));
  ASSERT_EQ(remote.puts.size(), 1u);
  EXPECT_EQ(remote.puts[0].if_match, 2);
  EXPECT_EQ(fromJson(remote.server).tabs[0].name, "오프라인 변경");
  EXPECT_FALSE(sync.dirty());
  EXPECT_EQ(readCache(path)["dirty"], false);
  EXPECT_EQ(readCache(path)["base"]["version"], 3);
}

TEST(LayoutSync, ReconnectWithServerAheadMerges) {
  const QString path = cachePath();
  FakeRemote remote;
  remote.server = toJson(makeLayout(2, {makeTab("t1", "A"), makeTab("t2", "B")}));
  LayoutModel model;
  LayoutSync sync(&model, &remote, path);
  sync.setDebounceMs(20);
  QSignalSpy merged(&sync, &LayoutSync::conflictMerged);
  QSignalSpy saved(&sync, &LayoutSync::saved);
  sync.start();
  ASSERT_TRUE(waitFor([&] { return model.layout().version == 2; }));
  remote.setOnline(false);
  model.renameTab("t1", "오프라인");
  QTest::qWait(100);
  // 그 사이 다른 PC 가 t2 를 바꿨다
  Layout other = fromJson(remote.server);
  other.version = 3;
  other.tabs[1].name = "B-다른PC";
  remote.server = toJson(other);

  remote.setOnline(true);
  ASSERT_TRUE(waitFor([&] { return saved.size() == 1; }));
  EXPECT_EQ(merged.size(), 1);
  EXPECT_TRUE(merged.at(0).at(0).toStringList().isEmpty());  // 탭이 겹치지 않음
  EXPECT_EQ(model.layout().tabs[0].name, "오프라인");
  EXPECT_EQ(model.layout().tabs[1].name, "B-다른PC");
  EXPECT_EQ(model.layout().version, 4);
}

TEST(LayoutSync, ChangeDuringSaveIsKeptAndSavedAgain) {
  FakeRemote remote;
  remote.server = toJson(makeLayout(1, {makeTab("t1", "A")}));
  LayoutModel model;
  LayoutSync sync(&model, &remote, cachePath());
  sync.setDebounceMs(20);
  QSignalSpy saved(&sync, &LayoutSync::saved);
  sync.start();
  ASSERT_TRUE(waitFor([&] { return model.layout().version == 1; }));

  remote.hold = true;
  model.renameTab("t1", "첫 변경");
  ASSERT_TRUE(waitFor([&] { return remote.puts.size() == 1; }));
  // 저장 중에 또 바뀜 — 디바운스가 지나도 두 번째 put 은 아직 보내지 않는다
  model.renameTab("t1", "저장 중 변경");
  QTest::qWait(150);
  EXPECT_EQ(remote.puts.size(), 1u);

  remote.hold = false;
  remote.release();
  ASSERT_EQ(saved.size(), 1);
  EXPECT_EQ(saved.at(0).at(0).toLongLong(), 2);
  // 응답이 저장 중 변경을 덮지 않는다
  EXPECT_EQ(model.layout().tabs[0].name, "저장 중 변경");
  EXPECT_EQ(model.layout().version, 2);
  EXPECT_TRUE(sync.dirty());
  // 끝난 뒤 한 번 더
  ASSERT_TRUE(waitFor([&] { return saved.size() == 2; }));
  ASSERT_EQ(remote.puts.size(), 2u);
  EXPECT_EQ(remote.puts[1].if_match, 2);
  EXPECT_EQ(remote.puts[1].layout["live"]["tabs"][0]["name"], "저장 중 변경");
  EXPECT_FALSE(sync.dirty());
  EXPECT_EQ(model.layout().version, 3);
}

TEST(LayoutSync, FlushSavesWithoutWaiting) {
  FakeRemote remote;
  LayoutModel model;
  LayoutSync sync(&model, &remote, cachePath());
  sync.setDebounceMs(60000);
  QSignalSpy saved(&sync, &LayoutSync::saved);
  sync.start();
  ASSERT_TRUE(waitFor([&] { return remote.fetches == 1; }));
  QTest::qWait(20);
  model.addTab("하나");
  sync.flush();
  ASSERT_TRUE(waitFor([&] { return saved.size() == 1; }));
  EXPECT_EQ(remote.puts[0].if_match, 0);  // 서버에 아직 없으면 {"version":0}
  EXPECT_EQ(model.layout().version, 1);
}

// spare 19: stop() 은 대기 중 저장을 취소하고 모델 · 판을 비운다. 멈춘 뒤 돌아온 앞 사용자의 응답은 버린다. 다른 캐시 경로로
// start() 하면 그 사용자의 캐시 · 서버 판만 쓰고, 서버 판을 받기 전에는 올리지 않는다.
TEST(LayoutSync, StopDiscardsPreviousUserAndRestartUsesOwnCache) {
  const QString a_path = cachePath();
  const QString b_path = QDir(test::tempDataDir()).filePath("layout-cache-b.json");
  FakeRemote remote;
  remote.server = toJson(makeLayout(2, {makeTab("ta", "A 탭", {"cam1"})}));
  LayoutModel model;
  LayoutSync sync(&model, &remote, a_path);
  sync.setDebounceMs(20);
  sync.start();
  ASSERT_TRUE(waitFor([&] { return model.layout().version == 2; }));
  remote.hold = true;  // A 의 저장이 도중에 걸려 있다
  model.renameTab("ta", "A 변경");
  ASSERT_TRUE(waitFor([&] { return remote.puts.size() == 1; }));
  model.renameTab("ta", "A 변경 2");  // 디바운스 대기 중
  sync.stop();
  EXPECT_FALSE(sync.dirty());
  EXPECT_TRUE(model.layout().tabs.empty() || findTab(model.layout(), "ta") == nullptr);
  EXPECT_EQ(readCache(a_path)["local"]["live"]["tabs"][0]["name"], "A 변경 2");  // A 의 캐시는 A 를 위해 남는다

  // B: 다른 서버 판 · 다른 캐시
  remote.hold = false;
  remote.server = toJson(makeLayout(9, {makeTab("tb", "B 탭")}));
  sync.setCachePath(b_path);
  sync.start();
  remote.release();  // 멈춘 뒤 돌아온 A 의 응답 — 버린다(B 판을 바꾸지 않음)
  ASSERT_TRUE(waitFor([&] { return model.layout().version == 9; }));
  QTest::qWait(100);
  ASSERT_NE(findTab(model.layout(), "tb"), nullptr);
  EXPECT_EQ(findTab(model.layout(), "ta"), nullptr);
  EXPECT_EQ(remote.puts.size(), 1u);  // A 의 첫 저장 말고는 없다(A 판을 B 로 올리지 않음)
  EXPECT_EQ(fromJson(remote.server).version, 9);
  EXPECT_FALSE(sync.dirty());
}

// 서버 판을 받기 전에는 바뀌어도 올리지 않는다 — 받은 뒤(dirty 면 거기서) 올린다.
TEST(LayoutSync, NoSaveBeforeFirstFetch) {
  FakeRemote remote;
  remote.server = toJson(makeLayout(3, {makeTab("t1", "A")}));
  remote.is_online = false;  // 처음 받기 실패
  LayoutModel model;
  LayoutSync sync(&model, &remote, cachePath());
  sync.setDebounceMs(20);
  sync.start();
  // 첫 받기(오프라인) 응답이 간 뒤 — 가짜 서버는 다음 이벤트 루프에서 그때의 온라인 여부로 답한다
  ASSERT_TRUE(waitFor([&] { return remote.fetch_answers == 1; }, 10000));
  remote.is_online = true;  // 신호 없이 온라인(save 가 online() 만 보면 올려 버린다)
  model.addTab(QStringLiteral("새 탭"));
  QTest::qWait(150);
  EXPECT_TRUE(remote.puts.empty());
  EXPECT_TRUE(sync.dirty());
  remote.setOnline(true);  // 받은 뒤에야 올린다(캐시 base 가 없어 409 병합을 거칠 수 있다)
  ASSERT_TRUE(waitFor([&] { return !remote.puts.empty() && !sync.dirty(); }));
  EXPECT_EQ(remote.fetches, 2);
  bool added = false;
  for (const Tab& t : fromJson(remote.server).tabs) added |= t.name == "새 탭";
  EXPECT_TRUE(added);
}

// 회귀 시험: 새 프로필(캐시 없음)에서 서버 판을 받기 전에 탭을 더해도 409 병합이 서버 판의 탭 밖 섹션과 탭을 지우지 않는다
// (U-046 s1-live-tab-undo 조사). base 를 몰라도 병합은 fromJson(null) = Layout{} 을 base 로 쓰므로 로컬 기본값이 서버 값을 이기지 않는다.
TEST(LayoutSync, ChangeBeforeFirstFetchKeepsServerSectionsAndTabs) {
  FakeRemote remote;
  json server = toJson(makeLayout(5, {makeTab("t1", "2x2"), makeTab("t2", "4x4")}));
  server["windows"] = json::array({{{"monitor", 1}, {"tab", "t2"}}});
  server["live"]["rotation"] = {{"enabled", true}, {"pause_on_event", false}};
  server["live"]["extra_live"] = "server";
  server["playback"] = {{"speed", 2}};
  server["tree"] = {{"mode", "group"}};
  server["shortcuts"] = {{"live.next", "Ctrl+Right"}};
  server["unknown_top"] = {{"a", 1}};
  remote.server = server;
  LayoutModel model;
  LayoutSync sync(&model, &remote, cachePath());
  sync.setDebounceMs(20);
  sync.start();
  model.addTab(QStringLiteral("새 탭"));  // 받기 응답(다음 이벤트 루프) 전
  ASSERT_TRUE(sync.dirty());
  ASSERT_TRUE(waitFor([&] { return !remote.puts.empty() && !sync.dirty(); }));

  const json& s = remote.server;
  EXPECT_EQ(s["windows"], server["windows"]);
  EXPECT_EQ(s["live"]["rotation"], server["live"]["rotation"]);
  EXPECT_EQ(s["live"]["extra_live"], "server");
  EXPECT_EQ(s["playback"], server["playback"]);
  EXPECT_EQ(s["tree"], server["tree"]);
  EXPECT_EQ(s["shortcuts"], server["shortcuts"]);
  EXPECT_EQ(s["unknown_top"], server["unknown_top"]);
  const Layout got = fromJson(s);
  ASSERT_NE(findTab(got, "t1"), nullptr);
  ASSERT_NE(findTab(got, "t2"), nullptr);
  bool added = false;
  for (const Tab& t : got.tabs) added |= t.name == "새 탭";
  EXPECT_TRUE(added);
  EXPECT_EQ(got.tabs.size(), 3u);
  EXPECT_EQ(toJson(model.layout()), s);  // 모델도 그 판
}

// 리뷰 MINOR ①: stop 뒤 다음 start 전의 모델 쓰기는 앞 사용자 캐시를 덮지 않고 dirty 도 되지 않는다. start 는 dirty 를 내리고
// 새 사용자 캐시에서 다시 정한다 — 그 사이 쓰기가 다음 계정으로 PUT 되지 않는다.
TEST(LayoutSync, WritesBetweenStopAndStartTouchNeitherCacheNorNextAccount) {
  const QString a_path = cachePath();
  const QString b_path = QDir(test::tempDataDir()).filePath("layout-cache-b2.json");
  FakeRemote remote;
  remote.server = toJson(makeLayout(4, {makeTab("ta", "A")}));
  LayoutModel model;
  LayoutSync sync(&model, &remote, a_path);
  sync.setDebounceMs(20);
  sync.start();
  ASSERT_TRUE(waitFor([&] { return model.layout().version == 4; }));
  const json a_cache = readCache(a_path);
  sync.stop();
  model.addTab(QStringLiteral("로그아웃 뒤 쓰기"));  // 다음 로그인 전
  QTest::qWait(100);
  EXPECT_FALSE(sync.dirty());
  EXPECT_EQ(readCache(a_path), a_cache);  // 앞 사용자 캐시를 덮지 않음

  remote.server = toJson(makeLayout(11, {makeTab("tb", "B")}));
  sync.setCachePath(b_path);
  sync.start();
  EXPECT_FALSE(sync.dirty());
  ASSERT_TRUE(waitFor([&] { return model.layout().version == 11; }));
  QTest::qWait(100);
  EXPECT_TRUE(remote.puts.empty());
  EXPECT_EQ(fromJson(remote.server).version, 11);
}
