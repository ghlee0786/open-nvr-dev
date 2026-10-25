#pragma once
// 시스템 상태(S18) — "창" 의 별도 창(addToolWindow 자리)에 뜨는 화면.
//   머리: 문제 n건 · 갱신 시각 · 진단 패키지 내보내기(서버 준비 중). 서버 응답이 없으면 띠 + 1 · 2 · 4 · 8초 재시도(값은 그대로 둔다).
//   상태 카드: 녹화 n/N · 카메라 연결 · 저장(볼륨) · 암호 모듈 · 이중화(노드 역할) · 라이선스 — GET /api/v1/system/health.
//   녹화 무결성: 카메라 × 24시간 칸(GET /api/v1/recordings/timeline 의 닫힌 세그먼트 구간), 칸 클릭 = 그 시각 재생.
//   시각 오차 · 디스크 S.M.A.R.T. · 상대 노드 · 자가시험은 서버 준비 중.
//   이 클라이언트: 라이브 타일의 디코더 HW/SW · 렌더 fps · I-frame 전용 수(파이프라인 통계 읽기) · GPU(LocalResourceSampler).
#include <functional>
#include <vector>

#include <QMap>
#include <QString>
#include <QTimeZone>
#include <QVariantMap>
#include <QWidget>

#include "common/resource_types.h"
#include "screens/health/health_logic.h"
#include "screens/health/live_probe.h"

class QGridLayout;
class QLabel;
class QPushButton;
class QTimer;

namespace nvr::client::net {
class RestClient;
}
namespace nvr::client::sysmon {
class LocalResourceSampler;
}
namespace nvr::client::ui::kit {
class Badge;
class ScreenState;
}  // namespace nvr::client::ui::kit

namespace nvr::client::screens::health {

class IntegrityGrid;
class StatCard;

class HealthPage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    QTimeZone zone = QTimeZone::systemTimeZone();
    std::function<qint64()> now;  // UTC μs, 비면 지금
    std::function<std::vector<LiveTap>(const QString& camera)> lives = openLives;
    // 이 PC GPU 를 직접 잰다(시험은 끈다)
    bool sample_local = true;
    int refresh_ms = 5000, integrity_ms = 60000;
  };

  explicit HealthPage(Deps deps, QWidget* parent = nullptr);
  ~HealthPage() override;

  // 서버 상태 · 카메라 · 녹화 무결성을 모두 다시 받는다
  void reload();
  void reloadHealth();
  void reloadIntegrity();
  // 이 클라이언트 구역을 지금 다시 읽는다
  void refreshClient();
  // 접힌 정상 카메라까지 모두 보인다
  void setShowAll(bool all);
  int issueCount() const { return issues_; }
  bool offline() const { return offline_since_us_ > 0; }

 signals:
  void intentRequested(const QString& id, const QVariantMap& args);

 protected:
  void showEvent(QShowEvent* event) override;
  void hideEvent(QHideEvent* event) override;

 private:
  QWidget* buildHead();
  QWidget* buildBands();
  QWidget* buildCards();
  QWidget* buildIntegrity();
  QWidget* buildSide();
  void applyHealth();
  void applyIntegrity();
  void refreshIssues();
  void wentOffline();
  qint64 now() const;

  Deps deps_;
  HealthInfo info_;
  bool has_info_ = false;
  QMap<QString, QString> names_;
  std::vector<IntegrityRow> integrity_;
  bool has_integrity_ = false;
  int issues_ = 0;
  qint64 offline_since_us_ = 0, last_ok_us_ = 0;
  int retry_step_ = 0;
  quint64 gen_ = 0, igen_ = 0;
  ResourceSnapshot local_;

  ui::kit::Badge* issue_badge_;
  QLabel* updated_;
  QWidget* offline_band_;
  QLabel* offline_text_;
  QWidget* crypto_band_;
  QLabel* crypto_text_;
  ui::kit::ScreenState* cards_state_;
  StatCard* rec_card_;
  StatCard* conn_card_;
  StatCard* storage_card_;
  StatCard* crypto_card_;
  StatCard* cluster_card_;
  StatCard* license_card_;
  ui::kit::ScreenState* integrity_state_;
  IntegrityGrid* grid_;
  QLabel* folded_;
  QPushButton* show_all_;
  QPushButton* diag_link_;
  QLabel* node_name_;
  QLabel* node_state_;
  QLabel* decoder_;
  QLabel* gpu_;
  QLabel* render_;
  QLabel* auto_action_;
  QTimer* refresh_;
  QTimer* integrity_timer_;
  QTimer* retry_;
  QTimer* client_timer_;
  sysmon::LocalResourceSampler* sampler_ = nullptr;
};

}  // namespace nvr::client::screens::health
