#include "app/login_dialog.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include "common/product.h"

namespace nvr::client::app {

QStringList splitServers(const QString& text) {
  QStringList out;
  for (const QString& s : text.split(QLatin1Char(','), Qt::SkipEmptyParts))
    if (!s.trimmed().isEmpty()) out << s.trimmed();
  return out;
}

LoginDialog::LoginDialog(QWidget* parent)
    : QDialog(parent), servers_(new QLineEdit(this)), user_(new QLineEdit(this)), password_(new QLineEdit(this)),
      error_(new QLabel(this)) {
  setWindowTitle(QStringLiteral("%1 로그인").arg(QLatin1StringView(kProductName)));
  servers_->setObjectName(QStringLiteral("loginServers"));
  servers_->setPlaceholderText(QStringLiteral("https://nvr-a:7443, https://nvr-b:7443"));
  user_->setObjectName(QStringLiteral("loginUser"));
  password_->setObjectName(QStringLiteral("loginPassword"));
  password_->setEchoMode(QLineEdit::Password);
  error_->setObjectName(QStringLiteral("loginError"));
  error_->setWordWrap(true);
  error_->setProperty("state", QStringLiteral("error"));  // 오류 글자색(rect)은 앱 QSS 가 준다
  error_->hide();

  auto* form = new QFormLayout;
  form->addRow(QStringLiteral("서버 주소"), servers_);
  form->addRow(QStringLiteral("사용자"), user_);
  form->addRow(QStringLiteral("비밀번호"), password_);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("로그인"));
  buttons->button(QDialogButtonBox::Ok)->setProperty("kind", QStringLiteral("primary"));
  buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("취소"));
  connect(buttons, &QDialogButtonBox::accepted, this, [this] {
    if (servers().isEmpty() || user().isEmpty()) return setError(QStringLiteral("서버 주소와 사용자를 넣어 주세요."));
    accept();
  });
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

  auto* lay = new QVBoxLayout(this);
  lay->addLayout(form);
  lay->addWidget(error_);
  lay->addWidget(buttons);
  resize(420, sizeHint().height());
}

void LoginDialog::setServers(const QStringList& servers) { servers_->setText(servers.join(QStringLiteral(", "))); }

void LoginDialog::setUser(const QString& user) { user_->setText(user); }

void LoginDialog::setError(const QString& message) {
  error_->setText(message);
  error_->setVisible(!message.isEmpty());
}

QStringList LoginDialog::servers() const { return splitServers(servers_->text()); }

QString LoginDialog::user() const { return user_->text().trimmed(); }

QString LoginDialog::password() const { return password_->text(); }

}  // namespace nvr::client::app
