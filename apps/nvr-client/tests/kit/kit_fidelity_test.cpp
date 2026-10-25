// ui/kit ↔ 디자인 시스템 11절 대조 시험(c1) — 버튼 종류(주 · 보조 · 고스트 · 위험) · 작은 버튼 · 위험 확인의 버튼,
// 의미 배지의 기호(SVG 아이콘) + 글자 + 토큰 짝(3절 표).
#include <memory>

#include <QApplication>
#include <QLabel>
#include <QLayout>
#include <QPushButton>
#include <QTimer>
#include <gtest/gtest.h>

#include "support/qt_test_util.h"
#include "ui/icons.h"
#include "ui/kit/badge.h"
#include "ui/kit/buttons.h"
#include "ui/kit/danger_confirm.h"
#include "ui/metrics.h"
#include "ui/motion.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::ui::kit;
namespace ui = nvr::client::ui;

namespace {

class KitFidelityTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  }
};

QString css(const char* token) { return ui::ThemeManager::instance().color(QString::fromLatin1(token)).name(); }

}  // namespace

// 버튼 세 종류 + 위험: kind 속성과 앱 QSS 의 색(주 = ac 바탕 · inv 글자 600, 위험 = rec 바탕 · inv 글자, 고스트 = 투명 · tx2)
TEST_F(KitFidelityTest, ButtonKindsAndStyles) {
  std::unique_ptr<QPushButton> primary(primaryButton(QStringLiteral("적용")));
  std::unique_ptr<QPushButton> secondary(secondaryButton(QStringLiteral("취소")));
  std::unique_ptr<QPushButton> ghost(ghostButton(QStringLiteral("닫기")));
  std::unique_ptr<QPushButton> danger(dangerButton(QStringLiteral("삭제")));
  EXPECT_EQ(danger->property("kind").toString(), QStringLiteral("danger"));
  for (QPushButton* b : {primary.get(), secondary.get(), ghost.get(), danger.get()})
    EXPECT_EQ(b->height(), ui::metrics::kControl) << b->text().toStdString();

  const QString qss = qApp->styleSheet();
  EXPECT_TRUE(qss.contains(QStringLiteral("QPushButton[kind=\"primary\"] { background: %1; border-color: %1; color: %2; font-weight: 600; }")
                               .arg(css("ac"), css("inv"))));
  EXPECT_TRUE(qss.contains(QStringLiteral("QPushButton[kind=\"danger\"] { background: %1; border-color: %1; color: %2; font-weight: 600; }")
                               .arg(css("rec"), css("inv"))));
  EXPECT_TRUE(qss.contains(QStringLiteral("QPushButton[kind=\"ghost\"] { background: transparent; border-color: transparent; color: %1; }")
                               .arg(css("tx2"))));
  EXPECT_TRUE(qss.contains(QStringLiteral("QPushButton { background: %1; color: %2; border: 1px solid %3;")
                               .arg(css("pn"), css("tx"), css("ln2"))));

  // 작게 24 · 좌우 8 — 종류는 그대로
  setButtonSmall(primary.get());
  EXPECT_EQ(primary->height(), ui::metrics::kControlSmall);
  EXPECT_EQ(primary->property("buttonSize").toString(), QStringLiteral("small"));
  EXPECT_EQ(primary->property("kind").toString(), QStringLiteral("primary"));
  EXPECT_TRUE(qss.contains(QStringLiteral("QPushButton[buttonSize=\"small\"] { min-height: 22px; padding: 0 8px; }")));
  setButtonSmall(primary.get(), false);
  EXPECT_EQ(primary->height(), ui::metrics::kControl);
  EXPECT_FALSE(primary->property("buttonSize").isValid());
}

// 위험 확인: 실행 = 위험 버튼, 기본 버튼 = 취소(보조), 너비 400 · 안쪽 20, 실행 버튼과 16 이상 떨어짐
TEST_F(KitFidelityTest, DangerConfirmUsesDangerButton) {
  DangerConfirm dlg(QStringLiteral("녹화 끄기"), QStringLiteral("카메라 1대의 녹화가 멈춥니다."), QStringLiteral("정문 PTZ-01"),
                    QStringLiteral("녹화 끄기"));
  auto* exec = dlg.findChild<QPushButton*>(QStringLiteral("dangerExecute"));
  auto* cancel = dlg.findChild<QPushButton*>(QStringLiteral("dangerCancel"));
  ASSERT_TRUE(exec && cancel);
  EXPECT_EQ(exec->property("kind").toString(), QStringLiteral("danger"));
  EXPECT_FALSE(cancel->property("kind").isValid());
  EXPECT_TRUE(cancel->isDefault());
  EXPECT_FALSE(exec->isDefault());
  EXPECT_EQ(dlg.width(), ui::metrics::kDialogSmall);
  EXPECT_EQ(dlg.layout()->contentsMargins(), QMargins(20, 20, 20, 20));
  dlg.show();
  QApplication::processEvents();
  const int gap = exec->x() > cancel->x() ? exec->x() - (cancel->x() + cancel->width()) : cancel->x() - (exec->x() + exec->width());
  EXPECT_GE(gap, ui::metrics::kSpaceXl);
}

