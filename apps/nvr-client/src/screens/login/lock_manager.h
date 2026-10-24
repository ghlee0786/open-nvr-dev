#pragma once
// 잠금 · 비밀번호 변경 단계 — 로그인 뒤 주 창 위에 덮개를 올린다.
//   화면 잠금(S0-06): 주 창 전체를 로그인 화면의 잠금 단계로 덮는다.
//   조작 잠금(S1-18): AppBar 아래 띠 하나만 올리고 영상 · 알람 표시는 그대로 둔다.
//   비밀번호 변경(S0-05): 로그인 응답이 must_change_password 면 주 창 전체를 변경 단계로 덮는다.
// 덮개가 있는 동안 덮개 밖 위젯으로 가는 입력(키 · 단축키 · 마우스 누름 · 휠 · 끌어 놓기)은 앱 전체에서 버린다 —
// 그래서 선택 · PTZ · 끌어 놓기 · 확인 · 재생 조작이 막히고, 그리기 · 소리는 그대로다(분리 창 포함).
// 해제는 서버(POST /api/v1/auth/unlock)가 비밀번호를 확인한 뒤에만 한다. 서버에 없으면(404 · 405 · 501) "서버 준비 중".
#include <functional>

#include <QObject>
#include <QPointer>
#include <QString>
#include <QWidget>

#include "screens/screen_context.h"

class QTimer;

namespace nvr::client::screens::login {

class LoginScreen;

class LockManager : public QObject {
  Q_OBJECT
 public:
  enum class Kind { None, Screen, Console, ChangePassword };

  // 의도 lock.screen · lock.console 과 동작 app.lock(Ctrl+Alt+L, 잠금 방식 설정을 따른다)을 등록하고 유휴 타이머를 켠다
  explicit LockManager(const ScreenContext& ctx, QObject* parent = nullptr);
  ~LockManager() override;

  void lockScreen();
  void lockConsole();
  // client.ini 'lock/mode' 를 따른다
  void lockByPolicy();
  Kind kind() const { return kind_; }
  bool isLocked() const { return kind_ != Kind::None; }
  // 지금 덮개(없으면 nullptr) — 화면 잠금 · 변경은 LoginScreen("S0"), 조작 잠금은 띠("S1-18")
  QWidget* overlay() const { return overlay_; }

  // current_password 는 로그인 대화 상자에서 받은 것(서버가 변경 요청에 함께 받는다)
  void showPasswordChange(const QString& current_password);
  // 유휴 잠금까지의 시간(0 = 안 함). 기본은 client.ini 'lock/idle_minutes'.
  void setIdleInterval(int ms);
  int idleInterval() const;

 signals:
  void lockChanged(nvr::client::screens::login::LockManager::Kind kind);

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  void onLoggedIn();
  LoginScreen* coverWithLoginScreen();
  QWidget* buildConsoleBar();
  void placeOverlay();
  void setKind(Kind kind, QWidget* overlay);
  void clear();
  void requestUnlock(const QString& password, std::function<void(const QString& error, bool pending)> done);
  void submitChange();
  // 세션을 끝내고 로그인 대화 상자를 띄운다 — 받으면 덮개를 거두고 그 계정으로 로그인, 닫으면 앱을 끝낸다
  void signInAgain();
  bool insideOverlay(QObject* o) const;

  ScreenContext ctx_;
  Kind kind_ = Kind::None;
  QPointer<QWidget> overlay_;
  QTimer* idle_;
  qint64 locked_since_us_ = 0;
  QString change_old_;  // 변경 단계 동안만 메모리에 둔다
};

}  // namespace nvr::client::screens::login
