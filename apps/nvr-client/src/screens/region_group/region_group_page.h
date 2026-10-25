#pragma once
// 지역 · 그룹 — 설정 작업 공간의 페이지 "region_group"(objectName S11).
//   머리줄: 지역 · 그룹 · 저장 상태(✓ 저장됨 · 저장 중 · ✕ 저장 안 됨 · 읽기 전용) · ?
//   저장 실패 띠: 무엇 → 어디 · 원인 · 시각 + [다시 시도] [변경 버리기]
//   지역 트리(끌어 옮기기 · 순서 · [+ 하위 지역]) | 그룹(끌어 배정 · 순서 · [+ 그룹] · [카메라 배정…]) | 미배치 카메라 | 지역 상세
//   (이름 · 카메라 수 · 권한 규칙 · 이 지역의 카메라 [다른 지역으로]) · [지역 삭제](위험 확인 — 안에 있는 것을 상위로 옮기고 삭제).
// 바꾼 것은 곧바로 서버에 보낸다(요청 여러 개면 차례로). 실패하면 남은 요청을 들고 띠를 보이고, 충돌(409)이면 최신을 다시 받는다.
// 서버에 없는 것(지역 유형 · 평면도 · 옮기기 전 볼 수 있는 사람 계산)은 "서버 준비 중" 으로 보인다.
#include <functional>

#include <QDateTime>
#include <QSet>
#include <QString>
#include <QVariantMap>
#include <QWidget>
#include <nlohmann/json.hpp>

#include "net/rest_client.h"
#include "screens/region_group/region_group_logic.h"

class QComboBox;
class QDialog;
class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidgetItem;
class QVBoxLayout;

namespace nvr::client::net {
class SessionManager;
}  // namespace nvr::client::net

namespace nvr::client::ui::kit {
class DangerConfirm;
class ScreenState;
}  // namespace nvr::client::ui::kit

