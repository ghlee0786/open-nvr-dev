// 그리드 편집(S2) 시험 — 작업본(프리셋 · 행열 · 병합 규칙 · 숨김 · 되돌리기 · 탭 설정 · 순서 · 모델에 덮어쓰기)
// · 칸 선택(누르기 · 끌기) · 화면(의도로 열기 · 머리 · 키 · 취소 확인 · 적용 → LayoutSync 저장 · 실패 시 다시 시도).
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QEnterEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTest>
#include <QTimer>
#include <QToolButton>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "common/json_util.h"
#include "common/layout_remote.h"
#include "layout/grid_engine.h"
#include "layout/layout_model.h"
#include "layout/layout_sync.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/grid_editor/grid_canvas.h"
#include "screens/grid_editor/grid_draft.h"
#include "screens/grid_editor/grid_editor.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "screens_storage_cluster/session_fixture.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/app_bar.h"
#include "ui/help_button.h"
#include "ui/kit/toast.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::grid_editor;
using nlohmann::json;

namespace {

QStringList cameras(const layout::Grid& g) {
  QStringList out;
  for (const layout::Cell& c : g.cells) out << (c.camera ? qs(*c.camera) : QString());
  return out;
}

QStringList camList(int n) {
  QStringList out;
  for (int i = 1; i <= n; ++i) out << QStringLiteral("cam%1").arg(i);
  return out;
}

// 탭 n×n 에 카메라를 행 우선으로
QString addTab(layout::LayoutModel& m, const QString& name, int n, const QStringList& cams) {
  const QString id = m.addTab(name);
  m.setGridSize(id, n, n);
  for (int i = 0; i < cams.size(); ++i) m.setCellCamera(id, i / n, i % n, cams[i]);
  return id;
}

std::vector<std::string> strs(const QStringList& l) {
  std::vector<std::string> out;
  for (const QString& s : l) out.push_back(ss(s));
  return out;
}

class FakeRemote : public ILayoutRemote {
 public:
  json server = json{{"version", 0}};
  bool is_online = true;
  int puts = 0, conflicts = 0;

  void fetch(std::function<void(LayoutRemoteResult)> done) override {
    QTimer::singleShot(0, this, [this, done] {
      LayoutRemoteResult r;
      r.status = is_online ? LayoutRemoteResult::Status::Ok : LayoutRemoteResult::Status::Offline;
      if (is_online) r.layout = server;
      done(r);
    });
  }
  void put(const json& layout, int64_t if_match, std::function<void(LayoutRemoteResult)> done) override {
    ++puts;
    QTimer::singleShot(0, this, [this, layout, if_match, done] {
      LayoutRemoteResult r;
      if (!is_online) {
        r.status = LayoutRemoteResult::Status::Offline;
      } else if (check_if_match && if_match != server.value("version", int64_t{0})) {
        ++conflicts;
        r.status = LayoutRemoteResult::Status::Conflict;
        r.layout = server;
      } else {
        const int64_t next = server.value("version", int64_t{0}) + 1;
        server = layout;
        server["version"] = next;
        r.status = LayoutRemoteResult::Status::Ok;
        r.layout = server;
      }
      done(r);
    });
  }
  bool online() const override { return is_online; }
  // 켜면 If-Match 가 서버 판과 다를 때 409(Conflict) + 서버 판 — 다른 PC 가 먼저 바꾼 경우
  bool check_if_match = false;
  void setOnline(bool on) {
    is_online = on;
    emit onlineChanged(on);
  }
};

class GridEditorTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  }
};

}  // namespace

// ---------------------------------------------------------------- 작업본

TEST_F(GridEditorTest, NinePresetsAndShapes) {
  ASSERT_EQ(editorPresets().size(), 9u);
  for (const EditorPreset& p : editorPresets()) {
    auto g = editorPresetGrid(p.id);
    ASSERT_TRUE(g.has_value()) << p.id.toStdString();
    EXPECT_EQ(editorPresetOf(*g), p.id);
  }
  EXPECT_EQ(editorPresetGrid(QStringLiteral("5x5"))->cells.size(), 25u);
  EXPECT_EQ(editorPresetGrid(QStringLiteral("1+12"))->cells.size(), 13u);
  EXPECT_FALSE(editorPresetGrid(QStringLiteral("9x9")).has_value());
  layout::Grid odd = *editorPresetGrid(QStringLiteral("2x2"));
  odd.cols = 3;
  EXPECT_EQ(editorPresetOf(layout::normalize(odd)), QString());
}

TEST_F(GridEditorTest, PresetAndResizeKeepOverflowAsHidden) {
  layout::LayoutModel m;
  const QString tab = addTab(m, QStringLiteral("정문"), 3, camList(9));
  GridDraft d(m.layout(), tab);
  ASSERT_TRUE(d.valid());
  EXPECT_EQ(d.changes(), 0);

  // 2×2 → 4대만 칸에, 5대는 숨김
  EXPECT_EQ(d.applyPreset(QStringLiteral("2x2")), QStringLiteral("프리셋 2×2 적용함"));
  EXPECT_EQ(cameras(d.grid()), camList(4));
  EXPECT_EQ(d.state().hidden, strs(camList(9).mid(4)));
  EXPECT_EQ(d.changes(), 1);
  EXPECT_TRUE(d.applyPreset(QStringLiteral("2x2")).isEmpty());  // 같은 모양
  EXPECT_EQ(d.changes(), 1);

  // 행 3 · 열 3 으로 늘리면 숨김이 순서대로 돌아온다
  EXPECT_EQ(d.resize(3, 3), QStringLiteral("행 3 · 열 3"));
  EXPECT_EQ(cameras(d.grid()), camList(9));
  EXPECT_TRUE(d.state().hidden.empty());

  // 줄이면 범위 밖 병합은 풀린다
  d.applyPreset(QStringLiteral("1+7"));  // 4×4 · 왼쪽 위 3×3
  EXPECT_EQ(d.resize(2, 4), QStringLiteral("행 2 · 열 4 · 병합 1개 풀림"));
  EXPECT_EQ(d.summary(), QStringLiteral("2×4 · 칸 8 · 병합 0"));
  // 1~8 로 맞춘다
  d.resize(20, 0);
  EXPECT_EQ(d.grid().rows, kMaxEditDim);
  EXPECT_EQ(d.grid().cols, 1);

  // 되돌리기는 한 단계씩, 끝까지 가면 처음 판
  const layout::Grid original = m.tab(tab)->grid;
  while (d.undo()) {
  }
  EXPECT_EQ(d.changes(), 0);
  EXPECT_EQ(d.grid(), original);
  EXPECT_TRUE(d.state().hidden.empty());
}

TEST_F(GridEditorTest, MergeUsesMinimalRectangleAndKeepsTopLeftCamera) {
  layout::LayoutModel m;
  const QString tab = addTab(m, QStringLiteral("정문"), 4, camList(16));
  m.mergeCells(tab, QRect(1, 1, 2, 2));  // 가운데 2×2 — cam6 이 남는다
  GridDraft d(m.layout(), tab);
  ASSERT_EQ(d.grid().cells.size(), 13u);
  EXPECT_FALSE(d.canMerge(QRect(1, 1, 1, 1)));  // 병합 칸 하나뿐
  EXPECT_TRUE(d.canMerge(QRect(0, 0, 2, 1)));

  // (0,0)~(1,1) 선택 → 가운데 병합 칸에 걸쳐 3×3 으로 넓히고 흡수
  EXPECT_EQ(d.merge(QRect(0, 0, 2, 2)), QStringLiteral("3×3 로 병합함 · 카메라 5대 숨김"));
  EXPECT_EQ(d.summary(), QStringLiteral("4×4 · 칸 8 · 병합 1"));
  EXPECT_EQ(d.grid().cells[0].camera, std::optional<std::string>("cam1"));
  // 3×3 안에 있던 나머지 카메라는 빈 칸이 없어 모두 숨김
  EXPECT_EQ(d.state().hidden, (std::vector<std::string>{"cam2", "cam3", "cam5", "cam6", "cam9"}));
  EXPECT_EQ(d.mergedTouched({QPoint(2, 2)}), 1);
  // 병합 해제하면 빈 칸이 생겨 숨김이 차례로 돌아온다
  EXPECT_EQ(d.unmerge({QPoint(2, 2)}), QStringLiteral("병합 1개 해제함"));
  EXPECT_TRUE(d.state().hidden.empty());
  EXPECT_EQ(d.grid().cells.size(), 16u);
  EXPECT_EQ(d.unmerge({QPoint(2, 2)}), QString());  // 걸친 병합 칸이 없다
}

