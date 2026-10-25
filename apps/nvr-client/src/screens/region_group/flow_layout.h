#pragma once
// 줄을 넘기는 가로 배치(캔버스 flex-wrap) — 저장 실패 띠처럼 좁은 폭에서 넘치지 않고 다음 줄로 내려간다.
// addStretch() 뒤에 넣은 항목은 그 항목들이 놓인 줄의 오른쪽 끝에 붙는다(flex-grow 빈칸).
#include <QLayout>
#include <QList>

namespace nvr::client::screens::region_group {

class FlowLayout : public QLayout {
 public:
  FlowLayout(QWidget* parent, int hspace, int vspace);
  ~FlowLayout() override;

  void addItem(QLayoutItem* item) override;
  void addStretch() { stretch_at_ = int(items_.size()); }
  int count() const override { return int(items_.size()); }
  QLayoutItem* itemAt(int index) const override { return items_.value(index); }
  QLayoutItem* takeAt(int index) override;
  Qt::Orientations expandingDirections() const override { return {}; }
  bool hasHeightForWidth() const override { return true; }
  int heightForWidth(int width) const override;
  void setGeometry(const QRect& rect) override;
  QSize sizeHint() const override;
  QSize minimumSize() const override;

 private:
  int doLayout(const QRect& rect, bool test_only) const;

  QList<QLayoutItem*> items_;
  int stretch_at_ = -1;
  int hspace_, vspace_;
};

}  // namespace nvr::client::screens::region_group
