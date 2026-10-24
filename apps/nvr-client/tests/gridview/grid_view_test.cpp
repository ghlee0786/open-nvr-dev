// src/gridview 시험(계약 13) — 가짜 ILiveSource 로 그리드 · 타일 · 드래그 앤 드롭 · 사다리 재요청을 본다.
#include <map>
#include <vector>

#include <QApplication>
#include <QDragEnterEvent>
#include <QElapsedTimer>
#include <QMimeData>
#include <QTest>
#include <gtest/gtest.h>

#include "common/clock.h"
#include "gridview/grid_view.h"
#include "layout/grid_engine.h"
#include "layout/layout_model.h"
#include "layout/mime.h"
#include "support/qt_test_util.h"
#include "support/sample_video.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::gridview;
using layout::LayoutModel;
using Conn = LiveStatus::Conn;
using S = TileState;

namespace {

constexpr int kW = 320, kH = 240;

// open 마다 LiveHandle 을 만들고 Live 상태로 둔다. feed 면 sample_video 프레임을 파이프라인에 넣는다.
class FakeSource : public ILiveSource {
 public:
  struct Open {
    QString camera;
    QSize px;
    LiveHandle* handle;
  };
  bool feed = false;
  std::vector<Open> opens;
  std::vector<std::pair<LiveHandle*, QSize>> resizes;
  std::vector<LiveHandle*> closes;

  LiveHandle* open(const QString& camera, QSize tile_px, QObject* owner) override {
    auto* h = new LiveHandle(owner);
    opens.push_back({camera, tile_px, h});
    LiveStatus s;
    s.conn = Conn::Live;
    h->setStatus(s);
    if (feed) {
      StreamInfo info;
      info.codec = nvr::Codec::H264;
      info.width = kW, info.height = kH;
      h->pipeline()->setStreamInfo(info);
      for (const auto& f : test::makeSampleStream(nvr::Codec::H264, kW, kH, 30, 10)) h->pipeline()->pushFrame(f);
    }
    return h;
  }
  void resize(LiveHandle* h, QSize tile_px) override { resizes.emplace_back(h, tile_px); }
  void close(LiveHandle* h) override { closes.push_back(h); }

  LiveHandle* handleFor(const QString& camera) const {
    for (auto it = opens.rbegin(); it != opens.rend(); ++it)
      if (it->camera == camera) return it->handle;
    return nullptr;
  }
};

class PaintCounter : public QObject {
 public:
  int paints = 0;
  bool eventFilter(QObject*, QEvent* e) override {
    if (e->type() == QEvent::Paint) ++paints;
    return false;
  }
};

class GridViewTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    tab = model.addTab(QStringLiteral("A"));
    model.setGridSize(tab, 2, 2);
  }

  // 2×2 에 c0 · c1 · c2 를 넣고(1,1 은 빈 칸) 802×602 로 띄운다 → 칸마다 400×300(간격 2px).
  std::unique_ptr<GridView> showGrid(bool cameras = true) {
    if (cameras) {
      model.setCellCamera(tab, 0, 0, QStringLiteral("c0"));
      model.setCellCamera(tab, 0, 1, QStringLiteral("c1"));
      model.setCellCamera(tab, 1, 0, QStringLiteral("c2"));
    }
    auto v = std::make_unique<GridView>(&model, tab, &src);
    v->resize(802, 602);
    v->show();
    EXPECT_TRUE(QTest::qWaitForWindowExposed(v.get()));
    return v;
  }

  const layout::Cell& cell(int r, int c) {
    const auto& g = model.tab(tab)->grid;
    return g.cells[static_cast<size_t>(layout::cellAt(g, r, c))];
  }

  // 그 칸 타일의 가운데(뷰 좌표)
  static QPoint center(GridView& v, int r, int c) { return v.tileAt(r, c)->geometry().center(); }

  static void drag(GridView& v, QPoint pos, const QMimeData* mime, Qt::KeyboardModifiers mods = Qt::NoModifier) {
    QDragEnterEvent enter(pos, Qt::CopyAction | Qt::MoveAction, mime, Qt::LeftButton, mods);
    QApplication::sendEvent(&v, &enter);
    QDragMoveEvent move(pos, Qt::CopyAction | Qt::MoveAction, mime, Qt::LeftButton, mods);
    QApplication::sendEvent(&v, &move);
  }

  static bool drop(GridView& v, QPoint pos, const QMimeData* mime, Qt::KeyboardModifiers mods = Qt::NoModifier) {
    drag(v, pos, mime, mods);
    QDropEvent ev(QPointF(pos), Qt::CopyAction | Qt::MoveAction, mime, Qt::LeftButton, mods);
    QApplication::sendEvent(&v, &ev);
    return ev.isAccepted();
  }

  LayoutModel model;
  QString tab;
  FakeSource src;
};

}  // namespace

