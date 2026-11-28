#include "video/video_widget.h"

#include <algorithm>

#include <QGuiApplication>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLWidget>
#include <QPainter>
#include <QVBoxLayout>

#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::video {

namespace {

// 영상 배경 · 오버레이 색은 테마와 무관한 영상 고정색 표에서 읽는다(싱글턴을 깨우지 않는 순수 함수).
QColor vidColor() { return ui::videoColor(u"vbg"); }

// 오프스크린 · minimal 플랫폼이나 드라이버가 없는 PC 에서는 컨텍스트를 못 만든다 — 그때는 소프트웨어 경로.
bool openGlAvailable() {
  static const bool ok = [] {
    const QString platform = QGuiApplication::platformName();
    if (platform == QLatin1String("offscreen") || platform == QLatin1String("minimal")) return false;
    QOpenGLContext ctx;
    if (!ctx.create()) return false;
    QOffscreenSurface surface;
    surface.setFormat(ctx.format());
    surface.create();
    if (!surface.isValid() || !ctx.makeCurrent(&surface)) return false;
    ctx.doneCurrent();
    return true;
  }();
  return ok;
}

// BT.601 제한 범위 — 소프트웨어 경로(swscale 기본)와 같은 색이 나오게 맞춘다.
constexpr const char* kVertexShader = R"(
attribute vec2 pos;
varying vec2 uv;
void main() {
  uv = vec2((pos.x + 1.0) * 0.5, (1.0 - pos.y) * 0.5);
  gl_Position = vec4(pos, 0.0, 1.0);
})";

constexpr const char* kFragmentShader = R"(
#ifdef GL_ES
precision mediump float;
#endif
uniform sampler2D ty;
uniform sampler2D tu;
uniform sampler2D tv;
uniform int fmt;  // 0 NV12 · 1 YUV420P · 2 BGRA
varying vec2 uv;
void main() {
  if (fmt == 2) {
    vec4 c = texture2D(ty, uv);
    gl_FragColor = vec4(c.b, c.g, c.r, 1.0);
    return;
  }
  float y = 1.1643 * (texture2D(ty, uv).r - 0.0625);
  float u;
  float v;
  if (fmt == 0) {
    vec4 c = texture2D(tu, uv);
    u = c.r - 0.5;
    v = c.a - 0.5;
  } else {
    u = texture2D(tu, uv).r - 0.5;
    v = texture2D(tv, uv).r - 0.5;
  }
  gl_FragColor = vec4(y + 1.5958 * v, y - 0.39173 * u - 0.8129 * v, y + 2.017 * u, 1.0);
})";

}  // namespace

OverlayMode nextOverlayMode(OverlayMode mode) {
  switch (mode) {
    case OverlayMode::Off: return OverlayMode::Summary;
    case OverlayMode::Summary: return OverlayMode::Detail;
    case OverlayMode::Detail: break;
  }
  return OverlayMode::Off;
}

// OpenGL 경로. 텍스처는 프레임마다 다시 올린다(복사 경로 — D3D11 공유 zero-copy 는 쓰지 않는다).
class GlVideoView : public QOpenGLWidget, protected QOpenGLFunctions {
 public:
  explicit GlVideoView(VideoWidget* owner) : QOpenGLWidget(owner), owner_(owner) {
    // 표시 직후 = 버퍼 교체가 끝난 뒤
    connect(this, &QOpenGLWidget::frameSwapped, this, [this] {
      if (pending_) owner_->displayed(pending_);
      pending_.reset();
    });
  }

  ~GlVideoView() override {
    if (!context()) return;
    makeCurrent();
    if (textures_[0]) glDeleteTextures(3, textures_);
    program_.reset();
    doneCurrent();
  }

 protected:
  void initializeGL() override {
    initializeOpenGLFunctions();
    glGenTextures(3, textures_);
    for (GLuint t : textures_) {
      glBindTexture(GL_TEXTURE_2D, t);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    program_ = std::make_unique<QOpenGLShaderProgram>();
    program_->addShaderFromSourceCode(QOpenGLShader::Vertex, kVertexShader);
    program_->addShaderFromSourceCode(QOpenGLShader::Fragment, kFragmentShader);
    program_->bindAttributeLocation("pos", 0);
    if (!program_->link()) program_.reset();
  }

  void paintGL() override {
    // 직접 GL 호출은 beginNativePainting 안에서 — 그 뒤 QPainter 덧그림(흐림 · 오버레이)이 GL 상태에 밟히지 않게
    QPainter p(this);
    p.beginNativePainting();
    const QColor bg = vidColor();
    glClearColor(bg.redF(), bg.greenF(), bg.blueF(), 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    bool fresh = false;
    const auto frame = owner_->takeFrame(&fresh);
    if (frame && program_) draw(*frame, fresh);
    p.endNativePainting();
    owner_->paintDecorations(p);
    p.end();
    if (fresh) pending_ = frame;
  }

 private:
  void upload(int i, const QByteArray& plane, int stride_px, int w, int h, GLenum format) {
    glActiveTexture(GL_TEXTURE0 + i);
    glBindTexture(GL_TEXTURE_2D, textures_[i]);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, stride_px);
    glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(format), w, h, 0, format, GL_UNSIGNED_BYTE, plane.constData());
  }

