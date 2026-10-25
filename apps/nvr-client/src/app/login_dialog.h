#pragma once
// 임시 로그인 대화 상자(서버 주소 · 사용자 · 비밀번호). 2차에서 로그인 화면(S0)으로 바뀐다.
#include <QDialog>
#include <QStringList>

class QLabel;
class QLineEdit;

namespace nvr::client::app {

class LoginDialog : public QDialog {
  Q_OBJECT
 public:
  explicit LoginDialog(QWidget* parent = nullptr);

  // 서버 주소는 쉼표로 여럿(이중화 노드)
  void setServers(const QStringList& servers);
  void setUser(const QString& user);
  // 빨간 안내 줄(빈 문자열이면 숨김)
  void setError(const QString& message);

  QStringList servers() const;
  QString user() const;
  QString password() const;

 private:
  QLineEdit* servers_;
  QLineEdit* user_;
  QLineEdit* password_;
  QLabel* error_;
};

// "a, b,,c" → ["a","b","c"]
QStringList splitServers(const QString& text);

// 처음 보는 서버 인증서 지문을 확인받는다(TOFU) — objectName "loginTrustFingerprint" 인 모달 질문. 믿으면 true.
bool confirmServerFingerprint(QWidget* parent, const QString& host_port, const QString& fingerprint);

}  // namespace nvr::client::app
