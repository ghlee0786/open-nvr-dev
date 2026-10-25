#pragma once
// 서버 전환 배너(S1-17) — 세션이 다시 연결 중이면 "⟳ NODE-B 로 전환 중… n초 · 영상 정지 · 조작 보류 ?"(주의 바탕, 대상을 모르면
// "다른 노드로"), 새 노드로 붙으면 "✓ NODE-B 로 전환됨 · 시각 · [공백 구간 보기] ✕"(정상 바탕). 같은 노드로 돌아오면 "✓ 다시 연결됨".
// ⟳ · ✓ 는 아이콘(S1-17-icon)이고 글자에는 기호를 넣지 않는다.
// [공백 구간 보기] = 전환이 시작된 때부터 끝난 때까지 gapRequested. 평상시에는 숨는다.
// objectName: "S1-17" · 글자 "S1-17-text" · 경과 "S1-17-elapsed" · [공백 구간 보기] "S1-17-gap" · 닫기 "S1-17-close".
// 속성 bannerState = "" | "switching" | "done".
#include <QElapsedTimer>
#include <QString>
#include <QTimer>
#include <QWidget>

class QLabel;
class QPushButton;
class QToolButton;

namespace nvr::client::screens::live {

class FailoverBanner : public QWidget {
  Q_OBJECT
 public:
  explicit FailoverBanner(QWidget* parent = nullptr);

  bool switching() const { return switching_; }
  // 넘어가는(넘어간) 노드 이름
  QString target() const { return target_; }
  // false = 평상시에도 자기를 숨기지 않는다(담는 쪽이 줄을 숨긴다 — 도구줄 안의 위젯을 숨기면 도구줄 배치가 다시 보이지 않는다)
  void setAutoHide(bool on) { auto_hide_ = on; }

 public slots:
  // target = 넘어갈 노드 이름(모르면 빈 값)
  void startSwitching(const QString& target = {});
  // node 가 비면 같은 노드로 다시 붙은 것
  void finish(const QString& node);
  void dismiss();

 signals:
  void gapRequested(qint64 from_us, qint64 to_us);
  void stateChanged(const QString& state);  // bannerState 와 같은 값

 private:
  void tick();
  void setMode(const QString& mode);

  QLabel *icon_, *text_, *elapsed_, *note_;
  QPushButton* gap_;
  QToolButton* close_;
  QTimer timer_;
  QElapsedTimer since_;
  qint64 started_us_ = 0, finished_us_ = 0;
  bool switching_ = false;
  QString target_;
  bool auto_hide_ = true;
};

}  // namespace nvr::client::screens::live