TEST_F(GridEditorTest, TabSettingsOrderAndApplyTo) {
  layout::LayoutModel m;
  const QString a = addTab(m, QStringLiteral("정문"), 2, camList(4));
  const QString b = addTab(m, QStringLiteral("주차장"), 1, {QStringLiteral("cam9")});
  const QString c = addTab(m, QStringLiteral("야간"), 1, {});
  GridDraft d(m.layout(), a);
  EXPECT_FALSE(GridDraft(m.layout(), QStringLiteral("nope")).valid());

  EXPECT_TRUE(d.setName(QStringLiteral(" 정문 감시 ")));
  EXPECT_FALSE(d.setName(QStringLiteral("   ")));  // 빈 이름은 받지 않는다
  EXPECT_TRUE(d.setInRotation(false));
  EXPECT_TRUE(d.setDwell(30));
  EXPECT_FALSE(d.setDwell(30));
  EXPECT_TRUE(d.moveTab(c, 0));
  EXPECT_TRUE(d.setRotationRules(false, false, true));
  d.applyPreset(QStringLiteral("1"));  // cam2~4 숨김
  EXPECT_EQ(d.changes(), 6);

  // 편집하는 동안 다른 탭이 바뀌고 새 탭이 생겼다
  m.renameTab(b, QStringLiteral("주차장 B"));
  const QString e = m.addTab(QStringLiteral("새 탭"));
  const layout::Layout out = d.applyTo(m.layout());
  ASSERT_EQ(out.tabs.size(), 4u);
  EXPECT_EQ(qs(out.tabs[0].id), c);
  EXPECT_EQ(qs(out.tabs[1].id), a);
  EXPECT_EQ(qs(out.tabs[2].id), b);
  EXPECT_EQ(qs(out.tabs[3].id), e);
  EXPECT_EQ(out.tabs[2].name, "주차장 B");  // 다른 탭의 변경은 그대로
  const layout::Tab& t = out.tabs[1];
  EXPECT_EQ(t.name, "정문 감시");
  EXPECT_FALSE(t.in_rotation);
  EXPECT_EQ(t.dwell_s, 30);
  EXPECT_EQ(t.grid.cells.size(), 1u);
  EXPECT_EQ(t.hidden, (std::vector<std::string>{"cam2", "cam3", "cam4"}));  // 탭 hidden(PRD R11) — 옛: extra["hidden"]
  EXPECT_FALSE(t.extra.contains("hidden"));
  EXPECT_FALSE(out.pause_on_event);
  EXPECT_EQ(out.extra["live"]["pause_on_input"], false);
  EXPECT_EQ(out.extra["live"]["rotate_windows"], true);

  // JSON 을 한 바퀴 돌아도 숨김 · 규칙이 남고, 다시 연 작업본이 읽는다
  m.replace(out);
  GridDraft again(layout::fromJson(layout::toJson(m.layout())), a);
  EXPECT_EQ(again.state().hidden, (std::vector<std::string>{"cam2", "cam3", "cam4"}));
  EXPECT_FALSE(again.state().pause_on_input);
  EXPECT_TRUE(again.state().rotate_windows);
  // 숨김이 다 돌아오면 비운다(JSON 키도 쓰지 않는다)
  again.resize(2, 2);
  EXPECT_TRUE(again.applyTo(m.layout()).tabs[1].hidden.empty());
}

// U-046 시연 결함 2 정정(t183 MAJOR): 편집기와 라이브 분할(LayoutModel::setGridSize · 분할 단추)이 같은 숨김 자리
// (layout::Tab::hidden)를 쓴다 — 한쪽에서 줄여 숨긴 카메라를 다른 쪽에서 늘려 되돌린다. 옛 extra["hidden"] 은 지우기만.
TEST_F(GridEditorTest, EditorAndLiveShareTabHidden) {
  layout::LayoutModel m;
  const QString tab = addTab(m, QStringLiteral("정문"), 2, camList(4));
  // 라이브에서 1분할로 → 편집기가 그 숨김을 본다 → 편집기에서 2×2 로 되돌린다
  m.setGridSize(tab, 1, 1);
  GridDraft d(m.layout(), tab);
  EXPECT_EQ(d.state().hidden, strs(camList(4).mid(1)));
  d.resize(2, 2);
  m.replace(d.applyTo(m.layout()));
  EXPECT_EQ(cameras(m.tab(tab)->grid), camList(4));
  EXPECT_TRUE(m.tab(tab)->hidden.empty());
  // 편집기에서 1분할로 → 라이브가 그 숨김을 2×2 로 되돌린다
  GridDraft d2(m.layout(), tab);
  d2.applyPreset(QStringLiteral("1"));
  m.replace(d2.applyTo(m.layout()));
  EXPECT_EQ(m.tab(tab)->hidden, strs(camList(4).mid(1)));
  m.setGridSize(tab, 2, 2);
  EXPECT_EQ(cameras(m.tab(tab)->grid), camList(4));
  EXPECT_TRUE(m.tab(tab)->hidden.empty());
  // 옛 저장 자리(extra["hidden"])는 읽지 않고, 적용 때 지운다
  layout::Layout old = m.layout();
  old.tabs[0].extra["hidden"] = json({"cam7"});
  GridDraft d3(old, tab);
  EXPECT_TRUE(d3.state().hidden.empty());
  EXPECT_FALSE(d3.applyTo(old).tabs[0].extra.contains("hidden"));
}

// ---------------------------------------------------------------- 칸 선택

TEST_F(GridEditorTest, CanvasClickTogglesAndDragSelectsRectangle) {
  GridCanvas canvas;
  canvas.resize(400, 400);
  layout::Grid g = *editorPresetGrid(QStringLiteral("4x4"));
  layout::merge(g, QRect(2, 2, 2, 2));
  canvas.setGrid(g);
  canvas.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&canvas));

  GridCell* c00 = canvas.cellWidget(0, 0);
  ASSERT_NE(c00, nullptr);
  EXPECT_EQ(c00->objectName(), QStringLiteral("S2-03-0-0"));
  QTest::mouseClick(c00, Qt::LeftButton, {}, c00->rect().center());
  EXPECT_TRUE(c00->selected());
  EXPECT_EQ(canvas.selectedCount(), 1);
  QTest::mouseClick(c00, Qt::LeftButton, {}, c00->rect().center());
  EXPECT_FALSE(c00->selected());

  // 병합 칸을 누르면 그 칸의 자리 4개가 다 들어간다
  GridCell* big = canvas.cellWidget(3, 3);
  EXPECT_EQ(big->objectName(), QStringLiteral("S2-03-2-2"));
  EXPECT_EQ(big->property("span").toString(), QStringLiteral("2x2"));
  QTest::mouseClick(big, Qt::LeftButton, {}, big->rect().center());
  EXPECT_EQ(canvas.selectedCount(), 4);
  canvas.clearSelection();

  // (0,0) 에서 눌러 (1,1) 에서 놓으면(시험 드라이버의 끌기와 같게) 2×2 자리
  GridCell* c11 = canvas.cellWidget(1, 1);
  QTest::mousePress(c00, Qt::LeftButton, {}, c00->rect().center());
  const QPoint to = c00->mapFromGlobal(c11->mapToGlobal(c11->rect().center()));
  QTest::mouseMove(c00, to);
  QTest::mouseRelease(c11, Qt::LeftButton, {}, c11->rect().center());
  EXPECT_EQ(canvas.selectedCount(), 4);
  EXPECT_EQ(canvas.selectionBounds(), QRect(0, 0, 2, 2));
  EXPECT_TRUE(canvas.cellWidget(1, 0)->selected());

  // 키보드: Space 로 고른다
  canvas.clearSelection();
  QTest::keyClick(canvas.cellWidget(0, 3), Qt::Key_Space);
  EXPECT_TRUE(canvas.cellWidget(0, 3)->selected());
}

