#pragma once
// 로그인 화면 S0(Login.dc.html) — 바탕(bg) 가운데 카드 하나에 두 단계를 갈아 끼운다.
//   로그인: S0-01 서버(최근 목록 · 주소 직접 입력 · 이중화 노드) · S0-02 사용자 ID · 비밀번호 · Caps Lock
//           · S0-03 실패 · 계정 잠김 안내 · 인증서 지문 경고("S0-01-fingerprint") · [로그인]
//   화면 잠금: S0-06 사용자 · 잠긴 시각 · 비밀번호 · [잠금 해제] · [다른 계정으로 로그인](세션 끝내기 확인)
// 진행 상태(로그인 중 · 서버 전환 중)는 두 단계 공통으로 카드 아래 줄("S0-status")에 보이고 그동안 입력을 막는다.
// 서버 호출은 하지 않는다 — 로그인은 app::LoginDialog 를 띄운 쪽이, 잠금 해제는 LockManager 가 한다.
// E2E: 루트 "S0" 의 속성 loginState = idle | busy | switching | bad_credentials | locked | fingerprint | other,
//      mode = signin | lock. 입력 칸 loginServers · loginUser · loginPassword · loginSubmit 은 앞선 시나리오가 쓰는 이름 그대로.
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
  enum class Mode { SignIn, Lock };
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
  void setFailure(const LoginFailure& failure);
  LoginFailure failure() const { return failure_; }
  // 시각을 바꾼다(시험). 기본은 지금 시각.
  void setClock(std::function<qint64()> now_us);

  // ---- 화면 잠금 ----
  void setLockInfo(const QString& user, qint64 since_us);
  QString unlockPassword() const;
  // 실패 안내(빈 문자열이면 숨김). 비밀번호 칸은 비운다.
  void setUnlockError(const QString& message);

  // 지금 단계에서 처음 입력할 칸에 포커스
  void focusFirst();

 signals:
  void signInRequested();
  void unlockRequested();
  // [다른 계정으로 로그인] → "지금 세션을 끝낼까요?" → [로그아웃]
  void logoutRequested();

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  QWidget* buildSignIn();
  QWidget* buildLock();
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
  // 잠금
  QWidget* lock_ = nullptr;
  QLabel* lock_user_ = nullptr;
  QLineEdit* unlock_ = nullptr;
  QLabel* unlock_error_ = nullptr;
  QPushButton* unlock_button_ = nullptr;
  QWidget* confirm_box_ = nullptr;
  QPushButton* switch_ = nullptr;
};

}  // namespace nvr::client::screens::login
