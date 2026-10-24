#pragma once
// 카메라 트리의 데이터 → 화면 행(순수 함수). 위젯(camera_tree.h)은 이 결과를 그리기만 한다.
//   지역: 지역 부모 · 자식 순서(sort → 이름) 아래 그 지역 카메라, 지역이 없거나 모르는 지역의 카메라는 "지역 없음".
//   그룹: 그룹마다 구성원 카메라(그룹에 없는 카메라는 보이지 않는다). 전체: 카메라만 이름순.
// 검색 · 상태 필터가 걸리면 맞는 카메라가 없는 폴더는 숨긴다. 폴더 태그 = 그 아래(하위 포함) 보이는 카메라 수.
#include <cstdint>
#include <map>
#include <set>
#include <vector>

#include <QString>
#include <QStringList>
#include <nlohmann/json.hpp>

namespace nvr::client::screens::camera_tree {

enum class Mode { Region, Group, All };

// 연결 · 녹화를 합친 점 모양. Unknown = 아직 상태를 받지 못함.
enum class Status { Unknown, Ok, NotRecording, Offline };

enum class Filter { All, Offline, NotRecording, Event };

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

// 카메라 하나의 실시간 상태(SSE · 목록 응답)
struct LiveState {
  QString connection;  // camera_state: online · offline · auth_failed · unsupported (빈 값 = 모름)
  QString recording;   // recording_state: recording · not_recording · gap (빈 값 = 모름)
  bool event = false;  // 최근 이벤트가 있다
};

Status statusOf(const LiveState& s);

struct Row {
  bool folder = false;
  int depth = 0;
  QString key;  // 폴더: "r:<id>" · "g:<id>" · "r:" (지역 없음), 카메라: camera id
  QString label;
  QString tag;
  Status status = Status::Unknown;
  bool event = false;
  bool expanded = true;
  QStringList cameras;  // 폴더: 그 아래 보이는 카메라(표시 순서), 카메라: 자기 하나
};

struct Counts {
  int total = 0, connected = 0, offline = 0, not_recording = 0, event = 0;
};

// 서버 JSON → 모델(모르는 키 무시, 빠진 키 기본값)
std::vector<Camera> camerasFromJson(const nlohmann::json& arr);
std::vector<Region> regionsFromJson(const nlohmann::json& arr);
std::vector<Group> groupsFromJson(const nlohmann::json& arr);
// 목록 응답에 camera_state · recording_state 가 있으면 그 값(없으면 빈 값)
LiveState liveStateFromJson(const nlohmann::json& camera);

// 이름 · IP(host) · 모델에 query 가 들어 있는가(대소문자 무시, 빈 query 는 모두 맞음)
bool matches(const Camera& c, const QString& query);
bool passes(const LiveState& s, Filter f);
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

}  // namespace nvr::client::screens::camera_tree
