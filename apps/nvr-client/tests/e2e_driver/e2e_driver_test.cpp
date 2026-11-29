// 시험 드라이버 — 명령 파서(순수) · 위젯 트리에 대한 find · click · state · type · key · wait · grab · drag · invoke · TCP
#include <memory>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QDialog>
#include <QDir>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMimeData>
#include <QMouseEvent>
#include <QPushButton>
#include <QThread>
#include <QPainter>
#include <QShortcut>
#include <QTableWidget>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QVBoxLayout>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "e2e/e2e_driver.h"
#include "e2e/e2e_protocol.h"
#include "ui/theme.h"
#include "screens/screen_host.h"
#include "support/qt_test_util.h"
#include "ui/main_window.h"

using namespace nvr::client;
using e2e::E2eDriver;
using e2e::Op;
using e2e::parseCommand;

namespace {

QJsonObject parseReply(const QByteArray& line) {
  EXPECT_TRUE(line.endsWith('\n'));
  return QJsonDocument::fromJson(line).object();
}

// 누르기 · 놓기를 받은 위젯 이름을 적는다(끌기 시험)
class PressLog : public QWidget {
 public:
  explicit PressLog(QStringList* log) : log_(log) {}

 protected:
  void mousePressEvent(QMouseEvent*) override { *log_ << QStringLiteral("press:") + objectName(); }
  void mouseReleaseEvent(QMouseEvent*) override { *log_ << QStringLiteral("release:") + objectName(); }

 private:
  QStringList* log_;
};

// 끌어 놓기를 받아 놓인 MIME 형식을 적는다
class DropLog : public QWidget {
 public:
  DropLog() { setAcceptDrops(true); }
  QStringList formats;

 protected:
  void dragEnterEvent(QDragEnterEvent* e) override { e->acceptProposedAction(); }
  void dragMoveEvent(QDragMoveEvent* e) override { e->acceptProposedAction(); }
  void dropEvent(QDropEvent* e) override {
    formats = e->mimeData()->formats();
    e->acceptProposedAction();
  }
};

class DriverTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    auto* lay = new QVBoxLayout(&root);
    root.setObjectName(QStringLiteral("S99"));
    hidden_dup = new QLabel(QStringLiteral("숨은 것"));
    hidden_dup->setObjectName(QStringLiteral("S99-01"));
    hidden_dup->hide();
    label = new QLabel(QStringLiteral("정문 PTZ-01"));
    label->setObjectName(QStringLiteral("S99-01"));
    label->setProperty("tileState", QStringLiteral("T3"));
    button = new QPushButton(QStringLiteral("저장"));
    button->setObjectName(QStringLiteral("S99-02"));
    edit = new QLineEdit;
    edit->setObjectName(QStringLiteral("S99-03"));
    check = new QCheckBox(QStringLiteral("켜기"));
    check->setObjectName(QStringLiteral("S99-04"));
    from = new PressLog(&log);
    from->setObjectName(QStringLiteral("S99-05"));
    from->setMinimumSize(80, 40);
    to = new PressLog(&log);
    to->setObjectName(QStringLiteral("S99-06"));
    to->setMinimumSize(80, 40);
    for (QWidget* w : {static_cast<QWidget*>(hidden_dup), static_cast<QWidget*>(label), static_cast<QWidget*>(button),
                       static_cast<QWidget*>(edit), static_cast<QWidget*>(check), static_cast<QWidget*>(from),
                       static_cast<QWidget*>(to)})
      lay->addWidget(w);
    root.resize(320, 360);
    root.show();
    ASSERT_TRUE(test::waitFor([&] { return root.isVisible(); }));
  }

  // 한 줄 명령을 보내고 답을 기다린다
  QJsonObject run(const QByteArray& line, int timeout_ms = 5000) {
    auto out = std::make_shared<QByteArray>();
    driver.executeLine(line, [out](const QByteArray& reply) { *out = reply; });
    EXPECT_TRUE(test::waitFor([&] { return !out->isEmpty(); }, timeout_ms)) << line.constData();
    return out->isEmpty() ? QJsonObject{} : parseReply(*out);
  }

  QWidget root;
  QLabel* hidden_dup = nullptr;
  QLabel* label = nullptr;
  QPushButton* button = nullptr;
  QLineEdit* edit = nullptr;
  QCheckBox* check = nullptr;
  QStringList log;
  PressLog* from = nullptr;
  PressLog* to = nullptr;
  E2eDriver driver;
};

}  // namespace

TEST(E2eProtocolTest, ParsesEveryCommand) {
  struct Case {
    const char* line;
    Op op;
  };
  const Case cases[] = {
      {R"({"cmd":"find","objectName":"S1"})", Op::Find},
      {R"({"cmd":"click","objectName":"S1-01"})", Op::Click},
      {R"({"cmd":"dblclick","objectName":"S1-01"})", Op::DoubleClick},
      {R"({"cmd":"rightclick","objectName":"S1-01"})", Op::RightClick},
      {R"({"cmd":"type","text":"관리자"})", Op::Type},
      {R"({"cmd":"key","seq":"Ctrl+Shift+F"})", Op::Key},
      {R"({"cmd":"drag","from":"S1-02","to":"S1-03"})", Op::Drag},
      {R"({"cmd":"wait","objectName":"S1","property":"tileState","value":"T1","timeout_ms":100})", Op::Wait},
      {R"({"cmd":"grab","window":true,"path":"a.png"})", Op::Grab},
      {R"({"cmd":"grab","objectName":"S1","path":"a.png"})", Op::Grab},
      {R"({"cmd":"state","objectName":"S1"})", Op::State},
      {R"({"cmd":"invoke","intent":"playback.open","args":{"at_us":1}})", Op::Invoke},
      {R"({"cmd":"invoke","intent":"system.health"})", Op::Invoke},
      {R"({"cmd":"record","on":true,"dir":"frames","fps":10,"redact":["a"]})", Op::Record},
      {R"({"cmd":"record","on":false})", Op::Record},
  };
  for (const Case& c : cases) {
    const auto r = parseCommand(c.line);
    ASSERT_TRUE(r.command) << c.line << " → " << r.error.toStdString();
    EXPECT_EQ(r.command->op, c.op) << c.line;
  }
  const auto wait = parseCommand(R"({"id":7,"cmd":"wait","objectName":"S1","timeout_ms":250})" "\r\n");
  ASSERT_TRUE(wait.command);
  EXPECT_EQ(wait.command->objectName, QStringLiteral("S1"));
  EXPECT_EQ(wait.command->timeout_ms, 250);
  EXPECT_EQ(wait.command->id.toInt(), 7);
  EXPECT_EQ(parseCommand(R"({"cmd":"find","objectName":"S1"})").command->timeout_ms, 5000);
  EXPECT_EQ(e2e::opName(Op::DoubleClick), QStringLiteral("dblclick"));
}

