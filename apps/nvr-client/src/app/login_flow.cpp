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
  connect(session_, &net::SessionManager::signedOut, this, [this] {
    QMetaObject::invokeMethod(this, [this] { onSignedOut(); }, Qt::QueuedConnection);
  });
}

// 로그아웃 뒤 — 그사이 다른 곳이 로그인을 시작했거나(잠금 화면 [다른 계정으로 로그인]) 잠겨 있으면 띄우지 않는다
void LoginFlow::onSignedOut() {
  if (session_->state() != net::SessionManager::State::LoggedOut || ui_.locked()) return;
  if (const auto input = ui_.ask({session_->lastServers(), session_->lastUser(), QString()}, QString()))
    start(*input);
  else
    ui_.quit();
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
  // 모든 노드에 연결할 수 없었으면 이 객체가 시작한 로그인의 비밀번호를 칸에 남긴다 — 대화 상자의 재시도 타이머가
  // 같은 입력으로 다시 로그인한다(S0-01). 메모리에만 있고 저장하지 않는다.
  const bool unreachable = error.http_status == 0 &&
                           (error.code == QLatin1String("network") || error.code == QLatin1String("timeout")) &&
                           own_serial_ == session_->loginSerial();
  if (const auto input = ui_.ask({session_->lastServers(), session_->lastUser(), unreachable ? own_.password : QString()}, message))
    start(*input);
  else
    ui_.quit();
}

}  // namespace nvr::client::app