// ---------------------------------------------------------------- 화면

class GridEditorScreenTest : public GridEditorTest {
 protected:
  void SetUp() override {
    GridEditorTest::SetUp();
    a = addTab(model, QStringLiteral("정문 감시"), 2, camList(4));
    b = addTab(model, QStringLiteral("주차장"), 1, {QStringLiteral("cam9")});
    window.resize(1440, 900);
    // 주 창의 같은 키 동작 — 편집 화면이 열려 있으면 키를 먼저 가져가야 한다
    QAction* live_undo = registry.add({QStringLiteral("live.undo"), QStringLiteral("되돌리기"), QKeySequence(QStringLiteral("Ctrl+Z")),
                                       actions::Scope::Global});
    window.addAction(live_undo);
    QObject::connect(live_undo, &QAction::triggered, [this] { ++live_undos; });
  }

  void install(layout::LayoutSync* sync = nullptr, net::SessionManager* session = nullptr, net::RestClient* rest = nullptr) {
    screens::installGridEditor({session, rest, &model, sync, &registry, &window, nullptr, nullptr, &host});
    window.show();
    window.activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(&window));
  }

  GridEditor* open(const QString& tab) {
    host.invoke(QStringLiteral("grid.edit"), {{QStringLiteral("tab"), tab}});
    return window.findChild<GridEditor*>(QStringLiteral("S2"));
  }

  template <class T = QWidget>
  T* find(GridEditor* e, const char* name) {
    return e->findChild<T*>(QString::fromLatin1(name));
  }

  layout::LayoutModel model;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host{&window, &registry};
  QString a, b;
  int live_undos = 0;
};

TEST_F(GridEditorScreenTest, IntentOpensEditorOverWindowWithHeader) {
  install();
  ASSERT_TRUE(host.hasIntent(QStringLiteral("grid.edit")));
  window.appBar()->setCrumb(QStringLiteral("관제센터 A"));
  auto* crumb = window.appBar()->findChild<QLabel*>(QStringLiteral("appCrumb"));
  ASSERT_NE(crumb, nullptr);
  GridEditor* e = open(b);
  ASSERT_NE(e, nullptr);
  EXPECT_TRUE(e->isVisible());
  EXPECT_EQ(e->tabId(), b);
  // AppBar 아래 전체를 덮는다
  EXPECT_EQ(e->geometry().bottom(), window.rect().bottom());
  EXPECT_EQ(e->width(), window.width());
  EXPECT_GT(e->y(), 0);
  // 이미 열려 있으면 새로 만들지 않는다
  host.invoke(QStringLiteral("grid.edit"), {{QStringLiteral("tab"), a}});
  EXPECT_EQ(window.findChildren<GridEditor*>().size(), 1);
  EXPECT_EQ(e->tabId(), b);

  EXPECT_EQ(find<QLabel>(e, "S2-08-tab")->text(), QStringLiteral("탭 · 주차장"));
  EXPECT_EQ(find<QLabel>(e, "S2-08-summary")->text(), QStringLiteral("1×1 · 칸 1 · 병합 0"));
  EXPECT_FALSE(find(e, "S2-08-hidden")->isVisible());
  EXPECT_EQ(find<QLabel>(e, "S2-08-dirty")->text(), QStringLiteral("바뀐 내용 없음"));
  EXPECT_FALSE(find(e, "S2-08-undo")->isEnabled());
  EXPECT_TRUE(find<QPushButton>(e, "S2-01-1")->isChecked());
  EXPECT_EQ(find<QLineEdit>(e, "S2-05-name")->text(), QStringLiteral("주차장"));
  EXPECT_EQ(find<QComboBox>(e, "S2-05-dwell")->currentText(), QStringLiteral("15초"));
  EXPECT_FALSE(find(e, "S2-06-alarm")->isEnabled());
  auto* order = find<QListWidget>(e, "S2-07");
  ASSERT_EQ(order->count(), 2);
  EXPECT_EQ(order->item(0)->text(), QStringLiteral("정문 감시"));
  EXPECT_EQ(find<QLabel>(e, "S2-08-version")->text(), QStringLiteral("서버 버전 0"));
  // AppBar 위치 — 캔버스 "관제센터 A › 그리드 편집"(두 번 열어도 한 번만 붙는다)
  EXPECT_EQ(crumb->text(), QStringLiteral("관제센터 A › 그리드 편집"));
  // 패널 머리 제목은 본문 13/600(캔버스 .ph) · "이 사용자 전체" 는 제목 바로 뒤(간격 8)
  for (const char* id : {"S2-01-head-title", "S2-05-title", "S2-06-title", "S2-07-head-title"}) {
    auto* t = find<QLabel>(e, id);
    ASSERT_NE(t, nullptr) << id;
    EXPECT_EQ(t->font().pixelSize(), 13) << id;
    EXPECT_EQ(t->font().weight(), QFont::DemiBold) << id;
  }
  QApplication::processEvents();
  auto* rot_title = find<QLabel>(e, "S2-06-title");
  auto* scope = find<QLabel>(e, "S2-06-scope");
  EXPECT_EQ(scope->parentWidget(), rot_title->parentWidget());
  EXPECT_EQ(scope->geometry().left() - rot_title->geometry().right() - 1, 8);

  // 바꾼 게 없으면 [취소] 는 바로 닫는다 — 위치도 되돌린다
  find<QPushButton>(e, "S2-08-cancel")->click();
  ASSERT_TRUE(test::waitFor([&] { return window.findChild<GridEditor*>() == nullptr; }));
  EXPECT_EQ(crumb->text(), QStringLiteral("관제센터 A"));
  // 없는 탭은 열지 않는다
  EXPECT_EQ(open(QStringLiteral("nope")), nullptr);
}

