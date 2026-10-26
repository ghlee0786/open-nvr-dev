// 공용 부품 ↔ 디자인 시스템 · 캔버스(AppBar · Help · Tokens) 대조 시험(c1) — 크기 · 간격 · 글자 척도 이름,
// AppBar 두 줄 구성 · 메뉴 막대 · 테마 세그먼트 · 리소스 점, ? 팝업 모양 · 열림 표시 · 포커스, 상태 표시줄 끝 묶음, 포커스 링 모양,
// F6 구역 순환(K7) · 고대비(K11) · 움직임 줄이기(K9).
#include <QAction>
#include <QApplication>
#include <QFrame>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSignalSpy>
#include <QStatusBar>
#include <QTest>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWindow>
#include <gtest/gtest.h>

#include "support/qt_test_util.h"
#include "ui/app_bar.h"
#include "ui/focus_ring.h"
#include "ui/help_button.h"
#include "ui/icons.h"
#include "ui/main_window.h"
#include "ui/metrics.h"
#include "ui/motion.h"
#include "ui/popup_frame.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::ui;

namespace {

class FidelityTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ThemeManager::instance().setTheme(Theme::Dark);
  }
};

template <typename T = QToolButton>
T* child(const QWidget& w, const QString& name) {
  return w.findChild<T*>(name);
}

}  // namespace

// 디자인 시스템 4.2 · 5 · 6 절의 척도(이름 = 값). 화면 카드가 이 이름으로 꺼낸다.
TEST(DesignScale, MetricsMatchDesignSystem) {
  using namespace metrics;
  const int spaces[] = {kSpace2xs, kSpaceXs, kSpaceSm, kSpaceMd, kSpaceLg, kSpaceXl, kSpace2xl, kSpace3xl};
  const int expect_spaces[] = {2, 4, 6, 8, 12, 16, 24, 32};
  for (int i = 0; i < 8; ++i) EXPECT_EQ(spaces[i], expect_spaces[i]) << i;
  EXPECT_EQ((std::vector<int>{kTextXl, kTextLg, kTextMd, kTextBody, kTextSm, kTextXs}),
            (std::vector<int>{20, 17, 15, 13, 12, 11}));
  EXPECT_DOUBLE_EQ(kTextHelp, 12.5);
  EXPECT_EQ((std::vector<int>{kRadiusXs, kRadiusSm, kRadiusMd, kRadiusLg, kRadiusXl}),
            (std::vector<int>{3, 4, 6, 8, 10}));
  EXPECT_EQ((std::vector<int>{kAppBar, kMenuBar, kToolbar, kTab, kDockTitle, kControl, kControlSmall, kRow, kTreeRow,
                              kBadge, kStatusBar, kHelpButton}),
            (std::vector<int>{40, 32, 36, 30, 28, 28, 24, 28, 24, 20, 24, 18}));
  EXPECT_EQ((std::vector<int>{kIconXs, kIcon, kIconMd, kIconLg}), (std::vector<int>{12, 16, 20, 24}));
  EXPECT_EQ((std::vector<int>{kDialogSmall, kDialogMedium, kDialogLarge}), (std::vector<int>{400, 560, 720}));
  EXPECT_EQ(kHelpPopupWidth, 300);
  EXPECT_EQ(kToastWidth, 360);
  EXPECT_EQ(kFocusRing + kFocusGap, 4);

  // QSS 템플릿 치환 이름(내용 높이 = 크기 - 테두리 2)
  EXPECT_EQ(applyThemeTokens(QStringLiteral("{{h-ctl-sm}} {{r-xl}} {{t-sm}} {{p-btn-sm}}"), Theme::Dark),
            QStringLiteral("22px 10px 12px 8px"));
}

TEST(DesignScale, FontsFollowScale) {
  const QFont help = uiFontF(metrics::kTextHelp);
  EXPECT_DOUBLE_EQ(help.pointSizeF(), 12.5 * 72.0 / 96.0);
  EXPECT_TRUE(help.families().contains(QStringLiteral("Malgun Gothic")));
  const QFont mono = monoFont(metrics::kTextXs, QFont::Medium);
  EXPECT_EQ(mono.pixelSize(), 11);
  EXPECT_EQ(mono.families().constFirst(), QStringLiteral("IBM Plex Mono"));
  EXPECT_TRUE(mono.families().contains(QStringLiteral("Consolas")));
  EXPECT_EQ(mono.weight(), QFont::Medium);
}

// 상태 기호 · 도구 아이콘이 모두 리소스(SVG)에 있다 — 글꼴 글리프(컬러 이모지가 될 수 있음) 대신 쓴다(K6).
TEST(DesignScale, StatusAndToolIconsExist) {
  for (const char* name : {"record-fill", "circle", "flag-fill", "triangle-fill", "x-circle-fill", "warning",
                           "diamond-fill", "check-circle-fill", "info", "arrows-clockwise", "bookmark-simple-fill",
                           "question", "x", "lock-simple", "caret-down", "list", "magnifying-glass", "sun", "moon"})
    for (int px : {metrics::kIconXs, metrics::kIcon})
      EXPECT_FALSE(iconPixmap(QString::fromLatin1(name), px, Qt::white, 1.0).isNull()) << name << ' ' << px;
}