TEST(E2eProtocolTest, RejectsBadLines) {
  const char* bad[] = {
      "not json",
      R"([1,2])",
      R"({"objectName":"S1"})",
      R"({"cmd":"fly","objectName":"S1"})",
      R"({"cmd":"find"})",
      R"({"cmd":"click","objectName":""})",
      R"({"cmd":"type"})",
      R"({"cmd":"key","seq":""})",
      R"({"cmd":"drag","from":"a"})",
      R"({"cmd":"grab","objectName":"S1"})",
      R"({"cmd":"grab","path":"a.png"})",
      R"({"cmd":"invoke"})",
      R"({"cmd":"invoke","intent":"x","args":[1]})",
      R"({"cmd":"wait","objectName":"S1","timeout_ms":-1})",
      R"({"cmd":"wait","objectName":"S1","timeout_ms":"1s"})",
  };
  for (const char* line : bad) {
    const auto r = parseCommand(line);
    EXPECT_FALSE(r.command) << line;
    EXPECT_FALSE(r.error.isEmpty()) << line;
  }
  // 실패해도 id 는 돌려준다
  EXPECT_EQ(parseCommand(R"({"id":"x1","cmd":"fly"})").id.toString(), QStringLiteral("x1"));
}

TEST(E2eProtocolTest, ReplyLinesAndValueMatching) {
  const QJsonObject ok = parseReply(e2e::okLine(3, {{QStringLiteral("count"), 2}}));
  EXPECT_EQ(ok.value(QLatin1StringView("id")).toInt(), 3);
  EXPECT_TRUE(ok.value(QLatin1StringView("ok")).toBool());
  EXPECT_EQ(ok.value(QLatin1StringView("count")).toInt(), 2);
  const QJsonObject err = parseReply(e2e::errorLine(QJsonValue::Null, QStringLiteral("안 됨")));
  EXPECT_FALSE(err.value(QLatin1StringView("ok")).toBool());
  EXPECT_EQ(err.value(QLatin1StringView("error")).toString(), QStringLiteral("안 됨"));

  EXPECT_TRUE(e2e::valueMatches(QJsonValue(QStringLiteral("T1")), QVariant(QStringLiteral("T1"))));
  EXPECT_FALSE(e2e::valueMatches(QJsonValue(QStringLiteral("T1")), QVariant(QStringLiteral("T10"))));
  EXPECT_TRUE(e2e::valueMatches(QJsonValue(true), QVariant(true)));
  EXPECT_TRUE(e2e::valueMatches(QJsonValue(QStringLiteral("true")), QVariant(true)));
  EXPECT_FALSE(e2e::valueMatches(QJsonValue(true), QVariant(false)));
  EXPECT_TRUE(e2e::valueMatches(QJsonValue(3), QVariant(3)));
  EXPECT_TRUE(e2e::valueMatches(QJsonValue(QStringLiteral("3")), QVariant(3)));
  EXPECT_FALSE(e2e::valueMatches(QJsonValue(3), QVariant()));
  // 목록 속성(tileStates)에 글 하나를 기대하면 「들어 있음」(sb5 — 이벤트 표시 T3 가 남아도 T1 이 들어 있는지)
  const QVariant states(QStringList{QStringLiteral("T1"), QStringLiteral("T3")});
  EXPECT_TRUE(e2e::valueMatches(QJsonValue(QStringLiteral("T1")), states));
  EXPECT_TRUE(e2e::valueMatches(QJsonValue(QStringLiteral("T3")), states));
  EXPECT_FALSE(e2e::valueMatches(QJsonValue(QStringLiteral("T2")), states));
  EXPECT_FALSE(e2e::valueMatches(QJsonValue(QStringLiteral("T1")), QVariant(QStringList{})));
  // 목록을 목록으로 기대하면 예전처럼 통째로 같아야 한다(s1-tile-maximize-main)
  EXPECT_TRUE(e2e::valueMatches(QJsonArray{QStringLiteral("T1"), QStringLiteral("T3")}, states));
  EXPECT_FALSE(e2e::valueMatches(QJsonArray{QStringLiteral("T1")}, states));
  // 글 하나인 속성(대표 tileState)에 목록을 기대하면 「그 중 하나와 같음」
  const QJsonArray live{QStringLiteral("T1"), QStringLiteral("T3"), QStringLiteral("T3s")};
  EXPECT_TRUE(e2e::valueMatches(live, QVariant(QStringLiteral("T3"))));
  EXPECT_TRUE(e2e::valueMatches(live, QVariant(QStringLiteral("T3s"))));
  EXPECT_FALSE(e2e::valueMatches(live, QVariant(QStringLiteral("T4"))));
  EXPECT_FALSE(e2e::valueMatches(live, QVariant(QStringLiteral("T12"))));
  EXPECT_FALSE(e2e::valueMatches(QJsonArray{}, QVariant(QStringLiteral("T1"))));
}

TEST_F(DriverTest, FindPrefersVisibleAndCounts) {
  int count = 0;
  EXPECT_EQ(E2eDriver::findWidget(QStringLiteral("S99-01"), &count), label);
  EXPECT_EQ(count, 2);
  EXPECT_EQ(E2eDriver::findWidget(QStringLiteral("S99")), &root);  // 최상위 창 자신도 찾는다
  EXPECT_EQ(E2eDriver::findWidget(QStringLiteral("없음")), nullptr);

  const QJsonObject r = run(R"({"id":1,"cmd":"find","objectName":"S99-01"})");
  EXPECT_TRUE(r.value(QLatin1StringView("ok")).toBool());
  EXPECT_EQ(r.value(QLatin1StringView("count")).toInt(), 2);
  EXPECT_EQ(r.value(QLatin1StringView("class")).toString(), QStringLiteral("QLabel"));
  const QJsonObject miss = run(R"({"id":2,"cmd":"find","objectName":"S99-77"})");
  EXPECT_FALSE(miss.value(QLatin1StringView("ok")).toBool());
  EXPECT_EQ(miss.value(QLatin1StringView("id")).toInt(), 2);
}

