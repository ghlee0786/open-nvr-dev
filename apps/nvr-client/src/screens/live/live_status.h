#pragma once
// 상태 표시줄 항목 — 노드(Active/Standby) · 연결 n/N · 녹화 n/N · 디코더 HW/SW · 암호 모듈 ·
// ? · [시스템 상태] · 현재 시각. 값은 서버 GET /api/v1/system/health(cameras · recording · role · kcrypto_state)와
// 이 PC 의 타일(연결 · 디코더)에서 온다 — 모르는 값은 "—" 로 둔다. 저장 사용률 · 예상 보존 · 복제 지연은 서버가
// 아직 내려 주지 않아 항목을 두지 않았다(health 에 생기면 더한다).
// objectName: 묶음 "S1-16" · "S1-16-node|connected|recording|decoder|crypto|health|clock".
#include <QString>
#include <QTimer>
#include <QWidget>
#include <nlohmann/json.hpp>

class QLabel;
class QPushButton;

namespace nvr::client::screens::live {

class LiveStatusBar : public QWidget {
  Q_OBJECT
 public:
  explicit LiveStatusBar(QWidget* parent = nullptr);

  // node = 노드 id(비면 서버 주소)
  void setNode(const QString& node);
  void setHealth(const nlohmann::json& health);
  // 이 화면 타일: 카메라가 놓인 칸 수 · 그중 영상이 들어오는 수 · 하드웨어 · 소프트웨어 디코딩 중인 수
  void setTiles(int placed, int live, int hw, int sw);

 public slots:
  void tickClock();

 signals:
  void healthRequested();

 private:
  void refreshTexts();

  QString node_;
  nlohmann::json health_;
  int placed_ = 0, live_ = 0, hw_ = 0, sw_ = 0;
  QLabel *node_label_, *connected_, *recording_, *decoder_, *crypto_, *clock_;
  QPushButton* health_btn_;
  QTimer timer_;
};

}  // namespace nvr::client::screens::live
