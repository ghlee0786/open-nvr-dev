// 시험 드라이버 — 명령 파서(순수) · 위젯 트리에 대한 find · click · state · type · key · wait · grab · drag · invoke · TCP
#include <memory>

#include <QCheckBox>
#include <QDir>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QVBoxLayout>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "e2e/e2e_driver.h"
#include "e2e/e2e_protocol.h"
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

TEST_F(DriverTest, DragPressesOnSourceAndReleasesOnTarget) {
  const QJsonObject r = run(R"({"cmd":"drag","from":"S99-05","to":"S99-06"})");
  ASSERT_TRUE(r.value(QLatin1StringView("ok")).toBool()) << r.value(QLatin1StringView("error")).toString().toStdString();
  EXPECT_FALSE(r.value(QLatin1StringView("native")).toBool(true));  // offscreen 은 합성 이벤트
  EXPECT_TRUE(test::waitFor([&] { return log.size() >= 2; }));
  EXPECT_EQ(log, (QStringList{QStringLiteral("press:S99-05"), QStringLiteral("release:S99-06")}));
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
