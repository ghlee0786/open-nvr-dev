#pragma once
// 로그인 대화 상자 — 로그인 화면 S0(screens/login/login_screen.h)의 로그인 단계를 담는다.
// 서버 · 사용자 · 비밀번호를 받아 돌려줄 뿐 서버를 부르지 않는다(로그인은 호출자가 한다). 비밀번호는 저장하지 않는다.
#include <QDialog>
#include <QStringList>

#include "screens/login/login_rules.h"

namespace nvr::client::screens::login {
class LoginScreen;
}

namespace nvr::client::app {

class LoginDialog : public QDialog {
  Q_OBJECT
 public:
  explicit LoginDialog(QWidget* parent = nullptr);

  // 서버 주소는 쉼표로 여럿(이중화 노드)
  void setServers(const QStringList& servers);
  void setUser(const QString& user);
  // 실패 안내 줄(빈 문자열이면 숨김)
  void setError(const QString& message);
  // 401 bad_credentials(남은 횟수) · 423 잠김(풀리는 시각) 안내 — 서버 응답에서 classifyLoginFailure 로 만든다
  void setFailure(const screens::login::LoginFailure& failure);

  QStringList servers() const;
  QString user() const;
  QString password() const;
  screens::login::LoginScreen* screen() const { return screen_; }

 private:
  screens::login::LoginScreen* screen_;
};

// "a, b,,c" → ["a","b","c"]
QStringList splitServers(const QString& text);

}  // namespace nvr::client::app
