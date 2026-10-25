#include "app/login_dialog.h"

#include <utility>

#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include "common/product.h"
#include "net/rest_client.h"
#include "ui/kit/buttons.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::app {

using screens::login::LoginFailure;
using screens::login::LoginScreen;
namespace m = ui::metrics;

namespace {

// rememberFailure 가 둔 마지막 로그인 실패(setError 가 한 번 쓰고 지운다)
net::ApiError& lastFailure() {
  static net::ApiError e;
  return e;
}

}  // namespace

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

void LoginDialog::rememberFailure(const net::ApiError& error) { lastFailure() = error; }

void LoginDialog::setError(const QString& message) {
  LoginFailure f;
  if (!message.isEmpty()) {
    const net::ApiError last = std::exchange(lastFailure(), {});
    // 넘겨받은 문장이 그 실패의 문장을 담을 때만 코드를 믿는다(다른 경로의 오류에 지난 코드를 붙이지 않게)
    f = !last.message.isEmpty() && message.contains(last.message)
            ? screens::login::classifyFailure(last.http_status, last.code, message)
            : LoginFailure{LoginFailure::Kind::Other, -1, 0, message};
  }
  screen_->setFailure(f);
}

void LoginDialog::setFailure(const LoginFailure& failure) { screen_->setFailure(failure); }

void LoginDialog::setStatus(LoginScreen::Status status) { screen_->setStatus(status); }

QStringList LoginDialog::servers() const { return screen_->servers(); }

QString LoginDialog::user() const { return screen_->user(); }

QString LoginDialog::password() const { return screen_->password(); }

bool confirmServerFingerprint(QWidget* parent, const QString& host_port, const QString& fingerprint) {
  QDialog box(parent);
  box.setObjectName(QStringLiteral("loginTrustFingerprint"));
  box.setWindowTitle(QStringLiteral("서버 인증서 확인"));
  box.setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(&box, QStringLiteral("#loginTrustFingerprint { background: {{pn}}; }"
                                               " #loginTrustWarn { background: {{wb}}; border: 1px solid {{wl}};"
                                               " border-radius: {{r-md}}; color: {{evt}}; padding: 8px 10px; }"
                                               " #loginTrustPrint { color: {{tx}}; background: {{bg}}; border: 1px solid {{ln2}};"
                                               " border-radius: {{r-md}}; padding: 8px 10px; }"));
  auto* lay = new QVBoxLayout(&box);
  lay->setContentsMargins(m::kSpaceXl * 2, m::kSpaceXl * 2, m::kSpaceXl * 2, m::kSpaceXl * 2);
  lay->setSpacing(m::kSpaceXl);
  auto* title = new QLabel(QStringLiteral("서버 인증서 확인"), &box);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  lay->addWidget(title);
  auto* warn = new QLabel(QStringLiteral("▲ %1 의 인증서를 처음 봅니다(설정한 CA 로 검증되지 않음).").arg(host_port), &box);
  warn->setObjectName(QStringLiteral("loginTrustWarn"));
  warn->setWordWrap(true);
  lay->addWidget(warn);
  auto* print_title = new QLabel(QStringLiteral("SHA-256 지문"), &box);
  print_title->setFont(ui::uiFont(m::kTextSm));
  lay->addWidget(print_title);
  auto* print = new QLabel(fingerprint, &box);
  print->setObjectName(QStringLiteral("loginTrustPrint"));
  print->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  print->setWordWrap(true);
  print->setTextInteractionFlags(Qt::TextSelectableByMouse);
  lay->addWidget(print);
  auto* body = new QLabel(QStringLiteral("서버 관리자에게 받은 지문과 같을 때만 신뢰하세요. 신뢰하면 이 지문을 기억하고, "
                                         "다음부터 지문이 바뀌면 연결하지 않습니다."),
                          &box);
  body->setWordWrap(true);
  lay->addWidget(body);
  auto* buttons = new QHBoxLayout;
  buttons->setSpacing(m::kSpaceMd);
  buttons->addStretch(1);
  QPushButton* cancel = ui::kit::ghostButton(QStringLiteral("취소"), &box);
  QPushButton* trust = ui::kit::primaryButton(QStringLiteral("신뢰하고 계속"), &box);
  trust->setObjectName(QStringLiteral("loginTrustAccept"));
  buttons->addWidget(cancel);
  buttons->addWidget(trust);
  lay->addLayout(buttons);
  QObject::connect(cancel, &QPushButton::clicked, &box, &QDialog::reject);
  QObject::connect(trust, &QPushButton::clicked, &box, &QDialog::accept);
  cancel->setFocus();  // 실수로 Return 을 눌러도 믿지 않게
  box.resize(480, box.sizeHint().height());
  return box.exec() == QDialog::Accepted;
}

}  // namespace nvr::client::app
