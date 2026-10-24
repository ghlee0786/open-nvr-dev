#pragma once
// 포커스 링(디자인 시스템): 키보드로 포커스가 옮겨졌을 때만, 컨트롤 바깥 2px 간격에 ac 2px 둥근 사각형.
// 스타일 기본 점선 포커스는 끄고, 앱 전체에 하나뿐인 QFocusFrame 이 포커스된 위젯을 따라다니며 그린다.
// 스스로 포커스를 그리는 위젯(입력 상자의 :focus 테두리 · 그리드의 선택 타일)은 링을 붙이지 않는다 —
// 그런 위젯은 동적 속성 nvrOwnFocus=true 를 둔다(QLineEdit · QAbstractSpinBox · QTextEdit 은 따로 둘 필요 없음).
#include <QProxyStyle>

class QWidget;

namespace nvr::client::ui {

// Fusion 에 포커스 링 규칙만 더한 스타일
class FocusRingStyle : public QProxyStyle {
 public:
  FocusRingStyle();
  void drawPrimitive(PrimitiveElement pe, const QStyleOption* option, QPainter* painter,
                     const QWidget* widget) const override;
  int pixelMetric(PixelMetric metric, const QStyleOption* option, const QWidget* widget) const override;
};

// 앱 이벤트 필터를 한 번 건다(ThemeManager 가 부른다).
void installFocusRing();
// 지금 링이 보이는 위젯(없으면 nullptr) — 시험용
QWidget* focusRingTarget();

}  // namespace nvr::client::ui
