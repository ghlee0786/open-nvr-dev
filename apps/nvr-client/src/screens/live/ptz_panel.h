#pragma once
// PTZ 패널 — 그리드에서 고른 카메라의 방향 · 홈 · 줌 ± · 프리셋. 고른 카메라가 없으면 빈 상태.
// 카메라를 고를 때마다 GET /api/v1/cameras/{id}/ptz 로 서버 기능을 확인한다: 404 · 405 · 501 → 서버 준비 중,
// 403 → 권한 없음(PTZ). 받으면 본문의 presets[{token, name}] 을 프리셋 목록에 쓰고, 조작은
// POST /api/v1/cameras/{id}/ptz {action: move|zoom|home|preset, …} 로 보낸다(서버 계약이 생기면 맞춘다).
// "제어 중: 누구"(설계 S1-15): GET 본문의 controller{user, priority}(없으면 "없음") · locked = 다른 사용자가 더 높은
// 우선순위로 제어 중 → "· 잠김" 과 함께 방향 · 줌 · 프리셋을 막는다.
// 제한(U-046 카드 4b): GET 본문 limits(ptz_limits — PRD R15 {pan, tilt, presets, home_preset})를 "S1-15-limits" 에
// 「제한: 팬 a~b° · 틸트 c~d° · 프리셋 이동 금지 · 홈 막힘|홈 = 프리셋」 으로 보이고(없으면 숨김), 서버가 home_not_allowed 로
// 거절할 경우(home_preset 없이 범위나 허용 프리셋을 좁힘)에는 홈 단추를 끈다. POST 409 conflict{controller} → 제어 중 · 잠김.
// objectName: 패널 "S1-15" · 상태 틀 "S1-15-state" · 단추 "S1-15-up|down|left|right|home|zoom-in|zoom-out" · 프리셋 "S1-15-preset" · 제어자 "S1-15-controller"(속성 locked).
#include <QString>
#include <QWidget>
#include <nlohmann/json.hpp>

class QAbstractButton;
class QComboBox;
class QLabel;
class QTimer;

namespace nvr::client::net {
class RestClient;
}
namespace nvr::client::ui::kit {
class ScreenState;
}

namespace nvr::client::screens::live {

class PtzPanel : public QWidget {
  Q_OBJECT
 public:
  explicit PtzPanel(net::RestClient* rest, QWidget* parent = nullptr);

  static QString path(const QString& camera) { return QStringLiteral("/api/v1/cameras/%1/ptz").arg(camera); }

  // 빈 camera = 고른 카메라 없음
  void setCamera(const QString& camera, const QString& name);
  QString camera() const { return camera_; }
  ui::kit::ScreenState* state() const { return state_; }
  // 제어자 표시(비면 "없음") · locked 면 조작을 막는다
  void setController(const QString& user, bool locked);
  // 서버 전환 중(디자인 S1-17 「조작 보류」) — 누르는 동안 다시 보내기를 멈추고 조작을 끈다. 끝나면 새 노드에 PTZ 상태를 다시 묻는다
  void setSwitching(bool on);

 signals:
  void notice(const QString& text);

 private:
  void probe();
  void send(const char* action, double pan, double tilt, double zoom, const QString& preset = {});
  // 누르고 있는 동안 move/zoom 을 다시 보내고(서버 ContinuousMove 1초) 놓으면 stop(U-046 카드 4a)
  void holdWhilePressed(QAbstractButton* b, const char* action, double pan, double tilt, double zoom);
  void release();
  void showLimits(const nlohmann::json& limits);

  net::RestClient* rest_;
  QString camera_;
  QLabel* name_;
  QLabel* controller_;
  QLabel* limits_;
  ui::kit::ScreenState* state_;
  QComboBox* presets_;
  QTimer* repeat_;  // 누르고 있는 동안 다시 보내기
  bool switching_ = false;
  bool unsupported_ = false;  // 서버가 supported:false(PTZ 없는 카메라) — 보내지 않는다
};

}  // namespace nvr::client::screens::live
