#pragma once
// 조작 잠금 띠(S1-18)를 캔버스 Main 모양 · 단계로 맞춘다. 덮개와 해제(POST /api/v1/auth/unlock)는 login 모듈 LockManager 의
// 것이고(덮개 밖 입력은 LockManager 가 버리므로 띠는 덮개 안에 있어야 한다), 이 객체는 그 띠 "S1-18-bar" 의 단추를 고쳐 쓴다:
//   닫힘(unlockClosed): 자물쇠 아이콘(lock-simple) · 조작 잠김 · 관제석 · 시각 · ? … [잠금 해제]
//   열림(openUnlock):  … 비밀번호 칸 · [취소](closeUnlock) · [해제](doUnlock = LockManager 의 해제 — 서버가 비밀번호 확인)
//   띠에 있던 [다른 사용자로 로그인] 은 S1-18 요소 정의(비밀번호 · [해제])에 없어 숨긴다.
// 캔버스는 띠가 도구줄을 아래로 밀어 낸다 — 띠 높이만큼의 빈 도구줄 줄 "S1-18-space" 를 주 창 위쪽 맨 앞에 넣는다(띠는 그 위에 놓인다).
// objectName(띠 안): [취소] "S1-18-close-unlock". LockManager 것: 아이콘 "S1-18-icon" · 비밀번호 "S1-18-password" ·
// [잠금 해제]/[해제] "S1-18-unlock".
// 단계 자체는 LockManager 가 가진다(닫힘 [잠금 해제] "S1-18-open" ↔ 열림 폼 "S1-18-form") — 띠는 그 폼이 보이고 숨는 것을
// 따라가며(eventFilter) 겉모양만 바꾼다. 따로 상태를 들면 {on:false}(LockManager 의 openUnlock) 같은 길에서 둘이 어긋난다.
#include <QLineEdit>
#include <QMainWindow>
#include <QObject>
#include <QPointer>
#include <QPushButton>
#include <QToolBar>

namespace nvr::client::screens::live {

class ControlLockBand : public QObject {
  Q_OBJECT
 public:
  // cover = LockManager 의 덮개 "S1-18". first = 주 창 위쪽 도구줄 중 맨 앞(빈 줄을 그 앞에 넣는다)
  ControlLockBand(QWidget* cover, QMainWindow* window, QToolBar* first, QObject* parent = nullptr);
  ~ControlLockBand() override;

  bool unlockOpen() const { return open_; }
  void openUnlock();
  void closeUnlock();
  QToolBar* spacer() const { return spacer_; }

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  void apply();
  void fitSpacer();

  QPointer<QWidget> bar_, form_;
  QPointer<QLineEdit> password_;
  QPointer<QPushButton> unlock_, switch_, cancel_, open_button_, close_;
  QPointer<QMainWindow> window_;
  QPointer<QToolBar> first_, spacer_;
  bool open_ = false;
};

}  // namespace nvr::client::screens::live