TEST_F(DriverTest, StateReportsTextEnabledCheckedAndDynamicProperties) {
  const QJsonObject s = run(R"({"cmd":"state","objectName":"S99-01"})");
  EXPECT_TRUE(s.value(QLatin1StringView("visible")).toBool());
  EXPECT_TRUE(s.value(QLatin1StringView("enabled")).toBool());
  EXPECT_EQ(s.value(QLatin1StringView("text")).toString(), QStringLiteral("정문 PTZ-01"));
  EXPECT_EQ(s.value(QLatin1StringView("tileState")).toString(), QStringLiteral("T3"));
  EXPECT_EQ(s.value(QLatin1StringView("geometry")).toArray().size(), 4);

  button->setEnabled(false);
  check->setChecked(true);
  EXPECT_FALSE(run(R"({"cmd":"state","objectName":"S99-02"})").value(QLatin1StringView("enabled")).toBool(true));
  EXPECT_TRUE(run(R"({"cmd":"state","objectName":"S99-04"})").value(QLatin1StringView("checked")).toBool());
}

TEST_F(DriverTest, ClickPressesButtonAndRefusesDisabled) {
  int clicks = 0;
  QObject::connect(button, &QPushButton::clicked, [&] { ++clicks; });
  EXPECT_TRUE(run(R"({"cmd":"click","objectName":"S99-02"})").value(QLatin1StringView("ok")).toBool());
  EXPECT_TRUE(test::waitFor([&] { return clicks == 1; }));

  check->setChecked(false);
  EXPECT_TRUE(run(R"({"cmd":"click","objectName":"S99-04"})").value(QLatin1StringView("ok")).toBool());
  EXPECT_TRUE(test::waitFor([&] { return check->isChecked(); }));

  button->setEnabled(false);
  EXPECT_FALSE(run(R"({"cmd":"click","objectName":"S99-02"})").value(QLatin1StringView("ok")).toBool(true));
  hidden_dup->setObjectName(QStringLiteral("S99-09"));
  EXPECT_FALSE(run(R"({"cmd":"click","objectName":"S99-09"})").value(QLatin1StringView("ok")).toBool(true));
}

TEST_F(DriverTest, TypeAndKeyGoToNamedWidget) {
  EXPECT_TRUE(run(R"({"cmd":"type","objectName":"S99-03","text":"admin 관리자"})").value(QLatin1StringView("ok")).toBool());
  EXPECT_TRUE(test::waitFor([&] { return edit->text() == QStringLiteral("admin 관리자"); }));
  EXPECT_TRUE(run(R"({"cmd":"key","objectName":"S99-03","seq":"Backspace"})").value(QLatin1StringView("ok")).toBool());
  EXPECT_TRUE(test::waitFor([&] { return edit->text() == QStringLiteral("admin 관리"); }));
}

TEST_F(DriverTest, WaitForPropertyAndTimeout) {
  label->setProperty("tileState", QStringLiteral("T1"));
  QTimer::singleShot(150, label, [this] { label->setProperty("tileState", QStringLiteral("T2")); });
  const QJsonObject r =
      run(R"({"cmd":"wait","objectName":"S99-01","property":"tileState","value":"T2","timeout_ms":3000})");
  EXPECT_TRUE(r.value(QLatin1StringView("ok")).toBool()) << r.value(QLatin1StringView("error")).toString().toStdString();
  EXPECT_GE(r.value(QLatin1StringView("elapsed_ms")).toDouble(), 100);

  const QJsonObject t = run(R"({"cmd":"wait","objectName":"S99-01","property":"tileState","value":"T9","timeout_ms":120})");
  EXPECT_FALSE(t.value(QLatin1StringView("ok")).toBool(true));
  EXPECT_TRUE(t.value(QLatin1StringView("error")).toString().contains(QStringLiteral("T2")));

  // 목록 속성(tileStates)도 시간 초과 글에 실제 값이 나온다 — 빈 값 '' 이면 무엇이 끼었는지 모른다(C4 bb8e #14)
  label->setProperty("tileStates", QStringList{QStringLiteral("T1"), QStringLiteral("T3")});
  const QJsonObject l = run(R"({"cmd":"wait","objectName":"S99-01","property":"tileStates","value":["T1","T2"],"timeout_ms":120})");
  EXPECT_FALSE(l.value(QLatin1StringView("ok")).toBool(true));
  EXPECT_TRUE(l.value(QLatin1StringView("error")).toString().contains(QStringLiteral("'T1,T3'")))
      << l.value(QLatin1StringView("error")).toString().toStdString();

  // 나타나기 · 사라지기
  QTimer::singleShot(100, hidden_dup, [this] {
    hidden_dup->setObjectName(QStringLiteral("S99-08"));
    hidden_dup->show();
  });
  EXPECT_TRUE(run(R"({"cmd":"wait","objectName":"S99-08","timeout_ms":3000})").value(QLatin1StringView("ok")).toBool());
  QTimer::singleShot(100, hidden_dup, [this] { delete hidden_dup; });
  EXPECT_TRUE(run(R"({"cmd":"wait","objectName":"S99-08","property":"visible","value":false,"timeout_ms":3000})")
                  .value(QLatin1StringView("ok"))
                  .toBool());
}

