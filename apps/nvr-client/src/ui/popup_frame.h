#pragma once
// 떠 있는 팝업(? 도움말 · AppBar 리소스)의 틀. 모서리 밖을 투명하게 두려고 WA_TranslucentBackground 를 켜면 Qt 는
// QSS 바탕(PE_Widget)을 그리지 않는다(WA_NoSystemBackground 가 함께 켜진다) — 그래서 바탕 pn · 테두리 ln3 1px ·
// 둥근 모서리를 직접 그린다. 테마가 바뀌면 다시 그린다.
//
// 그림자(디자인 시스템 6절 e1 · e2 = box-shadow 0 y blur var(--sh)): 투명 창에는 OS(DWM) 그림자가 붙지 않고
// (레이어드 창) offscreen 그림에도 없다. 그래서 판 둘레에 투명 여백(shadowMargins)을 두고, 판 모양을 한 번 흐려 둔
// 그림(크기 · 테마가 바뀔 때만 다시 만든다)을 그 여백에 그린다. 창 크기 = 판 + 여백 — 자리 · 폭은 panel* 로 다룬다.
// 그림자 여백을 누르면 바깥을 누른 것처럼 닫는다.
#include <QFrame>
#include <QImage>
#include <QPointer>

#include "ui/theme.h"

namespace nvr::client::ui {

enum class Elevation { E1, E2 };  // e1 = 메뉴 · 팝오버 · ? 팝업, e2 = 대화 상자 · 리소스 팝업

class PopupFrame : public QFrame {
  Q_OBJECT
 public:
  // radius = metrics::kRadiusLg(? 팝업 · 메뉴) 또는 kRadiusXl(리소스 팝업 · 카드)
  PopupFrame(QWidget* parent, int radius, Elevation elevation = Elevation::E1);
  int radius() const { return radius_; }
  Elevation elevation() const { return elevation_; }

  // 판 둘레의 그림자 여백(왼쪽 · 오른쪽 = blur, 위 = blur - y, 아래 = blur + y)
  QMargins shadowMargins() const;
  // 보이는 판(바탕 · 테두리)의 자리 — 위젯 좌표
  QRect panelRect() const;
  // 판의 폭을 고정한다(창 폭 = 판 폭 + 좌우 그림자 여백)
  void setPanelWidth(int width);
  // 판의 왼쪽 위가 global 에 오게 옮긴다 / 지금 판의 왼쪽 위(전역 좌표)
  void movePanelTo(const QPoint& global);
  QPoint panelPos() const;

  // 이 위젯(여는 버튼) 위를 눌러 팝업이 닫히면 그 누름을 버튼에 다시 보내지 않는다 — 열린 채로 ? 를 다시 누르면
  // 닫히기만 한다(캔버스 Help.toggle). 다시 보내면 닫히자마자 다시 열린다.
  void setOpener(QWidget* opener) { opener_ = opener; }

 protected:
  bool event(QEvent* event) override;
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;

 private:
  void rebuildShadow();

  int radius_;
  Elevation elevation_;
  QPointer<QWidget> opener_;
  QImage shadow_;
  QSize shadow_size_;
  Theme shadow_theme_ = Theme::Dark;
};

// 흐린 그림자 그림(판 모양 rect 를 y 만큼 내려 sigma = blur / 2 로 흐린 것, 색 = color). 시험에서도 본다.
QImage popupShadowImage(const QSize& size, const QRect& panel, int radius, int y, int blur, const QColor& color);

}  // namespace nvr::client::ui
