#pragma once
// E-map(S17)의 순수 계산 — 서버 JSON → 지도 · 카메라 위치 · 상태 · 핫스팟 · 저장 요청(Op).
//   지도 = 지역 노드(GET /api/v1/regions — 지역 트리와 같은 계층, 설계 S17-01 "지역 노드별 평면도").
//   카메라 위치 = PRD 카메라 열 map_id(= 지역 id) · map_x · map_y(0~1, 평면도 왼쪽 위 기준) — PUT /api/v1/cameras/{id}.
//   평면도 이미지 · 방향 · 시야각 · 거리 · 하위 지역 핫스팟은 PRD 에 아직 없는 지도 API(kMapsEndpoints)로 받는다.
//   서버에 없으면(404 · 405 · 501) 화면은 그 부분만 "서버 준비 중" 으로 둔다.
// 요청은 Op 목록으로만 만들고 보내는 것은 화면이 한다 — 시험이 서버 없이 결과를 본다.
#include <optional>

#include <QList>
#include <QMap>
#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QString>
#include <QStringList>
#include <nlohmann/json.hpp>

#include "screens/region_group/region_group_logic.h"

namespace nvr::client::screens::emap {

using region_group::Op;
using region_group::Region;
using region_group::RegionIndex;

// 이 화면이 기다리는 지도 API(서버 준비 중 도움말 · 결정 기록에 같은 목록)
QStringList mapsEndpoints();
// 평면도 파일 상한(설계 S17-05: PNG · SVG ≤ 20 MB)
inline constexpr qint64 kMaxPlanBytes = 20LL * 1024 * 1024;
// 미확인 이벤트를 지도에 "이벤트" 로 두는 시간
inline constexpr qint64 kEventHoldUs = 10LL * 60 * 1'000'000;

// 방향 · 시야각 · 거리(거리는 평면도 긴 변에 대한 비율). 지도 API 가 없으면 nullopt.
struct Cone {
  double dir_deg = 0;   // 0 = 오른쪽, 시계 방향
  double fov_deg = 60;
  double range = 0.12;
  friend bool operator==(const Cone&, const Cone&) = default;
};

struct MapCamera {
  QString id, name, region;
  QString description;         // PRD cameras.description(캔버스 목록 오른쪽 "101호" 같은 설치 자리)
  QString map;                 // 놓인 지도(지역 id). 비면 어느 지도에도 없음
  std::optional<QPointF> pos;  // 0~1
};

struct Hotspot {
  QString region;
  QRectF rect;  // 0~1
};

struct Plan {
  QString id;  // 지역 id
  bool has_image = false;
  QString image_type;
  QMap<QString, Cone> cones;  // 카메라 id → 부채꼴
  QList<Hotspot> hotspots;
};

QList<MapCamera> mapCamerasFromJson(const nlohmann::json& j);
// GET /api/v1/maps — 배열 또는 {"items":[…]}
QMap<QString, Plan> plansFromJson(const nlohmann::json& j);
nlohmann::json coneToJson(const QString& camera, const Cone& c);

// 상태(설계 S17-02: ● 정상 · ! 이벤트 · ✕ 끊김) + 알람(처리 안 된 알람 — 가장 앞선다)
enum class Status { Ok, Event, Offline, Alarm };
QString statusId(Status s);    // ok · event · offline · alarm
QString statusName(Status s);  // 정상 · 이벤트 · 끊김 · 알람
// 상태 기호 아이콘(ui/icons.h, 디자인 시스템 3절): record-fill(●) · flag-fill(이벤트) · x-circle-fill(✕) · diamond-fill(◆).
// 캔버스의 "!" 는 표기법 — 앱은 글꼴 글리프 대신 이 아이콘을 범례 · 목록 · 원 배지 · 이름표 · 미리보기에 같게 쓴다.
QString statusIconName(Status s);

// 카메라 상태 모음 — GET /events · /alarms 와 SSE(event · camera_state · alarm)를 받아 둔다.
class StatusBook {
 public:
  // GET /api/v1/events 응답(배열 또는 {"items":[…]}) — 지금까지 받은 이벤트를 바꾼다
  void setEvents(const nlohmann::json& j);
  void addEvent(const nlohmann::json& ev);  // SSE event · 이벤트 행
  // GET /api/v1/alarms 응답 — 열린 알람을 바꾼다
  void setAlarms(const nlohmann::json& j);
  void applyAlarm(const nlohmann::json& alarm);  // SSE alarm
  void applyCameraState(const nlohmann::json& data);  // SSE camera_state {camera, state}
  // GET /cameras 행의 conn_state(있으면) — 처음 상태
  void setConnState(const QString& camera, const QString& state);

