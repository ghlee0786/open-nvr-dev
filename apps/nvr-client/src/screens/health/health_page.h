#pragma once
// 시스템 상태(S18) — "창" 의 별도 창(addToolWindow 자리)에 뜨는 화면.
//   머리: 문제 n건 · 갱신 시각 · 예시 상태 · 진단 패키지 내보내기(POST /system/diagnostics — system.config · 사유).
//   띠: 서버 응답 없음(마지막 값을 흐리게 두고 1 · 2 · 4 · 8초 재시도) · 암호 모듈 ERROR 복구(S18-07 — ① 재초기화
//       POST /system/crypto/reinit ② 이중화 화면으로 ③ 60초 자동 강등 남은 초) · 카메라 시계 어긋남.
//   상태 카드: 녹화(닫힌 세그먼트 기준) · 카메라 연결 · 저장 · 암호 모듈 · 이중화 · 라이선스 — GET /api/v1/system/health ·
//       녹화 무결성 · 카메라별 GET /cameras/{id}/diagnostics.
//   녹화 무결성: 카메라 × 24시간 칸(GET /api/v1/recordings/timeline 의 spans · untrusted), 칸 클릭 = 그 시각 재생.
//   시각 오차: 서버 시계(health clock) + 카메라 시계 차이(diagnostics clock_skew_ms) + [일괄 NTP 적용…] 확인(적용은 서버 3단계).
//   디스크 S.M.A.R.T. · 상대 노드 · 자가시험 · 라이선스는 서버 준비 중.
//   이 클라이언트: 라이브 타일의 디코더 HW/SW · 렌더 fps · I-frame 전용 수(파이프라인 통계 읽기) · GPU(LocalResourceSampler).
#include <functional>
#include <map>
#include <vector>

#include <QMap>
#include <QString>
#include <QTimeZone>
#include <QVariantMap>
#include <QWidget>
#include <nlohmann/json.hpp>

#include "common/resource_types.h"
#include "screens/health/health_logic.h"
#include "screens/health/live_probe.h"

class QButtonGroup;
class QDialog;
class QFrame;
class QGridLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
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
class StatusText;

class HealthPage : public QWidget {
  Q_OBJECT
 public:
  // 예시 상태(캔버스 v.pick) — 현재 = 서버가 준 그대로, 암호 ERROR · 서버 끊김 = 그 띠 · 카드 · 무결성이 어떻게 보이는지 미리 본다.
  // 예시는 "예시 — 실제 상태 아님" 표시를 달고, 예시가 만든 띠의 동작(재초기화 · 다시 시도)은 끈다. 서버 상태는 바꾸지 않는다.
  enum class Preview { Now, Crypto, Stale };

  struct Deps {
    net::RestClient* rest = nullptr;
    QTimeZone zone = QTimeZone::systemTimeZone();
    std::function<qint64()> now;  // UTC μs, 비면 지금
    std::function<std::vector<LiveTap>(const QString& camera)> lives = openLives;
    // 권한(서버 권한 id) — 비면 모두 허용
    std::function<bool(const QString& perm)> can;
    // 진단 패키지 저장 경로를 묻는다(비면 파일 대화 상자). 빈 문자열 = 취소.
    std::function<QString(const QString& suggested)> save_path;
    // 이 PC GPU 를 직접 잰다(시험은 끈다)
    bool sample_local = true;
    int refresh_ms = 5000, integrity_ms = 60000;
  };

  explicit HealthPage(Deps deps, QWidget* parent = nullptr);
  ~HealthPage() override;