// 캔버스 AppBar: 윗줄 40(로고 · 제목 · 범위 · 배지 · 테마 세그먼트) + 아랫줄 32(메뉴 9개 · 작업 공간 4개).
TEST_F(FidelityTest, AppBarTwoRowsLikeCanvas) {
  AppBar bar;
  bar.resize(1440, bar.height());
  bar.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&bar));
  EXPECT_EQ(bar.height(), metrics::kAppBar + metrics::kMenuBar);
  auto* top = child<QWidget>(bar, QStringLiteral("appBarTop"));
  auto* menu_row = child<QWidget>(bar, QStringLiteral("appMenuRow"));
  ASSERT_TRUE(top && menu_row);
  EXPECT_EQ(top->height(), 40);
  EXPECT_EQ(menu_row->height(), 32);
  EXPECT_EQ(menu_row->y(), 40);

  // 윗줄: 로고(18 · ac) · 제목 · 범위 "이 PC ⇄" · 배지 다섯 · 테마 세그먼트(다크 켜짐)
  auto* logo = child<QFrame>(bar, QStringLiteral("appLogo"));
  ASSERT_NE(logo, nullptr);
  EXPECT_EQ(logo->size(), QSize(18, 18));
  EXPECT_EQ(child(bar, QStringLiteral("scopeToggle"))->text(), QStringLiteral("이 PC ⇄"));
  EXPECT_TRUE(child(bar, QStringLiteral("scopeToggle"))->isVisible());
  int last_x = child(bar, QStringLiteral("scopeToggle"))->x();
  for (const char* k : {"Cpu", "Gpu", "Ram", "Disk", "Net"}) {
    auto* b = child(bar, QStringLiteral("badge") + QLatin1StringView(k));
    ASSERT_NE(b, nullptr) << k;
    EXPECT_GT(b->x(), last_x) << k;  // 순서 CPU → NET
    EXPECT_EQ(b->height(), metrics::kControlSmall);
    last_x = b->x();
  }
  EXPECT_TRUE(child(bar, QStringLiteral("themeDark"))->isChecked());
  EXPECT_FALSE(child(bar, QStringLiteral("themeLight"))->isChecked());
  EXPECT_FALSE(child(bar, QStringLiteral("themeDark"))->accessibleName().isEmpty());

  // 캔버스에 없는 이전 판 버튼은 숨는다(객체는 남는다)
  for (const char* hidden : {"mainMenuButton", "paletteButton", "themeToggle", "ws_diagnostics"})
    EXPECT_FALSE(child(bar, QString::fromLatin1(hidden))->isVisible()) << hidden;
  // 사용자 · 위치는 값을 받아야 보인다
  EXPECT_FALSE(child(bar, QStringLiteral("userMenuButton"))->isVisible());
  bar.setUser(QStringLiteral("admin"));
  bar.setCrumb(QStringLiteral("관제센터 A"));
  EXPECT_TRUE(child(bar, QStringLiteral("userMenuButton"))->isVisible());
  EXPECT_EQ(child(bar, QStringLiteral("userMenuButton"))->text(), QStringLiteral("admin"));
  EXPECT_EQ(child(bar, QStringLiteral("userMenuButton"))->menu(), bar.userMenu());
  EXPECT_EQ(child<QLabel>(bar, QStringLiteral("appCrumb"))->text(), QStringLiteral("관제센터 A"));
  EXPECT_TRUE(child<QLabel>(bar, QStringLiteral("appCrumb"))->isVisible());

  // 아랫줄: 메뉴 9개(캔버스 순서, 글자 "파일(&F)" — F 밑줄 · Alt+F) · 작업 공간 4개
  const QList<QPair<QString, QChar>> menus = {
      {QStringLiteral("파일"), u'F'}, {QStringLiteral("보기"), u'V'}, {QStringLiteral("카메라"), u'C'},
      {QStringLiteral("재생"), u'P'}, {QStringLiteral("이벤트"), u'E'}, {QStringLiteral("도구"), u'T'},
      {QStringLiteral("관리"), u'A'}, {QStringLiteral("창"), u'W'}, {QStringLiteral("도움말"), u'H'}};
  last_x = -1;
  for (const auto& [m, letter] : menus) {
    auto* b = child(bar, QStringLiteral("menuBar_") + m);  // objectName 은 괄호 없는 이름
    ASSERT_NE(b, nullptr) << m.toStdString();
    EXPECT_EQ(b->text(), QStringLiteral("%1(&%2)").arg(m, letter));
    EXPECT_EQ(b->shortcut(), QKeySequence(Qt::ALT | Qt::Key(letter.unicode())));
    // 폭은 '&' 까지 넣은 글자로 잰다 — 그려지는 "파일(F)" 보다 좁으면 QToolButton 이 글자를 줄여 그린다
    EXPECT_GE(b->width(), QFontMetrics(uiFont(metrics::kTextBody)).horizontalAdvance(b->text()) + 2 * metrics::kMenuItemPadX);
    EXPECT_GT(b->x(), last_x);
    last_x = b->x();
  }
  int visible_ws = 0;
  for (const char* id : {"live", "playback", "events", "settings"}) {
    auto* b = child(bar, QStringLiteral("ws_") + QLatin1StringView(id));
    EXPECT_TRUE(b->isVisible()) << id;
    EXPECT_EQ(b->parentWidget()->objectName(), QStringLiteral("workspaceSegment"));
    ++visible_ws;
  }
  EXPECT_EQ(visible_ws, 4);
  EXPECT_EQ(child(bar, QStringLiteral("ws_events"))->text(), QStringLiteral("이벤트 검색"));

  // 캔버스 글자 크기(척도 사이 값): 제목 13.5/600 · 범위 11.5 · 사용자 12.5 · 작업 공간 12.5 · 메뉴 13 · crumb 12
  const auto pt = [](double px) { return px * 72.0 / 96.0; };
  auto* title = child<QLabel>(bar, QStringLiteral("appTitle"));
  EXPECT_DOUBLE_EQ(title->font().pointSizeF(), pt(13.5));
  EXPECT_EQ(title->font().weight(), QFont::DemiBold);
  EXPECT_DOUBLE_EQ(child(bar, QStringLiteral("scopeToggle"))->font().pointSizeF(), pt(11.5));
  EXPECT_DOUBLE_EQ(child(bar, QStringLiteral("userMenuButton"))->font().pointSizeF(), pt(12.5));
  EXPECT_DOUBLE_EQ(child(bar, QStringLiteral("ws_live"))->font().pointSizeF(), pt(12.5));
  EXPECT_EQ(child(bar, QStringLiteral("menuBar_파일"))->font().pixelSize(), 13);
  EXPECT_EQ(child<QLabel>(bar, QStringLiteral("appCrumb"))->font().pixelSize(), 12);
  // 작업 공간 세그먼트는 보드에 따라 숨길 수 있다(캔버스 active="none")
  bar.setWorkspaceSegmentVisible(false);
  EXPECT_FALSE(child<QWidget>(bar, QStringLiteral("workspaceSegment"))->isVisible());
  bar.setWorkspaceSegmentVisible(true);

  // 테마 세그먼트 — 라이트를 누르면 라이트, 표시도 따라간다
  child(bar, QStringLiteral("themeLight"))->click();
  EXPECT_EQ(ThemeManager::instance().theme(), Theme::Light);
  EXPECT_TRUE(child(bar, QStringLiteral("themeLight"))->isChecked());
  EXPECT_FALSE(child(bar, QStringLiteral("themeDark"))->isChecked());
  child(bar, QStringLiteral("themeDark"))->click();
  EXPECT_EQ(ThemeManager::instance().theme(), Theme::Dark);
}

