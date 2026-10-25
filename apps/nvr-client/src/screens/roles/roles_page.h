#pragma once
// 사용자 · 권한 — 설정 작업 공간의 페이지 "roles"(objectName S12).
//   머리줄: 사용자 · 권한 · 알림 칩 · 저장 상태 · [되돌리기] [저장]
//   왼쪽: 사용자 목록(상태 · 잠금 해제 · 비밀번호 초기화) · 권한 프로파일 목록
//   가운데: 고른 프로파일의 전역 권한 · 카메라 권한 맵(지역 트리 · 그룹 · 카메라 × 10개 권한) · 정책(잠금 방식 포함)
//   오른쪽: 실효 권한 미리보기(사용자 × 카메라, 저장 전 변경 반영) · 저장하면 영향
// 저장은 확인 창을 거친다 — 권한이 줄어드는 변경이 하나라도 있으면 위험 확인(DangerConfirm: 사유 · 프로파일 이름).
// 서버 판정: 사용자 JSON 에 잠금 상태가 없으면 잠금 해제는, 프로파일 JSON 에 잠금 정책이 없으면 잠금 방식 · 유휴 잠금 · 근무 시간은
// 서버 준비 중이다(서버가 모르는 키를 조용히 버리므로 보내지 않는다).
#include <QList>
#include <QString>
#include <QVariantMap>
#include <QWidget>
#include <nlohmann/json.hpp>

#include "screens/roles/roles_logic.h"

class QCheckBox;
class QComboBox;
class QDialog;
class QFrame;
class QGridLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;

namespace nvr::client::net {
class RestClient;
class SessionManager;
}  // namespace nvr::client::net

namespace nvr::client::ui::kit {
class DangerConfirm;
class ScreenState;
}  // namespace nvr::client::ui::kit

namespace nvr::client::screens::roles {

class RolesPage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    net::SessionManager* session = nullptr;  // role.manage · user.manage 권한. 없으면 보지 않는다.
  };

  explicit RolesPage(Deps deps, QWidget* parent = nullptr);

  void reload();
  // 바꾼 것이 있으면 무시한다
  void selectRole(const QString& id);
  void selectUser(const QString& id);
  QString role() const { return draft_.id; }
  QString user() const { return user_; }

  const RoleDraft& draft() const { return draft_; }
  const QList<MatrixRow>& rows() const { return rows_; }
  QList<Change> changes() const;
  int dirtyCount() const { return changes().size(); }
  bool readOnly() const;
  bool lockPolicyPending() const;
  bool lockStatePending() const;

  void cycle(int row, int bit);
  void revert();
  // 확인 창(권한 축소가 있으면 DangerConfirm)을 연다. 돌려준 창은 닫힐 때 스스로 지워진다.
  QDialog* askSave();
  QDialog* askUnlock();
  QDialog* askReset();

 signals:
  void notice(const QString& text);

 protected:
  void showEvent(QShowEvent* event) override;

 private:
  QWidget* buildToolbar();
  QWidget* buildFailBand();
  QWidget* buildLeft(QWidget* parent);
  QWidget* buildCenter(QWidget* parent);
  QWidget* buildRight(QWidget* parent);
  QDialog* accountDialog(bool unlock);

  void applyLoaded();
  void fillUsers();
  void fillProfiles();
  void buildMatrix();
  void fillRole();
  void refreshMatrix();
  void refreshPreview();
  void refreshAccount();
  void refreshState();
  void save(const QString& reason);
  void showTempPassword(const QString& password);

  QList<RoleDraft> profilesOf(const QString& user) const;
  nlohmann::json userJson(const QString& id) const;
  nlohmann::json roleJson(const QString& id) const;
  QString roleName(const QString& id) const;
  int usersWithRole(const QString& id) const;

  Deps deps_;
  bool loaded_ = false;
  bool filling_ = false;
  bool saving_ = false;
  int generation_ = 0;
  int outstanding_ = 0;
  nlohmann::json roles_ = nlohmann::json::array();
  nlohmann::json users_ = nlohmann::json::array();
  nlohmann::json regions_, groups_, cameras_;
  QList<MatrixRow> rows_;
  RoleDraft base_, draft_;
  QString user_;
  QString fail_reason_;
  bool unlock_missing_ = false;  // 잠금 해제 요청이 404 · 405 · 501 로 끝났다

  QLabel* notice_ = nullptr;
  QLabel* status_ = nullptr;
  QPushButton* revert_ = nullptr;
  QPushButton* save_ = nullptr;
  QFrame* fail_band_ = nullptr;
  QLabel* fail_text_ = nullptr;
  ui::kit::ScreenState* state_ = nullptr;

  QLabel* user_count_ = nullptr;
  ui::kit::ScreenState* users_state_ = nullptr;
  QListWidget* users_list_ = nullptr;
  QLabel* acct_name_ = nullptr;
  QLabel* acct_status_ = nullptr;
  QPushButton* unlock_ = nullptr;
  QPushButton* reset_ = nullptr;
  QWidget* acct_pending_ = nullptr;
  QListWidget* profiles_list_ = nullptr;

  QLabel* role_name_ = nullptr;
  QLabel* role_meta_ = nullptr;
  QLabel* auditor_note_ = nullptr;
  QList<QCheckBox*> globals_;
  QWidget* matrix_ = nullptr;
  QGridLayout* matrix_grid_ = nullptr;
  QList<QList<QPushButton*>> cells_;
  QComboBox* range_ = nullptr;
  QSpinBox* ptz_ = nullptr;
  QSpinBox* sessions_ = nullptr;
  QLineEdit* ips_ = nullptr;
  QComboBox* hours_ = nullptr;
  QComboBox* lock_ = nullptr;
  QComboBox* idle_ = nullptr;
  QWidget* lock_pending_ = nullptr;

  QComboBox* pv_user_ = nullptr;
  QComboBox* pv_camera_ = nullptr;
  QList<QLabel*> pv_marks_, pv_srcs_;
  QLabel* impact_ = nullptr;
  QLabel* cut_ = nullptr;
};

}  // namespace nvr::client::screens::roles