  // 서버 상태 · 카메라 · 녹화 무결성 · 카메라별 진단을 모두 다시 받는다
  void reload();
  void reloadHealth();
  void reloadIntegrity();
  // 이 클라이언트 구역을 지금 다시 읽는다
  void refreshClient();
  // 접힌 정상 카메라까지 모두 보인다
  void setShowAll(bool all);
  // runReinit(캔버스 핸들러, [재초기화 실행] · [다시 실행]) — 실제 ERROR 면 askReinit(), 예시(암호 ERROR)면 서버에 보내지 않고
  // 캔버스와 같은 idle → fail 전환을 예시 값으로 보인다(재초기화 → KAT 실패 모양).
  void runReinit();
  // 비밀번호(재인증) · 사유를 묻는 창을 열고 돌려준다(권한 · 상태가 안 맞으면 nullptr)
  QDialog* askReinit();
  // [진단 패키지 내보내기] — 사유 · 패키지 비밀번호(선택)를 묻는 창(system.config). 권한이 없으면 nullptr.
  //   POST /api/v1/system/diagnostics {reason, password?} → 받은 패키지를 파일로(저장 경로는 Deps::save_path).
  QDialog* askDiagnostics();
  // [지금 실행](S18-05 서버 자체시험, V8 · R21.7) — POST /api/v1/system/selftest → 통과 · 실패 n/m · 시각, 항목별 사유는 툴팁.
  //   system.config 또는 audit.view 가 없으면 아무것도 하지 않는다(줄도 보이지 않는다).
  void runServerSelftest();
  // 세션이 바뀔 때(로그아웃 · 로그인) — 줄 보임을 지금 권한으로 다시 정하고 앞 결과(글 · 툴팁)를 비운다. 걸린 요청의 응답은 버린다.
  void resetServerSelftest();
  // 자체시험 보고({ok, items, trigger, ts_us})를 줄 · 툴팁에. 계기가 시동 · 매일이면 끝에 적는다(spare 11)
  void showServerSelftest(const nlohmann::json& report);
  QString reinitState() const { return reinit_state_; }
  // openNtp · closeNtp(S18-04 확인 줄)
  void setNtpOpen(bool open);
  bool ntpOpen() const { return ntp_open_; }
  // 확인 줄의 [적용](closeNtp) — 일괄 적용은 위험 동작이라 영향(대상 n대 · 불연속) + 사유 + 2차 확인(대상 수 입력)이 있어야 켜진다.
  // 카메라 일괄 NTP(ONVIF SetNTP)는 3단계 서버 기능이라 아직 보낼 곳이 없다 — 줄을 닫고 보내지 않았다고 알린다.
  void runNtp();
  // v.pick
  void setPreview(Preview p);
  Preview preview() const { return preview_; }
  int issueCount() const { return issues_; }
  bool offline() const { return offline_since_us_ > 0; }

 signals:
  void intentRequested(const QString& id, const QVariantMap& args);

 protected:
  void showEvent(QShowEvent* event) override;
  void hideEvent(QHideEvent* event) override;

 private:
  QWidget* buildHead();
  QWidget* buildOffline();
  QWidget* buildCrypto();
  QWidget* buildNtpBand(QWidget* parent);
  QWidget* buildCards(QWidget* parent);
  QWidget* buildIntegrity(QWidget* parent);
  QWidget* buildSide(QWidget* parent);
  QWidget* buildTime(QWidget* parent);
  // bytes · filename = 파일 응답(ApiResult::bytes · filename)이면 그 바이트 그대로 · Content-Disposition 이름
  void saveDiagnostics(const nlohmann::json& body, const QByteArray& bytes = {}, const QString& filename = {});
  // 노드 표기 — 서버가 알려 준 이름("NODE-A"), 모르면 "이 노드" · "다른 노드"
  QString selfNode() const;
  QString peerNode() const;
  void applyHealth();
  void applyIntegrity();
  void applyRecordingCard();
  void applyLinks();
  void applyTime();
  void applyCrypto();
  void reloadLinks(const QStringList& ids);
  void reloadCluster();
  // /system/health 에 volumes 가 없으면 storage.manage 일 때 GET /storage/volumes 로 저장 카드(U-046 S18)
  void reloadVolumes();
  void applyCluster();
  void applyCryptoCard();
  void refreshGrid();
  void refreshIssues();
  void wentOffline();
  void applyOffline();
  void refreshNtpRun();
  // 화면에 그리는 상태 — 서버 상태 또는 예시
  bool cryptoShown() const;
  bool staleShown() const { return offline() || preview_ == Preview::Stale; }
  qint64 cryptoSince() const;
  qint64 now() const;
  bool can(const QString& perm) const { return !deps_.can || deps_.can(perm); }
  std::vector<std::pair<QString, qint64>> skewedCameras(bool confirmed) const;

