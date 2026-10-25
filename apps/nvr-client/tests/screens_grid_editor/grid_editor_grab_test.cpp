// 그리드 편집(S2) 와이어프레임 대조용 화면 — 캔버스(GridEditor.dc.html)의 처음 상태와 같은 가짜 데이터로 1440×900 주 창에
// 편집 화면을 띄운다. NVR_TEST_GRAB_DIR=<폴더> 면 상태마다 PNG 를 남긴다(scripts/e2e-compare.ps1 -Client 로 나란히 비교).
// 폴더가 없어도 같은 화면을 띄워 모양의 계약(요소 · 글 · 상태 기호)과 픽셀 계약(패널 머리 선 · 칩 바탕 · 알림 자리)을 단언한다.
//   s2-start.png        — 캔버스 처음 상태(오른쪽 아래 2×2 자리 선택)          -State 없음
//   s2-merged.png       — 병합 뒤 되돌리기 알림                                 -State '{"merges":[[0,0,2,2],[2,2,2,2]],"hist":[…],"sel":[],"toast":"…"}'
//   s2-confirm.png      — 병합 → 알림 ✕ → [취소] → 확인 줄                      -State '{… "toast":"","confirm":true}'
//   s2-confirm-light.png — 같은 상태 밝은 테마                                 -State '{… "theme":"light"}'
#include <algorithm>
#include <cstdlib>

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QImage>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QTest>
#include <QTimer>
#include <QToolButton>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "common/json_util.h"
#include "common/layout_remote.h"
#include "layout/layout_model.h"
#include "layout/layout_sync.h"
#include "screens/grid_editor/grid_canvas.h"
#include "screens/grid_editor/grid_editor.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "support/qt_test_util.h"
#include "ui/app_bar.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::grid_editor;
using nlohmann::json;

