// 설정 백업(V7a · PRD R21.8) — 설정 › 시스템 › 「설정 백업」. system.config 가 있을 때만 설정 목록에 생기고 로그아웃하면 빠진다.
//   POST /api/v1/system/config-backup {password} → 파일(application/octet-stream, Content-Disposition 의 이름 nvr-config-<node>-<UTC>.ncb).
//   파일은 사용자가 고른 곳에만 쓴다(QSaveFile — 실패 · 취소면 임시 파일을 남기지 않는다). 비밀번호는 보낸 뒤 입력란에서 지운다.
//   복원(POST /system/config-restore)은 다음 카드(V7b).
#pragma once

#include <functional>

#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;

namespace nvr::client::net {
class RestClient;
}

namespace nvr::client::screens::storage_cluster {

class ConfigBackupPage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    // 저장할 곳을 묻는다(비면 파일 대화 상자). 빈 문자열 = 취소.
    std::function<QString(const QString& suggested)> save_path;
    // 복원할 백업 파일을 고른다(비면 파일 대화 상자). 빈 문자열 = 취소. (V7b)
    std::function<QString()> open_path;
    // 되돌릴 수 없는 복원을 하기 전에 묻는다(비면 QMessageBox). true = 복원 (V7b)
    std::function<bool(const QString& text)> confirm;
  };

  explicit ConfigBackupPage(Deps deps, QWidget* parent = nullptr);

 signals:
  void notice(const QString& text);

 private:
  void refreshButton();
  void backup();

  Deps deps_;
  QLineEdit* password_ = nullptr;
  QLineEdit* confirm_ = nullptr;
  QPushButton* backup_ = nullptr;
  QLabel* status_ = nullptr;
};

}  // namespace nvr::client::screens::storage_cluster