// 의미 배지(3절 표): 모든 종류가 모양(SVG 아이콘 — 선택만 없음) + 글자를 함께 보이고, 바탕 · 테두리 · 글자 토큰이 표와 같다.
TEST_F(KitFidelityTest, BadgeSymbolPlusTextForEveryKind) {
  struct Row {
    BadgeKind kind;
    const char* icon;
    const char *back, *border, *text;
  };
  const Row rows[] = {
      {BadgeKind::Recording, "record-fill", "bb", "bl", "tx"},
      {BadgeKind::NotRecording, "circle", "rs", "ln2", "tx3"},
      {BadgeKind::Event, "flag-fill", "wb", "wl", "evt"},
      {BadgeKind::Warning, "triangle-fill", "wb", "wl", "evt"},
      {BadgeKind::Error, "x-circle-fill", "bb", "bl", "rect"},
      {BadgeKind::Gap, "warning", "bb", "bl", "rect"},
      {BadgeKind::Critical, "diamond-fill", "bb", "rec", "rect"},
      {BadgeKind::Ok, "check-circle-fill", "okb", "okb", "okt"},
      {BadgeKind::Info, "info", "rs", "ln2", "tx2"},
      {BadgeKind::Switching, "arrows-clockwise", "wb", "wl", "evt"},
      {BadgeKind::Selected, "", "acb", "ac", "act"},
      {BadgeKind::Bookmark, "bookmark-simple-fill", "rs", "ln2", "pu"},
  };
  QStringList seen_icons;
  for (const Row& r : rows) {
    Badge b(r.kind, QStringLiteral("글자"));
    b.show();
    EXPECT_EQ(badgeIcon(r.kind), QString::fromLatin1(r.icon));
    EXPECT_EQ(b.height(), ui::metrics::kBadge);
    EXPECT_EQ(b.layout()->contentsMargins(), QMargins(7, 0, 7, 0));
    EXPECT_EQ(b.text(), QStringLiteral("글자"));
    auto labels = b.findChildren<QLabel*>();
    ASSERT_EQ(labels.size(), 2);
    QLabel* icon = labels[0];
    QLabel* text = labels[1];
    EXPECT_EQ(text->font().pixelSize(), ui::metrics::kTextSm);
    EXPECT_EQ(text->font().weight(), QFont::Medium);
    // 아이콘은 리소스에 있어 실제로 보인다(글자만 남는 종류가 없다) — 선택만 아이콘 없음
    EXPECT_EQ(icon->isVisible(), *r.icon != '\0') << r.icon;
    if (*r.icon) {
      EXPECT_FALSE(icon->pixmap().isNull()) << r.icon;
      EXPECT_FALSE(seen_icons.contains(QString::fromLatin1(r.icon))) << r.icon;  // 뜻마다 다른 모양
      seen_icons << QString::fromLatin1(r.icon);
    }
    const QString style = b.styleSheet();
    EXPECT_TRUE(style.contains(QStringLiteral("background: ") + css(r.back))) << r.icon << ' ' << style.toStdString();
    EXPECT_TRUE(style.contains(QStringLiteral("border: 1px solid ") + css(r.border))) << r.icon;
    EXPECT_TRUE(style.contains(QStringLiteral("color: ") + css(r.text))) << r.icon;
  }
  // 빨강 · 주황의 두 뜻은 모양으로 가른다(녹화 ≠ 오류 ≠ 공백 ≠ 심각, 이벤트 ≠ 주의)
  const QStringList reds = {badgeIcon(BadgeKind::Recording), badgeIcon(BadgeKind::Error), badgeIcon(BadgeKind::Gap),
                            badgeIcon(BadgeKind::Critical)};
  EXPECT_EQ(QSet<QString>(reds.begin(), reds.end()).size(), 4);
  EXPECT_NE(badgeIcon(BadgeKind::Event), badgeIcon(BadgeKind::Warning));
}

// 진행 중 버튼: 스피너 아이콘 + 비활성, 높이 그대로, 끄면 원래대로. 움직임 줄이기면 돌지 않는다.
TEST_F(KitFidelityTest, BusyButtonShowsSpinner) {
  std::unique_ptr<QPushButton> save(primaryButton(QStringLiteral("저장")));
  save->show();
  EXPECT_TRUE(save->icon().isNull());
  setButtonBusy(save.get(), true);
  EXPECT_FALSE(save->isEnabled());
  EXPECT_FALSE(save->icon().isNull());
  EXPECT_EQ(save->text(), QStringLiteral("저장"));
  EXPECT_EQ(save->height(), ui::metrics::kControl);
  auto* spinner = save->findChild<QTimer*>(QStringLiteral("busySpinner"));
  ASSERT_NE(spinner, nullptr);
  EXPECT_EQ(spinner->isActive(), !ui::motion::reducedMotion());
  setButtonBusy(save.get(), true);  // 다시 불러도 하나
  EXPECT_EQ(save->findChildren<QTimer*>(QStringLiteral("busySpinner")).size(), 1);
  setButtonBusy(save.get(), false);
  EXPECT_TRUE(save->isEnabled());
  EXPECT_TRUE(save->icon().isNull());
  EXPECT_EQ(save->findChild<QTimer*>(QStringLiteral("busySpinner")), nullptr);
}
