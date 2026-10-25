#include "ui/popup_frame.h"

#include <algorithm>
#include <vector>

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include "ui/metrics.h"

namespace nvr::client::ui {

namespace {

struct ShadowSpec {
  int y, blur;
};

ShadowSpec shadowOf(Elevation e) {
  return e == Elevation::E2 ? ShadowSpec{metrics::kShadowE2Y, metrics::kShadowE2Blur}
                            : ShadowSpec{metrics::kShadowE1Y, metrics::kShadowE1Blur};
}

// 한 줄(또는 한 열) 상자 흐림 — 밖은 0. src · dst 는 같은 길이, stride 간격.
void boxLine(const float* src, float* dst, int n, int stride, int r) {
  const float scale = 1.0f / static_cast<float>(2 * r + 1);
  float sum = 0;
  for (int i = 0; i <= std::min(r, n - 1); ++i) sum += src[i * stride];
  for (int i = 0; i < n; ++i) {
    dst[i * stride] = sum * scale;
    const int add = i + r + 1, sub = i - r;
    if (add < n) sum += src[add * stride];
    if (sub >= 0) sum -= src[sub * stride];
  }
}

}  // namespace

QImage popupShadowImage(const QSize& size, const QRect& panel, int radius, int y, int blur, const QColor& color) {
  QImage img(size, QImage::Format_ARGB32_Premultiplied);
  img.fill(Qt::transparent);
  if (size.isEmpty() || !color.isValid()) return img;
  // 판 모양(알파만)을 y 만큼 내려 그린 뒤 가로 · 세로 상자 흐림 세 번(≈ 가우스, sigma ≈ blur / 2 — CSS 의 blur 반경)
  QImage mask(size, QImage::Format_Alpha8);
  mask.fill(0);
  {
    QPainter p(&mask);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(Qt::black);
    p.drawRoundedRect(QRectF(panel.translated(0, y)), radius, radius);
  }
  const int w = size.width(), h = size.height();
  std::vector<float> a(static_cast<size_t>(w) * h), b(a.size());
  for (int row = 0; row < h; ++row) {
    const uchar* line = mask.constScanLine(row);
    for (int x = 0; x < w; ++x) a[static_cast<size_t>(row) * w + x] = line[x] / 255.0f;
  }
  const int r = std::max(1, blur / 2);
  for (int pass = 0; pass < 3; ++pass) {
    for (int row = 0; row < h; ++row) boxLine(&a[static_cast<size_t>(row) * w], &b[static_cast<size_t>(row) * w], w, 1, r);
    for (int x = 0; x < w; ++x) boxLine(&b[x], &a[x], h, w, r);
  }
  const float alpha = static_cast<float>(color.alphaF());
  for (int row = 0; row < h; ++row) {
    auto* out = reinterpret_cast<QRgb*>(img.scanLine(row));
    for (int x = 0; x < w; ++x) {
      const int v = std::clamp(static_cast<int>(a[static_cast<size_t>(row) * w + x] * alpha * 255.0f + 0.5f), 0, 255);
      out[x] = qPremultiply(qRgba(color.red(), color.green(), color.blue(), v));
    }
  }
  return img;
}

PopupFrame::PopupFrame(QWidget* parent, int radius, Elevation elevation)
    // 창 둘레의 OS 그림자(사각형)는 끈다 — 둥근 판 둘레의 그림자는 직접 그린다
    : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint),
      radius_(radius),
      elevation_(elevation) {
  setAttribute(Qt::WA_TranslucentBackground);  // 판 밖(모서리 · 그림자 여백)은 투명
  // 판 안의 배치는 여백 안쪽에서 시작한다(QLayout 은 contentsRect 에 놓는다)
  setContentsMargins(shadowMargins());
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] { update(); });
}

bool PopupFrame::event(QEvent* event) {
  const bool done = QFrame::event(event);
  // QFrame 은 스타일이 바뀌거나 다듬어질 때(QSS 적용 · 테마 전환) 틀 두께로 contentsMargins 를 다시 정한다 —
  // 그림자 여백을 되돌려 놓는다(그러지 않으면 배치가 판 밖 그림자 여백까지 퍼진다).
  switch (event->type()) {
    case QEvent::Polish:
    case QEvent::StyleChange:
    case QEvent::Show:
      if (contentsMargins() != shadowMargins()) setContentsMargins(shadowMargins());
      break;
    default: break;
  }
  return done;
}

QMargins PopupFrame::shadowMargins() const {
  const ShadowSpec s = shadowOf(elevation_);
  return {s.blur, std::max(0, s.blur - s.y), s.blur, s.blur + s.y};
}

QRect PopupFrame::panelRect() const { return rect().marginsRemoved(shadowMargins()); }

void PopupFrame::setPanelWidth(int width) {
  const QMargins m = shadowMargins();
  setFixedWidth(width + m.left() + m.right());
}

void PopupFrame::movePanelTo(const QPoint& global) {
  const QMargins m = shadowMargins();
  move(global - QPoint(m.left(), m.top()));
}

QPoint PopupFrame::panelPos() const {
  const QMargins m = shadowMargins();
  return pos() + QPoint(m.left(), m.top());
}

void PopupFrame::rebuildShadow() {
  const auto& tm = ThemeManager::instance();
  const ShadowSpec s = shadowOf(elevation_);
  shadow_ = popupShadowImage(size(), panelRect(), radius_, s.y, s.blur, tm.color(u"sh"));
  shadow_size_ = size();
  shadow_theme_ = tm.theme();
}

void PopupFrame::paintEvent(QPaintEvent*) {
  const auto& tm = ThemeManager::instance();
  if (shadow_size_ != size() || shadow_theme_ != tm.theme() || shadow_.isNull()) rebuildShadow();
  QPainter p(this);
  p.drawImage(0, 0, shadow_);
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(QPen(tm.color(u"ln3"), 1));
  p.setBrush(tm.color(u"pn"));
  p.drawRoundedRect(QRectF(panelRect()).adjusted(0.5, 0.5, -0.5, -0.5), radius_, radius_);
}

void PopupFrame::mousePressEvent(QMouseEvent* event) {
  // 여는 버튼 위를 눌렀으면 닫기만 하고 그 누름을 버튼에 다시 보내지 않는다(다시 열리지 않게)
  const QPoint global = event->globalPosition().toPoint();
  const bool on_opener = opener_ && opener_->isVisible() && opener_->rect().contains(opener_->mapFromGlobal(global));
  setAttribute(Qt::WA_NoMouseReplay, on_opener);
  if (!panelRect().contains(event->position().toPoint())) {
    // 그림자 여백도 바깥 — Qt 는 창 안의 누름으로 보므로 직접 닫는다
    event->accept();
    close();
    return;
  }
  QFrame::mousePressEvent(event);
}

}  // namespace nvr::client::ui