TEST(NeedsRestep, DebouncedSizeHysteresis) {
  EXPECT_TRUE(needsRestep({}, {400, 300}));            // 처음
  EXPECT_FALSE(needsRestep({400, 300}, {400, 300}));   // 같음
  EXPECT_FALSE(needsRestep({400, 300}, {480, 360}));   // 정확히 20% 위 — 아직
  EXPECT_TRUE(needsRestep({400, 300}, {400, 361}));    // 20% 넘게 위
  EXPECT_TRUE(needsRestep({400, 300}, {400, 299}));    // 줄면 바로
  EXPECT_FALSE(needsRestep({400, 300}, {900, 300}));   // 서버는 높이로 고른다
  EXPECT_FALSE(needsRestep({400, 300}, {}));           // 숨김 · 0 크기
}

TEST(TileStates, MapsStatusAndFlags) {
  LiveStatus live;
  live.conn = Conn::Live;
  TileFlags cam;
  cam.has_camera = true;

  EXPECT_EQ(tileStates(live, cam), (std::set<S>{}));
  TileFlags f = cam;
  f.recording = f.selected = f.event = true;
  EXPECT_EQ(tileStates(live, f), (std::set<S>{S::T1Recording, S::T2Selected, S::T3Event}));

  LiveStatus s = live;
  s.main_stream = true;
  EXPECT_EQ(tileStates(s, cam), (std::set<S>{S::T7MainSwitch}));
  s = live;
  s.switching = true;
  EXPECT_EQ(tileStates(s, cam), (std::set<S>{S::T7MainSwitch}));
  s = live;
  s.i_only = true;
  EXPECT_EQ(tileStates(s, cam), (std::set<S>{S::T8DecoderOverload}));
  f = cam;
  f.decoder_overload = true;
  EXPECT_EQ(tileStates(live, f), (std::set<S>{S::T8DecoderOverload}));

  for (Conn c : {Conn::Reconnecting, Conn::Error}) {
    s = {};
    s.conn = c;
    s.i_only = true;  // 끊긴 동안은 디코더 상태를 보이지 않는다
    EXPECT_EQ(tileStates(s, cam), (std::set<S>{S::T4Reconnecting}));
  }
  s = {};
  s.conn = Conn::AuthFailed;
  f = cam;
  f.recording = true;
  EXPECT_EQ(tileStates(s, f), (std::set<S>{S::T1Recording, S::T5AuthFailed}));

  // 권한 없음: 서버가 거절했든 미리 알았든 T6 하나(영상 상태는 없다)
  s = {};
  s.conn = Conn::Forbidden;
  EXPECT_EQ(tileStates(s, f), (std::set<S>{S::T6Forbidden}));
  f.can_view = false;
  EXPECT_EQ(tileStates(live, f), (std::set<S>{S::T6Forbidden}));

  // 빈 칸은 선택 · 드롭 대상만
  TileFlags empty;
  empty.recording = empty.event = empty.selected = empty.drop_target = true;
  EXPECT_EQ(tileStates(live, empty), (std::set<S>{S::T2Selected, S::T9DropTarget}));
}