TEST_F(DriverTest, GrabSavesPngWithScale) {
  QTemporaryDir dir;
  const QString path = dir.filePath(QStringLiteral("sub/root.png"));
  const QByteArray line =
      QJsonDocument(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("grab")},
                                {QStringLiteral("objectName"), QStringLiteral("S99")},
                                {QStringLiteral("path"), path}})
          .toJson(QJsonDocument::Compact);
  const QJsonObject r = run(line);
  ASSERT_TRUE(r.value(QLatin1StringView("ok")).toBool()) << r.value(QLatin1StringView("error")).toString().toStdString();
  QImage img(path);
  ASSERT_FALSE(img.isNull());
  const double dpr = r.value(QLatin1StringView("dpr")).toDouble();
  EXPECT_EQ(img.width(), qRound(root.width() * dpr));
  EXPECT_EQ(img.width(), r.value(QLatin1StringView("width")).toInt());
  EXPECT_NEAR(img.dotsPerMeterX() * 0.0254, 96.0 * dpr, 1.0);
}

// 증빙 캡처(U-053): 주 창의 소유 대화 상자(로그인 실패 상자 같은 것)는 주 창 grab 에 안 들어간다 —
// all_windows 면 보이는 최상위 창을 화면 자리대로 한 그림에 겹쳐 그리고, 응답 windows 에 각 창 자리를 남긴다.
TEST_F(DriverTest, GrabAllWindowsIncludesOwnedDialog) {
  root.hide();  // 고정 위젯 창은 이 시험의 그림에 넣지 않는다
  QMainWindow main;
  main.setObjectName(QStringLiteral("S98"));
  main.setGeometry(100, 100, 300, 200);
  main.setPalette(QPalette(QColor(10, 20, 30)));
  main.setAutoFillBackground(true);
  main.show();
  QDialog dlg(&main);  // 주 창이 소유한 상자 — 별도 최상위 창이다
  dlg.setObjectName(QStringLiteral("S98-dialog"));
  dlg.setGeometry(150, 130, 120, 80);
  dlg.setPalette(QPalette(QColor(250, 0, 200)));
  dlg.setAutoFillBackground(true);
  dlg.show();
  ASSERT_TRUE(test::waitFor([&] { return main.isVisible() && dlg.isVisible(); }));
  const QColor dlgColor(250, 0, 200);
  auto hasColor = [&](const QImage& img) {
    for (int y = 0; y < img.height(); y += 2)
      for (int x = 0; x < img.width(); x += 2)
        if (img.pixelColor(x, y) == dlgColor) return true;
    return false;
  };
  QTemporaryDir dir;
  auto grab = [&](bool all, const QString& name) {
    QJsonObject cmd{{QStringLiteral("cmd"), QStringLiteral("grab")},
                    {QStringLiteral("window"), true},
                    {QStringLiteral("path"), dir.filePath(name)}};
    if (all) cmd.insert(QStringLiteral("all_windows"), true);
    return run(QJsonDocument(cmd).toJson(QJsonDocument::Compact));
  };

  // 예전 그대로: 주 창만 — 상자 색이 없다
  const QJsonObject only = grab(false, QStringLiteral("main.png"));
  ASSERT_TRUE(only.value(QLatin1StringView("ok")).toBool()) << only.value(QLatin1StringView("error")).toString().toStdString();
  EXPECT_FALSE(hasColor(QImage(dir.filePath(QStringLiteral("main.png")))));

  // all_windows: 상자가 주 창 위 그 자리에 들어간다
  const QJsonObject all = grab(true, QStringLiteral("all.png"));
  ASSERT_TRUE(all.value(QLatin1StringView("ok")).toBool()) << all.value(QLatin1StringView("error")).toString().toStdString();
  const QImage img(dir.filePath(QStringLiteral("all.png")));
  ASSERT_FALSE(img.isNull());
  const double dpr = all.value(QLatin1StringView("dpr")).toDouble();
  QJsonObject dlgEntry;
  for (const QJsonValue& v : all.value(QLatin1StringView("windows")).toArray())
    if (v.toObject().value(QLatin1StringView("objectName")).toString() == QStringLiteral("S98-dialog")) dlgEntry = v.toObject();
  ASSERT_FALSE(dlgEntry.isEmpty()) << "windows 에 상자가 없다";
  const QJsonArray rect = dlgEntry.value(QLatin1StringView("rect")).toArray();  // 그림 안 논리 좌표
  const QPoint centre(qRound((rect[0].toInt() + rect[2].toInt() / 2) * dpr), qRound((rect[1].toInt() + rect[3].toInt() / 2) * dpr));
  EXPECT_EQ(img.pixelColor(centre), dlgColor);
  // 상자는 주 창 안쪽 자리(50, 30)에 — 주 창이 그림 원점
  EXPECT_EQ(rect[0].toInt(), 50);
  EXPECT_EQ(rect[1].toInt(), 30);
  EXPECT_EQ(img.width(), qRound(300 * dpr));
}

