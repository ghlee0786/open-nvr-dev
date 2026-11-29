#include "e2e/e2e_driver.h"

#include <algorithm>
#include <memory>

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QHostAddress>
#include <QImage>
#include <QItemSelectionModel>
#include <QLineEdit>
#include <QLabel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QDebug>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMainWindow>
#include <QMimeData>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QRadioButton>
#include <QRegularExpression>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QTimer>
#include <QWidget>

#include "gridview/grid_view.h"
#include "gridview/tile_widget.h"
#include "layout/mime.h"
#include "screens/camera_tree/camera_tree.h"
#include "screens/screen_host.h"

namespace nvr::client::e2e {

namespace {

constexpr int kPollMs = 50;

QString notFound(const QString& name) { return QStringLiteral("찾지 못했다: %1").arg(name); }

// 활성 창이 아니라 보이는 주 창(QMainWindow) — 다른 프로그램이 앞에 있어도 같은 창을 고른다.
QWidget* mainWindow() {
  for (QWidget* w : QApplication::topLevelWidgets())
    if (w->isVisible() && qobject_cast<QMainWindow*>(w)) return w;
  for (QWidget* w : QApplication::topLevelWidgets())
    if (w->isVisible()) return w;
  return nullptr;
}

// 키 입력 대상: 이름이 있으면 그 위젯, 없으면 Qt 의 팝업 · 모달 스택(OS 활성 창과 무관) → 주 창 안에서 마지막으로
// 포커스를 받은 위젯(QWidget::focusWidget 은 창이 비활성이어도 남는다) → 그 창.
QWidget* keyTarget(const QString& name) {
  if (!name.isEmpty()) return E2eDriver::findWidget(name);
  QWidget* top = QApplication::activePopupWidget();
  if (!top) top = QApplication::activeModalWidget();
  if (!top) top = mainWindow();
  if (!top) return nullptr;
  if (QWidget* f = top->focusWidget()) return f;
  return top;
}

// QDrag 로 끄는 원천(카메라가 있는 타일 · 끌기를 켠 항목 보기)이 실을 MIME. 아니면 nullptr(누르기 ~ 놓기를 합성한다).
// QDrag::exec 는 Windows 에서 OS 끌어 놓기 루프가 실제 마우스만 따르므로 원천이 끌기를 시작하게 두지 않고,
// 원천이 만들 MIME 을 여기서 만들어 놓을 곳에 끌어 놓기 이벤트로 직접 보낸다.
QMimeData* dragMime(QWidget* from) {
  for (QWidget* w = from; w; w = w->parentWidget()) {
    // 카메라 트리(S1-08)는 항목 보기가 아니라 행 위젯(TreeRow "S1-08-row-N")이 QDrag 를 연다 — 그 행 번호의 MIME 을 트리에서 받는다
    // (QDrag::exec 는 합성 입력으로 놓을 곳까지 가지 않는다 — 헤드리스 3 · 4차 s1-camera-tree-drag 에서 칸에 안 들어감)
    if (auto* tree = qobject_cast<screens::camera_tree::CameraTree*>(w)) {
      static const QRegularExpression row(QStringLiteral("^S1-08-row-(\\d+)$"));
      for (QWidget* x = from; x && x != tree; x = x->parentWidget())
        if (const auto m = row.match(x->objectName()); m.hasMatch()) return tree->dragMime(m.captured(1).toInt());
      return nullptr;
    }
    if (auto* t = qobject_cast<gridview::TileWidget*>(w)) {
      auto* grid = qobject_cast<gridview::GridView*>(t->parentWidget());
      if (!grid || !t->cell().camera) return nullptr;
      return layout::makeTileMime({grid->tabId(), t->cell().r, t->cell().c, t->camera()});
    }
    if (auto* v = qobject_cast<QAbstractItemView*>(w)) {
      if (!v->dragEnabled() || !v->model()) return nullptr;
      const QModelIndex i = v->indexAt(v->viewport()->mapFromGlobal(from->mapToGlobal(from->rect().center())));
      if (!i.isValid()) return nullptr;
      // 실제 끌기처럼 누른 항목이 고른 것에 없으면 그것만 고른다
      if (!v->selectionModel()->isSelected(i)) v->setCurrentIndex(i);
      return v->model()->mimeData(v->selectionModel()->selectedIndexes());
    }
  }
  return nullptr;
}

// to 아래에서 끌어 놓기를 받는 첫 위젯에 들어오기 · 움직이기 · 놓기를 보낸다. 받아 주지 않으면 false.
bool sendDrop(QWidget* to, QMimeData* mime) {
  QWidget* target = to;
  while (target && !target->acceptDrops()) target = target->parentWidget();
  if (!target) return false;
  const QPointF at = target->mapFromGlobal(to->mapToGlobal(to->rect().center()));
  const Qt::DropActions actions = Qt::CopyAction | Qt::MoveAction;
  QDragEnterEvent enter(at.toPoint(), actions, mime, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(target, &enter);
  if (!enter.isAccepted()) return false;
  QDragMoveEvent move(at.toPoint(), actions, mime, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(target, &move);
  if (!move.isAccepted()) {
    QDragLeaveEvent leave;
    QApplication::sendEvent(target, &leave);
    return false;
  }
  QDropEvent drop(at, actions, mime, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(target, &drop);
  return drop.isAccepted();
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
  // 명령마다 받은 때 → 답한 때를 남긴다 — 답이 안 오는 멈춤(t17s 실카메라 #29 grab 11분)을 가르게(총괄 00:14)
  const QString name = opName(p.command->op);
  const QJsonValue id = p.command->id;
  auto took = std::make_shared<QElapsedTimer>();
  took->start();
  qInfo().noquote() << QStringLiteral("e2e 명령 받음 %1 id=%2").arg(name, QString::fromUtf8(QJsonDocument(QJsonArray{id}).toJson(QJsonDocument::Compact)));
  execute(*p.command, [reply = std::move(reply), name, took](const QByteArray& out) {
    qInfo().noquote() << QStringLiteral("e2e 명령 답함 %1 %2 ms").arg(name).arg(took->elapsed());
    reply(out);
  });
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
      // "cell": [행, 열] — 항목 보기의 그 칸 DisplayRole 글(표 · 목록 칸의 글을 시나리오가 잴 수 있게)
      if (const QJsonArray cell = c.args.value(QLatin1StringView("cell")).toArray(); !cell.isEmpty()) {
        auto* view = qobject_cast<QAbstractItemView*>(w);
        const QModelIndex i = view && view->model() ? view->model()->index(cell.at(0).toInt(), cell.size() > 1 ? cell.at(1).toInt() : 0)
                                                    : QModelIndex();
        if (!i.isValid())
          return reply(errorLine(c.id, view ? QStringLiteral("state: 칸이 없다 %1").arg(c.objectName)
                                            : QStringLiteral("state: 항목 보기가 아니다 %1").arg(c.objectName)));
        result.insert(QStringLiteral("cellText"), i.data(Qt::DisplayRole).toString());
      }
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
    case Op::Record:
      result = doRecord(c, &error);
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
  // 헤드리스(offscreen) 실행: OS 포커스가 없어 활성 창이 없으면 창 단축키(QShortcut · QAction — Qt 의 활성 창을 본다)가
  // 듣지 않는다. 실행기가 NVR_E2E_ACTIVATE 를 주면 키 입력 전에 대상 창을 Qt 안에서 활성으로 한다(사용자 화면이
  // 없으니 가로챌 포커스도 없다). 헤디드에서는 주지 않는다 — 사람이 쓰는 다른 창을 앞으로 끌어오지 않게.
  const bool activate = keyboard && qEnvironmentVariableIsSet("NVR_E2E_ACTIVATE");
  QTimer::singleShot(0, this, [w, op, text, seq, focus, activate, reply, id = c.id] {
    if (!w) return reply(errorLine(id, QStringLiteral("입력 전에 위젯이 사라졌다")));
    reply(okLine(id));
    if (activate && QApplication::activeWindow() != w->window()) {
      w->window()->activateWindow();
      QTest::qWaitForWindowActive(w->window(), 1000);
    }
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
  // QDrag 원천: 놓을 곳에 끌어 놓기 이벤트를 직접 보낸다. 놓기가 대화 상자를 열 수 있어 먼저 답한다.
  if (std::unique_ptr<QMimeData> mime{dragMime(from)}) {
    QTimer::singleShot(0, this, [to, mime = std::shared_ptr<QMimeData>(std::move(mime)), reply, id] {
      reply(okLine(id, {{QStringLiteral("native"), false}, {QStringLiteral("drop"), true}}));
      if (to) sendDrop(to, mime.get());
    });
    return {};
  }
  // 그 밖(그리드 편집기의 칸 고르기처럼 누르기 ~ 놓기로 보는 끌기): 누르기(from) → 몇 걸음 움직이기 → 놓기(to).
  // QTest::mouseMove(QWidget*) 는 단추를 누르지 않은 채면 QCursor::setPos 로 OS 커서를 옮기므로 꼭 누른 뒤에만 움직인다.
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

// 증빙 가림의 고르기(grab · record 같이): 보이는 위젯 중 objectName 이 names 에 들거나, 글(QLabel · 단추 · 입력 칸)에 words 낱말이
// 든(대소문자 무시) 것
static QList<QWidget*> redactTargets(const QList<QWidget*>& tops, const QStringList& words, const QStringList& names) {
  QList<QWidget*> out;
  if (words.isEmpty() && names.isEmpty()) return out;
  for (QWidget* top : tops) {
    for (QWidget* x : top->findChildren<QWidget*>()) {
      if (!x->isVisible()) continue;
      if (names.contains(x->objectName())) {
        out << x;
        continue;
      }
      QString t;
      if (auto* l = qobject_cast<QLabel*>(x)) t = l->text();
      else if (auto* b = qobject_cast<QAbstractButton*>(x)) t = b->text();
      else if (auto* e = qobject_cast<QLineEdit*>(x)) t = e->text();
      if (!t.isEmpty() &&
          std::any_of(words.begin(), words.end(), [&](const QString& wd) { return t.contains(wd, Qt::CaseInsensitive); }))
        out << x;
    }
  }
  return out;
}

QJsonObject E2eDriver::doGrab(const Command& c, QString* error) {
  QWidget* w = c.objectName.isEmpty() ? mainWindow() : findWidget(c.objectName);
  if (!w) {
    *error = c.objectName.isEmpty() ? QStringLiteral("grab: 창이 없다") : notFound(c.objectName);
    return {};
  }
  QPixmap pm = w->grab();
  QJsonArray windows;
  QList<QWidget*> grabbed{w};                    // 그림에 든 최상위 창(가림 대상 위젯을 찾는 곳)
  QPoint origin = w->mapToGlobal(QPoint(0, 0));  // 그림 (0,0) 의 화면 좌표
  if (c.objectName.isEmpty() && c.args.value(QLatin1StringView("all_windows")).toBool()) {
    // 증빙: 주 창 grab 에는 소유 대화 상자 · 팝업(별도 최상위 창)이 빠진다 — 보이는 최상위 창을 화면 자리대로
    // 겹쳐 그린다. 그림 원점 = 모든 창을 감싼 사각형의 왼쪽 위(주 창 밖으로 나간 창도 잘리지 않게). 주 창 먼저,
    // 그다음 다른 창, 지금 모달 · 팝업은 맨 위.
    QList<QWidget*> tops{w};
    for (QWidget* t : QApplication::topLevelWidgets())
      if (t != w && t->isVisible() && !t->isMinimized()) tops << t;
    std::stable_sort(tops.begin() + 1, tops.end(), [](QWidget* a, QWidget* b) {
      auto rank = [](QWidget* x) {
        return x == QApplication::activePopupWidget() ? 2 : x == QApplication::activeModalWidget() ? 1 : 0;
      };
      return rank(a) < rank(b);
    });
    QRect bounds;
    for (QWidget* t : tops) bounds |= t->geometry();
    const double dpr = pm.devicePixelRatio();
    QPixmap canvas(bounds.size() * dpr);
    canvas.setDevicePixelRatio(dpr);
    canvas.fill(QColor(40, 40, 40));
    QPainter p(&canvas);
    for (QWidget* t : tops) {
      const QRect r(t->geometry().topLeft() - bounds.topLeft(), t->geometry().size());
      p.drawPixmap(r.topLeft(), t == w ? pm : t->grab());
      windows.append(QJsonObject{{QStringLiteral("objectName"), t->objectName()},
                                 {QStringLiteral("title"), t->windowTitle()},
                                 {QStringLiteral("rect"), QJsonArray{r.x(), r.y(), r.width(), r.height()}}});
    }
    p.end();
    pm = canvas;
    grabbed = tops;
    origin = bounds.topLeft();
  }
  // 증빙 가림(U-053 · t183 E1): "redact": [낱말…] 이면 그 낱말이 글에 든 보이는 글 위젯(QLabel · 단추 · 입력 칸)을
  // 그림에서 검게 칠한다 — OCR 가림(scripts/e2e/redact.ps1)이 놓치는 PC 이름 · 계정을 위젯 자리로 막는다.
  // "redact_names": [objectName…] 이면 그 이름의 보이는 위젯 자리를 늘 칠한다(낱말과 상관없이 — 조작 잠금 띠 S1-18-since ·
  // 알람 콘솔 S16-05-label 처럼 PC 이름 · 관제석이 드는 자리).
  QStringList words, names;
  for (const QJsonValue& v : c.args.value(QLatin1StringView("redact")).toArray())
    if (!v.toString().isEmpty()) words << v.toString();
  for (const QJsonValue& v : c.args.value(QLatin1StringView("redact_names")).toArray())
    if (!v.toString().isEmpty()) names << v.toString();
  int redacted = 0;
  if (!words.isEmpty() || !names.isEmpty()) {
    QPainter p(&pm);
    for (QWidget* x : redactTargets(grabbed, words, names)) {
      p.fillRect(QRect(x->mapToGlobal(QPoint(0, 0)) - origin, x->size()), Qt::black);
      ++redacted;
    }
  }
  QImage img = pm.toImage();
  // 배율을 PNG 해상도(pHYs)로 남긴다 — 96 dpi = 1배. 비교 스크립트가 캔버스를 같은 논리 크기로 그린다.
  const double dpr = pm.devicePixelRatio();
  const int dpm = qRound(96.0 * dpr / 0.0254);
  img.setDotsPerMeterX(dpm);
  img.setDotsPerMeterY(dpm);
  const QString path = QFileInfo(c.args.value(QLatin1StringView("path")).toString()).absoluteFilePath();
  QDir().mkpath(QFileInfo(path).absolutePath());
  // 찍기 프레임(.jpg)은 JPG — 초당 여러 장을 UI 스레드에서 쓰므로 PNG 보다 빠르게
  const bool jpg = QFileInfo(path).suffix().compare(QLatin1String("jpg"), Qt::CaseInsensitive) == 0;
  if (!img.save(path, jpg ? "JPG" : "PNG", jpg ? 90 : -1)) {
    *error = QStringLiteral("grab: 저장하지 못했다: %1").arg(path);
    return {};
  }
  QJsonObject out{{QStringLiteral("path"), path},
                  {QStringLiteral("width"), img.width()},
                  {QStringLiteral("height"), img.height()},
                  {QStringLiteral("dpr"), dpr}};
  if (!windows.isEmpty()) out.insert(QStringLiteral("windows"), windows);
  if (!words.isEmpty() || !names.isEmpty()) out.insert(QStringLiteral("redacted"), redacted);
  return out;
}

// 찍기(U-064): 화면(gdigrab)이 아니라 앱 안 grab — 켜 둔 동안 fps 마다 증빙 grab 과 같은 그림(보이는 최상위 창 합성 + 가림 낱말 ·
// 이름)을 <dir>/frame-NNNNN.jpg 로 쓴다. 다른 창이 위에 와도 · 헤디드 화면 합성과 상관없이 · offscreen 에서도 찍힌다(화면 덮개가
// 헤디드에서 S8-03 위에 안 그려진 결함 · 터미널 창이 찍힌 결함, 총괄 19:34). 끄면 frames · ms — 실행기가 실제 fps 로 ffmpeg 에 묶는다.
QJsonObject E2eDriver::doRecord(const Command& c, QString* error) {
  if (!c.args.value(QLatin1StringView("on")).toBool()) {
    if (record_timer_) record_timer_->stop();
    return {{QStringLiteral("frames"), record_frames_},
            // 상한에 닿았으면 그 시각까지 — 끈 시각까지면 실행기 fps(frames ÷ ms)가 낮아져 영상이 늘어진다(t183 MINOR)
            {QStringLiteral("ms"), record_capped_ ? record_capped_ms_
                                   : record_clock_.isValid() ? static_cast<qint64>(record_clock_.elapsed()) : 0},
            {QStringLiteral("capped"), record_capped_}};
  }
  record_dir_ = QFileInfo(c.args.value(QLatin1StringView("dir")).toString()).absoluteFilePath();
  if (!QDir().mkpath(record_dir_)) {
    *error = QStringLiteral("record: 폴더를 만들지 못했다: %1").arg(record_dir_);
    return {};
  }
  record_grab_ = QJsonObject{{QStringLiteral("cmd"), QStringLiteral("grab")},
                             {QStringLiteral("window"), true},
                             {QStringLiteral("all_windows"), true},
                             {QStringLiteral("redact"), c.args.value(QLatin1StringView("redact"))},
                             {QStringLiteral("redact_names"), c.args.value(QLatin1StringView("redact_names"))}};
  const int fps = std::clamp(c.args.value(QLatin1StringView("fps")).toInt(10), 1, 30);
  // 상한(끄는 명령이 안 와도 디스크를 채우지 않게 — t17s 실카메라 6879장) · 기본 30분치
  record_max_frames_ = std::max(1, c.args.value(QLatin1StringView("max_frames")).toInt(fps * 1800));
  if (!record_timer_) {
    // 한 번씩 울리고 프레임을 쓴 뒤 다시 건다 — 고정 주기면 그리기가 주기보다 느릴 때(실영상) 타이머가 쉬지 않고 돌아 소켓 명령이
    // 굶는다(t17s real-s2-grid-merge #29 grab 11분 무응답, 총괄 23:58)
    record_timer_ = new QTimer(this);
    record_timer_->setSingleShot(true);
    connect(record_timer_, &QTimer::timeout, this, &E2eDriver::recordFrame);
  }
  record_interval_ms_ = 1000 / fps;
  record_frames_ = 0;
  record_capped_ = false;
  record_capped_ms_ = 0;
  record_clock_.start();
  recordFrame();
  return {{QStringLiteral("dir"), record_dir_}, {QStringLiteral("fps"), fps}};
}

void E2eDriver::recordFrame() {
  QElapsedTimer took;
  took.start();
  Command g;
  g.op = Op::Grab;
  g.args = record_grab_;
  g.args.insert(QStringLiteral("path"), QDir(record_dir_).filePath(QStringLiteral("frame-%1.jpg").arg(record_frames_, 5, 10, QLatin1Char('0'))));
  QString err;
  doGrab(g, &err);
  if (err.isEmpty()) ++record_frames_;
  // 느린 프레임 grab 을 남긴다(주기의 2배 넘게) — 실영상에서 멈추면 grab 시간으로 가르게(총괄 00:14)
  if (took.elapsed() > 2 * record_interval_ms_)
    qInfo().noquote() << QStringLiteral("e2e 녹화 프레임 %1 grab %2 ms(주기 %3 ms)").arg(record_frames_).arg(took.elapsed()).arg(record_interval_ms_);
  if (record_frames_ >= record_max_frames_) {
    record_capped_ = true;  // 스스로 끈다 — 끄는 명령의 답에 capped
    record_capped_ms_ = record_clock_.elapsed();
    qInfo().noquote() << QStringLiteral("e2e 녹화 상한 %1 장 — 스스로 끔").arg(record_frames_);
    return;
  }
  // 다음 프레임은 이 프레임이 끝난 뒤 — 그 사이 쌓인 이벤트(소켓 명령)가 먼저 돈다(최소 15ms)
  record_timer_->start(std::max(15, record_interval_ms_ - static_cast<int>(took.elapsed())));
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
    // 목록(tileStates 등)은 QVariant::toString 이 빈 글을 준다 — 쉼표로 이어 시간 초과 글에 보이게
    *last = v.metaType().id() == QMetaType::QStringList ? v.toStringList().join(QLatin1Char(',')) : v.toString();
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