TEST_F(GridViewTest, OpensOncePerCameraCellAndShowsFrames) {
  src.feed = true;
  auto v = showGrid();
  ASSERT_EQ(v->tiles().size(), 4u);
  ASSERT_EQ(src.opens.size(), 3u);
  std::map<QString, int> per_camera;
  for (const auto& o : src.opens) ++per_camera[o.camera];
  EXPECT_EQ(per_camera, (std::map<QString, int>{{"c0", 1}, {"c1", 1}, {"c2", 1}}));
  for (const auto& o : src.opens) EXPECT_EQ(o.px, QSize(400, 300)) << o.camera.toStdString();

  // 디코딩된 화면이 타일에 나오고, 하단에 SUB · 해상도가 붙는다
  TileWidget* t = v->tileAt(0, 0);
  ASSERT_TRUE(test::waitFor([&] { return t->handle()->pipeline()->slot()->latest() != nullptr; }, 10000));
  ASSERT_TRUE(test::waitFor([&] {
    t->video()->repaint();
    return !t->video()->lastFrameImage().isNull();
  }));
  EXPECT_TRUE(t->streamText().contains(QStringLiteral("SUB · 320×240"))) << t->streamText().toStdString();
  EXPECT_EQ(t->titleText(), QStringLiteral("c0"));
  EXPECT_EQ(v->tileAt(1, 1)->messageText(), QStringLiteral("카메라를 끌어다 놓으세요"));
  EXPECT_EQ(v->tileAt(1, 1)->handle(), nullptr);

  // 디바운스가 지나도 다시 열지 않는다(크기 그대로)
  QTest::qWait(GridView::kRestepDebounceMs + 200);
  EXPECT_EQ(src.opens.size(), 3u);
  EXPECT_TRUE(src.resizes.empty());
  EXPECT_TRUE(src.closes.empty());
}

TEST_F(GridViewTest, ClearCloseAndReplaceReopens) {
  auto v = showGrid();
  LiveHandle* h0 = src.handleFor(QStringLiteral("c0"));
  LiveHandle* h1 = src.handleFor(QStringLiteral("c1"));
  TileWidget* t1 = v->tileAt(0, 1);

  model.clearCell(tab, 0, 0);
  ASSERT_EQ(src.closes.size(), 1u);
  EXPECT_EQ(src.closes[0], h0);
  EXPECT_EQ(src.opens.size(), 3u);
  EXPECT_EQ(v->tileAt(0, 1), t1);  // 같은 칸 · 같은 카메라 → 타일 · 연결 유지
  EXPECT_EQ(t1->handle(), h1);

  // 다른 카메라로 바꾸면 닫고 새로 연다
  model.setCellCamera(tab, 0, 1, QStringLiteral("c9"));
  ASSERT_EQ(src.closes.size(), 2u);
  EXPECT_EQ(src.closes[1], h1);
  ASSERT_EQ(src.opens.size(), 4u);
  EXPECT_EQ(src.opens[3].camera, QStringLiteral("c9"));
  EXPECT_EQ(v->tileAt(0, 1), t1);

  // 선택 범위 비우기 · 뷰를 지우면 남은 연결을 닫는다
  v->selectCell(0, 1);
  v->clearSelected();
  EXPECT_FALSE(cell(0, 1).camera);
  EXPECT_EQ(src.closes.size(), 3u);
  v.reset();
  EXPECT_EQ(src.closes.size(), 4u);  // c2
}

TEST_F(GridViewTest, MergeAndUnmergeChangeTileCount) {
  auto v = showGrid();
  LiveHandle* h0 = src.handleFor(QStringLiteral("c0"));
  v->selectCell(0, 0);
  v->selectCell(1, 1, true);
  EXPECT_EQ(v->selectionArea(), QRect(0, 0, 2, 2));
  v->mergeSelection();
  ASSERT_EQ(v->tiles().size(), 1u);
  EXPECT_EQ(v->tiles()[0]->cell().camera, QStringLiteral("c0"));
  EXPECT_EQ(v->tiles()[0]->handle(), h0);  // 왼쪽 위 칸의 연결 유지
  EXPECT_EQ(v->tiles()[0]->geometry(), v->rect());
  EXPECT_EQ(src.closes.size(), 2u);  // c1 · c2
  EXPECT_EQ(v->currentCell(), QPoint(0, 0));

  v->unmergeSelected();
  EXPECT_EQ(v->tiles().size(), 4u);
  EXPECT_EQ(v->tileAt(0, 0)->handle(), h0);
}