// 증빙 가림(t183 E1): "redact" 낱말이 글에 든 보이는 글 위젯은 그림에서 검게 — 조작 잠금 띠 「관제석 <PC 이름>」 처럼
TEST_F(DriverTest, GrabRedactsWidgetsWhoseTextHasWords) {
  QMainWindow main;
  main.setGeometry(100, 100, 300, 200);
  auto* box = new QWidget;
  auto* lay = new QVBoxLayout(box);
  auto* secret = new QLabel(QStringLiteral("관제석 Host-E2E · 14:02 부터"));
  auto* plain = new QLabel(QStringLiteral("조작 잠김"));
  for (QLabel* l : {secret, plain}) {
    l->setAutoFillBackground(true);
    l->setPalette(QPalette(QColor(250, 250, 250)));
    l->setMinimumHeight(40);
    lay->addWidget(l);
  }
  main.setCentralWidget(box);
  main.show();
  ASSERT_TRUE(test::waitFor([&] { return main.isVisible(); }));
  QTemporaryDir dir;
  const QString path = dir.filePath(QStringLiteral("r.png"));
  const QJsonObject r = run(QJsonDocument(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("grab")},
                                                      {QStringLiteral("window"), true},
                                                      {QStringLiteral("redact"), QJsonArray{QStringLiteral("host-e2e")}},
                                                      {QStringLiteral("path"), path}})
                                .toJson(QJsonDocument::Compact));
  ASSERT_TRUE(r.value(QLatin1StringView("ok")).toBool()) << r.value(QLatin1StringView("error")).toString().toStdString();
  EXPECT_EQ(r.value(QLatin1StringView("redacted")).toInt(), 1);  // 대소문자 무시 · 든 위젯 하나만
  const QImage img(path);
  const double dpr = r.value(QLatin1StringView("dpr")).toDouble();
  auto at = [&](QWidget* x) {
    const QPoint c = x->mapTo(&main, x->rect().center());
    return img.pixelColor(qRound(c.x() * dpr), qRound(c.y() * dpr));
  };
  EXPECT_EQ(at(secret), QColor(Qt::black));
  EXPECT_NE(at(plain), QColor(Qt::black));

  // redact_names: 글과 상관없이 그 objectName 자리를 칠한다(S1-18-since · S16-05-label)
  plain->setObjectName(QStringLiteral("S1-18-since"));
  const QString path2 = dir.filePath(QStringLiteral("n.png"));
  const QJsonObject r2 = run(QJsonDocument(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("grab")},
                                                       {QStringLiteral("window"), true},
                                                       {QStringLiteral("redact_names"), QJsonArray{QStringLiteral("S1-18-since")}},
                                                       {QStringLiteral("path"), path2}})
                                 .toJson(QJsonDocument::Compact));
  ASSERT_TRUE(r2.value(QLatin1StringView("ok")).toBool());
  EXPECT_EQ(r2.value(QLatin1StringView("redacted")).toInt(), 1);
  const QImage img2(path2);
  const QPoint pc = plain->mapTo(&main, plain->rect().center());
  EXPECT_EQ(img2.pixelColor(qRound(pc.x() * dpr), qRound(pc.y() * dpr)), QColor(Qt::black));
  const QPoint sc = secret->mapTo(&main, secret->rect().center());
  EXPECT_NE(img2.pixelColor(qRound(sc.x() * dpr), qRound(sc.y() * dpr)), QColor(Qt::black));  // 낱말을 안 줬으니 그대로
}

// 찍기(U-064, gdigrab → 앱 안 grab): record{on, dir, fps?, redact?, redact_names?} — 켜 둔 동안 fps 마다 증빙 grab 과 같은 그림(보이는
// 최상위 창 합성 + 가림)을 <dir>/frame-NNNNN.jpg 로 쓴다. 화면을 찍지 않으므로 다른 창이 위에 와도 · 화면 합성과 상관없이 · offscreen
// 에서도 찍힌다(01-first-install S8-03 이 헤디드 화면 덮개로 안 가려진 결함 · 06 터미널이 찍힌 결함, 총괄 19:34 · 19:37).
// 끄면 frames(쓴 수) · ms(걸린 시간)를 돌려준다 — 실행기가 frames/ms 로 실제 fps 를 정해 ffmpeg 로 묶는다.
TEST_F(DriverTest, RecordWritesRedactedFramesUntilOff) {
  EXPECT_FALSE(parseCommand(R"({"cmd":"record"})").command);                 // on 이 없으면 거절
  EXPECT_FALSE(parseCommand(R"({"cmd":"record","on":true})").command);       // 켤 때는 dir
  EXPECT_TRUE(parseCommand(R"({"cmd":"record","on":false})").command);
  const QString before = qApp->styleSheet();
  qApp->setStyleSheet(ui::themeStyleSheet(ui::Theme::Dark));  // 실제 앱처럼 테마 스타일시트 아래
  QMainWindow main;
  main.setGeometry(120, 110, 640, 220);
  auto* bar = new QWidget;
  auto* row = new QHBoxLayout(bar);
  auto* host = new QLineEdit(QStringLiteral("10.0.0.1"));
  host->setMinimumWidth(200);
  host->hide();  // 직접 입력 칸 — 처음엔 숨김
  auto* nic = new QComboBox;
  nic->setObjectName(QStringLiteral("S8-03"));
  nic->addItem(QStringLiteral("192.168.0.0/24 · 이더넷"));
  nic->setMinimumSize(200, 40);
  auto* secret = new QLabel(QStringLiteral("관제석 Host-E2E"));
  secret->setMinimumHeight(40);
  row->addWidget(host);
  row->addWidget(nic);
  row->addWidget(secret);
  row->addStretch(1);
  main.setCentralWidget(bar);
  main.show();
  ASSERT_TRUE(test::waitFor([&] { return main.isVisible() && nic->isVisible(); }));
  QTemporaryDir dir;
  const QString frames = dir.filePath(QStringLiteral("frames"));
  const QJsonObject on = run(QJsonDocument(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("record")},
                                                       {QStringLiteral("on"), true},
                                                       {QStringLiteral("dir"), frames},
                                                       {QStringLiteral("fps"), 10},
                                                       {QStringLiteral("redact"), QJsonArray{QStringLiteral("host-e2e")}},
                                                       {QStringLiteral("redact_names"), QJsonArray{QStringLiteral("S8-03")}}})
                                 .toJson(QJsonDocument::Compact));
  ASSERT_TRUE(on.value(QLatin1StringView("ok")).toBool()) << on.value(QLatin1StringView("error")).toString().toStdString();
  const QPoint first = nic->mapTo(&main, nic->rect().center());
  const QPoint label = secret->mapTo(&main, secret->rect().center());
  QTest::qWait(350);
  host->show();  // 직접 입력 모드 — 콤보가 오른쪽으로 밀린다
  ASSERT_TRUE(test::waitFor([&] { return nic->mapTo(&main, nic->rect().center()).x() > first.x() + 100; }));
  const QPoint moved = nic->mapTo(&main, nic->rect().center());
  const QString count_before_off = QString::number(QDir(frames).entryList({QStringLiteral("frame-*.jpg")}, QDir::Files).size());
  ASSERT_TRUE(test::waitFor([&] { return QDir(frames).entryList({QStringLiteral("frame-*.jpg")}, QDir::Files).size() >=
                                         count_before_off.toInt() + 3; }));
  const QJsonObject off = run(R"({"cmd":"record","on":false})");
  ASSERT_TRUE(off.value(QLatin1StringView("ok")).toBool());
  const QStringList files = QDir(frames).entryList({QStringLiteral("frame-*.jpg")}, QDir::Files, QDir::Name);
  EXPECT_EQ(off.value(QLatin1StringView("frames")).toInt(), files.size());
  EXPECT_GT(off.value(QLatin1StringView("ms")).toInt(), 0);
  ASSERT_GE(files.size(), 5);
  EXPECT_EQ(files.first(), QStringLiteral("frame-00000.jpg"));
  const double dpr = main.devicePixelRatioF();
  auto dark = [&](const QImage& img, const QPoint& p) { return qGray(img.pixel(qRound(p.x() * dpr), qRound(p.y() * dpr))) < 40; };
  const QImage head(QDir(frames).filePath(files.first()));
  const QImage tail(QDir(frames).filePath(files.last()));
  EXPECT_TRUE(dark(head, first)) << "자동 검색 모드의 콤보 자리가 칠해져야 한다";
  EXPECT_TRUE(dark(tail, moved)) << "밀려난 콤보의 새 자리가 칠해져야 한다";
  EXPECT_TRUE(dark(head, label)) << "낱말이 든 글 위젯도 칠한다";
  // 끈 뒤에는 더 쓰지 않는다
  QTest::qWait(300);
  EXPECT_EQ(QDir(frames).entryList({QStringLiteral("frame-*.jpg")}, QDir::Files).size(), files.size());
  qApp->setStyleSheet(before);
}

