#pragma once
// 토스트 — 주 창 오른쪽 아래(상태 표시줄 위), 너비 360, 최대 3개 쌓음(넘치면 오래된 것부터 닫음).
// 정보 5초 · 되돌리기 10초 뒤 사라지고, 마우스가 올라가 있으면 시간이 멈춘다. 포커스를 빼앗지 않는다.
// 오류 · 경보는 토스트로 내지 않는다(사라지는 곳에 중요한 것을 두지 않는다) — 화면 안 표시 · 배너 · 상태 표시줄로.
#include <functional>

#include <QElapsedTimer>
#include <QFrame>
#include <QString>

class QTimer;

namespace nvr::client::ui::kit {

class Toast : public QFrame {
  Q_OBJECT
 public:
  static constexpr int kInfoMs = 5000;
  static constexpr int kUndoMs = 10000;
  static constexpr int kMaxShown = 3;

  // host = 토스트를 올릴 위젯(보통 ScreenHost::overlayParent()). undo 가 있으면 [되돌리기] 버튼과 10초.
  static Toast* post(QWidget* host, const QString& text, std::function<void()> undo = {});

  // 남은 시간을 바꾼다(시험 · 특별한 화면용)
  void setDuration(int ms);
  // [되돌리기] 와 같다 — undo 를 부르고 닫는다(이미 닫혔으면 아무것도 하지 않음)
  void undo();
  void dismiss();
  bool isDismissed() const { return dismissed_; }

 signals:
  void undone();
  void dismissed();

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;
  void enterEvent(QEnterEvent* event) override;
  void leaveEvent(QEvent* event) override;

 private:
  Toast(QWidget* host, const QString& text, std::function<void()> undo);
  static void restack(QWidget* host);

  QWidget* host_;
  std::function<void()> undo_;
  QTimer* timer_;
  int remaining_ms_ = kInfoMs;
  QElapsedTimer running_;
  bool dismissed_ = false;
};

}  // namespace nvr::client::ui::kit
