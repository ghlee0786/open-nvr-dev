#pragma once
// 상태 표시줄 항목(S1-16) — 캔버스 순서: 노드(● NODE-A Active) · 다른 노드(● NODE-B Standby) · 연결 n/N · 녹화 n/N
// · ▲ 저장 F: n% · 보존 약 n일(주의 이상일 때만) · 디코더 HW/SW · ● 암호 모듈.
// ? (상태 표시줄 도움말) · [시스템 상태] · 현재 시각은 주 창 상태 표시줄 끝 묶음(statusTail)이 이미 보이므로 여기에 두지 않는다(겹치지 않게).
// 값은 서버 GET /api/v1/system/health(cameras · recording · role · kcrypto_state · volumes[{id|path, used_pct, retention_days}]
// · retention_days · connected · replication.lag_ms)와 이 PC 의 타일(디코더, 서버가 connected 를 주지 않으면 연결도)에서 온다
// — 모르는 값은 "—", 없는 항목은 숨긴다. 연결 n/N = health.connected / cameras(캔버스 46/48, 서버 전체) · 없으면 이 화면 타일.
// 다른 노드가 Standby 면 "· 지연 0.4초"(replication.lag_ms).
// 서버 전환(setFailover): switching = "✕ NODE-A 응답 없음 · ⟳ NODE-B 승격 중", done = "✕ NODE-A 끊김 · ● NODE-B Active".
// 기호(● ✕ ⟳ ▲ ◆)는 글자가 아니라 항목 앞 아이콘(record-fill · x-circle-fill · arrows-clockwise · triangle-fill · diamond-fill)이다.
// objectName: 묶음 "S1-16" · 글자 "S1-16-node|peer|connected|recording|storage|decoder|crypto"(아이콘은 같은 이름 + "-icon").
#include <QString>
#include <QWidget>
#include <nlohmann/json.hpp>

class QLabel;

namespace nvr::client::screens::live {

class LiveStatusBar : public QWidget {
  Q_OBJECT
 public:
  explicit LiveStatusBar(QWidget* parent = nullptr);

  // node = 지금 붙은 노드 id(비면 서버 주소)
  void setNode(const QString& node);
  // 다른 노드(이중화) — 이름이 비면 숨긴다. role = "standby" · "active" · ""
  void setPeer(const QString& node, const QString& role);
  void setHealth(const nlohmann::json& health);
  // 이 화면 타일: 카메라가 놓인 칸 수 · 그중 영상이 들어오는 수 · 하드웨어 · 소프트웨어 디코딩 중인 수
  void setTiles(int placed, int live, int hw, int sw);
  // "" · "switching" · "done"(배너 bannerState 와 같은 값). target = 넘어가는(넘어간) 노드(비면 다른 노드 이름)
  void setFailover(const QString& state, const QString& target = {});
  QString failover() const { return failover_; }

 private:
  struct Item {
    QWidget* box;
    QLabel *icon, *text;
  };
  Item addItem(const char* id);
  void setItem(const Item& item, const QString& icon, const char* icon_token, const QString& rich, const char* text_token);
  void refreshTexts();

  QString node_, peer_, peer_role_, failover_, target_, from_;
  nlohmann::json health_;
  int placed_ = 0, live_ = 0, hw_ = 0, sw_ = 0;
  Item node_item_, peer_item_, connected_, recording_, storage_, decoder_, crypto_;
};

}  // namespace nvr::client::screens::live