TEST_F(GridEditorScreenTest, EditWithButtonsKeysAndCancelConfirm) {
  install();
  GridEditor* e = open(a);
  ASSERT_NE(e, nullptr);
  const layout::Layout before = model.layout();

  // 3×3 프리셋 → 행 늘리기
  find<QPushButton>(e, "S2-01-3x3")->click();
  EXPECT_TRUE(find<QPushButton>(e, "S2-01-3x3")->isChecked());
  EXPECT_EQ(find<QLabel>(e, "S2-02-rows")->text(), QStringLiteral("3"));
  find<QPushButton>(e, "S2-02-cols-up")->click();
  EXPECT_EQ(find<QLabel>(e, "S2-02-cols")->text(), QStringLiteral("4"));
  EXPECT_FALSE(find<QPushButton>(e, "S2-01-3x3")->isChecked());
  EXPECT_EQ(find<QLabel>(e, "S2-08-dirty")->text(), QStringLiteral("바꾼 내용 2건 · 적용 전"));
  ASSERT_NE(e->lastToast(), nullptr);

  // 결정 G: 열려 있는 동안 그리드 편집 범위가 켜진다
  EXPECT_TRUE(registry.activeScopes().contains(actions::Scope::GridEdit));
  // 칸 둘을 골라 Ctrl+M
  EXPECT_FALSE(find(e, "S2-03-merge")->isEnabled());
  e->canvas()->toggle(0, 0);
  e->canvas()->toggle(1, 1);
  EXPECT_EQ(find<QLabel>(e, "S2-03-count")->text(), QStringLiteral("선택 2칸"));
  EXPECT_TRUE(find(e, "S2-03-merge")->isEnabled());
  e->setFocus();
  QTest::keyClick(e, Qt::Key_M, Qt::ControlModifier);
  EXPECT_EQ(find<QLabel>(e, "S2-08-summary")->text(), QStringLiteral("3×4 · 칸 9 · 병합 1"));
  EXPECT_EQ(e->canvas()->cellWidget(0, 0)->property("span").toString(), QStringLiteral("2x2"));
  EXPECT_EQ(e->canvas()->cellWidget(0, 0)->property("camera").toString(), QStringLiteral("cam1"));
  EXPECT_EQ(e->canvas()->selectedCount(), 0);

  // 병합 해제(Ctrl+Shift+M) 후 Ctrl+Z 로 되돌린다 — 주 창의 Ctrl+Z 동작은 불리지 않는다
  e->canvas()->toggle(1, 1);
  EXPECT_TRUE(find(e, "S2-04")->isEnabled());
  QTest::keyClick(e, Qt::Key_M, Qt::ControlModifier | Qt::ShiftModifier);
  EXPECT_EQ(find<QLabel>(e, "S2-08-summary")->text(), QStringLiteral("3×4 · 칸 12 · 병합 0"));
  QTest::keyClick(e, Qt::Key_Z, Qt::ControlModifier);
  EXPECT_EQ(find<QLabel>(e, "S2-08-summary")->text(), QStringLiteral("3×4 · 칸 9 · 병합 1"));
  EXPECT_EQ(live_undos, 0);
  EXPECT_EQ(e->draft().changes(), 3);

  // 탭 설정 · 순환 규칙 · 순서
  auto* name = find<QLineEdit>(e, "S2-05-name");
  name->setText(QStringLiteral("정문"));
  emit name->editingFinished();
  EXPECT_EQ(find<QLabel>(e, "S2-08-tab")->text(), QStringLiteral("탭 · 정문"));
  find<QCheckBox>(e, "S2-05-rotation")->click();
  find<QCheckBox>(e, "S2-06-windows")->click();
  auto* dwell = find<QComboBox>(e, "S2-05-dwell");
  dwell->setCurrentIndex(2);
  emit dwell->activated(2);
  auto* order = find<QListWidget>(e, "S2-07");
  EXPECT_EQ(order->item(0)->data(Qt::UserRole + 1).toString(), QStringLiteral("제외"));
  order->model()->moveRow(QModelIndex(), 1, QModelIndex(), 0);
  EXPECT_EQ(order->item(0)->text(), QStringLiteral("주차장"));
  EXPECT_EQ(e->draft().changes(), 8);
  EXPECT_EQ(model.layout(), before);  // 적용 전에는 모델이 그대로

  // Esc → 확인 줄 → [계속 편집] → 다시 Esc → [버리고 닫기]
  e->setFocus();
  QTest::keyClick(e, Qt::Key_Escape);
  auto* confirm = find(e, "S2-08-confirm");
  ASSERT_TRUE(confirm->isVisible());
  EXPECT_EQ(confirm->findChild<QLabel*>()->text(), QStringLiteral("바꾼 내용 8건을 버릴까요?"));
  find<QPushButton>(e, "S2-08-keep")->click();
  EXPECT_FALSE(confirm->isVisible());
  QTest::keyClick(e, Qt::Key_Escape);
  ASSERT_TRUE(confirm->isVisible());
  find<QPushButton>(e, "S2-08-discard")->click();
  ASSERT_TRUE(test::waitFor([&] { return window.findChild<GridEditor*>() == nullptr; }));
  EXPECT_EQ(model.layout(), before);
}

TEST_F(GridEditorScreenTest, ApplyWithoutSyncWritesModelAndCloses) {
  install();
  GridEditor* e = open(a);
  ASSERT_NE(e, nullptr);
  e->applyPreset(QStringLiteral("1"));
  EXPECT_TRUE(find(e, "S2-08-hidden")->isVisible());
  EXPECT_EQ(find<QLabel>(e, "S2-08-hidden-text")->text(), QStringLiteral("숨김 3대"));
  EXPECT_EQ(find(e, "S2-08-hidden-icon")->property("icon").toString(), QStringLiteral("warning-fill"));  // 캔버스 ⚠
  QSignalSpy closed(e, &GridEditor::closed);
  e->setFocus();
  QTest::keyClick(e, Qt::Key_Return, Qt::ControlModifier);
  ASSERT_EQ(closed.size(), 1);
  EXPECT_TRUE(closed[0][0].toBool());
  const layout::Tab* t = model.tab(a);
  EXPECT_EQ(t->grid.cells.size(), 1u);
  EXPECT_EQ(t->grid.cells[0].camera, std::optional<std::string>("cam1"));
  EXPECT_EQ(t->hidden, (std::vector<std::string>{"cam2", "cam3", "cam4"}));  // 탭 hidden(PRD R11) — 옛: extra["hidden"]
}

TEST_F(GridEditorScreenTest, ApplySavesThroughSyncOrKeepsEditingWithRetry) {
  FakeRemote remote;
  remote.is_online = false;  // 연결이 끊겨 있으면 정해진 시간 뒤 실패 줄 · 편집 화면 유지
  layout::LayoutSync sync(&model, &remote, QDir(test::tempDataDir()).filePath(QStringLiteral("layout.json")));
  sync.setDebounceMs(60000);  // 적용이 flush 로 바로 올린다
  sync.start();
  install(&sync);
  GridEditor* e = open(a);
  ASSERT_NE(e, nullptr);
  e->setSaveTimeoutMs(100);
  e->resizeGrid(1, 2);
  find<QPushButton>(e, "S2-08-apply")->click();
  EXPECT_EQ(e->saveState(), GridEditor::SaveState::Saving);
  EXPECT_FALSE(find(e, "S2-08-apply")->isEnabled());
  ASSERT_TRUE(test::waitFor([&] { return e->saveState() == GridEditor::SaveState::Failed; }));
  EXPECT_TRUE(find(e, "S2-08-error")->isVisible());
  EXPECT_TRUE(find(e, "S2-08-apply")->isEnabled());
  EXPECT_EQ(e->draft().changes(), 1);  // 편집 내용 그대로
  EXPECT_EQ(model.tab(a)->grid.cols, 2);
  EXPECT_EQ(remote.puts, 0);

  // [다시 시도] — 아직 끊겨 있으면 다시 실패
  find<QPushButton>(e, "S2-08-retry")->click();
  EXPECT_EQ(e->saveState(), GridEditor::SaveState::Saving);
  ASSERT_TRUE(test::waitFor([&] { return e->saveState() == GridEditor::SaveState::Failed; }));

  // 연결이 돌아오면 LayoutSync 가 올리고, 저장되면 닫힌다
  QPointer<GridEditor> alive(e);
  remote.setOnline(true);
  ASSERT_TRUE(test::waitFor([&] { return alive.isNull(); }));
  EXPECT_EQ(remote.puts, 1);
  EXPECT_EQ(model.layout().version, 1);
  EXPECT_EQ(remote.server["live"]["tabs"][0]["grid"]["cols"], 2);

  // 정상: 적용 → 저장 → 닫힘, 다음에 열면 서버 버전과 저장 시각이 보인다(✓ 저장됨 기호 · 설계 문서 S2-08 "서버 버전 n · 시각 저장")
  e = open(a);
  ASSERT_NE(e, nullptr);
  const QString version_text = find<QLabel>(e, "S2-08-version")->text();
  EXPECT_TRUE(QRegularExpression(QStringLiteral("^서버 버전 1 · \\d\\d:\\d\\d 저장$")).match(version_text).hasMatch())
      << version_text.toStdString();
  EXPECT_EQ(find(e, "S2-08-version-icon")->property("icon").toString(), QStringLiteral("check"));
  find<QCheckBox>(e, "S2-06-event")->click();
  alive = e;
  find<QPushButton>(e, "S2-08-apply")->click();
  ASSERT_TRUE(test::waitFor([&] { return alive.isNull(); }));
  EXPECT_EQ(model.layout().version, 2);
  EXPECT_FALSE(model.layout().pause_on_event);
  EXPECT_FALSE(sync.dirty());
}

