#pragma once
// 로그인 화면 S0 — 바탕(bg) 가운데 카드 하나에 세 단계를 갈아 끼운다.
//   로그인(S0-01 서버 · 이중화 노드 · S0-02 ID · 비밀번호 · Caps Lock · S0-03 실패 · 잠김 안내)
//   · 비밀번호 변경(S0-05 규칙을 입력하는 대로 ✓/✕) · 화면 잠금(S0-06 해제 · 세션 끝내기 확인 · 다른 계정).
// 서버 호출은 하지 않는다 — 로그인은 대화 상자(app::LoginDialog)가, 변경 · 해제는 잠금 관리자(LockManager)가 한다.
// E2E 용 objectName: 화면 "S0", 구역 "S0-01" "S0-02" "S0-03" "S0-05" "S0-06", 입력 loginServers · loginUser
// · loginPassword · loginSubmit(앞선 시나리오가 쓰던 이름 그대로), 그 밖은 "S0-0n-…".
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

namespace nvr::client::ui::kit {
class ScreenState;
}

namespace nvr::client::screens::login {

class LoginScreen : public QWidget {
  Q_OBJECT
 public:
  enum class Mode { SignIn, ChangePassword, ScreenLock };

  explicit LoginScreen(QWidget* parent = nullptr);

  void setMode(Mode mode);
  Mode mode() const { return mode_; }

  // ---- 로그인 ----
  // 서버 주소는 쉼표로 여럿(이중화 노드). 최근 서버 목록은 펼침에 있다.
  void setServers(const QStringList& servers);
  QStringList servers() const;
  void setUser(const QString& user);
  QString user() const;
  QString password() const;
  void setFailure(const LoginFailure& failure);
  LoginFailure failure() const { return failure_; }
  // 시각을 바꾼다(시험). 기본은 지금 시각.
  void setClock(std::function<qint64()> now_us);

  // ---- 비밀번호 변경 ----
  void setChangeUser(const QString& user);
  QString newPassword() const;
  void setChangeError(const QString& message);
  void setChangeBusy(bool busy);

  // ---- 화면 잠금 ----
  void setLockInfo(const QString& user, qint64 since_us);
  QString unlockPassword() const;
  void clearUnlockPassword();
  void setUnlockError(const QString& message);
  void setUnlockBusy(bool busy);
  // 잠금 해제 칸을 감싼 상태 틀 — 서버에 해제 기능이 없으면 ServerPending 을 보인다
  ui::kit::ScreenState* unlockState() const { return unlock_state_; }

  // 지금 단계에서 처음 입력할 칸에 포커스
  void focusFirst();

 signals:
  void signInRequested();
  void changeRequested();
  void changeCancelled();
  void unlockRequested();
  // [다른 계정으로 로그인] → 확인 → [로그아웃]
  void logoutRequested();

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  QWidget* buildSignIn();
  QWidget* buildChange();
  QWidget* buildLock();
  void refreshNodes();
  void refreshFailure();
  void refreshRules();
  void refreshCaps(std::optional<bool> guess = std::nullopt);
  void submitSignIn();

  Mode mode_ = Mode::SignIn;
  std::function<qint64()> now_us_;
  QStackedWidget* pages_;
  // 로그인
  QComboBox* servers_;
  QWidget* nodes_;
  QLabel* nodes_text_;
  QLineEdit* user_;
  QLineEdit* password_;
  QLabel* caps_;
  QWidget* failure_box_;
  QLabel* bad_;
  QWidget* locked_;
  QLabel* locked_text_;
  QPushButton* submit_;
  QTimer* countdown_;
  LoginFailure failure_;
  // 변경
  QLabel* change_user_;
  QLineEdit* new_;
  QLineEdit* confirm_;
  QLabel* rule_length_;
  QLabel* rule_kinds_;
  QLabel* rule_match_;
  QLabel* change_error_;
  QPushButton* change_submit_;
  bool change_busy_ = false;
  // 잠금
  QLabel* lock_user_;
  ui::kit::ScreenState* unlock_state_;
  QLineEdit* unlock_;
  QLabel* unlock_error_;
  QPushButton* unlock_button_;
  QWidget* confirm_box_;
  QPushButton* switch_;
};

}  // namespace nvr::client::screens::login
