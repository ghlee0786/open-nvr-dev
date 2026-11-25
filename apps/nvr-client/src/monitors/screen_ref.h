#pragma once
// 화면 식별 · 분리 창 기억(계약 12 · PRD R9.6 · R11 windows[]).
// 모니터는 시리얼 > 이름 > 좌표 순으로 다시 찾는다 — 연결 순서 · 좌표는 PC 와 재부팅마다 바뀌기 때문.
#include <optional>
#include <string>
#include <vector>

#include <QRect>
#include <nlohmann/json.hpp>

class QScreen;

namespace nvr::client::monitors {

// R11 windows[].screen — {"serial","name","index","geometry":[x,y,w,h]}. 빈 값은 JSON 에 쓰지 않는다.
struct ScreenRef {
  std::string serial, name;
  int index = -1;   // 화면 목록(QGuiApplication::screens)에서의 위치, 모르면 -1
  QRect geometry;   // 가상 데스크톱 좌표(논리 픽셀)
  nlohmann::json extra = nlohmann::json::object();  // 모르는 키
  friend bool operator==(const ScreenRef&, const ScreenRef&) = default;
};

// R11 windows[] 원소. kind "tab" 만 창을 만든다 — 그 밖의 kind("panel" 등)는 JSON 왕복만.
struct WindowSpec {
  std::string id, kind = "tab", tab;
  ScreenRef screen;           // 기억한 화면(모니터가 빠져 주 모니터에 떠 있어도 원래 값)
  bool fullscreen = false;
  std::optional<QRect> rect;  // 창 모드 위치 · 크기(가상 데스크톱 좌표). 선택 키
  nlohmann::json extra = nlohmann::json::object();
  friend bool operator==(const WindowSpec&, const WindowSpec&) = default;
};

// 지금 화면의 ScreenRef(index 는 QGuiApplication::screens() 에서의 위치)
ScreenRef describe(QScreen* screen);

enum class ScreenMatch { Serial, Name, Geometry, Primary };
struct ScreenResolution {
  int index = -1;  // screens 의 위치. screens 가 비면 -1
  ScreenMatch match = ScreenMatch::Primary;  // Primary = 기억한 화면을 못 찾아 주 모니터로
};

// want 를 screens(지금 목록, 순서 = index) 에서 찾는다: serial 일치 → name 일치 → geometry 일치 → primary.
// 같은 serial · name 이 여럿이면 want.index 와 같은 위치, 없으면 geometry 중심이 가장 가까운 것. 빈 문자열은 맞추지 않는다.
ScreenResolution resolveScreen(const ScreenRef& want, const std::vector<ScreenRef>& screens, int primary);

// 역할(알람 모니터, S3-05)로 지정한 모니터를 screens 에서 찾는다. 못 찾으면 nullopt(연결 안 됨 — 주 모니터로 물러서지 않는다).
// 순서는 resolveScreen 과 같되, 양쪽에 시리얼이 있고 다르면 같은 모델 · 같은 좌표여도 그 모니터가 아니다.
std::optional<int> findAssignedScreen(const ScreenRef& want, const std::vector<ScreenRef>& screens);

nlohmann::json toJson(const ScreenRef& s);
ScreenRef screenRefFromJson(const nlohmann::json& j);
nlohmann::json toJson(const WindowSpec& w);
// 예외를 던지지 않는다 — 빠지거나 형식이 틀린 키는 기본값.
WindowSpec windowSpecFromJson(const nlohmann::json& j);

}  // namespace nvr::client::monitors