TEST_F(GridViewTest, ResizeIsDebouncedWithHysteresis) {
  auto v = showGrid();
  ASSERT_EQ(src.opens.size(), 3u);

  // 10% 커짐 → 디바운스 뒤에도 그대로
  v->resize(802, 662);
  QTest::qWait(GridView::kRestepDebounceMs + 200);
  EXPECT_TRUE(src.resizes.empty());

  // 잇단 크기 변경은 마지막 크기로 한 번만, 0.5초 뒤에
  v->resize(802, 782);  // 이것도 20% 넘지만 곧 다시 바뀐다
  QTest::qWait(50);
  v->resize(802, 902);  // 칸 높이 450 > 300 × 1.2
  QElapsedTimer since_last;
  since_last.start();
  QTest::qWait(GridView::kRestepDebounceMs / 2);
  // 부하로 기다림이 디바운스보다 길어졌으면 이 확인은 뜻이 없다(병렬 검사에서 흔들리지 않게).
  if (since_last.elapsed() < GridView::kRestepDebounceMs) EXPECT_TRUE(src.resizes.empty());
  ASSERT_TRUE(test::waitFor([&] { return src.resizes.size() == 3u; }, 10000));
  QTest::qWait(GridView::kRestepDebounceMs + 200);
  ASSERT_EQ(src.resizes.size(), 3u);
  for (const auto& [h, px] : src.resizes) EXPECT_EQ(px, QSize(400, 450));
  EXPECT_EQ(v->tileAt(0, 0)->requestedPx(), QSize(400, 450));

  // 줄면 바로(디바운스 뒤) 다시 알린다
  v->resize(802, 802);
  ASSERT_TRUE(test::waitFor([&] { return src.resizes.size() == 6u; }, 10000));
  EXPECT_EQ(src.resizes.back().second, QSize(400, 400));
  EXPECT_EQ(src.opens.size(), 3u);
}