// 아랫줄 메뉴는 mainMenu() 의 같은 이름 하위 메뉴를 대리 항목으로 보인다 — [아이콘] 이름 …… 단축키(글자의 탭 뒤).
// 단축키 칸은 동작의 registryKey 속성(레지스트리의 지금 키)을 먼저, 없으면 QAction::shortcut. 하위 메뉴 밖 항목은 보이지 않는다.
TEST_F(FidelityTest, MenuBarMirrorsMainMenu) {
  AppBar bar;
  QMenu* m = bar.mainMenu();
  auto* loose = m->addAction(QStringLiteral("하위 메뉴 밖"));
  loose->setObjectName(QStringLiteral("loose"));
  QMenu* file = m->addMenu(QStringLiteral("파일"));
  auto* exp = file->addAction(themedIcon(QStringLiteral("export")), QStringLiteral("내보내기…"));
  exp->setObjectName(QStringLiteral("export.open"));
  exp->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+X")));
  file->addSeparator();
  auto* quit = file->addAction(QStringLiteral("종료"));
  quit->setObjectName(QStringLiteral("app.quit"));
  QMenu* view = m->addMenu(QStringLiteral("보기"));
  QMenu* grid = view->addMenu(QStringLiteral("그리드"));
  auto* g1 = grid->addAction(QStringLiteral("그리드 1×1"));
  g1->setObjectName(QStringLiteral("grid.layout.1x1"));
  g1->setProperty("registryKey", QKeySequence(Qt::CTRL | Qt::Key_1));  // 단축키는 떼어졌지만 지금 키는 Ctrl+1
  auto* play = view->addAction(QStringLiteral("재생/정지"));
  play->setObjectName(QStringLiteral("playback.toggle"));
  play->setShortcut(QKeySequence(Qt::Key_Space));
  play->setEnabled(false);
  auto* full = view->addAction(QStringLiteral("보낸 뒤 전체 화면"));
  full->setObjectName(QStringLiteral("window.send.fullscreen"));
  full->setCheckable(true);
  full->setChecked(true);

  auto open = [&](const QString& name) {
    QMenu* menu = child(bar, QStringLiteral("menuBar_") + name)->menu();
    emit menu->aboutToShow();
    return menu;
  };
  auto items = [](QMenu* menu) {
    QList<QAction*> out;
    for (QAction* a : menu->actions())
      if (!a->isSeparator()) out << a;
    return out;
  };
  const QString native_x = QKeySequence(QStringLiteral("Ctrl+Shift+X")).toString(QKeySequence::NativeText);
  QMenu* shown_file = open(QStringLiteral("파일"));
  ASSERT_EQ(shown_file->actions().size(), 3);  // 내보내기 · 구분선 · 종료
  EXPECT_TRUE(shown_file->actions()[1]->isSeparator());
  const auto f = items(shown_file);
  EXPECT_EQ(f[0]->objectName(), QStringLiteral("export.open"));
  EXPECT_EQ(f[0]->text(), QStringLiteral("내보내기…	") + native_x);
  EXPECT_FALSE(f[0]->icon().isNull());
  EXPECT_TRUE(f[0]->shortcut().isEmpty());  // 대리 항목은 단축키를 갖지 않는다(공용 동작과 겹치지 않게)
  EXPECT_EQ(f[1]->text(), QStringLiteral("종료"));
  QSignalSpy exported(exp, &QAction::triggered);
  f[0]->trigger();
  EXPECT_EQ(exported.count(), 1);

  QMenu* shown_view = open(QStringLiteral("보기"));
  const auto v = items(shown_view);
  ASSERT_EQ(v.size(), 3);
  ASSERT_NE(v[0]->menu(), nullptr);  // 하위 메뉴 "그리드"
  EXPECT_EQ(v[0]->menu()->title(), QStringLiteral("그리드"));
  ASSERT_EQ(v[0]->menu()->actions().size(), 1);
  EXPECT_EQ(v[0]->menu()->actions()[0]->text(),
            QStringLiteral("그리드 1×1	") + QKeySequence(Qt::CTRL | Qt::Key_1).toString(QKeySequence::NativeText));
  EXPECT_FALSE(v[1]->isEnabled());  // 범위 밖 — 흐리게, 키 글자는 남는다
  EXPECT_TRUE(v[1]->text().endsWith(QStringLiteral("	") + QKeySequence(Qt::Key_Space).toString(QKeySequence::NativeText)));
  EXPECT_TRUE(v[2]->isCheckable());
  EXPECT_TRUE(v[2]->isChecked());
  v[2]->trigger();  // 대리를 누르면 원래 동작이 바뀐다
  EXPECT_FALSE(full->isChecked());

  // 다시 열어도 쌓이지 않는다(대리 하위 메뉴 포함)
  open(QStringLiteral("보기"));
  EXPECT_EQ(items(shown_view).size(), 3);
  EXPECT_EQ(shown_view->findChildren<QMenu*>(Qt::FindDirectChildrenOnly).size(), 1);
  // 하위 메뉴 밖 항목은 어느 메뉴에도 없다 · 빈 메뉴는 고를 수 없는 '항목 없음' 하나
  for (const char* name : {"파일", "보기", "카메라", "재생", "이벤트", "도구", "관리", "창", "도움말"})
    for (QAction* a : items(open(QString::fromUtf8(name)))) EXPECT_NE(a->objectName(), QStringLiteral("loose")) << name;
  const auto empty = items(open(QStringLiteral("도움말")));
  ASSERT_EQ(empty.size(), 1);
  EXPECT_FALSE(empty[0]->isEnabled());
  EXPECT_EQ(empty[0]->text(), QStringLiteral("항목 없음"));
}

