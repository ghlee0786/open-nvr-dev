#include "screens/shortcuts/input_devices.h"

#include <algorithm>
#include <cmath>

#include <QAction>
#include <QInputDevice>

#include "actions/action_registry.h"

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")
#endif

namespace nvr::client::screens::shortcuts {

namespace {

#ifdef Q_OS_WIN
double axis(DWORD v, UINT lo, UINT hi) {
  if (hi <= lo) return 0;
  return std::clamp((double(v) - lo) / double(hi - lo) * 2.0 - 1.0, -1.0, 1.0);
}
#endif

class SystemProbe : public InputProbe {
 public:
  JoystickState joystick() override {
    JoystickState s;
#ifdef Q_OS_WIN
    // 꽂힌 첫 조이스틱(JOYSTICKID1 · 2). 빠진 것은 JOYERR_UNPLUGGED 로 곧바로 돌아온다.
    for (UINT id : {UINT(JOYSTICKID1), UINT(JOYSTICKID2)}) {
      JOYINFOEX info{};
      info.dwSize = sizeof(info);
      info.dwFlags = JOY_RETURNALL;
      if (joyGetPosEx(id, &info) != JOYERR_NOERROR) continue;
      JOYCAPSW caps{};
      if (joyGetDevCapsW(id, &caps, sizeof(caps)) != JOYERR_NOERROR) continue;
      s.connected = true;
      s.name = QString::fromWCharArray(caps.szPname);
      s.x = axis(info.dwXpos, caps.wXmin, caps.wXmax);
      s.y = axis(info.dwYpos, caps.wYmin, caps.wYmax);
      // 비틀기 = 방향타(R) 축, 없으면 Z 축
      if (caps.wCaps & JOYCAPS_HASR)
        s.twist = axis(info.dwRpos, caps.wRmin, caps.wRmax);
      else if (caps.wCaps & JOYCAPS_HASZ)
        s.twist = axis(info.dwZpos, caps.wZmin, caps.wZmax);
      s.buttons = quint32(info.dwButtons);
      break;
    }
#endif
    return s;
  }
  // CCTV 키보드(RS-485 · 직렬 프로토콜)를 읽는 길은 아직 없다
  bool cctvKeyboard() override { return false; }
  bool mouse() override {
    for (const QInputDevice* d : QInputDevice::devices())
      if (d->type() == QInputDevice::DeviceType::Mouse || d->type() == QInputDevice::DeviceType::TouchPad) return true;
    return false;
  }
};

}  // namespace

std::unique_ptr<InputProbe> systemInputProbe() { return std::make_unique<SystemProbe>(); }

QList<DeviceRow> deviceRows(InputProbe& probe) {
  const QString on = QStringLiteral("● 연결됨"), off = QStringLiteral("○ 연결 안 됨");
  const bool joy = probe.joystick().connected, cctv = probe.cctvKeyboard(), mouse = probe.mouse();
  return {{QStringLiteral("USB 조이스틱"), QStringLiteral("PTZ"), joy ? on : off, joy},
          {QStringLiteral("CCTV 키보드"), QStringLiteral("카메라 번호 + MON"), cctv ? on : off, cctv},
          {QStringLiteral("마우스 휠"), QStringLiteral("디지털 줌"), mouse ? QStringLiteral("● 사용") : off, mouse}};
}

JoystickInput::JoystickInput(actions::ActionRegistry* registry, std::unique_ptr<InputProbe> probe, QObject* parent)
    : QObject(parent), registry_(registry), probe_(std::move(probe)) {
  timer_.setInterval(kIdlePollMs);
  connect(&timer_, &QTimer::timeout, this, &JoystickInput::poll);
}

void JoystickInput::fire(const QString& id) {
  QAction* a = registry_ ? registry_->action(id) : nullptr;
  if (!a || !a->isEnabled()) return;
  a->trigger();
  emit triggered(id);
}

void JoystickInput::poll() {
  if (!probe_) return;
  const JoystickState s = probe_->joystick();
  if (s.connected != last_.connected) {
    timer_.setInterval(s.connected ? kPollMs : kIdlePollMs);
    emit connectedChanged(s.connected);
  }
  if (s.connected) {
    // 축: 문턱을 넘는 순간(가운데로 돌아온 뒤 다시 넘으면 또)
    auto edge = [&](double now, double before, const char* minus, const char* plus) {
      if (now <= -kThreshold && before > -kThreshold) fire(QString::fromLatin1(minus));
      if (now >= kThreshold && before < kThreshold) fire(QString::fromLatin1(plus));
    };
    const JoystickState prev = last_.connected ? last_ : JoystickState{};
    edge(s.x, prev.x, "ptz.left", "ptz.right");
    edge(s.y, prev.y, "ptz.up", "ptz.down");
    edge(s.twist, prev.twist, "ptz.zoom_out", "ptz.zoom_in");
    const quint32 pressed = s.buttons & ~prev.buttons;
    for (int b = 0; b < 9; ++b)
      if (pressed & (1u << b)) fire(QStringLiteral("ptz.preset.%1").arg(b + 1));
  }
  last_ = s;
}

}  // namespace nvr::client::screens::shortcuts
