#include "ui/icons.h"

#include <algorithm>
#include <utility>

#include <QFile>
#include <QHash>
#include <QIconEngine>
#include <QPainter>
#include <QSvgRenderer>
#include <QtMath>

#include "ui/theme.h"

namespace nvr::client::ui {

namespace {

QByteArray svgSource(const QString& name) {
  static QHash<QString, QByteArray> cache;
  auto it = cache.find(name);
  if (it == cache.end()) {
    QFile f(QStringLiteral(":/icons/%1.svg").arg(name));
    it = cache.insert(name, f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray());
  }
  return *it;
}

class TokenIconEngine : public QIconEngine {
 public:
  TokenIconEngine(QString name, QColor fixed) : name_(std::move(name)), fixed_(fixed) {}

  void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State state) override {
    const int px = std::min(rect.width(), rect.height());
    const QPixmap pm = iconPixmap(name_, px, colorFor(mode, state), painter->device()->devicePixelRatioF());
    painter->drawPixmap(QRect(rect.x() + (rect.width() - px) / 2, rect.y() + (rect.height() - px) / 2, px, px), pm);
  }
  QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override {
    return scaledPixmap(size, mode, state, 1.0);
  }
  QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State state, qreal scale) override {
    return iconPixmap(name_, std::min(size.width(), size.height()), colorFor(mode, state), scale);
  }
  QIconEngine* clone() const override { return new TokenIconEngine(name_, fixed_); }
  QString key() const override { return QStringLiteral("nvr-token-icon"); }
  bool isNull() override { return svgSource(name_).isEmpty(); }

 private:
  QColor colorFor(QIcon::Mode mode, QIcon::State state) const {
    const auto& theme = ThemeManager::instance();
    QColor c = fixed_;
    if (!c.isValid()) {
      if (mode == QIcon::Selected || state == QIcon::On) c = theme.color(u"ac");
      else if (mode == QIcon::Active) c = theme.color(u"tx");
      else c = theme.color(u"tx2");
    }
    if (mode == QIcon::Disabled) c.setAlphaF(static_cast<float>(c.alphaF() * kDisabledOpacity));
    return c;
  }

  QString name_;
  QColor fixed_;
};

}  // namespace

QIcon themedIcon(const QString& name) { return QIcon(new TokenIconEngine(name, {})); }

QIcon colorIcon(const QString& name, const QColor& color) { return QIcon(new TokenIconEngine(name, color)); }

QPixmap iconPixmap(const QString& name, int px, const QColor& color, qreal dpr) {
  if (px <= 0 || dpr <= 0) return {};
  static QHash<QString, QPixmap> cache;
  const QString key = QStringLiteral("%1|%2|%3|%4").arg(name).arg(px).arg(color.rgba(), 0, 16).arg(dpr);
  if (auto it = cache.constFind(key); it != cache.constEnd()) return *it;
  QByteArray svg = svgSource(name);
  if (svg.isEmpty()) return {};
  // 투명도는 렌더러 대신 그리는 쪽 불투명도로 준다(SVG 색에는 알파가 없다).
  svg.replace("currentColor", color.name(QColor::HexRgb).toLatin1());
  QSvgRenderer renderer(svg);
  QPixmap pm(QSize(qCeil(px * dpr), qCeil(px * dpr)));
  pm.fill(Qt::transparent);
  pm.setDevicePixelRatio(dpr);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing);
  p.setOpacity(color.alphaF());
  renderer.render(&p, QRectF(0, 0, px, px));
  p.end();
  cache.insert(key, pm);
  return pm;
}

QIcon appIcon() {
  QIcon icon;
  for (int px : {16, 32, 48, 64, 128, 256}) icon.addFile(QStringLiteral(":/app/open-nvr-client-%1.png").arg(px), QSize(px, px));
  return icon;
}

}  // namespace nvr::client::ui