// 리소스 배지 점(캔버스): 정상 ok · 주의 ev · 위험 rec · 측정 불가 tx4. 범위 토글은 누를 때마다 다른 범위.
TEST_F(FidelityTest, ResourceDotsAndScopeToggle) {
  EXPECT_EQ(badgeDotToken(10), QStringLiteral("ok"));
  EXPECT_EQ(badgeDotToken(70), QStringLiteral("ev"));
  EXPECT_EQ(badgeDotToken(95), QStringLiteral("rec"));
  EXPECT_EQ(badgeDotToken(-1), QStringLiteral("tx4"));

  AppBar bar;
  auto* toggle = child(bar, QStringLiteral("scopeToggle"));
  toggle->click();
  EXPECT_EQ(bar.resourceScope(), ResourceScope::Server);
  EXPECT_EQ(toggle->text(), QStringLiteral("서버 ⇄"));
  EXPECT_TRUE(child(bar, QStringLiteral("scopeServer"))->isChecked());  // 팝업 안 세그먼트도 맞춘다
  toggle->click();
  EXPECT_EQ(bar.resourceScope(), ResourceScope::ThisPc);

  // 팝업: 다섯 항목 막대 · 기준 안내 · 모서리 r-xl 을 위한 투명 창
  ResourceSnapshot s;
  ResourceMetric cpu;
  cpu.kind = ResourceKind::Cpu;
  cpu.percent = 91;
  cpu.detail = QStringLiteral("8코어");
  s.metrics = {cpu};
  bar.setResources(s);
  child(bar, QStringLiteral("badgeCpu"))->click();
  PopupFrame* popup = bar.resourcePopup();
  ASSERT_NE(popup, nullptr);
  EXPECT_EQ(popup->panelRect().width(), metrics::kResourcePopupWidth);
  EXPECT_EQ(popup->elevation(), Elevation::E2);  // 그림자 0 16px 36px(캔버스 리소스 팝업)
  EXPECT_EQ(popup->shadowMargins(), QMargins(36, 20, 36, 52));
  EXPECT_TRUE(popup->testAttribute(Qt::WA_TranslucentBackground));
  // 캔버스 크기: 머리 "리소스" 14/600 · 이름 12.5/600 · 값 고정폭 12.5 · 설명 11.5 · 격자 44 | 1fr | 62 (간격 10)
  EXPECT_EQ(popup->findChild<QLabel*>(QStringLiteral("popupHead"))->font().pixelSize(), 14);
  auto* value = popup->findChild<QLabel*>(QStringLiteral("popupValueCpu"));
  EXPECT_DOUBLE_EQ(value->font().pointSizeF(), 12.5 * 72.0 / 96.0);
  EXPECT_EQ(value->width(), metrics::kResourceValueWidth);
  EXPECT_DOUBLE_EQ(popup->findChild<QLabel*>(QStringLiteral("popupNoteCpu"))->font().pointSizeF(), 11.5 * 72.0 / 96.0);
  auto* bar_cpu = popup->findChild<QWidget*>(QStringLiteral("popupBarCpu"));
  EXPECT_EQ(value->mapTo(popup, QPoint(0, 0)).x() - (bar_cpu->mapTo(popup, QPoint(0, 0)).x() + bar_cpu->width()),
            metrics::kResourceGridGapX);
  EXPECT_EQ(bar_cpu->mapTo(popup, QPoint(0, 0)).x() - popup->panelRect().left(),
            metrics::kSpaceLg + metrics::kSpace2xs + metrics::kResourceKeyWidth + metrics::kResourceGridGapX);
  EXPECT_EQ(popup->findChild<QLabel*>(QStringLiteral("popupValueCpu"))->text(), QStringLiteral("91%"));
  EXPECT_EQ(popup->findChild<QLabel*>(QStringLiteral("popupValueGpu"))->text(), QStringLiteral("—"));
  EXPECT_EQ(popup->findChild<QLabel*>(QStringLiteral("popupNoteCpu"))->text(), QStringLiteral("8코어"));
  EXPECT_TRUE(popup->findChild<QLabel*>(QStringLiteral("popupNote"))->text().contains(QStringLiteral("90% 이상 위험")));
  popup->close();
}

