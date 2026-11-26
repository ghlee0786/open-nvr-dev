#pragma once
// 로그인 화면 S0(Login.dc.html) — 바탕(bg) 가운데 카드 하나에 세 단계를 갈아 끼운다.
//   로그인: S0-01 서버(최근 목록 · 주소 직접 입력 · 이중화 노드) · S0-02 사용자 ID · 비밀번호 · Caps Lock
//           · S0-03 실패 · 계정 잠김 안내 · 인증서 지문 경고("S0-01-fingerprint") · [로그인]
//   비밀번호 변경: S0-05 사용자 · 이유 · (현재 비밀번호 — 모를 때만) · 새 비밀번호 · 확인 · 입력하는 대로 규칙 줄
//           · [취소](고스트 — 로그인으로) [변경하고 계속](주 — 규칙을 다 맞춰야 켜짐)
//   화면 잠금: S0-06 사용자 · 잠긴 시각 · 비밀번호 · [잠금 해제] · [다른 계정으로 로그인](세션 끝내기 확인)
// 진행 상태(로그인 중 · 서버 전환 중)는 세 단계 공통으로 카드 아래 줄("S0-status")에 보이고 그동안 입력을 막는다.
// 서버 호출은 하지 않는다 — 로그인은 app::LoginDialog 를 띄운 쪽이, 잠금 해제 · 비밀번호 변경은 LockManager 가 한다.
// 캔버스 DCLogic 대응: setDark · setLight = 오른쪽 위 테마 버튼, switchStart · switchCancel = S0-06-switch · S0-06-cancel,
//   toSignin = S0-05-cancel(changeCancelled) · S0-06-logout(logoutRequested). 상태 보기 줄(demos)은 검토용이라 없다.
// E2E: 루트 "S0" 의 속성 loginState = idle | busy | switching | bad_credentials | locked | fingerprint | other | save_failed,
//      mode = signin | change | lock. 입력 칸 loginServers · loginUser · loginPassword · loginSubmit 은 앞선 시나리오가 쓰는 이름 그대로.
#include <functional>
#include <optional>

#include <QString>
#include <QStringList>
#include <QWidget>

#include "screens/login/login_rules.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QTimer;

namespace nvr::client::screens::login {

class LoginScreen : public QWidget {
  Q_OBJECT
 public:
  enum class Mode { SignIn, Lock, Change };
  enum class Status { Idle, Busy, Switching };

  explicit LoginScreen(QWidget* parent = nullptr);

  void setMode(Mode mode);
  Mode mode() const { return mode_; }
  // Busy = 로그인 중(잠금 해제 확인 중), Switching = 서버 전환 중. Idle 이 아니면 입력 · 버튼을 끈다.
  void setStatus(Status status);
  Status status() const { return status_; }

  // ---- 로그인 ----
  // 서버 주소는 쉼표로 여럿(이중화 노드). 최근 서버 목록은 펼침에 있다.
  void setServers(const QStringList& servers);
  QStringList servers() const;
  void setUser(const QString& user);
  QString user() const;
  QString password() const;
  // 시동 자체시험 결과(R21.7) — 문구를 로그인 단계 위에 보이고, blocking 이면 로그인을 막는다(서버로 로그인하지 않는다)
  void setStartupNotice(const QString& text, bool blocking);
  // 연결 불가 뒤 다시 로그인할 때 같은 비밀번호로(메모리의 칸만 — 저장하지 않는다)
  void setPassword(const QString& password);
  void setFailure(const LoginFailure& failure);
  LoginFailure failure() const { return failure_; }
  // 시각을 바꾼다(시험). 기본은 지금 시각.
  void setClock(std::function<qint64()> now_us);

  // ---- 화면 잠금 ----
  void setLockInfo(const QString& user, qint64 since_us);
  QString unlockPassword() const;
  // 실패 안내(빈 문자열이면 숨김). 비밀번호 칸은 비운다.
  void setUnlockError(const QString& message);