TEST_F(GridViewTest, StatusAndFlagsShowTileStates) {
  auto v = showGrid();
  TileWidget* t = v->tileAt(0, 0);
  LiveHandle* h = t->handle();
  ASSERT_NE(h, nullptr);
  EXPECT_EQ(t->states(), (std::set<S>{}));
  // 서버가 녹화 상태를 아직 보내지 않았다 — "녹화 안 됨" 경보 대신 중립 표시
  EXPECT_EQ(t->badgeText(), QStringLiteral("녹화 상태 모름"));
  ASSERT_EQ(t->badges().size(), 1u);
  EXPECT_EQ(t->badges()[0].icon, QStringLiteral("question"));
  EXPECT_EQ(t->badges()[0].text_color, ui::videoColor(u"vtx3"));

  v->setRecording(QStringLiteral("c0"), false);  // 상태가 오면 지금 규칙대로
  EXPECT_EQ(t->badgeText(), QStringLiteral("녹화 안 됨"));
  EXPECT_EQ(t->badges()[0].icon, QStringLiteral("circle"));

  v->setRecording(QStringLiteral("c0"), true);
  EXPECT_EQ(t->states(), (std::set<S>{S::T1Recording}));
  EXPECT_EQ(t->badgeText(), QStringLiteral("REC"));
  EXPECT_EQ(t->badges()[0].icon, QStringLiteral("record-fill"));
  EXPECT_EQ(t->badges()[0].icon_color, ui::videoColor(u"vrecl"));

  v->flashEvent(QStringLiteral("c0"), QStringLiteral("motion"), wallUs());
  EXPECT_TRUE(t->states().count(S::T3Event));
  EXPECT_TRUE(t->badgeText().startsWith(QStringLiteral("motion "))) << t->badgeText().toStdString();
  EXPECT_EQ(t->badges()[0].icon, QStringLiteral("flag-fill"));

  // T8: 파이프라인의 과부하 신호
  emit h->pipeline()->overloadChanged(true);
  EXPECT_TRUE(t->states().count(S::T8DecoderOverload));
  EXPECT_TRUE(t->badgeText().contains(QStringLiteral("I-ONLY")));
  emit h->pipeline()->overloadChanged(false);
  EXPECT_FALSE(t->states().count(S::T8DecoderOverload));

  LiveStatus s;
  s.conn = Conn::Live;
  s.main_stream = true;
  s.video_size = QSize(1920, 1080);
  s.fps = 25;
  h->setStatus(s);
  EXPECT_TRUE(t->states().count(S::T7MainSwitch));
  EXPECT_TRUE(t->badgeText().contains(QStringLiteral("MAIN")));
  EXPECT_TRUE(t->streamText().endsWith(QStringLiteral("MAIN · 1920×1080 · 25fps"))) << t->streamText().toStdString();

  s = {};
  s.conn = Conn::Reconnecting;
  s.attempt = 3;
  s.reason = QStringLiteral("network");
  s.next_retry_us = monoUs() + 4'500'000;
  h->setStatus(s);
  EXPECT_TRUE(t->states().count(S::T4Reconnecting));
  EXPECT_EQ(t->messageText(), QStringLiteral("끊김 · network · 3회차 · 5초 후 재시도"));
  EXPECT_EQ(t->messageIcon(), QStringLiteral("x-circle-fill"));  // 글리프 대신 SVG 아이콘

  s = {};
  s.conn = Conn::AuthFailed;
  h->setStatus(s);
  EXPECT_TRUE(t->states().count(S::T5AuthFailed));
  EXPECT_TRUE(t->messageText().contains(QStringLiteral("재시도 멈춤")));

  // T6: 권한 없는 카메라는 닫고 다시 열지 않는다
  v->setCameraInfo([](QString camera) {
    return CameraLabel{camera.toUpper(), QStringLiteral("본관/1층"), camera != QStringLiteral("c1")};
  });
  EXPECT_EQ(t->titleText(), QStringLiteral("C0 · 본관/1층"));
  TileWidget* t1 = v->tileAt(0, 1);
  EXPECT_EQ(t1->states(), (std::set<S>{S::T6Forbidden}));
  EXPECT_EQ(t1->messageText(), QStringLiteral("볼 권한 없음"));
  EXPECT_EQ(t1->handle(), nullptr);
  ASSERT_EQ(src.closes.size(), 1u);
  model.setCellCamera(tab, 1, 1, QStringLiteral("c1"));
  EXPECT_EQ(src.opens.size(), 3u);
}

TEST_F(GridViewTest, CameraMimeDropFillsCells) {
  auto v = showGrid();
  std::unique_ptr<QMimeData> one(layout::makeCameraMime({QStringLiteral("x")}));
  // 끄는 중 = T9 · 바꾸기 안내
  drag(*v, center(*v, 0, 1), one.get());
  EXPECT_TRUE(v->tileAt(0, 1)->states().count(S::T9DropTarget));
  EXPECT_EQ(v->tileAt(0, 1)->messageText(), QStringLiteral("놓으면 바꾸기"));
  EXPECT_FALSE(v->tileAt(0, 0)->states().count(S::T9DropTarget));

  EXPECT_TRUE(drop(*v, center(*v, 0, 1), one.get()));
  EXPECT_EQ(cell(0, 1).camera, QStringLiteral("x"));
  EXPECT_FALSE(v->tileAt(0, 1)->states().count(S::T9DropTarget));

  // 여러 개: 놓은 칸부터, 나머지는 뒤의 빈 칸으로(끝에서 앞으로 돈다)
  model.clearCell(tab, 1, 0);
  std::unique_ptr<QMimeData> two(layout::makeCameraMime({QStringLiteral("y"), QStringLiteral("z")}));
  EXPECT_TRUE(drop(*v, center(*v, 1, 1), two.get()));
  EXPECT_EQ(cell(1, 1).camera, QStringLiteral("y"));
  EXPECT_EQ(cell(1, 0).camera, QStringLiteral("z"));
  EXPECT_EQ(cell(0, 0).camera, QStringLiteral("c0"));
}