// C-Help: 18px 원 · 열림 = open 속성(acb · ac · act) · 팝업 300 · 안쪽 12 · 제목 13/600 · 닫기 20(x 16) · 본문 12.5.
TEST_F(FidelityTest, HelpPopupLikeCanvas) {
  QWidget host;
  auto* box = new QVBoxLayout(&host);
  auto* help = new HelpButton(QStringLiteral("분할 프리셋"), QStringLiteral("타일 배치를 고릅니다.\n두 번째 줄"),
                              QStringLiteral("Ctrl+1~8"), &host);
  box->addWidget(help);
  host.show();
  host.activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(&host));
  EXPECT_EQ(help->size(), QSize(18, 18));
  EXPECT_FALSE(help->property("open").toBool());
  EXPECT_EQ(help->accessibleName(), QStringLiteral("분할 프리셋 도움말"));

  help->click();
  PopupFrame* popup = help->popup();
  ASSERT_NE(popup, nullptr);
  EXPECT_TRUE(help->property("open").toBool());
  EXPECT_TRUE(qApp->styleSheet().contains(QStringLiteral("QToolButton#helpButton[open=\"true\"]")));
  EXPECT_EQ(popup->panelRect().width(), 300);
  EXPECT_EQ(popup->elevation(), Elevation::E1);  // 그림자 0 8px 24px(캔버스 Help)
  EXPECT_EQ(popup->shadowMargins(), QMargins(24, 16, 24, 32));
  EXPECT_EQ(popup->layout()->contentsMargins(), QMargins(12, 12, 12, 12));
  // 판은 ? 아래 6 · 왼쪽 -6(캔버스 top 24 · left -6)
  EXPECT_EQ(popup->panelPos(), help->mapToGlobal(QPoint(-6, 18 + 6)));
  auto* title = popup->findChild<QLabel*>(QStringLiteral("helpTitle"));
  EXPECT_EQ(title->font().pixelSize(), 13);
  EXPECT_EQ(title->font().weight(), QFont::DemiBold);
  auto* close = popup->findChild<QToolButton*>(QStringLiteral("helpClose"));
  ASSERT_NE(close, nullptr);
  EXPECT_EQ(close->iconSize(), QSize(16, 16));
  EXPECT_EQ(close->accessibleName(), QStringLiteral("닫기"));
  auto* body = popup->findChild<QLabel*>(QStringLiteral("helpBody"));
  EXPECT_EQ(body->text(), QStringLiteral("타일 배치를 고릅니다.\n두 번째 줄"));  // 원문 그대로(서식은 그릴 때만)
  EXPECT_DOUBLE_EQ(body->font().pointSizeF(), 12.5 * 72.0 / 96.0);
  // 줄 높이 160% — 두 줄이면 기본 줄 높이 두 줄(2 × 1.0)보다 확실히 크다
  EXPECT_GE(body->heightForWidth(276), qRound(2 * 1.4 * QFontMetricsF(body->font()).height()));
  ASSERT_TRUE(test::waitFor([&] { return title->hasFocus(); }));  // 열면 포커스가 제목으로

  close->click();  // ✕ 로 닫으면 열림 표시를 끄고 ? 로 포커스가 돌아온다
  EXPECT_FALSE(popup->isVisible());
  EXPECT_FALSE(help->property("open").toBool());
  EXPECT_TRUE(test::waitFor([&] { return help->hasFocus(); }));
}