  void draw(const VideoFrame& f, bool fresh) {
    const int cw = (f.width + 1) / 2, ch = (f.height + 1) / 2;
    if (fresh) {
      // 바꾼 언팩 상태는 되돌린다 — 남겨 두면 뒤이은 QPainter 의 글리프 텍스처 업로드가 어긋나 글자가 깨진다.
      glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
      switch (f.format) {
        case VideoFrame::Format::NV12:
          upload(0, f.planes[0], f.strides[0], f.width, f.height, GL_LUMINANCE);
          upload(1, f.planes[1], f.strides[1] / 2, cw, ch, GL_LUMINANCE_ALPHA);
          break;
        case VideoFrame::Format::YUV420P:
          upload(0, f.planes[0], f.strides[0], f.width, f.height, GL_LUMINANCE);
          upload(1, f.planes[1], f.strides[1], cw, ch, GL_LUMINANCE);
          upload(2, f.planes[2], f.strides[2], cw, ch, GL_LUMINANCE);
          break;
        case VideoFrame::Format::BGRA:
          upload(0, f.planes[0], f.strides[0] / 4, f.width, f.height, GL_RGBA);
          break;
      }
      glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
      glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    }
    const int fmt = f.format == VideoFrame::Format::NV12 ? 0 : f.format == VideoFrame::Format::YUV420P ? 1 : 2;
    for (int i = 0; i < 3; ++i) {
      glActiveTexture(GL_TEXTURE0 + i);
      glBindTexture(GL_TEXTURE_2D, textures_[i]);
    }
    const QRect r = owner_->fitRect(f);
    const qreal dpr = devicePixelRatioF();
    glViewport(qRound(r.x() * dpr), qRound((height() - r.bottom() - 1) * dpr), qRound(r.width() * dpr),
               qRound(r.height() * dpr));
    static const GLfloat quad[] = {-1, -1, 1, -1, -1, 1, 1, 1};
    program_->bind();
    program_->setUniformValue("ty", 0);
    program_->setUniformValue("tu", 1);
    program_->setUniformValue("tv", 2);
    program_->setUniformValue("fmt", fmt);
    program_->enableAttributeArray(0);
    program_->setAttributeArray(0, GL_FLOAT, quad, 2);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    program_->disableAttributeArray(0);
    program_->release();
    glActiveTexture(GL_TEXTURE0);
    glViewport(0, 0, qRound(width() * dpr), qRound(height() * dpr));
  }

  VideoWidget* owner_;
  std::unique_ptr<QOpenGLShaderProgram> program_;
  GLuint textures_[3] = {};
  std::shared_ptr<const VideoFrame> pending_;
};

VideoWidget::VideoWidget(QWidget* parent) : QWidget(parent) {
  setAttribute(Qt::WA_OpaquePaintEvent);
  if (openGlAvailable()) {
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    gl_ = new GlVideoView(this);
    lay->addWidget(gl_);
  }
}

VideoWidget::~VideoWidget() = default;

void VideoWidget::setPipeline(LivePipeline* pipeline) {
  if (pipeline_ == pipeline) return;
  if (pipeline_) disconnect(pipeline_, nullptr, this, nullptr);
  pipeline_ = pipeline;
  if (pipeline_) connect(pipeline_, &LivePipeline::frameReady, this, &VideoWidget::requestRepaint);
  requestRepaint();
}

void VideoWidget::setOverlayMode(OverlayMode mode) {
  if (overlay_ == mode) return;
  overlay_ = mode;
  requestRepaint();
}

OverlayMode VideoWidget::effectiveOverlayMode() const {
  if (overlay_ == OverlayMode::Detail && height() < kDetailMinHeight) return OverlayMode::Summary;
  return overlay_;
}