TEST_F(GridViewTest, TileMimeMovesOrSwapsInSameTab) {
  auto v = showGrid();
  std::unique_ptr<QMimeData> t00(layout::makeTileMime({tab, 0, 0, QStringLiteral("c0")}));
  drag(*v, center(*v, 0, 1), t00.get());
  EXPECT_EQ(v->tileAt(0, 1)->messageText(), QStringLiteral("놓으면 바꾸기 · Shift 교환"));

  // 이동: 빈 칸(1,1)으로
  EXPECT_TRUE(drop(*v, center(*v, 1, 1), t00.get()));
  EXPECT_EQ(cell(1, 1).camera, QStringLiteral("c0"));
  EXPECT_FALSE(cell(0, 0).camera);

  // Shift = 교환
  std::unique_ptr<QMimeData> t01(layout::makeTileMime({tab, 0, 1, QStringLiteral("c1")}));
  EXPECT_TRUE(drop(*v, center(*v, 1, 0), t01.get(), Qt::ShiftModifier));
  EXPECT_EQ(cell(1, 0).camera, QStringLiteral("c1"));
  EXPECT_EQ(cell(0, 1).camera, QStringLiteral("c2"));

  // 다른 탭의 타일은 받지 않는다
  const layout::Grid before = model.tab(tab)->grid;
  std::unique_ptr<QMimeData> other(layout::makeTileMime({QStringLiteral("zz"), 0, 1, QStringLiteral("c2")}));
  EXPECT_FALSE(drop(*v, center(*v, 1, 1), other.get()));
  EXPECT_EQ(model.tab(tab)->grid, before);
}

TEST_F(GridViewTest, ArrowKeysMoveSelectionAcrossMergedCells) {
  model.setGridSize(tab, 3, 3);
  model.mergeCells(tab, QRect(0, 0, 2, 2));
  auto v = showGrid(false);
  v->setFocus();
  QTest::keyClick(v.get(), Qt::Key_Right);  // 선택이 없으면 왼쪽 위
  EXPECT_EQ(v->currentCell(), QPoint(0, 0));
  EXPECT_TRUE(v->tileAt(0, 0)->states().count(S::T2Selected));
  QTest::keyClick(v.get(), Qt::Key_Right);  // 병합 칸 오른쪽
  EXPECT_EQ(v->currentCell(), QPoint(2, 0));
  QTest::keyClick(v.get(), Qt::Key_Down);
  EXPECT_EQ(v->currentCell(), QPoint(2, 1));
  QTest::keyClick(v.get(), Qt::Key_Left);  // 병합 칸으로 들어가면 그 칸 왼쪽 위
  EXPECT_EQ(v->currentCell(), QPoint(0, 0));
  QTest::keyClick(v.get(), Qt::Key_Down);
  EXPECT_EQ(v->currentCell(), QPoint(0, 2));
  QTest::keyClick(v.get(), Qt::Key_Down);  // 끝에서는 그대로
  EXPECT_EQ(v->currentCell(), QPoint(0, 2));
  EXPECT_TRUE(v->tileAt(2, 0)->states().count(S::T2Selected));
  EXPECT_FALSE(v->tileAt(0, 0)->states().count(S::T2Selected));

  // Shift+클릭 = 직사각형 범위
  QTest::mouseClick(v.get(), Qt::LeftButton, Qt::NoModifier, center(*v, 2, 2));
  QTest::mouseClick(v.get(), Qt::LeftButton, Qt::ShiftModifier, center(*v, 2, 1));
  EXPECT_EQ(v->selectionArea(), QRect(1, 2, 2, 1));
  QTest::mouseClick(v.get(), Qt::LeftButton, Qt::ShiftModifier, center(*v, 1, 1));  // 병합 칸까지 넓힌다
  EXPECT_EQ(v->selectionArea(), QRect(0, 0, 3, 3));
  for (TileWidget* t : v->tiles()) EXPECT_TRUE(t->states().count(S::T2Selected));
}

