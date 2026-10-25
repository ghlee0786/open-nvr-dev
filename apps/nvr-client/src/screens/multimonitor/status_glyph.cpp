#include "screens/multimonitor/status_glyph.h"

#include <algorithm>

#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QtMath>

#include "ui/icons.h"
#include "ui/metrics.h"

namespace nvr::client::screens::multimonitor {

namespace m = ui::metrics;

namespace {

constexpr int kGlyphGap = m::kSpaceXs;  // 기호와 글자 사이

int iconPx(const QFontMetrics& fm) { return fm.ascent() >= 15 ? 16 : 12; }

// 256 격자 · 선 16 으로 직접 그리는 기호를 (크기 × dpr) 그림으로 — 오려 낸 체크는 투명이어야 해서 그림 위에서 지운다
QPixmap drawnPixmap(Glyph g, int px, const QColor& color, qreal dpr) {
  QPixmap pm(QSize(qCeil(px * dpr), qCeil(px * dpr)));
  pm.fill(Qt::transparent);
  pm.setDevicePixelRatio(dpr);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing);
  p.scale(px / 256.0, px / 256.0);
  QPen pen(color, 16, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  switch (g) {
    case Glyph::CheckCircle:  // check-circle(Fill)
      p.setPen(Qt::NoPen);
      p.setBrush(color);
      p.drawEllipse(QPointF(128, 128), 104, 104);
      p.setCompositionMode(QPainter::CompositionMode_Clear);
      p.setPen(QPen(color, 24, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));  // Clear — 색은 쓰이지 않는다(지우개)
      p.drawPolyline(QPolygonF({QPointF(84, 132), QPointF(112, 160), QPointF(172, 100)}));
      break;
    case Glyph::Check:  // check(Regular)
      p.setPen(pen);
      p.drawPolyline(QPolygonF({QPointF(40, 144), QPointF(96, 200), QPointF(224, 72)}));
      break;
    case Glyph::Warning: {  // warning(Regular) — 둥근 삼각형 + 느낌표
      p.setPen(pen);
      QPainterPath tri;
      tri.moveTo(128, 36);
      tri.lineTo(232, 212);
      tri.lineTo(24, 212);
      tri.closeSubpath();
      p.drawPath(tri);
      p.drawLine(QPointF(128, 104), QPointF(128, 144));
      p.setPen(Qt::NoPen);
      p.setBrush(color);
      p.drawEllipse(QPointF(128, 180), 12, 12);
      break;
    }
    case Glyph::Dot:  // 연결 — 가운데 점
      p.setPen(Qt::NoPen);
      p.setBrush(color);
      p.drawEllipse(QPointF(128, 128), 84, 84);
      break;
    default:
      break;
  }
  p.end();
  return pm;
}

}  // namespace

std::pair<Glyph, QString> splitGlyph(const QString& text) {
  if (text.isEmpty()) return {Glyph::None, text};
  Glyph g = Glyph::None;
  switch (text.front().unicode()) {
    case 0x2713: g = Glyph::CheckCircle; break;  // ✓
    case 0x26A0: g = Glyph::Warning; break;      // ⚠
    case 0x2691: g = Glyph::Flag; break;         // ⚑
    case 0x25CF: g = Glyph::Dot; break;          // ●
    case 0x25CB: g = Glyph::Ring; break;         // ○
    case 0x27F3: g = Glyph::Sync; break;         // ⟳
    default: return {Glyph::None, text};
  }
  QString rest = text.mid(1);
  if (rest.startsWith(QChar(0xFE0F))) rest.remove(0, 1);  // 이모지 표시 선택자
  if (rest.startsWith(QLatin1Char(' '))) rest.remove(0, 1);
  return {g, rest};
}

void paintGlyph(QPainter& p, const QRectF& r, Glyph g, const QColor& color) {
  const int px = qRound(std::min(r.width(), r.height()));
  if (px <= 0 || g == Glyph::None) return;
  const qreal dpr = p.device() ? p.device()->devicePixelRatioF() : 1.0;
  QPixmap pm;
  switch (g) {
    case Glyph::Flag: pm = ui::iconPixmap(QStringLiteral("flag-fill"), px, color, dpr); break;
    case Glyph::Ring: pm = ui::iconPixmap(QStringLiteral("circle"), px, color, dpr); break;
    case Glyph::Sync: pm = ui::iconPixmap(QStringLiteral("arrows-clockwise"), px, color, dpr); break;
    default: pm = drawnPixmap(g, px, color, dpr); break;
  }
  p.drawPixmap(QRectF(r.x() + (r.width() - px) / 2.0, r.y() + (r.height() - px) / 2.0, px, px), pm, QRectF(pm.rect()));
}

int glyphTextWidth(const QFontMetrics& fm, const QString& text) {
  const auto [g, rest] = splitGlyph(text);
  const int w = fm.horizontalAdvance(rest);
  return g == Glyph::None ? w : iconPx(fm) + (rest.isEmpty() ? 0 : kGlyphGap + w);
}

void drawGlyphText(QPainter& p, const QRect& rect, int align, const QString& text, const QColor& color) {
  const auto [g, rest] = splitGlyph(text);
  const QFontMetrics fm = p.fontMetrics();
  p.save();
  p.setPen(color);
  if (g == Glyph::None) {
    p.drawText(rect, align, fm.elidedText(text, Qt::ElideRight, rect.width()));
    p.restore();
    return;
  }
  const int px = iconPx(fm);
  const int full = glyphTextWidth(fm, text);
  int x = rect.left();
  if (align & Qt::AlignRight) x = rect.right() + 1 - std::min(full, rect.width());
  else if (align & Qt::AlignHCenter) x = rect.left() + std::max(0, (rect.width() - full) / 2);
  int y = rect.top() + (rect.height() - px) / 2;
  if (align & Qt::AlignTop) y = rect.top() + std::max(0, (fm.height() - px) / 2);
  paintGlyph(p, QRectF(x, y, px, px), g, color);
  if (!rest.isEmpty()) {
    const QRect tr(x + px + kGlyphGap, rect.top(), std::max(0, rect.right() + 1 - (x + px + kGlyphGap)), rect.height());
    p.drawText(tr, (align & ~Qt::AlignHorizontal_Mask) | Qt::AlignLeft, fm.elidedText(rest, Qt::ElideRight, tr.width()));
  }
  p.restore();
}

// ── GlyphLabel ─────────────────────────────────────────────

QSize GlyphLabel::sizeHint() const {
  const QString t = override_ == Glyph::None ? text() : QString();
  const auto [g, rest] = splitGlyph(t);
  if (g == Glyph::None && override_ == Glyph::None) return QLabel::sizeHint();
  const QFontMetrics fm(font());
  const QMargins mg = contentsMargins();
  const int w = override_ != Glyph::None ? iconPx(fm) : glyphTextWidth(fm, t);
  return {w + mg.left() + mg.right() + 2 * margin(), std::max(fm.height(), iconPx(fm)) + mg.top() + mg.bottom() + 2 * margin()};
}

void GlyphLabel::paintEvent(QPaintEvent* event) {
  const bool forced = override_ != Glyph::None;
  if (!forced && splitGlyph(text()).first == Glyph::None) return QLabel::paintEvent(event);
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  drawFrame(&p);  // 스타일시트 테두리 · 바탕
  const QRect r = contentsRect().adjusted(margin(), margin(), -margin(), -margin());
  QColor color = palette().color(foregroundRole());
  if (!isEnabled()) color.setAlphaF(static_cast<float>(color.alphaF() * 0.45));
  p.setFont(font());
  if (forced) {
    const int px = iconPx(p.fontMetrics());
    int x = r.left();
    if (alignment() & Qt::AlignRight) x = r.right() + 1 - px;
    else if (alignment() & Qt::AlignHCenter) x = r.left() + (r.width() - px) / 2;
    paintGlyph(p, QRectF(x, r.top() + (r.height() - px) / 2.0, px, px), override_, color);
    return;
  }
  int align = static_cast<int>(alignment());
  if (!(align & Qt::AlignVertical_Mask)) align |= Qt::AlignVCenter;
  drawGlyphText(p, r, align, text(), color);
}

// ── GlyphDelegate ──────────────────────────────────────────

void GlyphDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const {
  // 줄 바탕(BackgroundRole) — 스타일시트 ::item 규칙이 있으면 스타일이 모델 바탕을 그리지 않아 여기서 먼저 칠한다
  if (const QVariant bg = index.data(Qt::BackgroundRole); bg.canConvert<QBrush>())
    painter->fillRect(option.rect, bg.value<QBrush>());
  QStyleOptionViewItem opt = option;
  initStyleOption(&opt, index);
  if (splitGlyph(opt.text).first == Glyph::None) return QStyledItemDelegate::paint(painter, option, index);
  const QString text = opt.text;
  opt.text.clear();
  const QWidget* w = opt.widget;
  QStyle* style = w ? w->style() : nullptr;
  if (!style) return QStyledItemDelegate::paint(painter, option, index);
  style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, w);
  QStyleOptionViewItem tr = opt;
  tr.text = text;
  const QRect r = style->subElementRect(QStyle::SE_ItemViewItemText, &tr, w);
  painter->save();
  painter->setRenderHint(QPainter::Antialiasing);
  painter->setFont(opt.font);
  drawGlyphText(*painter, r.adjusted(2, 0, -2, 0), static_cast<int>(opt.displayAlignment), text, opt.palette.color(QPalette::Text));
  painter->restore();
}

QSize GlyphDelegate::sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const {
  QSize s = QStyledItemDelegate::sizeHint(option, index);
  QStyleOptionViewItem opt = option;
  initStyleOption(&opt, index);
  if (splitGlyph(opt.text).first == Glyph::None) return s;
  const QFontMetrics fm(opt.font);
  s.rwidth() += glyphTextWidth(fm, opt.text) - fm.horizontalAdvance(opt.text);
  return s;
}

}  // namespace nvr::client::screens::multimonitor
