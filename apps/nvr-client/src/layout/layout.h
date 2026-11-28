#pragma once
// 사용자 화면 구성(PRD R11, 계약 10) — 서버에 저장하는 레이아웃 JSON 과 그 C++ 모양.
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace nvr::client::layout {

// 그리드 한 칸. r,c = 왼쪽 위 위치, rs,cs = 차지하는 행 · 열 수(병합 칸이면 1보다 크다).
struct Cell {
  int r = 0, c = 0, rs = 1, cs = 1;
  std::optional<std::string> camera;  // 빈 칸이면 nullopt
  std::string stream = "auto";
  friend bool operator==(const Cell&, const Cell&) = default;
};

struct Grid {
  int rows = 1, cols = 1;
  std::vector<Cell> cells;  // 정규화 뒤에는 (r,c) 행 우선 순서이고 빈틈 · 겹침이 없다
  friend bool operator==(const Grid&, const Grid&) = default;
};

struct Tab {
  std::string id, name;
  int dwell_s = 15;
  bool in_rotation = true;
  Grid grid;
  // 분할을 줄여 넘친 카메라(디자인 S1-03 「탭에 숨김으로 남김」) — 분할을 늘리면 빈 칸에 차례로 돌아간다. JSON "hidden"(비면 안 씀)
  std::vector<std::string> hidden;
  // 모르는 탭 키. "grid" 키가 있으면 그 안은 grid 의 모르는 키다.
  nlohmann::json extra = nlohmann::json::object();
  friend bool operator==(const Tab&, const Tab&) = default;
};

struct Layout {
  int64_t version = 0;
  std::string active_tab;
  bool rotation_enabled = false, pause_on_event = true;
  std::vector<Tab> tabs;
  nlohmann::json playback = nlohmann::json::object(), windows = nlohmann::json::array(),
                 tree = nlohmann::json::object();
  std::map<std::string, std::string> shortcuts;
  // 모르는 최상위 키 보존. "live" 키가 있으면 그 안은 live 의 모르는 키다(live 는 펼쳐 담으므로).
  nlohmann::json extra = nlohmann::json::object();
  friend bool operator==(const Layout&, const Layout&) = default;
};

// R11 JSON → Layout. 예외를 던지지 않는다 — 빠진 키는 기본값, 형식이 틀린 값은 버리거나 정규화한다:
// 그리드는 normalize(grid_engine.h), dwell_s ≤ 0 은 15, 빈 · 겹친 탭 id 는 새 id,
// active_tab 이 탭 목록에 없으면 첫 탭(탭이 없으면 "").
Layout fromJson(const nlohmann::json& j);
// Layout → R11 JSON(키 이름 그대로, extra 를 다시 써 넣는다).
nlohmann::json toJson(const Layout& l);

// 탭 하나 ↔ JSON(live.tabs 의 원소). 병합 · 비교에 쓴다.
nlohmann::json tabToJson(const Tab& t);

// "t" + 짧은 고유값. existing 의 id 와 겹치지 않는다.
std::string newTabId(const std::vector<Tab>& existing);

}  // namespace nvr::client::layout