// 캔버스 Help.toggle 을 마우스로: 열린 채로 ? 를 다시 누르면 닫히기만 한다(닫히자마자 다시 열리지 않는다).
// 팝업이 떠 있는 동안 누름은 팝업(Qt::Popup)이 먼저 받으므로 실제 마우스 경로로 본다.
TEST_F(FidelityTest, HelpSecondPressClosesPopup) {
  QWidget host;
  auto* box = new QVBoxLayout(&host);
  box->setContentsMargins(metrics::kSpace3xl, metrics::kSpace3xl, metrics::kSpace3xl, metrics::kSpace3xl);
  auto* help = new HelpButton(QStringLiteral("분할 프리셋"), QStringLiteral("타일 배치를 고릅니다."), {}, &host);
  box->addWidget(help);
  auto* other = new QPushButton(QStringLiteral("다른 버튼"), &host);
  box->addWidget(other);
  host.show();
  host.activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(&host));

  // 창(QWindow)으로 보내야 Qt 가 떠 있는 팝업에 먼저 넘긴다(위젯으로 보내면 팝업을 건너뛴다)
  QWindow* win = host.windowHandle();
  ASSERT_NE(win, nullptr);
  const QPoint on_help = help->mapTo(&host, help->rect().center());
  QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, on_help);
  ASSERT_TRUE(test::waitFor([&] { return help->popup() && help->popup()->isVisible(); }));
  QPointer<PopupFrame> first = help->popup();
  EXPECT_TRUE(help->property("open").toBool());

  QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, on_help);
  ASSERT_TRUE(test::waitFor([&] { return !first || !first->isVisible(); }));
  QApplication::processEvents();
  ASSERT_FALSE(first.isNull());               // 다시 열었다면 옛 팝업을 지우고 새로 만든다
  EXPECT_EQ(help->popup(), first.data());     // 새 팝업을 만들지 않았다(다시 열리지 않았다)
  EXPECT_FALSE(help->popup()->isVisible());
  EXPECT_FALSE(help->property("open").toBool());

  // 세 번째 누름은 다시 연다
  QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, on_help);
  ASSERT_TRUE(test::waitFor([&] { return help->popup() && help->popup()->isVisible(); }));
  // 그림자 여백(판 밖)을 누르면 바깥을 누른 것처럼 닫힌다
  PopupFrame* popup = help->popup();
  ASSERT_NE(popup->windowHandle(), nullptr);
  const QPoint in_shadow(popup->panelRect().center().x(), popup->panelRect().bottom() + metrics::kShadowE1Y);
  QTest::mouseClick(popup->windowHandle(), Qt::LeftButton, Qt::NoModifier, in_shadow);
  ASSERT_TRUE(test::waitFor([&] { return !popup->isVisible(); }));
  EXPECT_FALSE(help->property("open").toBool());
}

// 그림자 그림: 판 모양을 y 만큼 내려 흐린다 — 판 아래 여백이 위 여백보다 진하고, 판에서 멀어질수록 옅다
TEST(PopupShadow, BlurredBelowPanel) {
  const QRect panel(24, 16, 100, 60);
  const QImage img = popupShadowImage(QSize(148, 108), panel, metrics::kRadiusLg, metrics::kShadowE1Y,
                                      metrics::kShadowE1Blur, QColor(0, 0, 0, 140));
  const int cx = panel.center().x();
  const int below = qAlpha(img.pixel(cx, panel.bottom() + 6)), above = qAlpha(img.pixel(cx, panel.top() - 6));
  EXPECT_GT(below, above);
  EXPECT_GT(below, qAlpha(img.pixel(cx, panel.bottom() + 24)));
  EXPECT_LE(qAlpha(img.pixel(cx, panel.center().y())), 140);  // 색의 알파를 넘지 않는다
  EXPECT_EQ(qAlpha(img.pixel(0, 0)), 0);
}