namespace {

// 캔버스 renderVals 의 camNames — 카메라 id 를 이름과 같게 두어 REST 없이도 이름이 보이게 한다
const char* const kCams[] = {"정문 PTZ-01",    "BulletCam1",      "DomeCam3",        "로비 DomeCam1",
                             "로비 DomeCam2",  "복도 DomeCam4",   "별관 BulletCam5", "주차 BulletCam6",
                             "주차 BulletCam7", "지하 DomeCam8", "후문 BulletCam9"};

// 서버 판을 들고 있는 가짜 원격 — put 하면 version + 1
class GrabRemote : public ILayoutRemote {
 public:
  json server = json{{"version", 0}};
  void fetch(std::function<void(LayoutRemoteResult)> done) override {
    QTimer::singleShot(0, this, [this, done] { done({LayoutRemoteResult::Status::Ok, server}); });
  }
  void put(const json& layout, int64_t, std::function<void(LayoutRemoteResult)> done) override {
    QTimer::singleShot(0, this, [this, layout, done] {
      const int64_t next = server.value("version", int64_t{0}) + 1;
      server = layout;
      server["version"] = next;
      done({LayoutRemoteResult::Status::Ok, server});
    });
  }
  bool online() const override { return true; }
};

class GridEditorGrabTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    // 탭 4개 — 정문 감시(편집 대상 · 15초) · 주차장 15초 · 야간 순찰 30초 · 본관 1층(순환 제외)
    tab = model.addTab(QStringLiteral("정문 감시"));
    model.setGridSize(tab, 4, 4);
    model.mergeCells(tab, QRect(0, 0, 2, 2));
    const QList<QPoint> anchors = {{0, 0}, {2, 0}, {3, 0}, {2, 1}, {3, 1}, {0, 2}, {1, 2}, {2, 2}, {3, 2}, {0, 3}, {1, 3}};
    for (int i = 0; i < anchors.size(); ++i)
      model.setCellCamera(tab, anchors[i].y(), anchors[i].x(), QString::fromUtf8(kCams[i]));
    model.addTab(QStringLiteral("주차장"));
    night = model.addTab(QStringLiteral("야간 순찰"));
    const QString main = model.addTab(QStringLiteral("본관 1층"));
    model.setTabInRotation(main, false);
    model.setVersion(6);
    window.resize(1440, 900);
    window.appBar()->setCrumb(QStringLiteral("관제센터 A"));
    window.appBar()->setUser(QStringLiteral("admin"));
  }

  // 설치 → 서버 판 6 을 받고 → 한 번 저장해 판 7(캔버스 "서버 버전 7 · 시각 저장") → 편집 화면
  GridEditor* open() {
    remote.server = layout::toJson(model.layout());
    sync = std::make_unique<layout::LayoutSync>(&model, &remote, QDir(test::tempDataDir()).filePath(QStringLiteral("layout.json")));
    sync->setDebounceMs(60000);
    screens::installGridEditor({nullptr, nullptr, &model, sync.get(), &registry, &window, nullptr, nullptr, &host});
    sync->start();
    EXPECT_TRUE(test::waitUntil([&] { return model.tab(tab) != nullptr && model.layout().version == 6; }, 10000));
    model.setTabDwell(night, 30);
    sync->flush();
    EXPECT_TRUE(test::waitUntil([&] { return model.layout().version == 7 && !sync->dirty(); }, 10000));
    window.show();
    EXPECT_TRUE(QTest::qWaitForWindowExposed(&window));
    host.invoke(QStringLiteral("grid.edit"), {{QStringLiteral("tab"), tab}});
    return window.findChild<GridEditor*>(QStringLiteral("S2"));
  }

  QImage grab(const QString& name) {
    QApplication::processEvents();
    const QPixmap pm = window.grab();
    const QString dir = qEnvironmentVariable("NVR_TEST_GRAB_DIR");
    if (!dir.isEmpty()) pm.save(dir + QStringLiteral("/") + name);
    return pm.toImage();
  }

  // w 안의 점 p(논리 좌표)의 창 그림 색
  static QColor pixel(const QImage& img, QWidget* w, QWidget* top, QPoint p) {
    const QPoint at = w->mapTo(top, p) * img.devicePixelRatio();
    return img.pixelColor(at);
  }

  static QColor token(const char* name) { return ui::ThemeManager::instance().color(QString::fromLatin1(name)); }

  // w 영역에서 가장 밝은 화소의 밝기(0~255) — 글자색 비교용
  static int brightest(const QImage& img, QWidget* w, QWidget* top) {
    const QRect r(w->mapTo(top, QPoint(0, 0)) * img.devicePixelRatio(), w->size() * img.devicePixelRatio());
    int best = 0;
    for (int y = r.top(); y <= r.bottom(); ++y)
      for (int x = r.left(); x <= r.right(); ++x) best = std::max(best, img.pixelColor(x, y).lightness());
    return best;
  }

  // 그림에서 color 에 가까운(채널 차 24 이하) 진한(알파 100 초과) 화소 수 — 가는 획은 가장자리가 반투명이다
  static int inkOf(const QImage& img, const QColor& color) {
    int n = 0;
    for (int y = 0; y < img.height(); ++y)
      for (int x = 0; x < img.width(); ++x) {
        const QColor c = img.pixelColor(x, y);
        n += c.alpha() > 100 && std::abs(c.red() - color.red()) <= 24 && std::abs(c.green() - color.green()) <= 24 &&
             std::abs(c.blue() - color.blue()) <= 24;
      }
    return n;
  }

  // S2-05 이름 · 머무는 시간 — 캔버스 .in: 높이 28 · 위아래 테두리 ln3 · 안 바탕 bg(지금 테마)
  void checkInputs(const QImage& img, const char* when) {
    for (const char* id : {"S2-05-name", "S2-05-dwell"}) {
      auto* w = window.findChild<QWidget*>(QString::fromLatin1(id));
      ASSERT_NE(w, nullptr) << id;
      EXPECT_EQ(w->height(), 28) << id << " " << when;
      EXPECT_EQ(pixel(img, w, &window, QPoint(w->width() / 2, 0)), token("ln3")) << id << " 위 테두리 " << when;
      EXPECT_EQ(pixel(img, w, &window, QPoint(w->width() / 2, w->height() - 1)), token("ln3")) << id << " 아래 테두리 " << when;
      EXPECT_EQ(pixel(img, w, &window, QPoint(w->width() / 2, 4)), token("bg")) << id << " 바탕 " << when;
      EXPECT_EQ(pixel(img, w, &window, QPoint(w->width() / 2, w->height() - 5)), token("bg")) << id << " 바탕(아래) " << when;
    }
    // 콤보 오른쪽 ⌄(caret-down, tx3) — 상자를 칠해도 화살표가 남아 있어야 콤보로 보인다
    auto* dwell = window.findChild<QWidget*>(QStringLiteral("S2-05-dwell"));
    const QColor tx3 = token("tx3");
    bool arrow = false;
    for (int y = 6; y < dwell->height() - 6 && !arrow; ++y)
      for (int x = dwell->width() - 26; x < dwell->width() - 6 && !arrow; ++x) {
        const QColor c = pixel(img, dwell, &window, QPoint(x, y));
        arrow = std::abs(c.red() - tx3.red()) <= 40 && std::abs(c.green() - tx3.green()) <= 40 && std::abs(c.blue() - tx3.blue()) <= 40;
      }
    EXPECT_TRUE(arrow) << "머무는 시간 화살표 " << when;
  }

  layout::LayoutModel model;
  GrabRemote remote;
  std::unique_ptr<layout::LayoutSync> sync;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host{&window, &registry};
  QString tab, night;
};

}  // namespace