// 찍기 안전장치(t17s 실카메라 real-s2-grid-merge — 녹화 중 #29 grab 응답이 11분 안 옴 · 프레임 6879장, 총괄 23:58):
// ① 그리기가 녹화 주기보다 느려도(실영상 grab) 소켓으로 온 명령에 답한다 — 다음 프레임은 앞 프레임이 끝난 뒤 예약(고정 주기가 이벤트를 굶기지 않게)
// ② max_frames 를 넘으면 스스로 끈다(끄는 명령이 안 와도 디스크를 채우지 않게), 끄면 capped 로 알린다.
namespace {
class SlowPaint : public QWidget {
 public:
  using QWidget::QWidget;
 protected:
  void paintEvent(QPaintEvent*) override {
    QThread::msleep(150);  // 실영상 타일처럼 그리기가 녹화 주기(100ms)보다 느리다
    QPainter(this).fillRect(rect(), Qt::darkGray);
  }
};
}  // namespace

TEST_F(DriverTest, RecordWithSlowFramesStillAnswersSocketCommandsAndCapsFrames) {
  QMainWindow main;
  main.setGeometry(120, 110, 320, 200);
  main.setCentralWidget(new SlowPaint);
  main.show();
  ASSERT_TRUE(test::waitFor([&] { return main.isVisible(); }));
  ASSERT_TRUE(driver.listen(0));
  QTcpSocket s;
  s.connectToHost(QHostAddress::LocalHost, driver.port());
  ASSERT_TRUE(test::waitFor([&] { return s.state() == QAbstractSocket::ConnectedState; }));
  QTemporaryDir dir;
  const QString frames = dir.filePath(QStringLiteral("frames"));
  QList<QJsonObject> replies;
  const auto send = [&](const QJsonObject& o, int timeout_ms) {
    s.write(QJsonDocument(o).toJson(QJsonDocument::Compact) + "\n");
    const qsizetype before = replies.size();
    const bool got = test::waitFor([&] {
      while (s.canReadLine()) replies << QJsonDocument::fromJson(s.readLine()).object();
      return replies.size() > before;
    }, timeout_ms);
    return got ? replies.last() : QJsonObject{};
  };
  const QJsonObject on = send(QJsonObject{{QStringLiteral("id"), 1},
                                          {QStringLiteral("cmd"), QStringLiteral("record")},
                                          {QStringLiteral("on"), true},
                                          {QStringLiteral("dir"), frames},
                                          {QStringLiteral("fps"), 10},
                                          {QStringLiteral("max_frames"), 12}},
                              5000);
  ASSERT_TRUE(on.value(QLatin1StringView("ok")).toBool()) << on.value(QLatin1StringView("error")).toString().toStdString();
  QElapsedTimer since_on;
  since_on.start();
  // ① 녹화 중에도 명령(창 grab · find)에 몇 초 안에 답한다
  for (int i = 0; i < 3; ++i) {
    QTest::qWait(250);
    const QJsonObject r = send(QJsonObject{{QStringLiteral("id"), 10 + i},
                                           {QStringLiteral("cmd"), QStringLiteral("grab")},
                                           {QStringLiteral("window"), true},
                                           {QStringLiteral("path"), dir.filePath(QStringLiteral("g%1.png").arg(i))}},
                               3000);
    ASSERT_TRUE(r.value(QLatin1StringView("ok")).toBool()) << "녹화 중 명령 " << i << " 에 답이 없다";
  }
  // ② 12 장을 넘으면 스스로 끈다
  const auto count = [&] { return QDir(frames).entryList({QStringLiteral("frame-*.jpg")}, QDir::Files).size(); };
  ASSERT_TRUE(test::waitFor([&] { return count() >= 12; }, 10000));
  QTest::qWait(1500);  // 상한 뒤 넉넉히 기다린다 — 아래 ms 단언의 여유(병렬 ctest 에서 흔들리지 않게, t183 MINOR)
  EXPECT_EQ(count(), 12) << "상한을 넘어 더 쓰지 않는다";
  const QJsonObject off = send(QJsonObject{{QStringLiteral("id"), 2}, {QStringLiteral("cmd"), QStringLiteral("record")}, {QStringLiteral("on"), false}}, 3000);
  EXPECT_EQ(off.value(QLatin1StringView("frames")).toInt(), 12);
  EXPECT_TRUE(off.value(QLatin1StringView("capped")).toBool());
  // t183 MINOR: 상한에 닿은 뒤의 ms 는 닿은 시각까지(끈 시각까지면 실행기 fps = frames ÷ ms 가 낮아져 영상이 늘어진다) — 끄기 전 1500ms 를 기다렸다
  // 드라이버 시계는 record on 을 처리하며 첫 프레임(그리기 150ms)을 찍은 뒤 답해 since_on 보다 먼저 시작한다 — 여유 300ms(끈 시각까지 세면
  // ms 가 since_on 보다 커져 여전히 걸린다)
  EXPECT_LT(off.value(QLatin1StringView("ms")).toInt() + 300, since_on.elapsed())
      << off.value(QLatin1StringView("ms")).toInt() << " / " << since_on.elapsed();
}