  Deps deps_;
  HealthInfo info_;
  bool has_info_ = false;
  QMap<QString, QString> names_;
  std::vector<IntegrityRow> integrity_;
  // 화면에 그린 줄 — integrity_ 에 암호 ERROR(실제 · 예시)의 녹화 중지를 얹은 것
  std::vector<IntegrityRow> shown_rows_;
  bool has_integrity_ = false;
  std::map<QString, CameraLink> links_;
  bool links_ready_ = false, links_denied_ = false;
  QMap<QString, qint64> skew_since_;  // 시계 차이가 2초를 넘은 것을 처음 본 때
  int issues_ = 0;
  qint64 offline_since_us_ = 0, last_ok_us_ = 0, crypto_since_us_ = 0;
  int retry_step_ = 0;
  quint64 gen_ = 0, igen_ = 0, lgen_ = 0, cgen_ = 0;
  ResourceSnapshot local_;
  QString reinit_state_ = QStringLiteral("idle");  // idle · busy · ok · fail
  QString reinit_message_;
  bool reinit_kat_ = false;  // 실패가 서버의 자가시험(KAT) 결과다(인증 · 권한 · 응답 없음이 아니다)
  qint64 reinit_at_us_ = 0;
  bool ntp_open_ = false;
  Preview preview_ = Preview::Now;
  qint64 preview_since_us_ = 0;
  IntegrityOptions integrity_opt_;
  // GET /api/v1/cluster/status(cluster.manage) — valid=false 면 못 받음
  ClusterBrief cluster_;
  ResourceMetric storage_volumes_;  // GET /storage/volumes 로 본 가장 찬 볼륨(percent < 0 이면 없음)
  quint64 vgen_ = 0;
  int cluster_status_ = 0;  // 마지막 HTTP 상태(0 = 아직 · 응답 없음)
  LinkSummary link_summary_;

  ui::kit::Badge* issue_badge_;
  QButtonGroup* preview_group_;
  QLabel* preview_note_;
  QPushButton* offline_retry_;
  QLabel* switch_text_;
  StatusText* switch_state_;
  QLineEdit* ntp_reason_;
  QLineEdit* ntp_check_;
  QLabel* ntp_check_label_;
  QLabel* ntp_targets_;
  QPushButton* ntp_apply_;
  StatusText* ntp_note_;
  QLabel* updated_;
  QWidget* offline_band_;
  StatusText* offline_text_;
  QLabel* offline_detail_;
  QWidget* crypto_band_;
  QLabel* crypto_stop_;
  QLabel* crypto_since_;
  QLabel* reinit_hint_;
  StatusText* reinit_result_;
  QLabel* reinit_time_;
  QPushButton* reinit_;
  QPushButton* reinit_again_;
  QLabel* demote_;
  QWidget* ntp_band_;
  StatusText* ntp_title_;
  QLabel* ntp_names_;
  QScrollArea* scroll_;
  QWidget* body_;
  ui::kit::ScreenState* cards_state_;
  StatCard* rec_card_;
  StatCard* conn_card_;
  StatCard* storage_card_;
  StatCard* crypto_card_;
  StatCard* cluster_card_;
  StatCard* license_card_;
  QWidget* integrity_card_;
  ui::kit::ScreenState* integrity_state_;
  IntegrityGrid* grid_;
  QLabel* folded_;
  QPushButton* show_all_;
  QPushButton* diag_link_;
  QString diag_camera_;
  QWidget* time_card_;
  ui::kit::ScreenState* time_state_;
  QGridLayout* time_grid_;
  // S18-04 표의 줄 — 미리 만든 칸에 글만 바꾼다(흐림 효과가 걸린 채 위젯을 새로 만들면 줄 높이가 잡히지 않아 겹쳤다)
  struct TimeRow {
    QLabel* target;
    QLabel* offset;
    StatusText* state;
  };
  std::vector<TimeRow> time_rows_;
  QPushButton* export_;
  QLabel* step2_title_;
  QLabel* peer_name_;
  QPushButton* ntp_;
  QWidget* ntp_confirm_;
  QLabel* ntp_confirm_title_;
  QLabel* node_name_;
  StatusText* node_state_;
  StatusText* selftest_;
  QLabel* server_selftest_name_ = nullptr;
  StatusText* server_selftest_ = nullptr;
  QPushButton* server_selftest_run_ = nullptr;
  quint64 selftest_gen_ = 0;
  QLabel* decoder_;
  QLabel* gpu_;
  QLabel* render_;
  StatusText* auto_action_;
  QTimer* refresh_;
  QTimer* integrity_timer_;
  QTimer* retry_;
  QTimer* client_timer_;
  sysmon::LocalResourceSampler* sampler_ = nullptr;
};

}  // namespace nvr::client::screens::health
