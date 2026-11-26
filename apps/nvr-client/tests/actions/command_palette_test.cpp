// src/actions 명령 팔레트 시험 — search 점수 순서 · 초성 · 입력 → Enter 실행 · 카메라/탭/화면 신호 · Esc · 최근 항목
// · 비활성 항목(이유 툴팁 · 실행 안 됨) · 결과 없음 안내 · 검색어로 열기
#include <QAction>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QSignalSpy>
#include <QTest>
#include <QTreeWidget>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "actions/command_palette.h"

using namespace nvr::client::actions;
using Kind = PaletteItem::Kind;

namespace {

PaletteItem item(const QString& title, const QString& subtitle = {}, bool enabled = true, int boost = 0) {
  PaletteItem p{Kind::Action, title, title, subtitle};
  p.enabled = enabled;
  p.boost = boost;
  return p;
}

QStringList titles(const QList<PaletteItem>& items) {
  QStringList out;
  for (const PaletteItem& p : items) out << p.title;
  return out;
}

struct PaletteTest : ::testing::Test {
  void SetUp() override {
    registerDefaults(reg);
    window.resize(1200, 800);
    window.show();
  }
  QLineEdit* input() const { return palette.findChild<QLineEdit*>("paletteInput"); }
  QTreeWidget* list() const { return palette.findChild<QTreeWidget*>("paletteList"); }
  QString row(int i) const { return list()->topLevelItem(i)->text(1); }

  ActionRegistry reg;
  QMainWindow window;
  CommandPalette palette{&reg, &window};
};

}  // namespace

TEST(PaletteSearch, ScoreTiers) {
  const QList<PaletteItem> items{
      item("Axb"),            // 퍼지
      item("zzz", "ab 부제"),  // 부제에만
      item("A B"),            // 단어 시작
      item("xxAB"),           // 부분 문자열(뒤)
      item("nothing"),
      item("abc"),            // 부분 문자열(앞)
      item("ab off", {}, false),
  };
  EXPECT_EQ(titles(search("AB", items, 50)), (QStringList{"abc", "xxAB", "A B", "Axb", "zzz", "ab off"}));
  EXPECT_EQ(search("ab", items, 2).size(), 2);
  EXPECT_EQ(search("", items, 50).size(), items.size());
  EXPECT_EQ(search("", items, 50).last().title, "ab off");  // 빈 검색어도 비활성은 뒤로

  // 같은 단계 안에서는 최근 가산이 앞선다 — 단계는 넘지 않는다
  const QList<PaletteItem> recent{item("정문 2"), item("정문 1", {}, true, 90), item("x정문", {}, true, 90)};
  EXPECT_EQ(titles(search("정문", recent, 50)), (QStringList{"정문 1", "x정문", "정문 2"}));
  // 단어 시작: "전화" → "전체 화면"
  EXPECT_EQ(titles(search("전화", {item("전화번호부"), item("전체 화면")}, 50)),
            (QStringList{"전화번호부", "전체 화면"}));
}

TEST(PaletteSearch, Choseong) {
  const QList<PaletteItem> items{item("후문"), item("주차장 입구"), item("본관 정문"), item("정문")};
  EXPECT_EQ(titles(search("ㅈㅁ", items, 50)), (QStringList{"정문", "본관 정문"}));
  EXPECT_EQ(titles(search("ㅈㅊㅈ", items, 50)), QStringList{"주차장 입구"});
  EXPECT_EQ(titles(search("정ㅁ", items, 50)), (QStringList{"정문", "본관 정문"}));
  EXPECT_EQ(titles(search("ㅈㅇ", items, 50)), QStringList{"주차장 입구"});  // 단어 시작(주 · 입)
}

TEST_F(PaletteTest, TypeAndEnterTriggersAction) {
  QAction* fullscreen = reg.action("app.fullscreen");
  QSignalSpy triggered(fullscreen, &QAction::triggered);
  palette.popup();
  ASSERT_TRUE(palette.isVisible());
  // 부모 창 위 가운데 위쪽
  const QRect host(window.mapToGlobal(QPoint(0, 0)), window.size());
  EXPECT_NEAR(palette.geometry().center().x(), host.center().x(), 2);
  EXPECT_LT(palette.geometry().top(), host.center().y());

  // 빈 입력은 자주 쓰는 동작
  EXPECT_GT(list()->topLevelItemCount(), 0);
  input()->setText("전체 화면");
  ASSERT_GT(list()->topLevelItemCount(), 0);
  EXPECT_EQ(row(0), "전체 화면");
  EXPECT_EQ(list()->topLevelItem(0)->text(0), "동작");
  EXPECT_EQ(list()->topLevelItem(0)->text(3), "F11");
  QTest::keyClick(input(), Qt::Key_Return);
  EXPECT_EQ(triggered.size(), 1);
  EXPECT_FALSE(palette.isVisible());

  // 다시 열면 입력이 비어 있고 최근 실행이 맨 위
  palette.popup();
  EXPECT_TRUE(input()->text().isEmpty());
  EXPECT_EQ(row(0), "전체 화면");
}

