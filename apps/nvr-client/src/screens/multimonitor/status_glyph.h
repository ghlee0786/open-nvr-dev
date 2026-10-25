#pragma once
// 창 배치 화면의 상태 기호(✓ ⚠ ⚑ ● ○ ⟳)를 글꼴 글리프 대신 아이콘으로 그린다(디자인 시스템 3절 끝 · 7절).
// 글자(text())에는 기호를 그대로 둔다 — 시험 · E2E 가 글자로 상태를 보고, 그리는 쪽만 기호를 떼어 아이콘으로 바꾼다.
//   ⚑ flag-fill · ○ circle · ⟳ arrows-clockwise = 공용 아이콘(ui/icons)
//   ✓ check-circle(Fill) · ⚠ warning(Regular) · ● 점 · 메뉴 ✓ check = 공용 리소스에 아직 없어 같은 256 격자 · 16 선 규칙으로 직접 그린다
#include <utility>

#include <QColor>
#include <QLabel>
#include <QString>
#include <QStyledItemDelegate>

class QPainter;

namespace nvr::client::screens::multimonitor {

enum class Glyph { None, CheckCircle, Check, Warning, Flag, Dot, Ring, Sync };

// "⚠ 저장 안 됨" → {Warning, "저장 안 됨"}. 앞 기호가 없으면 {None, text}
std::pair<Glyph, QString> splitGlyph(const QString& text);
// px(논리 크기) 칸에 기호를 color 로 그린다
void paintGlyph(QPainter& p, const QRectF& r, Glyph g, const QColor& color);
// 기호 + 글자 한 줄을 rect 안에 align 으로 그린다(기호가 없으면 글자만). 아이콘 크기 = 글꼴 높이에 맞춘 12 또는 16
void drawGlyphText(QPainter& p, const QRect& rect, int align, const QString& text, const QColor& color);
// drawGlyphText 가 차지하는 너비
int glyphTextWidth(const QFontMetrics& fm, const QString& text);

// 앞 기호를 아이콘으로 그리는 한 줄 QLabel. 글자 색 = 스타일시트 color(팔레트 WindowText).
class GlyphLabel : public QLabel {
  Q_OBJECT
 public:
  explicit GlyphLabel(QWidget* parent = nullptr) : QLabel(parent) {}
  // 기호를 글자와 관계없이 정한다(메뉴의 ✓ = Check)
  void setGlyphOverride(Glyph g) { override_ = g; }
  QSize sizeHint() const override;
  QSize minimumSizeHint() const override { return sizeHint(); }

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  Glyph override_ = Glyph::None;
};

// 확인 줄(캔버스 role=alertdialog) — 접근 역할 AlertMessage 로 알린다(arrange_screen 의 접근성 팩토리가 이 클래스를 본다)
class AlertStrip : public QWidget {
  Q_OBJECT
 public:
  using QWidget::QWidget;
};

// 표 칸의 앞 기호를 아이콘으로 · 줄 바탕(BackgroundRole)을 칠한다(창 목록 표의 모든 열)
class GlyphDelegate : public QStyledItemDelegate {
  Q_OBJECT
 public:
  using QStyledItemDelegate::QStyledItemDelegate;
  void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
  QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;
};

}  // namespace nvr::client::screens::multimonitor