// 캔버스 DCLogic 핸들러별 상태 전환 — undo(sel=[] · toast='') · closeToast · askCancel/keepEditing · 상태 기호 · ? 제목
TEST_F(GridEditorScreenTest, HandlersMatchCanvasLogic) {
  install();
  GridEditor* e = open(a);
  ASSERT_NE(e, nullptr);
  // 처음: 되돌리기 비활성 · 바뀐 내용 없음 · 서버 버전 ✓
  EXPECT_FALSE(find(e, "S2-08-undo")->isEnabled());
  EXPECT_EQ(find(e, "S2-08-version-icon")->property("icon").toString(), QStringLiteral("check"));
  // rowsUp → 토스트 "행 3 · 열 2" · 바꾼 내용 1건 · 선택 비움(캔버스 commit sel = [])
  e->canvas()->toggle(0, 0);
  find<QPushButton>(e, "S2-02-rows-up")->click();
  ASSERT_NE(e->lastToast(), nullptr);
  EXPECT_EQ(e->lastToast()->text(), QStringLiteral("행 3 · 열 2"));
  EXPECT_EQ(e->canvas()->selectedCount(), 0);
  EXPECT_EQ(find<QLabel>(e, "S2-08-dirty")->text(), QStringLiteral("바꾼 내용 1건 · 적용 전"));
  EXPECT_TRUE(find(e, "S2-08-undo")->isEnabled());
  // 칸 선택 후 이름만 바꿔도(그리드는 그대로) 되돌리기는 선택을 비운다
  e->canvas()->toggle(0, 0);
  auto* name = find<QLineEdit>(e, "S2-05-name");
  name->setText(QStringLiteral("정문"));
  emit name->editingFinished();
  EXPECT_EQ(e->canvas()->selectedCount(), 1);
  find<QToolButton>(e, "S2-08-undo")->click();
  EXPECT_EQ(e->canvas()->selectedCount(), 0);
  EXPECT_EQ(e->lastToast(), nullptr);  // toast = ''
  EXPECT_EQ(find<QLabel>(e, "S2-08-tab")->text(), QStringLiteral("탭 · 정문 감시"));
  // 토스트의 [되돌리기] = undo — 열 3 → 2
  find<QPushButton>(e, "S2-02-cols-up")->click();
  ASSERT_NE(e->lastToast(), nullptr);
  EXPECT_EQ(e->lastToast()->text(), QStringLiteral("행 3 · 열 3"));
  find<QPushButton>(e, "S2-toast-undo")->click();
  EXPECT_EQ(find<QLabel>(e, "S2-02-cols")->text(), QStringLiteral("2"));
  EXPECT_EQ(e->draft().changes(), 1);
  EXPECT_EQ(e->lastToast(), nullptr);

  // closeToast — ✕ 는 알림만 닫는다(toast = ''), 바꾼 내용은 그대로
  find<QPushButton>(e, "S2-02-cols-up")->click();
  ASSERT_NE(e->lastToast(), nullptr);
  find<QToolButton>(e, "S2-toast-close")->click();
  EXPECT_EQ(e->lastToast(), nullptr);
  EXPECT_FALSE(find(e, "S2-toast")->isVisible());
  EXPECT_EQ(find<QLabel>(e, "S2-02-cols")->text(), QStringLiteral("3"));
  EXPECT_EQ(e->draft().changes(), 2);
  e->setFocus();
  QTest::keyClick(e, Qt::Key_Z, Qt::ControlModifier);  // Ctrl+Z 는 알림이 닫혀도 된다
  EXPECT_EQ(find<QLabel>(e, "S2-02-cols")->text(), QStringLiteral("2"));

  // pick — 프리셋 토스트 · 선택 비움. 이미 켜진 프리셋을 다시 누르면(캔버스 if (!active)) 아무것도 바뀌지 않는다
  e->canvas()->toggle(0, 0);
  find<QPushButton>(e, "S2-01-3x3")->click();
  ASSERT_NE(e->lastToast(), nullptr);
  EXPECT_EQ(e->lastToast()->text(), QStringLiteral("프리셋 3×3 적용함"));
  EXPECT_EQ(e->canvas()->selectedCount(), 0);
  const int after_pick = e->draft().changes();
  e->lastToast()->close();
  find<QPushButton>(e, "S2-01-3x3")->click();
  EXPECT_EQ(e->draft().changes(), after_pick);
  EXPECT_EQ(e->lastToast(), nullptr);
  EXPECT_TRUE(find<QPushButton>(e, "S2-01-3x3")->isChecked());

  // merge → "1×2 로 병합함" · unmerge → "병합 1개 해제함"
  e->canvas()->toggle(0, 0);
  e->canvas()->toggle(0, 1);
  find<QPushButton>(e, "S2-03-merge")->click();
  ASSERT_NE(e->lastToast(), nullptr);
  EXPECT_EQ(e->lastToast()->text(), QStringLiteral("1×2 로 병합함"));
  e->canvas()->toggle(0, 0);
  find<QPushButton>(e, "S2-04")->click();
  ASSERT_NE(e->lastToast(), nullptr);
  EXPECT_EQ(e->lastToast()->text(), QStringLiteral("병합 1개 해제함"));
  EXPECT_EQ(e->canvas()->selectedCount(), 0);
  // 줄여서 범위 밖 병합이 풀리면 토스트에 붙는다
  find<QPushButton>(e, "S2-01-1+5")->click();  // 3×3 · 왼쪽 위 2×2
  find<QPushButton>(e, "S2-02-rows-down")->click();
  find<QPushButton>(e, "S2-02-rows-down")->click();
  ASSERT_NE(e->lastToast(), nullptr);
  EXPECT_EQ(e->lastToast()->text(), QStringLiteral("행 1 · 열 3 · 병합 1개 풀림"));
  while (e->draft().changes() > 1) e->undo();
  EXPECT_EQ(find<QLabel>(e, "S2-02-cols")->text(), QStringLiteral("2"));
  EXPECT_EQ(e->draft().changes(), 1);
  // 선택 2칸 → 병합 버튼이 주 버튼 · 선택 해제
  e->canvas()->toggle(0, 0);
  e->canvas()->toggle(0, 1);
  EXPECT_EQ(find(e, "S2-03-merge")->property("kind").toString(), QStringLiteral("primary"));
  find<QPushButton>(e, "S2-04-clear")->click();
  EXPECT_EQ(e->canvas()->selectedCount(), 0);
  EXPECT_FALSE(find(e, "S2-03-merge")->isEnabled());
  // clearSel 은 0칸이어도 누를 수 있다(캔버스 "b g" — aria-disabled 없음) · 아무것도 바뀌지 않는다
  EXPECT_TRUE(find(e, "S2-04-clear")->isEnabled());
  const int before_clear = e->draft().changes();
  find<QPushButton>(e, "S2-04-clear")->click();
  EXPECT_EQ(e->draft().changes(), before_clear);
  EXPECT_EQ(e->canvas()->selectedCount(), 0);
  // askCancel → 확인 줄(⚠ 기호 + 글자) → keepEditing
  find<QPushButton>(e, "S2-08-cancel")->click();
  ASSERT_TRUE(find(e, "S2-08-confirm")->isVisible());
  EXPECT_EQ(find(e, "S2-08-confirm-icon")->property("icon").toString(), QStringLiteral("warning-fill"));
  EXPECT_EQ(find<QLabel>(e, "S2-08-confirm-text")->text(), QStringLiteral("바꾼 내용 1건을 버릴까요?"));
  find<QPushButton>(e, "S2-08-keep")->click();
  EXPECT_FALSE(find(e, "S2-08-confirm")->isVisible());

  // 확인 줄이 떠 있는 동안: toggle · clearSel · 켜진 프리셋 다시 누르기는 confirm 을 건드리지 않는다
  find<QPushButton>(e, "S2-02-rows-up")->click();  // 2건
  find<QPushButton>(e, "S2-08-cancel")->click();
  ASSERT_TRUE(find(e, "S2-08-confirm")->isVisible());
  e->canvas()->toggle(0, 0);
  find<QPushButton>(e, "S2-04-clear")->click();
  EXPECT_TRUE(find(e, "S2-08-confirm")->isVisible());
  // 끝(행 8)에 닿지 않은 같은 크기 요청 · 켜진 프리셋은 no-op
  e->resizeGrid(e->draft().grid().rows, e->draft().grid().cols);
  EXPECT_TRUE(find(e, "S2-08-confirm")->isVisible());
  // undo — 캔버스는 confirm 을 그대로 두고 건수만 줄인다(2 → 1)
  find<QToolButton>(e, "S2-08-undo")->click();
  ASSERT_TRUE(find(e, "S2-08-confirm")->isVisible());
  EXPECT_EQ(find<QLabel>(e, "S2-08-confirm-text")->text(), QStringLiteral("바꾼 내용 1건을 버릴까요?"));
  // commit(이 경우 rowsUp) 은 confirm = false
  find<QPushButton>(e, "S2-02-rows-up")->click();
  EXPECT_FALSE(find(e, "S2-08-confirm")->isVisible());
  // 다시 묻고 → 되돌려 바꾼 게 하나도 없어지면 물을 것이 없어 닫힌다
  find<QPushButton>(e, "S2-08-cancel")->click();
  ASSERT_TRUE(find(e, "S2-08-confirm")->isVisible());
  e->undo();
  e->undo();
  EXPECT_EQ(e->draft().changes(), 0);
  EXPECT_FALSE(find(e, "S2-08-confirm")->isVisible());
  // 켜진 프리셋을 다시 눌러도 확인 줄은 그대로(캔버스 pick: if (!active))
  find<QPushButton>(e, "S2-02-rows-up")->click();
  find<QPushButton>(e, "S2-08-cancel")->click();
  ASSERT_TRUE(find(e, "S2-08-confirm")->isVisible());
  const QString shape = find<QLabel>(e, "S2-08-summary")->text();
  find<QPushButton>(e, "S2-01-1")->click();  // 다른 모양 — commit, confirm 닫힘
  EXPECT_FALSE(find(e, "S2-08-confirm")->isVisible());
  find<QPushButton>(e, "S2-08-cancel")->click();
  ASSERT_TRUE(find(e, "S2-08-confirm")->isVisible());
  find<QPushButton>(e, "S2-01-1")->click();  // 이미 켜진 모양 — no-op
  EXPECT_TRUE(find(e, "S2-08-confirm")->isVisible());
  EXPECT_TRUE(find<QPushButton>(e, "S2-01-1")->isChecked());
  EXPECT_NE(find<QLabel>(e, "S2-08-summary")->text(), shape);
}

