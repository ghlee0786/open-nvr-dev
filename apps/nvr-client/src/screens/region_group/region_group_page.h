#pragma once
// 지역 · 그룹 — 설정 작업 공간의 페이지 "region_group"(objectName S11). 캔버스 docs/designs/wireframes/RegionGroup.dc.html.
//   머리줄: 지역 · 그룹 · ? · (마법사면 "카메라 추가 3/5") · 저장 상태(✓ 저장됨 · ⟳ 저장 중 · ✕ 저장 안 됨 · ⟳ 서버 전환 중 ·
//           읽기 전용) · (마법사면 [이전] [다음: 녹화 설정])
//   저장 실패 띠: ✕ 저장 실패 · 무엇 → 어디 · 원인 · 시각 · ? + [다시 시도] [변경 버리기]
//   지역 트리([유형] 이름 · 하위 포함 카메라 수 · 끌어 옮기기 · [+ 하위 지역]) | 그룹(이름 · 설명 · 끌어 배정 · [+ 그룹])
//   | 미배치 카드(IP · 조사 실패 · 제안 칩 + [제안대로]) | 지역 상세([유형] 이름 · 경로 · [지역 삭제] · 이름 · 유형 · 카메라 수 ·
//   평면도 · 권한 규칙 · 이 지역의 카메라 [다른 지역으로])
//   카메라 이동 확인 창(− 볼 수 없게 됨 · + 새로 볼 수 있음 · = 그대로) · 지역 삭제 확인 창(안에 있는 것 · 옮길 곳 · 권한 규칙 ·
//   볼 수 있는 사람 · 평면도 · "되돌릴 수 없음" 체크 → [옮기고 삭제]).
// 바꾼 것은 곧바로 서버에 보낸다(요청 여러 개면 차례로). 실패하면 남은 요청을 들고 띠를 보이고, 트리 · 그룹 · 미배치에는 실패한
// 변경을 그대로 보인다(변경 유지 — 서버 값 위에 덮어 그림). 캔버스처럼 다른 편집은 계속 되고, 같은 대상의 같은 칸을 다시 바꾸면
// 실패한 변경은 새 변경으로 갈음. [변경 버리기] 는 서버 값으로 되돌린다. 충돌(409)이면 최신을 다시 받는다.
// 끌기의 대안(WCAG 2.5.7)은 각 열의 맥락 메뉴(오른쪽 단추 · 메뉴 키 · Shift+F10) — 캔버스에 없는 바닥 버튼을 두지 않는다.
// 서버 전환 중에는 변경을 잠그고, 응답 없음으로 실패한 변경은 전환이 끝나면 한 번 자동으로 다시 보낸다.
// 그룹 안의 그룹은 1단계(PRD 권한 범위 "그룹과 하위 그룹 1단계") — 서버 그룹 JSON 에 parent_id 가 있을 때만 끌어 넣는다.
// 서버가 아직 주지 않는 것(지역 type · map_name 필드, access-preview)은 "서버 준비 중" 으로 보인다.
#include <functional>

#include <QDateTime>
#include <QHash>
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
class QMenu;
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

// 카메라 추가 마법사(설정 페이지 discovery)가 등록을 마치고 보내는 settings.open {page: region_group} 을 듣고
// 지역 · 그룹을 3/5 단계로 연다(install.cpp 가 그 페이지의 intentRequested 에 이름으로 잇는다 — 다른 화면 코드를 모른 채).
class WizardEntry : public QObject {
  Q_OBJECT
 public:
  WizardEntry(std::function<void()> open, QObject* parent) : QObject(parent), open_(std::move(open)) {}

 public slots:
  void onIntent(const QString& id, const QVariantMap& args);

