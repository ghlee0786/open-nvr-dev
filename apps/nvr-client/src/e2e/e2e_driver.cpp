#include "e2e/e2e_driver.h"

#include <memory>

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHostAddress>
#include <QImage>
#include <QJsonArray>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMainWindow>
#include <QPixmap>
#include <QPointer>
#include <QRadioButton>
#include <QScreen>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QTimer>
#include <QWidget>

#include "screens/screen_host.h"

namespace nvr::client::e2e {

namespace {

constexpr int kPollMs = 50;

QString notFound(const QString& name) { return QStringLiteral("찾지 못했다: %1").arg(name); }

QWidget* mainWindow() {
  for (QWidget* w : QApplication::topLevelWidgets())
    if (w->isVisible() && qobject_cast<QMainWindow*>(w)) return w;
  return QApplication::activeWindow();
}

// 키 입력 대상: 이름이 있으면 그 위젯, 없으면 포커스 위젯 → 활성 창 → 주 창
QWidget* keyTarget(const QString& name) {
  if (!name.isEmpty()) return E2eDriver::findWidget(name);
  if (QWidget* f = QApplication::focusWidget()) return f;
  if (QWidget* a = QApplication::activeWindow()) return a;
  return mainWindow();
}

// 논리 좌표(전역) → 물리 화면 좌표. Qt 는 화면의 원점을 물리 좌표 그대로 두고 화면 안만 배율로 줄인다.
QPoint toNativePixels(QWidget* w, QPoint local) {
  const QPoint global = w->mapToGlobal(local);
  QScreen* s = w->screen();
  if (!s) return global;
  const QPoint origin = s->geometry().topLeft();
  return origin + (global - origin) * s->devicePixelRatio();
}

bool syntheticInputOnly() {
  const QString p = QGuiApplication::platformName();
  return p == QLatin1StringView("offscreen") || p == QLatin1StringView("minimal");
}

// 누를 곳: 가운데. 체크 상자 · 라디오 단추는 레이아웃이 늘려도 표시 + 글자 영역만 눌리므로 그 안의 가운데.
QPoint clickPoint(QWidget* w) {
  QPoint at = w->rect().center();
  if (qobject_cast<QCheckBox*>(w) || qobject_cast<QRadioButton*>(w))
    at.setX(qMin(at.x(), w->sizeHint().width() / 2));
  return at;
}

// QTest::keyClicks 는 글자를 Latin-1 로 줄여 한글을 보내지 못한다 — ASCII 밖의 글자는 글자만 실은 키 이벤트로.
void typeText(QWidget* w, const QString& text) {
  for (const QChar ch : text) {
    if (ch.unicode() < 0x80) {
      QTest::keyClick(w, ch.toLatin1());
      continue;
    }
    QKeyEvent press(QEvent::KeyPress, Qt::Key_unknown, Qt::NoModifier, QString(ch));
    QKeyEvent release(QEvent::KeyRelease, Qt::Key_unknown, Qt::NoModifier, QString(ch));
    QApplication::sendEvent(w, &press);
    QApplication::sendEvent(w, &release);
  }
}

QString textOf(QWidget* w) {
  const QVariant t = w->property("text");
  if (t.isValid()) return t.toString();
  const QVariant c = w->property("currentText");  // QComboBox
  if (c.isValid()) return c.toString();
  return w->isWindow() ? w->windowTitle() : QString();
}

}  // namespace

struct E2eDriver::Connection {
  QPointer<QTcpSocket> socket;
  QByteArray buffer;
  bool busy = false;
};

E2eDriver::E2eDriver(QObject* parent) : QObject(parent), server_(new QTcpServer(this)) {
  connect(server_, &QTcpServer::newConnection, this, &E2eDriver::onConnection);
}

bool E2eDriver::listen(quint16 port) { return server_->listen(QHostAddress::LocalHost, port); }

quint16 E2eDriver::port() const { return server_->serverPort(); }

void E2eDriver::onConnection() {
  while (QTcpSocket* s = server_->nextPendingConnection()) {
    auto c = std::make_shared<Connection>();
    c->socket = s;
    connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
    connect(s, &QTcpSocket::readyRead, this, [this, c] {
      if (!c->socket) return;
      c->buffer += c->socket->readAll();
      pump(c.get());
    });
    // 소켓이 지워질 때 연결 상태도 함께 놓는다(람다가 c 를 붙들고 있다)
    connect(s, &QObject::destroyed, this, [c] { c->buffer.clear(); });
  }
}

// 한 연결의 명령은 앞의 것이 답할 때까지 기다린다(wait 는 늦게 답한다)
void E2eDriver::pump(Connection* c) {
  while (!c->busy) {
    const qsizetype nl = c->buffer.indexOf('\n');
    if (nl < 0) return;
    const QByteArray line = c->buffer.left(nl);
    c->buffer.remove(0, nl + 1);
    if (line.trimmed().isEmpty()) continue;
    c->busy = true;
    QPointer<QTcpSocket> socket = c->socket;
    executeLine(line, [this, c, socket](const QByteArray& out) {
      if (socket) socket->write(out);
      c->busy = false;
      QTimer::singleShot(0, this, [this, c] { pump(c); });
    });
  }
}

void E2eDriver::executeLine(const QByteArray& line, Reply reply) {
  const ParseResult p = parseCommand(line);
  if (!p.command) return reply(errorLine(p.id, p.error));
  execute(*p.command, std::move(reply));
}

void E2eDriver::execute(const Command& c, Reply reply) {
  QString error;
  QJsonObject result;
  switch (c.op) {
    case Op::Find: {
      int count = 0;
      QWidget* w = findWidget(c.objectName, &count);
      if (!w) return reply(errorLine(c.id, notFound(c.objectName)));
      result = widgetState(w);
      result.insert(QStringLiteral("count"), count);
      break;
    }
    case Op::State: {
      QWidget* w = findWidget(c.objectName);
      if (!w) return reply(errorLine(c.id, notFound(c.objectName)));
      result = widgetState(w);
      break;
    }
    case Op::Click:
    case Op::DoubleClick:
    case Op::RightClick:
    case Op::Type:
    case Op::Key:
      doPointer(c, &error, reply);
      if (!error.isEmpty()) return reply(errorLine(c.id, error));
      return;  // doPointer 가 입력 직전에 답한다
    case Op::Drag: {
      bool deferred = false;
      result = doDrag(c, &error, reply, &deferred);
      if (!error.isEmpty()) return reply(errorLine(c.id, error));
      if (deferred) return;
      break;
    }
    case Op::Wait:
      return doWait(c, std::move(reply));
    case Op::Grab:
      result = doGrab(c, &error);
      if (!error.isEmpty()) return reply(errorLine(c.id, error));
      break;
    case Op::Invoke: {
      if (!host_) return reply(errorLine(c.id, QStringLiteral("invoke: 화면 기반(ScreenHost)이 없다")));
      const QString intent = c.args.value(QLatin1StringView("intent")).toString();
      const QVariantMap args = c.args.value(QLatin1StringView("args")).toObject().toVariantMap();
      const bool known = host_->hasIntent(intent);
      // 의도가 모달 창을 열면 invoke 가 돌아오지 않으므로 먼저 답하고 다음 차례에 부른다
      QTimer::singleShot(0, this, [host = QPointer<screens::ScreenHost>(host_), intent, args, id = c.id, known,
                                   reply] {
        reply(okLine(id, {{QStringLiteral("known"), known}}));
        if (host) host->invoke(intent, args);
      });
      return;
    }
  }
  reply(okLine(c.id, result));
}

// 클릭 · 키 입력. 대상 위젯이 모달 창(메뉴 · 대화 상자)을 열면 입력 함수가 돌아오지 않으므로
// 다음 차례에 먼저 답하고 곧바로 입력한다 — 다음 명령은 입력이 처리된 뒤(또는 열린 모달 안에서) 읽힌다.
void E2eDriver::doPointer(const Command& c, QString* error, const Reply& reply) {
  const bool keyboard = c.op == Op::Type || c.op == Op::Key;
  QPointer<QWidget> w = keyboard ? keyTarget(c.objectName) : findWidget(c.objectName);
  if (!w) {
    *error = c.objectName.isEmpty() ? QStringLiteral("키를 받을 위젯이 없다") : notFound(c.objectName);
    return;
  }
  if (!w->isVisible()) {
    *error = QStringLiteral("보이지 않는다: %1").arg(c.objectName);
    return;
  }
  if (!keyboard && !w->isEnabled()) {
    *error = QStringLiteral("꺼져 있다: %1").arg(c.objectName);
    return;
  }
  const Op op = c.op;
  const QString text = c.args.value(QLatin1StringView("text")).toString();
  const QKeySequence seq(c.args.value(QLatin1StringView("seq")).toString());
  const bool focus = keyboard && !c.objectName.isEmpty();
  QTimer::singleShot(0, this, [w, op, text, seq, focus, reply, id = c.id] {
    if (!w) return reply(errorLine(id, QStringLiteral("입력 전에 위젯이 사라졌다")));
    reply(okLine(id));
    if (focus) w->setFocus(Qt::OtherFocusReason);
    const QPoint at = clickPoint(w);
    switch (op) {
      case Op::Click:
        QTest::mouseClick(w, Qt::LeftButton, {}, at);
        break;
      case Op::DoubleClick:
        QTest::mouseDClick(w, Qt::LeftButton, {}, at);
        break;
      case Op::RightClick:
        QTest::mouseClick(w, Qt::RightButton, {}, at);
        break;
      case Op::Type:
        typeText(w, text);
        break;
      case Op::Key:
        QTest::keySequence(w, seq);
        break;
      default:
        break;
    }
  });
}

QJsonObject E2eDriver::doDrag(const Command& c, QString* error, const Reply& reply, bool* deferred) {
  const QString from_name = c.args.value(QLatin1StringView("from")).toString();
  const QString to_name = c.args.value(QLatin1StringView("to")).toString();
  QPointer<QWidget> from = findWidget(from_name);
  QPointer<QWidget> to = findWidget(to_name);
  if (!from || !to) {
    *error = notFound(!from ? from_name : to_name);
    return {};
  }
  if (!from->isVisible() || !to->isVisible()) {
    *error = QStringLiteral("보이지 않는다: %1").arg(!from->isVisible() ? from_name : to_name);
    return {};
  }
  *deferred = true;
  const QJsonValue id = c.id;
  if (!syntheticInputOnly()) {
    from->window()->raise();
    from->window()->activateWindow();
    const QPoint a = toNativePixels(from, from->rect().center());
    const QPoint b = toNativePixels(to, to->rect().center());
    if (nativeDrag(a, b, [reply, id] { reply(okLine(id, {{QStringLiteral("native"), true}})); })) return {};
  }
  // 합성 이벤트: 누르기(from) → 몇 걸음 움직이기 → 놓기(to). 끌기가 모달 루프를 돌 수 있어 먼저 답한다.
  QTimer::singleShot(0, this, [from, to, reply, id] {
    reply(okLine(id, {{QStringLiteral("native"), false}}));
    if (!from || !to) return;
    const QPoint start = from->rect().center();
    const QPoint end = from->mapFromGlobal(to->mapToGlobal(to->rect().center()));
    QTest::mousePress(from, Qt::LeftButton, {}, start);
    constexpr int kSteps = 8;
    for (int i = 1; i <= kSteps; ++i) {
      if (!from) return;
      QTest::mouseMove(from, start + (end - start) * i / kSteps, 10);
    }
    if (to) QTest::mouseRelease(to, Qt::LeftButton, {}, to->rect().center());
  });
  return {};
}

QJsonObject E2eDriver::doGrab(const Command& c, QString* error) {
  QWidget* w = c.objectName.isEmpty() ? mainWindow() : findWidget(c.objectName);
  if (!w) {
    *error = c.objectName.isEmpty() ? QStringLiteral("grab: 창이 없다") : notFound(c.objectName);
    return {};
  }
  const QPixmap pm = w->grab();
  QImage img = pm.toImage();
  // 배율을 PNG 해상도(pHYs)로 남긴다 — 96 dpi = 1배. 비교 스크립트가 캔버스를 같은 논리 크기로 그린다.
  const double dpr = pm.devicePixelRatio();
  const int dpm = qRound(96.0 * dpr / 0.0254);
  img.setDotsPerMeterX(dpm);
  img.setDotsPerMeterY(dpm);
  const QString path = QFileInfo(c.args.value(QLatin1StringView("path")).toString()).absoluteFilePath();
  QDir().mkpath(QFileInfo(path).absolutePath());
  if (!img.save(path, "PNG")) {
    *error = QStringLiteral("grab: 저장하지 못했다: %1").arg(path);
    return {};
  }
  return {{QStringLiteral("path"), path},
          {QStringLiteral("width"), img.width()},
          {QStringLiteral("height"), img.height()},
          {QStringLiteral("dpr"), dpr}};
}

void E2eDriver::doWait(const Command& c, Reply reply) {
  const QString property = c.args.value(QLatin1StringView("property")).toString();
  const QJsonValue want =
      c.args.contains(QLatin1StringView("value")) ? c.args.value(QLatin1StringView("value")) : QJsonValue(true);
  // 맞으면 응답에 실을 상태, 아니면 비어 있다
  auto check = [name = c.objectName, property, want](QString* last) -> std::optional<QJsonObject> {
    QWidget* w = findWidget(name);
    if (!w) {
      // 사라지기를 기다리는 경우(visible = false) — 지워진 위젯도 맞다
      if (property == QLatin1StringView("visible") && !want.toBool(true))
        return QJsonObject{{QStringLiteral("found"), false}};
      *last = QStringLiteral("(없음)");
      return std::nullopt;
    }
    const QVariant v = widgetValue(w, property.isEmpty() ? QStringLiteral("visible") : property);
    *last = v.toString();
    if (!valueMatches(want, v)) return std::nullopt;
    return widgetState(w);
  };
  auto timer = new QTimer(this);
  auto elapsed = std::make_shared<QElapsedTimer>();
  elapsed->start();
  auto tick = [timer, elapsed, check, c, property, reply] {
    QString last;
    if (std::optional<QJsonObject> r = check(&last)) {
      timer->deleteLater();
      timer->stop();
      r->insert(QStringLiteral("elapsed_ms"), double(elapsed->elapsed()));
      return reply(okLine(c.id, *r));
    }
    if (elapsed->elapsed() >= c.timeout_ms) {
      timer->deleteLater();
      timer->stop();
      reply(errorLine(c.id, QStringLiteral("시간 초과(%1ms): %2%3 — 마지막 값 '%4'")
                                .arg(c.timeout_ms)
                                .arg(c.objectName, property.isEmpty() ? QString() : QStringLiteral(".") + property, last)));
    }
  };
  connect(timer, &QTimer::timeout, this, tick);
  timer->start(kPollMs);
  tick();
}

QWidget* E2eDriver::findWidget(const QString& object_name, int* count) {
  QList<QWidget*> all;
  for (QWidget* top : QApplication::topLevelWidgets()) {
    if (top->objectName() == object_name) all << top;
    all << top->findChildren<QWidget*>(object_name);
  }
  if (count) *count = int(all.size());
  for (QWidget* w : all)
    if (w->isVisible()) return w;
  return all.isEmpty() ? nullptr : all.first();
}

QJsonObject E2eDriver::widgetState(QWidget* w) {
  const QRect g(w->mapTo(w->window(), QPoint(0, 0)), w->size());
  QJsonObject o{{QStringLiteral("class"), QString::fromLatin1(w->metaObject()->className())},
                {QStringLiteral("objectName"), w->objectName()},
                {QStringLiteral("visible"), w->isVisible()},
                {QStringLiteral("enabled"), w->isEnabled()},
                {QStringLiteral("geometry"), QJsonArray{g.x(), g.y(), g.width(), g.height()}},
                {QStringLiteral("text"), textOf(w)}};
  if (auto* b = qobject_cast<QAbstractButton*>(w); b && b->isCheckable()) o.insert(QStringLiteral("checked"), b->isChecked());
  for (const QByteArray& name : w->dynamicPropertyNames()) {
    if (name.startsWith("_q_")) continue;  // Qt 내부 속성
    const QString key = QString::fromLatin1(name);
    if (!o.contains(key)) o.insert(key, toJson(w->property(name.constData())));
  }
  return o;
}

QVariant E2eDriver::widgetValue(QWidget* w, const QString& property) {
  if (property == QLatin1StringView("visible")) return w->isVisible();
  if (property == QLatin1StringView("enabled")) return w->isEnabled();
  if (property == QLatin1StringView("text")) return textOf(w);
  return w->property(property.toUtf8().constData());
}

}  // namespace nvr::client::e2e
