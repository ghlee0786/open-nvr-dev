#pragma once
// 이 PC 에서 지금 열려 있는 라이브 타일(주 창 · 분리 창 모두)의 파이프라인을 찾는다 — 진단 화면은 통계를 읽기만 한다.
// 그리드 오른쪽 클릭 메뉴도 여기 둔다: 타일이 처리하지 않은 오른쪽 클릭이 그리드까지 올라오면 [스트림 진단]을 띄운다.
#include <functional>
#include <vector>

#include <QObject>
#include <QString>

namespace nvr::client::video {
class LivePipeline;
}

namespace nvr::client::screens::health {

struct LiveTap {
  QString camera;
  video::LivePipeline* pipeline = nullptr;
};

// camera 가 비었으면 모든 타일
std::vector<LiveTap> openLives(const QString& camera = {});

// 앱 전체 이벤트 필터 — 그리드(gridview::GridView)에 닿은 오른쪽 클릭 아래 타일의 카메라로 메뉴를 띄운다.
class TileMenuFilter : public QObject {
  Q_OBJECT
 public:
  using Diagnose = std::function<void(const QString& camera)>;
  TileMenuFilter(Diagnose diagnose, QObject* parent = nullptr);

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  Diagnose diagnose_;
};

}  // namespace nvr::client::screens::health