void VideoWidget::setOverlayTopInset(int px) {
  if (overlay_top_ == px) return;
  overlay_top_ = px;
  requestRepaint();
}

void VideoWidget::setHoldLastFrame(bool hold) {
  hold_ = hold;
  requestRepaint();
}

void VideoWidget::setDimmed(bool dimmed) {
  if (dimmed_ == dimmed) return;
  dimmed_ = dimmed;
  requestRepaint();
}

QImage VideoWidget::lastFrameImage() const {
  if (!shown_) return {};
  return gl_ ? toImage(*shown_) : image_;
}

void VideoWidget::requestRepaint() {
  // update() 는 다음 화면 갱신까지 합쳐지므로 frameReady 가 몰려도 그리기는 한 번이다.
  if (gl_) gl_->update();
  else update();
}

std::shared_ptr<const VideoFrame> VideoWidget::takeFrame(bool* fresh) {
  auto latest = pipeline_ ? pipeline_->slot()->latest() : nullptr;
  if (!latest && !hold_) {
    shown_.reset();
    image_ = QImage();
  }
  *fresh = latest && latest != shown_;
  if (*fresh) shown_ = latest;
  return shown_;
}

void VideoWidget::displayed(const std::shared_ptr<const VideoFrame>& frame) {
  if (pipeline_ && frame) pipeline_->markDisplayed(*frame);
}

void VideoWidget::setZoom(int factor) {
  zoom_ = factor == 2 || factor == 4 ? factor : 1;
  requestRepaint();
}

QRect VideoWidget::fitRect(const VideoFrame& f) const {
  if (f.width <= 0 || f.height <= 0) return rect();
  QSize s(f.width, f.height);
  s.scale(size(), Qt::KeepAspectRatio);
  s *= zoom_;  // 디지털 줌 — 가운데를 두고 키운 사각형(밖은 잘린다)
  return QRect(QPoint((width() - s.width()) / 2, (height() - s.height()) / 2), s);
}

void VideoWidget::paintDecorations(QPainter& p) const {
  if (dimmed_ && shown_) {
    QColor c = vidColor();
    c.setAlpha(160);
    p.fillRect(rect(), c);
  }
  const OverlayMode mode = effectiveOverlayMode();
  if (mode == OverlayMode::Off) return;
  const LatencyStats stats = pipeline_ ? pipeline_->latency() : LatencyStats{};
  QFont font = ui::uiFont(ui::metrics::kTextXs);
  ui::setTabularNumbers(font);
  p.setFont(font);
  const QFontMetrics fm(font);
  using namespace ui::metrics;
  const QPoint origin(kSpaceSm, overlay_top_ + kSpaceSm);
  QString text;
  QRect box;
  if (mode == OverlayMode::Summary) {
    // 한 줄 — 좁은 타일에서는 끝을 줄인다.
    const int avail = std::max(0, width() - 2 * kSpaceSm - 2 * kSpaceSm);
    text = fm.elidedText(formatLatencySummary(stats), Qt::ElideRight, avail);
    box = QRect(origin, QSize(fm.horizontalAdvance(text), fm.height()));
  } else {
    text = formatLatencyOverlay(stats);
    box = fm.boundingRect(QRect(origin, size()), Qt::AlignLeft | Qt::AlignTop, text);
  }
  // 영상 위 글자는 반투명 바탕(vov) 위에만 둔다 — 밝은 영상에서도 대비가 남는다.
  const QRect area = box.adjusted(-kSpaceSm, -kSpace2xs, kSpaceSm, kSpace2xs).translated(kSpaceSm, kSpace2xs);
  p.fillRect(area, ui::videoColor(u"vov"));
  p.setPen(ui::videoColor(u"vtx"));
  p.drawText(area.adjusted(kSpaceSm, kSpace2xs, -kSpaceSm, -kSpace2xs), Qt::AlignLeft | Qt::AlignTop, text);
}

void VideoWidget::paintEvent(QPaintEvent*) {
  if (gl_) return;  // 안쪽 QOpenGLWidget 이 덮는다
  QPainter p(this);
  p.fillRect(rect(), vidColor());
  bool fresh = false;
  const auto frame = takeFrame(&fresh);
  if (fresh) image_ = toImage(*frame);
  if (frame && !image_.isNull()) {
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawImage(fitRect(*frame), image_);
  }
  paintDecorations(p);
  p.end();
  if (fresh) displayed(frame);
}

void VideoWidget::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  requestRepaint();
}

}  // namespace nvr::client::video
