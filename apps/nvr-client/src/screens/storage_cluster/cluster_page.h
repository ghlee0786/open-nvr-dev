#pragma once
// 이중화 상태 — 설정 작업 공간의 페이지 "cluster"(objectName S14).
//   머리줄: 제목 · epoch · 보기 전용 칩 · [수동 전환…]
//   S14-07 전환 중 · 독립 운영 띠(이 PC 가 다른 노드로 옮기는 중 · 서버가 알린 전환 진행 · 관리 계층 무응답)
//   왼쪽: S14-01 노드(역할 · epoch · oplog seq · 관리 · 녹화 · 부하 · 임대 · 하트비트 · 승격 가능) · S14-03 설정 복제(지연 10초 넘으면 주의)
//         · S14-05 전환 이력(시각 · 종류 · epoch · 감지 → 재개 · 녹화 공백 · 원인)
//   오른쪽: S14-02 증인 · S14-04 녹화 배치 · S14-08 이 PC 연결
// GET /api/v1/cluster/status 를 보이는 동안 1초마다 다시 읽는다. 서버가 아직 주지 않는 필드(history · placement · witness_reach …)는
// 그 구역만 "서버 준비 중"으로 보인다. 수동 전환(POST /cluster/switchover)은 위험 동작 — 방식 · 예상 · 사유 · 대상 노드 이름 입력.
// 권한: 보기 · 조작 모두 cluster.manage(서버 판정). 없으면 [수동 전환…] 은 비활성 + 툴팁, 상태 응답이 403 이면 권한 없음 카드.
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
  const nlohmann::json& status() const { return status_; }
  // 넘겨받을 노드(첫 Standby 피어). 없으면 빈 값.
  QString switchTarget() const;
  // 수동 전환 확인 창(조건이 안 되면 nullptr). 닫힐 때 스스로 지워진다.
  QDialog* askSwitchover();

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
  void refreshState();

  Deps deps_;
  QTimer* timer_ = nullptr;
  bool loaded_ = false;
  bool busy_ = false;  // 상태 요청이 나가 있다(겹쳐 보내지 않는다)
  bool requested_ = false;  // 수동 전환을 보냈고 아직 역할이 바뀌지 않았다
  QString requested_to_;
  nlohmann::json status_;
  QList<NodeView> nodes_;

  QLabel* epoch_ = nullptr;
  QLabel* ro_ = nullptr;
  QPushButton* switch_ = nullptr;
  QFrame* banner_ = nullptr;
  QLabel* banner_text_ = nullptr;
  ui::kit::ScreenState* state_ = nullptr;
  QHBoxLayout* nodes_box_ = nullptr;
  QLabel* repl_ = nullptr;
  QLabel* witness_ = nullptr;
  QWidget* witness_pending_ = nullptr;
  QLabel* placement_ = nullptr;
  QWidget* placement_pending_ = nullptr;
  QVBoxLayout* history_rows_ = nullptr;
  QWidget* history_pending_ = nullptr;
  QLabel* history_empty_ = nullptr;
  QLabel* conn_ = nullptr;
  QLabel* msg_ = nullptr;
};

}  // namespace nvr::client::screens::storage_cluster
