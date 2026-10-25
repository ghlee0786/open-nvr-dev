#pragma once
// 창 배치 화면의 위젯 없는 부분 — 모니터 번호 매기기(연결된 화면 + 기억만 하는 화면) · 창 목록 글자.
#include <optional>
#include <vector>

#include <QString>
#include <nlohmann/json.hpp>

#include "monitors/screen_ref.h"
#include "monitors/window_manager.h"

namespace nvr::client::screens::multimonitor {

struct MonitorItem {
  int number = 0;           // 1부터. 연결된 화면은 목록 순서, 그 뒤에 기억만 하는 화면
  monitors::ScreenRef ref;  // 연결 = 지금 값, 기억만 = 창이 기억한 값
  int screen = -1;          // 연결된 화면의 목록 위치. 기억만 하면 -1
  bool primary = false;
  bool connected() const { return screen >= 0; }
};

// now(지금 화면, 순서 = 목록 위치) 다음에, 창들이 기억하지만 now 에서 못 찾는 화면(같은 화면은 하나로).
// extra = 창 말고도 기억하는 화면(알람 모니터) — now 에서 못 찾으면 같은 규칙으로 뒤에 붙는다.
std::vector<MonitorItem> monitorItems(const std::vector<monitors::ScreenRef>& now, int primary,
                                      const std::vector<monitors::WindowState>& windows,
                                      const std::vector<monitors::ScreenRef>& extra = {});

// 기억이 비었다(기억 지우기 뒤)
bool isEmptyRef(const monitors::ScreenRef& ref);

// 기억한 화면의 번호 — now 에서 찾으면 그 화면, 못 찾으면 기억만 하는 화면. 기억이 비면 0.
int monitorNumber(const monitors::ScreenRef& want, const std::vector<monitors::ScreenRef>& now, int primary,
                  const std::vector<MonitorItem>& items);
// 창이 기억한 화면의 번호(monitorNumber(spec.screen, …))
int rememberedNumber(const monitors::WindowSpec& spec, const std::vector<monitors::ScreenRef>& now, int primary,
                     const std::vector<MonitorItem>& items);

// 기억할 모니터 값 — 목록 위치 · 모르는 키는 PC 마다 달라 뺀다
monitors::ScreenRef portableRef(const monitors::ScreenRef& ref);

// "2560×1440 @ (0,0)" · 연결 안 됨이면 "1920×1080 · 마지막 위치 (2560,-900)"
QString resolutionText(const MonitorItem& item);
QString modeText(bool fullscreen);

struct ResultText {
  QString text;
  bool ok = true;
};
// 이번 실행 결과: 시리얼 · 이름 · 좌표 일치 / 못 찾음 → 주 모니터 · 창 모드 / 이번 실행에 분리 / 기억 지움
ResultText resultText(const monitors::WindowState& w, const std::vector<monitors::ScreenRef>& now, int primary);
// 메인 창 줄 결과 — remembered(지난 실행을 끝낼 때 모니터)를 지금 화면에서 찾아 메인 창이 지금 있는 화면(current)과 견준다.
//   같은 화면: 시리얼 · 이름 · 좌표 일치 / 다른 화면: ⚠ 다른 모니터에 열림 / 못 찾음: ⚠ 기억한 모니터 없음 /
//   기억 없음: ✓ 처음 실행 · 끝낼 때 기억 / forgot: ✓ 기억 지움 · 다음 실행부터 주 모니터
ResultText mainResultText(const std::optional<monitors::ScreenRef>& remembered, bool forgot,
                          const std::vector<monitors::ScreenRef>& now, int primary, int current);
// 두 windows[] 의 배치(창 · 탭 · 기억한 화면 · 전체 화면)가 같은가 — 자리(rect) · 모르는 키는 보지 않는다
bool sameArrangement(const nlohmann::json& a, const nlohmann::json& b);

}  // namespace nvr::client::screens::multimonitor