  Status status(const QString& camera, qint64 now_us) const;
  // 지금 이벤트 · 알람이면 유형 이름과 시각(없으면 빈 값 · 0)
  QString eventType(const QString& camera, qint64 now_us) const;
  qint64 eventAt(const QString& camera, qint64 now_us) const;

 private:
  struct Ev {
    QString camera, type, alarm;
    qint64 at_us = 0;
    bool acked = false;
  };
  const Ev* latest(const QString& camera, qint64 now_us) const;
  QMap<QString, Ev> events_;               // 이벤트 id → 행
  QMap<QString, QString> alarm_cameras_;   // 열린 알람 id → 카메라
  QSet<QString> offline_;
};

// 지도 계층 — 지역 색인 위에 경로 · 형제 · 하위 수
struct MapSummary {
  int cameras = 0;  // 하위 포함 카메라 수(지역 기준)
  int events = 0;   // 그중 이벤트 · 알람인 수
};
MapSummary summarize(const RegionIndex& index, const QList<MapCamera>& cameras, const StatusBook& book,
                     const QString& region, qint64 now_us);
// 이 지도에 보이는 카메라 — 이 지역에 속하거나 이 지도에 놓인 것(놓인 것 먼저, 그다음 이름 순)
QList<MapCamera> camerasOf(const QList<MapCamera>& cameras, const QString& map);
// 도구줄 층 단추: 부모(있으면) + 부모의 하위(자기 포함). 최상위면 최상위 전체 + 자기 하위.
QStringList siblingMaps(const RegionIndex& index, const QString& map);
// 이름표 · 목록의 짧은 이벤트 이름(캔버스 "모션") — 라이브 이름("모션 감지")에서 끝의 " 감지" 를 뗀다.
// 미리보기 상태 줄은 라이브와 같은 긴 이름을 쓴다(캔버스 "! 모션 감지 14:32:07 · 미확인").
QString shortEventName(const QString& name);
// 평면도 · 서버 핫스팟이 없는 지도의 하위 지역 상자(캠퍼스 보기).
//   full = 판에 놓인 카메라가 없음 → 판 전체를 줄마다 2개(5개부터 3개)로, 마지막 줄은 남은 상자가 채운다.
//   아니면 위쪽 60% 안에 줄마다 최대 3개(아래에 놓인 카메라 아이콘이 보이게).
QList<Hotspot> autoHotspots(const QStringList& children, bool full = false);

// 편집 초안 — 저장 전까지 화면에만 있다
struct Draft {
  QMap<QString, QPointF> moved;  // 카메라 → 이 지도의 새 위치
  QMap<QString, Cone> cones;     // 카메라 → 새 부채꼴(지도 API 가 있을 때만)
  QMap<QString, QRectF> hotspots;  // 하위 지역 → 새 영역(S17-05 하위 지역 그리기, 지도 API 가 있을 때만)
  QByteArray image;              // 새 평면도 파일(비면 그대로)
  QString image_type;            // image/png · image/svg+xml
  bool empty() const { return moved.isEmpty() && cones.isEmpty() && hotspots.isEmpty() && image.isEmpty(); }
  int count() const { return int(moved.size() + cones.size() + hotspots.size() + (image.isEmpty() ? 0 : 1)); }
};

// 저장 순서: 평면도 → 카메라 위치(PUT /cameras/{id} {map_id, map_x, map_y}) → 부채꼴 · 핫스팟(PUT /maps/{id}).
// 부채꼴 · 핫스팟은 이 지도의 기존 값에 초안을 덮은 전체를 보낸다(서버가 지도 단위로 바꾼다).
QList<Op> saveOps(const QString& map, const Draft& draft, const Plan* plan);
// 지도의 핫스팟 + 초안(같은 지역은 초안이 이긴다) — 서버 것 먼저, 그다음 새로 그린 것
QList<Hotspot> mergedHotspots(const Plan* plan, const Draft& draft);

// 평면도 파일 형식 — 이름 · 머리 바이트로 본다. 모르면 빈 값.
QString planType(const QString& file_name, const QByteArray& head);
// "21.0 MB"
QString megabytes(qint64 bytes);

}  // namespace nvr::client::screens::emap
