#pragma once
// 떠 있는 팝업(? 도움말 · AppBar 리소스)의 틀. 모서리 밖을 투명하게 두려고 WA_TranslucentBackground 를 켜면 Qt 는
// QSS 바탕(PE_Widget)을 그리지 않는다(WA_NoSystemBackground 가 함께 켜진다) — 그래서 바탕 pn · 테두리 ln3 1px ·
// 둥근 모서리를 직접 그린다(디자인 시스템 6절 e1 · e2: 그림자 대신 ln3 테두리). 테마가 바뀌면 다시 그린다.
#include <QFrame>

namespace nvr::client::ui {

class PopupFrame : public QFrame {
  Q_OBJECT
 public:
  // radius = metrics::kRadiusLg(? 팝업 · 메뉴) 또는 kRadiusXl(리소스 팝업 · 카드)
  PopupFrame(QWidget* parent, int radius);
  int radius() const { return radius_; }

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  int radius_;
};

}  // namespace nvr::client::ui
