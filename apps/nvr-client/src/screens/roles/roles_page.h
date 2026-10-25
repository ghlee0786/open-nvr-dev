#pragma once
// 사용자 · 권한 — 설정 작업 공간의 페이지 "roles"(objectName S12). 캔버스 docs/designs/wireframes/Roles.dc.html.
//   머리줄: 사용자 · 권한 ? · 알림 칩(✓ 적용됨 …) · 늘림 · [저장 안 됨 · n건] [되돌리기] [저장](깨끗하면 비활성 [저장] 만)
//   왼쪽: 사용자 목록(추가 · 상태) · 고른 사용자(잠금 해제 · 비밀번호 초기화 · 편집) · 권한 프로파일 목록
//   가운데: 고른 프로파일의 전역 권한 · 카메라 권한 맵(지역 트리 · 그룹 · 카메라 × 10개 권한, 범례) · 정책(잠금 방식 포함)
//   오른쪽: 실효 권한 미리보기(사용자 × 카메라 구획, 저장 전 변경 반영) · 저장하면 영향
// 캔버스 핸들러와 같은 상태 전환: 칸 누름(없음 → 허용 → 거부, 알림 지움) · 되돌리기(알림 지움) · 저장 → 확인 창(S12-07) → 적용
// (권한이 줄면 위험 확인 DangerConfirm 이 2단계) → 알림 "적용됨 · …" · 잠금 해제 / 비밀번호 초기화 → 본인 확인 체크 + 사유 →
// 잠금 해제됨 · 방금 / 임시 비밀번호 창(한 번만). 미리보기 사용자 · 카메라 고르기.
// 화면 상태: 불러오는 중 · 빈 상태 · 오류 · 권한 없음 · 서버 전환 중(변경 잠김 · 전환 뒤 다시 보냄) · 저장 실패(변경 유지 띠).
// 서버 판정: 사용자 JSON 에 잠금 상태가 없으면 잠금 해제는, 프로파일 JSON 에 잠금 정책이 없으면 잠금 방식 · 유휴 잠금 · 근무 시간은
// 서버 준비 중이다(서버가 모르는 키를 조용히 버리므로 보내지 않는다). 열린 영상 세션 목록은 REST 계약이 없어 수를 보이지 않는다.
#include <QList>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QWidget>
#include <nlohmann/json.hpp>

#include "net/session_manager.h"
#include "screens/roles/roles_logic.h"

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QDialog;
class QFrame;
class QGridLayout;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QScrollArea;
class QSpinBox;

namespace nvr::client::net {
class RestClient;
}  // namespace nvr::client::net

namespace nvr::client::ui::kit {
class DangerConfirm;
class ScreenState;
}  // namespace nvr::client::ui::kit

namespace nvr::client::screens::roles {

class PermCell;
class StatusMark;

class RolesPage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    net::SessionManager* session = nullptr;  // role.manage · user.manage 권한 · 서버 전환. 없으면 보지 않는다.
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
  bool switching() const { return switching_; }
  QString noticeText() const;

  // 캔버스 c.cycle — 없음 → 허용 → 거부 → 없음, 알림을 지운다
  void cycle(int row, int bit);
  // 캔버스 revert — 편집본을 저장된 값으로, 알림을 지운다
  void revert();
  // 캔버스 openSave — 확인 창(S12-07)을 연다. 권한이 줄어드는 변경이면 [적용] 이 위험 확인(S12-07-danger)을 연다.
  // 돌려준 창은 닫힐 때 스스로 지워진다.
  QDialog* askSave();
  // 캔버스 openUnlock · openReset — 본인 확인 체크 + 사유 뒤 [잠금 해제] · [초기화]
  QDialog* askUnlock();
  QDialog* askReset();
  // [추가] · [편집] — 이름 · 프로파일(감사자는 다른 프로파일과 함께 줄 수 없다) · 활성
  QDialog* askAddUser();
  QDialog* askEditUser();
  // 임시 비밀번호 창(한 번만 보인다)
  void showTempPassword(const QString& username, const QString& password);
  // 캔버스 pc.pick — 실효 권한 미리보기 카메라(권한 맵 행 번호). 사람이 고른 뒤로는 프로파일을 바꿔도 그 카메라를 둔다.
  // 고르기 전에는 프로파일을 고를 때마다 그 프로파일에 자기 규칙(예외)이 있는 첫 카메라 — 캔버스 처음 = BulletCam1(재생 거부).
  void pickPreviewCamera(int row);
  int previewCamera() const { return pv_row_; }
  // 세션 상태(서버 전환 중이면 변경을 잠그고, 전환 뒤 실패한 저장을 다시 보낸다)
  void onSessionState(net::SessionManager::State state);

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
  QDialog* userDialog(bool create);
  QDialog* makeDialog(const QString& object_name, const QString& title, int width, QHBoxLayout** head = nullptr);
  void askDanger();

