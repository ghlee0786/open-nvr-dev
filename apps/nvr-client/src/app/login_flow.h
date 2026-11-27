#pragma once
// 로그인 실패 처리(main 의 조립) — 실패하면 지문 확인(TOFU) 또는 로그인 대화 상자를 거쳐 다시 로그인한다.
//   지문 확인은 사용자가 누른 로그인이 처음 보는 인증서에서 멈췄을 때만(tls_untrusted). 장애 조치가 멈춘 것
//   (failover_untrusted)에는 띄우지 않고 로그인 대화 상자에서 비밀번호를 다시 받는다.
//   채워 두는 주소 · 사용자는 SessionManager 의 마지막 로그인(lastServers · lastUser)이다 — 잠금 화면의 [다른 계정으로 로그인]
//   처럼 다른 곳이 시작한 로그인이면 이 객체가 아는 비밀번호를 쓰지 않는다.
//   잠긴 동안(locked)에는 아무 창도 띄우지 않는다 — 덮개의 [다른 계정으로 로그인] 이 길이다.
//   로그아웃(signedOut) 뒤에도 로그인 창을 다시 띄운다(spare 26) — 로그인하면 주 창으로 이어 가고, 닫으면 끝낸다.
#include <functional>
#include <optional>

#include <QObject>
#include <QString>
#include <QStringList>

#include "net/session_manager.h"

namespace nvr::client::app {

class LoginFlow : public QObject {
  Q_OBJECT
 public:
  struct Input {
    QStringList servers;
    QString user, password;
  };
  struct Ui {
    std::function<void(const Input&)> start;                                                          // 로그인 시작
    std::function<std::optional<Input>(const Input& prefill, const QString& error)> ask;              // 대화 상자(취소 = 없음)
    std::function<bool(const QString& host_port, const QString& fingerprint)> confirm;                // 지문 확인
    std::function<void()> quit;
    std::function<bool()> locked;
  };
  LoginFlow(net::SessionManager* session, Ui ui, QObject* parent = nullptr);
  void start(const Input& input);

 private:
  void onFailed(const net::ApiError& error);
  void onSignedOut();

  net::SessionManager* session_;
  Ui ui_;
  Input own_;                // 이 객체가 시작한 마지막 로그인
  quint64 own_serial_ = 0;
};

}  // namespace nvr::client::app
