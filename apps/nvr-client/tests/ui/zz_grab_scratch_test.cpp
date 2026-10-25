// 임시 — 눈 확인용 grab(작업 끝에 지운다)
#include <QApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QStatusBar>
#include <QTest>
#include <QToolButton>
#include <QVBoxLayout>
#include <gtest/gtest.h>

#include "support/qt_test_util.h"
#include "ui/app_bar.h"
#include "ui/help_button.h"
#include "ui/kit/badge.h"
#include "ui/kit/buttons.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::ui;

TEST(ZzGrab, Parts) {
  const QString dir = qEnvironmentVariable("NVR_GRAB_DIR");
  if (dir.isEmpty()) GTEST_SKIP();
  test::tempDataDir();
  for (Theme t : {Theme::Dark, Theme::Light}) {
    ThemeManager::instance().setTheme(t);
    const QString th = themeId(t);
    {
      AppBar bar;
      bar.setUser(QStringLiteral("admin"));
      bar.setCrumb(QStringLiteral("관제센터 A"));
      ResourceSnapshot s;
      auto m = [](ResourceKind k, double p) { ResourceMetric r; r.kind = k; r.percent = p; r.detail = QStringLiteral("상세"); return r; };
      s.metrics = {m(ResourceKind::Cpu, 18), m(ResourceKind::Gpu, 31), m(ResourceKind::Ram, 72), m(ResourceKind::Disk, 91),
                   m(ResourceKind::Net, -1)};
      bar.setResources(s);
      bar.resize(1440, bar.height());
      bar.show();
      QTest::qWaitForWindowExposed(&bar);
      bar.grab().save(dir + QStringLiteral("/appbar-%1.png").arg(th));
      bar.findChild<QToolButton*>(QStringLiteral("badgeCpu"))->click();
      QApplication::processEvents();
      bar.resourcePopup()->grab().save(dir + QStringLiteral("/respopup-%1.png").arg(th));
      bar.resourcePopup()->close();
    }
    {
      QWidget host;
      host.resize(340, 260);
      auto* help = new HelpButton(QStringLiteral("S1-03 분할 프리셋"),
                                  QStringLiteral("타일 배치를 고릅니다. 누르면 바로 적용되고, 바꾼 배치는 자동 저장됩니다."),
                                  QStringLiteral("Ctrl+1~8 로도 바꿉니다."), &host);
      help->move(10, 10);
      host.show();
      QTest::qWaitForWindowExposed(&host);
      help->click();
      QApplication::processEvents();
      help->popup()->findChild<QToolButton*>(QStringLiteral("helpMore"))->click();
      QApplication::processEvents();
      help->popup()->grab().save(dir + QStringLiteral("/helppopup-%1.png").arg(th));
      host.grab().save(dir + QStringLiteral("/helpbutton-open-%1.png").arg(th));
      help->popup()->close();
    }
    {
      QWidget w;
      auto* box = new QVBoxLayout(&w);
      auto* row = new QHBoxLayout;
      row->addWidget(kit::primaryButton(QStringLiteral("주 버튼")));
      row->addWidget(kit::secondaryButton(QStringLiteral("보조")));
      row->addWidget(kit::ghostButton(QStringLiteral("고스트")));
      row->addWidget(kit::dangerButton(QStringLiteral("위험 · 확인")));
      auto* small = kit::secondaryButton(QStringLiteral("작게 24"));
      kit::setButtonSmall(small);
      row->addWidget(small);
      box->addLayout(row);
      auto* row2 = new QHBoxLayout;
      using K = kit::BadgeKind;
      for (auto [k, s] : std::initializer_list<std::pair<K, const char*>>{{K::Recording, "REC"}, {K::NotRecording, "녹화 안 됨"},
                                                                          {K::Event, "모션 14:32"}, {K::Warning, "주의 72%"},
                                                                          {K::Error, "끊김"}, {K::Critical, "심각"},
                                                                          {K::Ok, "정상"}, {K::Selected, "선택됨"},
                                                                          {K::Bookmark, "북마크"}, {K::Gap, "공백 12초"}})
        row2->addWidget(new kit::Badge(k, QString::fromUtf8(s)));
      box->addLayout(row2);
      w.show();
      QTest::qWaitForWindowExposed(&w);
      w.grab().save(dir + QStringLiteral("/kit-%1.png").arg(th));
    }
    {
      MainWindow mw;
      mw.resize(1440, 300);
      for (const char* s : {"노드 A", "연결됨"}) mw.addStatusWidget(new QLabel(QString::fromUtf8(s)));
      mw.addToolWindow(QStringLiteral("health"), QStringLiteral("시스템 상태"), nullptr);
      mw.show();
      QTest::qWaitForWindowExposed(&mw);
      mw.grab().save(dir + QStringLiteral("/mainwindow-%1.png").arg(th));
    }
  }
  ThemeManager::instance().setTheme(Theme::Dark);
}