TEST_F(GridEditorScreenTest, HelpTitlesCarryElementIds) {
  install();
  GridEditor* e = open(a);
  ASSERT_NE(e, nullptr);
  QStringList titles;
  for (auto* h : e->findChildren<ui::HelpButton*>()) titles << h->toolTip();
  for (const char* t : {"S2 그리드 편집 · S2-08 머리 · 저장", "S2-01 프리셋", "S2-02 행 · 열", "S2-03 칸 선택 · 병합", "S2-05 탭 설정",
                        "S2-06 순환 규칙", "S2-07 순환 순서"})
    EXPECT_TRUE(titles.contains(QString::fromUtf8(t))) << t;
}

// 화면 상태 '서버 전환 중'(공통 규칙 "변경 잠김 · 전환 뒤 다시 보냄") — 실제 SessionManager 를 가짜 서버로 Reconnecting 에
// 보낸다: 띠(⟳ + 글자) · 편집 컨트롤 잠김(작업본 유지) · [적용] 은 받아 두었다가 전환이 끝난 뒤 보낸다(그동안 저장 제한 시간을 재지 않는다)
TEST_F(GridEditorScreenTest, ServerSwitchingLocksEditsAndDefersSaveUntilSwitchEnds) {
  test::FakeHttpServer http;
  ASSERT_TRUE(http.listen(0));
  net::SessionManager session;
  ASSERT_TRUE(test::loginSession(http, session, {}));
  FakeRemote remote;
  remote.server = layout::toJson(model.layout());  // 처음 받아 오는 판 = 지금 모델(탭이 그대로 남게)
  layout::LayoutSync sync(&model, &remote, QDir(test::tempDataDir()).filePath(QStringLiteral("layout.json")));
  sync.setDebounceMs(60000);
  sync.start();
  ASSERT_TRUE(test::waitFor([&] { return model.tab(a) != nullptr && !sync.dirty(); }));
  install(&sync, &session);
  GridEditor* e = open(a);
  ASSERT_NE(e, nullptr);
  e->setSaveTimeoutMs(100);
  EXPECT_FALSE(find(e, "S2-08-switching")->isVisible());
  e->resizeGrid(1, 2);  // 전환 전에 고친 것은 작업본에 남는다
  ASSERT_EQ(e->draft().changes(), 1);

  ASSERT_TRUE(test::startSwitching(http, session));
  ASSERT_TRUE(test::waitUntil([&] { return e->serverSwitching(); }, 10000));
  EXPECT_TRUE(find(e, "S2-08-switching")->isVisible());
  EXPECT_EQ(find(e, "S2-08-switching-icon")->property("icon").toString(), QStringLiteral("arrows-clockwise"));
  EXPECT_EQ(find<QLabel>(e, "S2-08-switching-text")->text(), QStringLiteral("서버 전환 중 · 편집 잠김 · 전환이 끝나면 다시 고칠 수 있습니다"));
  // 변경 잠김 — 프리셋 · 행열 · 칸 · 탭 설정 · 규칙 · 순서 · 되돌리기는 꺼지고, 함수로 불러도 바뀌지 않는다
  for (const char* id : {"S2-01", "S2-02", "S2-03", "S2-04-clear", "S2-05-name", "S2-05-rotation", "S2-05-dwell", "S2-06-event", "S2-07",
                         "S2-08-undo"})
    EXPECT_FALSE(find(e, id)->isEnabled()) << id;
  EXPECT_TRUE(find(e, "S2-08-apply")->isEnabled());
  EXPECT_TRUE(find(e, "S2-08-cancel")->isEnabled());
  EXPECT_EQ(find<QLabel>(e, "S2-08-dirty")->text(), QStringLiteral("편집 잠김 · 바꾼 내용 1건"));
  e->resizeGrid(1, 3);
  e->undo();
  EXPECT_EQ(e->draft().changes(), 1);
  EXPECT_EQ(e->draft().grid().cols, 2);

  const int puts_before = remote.puts;
  find<QPushButton>(e, "S2-08-apply")->click();
  EXPECT_EQ(e->saveState(), GridEditor::SaveState::Saving);
  EXPECT_FALSE(e->saveTimerRunning());
  EXPECT_EQ(find<QLabel>(e, "S2-08-dirty")->text(), QStringLiteral("전환 뒤 보냄"));
  EXPECT_EQ(find<QLabel>(e, "S2-08-switching-text")->text(), QStringLiteral("서버 전환 중 · 적용한 내용은 전환이 끝나면 보냅니다"));
  EXPECT_FALSE(find(e, "S2-08-cancel")->isEnabled());
  EXPECT_EQ(remote.puts, puts_before);
  // 전환이 끝나면(SessionManager Online) 바로 보내고, 저장되면 닫힌다
  QPointer<GridEditor> alive(e);
  ASSERT_TRUE(test::finishSwitching(http, session));
  ASSERT_TRUE(test::waitUntil([&] { return alive.isNull(); }, 10000));
  EXPECT_EQ(remote.puts, puts_before + 1);
  EXPECT_EQ(remote.server["live"]["tabs"][0]["grid"]["cols"], 2);
}

