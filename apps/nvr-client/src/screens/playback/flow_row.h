#pragma once
// 줄바꿈 가로 배치 — 캔버스의 display:flex; flex-wrap:wrap 처럼 항목을 순서대로 놓다가 자리가 모자라면 다음 줄로.
// addStretch() 로 넣은 늘이개(flex-grow:1 인 빈 div)는 폭이 0 이고, 그 줄의 남는 폭을 모두 가져간다.
// S4-08 전송 줄: 전송 단추 · 배속 · ? · 늘이개 · 축척 9개 → 1440 폭에서 24h 는 첫 줄 끝, 나머지는 둘째 줄 왼쪽(캔버스와 같은 자리).
#include <QLayout>
#include <QList>

namespace nvr::client::screens::playback {

class FlowRow : public QLayout {
 public:
  explicit FlowRow(QWidget* parent = nullptr, int hspacing = 6, int vspacing = 6);
  ~FlowRow() override;

  void addItem(QLayoutItem* item) override;
  void addStretch();
  int count() const override { return int(items_.size()); }
  QLayoutItem* itemAt(int index) const override { return items_.value(index); }
  QLayoutItem* takeAt(int index) override;
  Qt::Orientations expandingDirections() const override { return Qt::Horizontal; }
  bool hasHeightForWidth() const override { return true; }
  int heightForWidth(int width) const override { return arrange(QRect(0, 0, width, 0), true); }
  QSize minimumSize() const override;
  QSize sizeHint() const override;
  void setGeometry(const QRect& rect) override;

 private:
  int arrange(const QRect& rect, bool test_only) const;
  QList<QLayoutItem*> items_;
  QList<bool> stretch_;  // items_ 와 같은 순서 — 늘이개인가
  int h_, v_;
};

}  // namespace nvr::client::screens::playback