// 상태 표시줄(S1-16): 높이 24 · ch 바탕 · 끝에 ? · [시스템 상태] · 현재 시각(고정폭). 화면 · 조립 항목은 그 앞.
TEST_F(FidelityTest, StatusBarTailStaysLast) {
  MainWindow w;
  w.resize(1280, 800);
  auto* conn = new QLabel(QStringLiteral("연결됨"));
  w.addStatusWidget(conn);
  w.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&w));
  QStatusBar* bar = w.statusBar();
  EXPECT_GE(bar->height(), metrics::kStatusBar);
  EXPECT_TRUE(qApp->styleSheet().contains(QStringLiteral("QStatusBar { background: ") +
                                          themeColor(Theme::Dark, u"ch").name()));
  auto* clock = bar->findChild<QLabel*>(QStringLiteral("statusClock"));
  ASSERT_NE(clock, nullptr);
  EXPECT_TRUE(QRegularExpression(QStringLiteral("^\\d{4}-\\d\\d-\\d\\d \\d\\d:\\d\\d:\\d\\d$")).match(clock->text()).hasMatch())
      << clock->text().toStdString();
  EXPECT_EQ(clock->font().families().constFirst(), QStringLiteral("IBM Plex Mono"));
  auto* help = bar->findChild<HelpButton*>();
  ASSERT_NE(help, nullptr);
  const auto right = [&](QWidget* x) { return x->mapTo(bar, QPoint(0, 0)).x(); };
  EXPECT_LT(right(conn), right(help));
  EXPECT_LT(right(help), right(clock));

  // [시스템 상태] 는 시스템 상태 창(도구 창 "health")이 있을 때만
  auto* link = bar->findChild<QToolButton*>(QStringLiteral("statusSystemHealth"));
  ASSERT_NE(link, nullptr);
  EXPECT_FALSE(link->isVisible());
  bool opened = false;
  w.addToolWindow(QStringLiteral("health"), QStringLiteral("시스템 상태"), [&] {
    opened = true;
    return new QLabel(QStringLiteral("상태"));
  });
  EXPECT_TRUE(link->isVisible());
  link->click();
  EXPECT_TRUE(opened);
  w.toolWindow(QStringLiteral("health"))->close();

  // 나중에 더한 항목도 ? 앞에 선다
  auto* later = new QLabel(QStringLiteral("녹화 45/48"));
  w.addStatusWidget(later);
  QApplication::processEvents();
  EXPECT_LT(right(conn), right(later));
  EXPECT_LT(right(later), right(help));
  // 캔버스 Main 아래 줄: 항목 → ? 는 왼쪽부터, [시스템 상태] · 시각은 오른쪽 끝. ? 팝업은 위로 연다.
  EXPECT_LT(right(help), bar->width() / 2);
  EXPECT_GT(right(clock), bar->width() * 3 / 4);
  EXPECT_LT(right(link), right(clock));
  EXPECT_DOUBLE_EQ(conn->font().pointSizeF(), 11.5 * 72.0 / 96.0);  // 캔버스 11.5(QSS t-bar-note)
  help->click();
  ASSERT_NE(help->popup(), nullptr);
  EXPECT_LT(help->popup()->panelPos().y() + help->popup()->panelRect().height(), help->mapToGlobal(QPoint(0, 0)).y());
  help->popup()->close();
  // 알림(showNotice)은 줄 안의 statusNotice 에 보인다(항목이 줄을 채워도 가리지 않는다)
  w.showNotice(QStringLiteral("자동 저장됨"));
  auto* notice = bar->findChild<QLabel*>(QStringLiteral("statusNotice"));
  ASSERT_NE(notice, nullptr);
  EXPECT_EQ(notice->text(), QStringLiteral("자동 저장됨"));
  EXPECT_TRUE(notice->isVisible());
  EXPECT_LT(right(help), right(notice));
  EXPECT_LT(right(notice), right(link));
}

// 포커스 링 모양(10.1): 키보드 포커스 위젯 바깥 2px 간격에 ac 2px — 프레임이 사방으로 4px 크다.
TEST_F(FidelityTest, FocusRingGeometryAndColor) {
  QWidget w;
  auto* lay = new QVBoxLayout(&w);
  lay->setContentsMargins(20, 20, 20, 20);
  auto* a = new QPushButton(QStringLiteral("가"), &w);
  auto* b = new QPushButton(QStringLiteral("나"), &w);
  lay->addWidget(a);
  lay->addWidget(b);
  w.show();
  w.activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(&w));
  a->setFocus(Qt::MouseFocusReason);
  QTest::keyClick(a, Qt::Key_Tab);
  ASSERT_EQ(focusRingTarget(), b);
  QWidget* ring = nullptr;
  for (QWidget* c : w.findChildren<QWidget*>())
    if (c->inherits("QFocusFrame") && c->isVisible()) ring = c;
  ASSERT_NE(ring, nullptr);
  const QRect target = QRect(b->mapTo(&w, QPoint(0, 0)), b->size());
  const QRect frame = QRect(ring->mapTo(&w, QPoint(0, 0)), ring->size());
  EXPECT_EQ(frame, target.adjusted(-4, -4, 4, 4));
  // 링 선(바깥 2px)의 가운데 픽셀이 ac
  const QImage img = w.grab().toImage();
  const QColor edge = img.pixelColor(frame.center().x(), frame.top() + 1);
  const QColor ac = themeColor(Theme::Dark, u"ac");
  EXPECT_LE(std::abs(edge.red() - ac.red()) + std::abs(edge.green() - ac.green()) + std::abs(edge.blue() - ac.blue()), 30)
      << edge.name().toStdString();
  // 링 판단은 앱 전체의 '마지막 이동 방식' 을 기억한다 — 다음 시험에 키보드 상태를 넘기지 않게 마우스로 되돌린다
  a->setFocus(Qt::MouseFocusReason);
  EXPECT_EQ(focusRingTarget(), nullptr);
}