// state + "cell": [행, 열] — 항목 보기(QAbstractItemView)의 그 칸 DisplayRole 글을 cellText 로(t17s 요청 · t183 MINOR)
TEST_F(DriverTest, StateReadsItemViewCellText) {
  QTableWidget table(2, 2);
  table.setObjectName(QStringLiteral("S99-20"));
  table.setItem(0, 0, new QTableWidgetItem(QStringLiteral("HQ Lobby")));
  table.setItem(1, 1, new QTableWidgetItem(QStringLiteral("녹화 중")));
  table.show();
  ASSERT_TRUE(test::waitFor([&] { return table.isVisible(); }));

  QJsonObject r = run(R"({"cmd":"state","objectName":"S99-20","cell":[1,1]})");
  ASSERT_TRUE(r.value(QLatin1StringView("ok")).toBool()) << r.value(QLatin1StringView("error")).toString().toStdString();
  EXPECT_EQ(r.value(QLatin1StringView("cellText")).toString(), QStringLiteral("녹화 중"));
  r = run(R"({"cmd":"state","objectName":"S99-20","cell":[0,0]})");
  EXPECT_EQ(r.value(QLatin1StringView("cellText")).toString(), QStringLiteral("HQ Lobby"));
  // 모델 밖 칸 · 항목 보기가 아닌 위젯은 실패(조용히 빈 글로 통과하지 않게)
  EXPECT_FALSE(run(R"({"cmd":"state","objectName":"S99-20","cell":[5,0]})").value(QLatin1StringView("ok")).toBool());
  EXPECT_FALSE(run(R"({"cmd":"state","objectName":"S99-02","cell":[0,0]})").value(QLatin1StringView("ok")).toBool());
  // cell 이 없으면 예전 그대로(cellText 없음)
  EXPECT_FALSE(run(R"({"cmd":"state","objectName":"S99-20"})").contains(QLatin1StringView("cellText")));
}

TEST_F(DriverTest, DragPressesOnSourceAndReleasesOnTarget) {
  const QJsonObject r = run(R"({"cmd":"drag","from":"S99-05","to":"S99-06"})");
  ASSERT_TRUE(r.value(QLatin1StringView("ok")).toBool()) << r.value(QLatin1StringView("error")).toString().toStdString();
  EXPECT_FALSE(r.value(QLatin1StringView("native")).toBool(true));  // 늘 합성 이벤트(OS 입력 없음)
  EXPECT_TRUE(test::waitFor([&] { return log.size() >= 2; }));
  EXPECT_EQ(log, (QStringList{QStringLiteral("press:S99-05"), QStringLiteral("release:S99-06")}));
}

// QDrag 원천(끌기를 켠 항목 보기)은 누르기 · 움직이기 대신 원천이 만들 MIME 을 놓을 곳에 끌어 놓기 이벤트로 직접 보낸다.
TEST_F(DriverTest, DragFromItemViewDropsItsMimeOnTarget) {
  QWidget window;
  auto* lay = new QVBoxLayout(&window);
  auto* list = new QListWidget;
  list->setObjectName(QStringLiteral("S99-07"));
  list->setDragEnabled(true);
  list->addItem(QStringLiteral("정문"));
  auto* drop = new DropLog;
  drop->setObjectName(QStringLiteral("S99-10"));
  drop->setMinimumSize(80, 40);
  lay->addWidget(list);
  lay->addWidget(drop);
  window.show();
  ASSERT_TRUE(test::waitFor([&] { return window.isVisible(); }));
  list->scrollToItem(list->item(0));
  // 항목 가운데가 보기 가운데에 오도록 목록을 항목 하나 높이로 줄인다(드라이버는 from 의 가운데를 누른다)
  list->setFixedHeight(list->visualItemRect(list->item(0)).height() + 2 * list->frameWidth());
  ASSERT_TRUE(test::waitFor([&] { return list->indexAt(list->viewport()->rect().center()).isValid(); }));

  const QJsonObject r = run(R"({"cmd":"drag","from":"S99-07","to":"S99-10"})");
  ASSERT_TRUE(r.value(QLatin1StringView("ok")).toBool()) << r.value(QLatin1StringView("error")).toString().toStdString();
  EXPECT_TRUE(r.value(QLatin1StringView("drop")).toBool());
  ASSERT_TRUE(test::waitFor([&] { return !drop->formats.isEmpty(); }));
  EXPECT_TRUE(drop->formats.contains(QStringLiteral("application/x-qabstractitemmodeldatalist")));
  EXPECT_TRUE(list->item(0)->isSelected());  // 실제 끌기처럼 누른 항목을 고른다
}

