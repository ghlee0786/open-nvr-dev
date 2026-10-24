// 실제 마우스 끌기 — Windows: SendInput.
#include "e2e/e2e_driver.h"

#include <thread>

#include <QCoreApplication>
#include <QMetaObject>

#include <windows.h>

namespace nvr::client::e2e {

namespace {

void sendMouse(QPoint px, DWORD flags) {
  // 가상 데스크톱 전체를 0..65535 로 — 여러 화면에서도 같은 식이다
  const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
  const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
  INPUT in{};
  in.type = INPUT_MOUSE;
  in.mi.dx = LONG((px.x() - vx) * 65535LL / (vw > 1 ? vw - 1 : 1));
  in.mi.dy = LONG((px.y() - vy) * 65535LL / (vh > 1 ? vh - 1 : 1));
  in.mi.dwFlags = flags | MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
  SendInput(1, &in, sizeof(in));
}

}  // namespace

// Windows 에서 QDrag::exec 는 OLE 끌어 놓기 루프로 Qt 이벤트 루프를 막고 실제 마우스만 따른다.
// 그래서 입력은 따로 도는 스레드에서 넣고, 끝 알림은 주 스레드 큐로 보낸다(끌기가 끝난 뒤 처리된다).
bool nativeDrag(QPoint from_px, QPoint to_px, std::function<void()> done) {
  std::thread([from_px, to_px, done = std::move(done)] {
    using std::chrono::milliseconds;
    sendMouse(from_px, 0);
    std::this_thread::sleep_for(milliseconds(80));
    sendMouse(from_px, MOUSEEVENTF_LEFTDOWN);
    std::this_thread::sleep_for(milliseconds(80));
    constexpr int kSteps = 20;
    for (int i = 1; i <= kSteps; ++i) {
      sendMouse(from_px + (to_px - from_px) * i / kSteps, 0);
      std::this_thread::sleep_for(milliseconds(20));
    }
    std::this_thread::sleep_for(milliseconds(150));
    sendMouse(to_px, MOUSEEVENTF_LEFTUP);
    std::this_thread::sleep_for(milliseconds(100));
    QMetaObject::invokeMethod(qApp, done, Qt::QueuedConnection);
  }).detach();
  return true;
}

}  // namespace nvr::client::e2e