// F6 · Shift+F6 구역 순환(10.2): AppBar → 왼쪽 도크 → 중앙 → 오른쪽 도크 → 상태 표시줄 → AppBar. 키보드 이동이라 링이 보인다.
TEST_F(FidelityTest, F6CyclesRegions) {
  MainWindow w;
  w.resize(1280, 800);
  auto* left = new QPushButton(QStringLiteral("왼쪽"));
  auto* center = new QPushButton(QStringLiteral("가운데"));
  auto* right = new QPushButton(QStringLiteral("오른쪽"));
  w.addDock(Qt::LeftDockWidgetArea, QStringLiteral("dockCams"), QStringLiteral("카메라"), left);
  w.setWorkspaceWidget(Workspace::Live, center);
  w.addDock(Qt::RightDockWidgetArea, QStringLiteral("dockEvents"), QStringLiteral("이벤트"), right);
  w.show();
  w.activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(&w));
  center->setFocus(Qt::MouseFocusReason);

  auto f6 = [&](bool back = false) {
    QTest::keyClick(QApplication::focusWidget() ? QApplication::focusWidget() : &w, Qt::Key_F6,
                    back ? Qt::ShiftModifier : Qt::NoModifier);
    return QApplication::focusWidget();
  };
  EXPECT_EQ(f6(), right);
  EXPECT_EQ(focusRingTarget(), right);  // 키보드 이동 — 링
  QWidget* status = f6();
  ASSERT_NE(status, nullptr);
  EXPECT_TRUE(w.statusBar()->isAncestorOf(status)) << status->objectName().toStdString();
  QWidget* bar = f6();
  ASSERT_NE(bar, nullptr);
  EXPECT_TRUE(w.appBar()->isAncestorOf(bar)) << bar->objectName().toStdString();
  EXPECT_EQ(f6(), left);
  EXPECT_EQ(f6(), center);
  EXPECT_EQ(f6(true), left);  // Shift+F6 은 거꾸로
  // AppBar 의 버튼은 키보드로만 포커스를 받는다(마우스로 눌러도 그리드의 포커스를 빼앗지 않는다)
  EXPECT_EQ(w.appBar()->findChild<QToolButton*>(QStringLiteral("ws_live"))->focusPolicy(), Qt::TabFocus);
  left->setFocus(Qt::MouseFocusReason);  // 다음 시험에 키보드 상태를 넘기지 않는다
}

// K11: 고대비면 사용자 팔레트 · QSS 대신 시스템 팔레트, 영상 고정색은 그대로. 끄면 토큰 팔레트 · QSS 로 돌아온다.
TEST_F(FidelityTest, HighContrastUsesSystemPalette) {
  auto& tm = ThemeManager::instance();
  ASSERT_FALSE(tm.highContrast());
  const QColor vac = videoColor(u"vac");
  tm.setHighContrast(true);
  EXPECT_TRUE(tm.highContrast());
  EXPECT_TRUE(qApp->styleSheet().isEmpty());
  EXPECT_NE(qApp->palette().color(QPalette::Window), themeColor(Theme::Dark, u"bg"));
  EXPECT_EQ(videoColor(u"vac"), vac);
  tm.setHighContrast(false);
  EXPECT_EQ(qApp->styleSheet(), themeStyleSheet(Theme::Dark));
  EXPECT_EQ(qApp->palette().color(QPalette::Window), themeColor(Theme::Dark, u"bg"));
}

// K9: 앱 설정 ui/reduce_motion 이 Windows 설정보다 먼저. 줄이기면 m1–m3 = 0.
TEST_F(FidelityTest, ReducedMotionSetting) {
  const QString ini = test::tempDataDir() + QStringLiteral("/client.ini");
  QSettings(ini, QSettings::IniFormat).setValue(QStringLiteral("ui/reduce_motion"), true);
  EXPECT_TRUE(motion::reducedMotion());
  EXPECT_EQ(motion::duration(motion::kM2), 0);
  QSettings(ini, QSettings::IniFormat).setValue(QStringLiteral("ui/reduce_motion"), false);
  EXPECT_FALSE(motion::reducedMotion());
  EXPECT_EQ(motion::duration(motion::kM2), 150);
  EXPECT_EQ(motion::kBlinkHalfMs * 2, 1000);  // 1Hz
}