// 다른 창이 활성인(이 앱이 OS 포커스를 갖지 않은) 상태에서도 명령은 위젯에 직접 가고, 드라이버는 창을 활성화하지
// 않는다 — 같은 PC 에서 E2E 여러 개가 함께 돌 때의 조건(계약 7).
TEST_F(DriverTest, CommandsWorkWhileAnotherWindowIsActive) {
  QMainWindow main;
  auto* field = new QLineEdit;
  field->setObjectName(QStringLiteral("S98-01"));
  main.setCentralWidget(field);
  main.show();
  QWidget other;
  other.setObjectName(QStringLiteral("S97"));
  other.resize(120, 80);
  other.show();
  other.activateWindow();
  ASSERT_TRUE(test::waitFor([&] { return QApplication::activeWindow() == &other; }));
  field->setFocus();  // 비활성 창 안에서 마지막 포커스 위젯이 된다(QApplication::focusWidget 은 아니다)
  ASSERT_NE(QApplication::focusWidget(), field);

  int clicks = 0;
  QObject::connect(button, &QPushButton::clicked, [&] { ++clicks; });
  EXPECT_TRUE(run(R"({"cmd":"click","objectName":"S99-02"})").value(QLatin1StringView("ok")).toBool());
  EXPECT_TRUE(test::waitFor([&] { return clicks == 1; }));
  EXPECT_TRUE(run(R"({"cmd":"type","objectName":"S99-03","text":"관리자 ab"})").value(QLatin1StringView("ok")).toBool());
  EXPECT_TRUE(test::waitFor([&] { return edit->text() == QStringLiteral("관리자 ab"); }));
  EXPECT_TRUE(run(R"({"cmd":"key","objectName":"S99-03","seq":"Backspace"})").value(QLatin1StringView("ok")).toBool());
  EXPECT_TRUE(test::waitFor([&] { return edit->text() == QStringLiteral("관리자 a"); }));
  // 이름 없는 글자 · 키는 활성 창(other)이 아니라 주 창의 마지막 포커스 위젯으로
  EXPECT_TRUE(run(R"({"cmd":"type","text":"xyz"})").value(QLatin1StringView("ok")).toBool());
  EXPECT_TRUE(test::waitFor([&] { return field->text() == QStringLiteral("xyz"); }));
  EXPECT_TRUE(run(R"({"cmd":"key","seq":"Backspace"})").value(QLatin1StringView("ok")).toBool());
  EXPECT_TRUE(test::waitFor([&] { return field->text() == QStringLiteral("xy"); }));
  EXPECT_TRUE(run(R"({"cmd":"drag","from":"S99-05","to":"S99-06"})").value(QLatin1StringView("ok")).toBool());
  EXPECT_TRUE(test::waitFor([&] { return log.size() >= 2; }));
  EXPECT_EQ(log, (QStringList{QStringLiteral("press:S99-05"), QStringLiteral("release:S99-06")}));

  QApplication::processEvents();
  EXPECT_EQ(QApplication::activeWindow(), &other);  // 드라이버가 창을 활성화하지 않았다
}

// 헤드리스(U-053): 다른 창이 활성이면 창 단축키가 듣지 않는다 — 실행기가 NVR_E2E_ACTIVATE 를 주면 드라이버가 키 입력 전에
// 대상 창을 Qt 안에서 활성으로 해 단축키가 듣는다(헤디드에서는 주지 않아 위 시험처럼 활성 창을 바꾸지 않는다).
TEST_F(DriverTest, KeyActivatesTargetWindowForShortcutsWhenAsked) {
  QMainWindow main;
  main.setObjectName(QStringLiteral("S98"));
  auto* field = new QLineEdit;
  field->setObjectName(QStringLiteral("S98-01"));
  main.setCentralWidget(field);
  int fired = 0;
  auto* shortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+K")), &main);  // 기본 Qt::WindowShortcut
  QObject::connect(shortcut, &QShortcut::activated, [&] { ++fired; });
  main.show();
  QWidget other;
  other.resize(120, 80);
  other.show();
  other.activateWindow();
  ASSERT_TRUE(test::waitFor([&] { return QApplication::activeWindow() == &other; }));

  qputenv("NVR_E2E_ACTIVATE", "1");
  const QJsonObject r = run(R"({"cmd":"key","objectName":"S98-01","seq":"Ctrl+K"})");
  qunsetenv("NVR_E2E_ACTIVATE");
  ASSERT_TRUE(r.value(QLatin1StringView("ok")).toBool()) << r.value(QLatin1StringView("error")).toString().toStdString();
  EXPECT_TRUE(test::waitFor([&] { return fired == 1; }));
  EXPECT_EQ(QApplication::activeWindow(), &main);
}

TEST_F(DriverTest, InvokeCallsScreenHostIntent) {
  EXPECT_FALSE(run(R"({"cmd":"invoke","intent":"playback.open"})").value(QLatin1StringView("ok")).toBool(true));

  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host(&window, &registry);
  QVariantMap got;
  int calls = 0;
  host.registerIntent(QStringLiteral("playback.open"), [&](const QVariantMap& args) {
    ++calls;
    got = args;
  });
  driver.setScreenHost(&host);
  const QJsonObject r =
      run(R"({"cmd":"invoke","intent":"playback.open","args":{"cameras":["cam1"],"at_us":1761230000000000}})");
  EXPECT_TRUE(r.value(QLatin1StringView("known")).toBool());
  ASSERT_TRUE(test::waitFor([&] { return calls == 1; }));
  EXPECT_EQ(got.value(QStringLiteral("cameras")).toStringList(), QStringList{QStringLiteral("cam1")});
  EXPECT_EQ(got.value(QStringLiteral("at_us")).toLongLong(), 1761230000000000LL);
  EXPECT_FALSE(run(R"({"cmd":"invoke","intent":"no.such"})").value(QLatin1StringView("known")).toBool(true));
}

TEST_F(DriverTest, TcpLinesAreAnsweredInOrderOnLocalhost) {
  ASSERT_TRUE(driver.listen(0));
  ASSERT_NE(driver.port(), 0);
  QTcpSocket s;
  s.connectToHost(QHostAddress::LocalHost, driver.port());
  ASSERT_TRUE(test::waitFor([&] { return s.state() == QAbstractSocket::ConnectedState; }));
  // 둘째 명령은 첫째(wait)가 답할 때까지 기다린다 — 답은 보낸 차례대로
  QTimer::singleShot(100, label, [this] { label->setProperty("tileState", QStringLiteral("T5")); });
  s.write(R"({"id":1,"cmd":"wait","objectName":"S99-01","property":"tileState","value":"T5","timeout_ms":3000})"
          "\n"
          R"({"id":2,"cmd":"state","objectName":"S99-01"})"
          "\n\n"
          "garbage\n");
  QList<QJsonObject> replies;
  ASSERT_TRUE(test::waitFor([&] {
    while (s.canReadLine()) replies << QJsonDocument::fromJson(s.readLine()).object();
    return replies.size() >= 3;
  }));
  EXPECT_EQ(replies[0].value(QLatin1StringView("id")).toInt(), 1);
  EXPECT_TRUE(replies[0].value(QLatin1StringView("ok")).toBool());
  EXPECT_EQ(replies[1].value(QLatin1StringView("id")).toInt(), 2);
  EXPECT_EQ(replies[1].value(QLatin1StringView("tileState")).toString(), QStringLiteral("T5"));
  EXPECT_FALSE(replies[2].value(QLatin1StringView("ok")).toBool(true));
}
