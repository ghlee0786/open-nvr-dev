#pragma once
// 세션 잠금 — 로그인 뒤 주 창(ScreenHost::overlayParent) 위에 덮개를 올린다.
//   화면 잠금("S0-lock" 안에 S0 화면의 S0-06 단계): 주 창 전체를 불투명하게 덮어 영상을 가린다.
//     기본 동작 app.lock(Ctrl+Alt+L) · 의도 'session.lock' {} · 유휴 시간.
//     화면 잠금을 걸면 서버에도 POST /api/v1/auth/lock 을 보낸다(PRD R8.6 — 실패해도 덮개는 그대로).
//   조작 잠금("S1-18"): 주 창 전체를 투명하게 덮어 영상 · 알람은 보이고 조작만 막는다. AppBar 아래에 띠 하나.
//     의도 'session.controlLock' {on:bool} · 서버 잠금 방식(lock_mode)이 operation 인 세션의 유휴 시간.
//     띠는 처음에 [잠금 해제](S1-18-open)만, 누르면 비밀번호(180) · [취소](S1-18-close) · [해제](S1-18-unlock)
//     · [다른 계정으로 로그인](S1-18-switch). 캔버스 Main.dc.html 의 openUnlock · closeUnlock · doUnlock 과 같다.
//     {on:false} 는 잠금을 풀지 않고 해제 칸을 열어 포커스만 옮긴다 — 해제는 언제나 재인증이다.
//   비밀번호 변경("S0-change" 안에 S0 화면의 S0-05 단계): 로그인 응답이 must_change_password · password_expired 면
//     주 창 전체를 덮고 새 비밀번호를 받는다. POST /api/v1/auth/password {old_password,new_password}.
//     성공하면 지금 세션을 로그아웃하고 새 비밀번호로 다시 로그인해(자격 증명 · 403 으로 못 받은 데이터를 새로) 덮개를 거둔다.
//     [취소] = 로그인으로(세션 끝 → 로그인 대화 상자). 현재 비밀번호는 [다른 계정으로 로그인] 으로 받은 것만 메모리에
//     잠시 두고, 모르면 S0-05 에 현재 비밀번호 칸을 보인다.
// 해제 = POST /api/v1/auth/unlock {password}(서버가 비밀번호를 확인하고 실패 횟수 · 감사를 남긴다). 세션 REST 의
// 401 자동 재로그인을 타지 않도록 따로 둔 RestClient 로 보낸다(틀린 비밀번호가 재로그인 · 실패 두 번이 되지 않게).
// 덮개가 있는 동안 덮개 밖 위젯으로 가는 입력(키 · 단축키 · 마우스 · 휠 · 끌어 놓기 · 터치)은 앱 전체에서 버린다(분리 창 포함).
// 덮개는 어느 쪽이든 [다른 계정으로 로그인](세션을 끝낼까요? 확인 → 로그아웃 → 로그인 대화 상자) 길을 둔다.
// 유휴 시간: client.ini 'lock/idle_minutes'(관제석 덮어쓰기, 0 = 안 함) → 없으면 로그인 응답 session.idle_s → 없으면 30분.
// 사람 입력이 있으면 POST /api/v1/auth/activity 를 30초에 한 번까지 보내 서버의 유휴 잠금과 맞춘다.
#include <functional>
#include <optional>

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QWidget>

#include "screens/screen_context.h"

class QLabel;
class QLineEdit;
class QPushButton;
class QTimer;

namespace nvr::client::net {
class RestClient;
}

namespace nvr::client::screens::login {

class LoginScreen;

class LockManager : public QObject {
  Q_OBJECT
 public:
  enum class Kind { None, Screen, Control, Password, Rename };

  // 의도 · app.lock 연결 · 유휴 타이머를 켠다. objectName "lockManager"(ScreenHost 의 자식으로 둔다).
  explicit LockManager(const ScreenContext& ctx, QObject* parent = nullptr);
  ~LockManager() override;

