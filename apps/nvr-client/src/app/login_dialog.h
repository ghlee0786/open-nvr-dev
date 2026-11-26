#pragma once
// 로그인 대화 상자 — 로그인 화면 S0(screens/login/login_screen.h)의 로그인 단계를 담는다(주 창 크기).
// 서버 · 사용자 · 비밀번호를 받아 돌려줄 뿐 서버를 부르지 않는다(로그인은 호출자가 한다). 비밀번호는 저장하지 않는다.
// 서버 목록은 받으면 client.ini 의 최근 서버에 남긴다.
#include <QDialog>
#include <QStringList>

#include "screens/login/login_rules.h"
#include "screens/login/login_screen.h"

namespace nvr::client::net {
struct ApiError;
}

namespace nvr::client::app {

class LoginDialog : public QDialog {
  Q_OBJECT
 public:
  explicit LoginDialog(QWidget* parent = nullptr);

  // 서버 주소는 쉼표로 여럿(이중화 노드)
  void setServers(const QStringList& servers);
  void setUser(const QString& user);
  void setPassword(const QString& password) { screen_->setPassword(password); }
  // 실패 안내(빈 문자열이면 숨김). 직전 rememberFailure 의 오류를 담은 문장이면 그 코드로
  // 비밀번호 틀림 · 계정 잠김 · 인증서 지문 경고를 가려 보인다.
  void setError(const QString& message);
  void setFailure(const screens::login::LoginFailure& failure);
  // 로그인 중 · 서버 전환 중(입력을 막는다)
  void setStatus(screens::login::LoginScreen::Status status);

  QStringList servers() const;
  QString user() const;
  QString password() const;
  screens::login::LoginScreen* screen() const { return screen_; }

  // 마지막 로그인 실패(코드 · 상태)를 기억해 둔다 — 실패 뒤 대화 상자를 띄우는 쪽은 문장만 넘기므로
  // AppController 가 SessionManager::loginFailed 에서 부른다. setError 가 한 번 쓰고 지운다.
  static void rememberFailure(const net::ApiError& error);

 private:
  screens::login::LoginScreen* screen_;
};

// "a, b,,c" → ["a","b","c"]
QStringList splitServers(const QString& text);

// 처음 보는 서버 인증서 지문을 확인받는다(TOFU) — objectName "loginTrustFingerprint" 인 모달 카드
// ([신뢰하고 계속] = "loginTrustAccept"). 믿으면 true.
bool confirmServerFingerprint(QWidget* parent, const QString& host_port, const QString& fingerprint);

}  // namespace nvr::client::app