  // ---- 비밀번호 변경(S0-05) ----
  // note = changeNote() 의 이유("마지막 변경 94일 전" …). need_old = 현재 비밀번호를 모를 때 그 칸을 보인다.
  // cancel_signs_out = [취소] 가 세션을 끝내고 로그인으로 가는가(강제 변경) — 아니면(만료 알림) 이번만 넘어간다. 툴팁이 따른다.
  void setChangeInfo(const QString& user, const QString& note, bool need_old, bool cancel_signs_out = true);
  // 이유만 바꾼다(입력은 그대로) — 서버에서 마지막 변경 시각을 뒤늦게 받았을 때
  void setChangeNote(const QString& note);
  QString oldPassword() const;
  QString newPassword() const;
  // 저장 실패(빈 문자열 · 빈 목록이면 숨김). violations = 서버 weak_password 의 코드 — 규칙 줄에 ✕ 로 보인다.
  // 입력은 그대로 둔다(다시 시도). old_wrong 이면 현재 비밀번호 칸을 비우고 보인다.
  void setChangeError(const QString& message, const QStringList& violations = {}, bool old_wrong = false);
  // 지금 규칙을 모두 맞췄는가([변경하고 계속] 이 켜지는 조건)
  bool changeReady() const;

  // 지금 단계에서 처음 입력할 칸에 포커스
  void focusFirst();

 signals:
  void signInRequested();
  void unlockRequested();
  // [다른 계정으로 로그인] → "지금 세션을 끝낼까요?" → [로그아웃]
  void logoutRequested();
  // S0-05 [변경하고 계속] · [취소]
  void changeRequested();
  void changeCancelled();

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 private:
  QWidget* buildSignIn();
  QWidget* buildLock();
  QWidget* buildChange();
  void refreshRules();
  void refreshNodes();
  void refreshFailure();
  void refreshState();
  void refreshCaps(std::optional<bool> guess = std::nullopt);
  void submitSignIn();

  Mode mode_ = Mode::SignIn;
  Status status_ = Status::Idle;
  std::function<qint64()> now_us_;
  QStackedWidget* pages_;
  QLabel* status_label_;
  // 로그인
  QWidget* signin_ = nullptr;
  QComboBox* servers_ = nullptr;
  QLabel* nodes_ = nullptr;
  QLineEdit* user_ = nullptr;
  QLineEdit* password_ = nullptr;
  QLabel* caps_ = nullptr;
  QLabel* bad_ = nullptr;
  QWidget* locked_ = nullptr;
  QLabel* locked_text_ = nullptr;
  QWidget* fingerprint_ = nullptr;
  QLabel* fingerprint_text_ = nullptr;
  QPushButton* submit_ = nullptr;
  QTimer* countdown_;
  LoginFailure failure_;
  bool startup_blocked_ = false;
  // 잠금
  QWidget* lock_ = nullptr;
  QLabel* lock_user_ = nullptr;
  QLineEdit* unlock_ = nullptr;
  QLabel* unlock_error_ = nullptr;
  QPushButton* unlock_button_ = nullptr;
  QWidget* confirm_box_ = nullptr;
  QPushButton* confirm_cancel_ = nullptr;
  QPushButton* confirm_logout_ = nullptr;
  QPushButton* switch_ = nullptr;
  QWidget* theme_ = nullptr;
  // 비밀번호 변경
  QWidget* change_ = nullptr;
  QLabel* change_user_ = nullptr;
  QWidget* old_box_ = nullptr;
  QLineEdit* old_ = nullptr;
  QLineEdit* new_ = nullptr;
  QLineEdit* confirm_ = nullptr;
  QWidget* rules_ = nullptr;
  QLabel* change_error_ = nullptr;
  QPushButton* change_submit_ = nullptr;
  QPushButton* change_cancel_ = nullptr;
  QString change_username_;
  QStringList server_violations_;  // 서버가 거절한 규칙(reuse 처럼 여기서 모르는 것) — 새 비밀번호를 고치면 거둔다
  bool change_failed_ = false;
};

}  // namespace nvr::client::screens::login
