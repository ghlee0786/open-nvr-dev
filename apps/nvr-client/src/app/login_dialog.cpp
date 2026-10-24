#include "app/login_dialog.h"

#include <QVBoxLayout>

#include "common/product.h"
#include "screens/login/login_screen.h"

namespace nvr::client::app {

using screens::login::LoginFailure;
using screens::login::LoginScreen;

QStringList splitServers(const QString& text) {
  QStringList out;
  for (const QString& s : text.split(QLatin1Char(','), Qt::SkipEmptyParts))
    if (!s.trimmed().isEmpty()) out << s.trimmed();
  return out;
}

LoginDialog::LoginDialog(QWidget* parent) : QDialog(parent), screen_(new LoginScreen(this)) {
  setWindowTitle(QStringLiteral("%1 로그인").arg(QLatin1StringView(kProductName)));
  auto* lay = new QVBoxLayout(this);
  lay->setContentsMargins(0, 0, 0, 0);
  lay->addWidget(screen_);
  connect(screen_, &LoginScreen::signInRequested, this, [this] {
    screens::login::rememberServers(servers());
    // 첫 로그인 비밀번호 변경 단계가 현재 비밀번호를 서버에 함께 보내야 한다(메모리에만)
    screens::login::stashLoginPassword(password());
    accept();
  });
  // 로그인 화면은 주 창과 같은 크기로 띄운다
  resize(1280, 800);
  screen_->focusFirst();
}

void LoginDialog::setServers(const QStringList& servers) {
  screen_->setServers(servers);
  screen_->focusFirst();
}

void LoginDialog::setUser(const QString& user) {
  screen_->setUser(user);
  screen_->focusFirst();
}

void LoginDialog::setError(const QString& message) {
  LoginFailure f;
  if (!message.isEmpty()) {
    f.kind = LoginFailure::Kind::Other;
    f.message = message;
  }
  screen_->setFailure(f);
}

void LoginDialog::setFailure(const LoginFailure& failure) { screen_->setFailure(failure); }

QStringList LoginDialog::servers() const { return screen_->servers(); }

QString LoginDialog::user() const { return screen_->user(); }

QString LoginDialog::password() const { return screen_->password(); }

}  // namespace nvr::client::app
