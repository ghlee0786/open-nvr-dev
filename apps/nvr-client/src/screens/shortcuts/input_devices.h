#pragma once
// S15-04 입력 장치 — 조이스틱 · CCTV 키보드 · 마우스가 키맵과 같은 동작 목록(ActionRegistry)을 쓴다.
//   상태(연결됨 · 연결 안 됨 · 사용)는 InputProbe 가 알려 준다. 시스템 구현은 마우스 = Qt 입력 장치 목록,
//   조이스틱 = Windows 멀티미디어 조이스틱(winmm joyGetPosEx). CCTV 키보드는 읽는 길이 아직 없다(늘 연결 안 됨).
//   JoystickInput 은 조이스틱 상태를 조건 대기 없이 타이머로 읽어 동작을 실행한다:
//     스틱 좌우 · 상하 = ptz.left/right/up/down, 비틀기 = ptz.zoom_in/out, 버튼 1~9 = ptz.preset.1~9.
//   축은 문턱을 넘는 순간 한 번, 버튼은 눌리는 순간 한 번. 꺼진(범위 밖) 동작은 QAction::trigger 가 무시한다.
#include <memory>

#include <QObject>
#include <QString>
#include <QTimer>

namespace nvr::client::actions {
class ActionRegistry;
}

namespace nvr::client::screens::shortcuts {

struct JoystickState {
  bool connected = false;
  QString name;
  double x = 0, y = 0, twist = 0;  // -1 ~ 1 (y 는 아래가 +)
  quint32 buttons = 0;             // 비트 0 = 버튼 1
};

class InputProbe {
 public:
  virtual ~InputProbe() = default;
  virtual JoystickState joystick() = 0;
  virtual bool cctvKeyboard() = 0;
  virtual bool mouse() = 0;
};

// 이 PC 의 장치
std::unique_ptr<InputProbe> systemInputProbe();

// 장치 줄(와이어프레임 devices)
struct DeviceRow {
  QString name, use, status;
  bool ok = false;
};
// 조이스틱 · CCTV 키보드 · 마우스 휠 — 상태는 "● 연결됨" · "○ 연결 안 됨" · "● 사용"(설계에 있는 글만)
QList<DeviceRow> deviceRows(InputProbe& probe);

class JoystickInput : public QObject {
  Q_OBJECT
 public:
  static constexpr int kPollMs = 50;       // 연결된 동안
  static constexpr int kIdlePollMs = 2000; // 연결을 기다리는 동안
  static constexpr double kThreshold = 0.5;

  JoystickInput(actions::ActionRegistry* registry, std::unique_ptr<InputProbe> probe, QObject* parent = nullptr);
  // 한 번 읽고 동작을 실행한다(타이머가 부른다 · 시험이 직접 부른다)
  void poll();
  bool connected() const { return last_.connected; }
  void start() { timer_.start(); }
  void stop() { timer_.stop(); }

 signals:
  void connectedChanged(bool connected);
  void triggered(const QString& action_id);

 private:
  void fire(const QString& id);

  actions::ActionRegistry* registry_;
  std::unique_ptr<InputProbe> probe_;
  JoystickState last_;
  QTimer timer_;
};

}  // namespace nvr::client::screens::shortcuts