TEST_F(PaletteTest, KeyboardTypingAndArrows) {
  QSignalSpy merge(reg.action("grid.merge"), &QAction::triggered);
  QSignalSpy unmerge(reg.action("grid.unmerge"), &QAction::triggered);
  reg.setActiveScopes({Scope::Grid, Scope::GridEdit});  // 병합은 그리드 편집 범위(결정 G)
  palette.popup();
  QTest::keyClicks(input(), "merge");  // id 가 아니라 제목으로 찾으므로 맞는 것이 없다
  EXPECT_EQ(list()->topLevelItemCount(), 0);
  QTest::keyClick(input(), Qt::Key_Return);  // 빈 목록에서 Enter 는 아무것도 하지 않는다
  EXPECT_TRUE(palette.isVisible());

  input()->setText("병합");
  ASSERT_GE(list()->topLevelItemCount(), 2);
  EXPECT_EQ(row(0), "셀 병합 해제");  // 부분 문자열이 더 앞에 있다
  EXPECT_EQ(row(1), "선택 셀 병합");
  QTest::keyClick(input(), Qt::Key_Down);
  QTest::keyClick(input(), Qt::Key_Down);
  QTest::keyClick(input(), Qt::Key_Up);
  QTest::keyClick(input(), Qt::Key_Down);
  QTest::keyClick(input(), Qt::Key_Enter);
  EXPECT_EQ(merge.size(), 1);
  EXPECT_EQ(unmerge.size(), 0);
}

TEST_F(PaletteTest, OutOfScopeActionsSortLast) {
  // 그리드 범위가 꺼져 있으면 '탭' 동작(그리드)은 켜진 전역 동작 뒤로 간다
  palette.setTabSource([] { return QList<PaletteItem>{{Kind::Tab, "t1", "탭 하나", "라이브 탭"}}; });
  palette.popup();
  input()->setText("탭");
  ASSERT_GE(list()->topLevelItemCount(), 2);
  EXPECT_EQ(row(0), "탭 하나");
  EXPECT_EQ(list()->topLevelItem(0)->text(0), "탭");
}

TEST_F(PaletteTest, CameraAndTabChosen) {
  palette.setCameraSource([] {
    return QList<PaletteItem>{{Kind::Camera, "cam-1", "정문", "본관동"}, {Kind::Camera, "cam-2", "후문", "별관"}};
  });
  palette.setTabSource([] { return QList<PaletteItem>{{Kind::Tab, "t9", "야간 감시", "탭"}}; });
  QSignalSpy cameras(&palette, &CommandPalette::cameraChosen);
  QSignalSpy tabs(&palette, &CommandPalette::tabChosen);

  palette.popup();
  input()->setText("ㅈㅁ");
  ASSERT_GT(list()->topLevelItemCount(), 0);
  EXPECT_EQ(list()->topLevelItem(0)->text(0), "카메라");
  QTest::keyClick(input(), Qt::Key_Return);
  ASSERT_EQ(cameras.size(), 1);
  EXPECT_EQ(cameras[0][0].toString(), "cam-1");

  palette.popup();
  input()->setText("야간");
  ASSERT_GT(list()->topLevelItemCount(), 0);
  QTest::keyClick(input(), Qt::Key_Return);
  ASSERT_EQ(tabs.size(), 1);
  EXPECT_EQ(tabs[0][0].toString(), "t9");
  EXPECT_EQ(cameras.size(), 1);
}

TEST_F(PaletteTest, EscapeCloses) {
  palette.popup();
  ASSERT_TRUE(palette.isVisible());
  input()->setText("재생");
  QTest::keyClick(input(), Qt::Key_Escape);
  EXPECT_FALSE(palette.isVisible());
}

