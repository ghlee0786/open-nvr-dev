#include "app/login_flow.h"

#include <utility>

#include "net/tls_trust.h"

namespace nvr::client::app {

LoginFlow::LoginFlow(net::SessionManager* session, Ui ui, QObject* parent)
    : QObject(parent), session_(session), ui_(std::move(ui)) {
  // 신호 처리 중에 모달 루프를 돌리지 않도록 한 번 미룬다.
  connect(session_, &net::SessionManager::loginFailed, this, [this](const net::ApiError& e) {
    QMetaObject::invokeMethod(this, [this, e] { onFailed(e); }, Qt::QueuedConnection);
  });
}

void LoginFlow::start(const Input& input) {
  own_ = input;
  ui_.start(input);
  own_serial_ = session_->loginSerial();
}

void LoginFlow::onFailed(const net::ApiError& error) {
  if (session_->state() != net::SessionManager::State::LoggedOut || ui_.locked()) return;
  QString message = QStringLiteral("로그인하지 못했다: %1").arg(error.message);
  if (const auto f = session_->loginTrustFailure();
      error.code == QLatin1String("tls_untrusted") && f && !f->fingerprint.isEmpty() && ui_.confirm(f->host_port, f->fingerprint)) {
    net::TlsTrust::instance().trust(f->host_port, f->fingerprint);
    if (own_serial_ == session_->loginSerial()) return start(Input(own_));
    message = QStringLiteral("서버 인증서를 확인했다 — 비밀번호를 다시 입력한다");
  }
  if (const auto input = ui_.ask({session_->lastServers(), session_->lastUser(), {}}, message))
    start(*input);
  else
    ui_.quit();
}

}  // namespace nvr::client::app