TEST_F(GridViewTest, EnterMaximizesAndEscRestores) {
  auto v = showGrid();
  v->setFocus();
  v->selectCell(0, 1);
  const QRect cell_rect = v->tileAt(0, 1)->geometry();
  QTest::keyClick(v.get(), Qt::Key_Return);
  EXPECT_EQ(v->maximizedCell(), QPoint(1, 0));
  EXPECT_EQ(v->tileAt(0, 1)->geometry(), v->rect());
  EXPECT_TRUE(v->tileAt(0, 0)->isHidden());
  // 큰 칸 → 높은 단계를 다시 요청한다(디바운스 뒤)
  LiveHandle* h1 = v->tileAt(0, 1)->handle();
  ASSERT_TRUE(test::waitFor([&] { return !src.resizes.empty(); }, 10000));
  ASSERT_EQ(src.resizes.size(), 1u);
  EXPECT_EQ(src.resizes[0], std::make_pair(h1, QSize(802, 602)));

  QTest::keyClick(v.get(), Qt::Key_Escape);
  EXPECT_FALSE(v->maximizedCell());
  EXPECT_EQ(v->tileAt(0, 1)->geometry(), cell_rect);
  EXPECT_FALSE(v->tileAt(0, 0)->isHidden());
  ASSERT_TRUE(test::waitFor([&] { return src.resizes.size() == 2u; }, 10000));
  EXPECT_EQ(src.resizes[1].second, QSize(400, 300));
}

TEST_F(GridViewTest, OverlayToggleReachesAllTiles) {
  auto v = showGrid();
  v->setOverlayMode(video::OverlayMode::Detail);
  for (TileWidget* t : v->tiles()) EXPECT_EQ(t->video()->overlayMode(), video::OverlayMode::Detail);
  model.setGridSize(tab, 3, 3);  // 새 타일도 따른다
  ASSERT_EQ(v->tiles().size(), 9u);
  for (TileWidget* t : v->tiles()) {
    EXPECT_EQ(t->video()->overlayMode(), video::OverlayMode::Detail);
    // 작은 타일은 자세히 대신 한 줄 요약으로 그린다
    if (t->height() < video::VideoWidget::kDetailMinHeight)
      EXPECT_EQ(t->video()->effectiveOverlayMode(), video::OverlayMode::Summary);
  }
  v->setOverlayMode(video::OverlayMode::Off);
  for (TileWidget* t : v->tiles()) EXPECT_EQ(t->video()->overlayMode(), video::OverlayMode::Off);
}

TEST_F(GridViewTest, RepaintsOnThemeChange) {
  auto v = showGrid();
  TileWidget* empty = v->tileAt(1, 1);
  PaintCounter counter;
  empty->installEventFilter(&counter);
  auto pixel = [&] { return empty->grab().toImage().pixelColor(4, 4); };
  EXPECT_EQ(pixel(), ui::themeColor(ui::Theme::Dark, u"pn"));

  QApplication::processEvents();
  const int before = counter.paints;
  ui::ThemeManager::instance().setTheme(ui::Theme::Light);
  EXPECT_TRUE(test::waitFor([&] { return counter.paints > before; }, 10000));
  EXPECT_EQ(pixel(), ui::themeColor(ui::Theme::Light, u"pn"));
  // 칸 사이 간격(가운데 세로줄)은 지금 테마의 bg
  EXPECT_EQ(v->grab().toImage().pixelColor(v->width() / 2, 1), ui::themeColor(ui::Theme::Light, u"bg"));
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
}
