#pragma once
// 이중화 상태 — 설정 작업 공간의 페이지 "cluster"(objectName S14). 와이어프레임 Cluster.dc.html.
//   머리줄: 이중화 · ? · epoch 글 · [유지보수 모드] [수동 전환…] · 보기 전용 칩
//   S14-07 띠: 전환 중(acb · "↻ NODE-B 로 전환 중…" · 녹화 이전 · 재로그인) · 독립 운영(wb · ✓ 녹화 · 라이브 · 재생 계속 · ✕ 설정 변경 막힘)
//   왼쪽: 노드 카드(S14-01 Active 상자 · 가운데 하트비트 · S14-03 설정 복제 · Standby 상자 · S14-02 증인 점선 줄 · 보관 노드 줄)
//         · S14-05 전환 이력 표
//   오른쪽: S14-04 녹화 배치 · S14-08 이 PC 연결
// GET /api/v1/cluster/status 를 보이는 동안 1초마다 다시 읽는다. 서버가 아직 주지 않는 필드(history · placement · witness_reach …)는
// 그 구역만 "서버 준비 중"으로 보인다. 수동 전환(POST /cluster/switchover)은 위험 동작 — 방식 · 예상 표 · 사유 · 공백 확인 체크.
// 권한: 조작은 cluster.manage. 없으면 버튼은 비활성 + 툴팁 + "보기 전용" 칩, 상태 응답이 403 이면 권한 없음 카드.
#include <QString>
#include <QWidget>
#include <nlohmann/json.hpp>

#include "screens/storage_cluster/storage_cluster_logic.h"

class QDialog;
class QFrame;
class QHBoxLayout;
class QLabel;
class QPushButton;
class QTimer;
class QVBoxLayout;

namespace nvr::client::net {
class RestClient;
class SessionManager;
}  // namespace nvr::client::net

namespace nvr::client::ui::kit {
class ScreenState;
}

namespace nvr::client::screens::storage_cluster {

class ClusterPage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    net::SessionManager* session = nullptr;  // 권한 · 이 PC 연결 · 서버 전환 중. 없으면(시험) 모두 허용.
  };
  static constexpr int kPollMs = 1000;

  explicit ClusterPage(Deps deps, QWidget* parent = nullptr);

  void reload();
  bool canManage() const;
  bool switching() const;
  bool requested() const { return requested_; }
  const nlohmann::json& status() const { return status_; }
  // 넘겨받을 노드(첫 Standby 피어). 없으면 빈 값.
  QString switchTarget() const;
  // 수동 전환 확인 창(openDlg — 조건이 안 되면 nullptr). 닫힐 때 스스로 지워진다.
  QDialog* askSwitchover();
  // 유지보수 모드 확인 창 — Standby 를 점검용으로 빼고 자동 장애 조치를 멈춘다(status.maintenance 가 있으면 끝내기).
  // POST /api/v1/cluster/maintenance {enable, node, reason} — 서버 계약 추가 필요(받지 않으면 창 안에 서버 준비 중).
  QDialog* askMaintenance();

 signals:
  void notice(const QString& text);

 protected:
  void showEvent(QShowEvent* event) override;
  void hideEvent(QHideEvent* event) override;

 private:
  QWidget* buildToolbar();
  QWidget* buildBanner();
  QWidget* buildBody();
  void poll();
  void fill();
  void fillNodes();
  void fillHistory();
  void refreshBanner();
  void refreshResume();
  void refreshState();

  Deps deps_;
  QTimer* timer_ = nullptr;
  bool loaded_ = false;
  bool busy_ = false;       // 상태 요청이 나가 있다(겹쳐 보내지 않는다)
  bool requested_ = false;  // 수동 전환을 보냈고 아직 역할이 바뀌지 않았다
  QString requested_to_;
  qint64 requested_epoch_ = 0;
  nlohmann::json status_;
  QList<NodeView> nodes_;

  QLabel* epoch_ = nullptr;
  QLabel* ro_ = nullptr;
  QPushButton* maint_ = nullptr;
  QPushButton* switch_ = nullptr;
  QFrame* banner_ = nullptr;
  QLabel* banner_text_ = nullptr;
  QLabel* banner_detail_ = nullptr;
  QWidget* banner_chips_ = nullptr;
  ui::kit::ScreenState* state_ = nullptr;
  QVBoxLayout* left_host_ = nullptr;
  QWidget* mid_ = nullptr;
  QVBoxLayout* right_host_ = nullptr;
  QLabel* hb_ = nullptr;
  QLabel* rtt_ = nullptr;
  QLabel* repl_ = nullptr;
  QLabel* witness_addr_ = nullptr;
  QLabel* witness_name_ = nullptr;
  QLabel* witness_ = nullptr;
  QWidget* witness_pending_ = nullptr;
  QFrame* archive_ = nullptr;
  QLabel* archive_name_ = nullptr;
  QLabel* archive_url_ = nullptr;
  QLabel* archive_state_ = nullptr;
  QLabel* pl_failover_ = nullptr;
  QLabel* pl_dual_ = nullptr;
  QLabel* pl_names_ = nullptr;
  QLabel* pl_edge_ = nullptr;
  QLabel* pl_over_ = nullptr;
  QWidget* placement_pending_ = nullptr;
  QVBoxLayout* history_rows_ = nullptr;
  QWidget* history_pending_ = nullptr;
  QLabel* history_empty_ = nullptr;
  QLabel* conn_node_ = nullptr;
  QLabel* conn_resume_ = nullptr;
  QLabel* conn_order_ = nullptr;
  QLabel* msg_ = nullptr;
};

}  // namespace nvr::client::screens::storage_cluster
