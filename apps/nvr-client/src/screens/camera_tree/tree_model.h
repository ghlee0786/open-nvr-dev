#pragma once
// 카메라 트리의 데이터 → 화면 행(순수 함수). 위젯(camera_tree.h)은 이 결과를 그리기만 한다.
//   지역: 지역 부모 · 자식 순서(sort → 이름) 아래 그 지역 카메라, 지역이 없거나 모르는 지역의 카메라는 "지역 없음".
//   그룹: 그룹마다 구성원 카메라(그룹 순서) — 어느 그룹에도 없는 카메라는 넣지 않는다(캔버스). 전체: 카메라만 이름순.
// 검색(이름 · 주소 · 모델 · 지역 경로 · 그룹 이름) · 상태 필터가 걸리면 맞는 카메라가 없는 폴더는 숨긴다.
// 폴더 배지 = 그 아래(하위 포함) 보이는 카메라 수, 폴더 상태 = 그 아래 카메라 중 가장 급한 상태.
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <vector>

#include <QString>
#include <QStringList>
#include <nlohmann/json.hpp>

namespace nvr::client::screens::camera_tree {

enum class Mode { Region, Group, All };

// 행의 상태 아이콘. 급한 순서: 알람 > 오프라인 > 연결됐지만 녹화 안 됨(Online) > 녹화 중 > 모름 > 권한 없음.
enum class Status { Unknown, Online, Recording, Offline, Alarm, NoPermission };

// 칩(S1-08): 전체 · 끊김(Offline) · 녹화 안 됨(NotRecording) · 이벤트(Alarm). 나머지는 API · 시험용(칩 없음).
enum class Filter { All, Online, Offline, Recording, Alarm, NoPermission, NotRecording };

struct Camera {
  QString id, name, host, model, region_id;
  uint32_t perms = 0;  // effective_perms
  bool ptz = false;
};

struct Region {
  QString id, parent_id, name;
  int sort = 0;
};

struct Group {
  QString id, name;
  int sort = 0;
  QStringList members;
};

// 카메라 하나의 실시간 상태(SSE · 주기 갱신)
struct LiveState {
  QString connection;  // online · offline (빈 값 = 모름)
  QString recording;   // recording · not_recording (빈 값 = 모름)
  bool alarm = false;  // 확인 안 된 이벤트가 있다(등급 상관없음 — 캔버스 '모션'도 ⚑)
};

Status statusOf(const Camera& c, const LiveState& s);
// 연결됨 = online 이거나 녹화 중(녹화가 돌면 연결은 된 것)
bool isOnline(const LiveState& s);

struct Row {
  bool folder = false;
  int depth = 0;
  QString key;  // 폴더: "r:<id>" · "g:<id>" · "r:"(지역 없음), 카메라: camera id
  QString label;
  QString tag;   // 카메라: 상태 글자 · PTZ, 폴더: 비움
  int count = 0;  // 폴더 배지: 그 아래 보이는 카메라 수
  QString path;  // 카메라: 지역 경로("본관동 › 정문"), 폴더: 자기 경로
  Status status = Status::Unknown;
  bool expanded = true;
  QStringList cameras;  // 폴더: 그 아래 보이는 카메라(표시 순서), 카메라: 자기 하나
};

struct Counts {
  int total = 0, online = 0, offline = 0, recording = 0, alarm = 0, no_permission = 0, not_recording = 0;
};

// 서버 JSON → 모델(모르는 키 무시, 빠진 키 기본값, 형이 틀린 항목은 버린다)
std::vector<Camera> camerasFromJson(const nlohmann::json& arr);
std::vector<Region> regionsFromJson(const nlohmann::json& arr);
std::vector<Group> groupsFromJson(const nlohmann::json& arr);
// GET /api/v1/cameras/{id}/diagnostics → 연결 · 녹화. 채널이 streaming 이면 연결 · (record 면) 녹화,
// backoff 만 있으면 오프라인, 둘 다 idle · connecting 이면 연결은 모름(아무도 그 카메라를 쓰지 않음).
LiveState liveStateFromDiagnostics(const nlohmann::json& diag);

// 최상위 → 자신 이름(모르는 지역 · 순환은 거기서 멈춤)
QStringList regionPath(const std::vector<Region>& regions, const QString& id);
QString joinPath(const QStringList& names);

// 이름 · 주소(host) · 모델 · 경로 글자 가운데 하나에 query 가 들어 있는가(대소문자 무시, 빈 query 는 모두 맞음)
bool matches(const Camera& c, const QString& path, const QString& query);
bool passes(const Camera& c, const LiveState& s, Filter f);
Counts countStates(const std::vector<Camera>& cameras, const std::map<QString, LiveState>& states);

struct BuildInput {
  Mode mode = Mode::Region;
  const std::vector<Camera>* cameras = nullptr;
  const std::vector<Region>* regions = nullptr;
  const std::vector<Group>* groups = nullptr;
  const std::map<QString, LiveState>* states = nullptr;
  QString query;
  Filter filter = Filter::All;
  const std::set<QString>* collapsed = nullptr;  // 접힌 폴더 key
};

// 접힌 폴더의 하위 행은 넣지 않는다(폴더 행의 cameras 에는 들어 있다).
std::vector<Row> buildRows(const BuildInput& in);

// mode 에서 camera 를 보이려면 펼쳐야 할 폴더 key(바깥 → 안). 그 모드에 그 카메라가 없으면 nullopt.
std::optional<QStringList> folderPathOf(const BuildInput& in, const QString& camera);

}  // namespace nvr::client::screens::camera_tree