TEST_F(GridEditorGrabTest, CanvasStartStateAndToastAndConfirm) {
  GridEditor* e = open();
  ASSERT_NE(e, nullptr);
  const auto find = [e](const char* name) { return e->findChild<QWidget*>(QString::fromLatin1(name)); };
  // 캔버스 처음 상태: 오른쪽 아래 2×2 자리 선택
  e->canvas()->selectArea(QRect(2, 2, 2, 2));
  EXPECT_EQ(e->findChild<QLabel*>(QStringLiteral("S2-03-count"))->text(), QStringLiteral("선택 4칸"));
  EXPECT_EQ(e->findChild<QLabel*>(QStringLiteral("S2-08-summary"))->text(), QStringLiteral("4×4 · 칸 13 · 병합 1"));
  EXPECT_EQ(e->canvas()->cellWidget(3, 3)->accessibleName(), QStringLiteral("4행 4열 칸 · 빈 칸 · 선택됨"));
  // 위치 "관제센터 A › 그리드 편집" · 서버 버전 "✓ 서버 버전 7 · HH:MM 저장"
  EXPECT_EQ(window.appBar()->findChild<QLabel*>(QStringLiteral("appCrumb"))->text(), QStringLiteral("관제센터 A › 그리드 편집"));
  const QString version = e->findChild<QLabel*>(QStringLiteral("S2-08-version"))->text();
  EXPECT_TRUE(QRegularExpression(QStringLiteral("^서버 버전 7 · \\d\\d:\\d\\d 저장$")).match(version).hasMatch()) << version.toStdString();
  // 탭 칩은 알약(높이 20)
  EXPECT_EQ(find("S2-08-tab")->height(), 20);
  QImage img = grab(QStringLiteral("s2-start.png"));

  // 패널 머리 선(캔버스 .ph border-bottom · 둘째 구역부터 border-top) — 픽셀로 확인한다
  const QColor ln = token("ln");
  for (const char* id : {"S2-01-head", "S2-05", "S2-06", "S2-07-head"}) {
    QWidget* h = find(id);
    ASSERT_NE(h, nullptr) << id;
    EXPECT_EQ(pixel(img, h, &window, QPoint(h->width() / 2, h->height() - 1)), ln) << id << " 아래 선";
  }
  for (const char* id : {"S2-06", "S2-07-head"}) {
    QWidget* h = find(id);
    EXPECT_EQ(pixel(img, h, &window, QPoint(h->width() / 2, 0)), ln) << id << " 위 선";
  }
  QWidget* foot = find("S2-08-foot");
  EXPECT_EQ(pixel(img, foot, &window, QPoint(foot->width() / 2, 0)), ln) << "서버 버전 위 선";
  // S2-05 이름 · 머무는 시간 = 캔버스 .in(bg 바탕 · ln3 테두리 · 높이 28) — 콤보가 Fusion 기본 모양이던 것
  checkInputs(img, "어두운 테마");
  // 서버 버전 ✓ 는 가는 체크(속이 찬 원이 아님): 기호 가운데는 비어 있고(pn) 체크 획에 okt 가 있다
  {
    auto* icon = e->findChild<QLabel*>(QStringLiteral("S2-08-version-icon"));
    EXPECT_EQ(icon->property("icon").toString(), QStringLiteral("check"));
    const QImage glyph = icon->pixmap().toImage();
    EXPECT_EQ(glyph.pixelColor(glyph.width() / 2, glyph.height() / 5).alpha(), 0) << "✓ 위쪽 가운데는 비어 있다";
    EXPECT_GT(inkOf(glyph, token("okt")), 0);
  }
  // 선택 해제(S2-04-clear) — 0칸이어도 켜짐(캔버스 clearSel). 잠기면 꺼지고 글자가 흐려진다(비활성 + 표시)
  {
    auto* clear = e->findChild<QPushButton*>(QStringLiteral("S2-04-clear"));
    e->canvas()->clearSelection();
    ASSERT_TRUE(clear->isEnabled());
    const int on = brightest(grab(QStringLiteral("s2-clear-on.png")), clear, &window);
    e->setServerSwitching(true);
    ASSERT_FALSE(clear->isEnabled());
    const int off = brightest(grab(QStringLiteral("s2-clear-off.png")), clear, &window);
    EXPECT_LT(off, on - 40) << "비활성 선택 해제가 켜진 것처럼 보인다 on=" << on << " off=" << off;
    e->setServerSwitching(false);
    e->canvas()->selectArea(QRect(2, 2, 2, 2));
  }

  // 병합 → 되돌리기 알림(그리드 아래 가운데 · 오른쪽 패널 바닥을 가리지 않는다) · 숨김 칩(wb 바탕 · wl 테두리)
  e->mergeSelection();
  ASSERT_NE(e->lastToast(), nullptr);
  EXPECT_EQ(e->lastToast()->text(), QStringLiteral("2×2 로 병합함 · 카메라 1대 숨김"));
  img = grab(QStringLiteral("s2-merged.png"));
  QWidget* toast = find("S2-toast");
  const QRect toast_box(toast->mapTo(&window, QPoint(0, 0)), toast->size());
  const QRect foot_box(foot->mapTo(&window, QPoint(0, 0)), foot->size());
  const QRect grid_box(e->canvas()->mapTo(&window, QPoint(0, 0)), e->canvas()->size());
  EXPECT_FALSE(toast_box.intersects(foot_box));
  EXPECT_GT(toast_box.top(), grid_box.bottom());
  EXPECT_LE(std::abs(toast_box.center().x() - grid_box.center().x()), 1);
  // [되돌리기] 는 테두리 있는 작은 보조 버튼(높이 24), ✕ 는 24 정사각
  QWidget* undo = find("S2-toast-undo");
  EXPECT_EQ(undo->height(), 24);
  EXPECT_TRUE(undo->property("kind").toString().isEmpty());  // 보조 = 기본 모양(kind 없음) — 고스트가 아니다
  EXPECT_EQ(pixel(img, undo, &window, QPoint(0, undo->height() / 2)), token("ln2")) << "[되돌리기] 테두리";
  EXPECT_EQ(find("S2-toast-close")->size(), QSize(24, 24));
  QWidget* hidden = find("S2-08-hidden");
  ASSERT_TRUE(hidden->isVisible());
  EXPECT_EQ(e->findChild<QLabel*>(QStringLiteral("S2-08-hidden-text"))->text(), QStringLiteral("숨김 1대"));
  EXPECT_EQ(pixel(img, hidden, &window, QPoint(hidden->width() - 6, hidden->height() / 2)), token("wb")) << "숨김 칩 바탕";
  EXPECT_EQ(pixel(img, hidden, &window, QPoint(hidden->width() / 2, 0)), token("wl")) << "숨김 칩 테두리";

  // ✕ → 알림 닫힘(closeToast) → 취소 → 확인 줄 — 캔버스 {"confirm":true,"toast":""} 와 같은 판
  static_cast<QToolButton*>(find("S2-toast-close"))->click();
  EXPECT_EQ(e->lastToast(), nullptr);
  e->requestCancel();
  ASSERT_TRUE(find("S2-08-confirm")->isVisible());
  grab(QStringLiteral("s2-confirm.png"));

  ui::ThemeManager::instance().setTheme(ui::Theme::Light);
  img = grab(QStringLiteral("s2-confirm-light.png"));
  QWidget* h = find("S2-05");
  EXPECT_EQ(pixel(img, h, &window, QPoint(h->width() / 2, h->height() - 1)), token("ln")) << "밝은 테마 머리 선";
  checkInputs(img, "밝은 테마");
  // 확인 줄 · 숨김 칩의 ⚠ 는 속이 찬 삼각형(캔버스 글자 ⚠) — 기호 아래쪽 가운데 왼편이 evt 로 차 있다
  for (const char* id : {"S2-08-confirm-icon", "S2-08-hidden-icon"}) {
    auto* icon = e->findChild<QLabel*>(QString::fromLatin1(id));
    EXPECT_EQ(icon->property("icon").toString(), QStringLiteral("warning-fill")) << id;
    const QImage glyph = icon->pixmap().toImage();
    const QColor c = glyph.pixelColor(glyph.width() * 3 / 10, glyph.height() * 3 / 4);
    EXPECT_EQ(c.alpha(), 255) << id << " 속이 차 있어야 한다";
    EXPECT_EQ(c.rgb(), token("evt").rgb()) << id;
  }
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
}