namespace nvr::client::screens::region_group {

class DropTree;

class RegionGroupPage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    net::SessionManager* session = nullptr;  // 권한(region · group · camera.manage). 없으면 보지 않는다.
  };

  explicit RegionGroupPage(Deps deps, QWidget* parent = nullptr);
  ~RegionGroupPage() override;

  // 지역 · 그룹 · 카메라 · 역할을 다시 받는다(고른 지역 · 그룹은 그대로)
  void reload();

  const RegionIndex& regions() const { return index_; }
  const QList<Camera>& cameras() const { return cameras_; }
  const QList<Group>& groups() const { return groups_; }
  QString selectedRegion() const { return region_; }
  QString selectedGroup() const { return group_; }
  void selectRegion(const QString& id);
  void selectGroup(const QString& id);
  bool busy() const { return busy_; }
  bool saveFailed() const { return !pending_.isEmpty(); }
  bool canEditRegions() const;
  bool canEditGroups() const;
  bool canMoveCameras() const;

  // 동작 — 버튼 · 끌어 놓기 · 키가 이것을 부른다(바쁘거나 실패한 변경이 남았으면 무시)
  void addRegion();  // 고른 지역 아래(없으면 최상위)에 "새 지역"
  void renameRegion(const QString& id, const QString& name);
  void moveRegion(const QString& id, const QString& new_parent, const QString& before);
  // 카메라를 다른 지역으로(빈 값 = 미배치) — 확인 창. target 이 비고 pick 이면 고른 지역을 처음 값으로.
  QDialog* askMoveCamera(const QString& camera, const QString& target);
  ui::kit::DangerConfirm* askDeleteRegion();
  void addGroup();
  void renameGroup(const QString& id, const QString& name);
  void moveGroup(const QString& id, const QString& before);
  void addToGroup(const QString& group, const QString& camera);
  void removeFromGroup(const QString& group, const QString& camera);
  QDialog* askGroupMembers();
  ui::kit::DangerConfirm* askDeleteGroup();
  void retry();
  void discard();

 signals:
  void intentRequested(const QString& id, const QVariantMap& args);
  void notice(const QString& text);

 protected:
  void showEvent(QShowEvent* event) override;

 private:
  QWidget* buildToolbar();
  QWidget* buildFailBand();
  QWidget* buildBody();
  QWidget* buildRegionColumn(QWidget* parent);
  QWidget* buildGroupColumn(QWidget* parent);
  QWidget* buildUnassignedColumn(QWidget* parent);
  QWidget* buildDetail(QWidget* parent);

  // 요청을 차례로 보낸다. 마지막 응답 본문을 done 에 준다(새로 만든 id 고르기).
  void run(QList<Op> ops, const QString& label, std::function<void(const nlohmann::json&)> done = {});
  void step();
  void finishLoad();
  void rebuildRegions();
  void rebuildGroups();
  void rebuildUnassigned();
  void refreshDetail();
  void refreshState();
  bool regionDrop(QChar kind, const QString& id, QTreeWidgetItem* target, int where, bool drop);
  bool groupDrop(QChar kind, const QString& id, QTreeWidgetItem* target, int where, bool drop);
  bool unassignedDrop(QChar kind, const QString& id, bool drop);
  const Camera* camera(const QString& id) const;
  const Group* group(const QString& id) const;
  QString regionLabel(const QString& id) const;  // "본관동 › 정문" · 빈 값 = "미배치"
  QString cameraName(const QString& id) const;

  Deps deps_;
  RegionIndex index_;
  QList<Region> region_list_;
  QList<Camera> cameras_;
  QList<Group> groups_;
  nlohmann::json roles_;
  int roles_status_ = 0;  // GET /roles 의 HTTP 상태(0 = 아직 · 연결 실패)
  QString region_, group_;
  QString name_region_;  // 이름 칸이 보이는 지역 — 칸을 떠날 때 이 지역에 저장한다
  QSet<QString> collapsed_;  // 접은 지역 · 그룹(다시 그려도 유지)
  int generation_ = 0;
  int waiting_ = 0;
  bool loaded_ = false;
  bool filling_ = false;  // 트리 · 칸을 채우는 중 — 바뀜 신호를 사용자 편집으로 보지 않는다
  net::ApiResult load_regions_, load_cameras_, load_groups_, load_roles_;
  // 보내는 중 · 실패해 남은 요청
  bool busy_ = false;
  QList<Op> pending_;
  QString pending_label_;
  std::function<void(const nlohmann::json&)> pending_done_;
  QString fail_reason_;
  QDateTime fail_at_, saved_at_;
  QString select_after_region_, select_after_group_;

  QLabel* status_ = nullptr;
  QFrame* fail_band_ = nullptr;
  QLabel* fail_what_ = nullptr;
  QLabel* fail_text_ = nullptr;
  ui::kit::ScreenState* state_ = nullptr;
  DropTree* region_tree_ = nullptr;
  DropTree* group_tree_ = nullptr;
  DropTree* unassigned_ = nullptr;
  QWidget* unassigned_column_ = nullptr;
  QLabel* unassigned_count_ = nullptr;
  QPushButton* add_region_ = nullptr;
  QPushButton* add_group_ = nullptr;
  QPushButton* members_ = nullptr;
  QPushButton* delete_group_ = nullptr;
  QPushButton* assign_ = nullptr;
  ui::kit::ScreenState* detail_state_ = nullptr;
  QLabel* detail_name_ = nullptr;
  QLabel* detail_path_ = nullptr;
  QPushButton* delete_region_ = nullptr;
  QLineEdit* name_edit_ = nullptr;
  QComboBox* type_ = nullptr;
  QLabel* count_ = nullptr;
  QLabel* rules_ = nullptr;
  QPushButton* rules_link_ = nullptr;
  QWidget* cams_box_ = nullptr;
  QVBoxLayout* cams_ = nullptr;
};

}  // namespace nvr::client::screens::region_group
