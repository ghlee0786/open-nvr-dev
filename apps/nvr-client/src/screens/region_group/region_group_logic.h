#pragma once
// 지역 · 그룹 화면의 순수 계산 — 서버 JSON(GET /regions · /groups · /cameras) → 트리 색인 · 카메라 수 · 경로 ·
// 끌어 옮기기 결과(바뀌는 행만 PUT) · 지역 삭제 계획(안에 있는 것을 상위로 옮긴 뒤 DELETE).
// 요청은 Op 목록으로만 만들고 보내는 것은 화면이 한다 — 시험이 서버 없이 결과를 본다.
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>
#include <nlohmann/json.hpp>

namespace nvr::client::screens::region_group {

struct Region {
  QString id, parent, name;
  int sort = 0;
};

struct Camera {
  QString id, name, host, region, probe_state;
};

struct Group {
  QString id, name;
  int sort = 0;
  QStringList members;
};

QList<Region> regionsFromJson(const nlohmann::json& j);
QList<Camera> camerasFromJson(const nlohmann::json& j);
QList<Group> groupsFromJson(const nlohmann::json& j);

// 요청 하나. body 가 null 이면 본문 없이 보낸다.
struct Op {
  QByteArray method;
  QString path;
  nlohmann::json body;
};

class RegionIndex {
 public:
  RegionIndex() = default;
  explicit RegionIndex(const QList<Region>& regions);

  const Region* find(const QString& id) const;
  // 바로 아래 지역(sort → 이름 → id 순). "" = 최상위. 부모가 없어진 지역은 최상위로 본다.
  QStringList children(const QString& id) const;
  // 자기 포함 하위 전체
  QStringList subtree(const QString& id) const;
  // 최상위 → 자신 이름
  QStringList pathNames(const QString& id) const;
  // 옮길 수 있나 — 새 부모가 있고(""=최상위) 자기 · 하위가 아니다
  bool canMove(const QString& id, const QString& new_parent) const;
  bool isEmpty() const { return regions_.isEmpty(); }
  QStringList ids() const { return regions_.keys(); }

 private:
  QString effectiveParent(const Region& r) const;
  QMap<QString, Region> regions_;
};

// 이 지역에 바로 속한 카메라 수 · 하위 포함 수
int directCameraCount(const QList<Camera>& cameras, const QString& region);
int totalCameraCount(const RegionIndex& index, const QList<Camera>& cameras, const QString& region);
// 지역이 없거나(빈 값) 없는 지역을 가리키는 카메라 = 미배치
QList<Camera> unassignedCameras(const RegionIndex& index, const QList<Camera>& cameras);

// 지역 id 를 new_parent 아래 before 앞(빈 값 = 끝)에 둔다. 형제 sort 를 0,1,2… 로 다시 매기고 바뀐 행만 PUT.
// 옮길 수 없으면 빈 목록.
QList<Op> moveRegionOps(const RegionIndex& index, const QString& id, const QString& new_parent, const QString& before);
// 그룹 순서도 같은 방식(그룹은 한 단계뿐)
QList<Op> moveGroupOps(const QList<Group>& groups, const QString& id, const QString& before);

// 지역 삭제 계획 — 바로 아래 지역 · 카메라를 상위(최상위면 미배치)로 옮기고 지운다.
struct DeletePlan {
  QString parent;      // 옮길 곳("" = 최상위 · 카메라는 미배치)
  QStringList regions;  // 옮길 바로 아래 지역
  QStringList cameras;  // 옮길 바로 속한 카메라
  int subtree_regions = 0;  // 하위 지역 전체 수(자기 제외)
  int subtree_cameras = 0;  // 하위 포함 카메라 수
  QList<Op> ops;
};
DeletePlan deletePlan(const RegionIndex& index, const QList<Camera>& cameras, const QString& id);

// 역할 목록(GET /roles)에서 scope(region · group) · target 을 범위로 쓰는 카메라 규칙 수
int ruleCount(const nlohmann::json& roles, const char* scope, const QString& target);

}  // namespace nvr::client::screens::region_group
