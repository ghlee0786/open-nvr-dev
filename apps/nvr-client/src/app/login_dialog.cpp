#include "app/login_dialog.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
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

bool confirmServerFingerprint(QWidget* parent, const QString& host_port, const QString& fingerprint) {
  QMessageBox box(QMessageBox::Warning, QStringLiteral("서버 인증서 확인"),
                  QStringLiteral("%1 의 인증서를 처음 봅니다(설정한 CA 로 검증되지 않음).\n\n"
                                 "SHA-256 지문:\n%2\n\n"
                                 "서버 관리자에게 받은 지문과 같을 때만 신뢰하세요. 신뢰하면 이 지문을 기억하고, "
                                 "다음부터 지문이 바뀌면 연결하지 않습니다.")
                      .arg(host_port, fingerprint),
                  QMessageBox::NoButton, parent);
  box.setObjectName(QStringLiteral("loginTrustFingerprint"));
  box.setTextInteractionFlags(Qt::TextSelectableByMouse);
  QPushButton* trust = box.addButton(QStringLiteral("신뢰하고 계속"), QMessageBox::AcceptRole);
  trust->setObjectName(QStringLiteral("loginTrustAccept"));
  box.addButton(QStringLiteral("취소"), QMessageBox::RejectRole);
  box.exec();
  return box.clickedButton() == trust;
}

QString LoginDialog::user() const { return user_->text().trimmed(); }

QString LoginDialog::password() const { return password_->text(); }

}  // namespace nvr::client::app