  void lockScreen();
  // on = 조작 잠금. off = 해제 칸으로(재인증해야 풀린다)
  void setControlLock(bool on);
  // 비밀번호 변경 덮개(S0-05). 로그인 응답이 요구하면 저절로 띄운다.
  void showPasswordChange();
  // 계정 이름 바꾸기 덮개(S0-rename, R8.5) — 로그인 응답이 must_rename 이면 저절로 띄운다. 새 이름을 PUT /users/{자기 id} 로
  // 보내고, 바뀌면 이 세션을 끝내고 새 이름으로 다시 로그인한다(비밀번호 변경과 같은 길).
  void showRename();
  Kind kind() const { return kind_; }
  bool isLocked() const { return kind_ != Kind::None; }
  // 지금 덮개(없으면 nullptr) — 화면 잠금 "S0-lock" · 조작 잠금 "S1-18"
  QWidget* overlay() const { return overlay_; }

  // 유휴 잠금까지의 시간을 정해 넣는다(시험). 0 = 안 함. 넣으면 설정 · 서버 정책보다 앞선다.
  void setIdleIntervalMs(int ms);
  int idleIntervalMs() const;
  // 활동 신호 간격(시험) — 기본 30초
  void setActivityEveryMs(int ms) { activity_every_ms_ = ms; }
  // 사람 입력이 now_ms 에 있었을 때 활동 신호를 보낼 때까지 기다릴 시간(0 = 바로). sent_ms 는 마지막으로 보낸 시각.
  static qint64 activityDelayMs(std::optional<qint64> sent_ms, qint64 now_ms, qint64 every_ms);

 signals:
  void lockChanged(nvr::client::screens::login::LockManager::Kind kind);

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  void applyIdlePolicy();
  void lockOnIdle();
  QWidget* buildControlCover();
  // 비밀번호를 서버에 확인받는다. done(빈 문자열) = 풀어도 된다, 아니면 사람이 읽을 실패 이유.
  void requestUnlock(const QString& password, std::function<void(const QString& error)> done);
  // 로그인 응답이 비밀번호 변경을 요구하는가 → 변경 덮개
  void checkPasswordChange();
  void submitPasswordChange();
  void submitRename();
  // 세션을 끝내고 로그인 대화 상자를 띄운다 — 받으면 덮개를 거두고 그 계정으로 로그인, 닫으면 앱을 끝낸다
  void signInAgain();
  void setOverlay(Kind kind, QWidget* overlay);
  void clear();
  void placeOverlay();
  void refreshSwitching();
  bool insideOverlay(QObject* o) const;
  void reportActivity();
  // 서버가 이 세션을 잠갔는지 확인(GET /me)하고 잠겼으면 덮개를 띄운다(서버에 다시 잠그라고 하지 않는다)
  void verifyServerLock();
  void showScreenCover();

  ScreenContext ctx_;
  Kind kind_ = Kind::None;
  QPointer<QWidget> overlay_;
  QPointer<LoginScreen> screen_;   // 화면 잠금 · 비밀번호 변경의 카드
  QPointer<QPushButton> control_unlock_;
  QPointer<QLineEdit> control_password_;
  QPointer<QLabel> control_status_;
  std::function<void()> control_open_;  // S1-18 해제 칸 열기(openUnlock)
  QString known_password_;  // [다른 계정으로 로그인] 으로 받은 비밀번호 — 비밀번호 변경의 old_password 로만, 메모리에만
  QTimer* idle_;
  std::optional<int> injected_idle_ms_;
  net::RestClient* auth_;
  qint64 locked_since_us_ = 0;
  QElapsedTimer activity_sent_;
  QTimer* activity_later_;  // 간격 안의 입력을 간격 끝에 한 번 보낸다
  bool verifying_ = false;
  int activity_every_ms_ = 30 * 1000;
};

}  // namespace nvr::client::screens::login
