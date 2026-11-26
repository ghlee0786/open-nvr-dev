// 설정 백업(V7a · PRD R21.8) — 설정 › 시스템 › 「설정 백업」. system.config 가 있을 때만 설정 목록에 생기고 로그아웃하면 빠진다.
//   POST /api/v1/system/config-backup {password} → 파일(application/octet-stream, Content-Disposition 의 이름 nvr-config-<node>-<UTC>.ncb).
//   파일은 사용자가 고른 곳에만 쓴다(QSaveFile — 실패 · 취소면 임시 파일을 남기지 않는다). 비밀번호는 보낸 뒤 입력란에서 지운다.
//   복원(POST /system/config-restore)은 다음 카드(V7b).
#pragma once

#include <functional>

#include <QWidget>

class QComboBox;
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
  // V7b 복원 — 파일 고르기 · 조건이 바뀌면 다시 미리 봐야 함 · dry_run(미리 보기) 또는 실제 복원
  void pickRestoreFile();
  void restoreInputsChanged();
  void sendRestore(bool dry_run);
  // 미리 본 뒤 남긴 두 비밀번호를 지운다 — 취소 · 조건(모드 · 파일) 바꿈 · 화면 닫힘(로그아웃 때도 먼저 숨긴다)
  void clearRestoreSecrets();

 protected:
  void hideEvent(QHideEvent* event) override;

 private:

  Deps deps_;
  QLineEdit* password_ = nullptr;
  QLineEdit* confirm_ = nullptr;
  QPushButton* backup_ = nullptr;
  QLabel* status_ = nullptr;
  QByteArray restore_file_;  // 고른 백업 파일(메모리에만)
  QString restore_name_;
  bool previewed_ = false;   // 지금 조건으로 미리 봤다 — [복원] 은 이때만
  QLabel* restore_name_label_ = nullptr;
  QLineEdit* restore_password_ = nullptr;
  QLineEdit* restore_current_ = nullptr;
  QComboBox* restore_mode_ = nullptr;
  QPushButton* restore_preview_ = nullptr;
  QPushButton* restore_apply_ = nullptr;
  QLabel* restore_summary_ = nullptr;
};

}  // namespace nvr::client::screens::storage_cluster