  void applyLoaded();
  void fillUsers();
  void fillProfiles();
  void buildMatrix();
  void fillRole();
  void refreshMatrix();
  void refreshPreview();
  void showPreviewCamera(int row);
  int defaultPreviewCamera() const;
  void refreshAccount();
  void refreshState();
  void setNotice(const QString& text);
  void clearNotice();
  void save(const QString& reason);

  QList<RoleDraft> profilesOf(const QString& user) const;
  nlohmann::json userJson(const QString& id) const;
  nlohmann::json roleJson(const QString& id) const;
  QString roleName(const QString& id) const;
  QString rolesText(const nlohmann::json& user) const;
  int usersWithRole(const QString& id) const;
  bool canManageUsers() const;

  Deps deps_;
  bool loaded_ = false;
  bool filling_ = false;
  bool saving_ = false;
  bool switching_ = false;
  bool resend_ = false;  // 서버 전환 때문에 실패한 저장 — 전환 뒤 다시 보낸다
  QString resend_reason_;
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
  QSet<QString> just_unlocked_;  // 이 화면에서 방금 푼 계정(캔버스 "잠금 해제됨 · 방금")
  int pv_row_ = -1;
  bool pv_auto_ = true;  // 미리보기 카메라를 아직 사람이 고르지 않았다

  StatusMark* notice_ = nullptr;
  StatusMark* status_ = nullptr;
  QPushButton* revert_ = nullptr;
  QPushButton* save_ = nullptr;
  QFrame* fail_band_ = nullptr;
  QLabel* fail_text_ = nullptr;
  ui::kit::ScreenState* state_ = nullptr;

  QLabel* user_count_ = nullptr;
  QPushButton* add_user_ = nullptr;
  ui::kit::ScreenState* users_state_ = nullptr;
  QListWidget* users_list_ = nullptr;
  QLabel* acct_name_ = nullptr;
  QLabel* acct_id_ = nullptr;
  StatusMark* acct_status_ = nullptr;
  QPushButton* unlock_ = nullptr;
  QPushButton* reset_ = nullptr;
  QPushButton* edit_ = nullptr;
  QWidget* acct_pending_ = nullptr;
  QListWidget* profiles_list_ = nullptr;

  QLabel* role_name_ = nullptr;
  QLabel* role_meta_ = nullptr;
  QLabel* auditor_note_ = nullptr;
  QList<QCheckBox*> globals_;
  QWidget* matrix_ = nullptr;
  QGridLayout* matrix_grid_ = nullptr;
  QScrollArea* matrix_scroll_ = nullptr;
  QList<QList<PermCell*>> cells_;
  QComboBox* range_ = nullptr;
  QSpinBox* ptz_ = nullptr;
  QSpinBox* sessions_ = nullptr;
  QLineEdit* ips_ = nullptr;
  QComboBox* hours_ = nullptr;
  QComboBox* lock_ = nullptr;
  QComboBox* idle_ = nullptr;
  QWidget* lock_pending_ = nullptr;

  QComboBox* pv_user_ = nullptr;
  QFrame* pv_seg_ = nullptr;
  QButtonGroup* pv_group_ = nullptr;
  QComboBox* pv_camera_ = nullptr;
  QList<StatusMark*> pv_marks_;
  QList<QLabel*> pv_srcs_;
  QLabel* impact_ = nullptr;
  QLabel* cut_ = nullptr;
};

}  // namespace nvr::client::screens::roles
