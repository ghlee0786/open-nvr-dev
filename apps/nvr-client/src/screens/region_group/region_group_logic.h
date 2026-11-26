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
  QString type;      // site · building · floor · zone · room (서버가 주면). 빈 값 = 없음
  QString map_name;  // 연결된 평면도 파일 이름(E-map). 빈 값 = 없음
};

struct Camera {
  QString id, name, host, region, probe_state;
  QString state;             // 연결 상태(streaming · connected · offline …). 빈 값 = 서버가 주지 않음
  QString suggested_region;  // 카메라가 알린 위치(ONVIF Scopes location)로 서버가 고른 지역. 빈 값 = 제안 없음
};

struct Group {
  QString id, name;
  int sort = 0;
  QStringList members;
  QString description;  // "정문 감시" 같은 짧은 설명
  QString parent;       // 상위 그룹 id(그룹 안의 그룹은 1단계까지 — PRD "그룹과 하위 그룹 1단계"). 빈 값 = 최상위
};

// 서버가 이 필드를 다루는가 — 지역 JSON 에 키가 하나라도 있으면(값이 null 이어도) 지원으로 본다
bool regionsHaveField(const nlohmann::json& j, const char* key);

// 지역 유형 — 서버 값(site …) ↔ 화면 글자(사이트 …) ↔ 배지 글자색 토큰
QStringList regionTypeCodes();                // site building floor zone room
QString regionTypeLabel(const QString& code);  // 모르는 값은 그대로(한국어로 온 값 포함)
QString regionTypeCode(const QString& label);  // 화면 글자 → 서버 값
QString regionTypeTone(const QString& label);  // 사이트 pu · 건물 ac · 층 okt · 구역 evt · 호실 tx2 · 카메라 tx3

// 연결 상태가 정상인가(영상을 받는 중)
bool cameraOnline(const QString& state);
// 카메라 이름이 이미 지역을 드러내는가 — 이름 첫 낱말이 경로의 어느 지역 이름의 앞부분이다("정문 PTZ-01" · "별관 BulletCam5")
bool cameraNameShowsRegion(const QString& name, const QStringList& path);

// 옮기기 전 볼 수 있는 사람 변화 — GET /cameras/{id}/access-preview?region_id= · GET /regions/{id}/access-preview
struct AccessPreview {
  struct Person {
    QString user, detail;  // detail = "관제요원 · 본관동 규칙"
  };
  QList<Person> lose, gain;
  // 수는 언제나 lose_count · gain_count(없는 옛 응답은 목록 길이). 이름을 볼 권한(user.manage · role.manage)이 없으면
  // 서버가 목록을 비우고 names_hidden 을 준다(PRD access-preview · R8.4)
  int lose_count = 0, gain_count = 0;
  bool names_hidden = false;
  int same = -1;  // 그대로 보는 사람 수(-1 = 모름)
  QString same_note;
};
AccessPreview accessPreviewFromJson(const nlohmann::json& j);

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
// 그룹 계층 — 하위 그룹은 1단계까지. 상위가 없거나 그 상위가 다시 하위 그룹이면(2단계 이상) 최상위로 본다.
QString groupParent(const QList<Group>& groups, const QString& id);
// 바로 아래 그룹(sort → 이름 순). "" = 최상위
QStringList groupChildren(const QList<Group>& groups, const QString& parent);
// id 를 new_parent 아래로 옮길 수 있나 — 새 상위는 최상위 그룹이고 자기가 아니며, id 에 하위 그룹이 없다(1단계)
bool canMoveGroup(const QList<Group>& groups, const QString& id, const QString& new_parent);
// 그룹 순서 · 상위 바꾸기(지역과 같은 방식: 형제 sort 를 다시 매기고 바뀐 행만 PUT, 상위가 바뀌면 parent_id)
QList<Op> moveGroupOps(const QList<Group>& groups, const QString& id, const QString& new_parent, const QString& before);
// 지금 상위 안에서 순서만
QList<Op> moveGroupOps(const QList<Group>& groups, const QString& id, const QString& before);
// 그룹 삭제 — 하위 그룹은 최상위 끝으로 올린 뒤 DELETE
QList<Op> deleteGroupOps(const QList<Group>& groups, const QString& id);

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

// [다른 지역으로] 의 처음 옮길 곳 — 지금 지역의 가장 위 조상부터 내려가며 형제가 있는 첫 단계에서 그 다음 형제(끝이면
// 앞 형제). 캔버스: 본관동 › 정문 › 101호 의 BulletCam1 → 별관동. 형제가 없으면 "" (미배치). 미배치 카메라면 fallback.
QString defaultMoveTarget(const RegionIndex& index, const QString& from, const QString& fallback);

// 저장에 실패해 남은 변경을 서버 JSON(GET 응답)에 덮어 화면에 보인다("변경 유지"). 다루는 것:
// PUT /regions/{id} · DELETE /regions/{id} · PUT /cameras/{id} · PUT /groups/{id} · PUT /groups/{id}/members · DELETE /groups/{id}.
// POST(새 지역 · 그룹)는 서버 id 가 없어 덮지 않는다.
void applyOps(const QList<Op>& ops, nlohmann::json* regions, nlohmann::json* cameras, nlohmann::json* groups);

// 역할 목록(GET /roles)에서 scope(region · group) · target 을 범위로 쓰는 카메라 규칙 수
int ruleCount(const nlohmann::json& roles, const char* scope, const QString& target);

}  // namespace nvr::client::screens::region_group