// 화면 상태 '불러오는 중' · '오류'(카메라 이름 GET /api/v1/cameras) — 받는 동안 칸 이름 자리에 회색 자리 표시,
// 실패하면 원인 + [다시 시도] 줄(편집은 계속 · 칸에는 id), 다시 시도가 성공하면 줄이 닫히고 이름이 보인다
TEST_F(GridEditorScreenTest, CameraNamesLoadingAndErrorWithRetry) {
  test::FakeHttpServer http;
  ASSERT_TRUE(http.listen(0));
  bool fail = true;
  http.route("GET", QStringLiteral("/api/v1/cameras"), [&fail](const test::FakeHttpServer::Request&) {
    if (fail) return test::FakeHttpServer::Response::error(500, QStringLiteral("internal"), QStringLiteral("카메라 목록 오류"));
    return test::FakeHttpServer::Response::json(200, json::array({{{"id", "cam1"}, {"name", "정문 PTZ-01"}}}));
  });
  net::RestClient rest;
  rest.setBaseUrl(http.url());
  install(nullptr, nullptr, &rest);
  GridEditor* e = open(a);
  ASSERT_NE(e, nullptr);
  GridCell* c00 = e->canvas()->cellWidget(0, 0);
  ASSERT_NE(c00, nullptr);
  EXPECT_TRUE(e->canvas()->namesPending());
  EXPECT_TRUE(c00->pending());
  EXPECT_EQ(c00->accessibleName(), QStringLiteral("1행 1열 칸 · 이름 불러오는 중"));

  ASSERT_TRUE(test::waitUntil([&] { return find(e, "S2-03-names-error")->isVisible(); }, 10000));
  EXPECT_FALSE(e->canvas()->namesPending());
  EXPECT_EQ(find<QLabel>(e, "S2-03-names-error-text")->text(),
            QStringLiteral("카메라 이름을 받지 못함 · 카메라 목록 오류 · 칸에는 카메라 id 를 보입니다"));
  EXPECT_EQ(find(e, "S2-03-names-error-icon")->property("icon").toString(), QStringLiteral("x-circle-fill"));
  EXPECT_EQ(c00->accessibleName(), QStringLiteral("1행 1열 칸 · cam1"));
  EXPECT_TRUE(find(e, "S2-01")->isEnabled());  // 편집은 계속

  fail = false;
  find<QPushButton>(e, "S2-03-names-retry")->click();
  EXPECT_FALSE(find(e, "S2-03-names-error")->isVisible());
  EXPECT_TRUE(e->canvas()->namesPending());
  ASSERT_TRUE(test::waitUntil([&] { return !e->canvas()->namesPending(); }, 10000));
  EXPECT_FALSE(find(e, "S2-03-names-error")->isVisible());
  EXPECT_EQ(c00->accessibleName(), QStringLiteral("1행 1열 칸 · 정문 PTZ-01"));
  EXPECT_EQ(http.requests("GET", QStringLiteral("/api/v1/cameras")).size(), 2);
}

// 화면 상태 '저장 실패' — ✕ 기호 + 글자 · 편집 유지 · [다시 시도] · [버리기](한 번 더 묻고 적용 전 판으로 되돌림)
TEST_F(GridEditorScreenTest, SaveFailureDropAsksAndRevertsModel) {
  FakeRemote remote;
  remote.is_online = false;
  layout::LayoutSync sync(&model, &remote, QDir(test::tempDataDir()).filePath(QStringLiteral("layout.json")));
  sync.setDebounceMs(60000);
  sync.start();
  install(&sync);
  GridEditor* e = open(a);
  ASSERT_NE(e, nullptr);
  e->setSaveTimeoutMs(100);
  const layout::Grid original = model.tab(a)->grid;
  e->applyPreset(QStringLiteral("1"));
  find<QPushButton>(e, "S2-08-apply")->click();
  ASSERT_TRUE(test::waitFor([&] { return e->saveState() == GridEditor::SaveState::Failed; }));
  EXPECT_EQ(find(e, "S2-08-error-icon")->property("icon").toString(), QStringLiteral("x-circle-fill"));
  EXPECT_EQ(find<QLabel>(e, "S2-08-error-text")->text(), QStringLiteral("저장 실패 · 바꾼 내용 1건 유지 · 연결되면 다시 올립니다"));
  EXPECT_EQ(find(e, "S2-08-version-icon")->property("icon").toString(), QStringLiteral("x-circle-fill"));
  EXPECT_EQ(model.tab(a)->grid.cells.size(), 1u);  // 모델에는 들어가 있다(연결되면 LayoutSync 가 올린다)
  // [버리기] → 확인 줄 → [버리고 닫기] → 적용 전 판
  find<QPushButton>(e, "S2-08-drop")->click();
  ASSERT_TRUE(find(e, "S2-08-confirm")->isVisible());
  QSignalSpy closed(e, &GridEditor::closed);
  find<QPushButton>(e, "S2-08-discard")->click();
  ASSERT_EQ(closed.size(), 1);
  EXPECT_FALSE(closed[0][0].toBool());
  EXPECT_EQ(model.tab(a)->grid, original);
}
// 되돌리기 알림 10초(캔버스 commit 의 setTimeout 10000) — 새 작업이 오면 같은 자리 글을 바꾸고 다시 10초(toastSeq),
// 마우스가 올라가 있으면 시간이 멈추고 나가면 남은 시간부터 다시 잰다. 닫혀도 바꾼 내용은 그대로.
TEST_F(GridEditorScreenTest, UndoNoteClosesAfterTenSecondsRestartsAndPausesOnHover) {
  install();
  GridEditor* e = open(a);
  ASSERT_NE(e, nullptr);
  find<QPushButton>(e, "S2-02-rows-up")->click();
  UndoNote* note = e->lastToast();
  ASSERT_NE(note, nullptr);
  EXPECT_EQ(UndoNote::kUndoMs, 10000);
  EXPECT_EQ(note->duration(), UndoNote::kUndoMs);
  EXPECT_TRUE(note->counting());
  EXPECT_GT(note->remainingMs(), UndoNote::kUndoMs - 1000);
  // 시간이 조금 흐른 뒤 새 작업 → 같은 알림의 글이 바뀌고 다시 10초
  ASSERT_TRUE(test::waitUntil([&] { return note->remainingMs() < UndoNote::kUndoMs - 400; }, 10000));
  find<QPushButton>(e, "S2-02-cols-up")->click();
  EXPECT_EQ(e->lastToast(), note);
  EXPECT_EQ(note->text(), QStringLiteral("행 3 · 열 3"));
  EXPECT_GT(note->remainingMs(), UndoNote::kUndoMs - 300);

  // 짧은 시간으로 — 마우스가 올라가면 멈추고(닫히지 않음), 나가면 다시 재서 닫힌다
  note->setDuration(300);
  find<QPushButton>(e, "S2-02-cols-down")->click();
  ASSERT_TRUE(note->shown());
  EXPECT_TRUE(note->counting());
  QEnterEvent enter(QPointF(5, 5), QPointF(5, 5), note->mapToGlobal(QPointF(5, 5)));
  QApplication::sendEvent(note, &enter);
  EXPECT_FALSE(note->counting());
  const int left = note->remainingMs();
  EXPECT_GT(left, 0);
  EXPECT_LE(left, 300);
  QApplication::processEvents();
  EXPECT_TRUE(note->shown());
  EXPECT_EQ(note->remainingMs(), left);  // 멈춘 동안 줄지 않는다
  QEvent leave(QEvent::Leave);
  QApplication::sendEvent(note, &leave);
  EXPECT_TRUE(note->counting());
  ASSERT_TRUE(test::waitUntil([&] { return !note->shown(); }, 10000));
  EXPECT_EQ(e->lastToast(), nullptr);
  EXPECT_EQ(e->draft().changes(), 3);
  EXPECT_EQ(find<QLabel>(e, "S2-02-cols")->text(), QStringLiteral("2"));
}

