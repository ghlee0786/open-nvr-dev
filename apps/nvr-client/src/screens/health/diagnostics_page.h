#pragma once
// 스트림 진단 · 지연 측정(S7) — 진단 작업 공간 화면.
//   머리: 카메라 · 채널(녹화 · 메인 / 라이브 · 서브) · 보기(연결 / 지연) · 갱신 시각 · 로그 내보내기.
//   연결: 현재 상태 6지표 · 단계 워터폴(일반 경로 vs 빠른 재연결) · 권고 · 시도 기록(전체 / 실패 · 끊김).
//         서버 GET /api/v1/cameras/{id}/diagnostics 를 보이는 동안 5초마다 다시 받는다(camera.manage).
//   지연: 이 PC 에서 이 카메라를 보고 있는 라이브 타일의 파이프라인 통계(LivePipeline::latency)를 1초마다 읽는다.
// 서버에 없는 것(녹화 큐 · GOP 권고 · 시험 연결 · 로그 내보내기)은 서버 준비 중으로 보인다.
#include <functional>
#include <vector>

#include <QMap>
#include <QString>
#include <QTimeZone>
#include <QVariantMap>
#include <QWidget>

#include "screens/health/health_logic.h"
#include "screens/health/live_probe.h"

class QButtonGroup;
class QComboBox;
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
class WaterfallCard;

class DiagnosticsPage : public QWidget {
  Q_OBJECT
 public:
  enum class Channel { Record, Live };
  enum class View { Connection, Latency };

  struct Deps {
    net::RestClient* rest = nullptr;
    QTimeZone zone = QTimeZone::systemTimeZone();
    // 지금 열린 라이브 타일 찾기(시험은 바꿔 끼운다)
    std::function<std::vector<LiveTap>(const QString& camera)> lives = openLives;
    int refresh_ms = 5000, latency_ms = 1000;
  };

  explicit DiagnosticsPage(Deps deps, QWidget* parent = nullptr);

  // GET /api/v1/cameras — 목록이 오면 고른 카메라(없으면 첫 카메라)를 다시 받는다
  void refreshCameras();
  // camera.diagnose — 목록에 아직 없으면 목록이 올 때 고른다
  void setCamera(const QString& camera);
  QString camera() const { return camera_; }
  void setChannel(Channel ch);
  Channel channel() const { return channel_; }
  void setView(View v);
  View view() const { return view_; }
  void setBadOnly(bool bad);
  // 진단을 다시 받는다
  void reload();
  // 지연 값을 지금 다시 읽는다
  void refreshLatency();

 signals:
  void intentRequested(const QString& id, const QVariantMap& args);

 protected:
  void showEvent(QShowEvent* event) override;
  void hideEvent(QHideEvent* event) override;

 private:
  QWidget* buildHead();
  QWidget* buildConnection();
  QWidget* buildLatency();
  QWidget* buildLiveClosed();
  void applyDiag();
  void refreshAttempts();
  const ChannelDiag& current() const;

  Deps deps_;
  QString camera_, wanted_;
  QMap<QString, QString> names_;
  Channel channel_ = Channel::Record;
  View view_ = View::Connection;
  bool bad_only_ = false;
  CameraDiag diag_;
  bool has_diag_ = false;
  quint64 gen_ = 0;

  QComboBox* camera_box_;
  QButtonGroup* channel_group_;
  QButtonGroup* view_group_;
  QLabel* updated_;
  ui::kit::ScreenState* state_;
  QStackedWidget* stack_;
  QWidget* conn_page_;
  QWidget* lat_page_;
  QWidget* closed_page_;
  QLabel* closed_detail_;
  std::vector<StatCard*> stats_;
  WaterfallCard* full_;
  WaterfallCard* fast_;
  QButtonGroup* filter_group_;
  QLabel* attempts_count_;
  QStandardItemModel* attempts_model_;
  ui::kit::DataTable* attempts_;
  QLabel* drop_note_;
  QPushButton* integrity_link_;
  // 지연
  QLabel* samples_;
  ui::kit::ScreenState* lat_state_;
  std::vector<StatCard*> lat_cards_;
  QStandardItemModel* lat_model_;
  QTimer* refresh_;
  QTimer* lat_timer_;
};

}  // namespace nvr::client::screens::health