TEST_F(PaletteTest, CtrlKActionOpensPalette) {
  // app.palette 와는 만들 때 잇는다 — 고정 palette 는 registerDefaults 전에 만들어져 잇지 않았다
  CommandPalette own(&reg, &window);
  reg.action("app.palette")->trigger();
  EXPECT_TRUE(own.isVisible());
  EXPECT_FALSE(palette.isVisible());
  // 팔레트 자신은 목록에 없다
  auto* in = own.findChild<QLineEdit*>("paletteInput");
  auto* rows = own.findChild<QTreeWidget*>("paletteList");
  in->setText("명령 팔레트");
  for (int i = 0; i < rows->topLevelItemCount(); ++i) EXPECT_NE(rows->topLevelItem(i)->text(1), "명령 팔레트");
}

TEST_F(PaletteTest, DisabledItemShowsReasonAndDoesNotRun) {
  // 재생 범위가 꺼져 있으면 '내보내기'(재생 X)는 보이되 흐리게 · 이유 툴팁 · Enter 로 실행되지 않는다
  QSignalSpy exported(reg.action("playback.export"), &QAction::triggered);
  palette.popup();
  input()->setText("내보내기");
  ASSERT_GT(list()->topLevelItemCount(), 0);
  EXPECT_EQ(row(0), "내보내기");
  EXPECT_EQ(list()->topLevelItem(0)->toolTip(1), "지금 화면에서는 쓸 수 없음 — 재생 범위 동작");
  auto* hint = palette.findChild<QLabel*>("paletteHint");
  ASSERT_NE(hint, nullptr);
  EXPECT_FALSE(hint->isVisible());
  QTest::keyClick(input(), Qt::Key_Return);
  EXPECT_EQ(exported.size(), 0);
  EXPECT_TRUE(palette.isVisible());  // 닫지 않고 이유를 보인다
  EXPECT_TRUE(hint->isVisible());
  EXPECT_TRUE(hint->text().contains("재생 범위"));
  // 실행되지 않았으니 최근 항목에도 오르지 않는다
  palette.popup();
  EXPECT_NE(row(0), "내보내기");

  // 켜진 동작에는 툴팁이 없다
  reg.setActiveScopes({Scope::Playback});
  palette.popup();
  input()->setText("내보내기");
  EXPECT_TRUE(list()->topLevelItem(0)->toolTip(1).isEmpty());
  QTest::keyClick(input(), Qt::Key_Return);
  EXPECT_EQ(exported.size(), 1);
}

TEST_F(PaletteTest, ScreenItemsChosenAndDisabledReason) {
  palette.setScreenSource([] {
    PaletteItem off{Kind::Screen, "emap.open", "E-map", "화면"};
    off.enabled = false;
    off.disabled_reason = "준비 중";
    return QList<PaletteItem>{{Kind::Screen, "settings.shortcuts", "단축키 설정", "설정"}, off};
  });
  QSignalSpy screens(&palette, &CommandPalette::screenChosen);
  palette.popup();
  input()->setText("단축키 설정");
  ASSERT_GT(list()->topLevelItemCount(), 0);
  EXPECT_EQ(list()->topLevelItem(0)->text(0), "화면");
  QTest::keyClick(input(), Qt::Key_Return);
  ASSERT_EQ(screens.size(), 1);
  EXPECT_EQ(screens[0][0].toString(), "settings.shortcuts");

  palette.popup();
  input()->setText("E-map");
  ASSERT_GT(list()->topLevelItemCount(), 0);
  EXPECT_EQ(list()->topLevelItem(0)->toolTip(0), "준비 중");
  QTest::keyClick(input(), Qt::Key_Return);
  EXPECT_EQ(screens.size(), 1);
}

TEST_F(PaletteTest, NoResultsHintAndQueryOpen) {
  auto* empty = palette.findChild<QLabel*>("paletteEmpty");
  ASSERT_NE(empty, nullptr);
  palette.popupWithQuery("전체 화면");
  EXPECT_TRUE(palette.isVisible());
  EXPECT_EQ(input()->text(), "전체 화면");
  EXPECT_EQ(row(0), "전체 화면");
  EXPECT_FALSE(empty->isVisible());
  input()->setText("zzqqxx");
  EXPECT_TRUE(empty->isVisible());
  EXPECT_FALSE(list()->isVisible());
  EXPECT_TRUE(empty->text().contains("이름 · IP · 시각"));
  input()->clear();  // 빈 입력은 자주 쓰는 동작 — 안내는 숨는다
  EXPECT_FALSE(empty->isVisible());
  EXPECT_TRUE(list()->isVisible());
}