// S2-08 "다른 PC 에서 먼저 바꿔 탭 단위로 합쳤다" — 적용한 PUT 이 409(다른 PC 가 먼저 올림)를 받으면 LayoutSync 가 탭 단위로
// 합쳐(conflictMerged) 다시 올리고, 저장되면 편집 화면이 닫히며 합친 알림을 띄운다. 두 PC 의 바꾼 내용이 모두 남는다.
TEST_F(GridEditorScreenTest, ConflictOnApplyMergesTabsAndShowsMergedToast) {
  FakeRemote remote;
  remote.server = layout::toJson(model.layout());
  layout::LayoutSync sync(&model, &remote, QDir(test::tempDataDir()).filePath(QStringLiteral("layout.json")));
  sync.setDebounceMs(60000);
  sync.start();
  ASSERT_TRUE(test::waitUntil([&] { return model.tab(a) != nullptr && !sync.dirty(); }, 10000));
  install(&sync);
  GridEditor* e = open(a);
  ASSERT_NE(e, nullptr);
  e->resizeGrid(1, 2);
  // 그 사이 다른 PC 가 "주차장" 탭 이름을 바꿔 먼저 올렸다
  remote.check_if_match = true;
  json other = remote.server;
  for (json& t : other["live"]["tabs"])
    if (t.value("name", std::string()) == "주차장") t["name"] = "주차장 B";
  other["version"] = remote.server.value("version", int64_t{0}) + 1;
  remote.server = other;

  QSignalSpy merged(&sync, &layout::LayoutSync::conflictMerged);
  QPointer<GridEditor> alive(e);
  find<QPushButton>(e, "S2-08-apply")->click();
  ASSERT_TRUE(test::waitUntil([&] { return alive.isNull(); }, 10000));
  EXPECT_EQ(merged.size(), 1);
  EXPECT_EQ(remote.conflicts, 1);
  // 두 PC 의 바꾼 내용이 모두 남는다
  EXPECT_EQ(model.tab(a)->grid.cols, 2);
  EXPECT_EQ(qs(model.tab(b)->name), QStringLiteral("주차장 B"));
  EXPECT_EQ(model.layout().version, remote.server.value("version", int64_t{0}));
  QStringList texts;
  for (auto* t : window.findChildren<ui::kit::Toast*>())
    for (auto* l : t->findChildren<QLabel*>()) texts << l->text();
  EXPECT_TRUE(texts.contains(QStringLiteral("다른 PC 에서 먼저 바꿔 탭 단위로 합쳤다 · 서버 버전 %1").arg(model.layout().version)))
      << texts.join(QStringLiteral(" | ")).toStdString();

  // 다음 적용은 충돌 없이 — 보통 알림
  e = open(a);
  ASSERT_NE(e, nullptr);
  e->resizeGrid(1, 1);
  alive = e;
  find<QPushButton>(e, "S2-08-apply")->click();
  ASSERT_TRUE(test::waitUntil([&] { return alive.isNull(); }, 10000));
  texts.clear();
  for (auto* t : window.findChildren<ui::kit::Toast*>())
    for (auto* l : t->findChildren<QLabel*>()) texts << l->text();
  EXPECT_TRUE(texts.contains(QStringLiteral("그리드 편집 적용함 · 서버 버전 %1").arg(model.layout().version)))
      << texts.join(QStringLiteral(" | ")).toStdString();
}

// 편집 화면 안에서 칸을 마우스로 누르기 · 끌기(c.toggle) — 선택 n칸 · 병합(2칸 이상이면 주 버튼) · 병합 해제 · 선택 해제가
// 따라 바뀌고, 칸 누르기는 취소 확인 줄을 건드리지 않는다(캔버스 toggle 은 sel 만 바꾼다).
TEST_F(GridEditorScreenTest, MouseSelectionInsideEditorDrivesMergeButtonsAndKeepsConfirm) {
  install();
  GridEditor* e = open(a);
  ASSERT_NE(e, nullptr);
  QApplication::processEvents();
  auto* merge = find<QPushButton>(e, "S2-03-merge");
  auto* unmerge = find<QPushButton>(e, "S2-04");
  auto* count = find<QLabel>(e, "S2-03-count");
  const auto click = [e](int r, int c) {
    GridCell* cell = e->canvas()->cellWidget(r, c);
    ASSERT_NE(cell, nullptr);
    QTest::mouseClick(cell, Qt::LeftButton, {}, cell->rect().center());
  };
  click(0, 0);
  EXPECT_EQ(count->text(), QStringLiteral("선택 1칸"));
  EXPECT_FALSE(merge->isEnabled());
  EXPECT_TRUE(merge->property("kind").toString().isEmpty());
  click(0, 1);
  EXPECT_EQ(count->text(), QStringLiteral("선택 2칸"));
  EXPECT_TRUE(merge->isEnabled());
  EXPECT_EQ(merge->property("kind").toString(), QStringLiteral("primary"));
  EXPECT_FALSE(unmerge->isEnabled());
  merge->click();
  EXPECT_EQ(find<QLabel>(e, "S2-08-summary")->text(), QStringLiteral("2×2 · 칸 3 · 병합 1"));
  EXPECT_EQ(count->text(), QStringLiteral("선택 0칸"));
  ASSERT_NE(e->lastToast(), nullptr);
  EXPECT_TRUE(e->lastToast()->text().startsWith(QStringLiteral("1×2 로 병합함")));

  // 확인 줄이 뜬 채 칸을 누르고 끌어도 확인 줄은 그대로
  find<QPushButton>(e, "S2-08-cancel")->click();
  ASSERT_TRUE(find(e, "S2-08-confirm")->isVisible());
  QApplication::processEvents();
  GridCell* c10 = e->canvas()->cellWidget(1, 0);
  GridCell* c11 = e->canvas()->cellWidget(1, 1);
  ASSERT_NE(c10, nullptr);
  ASSERT_NE(c11, nullptr);
  QTest::mousePress(c10, Qt::LeftButton, {}, c10->rect().center());
  QTest::mouseMove(c10, c10->mapFromGlobal(c11->mapToGlobal(c11->rect().center())));
  QTest::mouseRelease(c11, Qt::LeftButton, {}, c11->rect().center());
  EXPECT_EQ(count->text(), QStringLiteral("선택 2칸"));
  EXPECT_TRUE(merge->isEnabled());
  EXPECT_TRUE(find(e, "S2-08-confirm")->isVisible());
  EXPECT_EQ(find<QLabel>(e, "S2-08-confirm-text")->text(), QStringLiteral("바꾼 내용 1건을 버릴까요?"));
  // 선택 해제 → 0칸(확인 줄 그대로)
  find<QPushButton>(e, "S2-04-clear")->click();
  EXPECT_EQ(count->text(), QStringLiteral("선택 0칸"));
  EXPECT_TRUE(find(e, "S2-08-confirm")->isVisible());

  // 병합 칸 하나만 누르면 그 칸의 자리 2개가 들어간다 — 병합 해제는 켜지고, 같은 칸으로 다시 병합할 것은 없어 병합은 꺼진다
  // (캔버스는 sel ≥ 2 면 켜고 같은 모양으로 기록을 남긴다 — 대조 기록 4절)
  click(0, 0);
  EXPECT_EQ(count->text(), QStringLiteral("선택 2칸"));
  EXPECT_TRUE(unmerge->isEnabled());
  EXPECT_FALSE(merge->isEnabled());
  unmerge->click();
  EXPECT_EQ(find<QLabel>(e, "S2-08-summary")->text(), QStringLiteral("2×2 · 칸 4 · 병합 0"));
  EXPECT_FALSE(find(e, "S2-08-confirm")->isVisible());  // commit 은 confirm = false
}
