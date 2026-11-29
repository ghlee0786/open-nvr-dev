#pragma once
// 앱 내장 시험 드라이버 — e2e 프리셋(NVR_E2E_DRIVER) 빌드에만 들어간다. nvr-client --e2e-port <n> 으로 켠다.
//   127.0.0.1 에서만 받고, 연결마다 한 줄 = 명령 하나(e2e/e2e_protocol.h)를 차례로 처리해 한 줄로 답한다.
//   위젯은 objectName 으로만 찾는다(모든 최상위 창의 자식, 같은 이름이 여럿이면 보이는 것 먼저).
//   입력은 모두 위젯에 직접 보내는 Qt 이벤트다 — OS 입력(SendInput · 커서 이동 · 창 앞으로 가져오기)도, OS 포커스 ·
//   활성 창도 쓰지 않으므로 같은 PC 에서 여러 클라이언트가 함께 돌아도 서로의 입력을 가로채지 않는다(계약 7).
//   활성 창이 있어야 동작하는 창 단축키(QShortcut · QAction 단축키)는 시나리오가 "needs_focus": true 로 알린다.
#include <functional>

#include <QByteArray>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QObject>

#include "e2e/e2e_protocol.h"

class QTcpServer;
class QTcpSocket;
class QTimer;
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
  QJsonObject doRecord(const Command& c, QString* error);
  void recordFrame();  // 켜 둔 동안 한 장(증빙 grab 과 같은 창 합성 + 가림)

  QTcpServer* server_ = nullptr;
  // 찍기(record) — 켜 둔 동안의 grab 인자 · 쓴 장 수 · 걸린 시간
  QTimer* record_timer_ = nullptr;
  QJsonObject record_grab_;
  QString record_dir_;
  int record_frames_ = 0;
  int record_interval_ms_ = 100;
  int record_max_frames_ = 0;
  bool record_capped_ = false;
  qint64 record_capped_ms_ = 0;  // 상한에 닿은 시각(녹화 시작부터) — 끈 시각이 아니라 이것을 ms 로
  QElapsedTimer record_clock_;
  screens::ScreenHost* host_ = nullptr;
};

}  // namespace nvr::client::e2e
