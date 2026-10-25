#include "screens/playback/playback_icons.h"

#include <QPainter>
#include <QPainterPath>

#include "ui/theme.h"

namespace nvr::client::screens::playback {

namespace {

// 24 단위 격자(캔버스 SVG viewBox 0 0 24 24)에 그린다 — 선 굵기는 크기/16 px(16px 에서 1px).
void draw(QPainter& p, Glyph g, const QColor& c, int px) {
  const double u = px / 24.0;
  QPen pen(c, px / 16.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  p.setPen(pen);
  p.setBrush(Qt::NoBrush);
  auto pt = [u](double x, double y) { return QPointF(x * u, y * u); };
  auto poly = [&](std::initializer_list<QPointF> pts, bool fill) {
    QPolygonF pg;
    for (const QPointF& q : pts) pg << pt(q.x(), q.y());
    p.setBrush(fill ? QBrush(c) : Qt::NoBrush);
    p.drawPolygon(pg);
    p.setBrush(Qt::NoBrush);
  };
  auto bar = [&](double x, double y0, double y1) { p.drawLine(pt(x, y0), pt(x, y1)); };
  switch (g) {
    case Glyph::Calendar:
      p.drawRoundedRect(QRectF(pt(3, 5), pt(21, 21)), 2 * u, 2 * u);
      p.drawLine(pt(3, 10), pt(21, 10));
      bar(8, 3, 7);
      bar(16, 3, 7);
      break;
    case Glyph::Zoom:
      p.drawEllipse(pt(11, 11), 7 * u, 7 * u);
      p.drawLine(pt(20, 20), pt(16, 16));
      p.drawLine(pt(11, 8), pt(11, 14));
      p.drawLine(pt(8, 11), pt(14, 11));
      break;
    case Glyph::Camera: {
      QPainterPath path;
      path.moveTo(pt(8, 7));
      path.lineTo(pt(10, 4));
      path.lineTo(pt(14, 4));
      path.lineTo(pt(16, 7));
      p.drawPath(path);
      p.drawRoundedRect(QRectF(pt(3, 7), pt(21, 20)), 2 * u, 2 * u);
      p.drawEllipse(pt(12, 13.5), 3.5 * u, 3.5 * u);
      break;
    }
    case Glyph::Bookmark: poly({{6, 3}, {18, 3}, {18, 21}, {12, 17}, {6, 21}}, false); break;
    case Glyph::EventPrev:
      bar(5, 6, 18);
      poly({{13, 6}, {13, 18}, {6.5, 12}}, true);
      poly({{20, 6}, {20, 18}, {13.5, 12}}, true);
      break;
    case Glyph::Reverse: poly({{17, 5}, {17, 19}, {7, 12}}, true); break;
    case Glyph::FramePrev:
      poly({{14, 6}, {14, 18}, {6, 12}}, false);
      bar(18, 6, 18);
      break;
    case Glyph::Pause:
      p.setBrush(c);
      p.setPen(Qt::NoPen);
      p.drawRoundedRect(QRectF(pt(6.5, 5), pt(10.5, 19)), u, u);
      p.drawRoundedRect(QRectF(pt(13.5, 5), pt(17.5, 19)), u, u);
      break;
    case Glyph::Play: poly({{7, 5}, {7, 19}, {17, 12}}, true); break;
    case Glyph::FrameNext:
      bar(6, 6, 18);
      poly({{10, 6}, {10, 18}, {18, 12}}, false);
      break;
    case Glyph::EventNext:
      poly({{4, 6}, {4, 18}, {10.5, 12}}, true);
      poly({{11, 6}, {11, 18}, {17.5, 12}}, true);
      bar(19, 6, 18);
      break;
    case Glyph::PanelClose:
      p.drawPolyline(QPolygonF{pt(6, 7), pt(11, 12), pt(6, 17)});
      p.drawPolyline(QPolygonF{pt(13, 7), pt(18, 12), pt(13, 17)});
      break;
    case Glyph::PanelOpen:
      p.drawPolyline(QPolygonF{pt(18, 7), pt(13, 12), pt(18, 17)});
      p.drawPolyline(QPolygonF{pt(11, 7), pt(6, 12), pt(11, 17)});
      break;
    case Glyph::SevCritical: poly({{12, 3}, {21, 12}, {12, 21}, {3, 12}}, true); break;
    case Glyph::SevWarning: poly({{12, 3}, {22, 20}, {2, 20}}, true); break;
    case Glyph::SevInfo:
      p.setBrush(c);
      p.drawEllipse(pt(12, 12), 7 * u, 7 * u);
      break;
  }
}

}  // namespace

QPixmap glyphPixmap(Glyph g, int px, const QColor& color, qreal dpr) {
  QPixmap pm(QSize(px, px) * dpr);
  pm.setDevicePixelRatio(dpr);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing);
  draw(p, g, color, px);
  return pm;
}

QIcon glyphIcon(Glyph g, const QColor& color) {
  QIcon icon;
  QColor dim = color;
  dim.setAlphaF(static_cast<float>(color.alphaF() * ui::kDisabledOpacity));
  for (qreal dpr : {1.0, 1.5, 2.0}) {
    icon.addPixmap(glyphPixmap(g, 16, color, dpr), QIcon::Normal);
    icon.addPixmap(glyphPixmap(g, 16, dim, dpr), QIcon::Disabled);
  }
  return icon;
}

}  // namespace nvr::client::screens::playback
