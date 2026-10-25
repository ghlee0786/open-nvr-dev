#pragma once
// 앱 내장 시험 드라이버 — e2e 프리셋(NVR_E2E_DRIVER) 빌드에만 들어간다. nvr-client --e2e-port <n> 으로 켠다.
//   127.0.0.1 에서만 받고, 연결마다 한 줄 = 명령 하나(e2e/e2e_protocol.h)를 차례로 처리해 한 줄로 답한다.
//   위젯은 objectName 으로만 찾는다(모든 최상위 창의 자식, 같은 이름이 여럿이면 보이는 것 먼저).
#include <functional>

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QPoint>

#include "e2e/e2e_protocol.h"

class QTcpServer;
class QTcpSocket;
class QWidget;

namespace nvr::client::screens {
class ScreenHost;
}

namespace nvr::client::e2e {

class E2eDriver : public QObject {
  Q_OBJECT
 public:
  using Reply = std::function<void(const QByteArray& line)>;

  explicit E2eDriver(QObject* parent = nullptr);

  // 127.0.0.1:port 에서 받는다(0 = 빈 포트). 실패하면 false.
  bool listen(quint16 port);
  quint16 port() const;
  // invoke 가 쓰는 화면 기반(없으면 invoke 는 오류)
  void setScreenHost(screens::ScreenHost* host) { host_ = host; }

  // 명령 하나를 처리하고 reply 로 답한다. wait 는 조건이 맞거나 시간이 다 될 때 늦게 답한다.
  void execute(const Command& c, Reply reply);
  // 한 줄을 읽어 처리한다(읽기 실패도 reply 로 답한다)
  void executeLine(const QByteArray& line, Reply reply);

  // objectName 이 같은 위젯 중 보이는 것 먼저, 그다음 만든 순서. 없으면 nullptr.
  static QWidget* findWidget(const QString& object_name, int* count = nullptr);
  // 상태: class · objectName · visible · enabled · geometry(창 기준) · text(있으면) · checked(있으면)
  //   · 동적 속성 전부(tileState 등)
  static QJsonObject widgetState(QWidget* w);
  // 이름이 visible · enabled · text 면 위젯 상태, 그 밖은 Qt 속성(동적 속성 포함)
  static QVariant widgetValue(QWidget* w, const QString& property);

 private:
  struct Connection;
  void onConnection();
  void pump(Connection* c);
  void doPointer(const Command& c, QString* error, const Reply& reply);
  QJsonObject doDrag(const Command& c, QString* error, const Reply& reply, bool* deferred);
  QJsonObject doGrab(const Command& c, QString* error);
  void doWait(const Command& c, Reply reply);

  QTcpServer* server_ = nullptr;
  screens::ScreenHost* host_ = nullptr;
};

// 실제 마우스로 끈다(Windows: SendInput — QDrag 는 OS 끌어 놓기라 합성 이벤트로는 움직이지 않는다).
// 물리 화면 좌표. done 은 끝나면 주 스레드에서 부른다. 이 플랫폼에서 못 하면 false(그때는 합성 이벤트로 끈다).
bool nativeDrag(QPoint from_px, QPoint to_px, std::function<void()> done);

}  // namespace nvr::client::e2e
