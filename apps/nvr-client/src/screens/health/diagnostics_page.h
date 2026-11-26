#pragma once
// 스트림 진단 · 지연 측정(S7) — 진단 작업 공간 화면.
//   머리: 카메라 · 채널(녹화 · 메인 / 라이브 · 서브) · 보기(연결 / 지연) · 갱신 시각 · 로그 내보내기(받은 진단 JSON 을 파일로).
//   연결: 현재 상태 6지표 · 단계 워터폴(최초 연결 vs 빠른 재연결) · 권고(GOP → [카메라에 적용] → 확인 줄) · 시도 기록(전체 / 실패 · 끊김).
//         서버 GET /api/v1/cameras/{id}/diagnostics 를 보이는 동안 5초마다 다시 받는다(camera.manage).
//   지연: 이 PC 에서 이 카메라를 보고 있는 라이브 타일의 파이프라인 통계(LivePipeline::latency)를 1초마다 읽어 1분 · 10분 · 1시간 창으로 모은다.
// 서버에 없는 것(녹화 큐 · GOP 측정 · 카메라 인코더 쓰기 · 시험 연결)은 서버 준비 중으로 보인다.
#include <functional>
#include <vector>

#include <QMap>
#include <QString>
#include <QTimeZone>
#include <QVariantMap>
#include <QWidget>
#include <nlohmann/json.hpp>

#include "screens/health/health_logic.h"
#include "screens/health/live_probe.h"

class QButtonGroup;
class QComboBox;
class QFrame;
class QLabel;
class QPushButton;
class QStackedWidget;
class QStandardItemModel;
class QTimer;

namespace nvr::client::net {
class RestClient;
}
namespace nvr::client::ui::kit {
class DataTable;
class ScreenState;
}  // namespace nvr::client::ui::kit

namespace nvr::client::screens::health {

class StatCard;
class StatusText;
class WaterfallCard;

class DiagnosticsPage : public QWidget {
  Q_OBJECT
 public:
  enum class Channel { Record, Live };
  enum class View { Connection, Latency };
  enum class Window { Min1, Min10, Hour1 };

  struct Deps {
    net::RestClient* rest = nullptr;
    QTimeZone zone = QTimeZone::systemTimeZone();
    // 지금 열린 라이브 타일 찾기(시험은 바꿔 끼운다)
    std::function<std::vector<LiveTap>(const QString& camera)> lives = openLives;
    // 타일의 지연 통계 읽기(비면 pipeline->latency(), pipeline 이 없는 타일은 건너뛴다 — 시험은 값을 넣는다)
    std::function<video::LatencyStats(const LiveTap& tap)> latency;
    std::function<qint64()> now;  // UTC μs, 비면 지금
    // 권한(서버 권한 id) — 비면 모두 허용
    std::function<bool(const QString& perm)> can;
    // 로그 내보내기 저장 경로를 묻는다(비면 파일 대화 상자). 빈 문자열 = 취소.
    std::function<QString(const QString& suggested)> save_path;
    int refresh_ms = 5000, latency_ms = 1000;
  };

  explicit DiagnosticsPage(Deps deps, QWidget* parent = nullptr);

  // GET /api/v1/cameras — 목록이 오면 고른 카메라(없으면 첫 카메라)를 다시 받는다
  void refreshCameras();
  // camera.diagnose — 목록에 아직 없으면 목록이 올 때 고른다
  void setCamera(const QString& camera);
  QString camera() const { return camera_; }
  // chRec · chLive
  void setChannel(Channel ch);
  Channel channel() const { return channel_; }
  // tabConn · tabLat
  void setView(View v);
  View view() const { return view_; }
  // fAll · fBad
  void setBadOnly(bool bad);
  bool badOnly() const { return bad_only_; }
  // openApply · closeApply(S7-04 확인 줄)
  void setApplyOpen(bool open);
  bool applyOpen() const { return apply_open_; }
  // 확인 줄의 [적용](closeApply) — 줄을 닫고 결과를 권고 띠에 남긴다. 카메라 인코더 쓰기(ONVIF SetVideoEncoderConfiguration)는
  // 2단계 REST 라 아직 보낼 곳이 없다 — 보내지 않았다고 알린다(카메라 설정은 그대로).
  void runApply();
  // 지연 창(w.pick) · 측정 초기화
  void setWindow(Window w);
  Window latencyWindow() const { return window_; }
  void resetLatency();
  // 받은 진단 JSON 을 파일로(로그 내보내기). 저장한 경로, 취소 · 실패면 빈 문자열.
  QString exportLog();
  // 진단을 다시 받는다
  void reload();
  // 지연 값을 지금 다시 읽는다(표본 하나를 더한다)
  void refreshLatency();
  // 로그아웃 — 앞 사용자의 카메라 · 목록 · 진단 결과 · 지연 표본 · 권고 확인을 비운다(다음 로그인 때 다시 받는다)
  void signedOut();

 signals:
  void intentRequested(const QString& id, const QVariantMap& args);

 protected:
  void showEvent(QShowEvent* event) override;
  void hideEvent(QHideEvent* event) override;

 private:
  QWidget* buildHead();
  QWidget* buildConnection();
  QWidget* buildAdvice(QWidget* parent);
  QWidget* buildLatency();
  QWidget* buildLiveClosed();
  void applyDiag();
  void applyAdvice();
  void refreshAttempts();
  void applyLatency();
  const ChannelDiag& current() const;
  qint64 now() const;
  bool can(const QString& perm) const { return !deps_.can || deps_.can(perm); }

  Deps deps_;
  QString camera_, wanted_;
  QMap<QString, QString> names_;
  QMap<QString, double> limits_;  // 카메라 media_profiles[0].bitrate_kbps(녹화 · 메인)
  Channel channel_ = Channel::Record;
  View view_ = View::Connection;
  Window window_ = Window::Min10;
  bool bad_only_ = false, apply_open_ = false;
  CameraDiag diag_;
  nlohmann::json raw_;
  bool has_diag_ = false;
  quint64 gen_ = 0;
  std::vector<LatencySnapshot> history_;

  QComboBox* camera_box_;
  QButtonGroup* channel_group_;
  QButtonGroup* view_group_;
  QLabel* updated_;
  QPushButton* export_;
  ui::kit::ScreenState* state_;
  QStackedWidget* stack_;
  QWidget* conn_page_;
  QWidget* lat_page_;
  QWidget* closed_page_;
  QLabel* closed_detail_;
  std::vector<StatCard*> stats_;
  WaterfallCard* full_;
  WaterfallCard* fast_;
  // S7-04
  QFrame* advice_;
  QLabel* advice_text_;
  QLabel* advice_gov_;
  QPushButton* advice_apply_;
  QWidget* advice_confirm_;
  QPushButton* advice_run_;
  StatusText* advice_note_;
  // S7-05
  QButtonGroup* filter_group_;
  QLabel* attempts_count_;
  QStandardItemModel* attempts_model_;
  ui::kit::DataTable* attempts_;
  StatusText* drop_note_;
  QPushButton* integrity_link_;
  // 지연
  QLabel* samples_;
  QButtonGroup* window_group_;
  ui::kit::ScreenState* lat_state_;
  std::vector<StatCard*> lat_cards_;
  QStandardItemModel* lat_model_;
  QTimer* refresh_;
  QTimer* lat_timer_;
};

}  // namespace nvr::client::screens::health
