// 그리드 편집(S2) 시험 — 작업본(프리셋 · 행열 · 병합 규칙 · 숨김 · 되돌리기 · 탭 설정 · 순서 · 모델에 덮어쓰기)
// · 칸 선택(누르기 · 끌기) · 화면(의도로 열기 · 머리 · 키 · 취소 확인 · 적용 → LayoutSync 저장 · 실패 시 다시 시도).
#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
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
#include "screens/grid_editor/grid_canvas.h"
#include "screens/grid_editor/grid_draft.h"
#include "screens/grid_editor/grid_editor.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "support/qt_test_util.h"
#include "ui/help_button.h"
#include "ui/kit/badge.h"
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
  int puts = 0;

  void fetch(std::function<void(LayoutRemoteResult)> done) override {
    QTimer::singleShot(0, this, [this, done] {
      LayoutRemoteResult r;
      r.status = is_online ? LayoutRemoteResult::Status::Ok : LayoutRemoteResult::Status::Offline;
      if (is_online) r.layout = server;
      done(r);
    });
  }
  void put(const json& layout, int64_t, std::function<void(LayoutRemoteResult)> done) override {
    ++puts;
    QTimer::singleShot(0, this, [this, layout, done] {
      LayoutRemoteResult r;
      if (!is_online) {
        r.status = LayoutRemoteResult::Status::Offline;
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
  EXPECT_EQ(t.extra["hidden"], json({"cam2", "cam3", "cam4"}));
  EXPECT_FALSE(out.pause_on_event);
  EXPECT_EQ(out.extra["live"]["pause_on_input"], false);
  EXPECT_EQ(out.extra["live"]["rotate_windows"], true);

  // JSON 을 한 바퀴 돌아도 숨김 · 규칙이 남고, 다시 연 작업본이 읽는다
  m.replace(out);
  GridDraft again(layout::fromJson(layout::toJson(m.layout())), a);
  EXPECT_EQ(again.state().hidden, (std::vector<std::string>{"cam2", "cam3", "cam4"}));
  EXPECT_FALSE(again.state().pause_on_input);
  EXPECT_TRUE(again.state().rotate_windows);
  // 숨김이 다 돌아오면 키를 지운다
  again.resize(2, 2);
  EXPECT_FALSE(again.applyTo(m.layout()).tabs[1].extra.contains("hidden"));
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

  void install(layout::LayoutSync* sync = nullptr) {
    screens::installGridEditor({nullptr, nullptr, &model, sync, &registry, &window, nullptr, nullptr, &host});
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

  // 바꾼 게 없으면 [취소] 는 바로 닫는다
  find<QPushButton>(e, "S2-08-cancel")->click();
  ASSERT_TRUE(test::waitFor([&] { return window.findChild<GridEditor*>() == nullptr; }));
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
  EXPECT_EQ(find<ui::kit::Badge>(e, "S2-08-hidden")->text(), QStringLiteral("숨김 3대"));
  QSignalSpy closed(e, &GridEditor::closed);
  e->setFocus();
  QTest::keyClick(e, Qt::Key_Return, Qt::ControlModifier);
  ASSERT_EQ(closed.size(), 1);
  EXPECT_TRUE(closed[0][0].toBool());
  const layout::Tab* t = model.tab(a);
  EXPECT_EQ(t->grid.cells.size(), 1u);
  EXPECT_EQ(t->grid.cells[0].camera, std::optional<std::string>("cam1"));
  EXPECT_EQ(t->extra["hidden"], json({"cam2", "cam3", "cam4"}));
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

  // 정상: 적용 → 저장 → 닫힘, 다음에 열면 서버 버전이 보인다(✓ 저장됨 기호)
  e = open(a);
  ASSERT_NE(e, nullptr);
  EXPECT_EQ(find<QLabel>(e, "S2-08-version")->text(), QStringLiteral("서버 버전 1"));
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
  EXPECT_EQ(find(e, "S2-08-version-icon")->property("icon").toString(), QStringLiteral("check-circle-fill"));
  // rowsUp → 토스트 "행 3 · 열 2" · 바꾼 내용 1건
  find<QPushButton>(e, "S2-02-rows-up")->click();
  ASSERT_NE(e->lastToast(), nullptr);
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
  // 토스트의 [되돌리기] = undo — 행 3 → 2
  find<QPushButton>(e, "S2-02-cols-up")->click();
  ASSERT_NE(e->lastToast(), nullptr);
  e->lastToast()->undo();
  EXPECT_EQ(find<QLabel>(e, "S2-02-cols")->text(), QStringLiteral("2"));
  EXPECT_EQ(e->draft().changes(), 1);
  // 선택 2칸 → 병합 버튼이 주 버튼 · 선택 해제
  e->canvas()->toggle(0, 0);
  e->canvas()->toggle(0, 1);
  EXPECT_EQ(find(e, "S2-03-merge")->property("kind").toString(), QStringLiteral("primary"));
  find<QPushButton>(e, "S2-04-clear")->click();
  EXPECT_EQ(e->canvas()->selectedCount(), 0);
  EXPECT_FALSE(find(e, "S2-03-merge")->isEnabled());
  // askCancel → 확인 줄(⚠ 기호 + 글자) → keepEditing
  find<QPushButton>(e, "S2-08-cancel")->click();
  ASSERT_TRUE(find(e, "S2-08-confirm")->isVisible());
  EXPECT_EQ(find(e, "S2-08-confirm-icon")->property("icon").toString(), QStringLiteral("warning"));
  EXPECT_EQ(find<QLabel>(e, "S2-08-confirm-text")->text(), QStringLiteral("바꾼 내용 1건을 버릴까요?"));
  find<QPushButton>(e, "S2-08-keep")->click();
  EXPECT_FALSE(find(e, "S2-08-confirm")->isVisible());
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

// 화면 상태 '서버 전환 중' — 띠(⟳ + 글자), 적용은 전환이 끝난 뒤 보낸다(그동안 저장 제한 시간을 재지 않는다)
TEST_F(GridEditorScreenTest, ServerSwitchingDefersSaveUntilSwitchEnds) {
  FakeRemote remote;
  remote.server = layout::toJson(model.layout());  // 처음 받아 오는 판 = 지금 모델(탭이 그대로 남게)
  layout::LayoutSync sync(&model, &remote, QDir(test::tempDataDir()).filePath(QStringLiteral("layout.json")));
  sync.setDebounceMs(60000);
  sync.start();
  ASSERT_TRUE(test::waitFor([&] { return model.tab(a) != nullptr && !sync.dirty(); }));
  install(&sync);
  GridEditor* e = open(a);
  ASSERT_NE(e, nullptr);
  e->setSaveTimeoutMs(100);
  EXPECT_FALSE(find(e, "S2-08-switching")->isVisible());
  e->setServerSwitching(true);
  EXPECT_TRUE(find(e, "S2-08-switching")->isVisible());
  EXPECT_EQ(find(e, "S2-08-switching-icon")->property("icon").toString(), QStringLiteral("arrows-clockwise"));
  e->resizeGrid(1, 2);
  const int puts_before = remote.puts;
  find<QPushButton>(e, "S2-08-apply")->click();
  EXPECT_EQ(e->saveState(), GridEditor::SaveState::Saving);
  EXPECT_FALSE(e->saveTimerRunning());
  EXPECT_EQ(find<QLabel>(e, "S2-08-dirty")->text(), QStringLiteral("전환 뒤 보냄"));
  EXPECT_FALSE(find(e, "S2-08-cancel")->isEnabled());  // 변경 잠김
  EXPECT_EQ(remote.puts, puts_before);
  // 전환이 끝나면 바로 보내고, 저장되면 닫힌다
  QPointer<GridEditor> alive(e);
  e->setServerSwitching(false);
  ASSERT_TRUE(test::waitFor([&] { return alive.isNull(); }));
  EXPECT_EQ(remote.puts, puts_before + 1);
  EXPECT_EQ(remote.server["live"]["tabs"][0]["grid"]["cols"], 2);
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