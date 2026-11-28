// src/gridview 시험(계약 13) — 가짜 ILiveSource 로 그리드 · 타일 · 드래그 앤 드롭 · 사다리 재요청을 본다.
// 타일 상태 T0–T13(전이 · 깜박임 시간 · 대표 상태 속성) · 빈 탭 안내 · 조작 잠금 · 그리기 스모크도 여기서 본다.
#include <map>
#include <vector>

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QDragEnterEvent>
#include <QElapsedTimer>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMimeData>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QTest>
#include <QTimeZone>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <gtest/gtest.h>

#include "common/clock.h"
#include "gridview/grid_view.h"
#include "layout/grid_engine.h"
#include "layout/layout_model.h"
#include "layout/mime.h"
#include "support/qt_test_util.h"
#include "support/sample_video.h"
#include "ui/app_bar.h"
#include "ui/help_button.h"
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

// 타일 시계(TileClock)에 넣는 가짜 시계 — 시간 기반 상태를 실제 시간을 기다리지 않고 본다.
struct FakeClock {
  int64_t mono = 1'000'000'000'000, wall = wallUs();
  TileClock tileClock() {
    return {[this] { return mono; }, [this] { return wall; }};
  }
  void advanceMs(int64_t ms) {
    mono += ms * 1000;
    wall += ms * 1000;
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
    // 깜박임 시험이 이 PC 의 Windows '애니메이션 효과' 설정에 흔들리지 않게 앱 설정으로 움직임 줄이기를 끈다
    QSettings(test::tempDataDir() + QStringLiteral("/client.ini"), QSettings::IniFormat)
        .setValue(QStringLiteral("ui/reduce_motion"), false);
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
    v->setClock(clk.tileClock());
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
  FakeClock clk;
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

TEST(TileStates, ConnectingRecordingFailoverLock) {
  TileFlags cam;
  cam.has_camera = true;
  LiveStatus s;

  // T0: 스트림 요청 중 · Live 인데 첫 화면 없음. 10초를 넘으면 T4
  s.conn = Conn::Connecting;
  EXPECT_EQ(tileStates(s, cam), (std::set<S>{S::T0Connecting}));
  TileFlags f = cam;
  f.connect_timed_out = true;
  EXPECT_EQ(tileStates(s, f), (std::set<S>{S::T4Reconnecting}));
  s.conn = Conn::Live;
  f = cam;
  f.awaiting_frame = true;
  EXPECT_EQ(tileStates(s, f), (std::set<S>{S::T0Connecting}));
  f.connect_timed_out = true;
  EXPECT_EQ(tileStates(s, f), (std::set<S>{S::T4Reconnecting}));

  // 녹화: T1 > T11 > T10(서버 recording_state 하나만 온다)
  f = cam;
  f.not_recording = true;
  EXPECT_EQ(tileStates(s, f), (std::set<S>{S::T10NotRecording}));
  f.recording_gap = true;
  EXPECT_EQ(tileStates(s, f), (std::set<S>{S::T11RecordingGap}));

  // T3s 는 T3 대신
  f = cam;
  f.event = f.critical = true;
  EXPECT_EQ(tileStates(s, f), (std::set<S>{S::T3sCritical}));

  // T12: 연결 · 녹화 상태를 숨기고 이벤트 · 선택은 남긴다
  f = cam;
  f.failover = f.recording = f.event = f.selected = true;
  s.conn = Conn::Reconnecting;
  EXPECT_EQ(tileStates(s, f), (std::set<S>{S::T2Selected, S::T3Event, S::T12Failover}));

  // T13: 표시는 그대로 + 잠김. 빈 칸에도 붙는다.
  f = cam;
  f.locked = f.recording = true;
  s.conn = Conn::Live;
  EXPECT_EQ(tileStates(s, f), (std::set<S>{S::T1Recording, S::T13Locked}));
  TileFlags empty;
  empty.locked = true;
  EXPECT_EQ(tileStates(s, empty), (std::set<S>{S::T13Locked}));
}

TEST(TileStates, PrimaryStateAndIds) {
  EXPECT_EQ(primaryTileState({}), std::nullopt);
  EXPECT_EQ(primaryTileState({S::T1Recording, S::T2Selected}), S::T2Selected);
  EXPECT_EQ(primaryTileState({S::T1Recording, S::T3Event}), S::T3Event);
  EXPECT_EQ(primaryTileState({S::T3Event, S::T4Reconnecting}), S::T4Reconnecting);
  EXPECT_EQ(primaryTileState({S::T1Recording, S::T13Locked}), S::T13Locked);
  EXPECT_EQ(primaryTileState({S::T3sCritical, S::T12Failover}), S::T12Failover);
  EXPECT_EQ(primaryTileState({S::T9DropTarget, S::T6Forbidden}), S::T9DropTarget);
  EXPECT_EQ(tileStateId(S::T0Connecting), QStringLiteral("T0"));
  EXPECT_EQ(tileStateId(S::T3sCritical), QStringLiteral("T3s"));
  EXPECT_EQ(tileStateId(S::T13Locked), QStringLiteral("T13"));
}

TEST(TileStates, EventBlinksTenSecondsThenStays) {
  constexpr int64_t ms = 1000;
  EXPECT_TRUE(eventBorderVisible(0));
  EXPECT_TRUE(eventBorderVisible(499 * ms));
  EXPECT_FALSE(eventBorderVisible(500 * ms));  // 1초 주기 — 반은 꺼짐
  EXPECT_FALSE(eventBorderVisible(999 * ms));
  EXPECT_TRUE(eventBorderVisible(1000 * ms));
  EXPECT_FALSE(eventBorderVisible(9'999 * ms));
  // 10초 뒤에는 확인할 때까지 늘 켠다
  EXPECT_TRUE(eventBorderVisible(int64_t{TileWidget::kEventBlinkMs} * ms));
  EXPECT_TRUE(eventBorderVisible(10'500 * ms));
  EXPECT_TRUE(eventBorderVisible(3'600'000 * ms));
}

// S15-04 마우스(C4 L1): 라이브 타일 더블클릭 = 최대화, 다시 더블클릭 = 복귀. 휠 = 그 타일 디지털 줌(1 → 2 → 4×, 아래로 굴리면
// 줄인다). 줌은 타일 property("zoom") 으로 보인다(E2E).
TEST_F(GridViewTest, DoubleClickMaximizesTogglesAndWheelZoomsTile) {
  auto v = showGrid();
  QTest::mouseDClick(v.get(), Qt::LeftButton, Qt::NoModifier, center(*v, 0, 1));
  EXPECT_EQ(v->maximizedCell(), QPoint(1, 0));  // (열, 행)
  EXPECT_GT(v->tileAt(0, 1)->width(), v->width() / 2);  // 크게
  QTest::mouseDClick(v.get(), Qt::LeftButton, Qt::NoModifier, v->tileAt(0, 1)->geometry().center());
  EXPECT_FALSE(v->maximizedCell());
  QTest::mouseDClick(v.get(), Qt::RightButton, Qt::NoModifier, center(*v, 0, 0));  // 왼쪽 단추만
  EXPECT_FALSE(v->maximizedCell());

  const auto wheel = [&](QPoint at, int dy) {
    QWheelEvent e(QPointF(at), QPointF(v->mapToGlobal(at)), QPoint(), QPoint(0, dy), Qt::NoButton, Qt::NoModifier,
                  Qt::NoScrollPhase, false);
    QApplication::sendEvent(v.get(), &e);
  };
  TileWidget* t = v->tileAt(1, 0);
  EXPECT_EQ(t->zoom(), 1);
  wheel(center(*v, 1, 0), 120);
  EXPECT_EQ(t->zoom(), 2);
  EXPECT_EQ(t->property("zoom").toInt(), 2);
  wheel(center(*v, 1, 0), 120);
  wheel(center(*v, 1, 0), 120);
  EXPECT_EQ(t->zoom(), 4);  // 4× 에서 멈춘다
  EXPECT_EQ(v->tileAt(0, 0)->zoom(), 1);  // 다른 타일은 그대로
  wheel(center(*v, 1, 0), -120);
  EXPECT_EQ(t->zoom(), 2);
  t->cycleZoom();  // Z: 2 → 4 → 1
  EXPECT_EQ(t->zoom(), 4);
  t->cycleZoom();
  EXPECT_EQ(t->zoom(), 1);
}

// 고해상도 휠(한 번에 120 보다 작은 angleDelta)은 120 만큼 모여야 줌 한 단계(472f MINOR ③ — 30 씩 네 번이면 1 → 2, 한 번에
// 튀지 않는다). 방향을 바꾸면 모은 값이 새로 시작하고, 다른 타일로 옮겨도 새로 모은다.
TEST_F(GridViewTest, HighResolutionWheelAccumulatesToOneStep) {
  auto v = showGrid();
  const auto wheel = [&](QPoint at, int dy) {
    QWheelEvent e(QPointF(at), QPointF(v->mapToGlobal(at)), QPoint(), QPoint(0, dy), Qt::NoButton, Qt::NoModifier,
                  Qt::NoScrollPhase, false);
    QApplication::sendEvent(v.get(), &e);
  };
  TileWidget* t = v->tileAt(1, 0);
  for (int i = 0; i < 3; ++i) wheel(center(*v, 1, 0), 30);
  EXPECT_EQ(t->zoom(), 1);  // 90 — 아직
  wheel(center(*v, 1, 0), 30);
  EXPECT_EQ(t->zoom(), 2);  // 120 — 한 단계
  for (int i = 0; i < 4; ++i) wheel(center(*v, 1, 0), 30);
  EXPECT_EQ(t->zoom(), 4);  // 다음 120 — 한 단계(2 → 4)
  wheel(center(*v, 1, 0), 60);
  wheel(center(*v, 1, 0), -60);  // 방향이 바뀌면 새로
  wheel(center(*v, 1, 0), -60);
  EXPECT_EQ(t->zoom(), 2);
  wheel(center(*v, 1, 0), 90);  // 이 타일에 90
  TileWidget* other = v->tileAt(0, 0);
  wheel(center(*v, 0, 0), 30);  // 다른 타일 — 앞 타일의 90 을 이어 받지 않는다
  EXPECT_EQ(other->zoom(), 1);
  wheel(center(*v, 0, 0), 90);
  EXPECT_EQ(other->zoom(), 2);
  EXPECT_EQ(t->zoom(), 2);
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
  EXPECT_TRUE(t->streamText().startsWith(QStringLiteral("SUB 320×240"))) << t->streamText().toStdString();
  EXPECT_FALSE(t->osdText().isEmpty());  // 하단 왼쪽 OSD 시각
  EXPECT_EQ(t->titleText(), QStringLiteral("c0"));
  EXPECT_EQ(v->tileAt(1, 1)->messageText(), QStringLiteral("+"));  // 빈 칸 = '+'
  EXPECT_EQ(v->tileAt(1, 1)->handle(), nullptr);

  // 디바운스가 지나도 다시 열지 않는다(크기 그대로) — 고정 시간 대신 디바운스 타이머가 끝날 때까지 기다린다
  ASSERT_TRUE(test::waitFor([&] { return !v->restepPending(); }, 10000));
  QApplication::processEvents();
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

  // 10% 커짐 → 디바운스 뒤에도 그대로(고정 시간 대신 디바운스 타이머가 끝날 때까지 기다린다)
  auto settled = [&] { return test::waitFor([&] { return !v->restepPending(); }, 10000); };
  v->resize(802, 662);
  ASSERT_TRUE(test::waitFor([&] { return v->tileAt(0, 0)->height() > 300; }, 10000));
  ASSERT_TRUE(settled());
  EXPECT_TRUE(src.resizes.empty());

  // 잇단 크기 변경은 마지막 크기로 한 번만, 디바운스 뒤에
  QElapsedTimer since_last;
  since_last.start();
  v->resize(802, 782);  // 이것도 20% 넘지만 곧 다시 바뀐다
  v->resize(802, 902);  // 칸 높이 450 > 300 × 1.2
  ASSERT_TRUE(test::waitFor([&] { return v->tileAt(0, 0)->height() == 450 || !src.resizes.empty(); }, 10000));
  // 아직 디바운스 중 — 바로 보내지 않는다(부하로 디바운스보다 오래 걸렸으면 이 확인은 뜻이 없다)
  if (since_last.elapsed() < GridView::kRestepDebounceMs) EXPECT_TRUE(src.resizes.empty());
  ASSERT_TRUE(test::waitFor([&] { return src.resizes.size() == 3u; }, 10000));
  ASSERT_TRUE(settled());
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
  src.feed = true;
  auto v = showGrid();
  TileWidget* t = v->tileAt(0, 0);
  LiveHandle* h = t->handle();
  ASSERT_NE(h, nullptr);
  // 첫 화면이 나오기 전까지는 T0(첫 I-frame 대기)
  ASSERT_TRUE(test::waitFor([&] { return h->pipeline()->slot()->latest() != nullptr; }, 10000));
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

  // T8: 파이프라인의 과부하 신호 — 배지는 그대로, 스트림 자리 I-ONLY + 가운데 안내(캔버스 T8)
  emit h->pipeline()->overloadChanged(true);
  EXPECT_TRUE(t->states().count(S::T8DecoderOverload));
  EXPECT_TRUE(t->streamText().startsWith(QStringLiteral("I-ONLY"))) << t->streamText().toStdString();
  EXPECT_EQ(t->messageText(), QStringLiteral("I-frame 전용 표시 중"));
  // 이벤트 배지가 REC 자리를 쓴다(캔버스 T3 — 평상 REC 는 빼고 이벤트 하나)
  ASSERT_EQ(t->badges().size(), 1u);
  EXPECT_EQ(t->badges()[0].icon, QStringLiteral("flag-fill"));
  emit h->pipeline()->overloadChanged(false);
  EXPECT_FALSE(t->states().count(S::T8DecoderOverload));

  LiveStatus s;
  s.conn = Conn::Live;
  s.main_stream = true;
  s.video_size = QSize(1920, 1080);
  s.fps = 25;
  h->setStatus(s);
  EXPECT_TRUE(t->states().count(S::T7MainSwitch));
  EXPECT_EQ(t->streamText(), QStringLiteral("MAIN 1920×1080 · 25fps · 자동"));

  s = {};
  s.conn = Conn::Reconnecting;
  s.attempt = 3;
  s.reason = QStringLiteral("network");
  s.next_retry_us = clk.mono + 4'500'000;
  h->setStatus(s);
  EXPECT_TRUE(t->states().count(S::T4Reconnecting));
  EXPECT_EQ(t->messageText(), QStringLiteral("연결 끊김 · network · 3회차\n5초 후 재시도"));
  EXPECT_EQ(t->streamText(), QStringLiteral("—"));
  // 연결 상태가 녹화 배지 자리를 쓴다 — 글리프 대신 SVG 아이콘
  ASSERT_EQ(t->badges().size(), 2u);
  EXPECT_EQ(t->badges()[1].icon, QStringLiteral("x-circle-fill"));
  EXPECT_EQ(t->badges()[1].text, QStringLiteral("끊김"));

  s = {};
  s.conn = Conn::AuthFailed;
  h->setStatus(s);
  EXPECT_TRUE(t->states().count(S::T5AuthFailed));
  EXPECT_EQ(t->messageText(), QStringLiteral("카메라 인증 실패"));  // 다음 시도 시각을 모르면 대기 줄 없음
  // 캔버스 T5 "카메라 인증 실패\n5분 대기" — 1분 이상 남으면 분(올림), 그 아래는 초
  s.next_retry_us = clk.mono + 300'000'000;
  h->setStatus(s);
  EXPECT_EQ(t->messageText(), QStringLiteral("카메라 인증 실패\n5분 대기"));
  s.next_retry_us = clk.mono + 45'000'000;
  h->setStatus(s);
  EXPECT_EQ(t->messageText(), QStringLiteral("카메라 인증 실패\n45초 대기"));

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

namespace {

QString prop(const QWidget* w, const char* name) { return w->property(name).toString(); }

// 첫 화면이 나올 때까지(T0 이 끝날 때까지)
bool waitFrame(TileWidget* t) {
  return test::waitFor([&] { return t->handle() && t->handle()->pipeline()->slot()->latest() != nullptr; }, 10000);
}

// 타일 시계를 5초 넘게 민 뒤에는 무수신(T4)이 된다 — 실제 카메라는 그동안에도 화면을 보내므로,
// 무수신을 보는 시험이 아니면 새 화면을 넣고 T4 가 풀릴 때까지(조건) 기다린다.
bool refeed(TileWidget* t) {
  static int64_t shift_us = 0;
  shift_us += 3'600'000'000;  // 시각이 앞선 화면 뒤로 가도록
  for (auto f : test::makeSampleStream(nvr::Codec::H264, kW, kH, 30, 10)) {
    f.ts_us += shift_us;
    t->handle()->pipeline()->pushFrame(f);
  }
  return test::waitUntil([&] { return !t->states().count(S::T4Reconnecting); }, 10000);
}

}  // namespace

TEST_F(GridViewTest, TileStatePropertyFollowsConnectionAndRecording) {
  auto v = showGrid();  // feed 없음 = Live 인데 화면이 아직 없다
  TileWidget* t = v->tileAt(0, 0);
  EXPECT_EQ(t->objectName(), QStringLiteral("S1-10-0-0"));
  EXPECT_EQ(v->tileAt(1, 1)->objectName(), QStringLiteral("S1-10-1-1"));
  EXPECT_EQ(prop(t, "tileState"), QStringLiteral("T0"));
  EXPECT_EQ(t->property("tileStates").toStringList(), QStringList{QStringLiteral("T0")});
  EXPECT_EQ(t->messageText(), QStringLiteral("첫 I-frame 대기\n0 ms"));
  clk.advanceMs(1234);  // 경과 ms 는 타일 시계로 잰다
  EXPECT_EQ(t->messageText(), QStringLiteral("첫 I-frame 대기\n1234 ms"));
  EXPECT_EQ(t->badgeText(), QStringLiteral("… 연결 중"));
  EXPECT_EQ(t->streamText(), QStringLiteral("SUB"));
  EXPECT_TRUE(t->osdText().isEmpty());

  LiveHandle* h = t->handle();
  LiveStatus s;
  s.conn = Conn::Connecting;
  h->setStatus(s);
  EXPECT_TRUE(t->messageText().startsWith(QStringLiteral("스트림 요청\n")));

  // 첫 화면 → 연결 중이 끝난다(녹화 상태는 아직 모름 = 대표 상태 없음)
  s.conn = Conn::Live;
  h->setStatus(s);
  StreamInfo info;
  info.codec = nvr::Codec::H264;
  info.width = kW, info.height = kH;
  h->pipeline()->setStreamInfo(info);
  for (const auto& f : test::makeSampleStream(nvr::Codec::H264, kW, kH, 30, 10)) h->pipeline()->pushFrame(f);
  ASSERT_TRUE(test::waitFor([&] { return prop(t, "tileState").isEmpty(); }, 10000)) << prop(t, "tileState").toStdString();
  EXPECT_FALSE(t->messageText().contains(QStringLiteral("I-frame")));

  v->setRecording(QStringLiteral("c0"), true);
  EXPECT_EQ(prop(t, "tileState"), QStringLiteral("T1"));
  v->setRecording(QStringLiteral("c0"), false);
  EXPECT_EQ(prop(t, "tileState"), QStringLiteral("T10"));
  EXPECT_EQ(t->badgeText(), QStringLiteral("녹화 안 됨"));
  v->setRecording(QStringLiteral("c0"), true);
  v->selectCell(0, 0);
  EXPECT_EQ(prop(t, "tileState"), QStringLiteral("T2"));
  EXPECT_EQ(t->property("tileStates").toStringList(), (QStringList{QStringLiteral("T1"), QStringLiteral("T2")}));
  // 빈 칸은 대표 상태가 없다
  EXPECT_EQ(prop(v->tileAt(1, 1), "tileState"), QString());
}

TEST_F(GridViewTest, ConnectingOverTenSecondsBecomesDisconnected) {
  auto v = showGrid();  // feed 없음 = 첫 I-frame 대기(T0)
  TileWidget* t = v->tileAt(0, 0);
  ASSERT_EQ(prop(t, "tileState"), QStringLiteral("T0"));
  clk.advanceMs(TileWidget::kConnectTimeoutMs);  // 딱 10초는 아직 연결 중
  EXPECT_TRUE(t->states().count(S::T0Connecting));
  clk.advanceMs(1);
  EXPECT_TRUE(t->states().count(S::T4Reconnecting));
  // 속성은 타일의 다시 그리기 주기에 따라온다 — 조건으로 기다린다
  ASSERT_TRUE(test::waitUntil([&] { return prop(t, "tileState") == QStringLiteral("T4"); }, 10000))
      << prop(t, "tileState").toStdString();
  EXPECT_EQ(t->messageText(), QStringLiteral("연결 끊김 · 시간 초과\n10초째 연결 중"));
  EXPECT_EQ(t->badgeText(), QStringLiteral("끊김"));
  EXPECT_EQ(t->streamText(), QStringLiteral("—"));
}

TEST_F(GridViewTest, NoFrameForFiveSecondsBecomesDisconnectedThenRecovers) {
  src.feed = true;
  auto v = showGrid();
  TileWidget* t = v->tileAt(0, 0);
  ASSERT_TRUE(waitFrame(t));
  v->setRecording(QStringLiteral("c0"), true);
  ASSERT_TRUE(test::waitUntil([&] { return prop(t, "tileState") == QStringLiteral("T1"); }, 10000));
  // 넣은 화면이 다 나올 때까지 시간이 흐른다고 보고 타일 시계를 계속 민다 — 마지막 화면 뒤 5초가 지나면 끊김
  ASSERT_TRUE(test::waitUntil([&] {
    clk.advanceMs(500);
    return prop(t, "tileState") == QStringLiteral("T4");
  }, 20000)) << prop(t, "tileState").toStdString();
  EXPECT_TRUE(t->states().count(S::T1Recording));  // 녹화 표시는 서버 기준이라 그대로
  EXPECT_TRUE(t->messageText().startsWith(QStringLiteral("연결 끊김 · 무수신\n"))) << t->messageText().toStdString();
  EXPECT_EQ(t->badges().back().text, QStringLiteral("끊김"));

  // 다시 화면이 오면 바로 돌아온다(재연결 대기 없이)
  for (auto f : test::makeSampleStream(nvr::Codec::H264, kW, kH, 30, 10)) {
    f.ts_us += 60'000'000;
    t->handle()->pipeline()->pushFrame(f);
  }
  ASSERT_TRUE(test::waitUntil([&] { return prop(t, "tileState") == QStringLiteral("T1"); }, 10000))
      << prop(t, "tileState").toStdString();
}

TEST(TileStates, PrimaryOrderCoversEveryPair) {
  // 설계 문서 순서가 아니라 '급한 것 먼저' — DECISIONS.md 의 우선순위 표와 같다
  const std::vector<S> order = {S::T9DropTarget,    S::T6Forbidden,  S::T12Failover, S::T5AuthFailed,
                                S::T4Reconnecting,  S::T0Connecting, S::T3sCritical, S::T3Event,
                                S::T11RecordingGap, S::T13Locked,    S::T8DecoderOverload, S::T7MainSwitch,
                                S::T2Selected,      S::T1Recording,  S::T10NotRecording};
  ASSERT_EQ(order.size(), 15u);  // T0–T13 + T3s 모두
  for (size_t i = 0; i < order.size(); ++i) {
    EXPECT_EQ(primaryTileState({order[i]}), order[i]);
    for (size_t j = i + 1; j < order.size(); ++j)
      EXPECT_EQ(primaryTileState({order[j], order[i]}), order[i])
          << tileStateId(order[i]).toStdString() << " vs " << tileStateId(order[j]).toStdString();
  }
  const std::set<S> all(order.begin(), order.end());
  EXPECT_EQ(primaryTileState(all), S::T9DropTarget);
}

TEST_F(GridViewTest, EventBlinksThenStaysUntilCleared) {
  src.feed = true;
  auto v = showGrid();
  TileWidget* t = v->tileAt(0, 0);
  ASSERT_TRUE(waitFrame(t));
  v->setRecording(QStringLiteral("c0"), true);

  v->flashEvent(QStringLiteral("c0"), QStringLiteral("모션"), clk.wall);
  EXPECT_EQ(prop(t, "tileState"), QStringLiteral("T3"));
  EXPECT_TRUE(t->eventBorderShown());
  // 1초 주기로 깜박인다(0.5초 꺼졌다 다시 켜진다) — 타일 시계로 잰다
  clk.advanceMs(500);
  EXPECT_FALSE(t->eventBorderShown());
  clk.advanceMs(500);
  EXPECT_TRUE(t->eventBorderShown());
  EXPECT_TRUE(t->states().count(S::T3Event));  // 깜박임과 상관없이 상태는 유지
  // 10초가 지나면 깜박이지 않고 확인할 때까지 켜 둔다
  clk.advanceMs(9'500);
  EXPECT_TRUE(t->eventBorderShown());
  clk.advanceMs(60'000);
  EXPECT_TRUE(t->eventBorderShown());
  ASSERT_TRUE(refeed(t));
  EXPECT_EQ(prop(t, "tileState"), QStringLiteral("T3"));
  // 캔버스 T3: 배지는 이벤트 하나(평상 REC 는 그 자리를 내준다). 녹화 상태는 지워지지 않는다(T1 그대로).
  ASSERT_EQ(t->badges().size(), 1u);
  EXPECT_EQ(t->badges()[0].icon, QStringLiteral("flag-fill"));
  EXPECT_TRUE(t->states().count(S::T1Recording));
  // 녹화 이상(공백)은 이벤트가 가리지 않는다
  v->setRecordingState(QStringLiteral("c0"), RecordingState::Gap, clk.wall);
  ASSERT_EQ(t->badges().size(), 2u);
  EXPECT_EQ(t->badges()[1].icon, QStringLiteral("warning"));
  v->setRecording(QStringLiteral("c0"), true);
  ASSERT_EQ(t->badges().size(), 1u);

  v->clearEvent(QStringLiteral("c0"));
  ASSERT_EQ(t->badges().size(), 1u);
  EXPECT_EQ(t->badges()[0].text, QStringLiteral("REC"));  // 이벤트를 지우면 REC 가 돌아온다
  EXPECT_FALSE(t->states().count(S::T3Event));
  EXPECT_FALSE(t->eventBorderShown());
  EXPECT_EQ(prop(t, "tileState"), QStringLiteral("T1"));

  // T3s: 심각 알람은 이중 테두리 + "심각". 뒤이은 정보 이벤트가 덮지 않는다.
  v->flashEvent(QStringLiteral("c0"), QStringLiteral("침입"), clk.wall, true);
  EXPECT_EQ(prop(t, "tileState"), QStringLiteral("T3s"));
  EXPECT_EQ(t->badges()[0].icon, QStringLiteral("diamond-fill"));
  EXPECT_TRUE(t->badges()[0].text.startsWith(QStringLiteral("심각 침입 "))) << t->badges()[0].text.toStdString();
  v->flashEvent(QStringLiteral("c0"), QStringLiteral("모션"), clk.wall);
  EXPECT_EQ(prop(t, "tileState"), QStringLiteral("T3s"));
  // 심각 알람도 시간이 지나 저절로 지워지지 않는다 — 확인(조치 메모 뒤 clearEvent)해야 지워진다
  clk.advanceMs(3'600'000);
  ASSERT_TRUE(refeed(t));
  EXPECT_EQ(prop(t, "tileState"), QStringLiteral("T3s"));
  v->clearEvent(QStringLiteral("c0"));
  EXPECT_EQ(prop(t, "tileState"), QStringLiteral("T1"));
}

TEST_F(GridViewTest, RecordingGapCountsUpAndFailoverRechecks) {
  src.feed = true;
  auto v = showGrid();
  TileWidget* t = v->tileAt(0, 0);
  ASSERT_TRUE(waitFrame(t));

  v->setRecordingState(QStringLiteral("c0"), RecordingState::Gap, clk.wall - 12'000'000);
  EXPECT_EQ(prop(t, "tileState"), QStringLiteral("T11"));
  ASSERT_EQ(t->badges().size(), 1u);
  EXPECT_EQ(t->badges()[0].icon, QStringLiteral("warning"));  // ⚠ 녹화 공백(▲ 주의와 다른 모양)
  EXPECT_EQ(t->badgeText(), QStringLiteral("녹화 공백 12초"));
  clk.advanceMs(3'000);  // 경과 초가 늘어난다
  EXPECT_EQ(t->badgeText(), QStringLiteral("녹화 공백 15초"));
  // 공백이 이어지면 시작 시각을 지킨다 — 경과 초가 0 으로 돌아가지 않는다
  v->setRecordingState(QStringLiteral("c0"), RecordingState::Gap);
  EXPECT_EQ(t->badgeText(), QStringLiteral("녹화 공백 15초"));

  // T12: 마지막 화면 · "확인 중", 끝나면 녹화 상태를 다시 받을 때까지 모름
  v->setRecording(QStringLiteral("c0"), true);
  v->setFailover(true);
  EXPECT_EQ(prop(t, "tileState"), QStringLiteral("T12"));
  EXPECT_EQ(t->badgeText(), QStringLiteral("… 확인 중"));
  EXPECT_EQ(t->messageText(), QStringLiteral("서버 전환 중\n정지 화면"));
  EXPECT_EQ(t->messageIcon(), QStringLiteral("arrows-clockwise"));
  EXPECT_EQ(t->streamText(), QStringLiteral("SUB"));
  model.setCellCamera(tab, 1, 1, QStringLiteral("c3"));  // 전환 중에 새로 놓은 칸도 T12
  EXPECT_EQ(prop(v->tileAt(1, 1), "tileState"), QStringLiteral("T12"));
  v->setFailover(false);
  EXPECT_EQ(t->recordingState(), RecordingState::Unknown);
  EXPECT_EQ(t->badgeText(), QStringLiteral("녹화 상태 모름"));
  v->setRecording(QStringLiteral("c0"), true);
  EXPECT_EQ(prop(t, "tileState"), QStringLiteral("T1"));
}

TEST_F(GridViewTest, LockKeepsDisplayButBlocksOperations) {
  src.feed = true;
  auto v = showGrid();
  ASSERT_TRUE(waitFrame(v->tileAt(0, 0)));
  v->setFocus();
  v->setRecording(QStringLiteral("c0"), true);
  v->selectCell(0, 1);
  v->setTileLocked(true);
  for (TileWidget* t : v->tiles()) EXPECT_TRUE(t->states().count(S::T13Locked)) << t->objectName().toStdString();
  EXPECT_TRUE(v->tileAt(0, 0)->states().count(S::T1Recording));  // 표시는 그대로
  EXPECT_EQ(prop(v->tileAt(0, 0), "tileState"), QStringLiteral("T13"));

  // 선택 · 키 · 최대화 · 끌어 놓기 · 칸 편집을 막는다
  QTest::mouseClick(v.get(), Qt::LeftButton, Qt::NoModifier, center(*v, 0, 0));
  QTest::keyClick(v.get(), Qt::Key_Down);
  QTest::keyClick(v.get(), Qt::Key_Return);
  EXPECT_EQ(v->currentCell(), QPoint(1, 0));
  EXPECT_FALSE(v->maximizedCell());
  std::unique_ptr<QMimeData> mime(layout::makeCameraMime({QStringLiteral("x")}));
  EXPECT_FALSE(drop(*v, center(*v, 1, 1), mime.get()));
  EXPECT_FALSE(v->tileAt(1, 1)->states().count(S::T9DropTarget));
  EXPECT_FALSE(cell(1, 1).camera);
  v->clearSelected();
  EXPECT_EQ(cell(0, 1).camera, QStringLiteral("c1"));

  v->setTileLocked(false);
  EXPECT_FALSE(v->tileAt(0, 0)->states().count(S::T13Locked));
  QTest::mouseClick(v.get(), Qt::LeftButton, Qt::NoModifier, center(*v, 0, 0));
  EXPECT_EQ(v->currentCell(), QPoint(0, 0));
}

TEST_F(GridViewTest, EmptyTabShowsGuideWithEditAndClose) {
  auto v = showGrid(false);
  auto* card = v->findChild<QWidget*>(QStringLiteral("S1-13"));
  ASSERT_NE(card, nullptr);
  EXPECT_TRUE(card->isVisible());
  EXPECT_EQ(card->geometry().center(), v->rect().center());
  auto* edit = v->findChild<QPushButton*>(QStringLiteral("S1-13-edit"));
  auto* close = v->findChild<QPushButton*>(QStringLiteral("S1-13-close"));
  ASSERT_TRUE(edit && close);
  EXPECT_EQ(edit->text(), QStringLiteral("분할 편집"));
  EXPECT_FALSE(close->isEnabled());  // 마지막 탭은 닫지 않는다

  QSignalSpy spy(v.get(), &GridView::gridEditRequested);
  QTest::mouseClick(edit, Qt::LeftButton);
  ASSERT_EQ(spy.size(), 1);
  EXPECT_EQ(spy[0][0].toString(), tab);
  EXPECT_FALSE(v->currentCell());  // 카드를 눌러도 아래 칸을 고르지 않는다

  // 칸에 카메라가 들어가면 숨고, 다시 비면 돌아온다
  model.setCellCamera(tab, 0, 0, QStringLiteral("c0"));
  EXPECT_FALSE(card->isVisible());
  model.clearCell(tab, 0, 0);
  EXPECT_TRUE(card->isVisible());

  model.addTab(QStringLiteral("B"));
  EXPECT_TRUE(close->isEnabled());
  QTest::mouseClick(close, Qt::LeftButton);
  EXPECT_EQ(model.tab(tab), nullptr);
}

TEST_F(GridViewTest, PaintsCanvasBordersOverVideo) {
  src.feed = true;
  auto v = showGrid();
  TileWidget* t = v->tileAt(0, 0);
  ASSERT_TRUE(waitFrame(t));
  const int mid = t->height() / 2;
  auto px = [&](int x, int y) { return t->grab().toImage().pixelColor(x, y); };

  // 상단 띠는 vov 바탕 — 영상 위 색은 영상 고정색만
  t->setSelected(true);
  EXPECT_EQ(px(0, mid), QColor(Qt::black));
  EXPECT_EQ(px(1, mid), ui::videoColor(u"vac"));
  t->setSelected(false);

  v->flashEvent(QStringLiteral("c0"), QStringLiteral("모션"), clk.wall);
  ASSERT_TRUE(t->eventBorderShown());  // 막 난 이벤트는 깜박임의 켜진 쪽
  EXPECT_EQ(px(0, mid), ui::videoColor(u"vevl"));
  EXPECT_EQ(px(1, mid), ui::videoColor(u"vevl"));  // 2px
  clk.advanceMs(500);                              // 꺼진 쪽 — 이벤트 테두리가 없다
  EXPECT_NE(px(0, mid), ui::videoColor(u"vevl"));
  v->clearEvent(QStringLiteral("c0"));

  // T3s: 빨강 1px 이중선(사이 1px 은 영상)
  v->flashEvent(QStringLiteral("c0"), QStringLiteral("침입"), clk.wall, true);
  EXPECT_EQ(px(0, mid), ui::videoColor(u"vrecl"));
  EXPECT_NE(px(1, mid), ui::videoColor(u"vrecl"));
  EXPECT_EQ(px(2, mid), ui::videoColor(u"vrecl"));
  v->clearEvent(QStringLiteral("c0"));

  // T11 녹화 공백 = vbl 1px, T12 서버 전환 · T8 과부하 = vwl 1px
  v->setRecordingState(QStringLiteral("c0"), RecordingState::Gap, clk.wall);
  EXPECT_EQ(px(0, mid), ui::videoColor(u"vbl"));
  v->setRecording(QStringLiteral("c0"), true);
  v->setFailover(true);
  EXPECT_EQ(px(0, mid), ui::videoColor(u"vwl"));
  v->setFailover(false);
  emit t->handle()->pipeline()->overloadChanged(true);
  EXPECT_EQ(px(0, mid), ui::videoColor(u"vwl"));
  emit t->handle()->pipeline()->overloadChanged(false);

  // T9 드롭 대상 = vac 2px 점선(왼쪽 위 모서리는 선의 첫 대시)
  t->setDropTarget(true);
  EXPECT_EQ(px(0, 0), ui::videoColor(u"vac"));
  t->setDropTarget(false);

  LiveStatus s;
  s.conn = Conn::Reconnecting;
  t->handle()->setStatus(s);
  EXPECT_EQ(px(0, mid), ui::videoColor(u"vbl"));

  // 테마를 바꿔도 영상 위 색은 그대로
  ui::ThemeManager::instance().setTheme(ui::Theme::Light);
  EXPECT_EQ(px(0, mid), ui::videoColor(u"vbl"));
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);

  // 그리기 스모크: 좁은 칸(기호만) · 넓은 칸 모두 그린다
  model.setGridSize(tab, 8, 8);
  for (TileWidget* tile : v->tiles()) EXPECT_FALSE(tile->grab().isNull());
}

// Tile 캔버스 보드처럼 T0–T13 을 한 장에 그린다. NVR_TILE_GALLERY(폴더)가 있으면 tile-gallery.png 로 남긴다 —
// scripts/e2e-compare.ps1 -Board Tile -Client <그 파일> 로 캔버스와 나란히 놓는다.
TEST_F(GridViewTest, StateGalleryCoversEveryState) {
  // 캔버스 Tile 보드: 위 AppBar(active none · crumb "공용 부품 · 타일 상태") → 안쪽 20 24 28 → 제목 줄(17 600 ·
  // "T0–T13" 12 tx3 · ? 타일 상태 규칙) → 4열 격자(간격 18): 타일 160 · 캡션 줄(id 고정폭 11 tx3 · 이름 13 600 · ?) · 요약 12 tx3
  QWidget board;
  board.setObjectName(QStringLiteral("tileBoard"));
  board.resize(1440, 1300);
  board.setAutoFillBackground(true);
  QPalette pal = board.palette();
  pal.setColor(QPalette::Window, ui::ThemeManager::instance().color(u"bg"));
  board.setPalette(pal);
  auto* page = new QVBoxLayout(&board);
  page->setContentsMargins(0, 0, 0, 0);
  page->setSpacing(0);
  auto* bar = new ui::AppBar(&board);
  bar->setTitle(QStringLiteral("NVR Client"));
  bar->setCrumb(QStringLiteral("공용 부품 · 타일 상태"));
  bar->setUser(QStringLiteral("admin"));
  bar->setWorkspaceSegmentVisible(false);
  {
    // 캔버스 AppBar '이 PC' 값(CPU 18 · GPU 31 · RAM 39 · 디스크 62 · NET 312M)
    ResourceSnapshot res;
    const std::pair<ResourceKind, double> vals[] = {{ResourceKind::Cpu, 18}, {ResourceKind::Gpu, 31}, {ResourceKind::Ram, 39},
                                                    {ResourceKind::Disk, 62}, {ResourceKind::Net, 31}};
    for (const auto& [k, p] : vals) {
      ResourceMetric m;
      m.kind = k;
      m.percent = p;
      if (k == ResourceKind::Net) m.value = QStringLiteral("312M");
      res.metrics << m;
    }
    bar->setResources(res);
  }
  page->addWidget(bar);
  auto* outer = new QVBoxLayout;
  outer->setContentsMargins(24, 20, 24, 28);
  outer->setSpacing(16);
  page->addLayout(outer, 1);
  auto* head = new QHBoxLayout;
  head->setSpacing(8);
  auto* heading = new QLabel(QStringLiteral("카메라 타일 상태"), &board);
  heading->setFont(ui::uiFont(17, QFont::DemiBold));
  head->addWidget(heading);
  auto* range = new QLabel(QStringLiteral("T0–T13"), &board);
  range->setFont(ui::uiFont(12));
  range->setProperty("note", true);
  head->addWidget(range);
  auto* rules = new ui::HelpButton(
      QStringLiteral("타일 상태 규칙"),
      QStringLiteral("라이브 · 재생 · 알람 · 분리 창 모든 곳에서 같은 표기를 씁니다. 색만으로 구분하지 않고 글자 · 기호를 함께 씁니다."),
      QStringLiteral("영상 위의 글자 · 배지 · 테두리는 테마와 상관없이 어두운 고정색(디자인 시스템 '영상 고정색' --v*)입니다. "
                     "글자는 늘 --vov 바탕 위에 둡니다(밝은 영상에서도 읽히게). 고밀도 그리드(8×8, 1080p 에서 칸 약 240×135px)에서는 "
                     "이름을 줄이고 상태 기호만 남깁니다. 심각도 기호 = ◆ 심각 · ▲ 주의 · ● 정보."),
      &board);
  rules->setObjectName(QStringLiteral("tileRulesHelp"));
  head->addWidget(rules);
  head->addStretch(1);
  outer->addLayout(head);
  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(18);
  grid->setVerticalSpacing(18);
  outer->addLayout(grid);
  outer->addStretch(1);

  // 캔버스 Tile 보드의 T(id, 이름, {short, rule, more}) 그대로
  struct Item {
    QString id, name, note, rule, more;
    TileWidget* tile = nullptr;
    ui::HelpButton* help = nullptr;
  };
  std::vector<Item> items = {
      {"T0", "연결 중", "단계 · 경과 ms",
       "영상을 연 뒤 첫 I-frame 이 올 때까지의 상태입니다. 단계 이름과 경과 시간을 보여 끊김(T4)과 구분합니다.",
       "단계 = 세션 열기 → 스트림 요청 → 첫 I-frame 대기. 10초가 넘으면 T4 로 바뀝니다."},
      {"T1", "정상 · 녹화 중", "● REC = 세그먼트 닫힘 확인",
       "● REC 는 녹화 채널이 최근 N초 안에 세그먼트를 실제로 닫았을 때만 켭니다.",
       "서버가 보내는 recording_state(recording · not_recording · gap)로만 판단하고, 카메라 연결 상태와는 따로 봅니다. 연결만 됐으면 T10."},
      {"T2", "선택됨", "파란 2px 테두리", "방향키 · PTZ · 오디오 · 단축키가 향하는 칸입니다.", "방향키로 이동, Enter 최대화, Esc 복원."},
      {"T3", "이벤트", "주황 2px + ⚑ 유형 · 시각",
       "이벤트가 나면 10초 깜박인 뒤 유지합니다(1초 주기 · 움직임 줄이기 설정이면 깜박이지 않고 3px 로 10초). 정보 이벤트는 확인하면 사라집니다.",
       "알람에 연결된 이벤트는 조치 메모를 적어야 확인됩니다(S1-14 · S16)."},
      {"T3s", "심각 알람", "빨강 이중 테두리 + ◆ 심각",
       "심각 알람은 테두리 색에 더해 이중 테두리와 ◆ 심각 글자로 이벤트(T3)와 구분합니다.",
       "적색약 관제사도 구분할 수 있도록 색만 쓰지 않습니다. 조치 메모 없이 지울 수 없습니다. 화면 전환은 지정한 알람 모니터로, 없으면 주 창 팝업."},
      {"T4", "연결 끊김 · 재연결 중", "원인 · 회차 · 다음 시도",
       "원인 분류(network · auth · timeout …)와 재연결 회차 · 다음 시도를 보여 줍니다. 마지막 프레임을 흐리게 유지합니다.",
       "RTSP 무수신 5초면 끊김으로 봅니다. 녹화 공백 경보 시각도 같이 남깁니다."},
      {"T5", "인증 실패", "재시도 멈춤 · 5분 대기", "401 이 3번 이어지면 카메라 계정 잠김을 막으려고 재시도를 멈춥니다.",
       "관리자에게만 [계정 수정] 이 보입니다."},
      {"T6", "권한 없음", "영상 요청 안 함", "공유 레이아웃에 있지만 권한이 없는 칸입니다. 영상 요청 자체를 하지 않습니다.", ""},
      {"T7", "메인 자동 전환", "MAIN 배지 · 전환 중 이전 화면 유지", "1분할 · 전체 화면 · 큰 병합 칸이면 녹화 채널(메인)로 바꿉니다.",
       "전환하는 동안 이전 화면을 유지합니다(R20 스트림 사다리)."},
      {"T8", "디코더 과부하", "I-ONLY · 자동 복귀", "클라이언트가 스스로 낮춘 품질을 숨기지 않습니다.",
       "부하가 내려가면 자동으로 원래 품질로 돌아갑니다."},
      {"T9", "드롭 대상", "파란 점선", "끄는 중 마우스 아래 칸입니다. 놓으면 배치되고 자동 저장됩니다.",
       "이미 카메라가 있으면 바꾸기, Shift 를 누르면 자리 교환. 10초 동안 되돌리기(Ctrl+Z)."},
      {"T10", "녹화 안 됨", "연결됨 · 저장 안 됨",
       "영상은 들어오지만 최근 N초 안에 닫힌 세그먼트가 없는 상태입니다. 보이는데 저장되지 않는 가장 큰 사고라 따로 표시합니다.",
       "상태 표시줄의 녹화 n/N 은 이 기준으로 셉니다(연결 수와 따로). 원인은 시스템 상태(S18)와 카메라 설정(S10)에서 봅니다."},
      {"T11", "녹화 공백", "⚠ + 경과 초", "녹화 중이던 채널의 세그먼트가 끊긴 상태입니다. 경과 시간을 올려 셉니다.",
       "이 구간은 재생 레인에 장애 공백(⚠ 빗금)으로 남습니다."},
      {"T12", "서버 전환 중", "정지 화면 · 상단 배너와 함께",
       "Active 노드가 넘어가는 동안 마지막 프레임을 멈추고 상단 배너와 같이 보여 줍니다. 전환 뒤 자동으로 다시 엽니다.",
       "세션 재개 자격으로 새 노드에 자동 재로그인하므로 로그인 화면으로 가지 않습니다. REC 는 새 노드가 녹화를 확인할 때까지 확인 중으로 둡니다."},
      {"T13", "조작 잠금", "영상 · 알람 유지 · 조작만 막음",
       "관제석이 조작 잠금 중입니다. 영상 · REC · 이벤트 표시는 그대로이고, 선택 · PTZ · 끌어 놓기 · 확인만 막습니다.",
       "해제는 비밀번호 재입력. 사무실 PC 는 화면 잠금(S0)으로 동작합니다."},
  };
  // 캔버스의 OSD 시각(2026-10-23 14:32:07 KST)에 맞춰 시험 영상의 시각을 옮긴다
  const int64_t base_us =
      QDateTime(QDate(2026, 10, 23), QTime(5, 32, 7), QTimeZone::UTC).toMSecsSinceEpoch() * 1000;
  auto frames = test::makeSampleStream(nvr::Codec::H264, 640, 360, 30, 10);
  for (auto& f : frames) f.ts_us += base_us;

  for (size_t i = 0; i < items.size(); ++i) {
    auto* box = new QWidget(&board);
    auto* col = new QVBoxLayout(box);
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(6);
    auto* tile = new TileWidget(box);
    tile->setClock(clk.tileClock());
    tile->setFixedHeight(160);
    col->addWidget(tile);
    auto* caption = new QHBoxLayout;
    caption->setSpacing(8);
    auto* id = new QLabel(items[i].id, box);
    id->setFont(ui::monoFont(11));
    id->setProperty("note", true);
    caption->addWidget(id);
    auto* name = new QLabel(items[i].name, box);
    name->setFont(ui::uiFont(13, QFont::DemiBold));
    caption->addWidget(name, 1);
    auto* help = new ui::HelpButton(items[i].id + QLatin1Char(' ') + items[i].name, items[i].rule, items[i].more, box);
    help->setObjectName(QStringLiteral("tileHelp_") + items[i].id);
    caption->addWidget(help);
    col->addLayout(caption);
    auto* note = new QLabel(items[i].note, box);
    note->setFont(ui::uiFont(12));
    note->setProperty("note", true);
    col->addWidget(note);
    grid->addWidget(box, static_cast<int>(i / 4), static_cast<int>(i % 4));
    items[i].tile = tile;
    items[i].help = help;
  }
  auto camCell = [](const char* camera) {
    layout::Cell c;
    c.camera = camera;
    return c;
  };
  // 상태별로 타일을 만든다 — 영상이 필요한 것은 같은 시험 영상을 넣는다
  auto live = [&](TileWidget* t, LiveStatus s, bool feed) {
    t->setCell(camCell("cam"));
    t->setLabel({QStringLiteral("정문 PTZ-01"), {}, true});
    auto* h = new LiveHandle(t);
    if (feed) {
      StreamInfo info;
      info.codec = nvr::Codec::H264;
      info.width = 640, info.height = 360;
      h->pipeline()->setStreamInfo(info);
      for (const auto& f : frames) h->pipeline()->pushFrame(f);
    }
    h->setStatus(s);
    t->setHandle(h);
    return h;
  };
  // 서버가 알려 주는 fps(S1-10 "스트림 SUB/MAIN · 해상도 · fps") — 보조 15 · 메인 30, I-frame 전용(T8)은 GOP 1초라 1
  LiveStatus on;
  on.conn = Conn::Live;
  on.video_size = QSize(640, 360);
  on.fps = 15;
  auto at = [&](const char* id) {
    for (auto& it : items)
      if (it.id == QLatin1String(id)) return it.tile;
    return static_cast<TileWidget*>(nullptr);
  };
  for (const char* id : {"T1", "T2", "T3", "T3s", "T10", "T11", "T12", "T13"}) live(at(id), on, true);
  LiveStatus i_only = on;
  i_only.fps = 1;
  live(at("T8"), i_only, true);
  LiveStatus main = on;
  main.main_stream = true;
  main.video_size = QSize(2560, 1440);
  main.fps = 30;
  live(at("T7"), main, true);
  for (const char* id : {"T4", "T5"}) live(at(id), on, true);
  at("T6")->setCell(camCell("cam"));
  at("T6")->setLabel({QStringLiteral("정문 PTZ-01"), {}, false});
  at("T9")->setDropTarget(true);

  board.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&board));
  for (auto& it : items)
    if (it.tile->handle()) ASSERT_TRUE(waitFrame(it.tile)) << it.id.toStdString();
  LiveStatus connecting;
  connecting.conn = Conn::Live;  // STREAM_INFO 는 왔고 첫 I-frame 대기
  live(at("T0"), connecting, false);
  for (const char* id : {"T1", "T2", "T3", "T3s", "T7", "T8", "T13"}) at(id)->setRecording(true);
  at("T10")->setRecording(false);
  at("T11")->setRecordingState(RecordingState::Gap, clk.wall - 12'000'000);
  at("T2")->setSelected(true);
  at("T12")->setFailover(true);
  at("T13")->setLocked(true);
  emit at("T8")->handle()->pipeline()->overloadChanged(true);
  LiveStatus lost;
  lost.conn = Conn::Reconnecting;
  lost.attempt = 3;
  lost.next_retry_us = clk.mono + 8'000'000;
  at("T4")->handle()->setStatus(lost);
  LiveStatus auth;
  auth.conn = Conn::AuthFailed;
  auth.next_retry_us = clk.mono + 300'000'000;
  at("T5")->handle()->setStatus(auth);
  const int64_t event_us = QDateTime(QDate(2026, 10, 23), QTime(5, 32, 7), QTimeZone::UTC).toMSecsSinceEpoch() * 1000;
  at("T3")->flashEvent(QStringLiteral("모션"), event_us);
  at("T3s")->flashEvent(QStringLiteral("침입"), event_us - (27 * 60 - 5) * 1'000'000LL, true);  // 14:05:12(캔버스)
  clk.advanceMs(320);  // 캔버스 T0 "첫 I-frame 대기 320 ms"(이벤트는 아직 깜박임의 켜진 쪽 · 공백 12초 그대로)

  QApplication::processEvents();
  for (const auto& it : items) {
    EXPECT_EQ(prop(it.tile, "tileState"), it.id) << it.id.toStdString();
    EXPECT_TRUE(it.tile->property("tileStates").toStringList().contains(it.id)) << it.id.toStdString();
  }
  // 상태마다 따로 그려 본다(offscreen) — 빈 그림이 아니고, 정해진 테두리 색이 왼쪽 가장자리에 있다
  const std::map<QString, QColor> edge = {
      {"T2", QColor(Qt::black)},       {"T3", ui::videoColor(u"vevl")}, {"T3s", ui::videoColor(u"vrecl")},
      {"T4", ui::videoColor(u"vbl")},  {"T5", ui::videoColor(u"vbl")},  {"T8", ui::videoColor(u"vwl")},
      {"T11", ui::videoColor(u"vbl")}, {"T12", ui::videoColor(u"vwl")},
  };
  for (const auto& it : items) {
    const QImage img = it.tile->grab().toImage();
    ASSERT_FALSE(img.isNull()) << it.id.toStdString();
    if (const auto e = edge.find(it.id); e != edge.end())
      EXPECT_EQ(img.pixelColor(0, img.height() / 2), e->second) << it.id.toStdString();
  }
  // 캔버스 글 그대로
  EXPECT_EQ(at("T4")->messageText(), QStringLiteral("연결 끊김 · 3회차\n8초 후 재시도"));
  EXPECT_EQ(at("T5")->messageText(), QStringLiteral("카메라 인증 실패\n5분 대기"));
  EXPECT_EQ(at("T0")->messageText(), QStringLiteral("첫 I-frame 대기\n320 ms"));
  for (TileWidget* t : {at("T0"), at("T3"), at("T3s"), at("T11")}) t->update();  // 가짜 시계를 옮겼으니 다시 그린다
  EXPECT_EQ(at("T8")->messageText(), QStringLiteral("I-frame 전용 표시 중"));
  EXPECT_EQ(at("T8")->streamText(), QStringLiteral("I-ONLY 1fps"));  // 스스로 낮춘 품질 — 낮은 fps 를 숨기지 않는다
  EXPECT_EQ(at("T8")->badgeText(), QStringLiteral("REC"));
  EXPECT_EQ(at("T1")->streamText(), QStringLiteral("SUB 640×360 · 15fps"));
  EXPECT_EQ(at("T7")->streamText(), QStringLiteral("MAIN 2560×1440 · 30fps · 자동"));
  // T3 · T3s: 배지는 이벤트 하나(평상 REC 는 그 자리를 내준다)
  EXPECT_EQ(at("T3")->badgeText(), QStringLiteral("모션 14:32:07"));
  EXPECT_EQ(at("T3s")->badgeText(), QStringLiteral("심각 침입 14:05:12"));
  EXPECT_EQ(at("T13")->badgeText(), QStringLiteral("REC"));
  // T8: 가운데 안내 띠가 위아래 띠 사이 폭 전체를 vov 로 덮는다(캔버스 inset 28px 0 22px) — 글에서 먼 양 끝도 어둡다
  {
    const QImage img = at("T8")->grab().toImage();
    const int y = img.height() / 2;
    for (int x : {6, img.width() - 6})
      EXPECT_LT(img.pixelColor(x, y).lightness(), 60) << "T8 band x=" << x;
  }

  // 제목 줄 ? + 타일마다 ? (캔버스 Help — 제목 "T0 연결 중" · 안내 = 규칙 · 자세히 = 더 보기)
  EXPECT_EQ(board.findChildren<ui::HelpButton*>().size(), items.size() + 1);
  EXPECT_NE(board.findChild<ui::HelpButton*>(QStringLiteral("tileRulesHelp")), nullptr);
  for (const auto& it : items) {
    ASSERT_NE(it.help, nullptr) << it.id.toStdString();
    EXPECT_EQ(it.help->accessibleName(), it.id + QLatin1Char(' ') + it.name + QStringLiteral(" 도움말"));
    EXPECT_EQ(it.help->size(), QSize(18, 18)) << it.id.toStdString();  // 이름을 바꿔도 ? 모양(18 원) 그대로
  }
  items[0].help->click();
  ASSERT_NE(items[0].help->popup(), nullptr);
  EXPECT_EQ(items[0].help->popup()->findChild<QLabel*>(QStringLiteral("helpTitle"))->text(), QStringLiteral("T0 연결 중"));
  EXPECT_EQ(items[0].help->popup()->findChild<QLabel*>(QStringLiteral("helpBody"))->text(), items[0].rule);
  EXPECT_EQ(items[0].help->popup()->findChild<QLabel*>(QStringLiteral("helpDetail"))->text(), items[0].more);
  items[0].help->popup()->close();

  const QImage shot = board.grab().toImage();
  EXPECT_FALSE(shot.isNull());
  if (const QString dir = qEnvironmentVariable("NVR_TILE_GALLERY"); !dir.isEmpty()) {
    QDir().mkpath(dir);
    ASSERT_TRUE(shot.save(QDir(dir).filePath(QStringLiteral("tile-gallery.png"))));
  }
}