 private:
  std::function<void()> open_;
};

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
  bool saveFailed() const { return !failed_.isEmpty(); }
  int failedCount() const { return int(failed_.size()); }
  bool canEditRegions() const;
  bool canEditGroups() const;
  bool canMoveCameras() const;

  // 동작 — 버튼 · 끌어 놓기 · 키가 이것을 부른다(보내는 중 · 서버 전환 중이면 무시)
  void addRegion();  // 고른 지역 아래(없으면 최상위)에 "새 지역"
  void renameRegion(const QString& id, const QString& name);
  void moveRegion(const QString& id, const QString& new_parent, const QString& before);
  // 카메라를 다른 지역으로 — 확인 창. 옮길 곳은 굵은 이름(target, 빈 값 = 미배치).
  // choose = true([다른 지역으로])면 target 대신 defaultMoveTarget 으로 시작하고 [바꾸기] 로 목록을 연다.
  QDialog* askMoveCamera(const QString& camera, const QString& target, bool choose = false);
  // 지역 삭제 확인 창(S11-05) — 사유를 적고 "되돌릴 수 없음을 확인했습니다" 를 체크해야 [옮기고 삭제] 가 켜진다(공통 규칙
  // 위험 동작: 영향 범위 + 사유 + 2차 확인 + 감사). 사유는 DELETE 본문 {reason} 으로 보내 서버가 감사에 남긴다.
  QDialog* askDeleteRegion();
  void setRegionType(const QString& id, const QString& code);
  // 미배치 카메라를 제안된 지역으로(미배치 → 지역은 볼 수 있는 사람이 늘기만 해 확인 없이 보낸다)
  void acceptSuggestion(const QString& camera);
  // 카메라 추가 마법사 3/5 단계로 열렸는가 — 머리줄에 단계 칩 · [이전] · [다음: 녹화 설정]
  void setWizard(bool on);
  bool wizard() const { return wizard_; }
  // 서버 전환 중(세션 Reconnecting) — 변경을 잠그고, 끝나면 응답 없음으로 실패한 변경을 한 번 다시 보낸다
  void setSwitching(bool on);
  bool switching() const { return switching_; }
  void addGroup();
  void renameGroup(const QString& id, const QString& name);
  void moveGroup(const QString& id, const QString& before);
  // 그룹을 다른 그룹 안(하위 그룹 1단계)이나 최상위(빈 값)로 — before 앞(빈 값 = 끝)
  void nestGroup(const QString& id, const QString& parent, const QString& before);
  bool groupNestingSupported() const { return groups_nested_; }
  void addToGroup(const QString& group, const QString& camera);
  void removeFromGroup(const QString& group, const QString& camera);
  QDialog* askGroupMembers();
  ui::kit::DangerConfirm* askDeleteGroup();
  void retry();
  void discard();
  // 열의 맥락 메뉴(끌기 · 바닥 버튼 대신). item 이 null 이면 빈 곳. 보일 것이 없으면 null. 부른 쪽이 띄운다.
  QMenu* contextMenu(DropTree* tree, QTreeWidgetItem* item);

 signals:
  void intentRequested(const QString& id, const QVariantMap& args);
  void notice(const QString& text);

 protected:
  void showEvent(QShowEvent* event) override;
  // 세 열의 키 — Delete(지역 · 그룹 삭제 / 그룹에서 빼기) · Enter(미배치 제안대로) · Ctrl+Enter(다른 지역으로 · 고른 지역에
  // 배치 · 카메라 배정). 맥락 메뉴의 주요 동작과 같다.
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  QWidget* buildToolbar();
  QWidget* buildFailBand();
  QWidget* buildBody();
  QWidget* buildRegionColumn(QWidget* parent);
  QWidget* buildGroupColumn(QWidget* parent);
  QWidget* buildUnassignedColumn(QWidget* parent);
  QWidget* buildDetail(QWidget* parent);

  // 요청을 차례로 보낸다. 마지막 응답 본문을 done 에 준다(새로 만든 id 고르기).
  // label 은 띠에 보이는 짧은 글("BulletCam1 → 별관동"), full 은 툴팁(전체 경로).
  void run(QList<Op> ops, const QString& label, std::function<void(const nlohmann::json&)> done = {}, const QString& full = {});
  void step();
  // 보낼 묶음 하나(지역 삭제처럼 요청 여러 개가 한 변경). 실패하면 원인 · 시각과 함께 failed_ 에 남는다.
  struct Batch {
    QList<Op> ops;
    QString label;
    QString full;
    std::function<void(const nlohmann::json&)> done;
    QString reason;
    int status = -1;  // 실패한 요청의 HTTP 상태(0 = 응답 없음)
    QDateTime at;
  };
  void finishLoad();
  // 서버 JSON(load_*) 위에 실패해 남은 변경을 덮어 지역 · 카메라 · 그룹을 만든다
  void applyModel();
  // 고른 지역 · 그룹을 맞추고 세 열 · 상세를 다시 그린다
  void redraw();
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
  QString shortPath(const QString& id) const;    // 마지막 두 단계("정문 › 101호") · 빈 값 = "미배치"
  QString regionName(const QString& id) const;   // 이름만("별관동") · 빈 값 = "미배치"
  // access-preview 를 받는다. guard 가 사라졌으면 부르지 않는다. 서버에 없으면(404 · 405 · 501) Pending.
  enum class PreviewState { Ready, Pending, Failed };
  void fetchPreview(const QString& path, QObject* guard,
                    std::function<void(PreviewState, const AccessPreview&, const QString& reason)> done);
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
  bool types_supported_ = false;  // 지역 JSON 에 type 이 있다
  bool maps_supported_ = false;   // 지역 JSON 에 map_name 이 있다
  bool groups_nested_ = false;    // 그룹 JSON 에 parent_id 가 있다(하위 그룹 1단계)
  QHash<QString, int> server_order_;  // 카메라의 서버 목록 순서(미배치 카드는 이 순서 — 캔버스처럼 새로 등록한 것이 위)
  bool wizard_ = false;
  bool switching_ = false;
  bool auto_retried_ = false;  // 전환 뒤 자동 다시 보내기는 실패 1건에 한 번
  net::ApiResult load_regions_, load_cameras_, load_groups_, load_roles_;
  // 보내는 중(queue_ 맨 앞) · 실패해 남은 변경
  bool busy_ = false;
  bool reload_after_ = false;  // 이번 보내기에서 서버가 바뀐 것이 있다 — 끝나면 다시 받는다
  QList<Batch> queue_;
  QList<Batch> failed_;
  QDateTime saved_at_;  // 서버와 맞춘 시각(처음 불러온 때 · 마지막 저장)
  QString select_after_region_, select_after_group_;
  bool focus_name_after_ = false;  // 새로 만든 지역 — 다시 받은 뒤 이름 칸에 포커스

  QLabel* status_ = nullptr;
  QLabel* wizard_chip_ = nullptr;
  QPushButton* prev_ = nullptr;
  QPushButton* next_ = nullptr;
  QLabel* detail_type_ = nullptr;
  QLabel* map_ = nullptr;
  QPushButton* map_link_ = nullptr;
  QFrame* fail_band_ = nullptr;
  QLabel* fail_what_ = nullptr;
  QLabel* fail_text_ = nullptr;
  QPushButton* retry_ = nullptr;
  QPushButton* discard_ = nullptr;
  ui::kit::ScreenState* state_ = nullptr;
  DropTree* region_tree_ = nullptr;
  DropTree* group_tree_ = nullptr;
  DropTree* unassigned_ = nullptr;
  QWidget* unassigned_column_ = nullptr;
  QLabel* unassigned_count_ = nullptr;
  QPushButton* add_region_ = nullptr;
  QPushButton* add_group_ = nullptr;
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
