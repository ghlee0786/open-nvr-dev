#include "gridview/tile_widget.h"

#include <algorithm>
#include <cmath>

#include <QDateTime>
#include <QPainter>
#include <QTimeZone>

#include "common/clock.h"
#include "common/json_util.h"
#include "ui/theme.h"

namespace nvr::client::gridview {

namespace {

using Conn = LiveStatus::Conn;

// 화면 시각은 서버 표준시 기준(디자인 공통 규칙, 기본 Asia/Seoul). 설정 연동은 서버 설정 화면이 생길 때 붙인다.
QString formatTs(int64_t ts_us, const QString& fmt) {
  static const QTimeZone tz = [] {
    QTimeZone z(QByteArrayLiteral("Asia/Seoul"));
    return z.isValid() ? z : QTimeZone(QTimeZone::UTC);
  }();
  return QDateTime::fromMSecsSinceEpoch(ts_us / 1000, tz).toString(fmt);
}

// 지금부터 deadline(monoUs)까지 남은 초(올림, 0 이상)
int64_t secondsUntil(int64_t deadline_us) {
  return std::max<int64_t>(0, (deadline_us - monoUs() + 999'999) / 1'000'000);
}

bool dimmedConn(Conn c) { return c == Conn::Reconnecting || c == Conn::Error || c == Conn::AuthFailed; }

}  // namespace

std::set<TileState> tileStates(const LiveStatus& s, const TileFlags& f) {
  std::set<TileState> out;
  if (f.selected) out.insert(TileState::T2Selected);
  if (f.drop_target) out.insert(TileState::T9DropTarget);
  if (!f.has_camera) return out;
  if (f.event) out.insert(TileState::T3Event);
  if (!f.can_view || s.conn == Conn::Forbidden) {
    out.insert(TileState::T6Forbidden);
    return out;
  }
  if (f.recording) out.insert(TileState::T1Recording);
  if (s.conn == Conn::AuthFailed) {
    out.insert(TileState::T5AuthFailed);
  } else if (s.conn == Conn::Reconnecting || s.conn == Conn::Error) {
    out.insert(TileState::T4Reconnecting);
  } else if (s.conn == Conn::Live) {
    if (s.main_stream || s.switching) out.insert(TileState::T7MainSwitch);
    if (s.i_only || f.decoder_overload) out.insert(TileState::T8DecoderOverload);
  }
  return out;
}

// 영상 위 덧그림. 형제인 VideoWidget(또는 그 안의 QOpenGLWidget) 위에 쌓인다.
class TileOverlay : public QWidget {
 public:
  explicit TileOverlay(TileWidget* tile) : QWidget(tile), tile_(tile) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_NoSystemBackground);
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    const auto st = tile_->states();
    const bool has = tile_->cell_.camera.has_value();
    QFont f = font();
    f.setPointSizeF(8.5);
    p.setFont(f);
    const QFontMetrics fm(f);
    const int bar = fm.height() + 6;
    QColor band = tile_->color(u"vid");
    band.setAlpha(170);

    if (has) {
      // 상단: 오른쪽부터 배지, 남은 자리에 이름(고밀도 칸에서는 지역 경로를 빼고 줄인다)
      const QRect top(0, 0, width(), bar);
      p.fillRect(top, band);
      int right = width() - 6;
      const auto badges = tile_->badges();
      for (auto it = badges.rbegin(); it != badges.rend(); ++it) {
        const int w = fm.horizontalAdvance(it->first);
        p.setPen(it->second);
        p.drawText(QRect(right - w, 0, w, bar), Qt::AlignRight | Qt::AlignVCenter, it->first);
        right -= w + 8;
      }
      const QString title = width() < 260 ? tile_->label_.name : tile_->titleText();
      p.setPen(tile_->color(u"tx"));
      p.drawText(QRect(6, 0, std::max(0, right - 6), bar), Qt::AlignLeft | Qt::AlignVCenter,
                 fm.elidedText(title, Qt::ElideRight, std::max(0, right - 6)));

      const QString stream = tile_->streamText();
      if (!stream.isEmpty()) {
        const QRect bottom(0, height() - bar, width(), bar);
        p.fillRect(bottom, band);
        p.setPen(tile_->color(u"tx2"));
        p.drawText(bottom.adjusted(6, 0, -6, 0), Qt::AlignLeft | Qt::AlignVCenter,
                   fm.elidedText(stream, Qt::ElideRight, width() - 12));
      }
    }

    const QString msg = tile_->messageText();
    if (!msg.isEmpty()) {
      const QRect area = rect().adjusted(8, bar, -8, -bar);
      QColor pen = tile_->color(u"tx3");
      if (st.count(TileState::T9DropTarget)) pen = tile_->color(u"ac");
      else if (st.count(TileState::T4Reconnecting) || st.count(TileState::T5AuthFailed)) pen = tile_->color(u"rect");
      if (has) {
        const QRect box = fm.boundingRect(area, Qt::AlignCenter | Qt::TextWordWrap, msg).adjusted(-8, -4, 8, 4);
        p.fillRect(box, band);
      }
      p.setPen(pen);
      p.drawText(area, Qt::AlignCenter | Qt::TextWordWrap, msg);
    }

    // 테두리 2px: 이벤트(ev) 바깥, 선택(ac)은 이벤트가 있으면 그 안쪽, 드롭 대상은 파란 점선
    auto border = [&](QStringView token, Qt::PenStyle style, int inset) {
      p.setPen(QPen(tile_->color(token), 2, style));
      p.setBrush(Qt::NoBrush);
      p.drawRect(QRectF(rect()).adjusted(1 + inset, 1 + inset, -1 - inset, -1 - inset));
    };
    const bool event = st.count(TileState::T3Event) > 0;
    if (event) border(u"ev", Qt::SolidLine, 0);
    if (st.count(TileState::T2Selected)) border(u"ac", Qt::SolidLine, event ? 2 : 0);
    if (st.count(TileState::T9DropTarget)) border(u"ac", Qt::DashLine, 0);
  }

 private:
  TileWidget* tile_;
};

TileWidget::TileWidget(QWidget* parent)
    : QWidget(parent), video_(new video::VideoWidget(this)), overlay_(new TileOverlay(this)) {
  // 클릭 · 끌기 · 드롭은 GridView 가 위치로 판단한다(자식까지 통째로 건너뛴다).
  setAttribute(Qt::WA_TransparentForMouseEvents);
  video_->hide();
  tick_.setInterval(1000);
  connect(&tick_, &QTimer::timeout, this, [this] {
    if (!eventActive()) event_type_.clear();
    refresh();
  });
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] {
    update();
    overlay_->update();
  });
}

void TileWidget::setCell(const layout::Cell& cell) {
  if (cell.camera != cell_.camera) event_type_.clear();
  cell_ = cell;
  camera_ = cell.camera ? qs(*cell.camera) : QString();
  refresh();
}

void TileWidget::setLabel(const CameraLabel& label) {
  label_ = label;
  refresh();
}

void TileWidget::setHandle(LiveHandle* handle) {
  if (handle_ == handle) return;
  if (handle_) {
    disconnect(handle_, nullptr, this, nullptr);
    disconnect(handle_->pipeline(), nullptr, this, nullptr);
  }
  handle_ = handle;
  i_only_ = false;
  if (handle_) {
    connect(handle_, &LiveHandle::statusChanged, this, &TileWidget::refresh);
    // 디코더 스레드에서 나오는 신호 — 받는 쪽 문맥(this)이 있으니 큐 연결이 된다.
    connect(handle_->pipeline(), &video::LivePipeline::overloadChanged, this, [this](bool i_only) {
      i_only_ = i_only;
      refresh();
    });
    i_only_ = handle_->pipeline()->iOnly();
  } else {
    requested_px_ = {};
  }
  video_->setPipeline(handle_ ? handle_->pipeline() : nullptr);
  refresh();
}

void TileWidget::setRecording(bool recording) {
  if (recording_ == recording) return;
  recording_ = recording;
  refresh();
}

void TileWidget::setSelected(bool selected) {
  if (selected_ == selected) return;
  selected_ = selected;
  refresh();
}

void TileWidget::setDropTarget(bool on, bool swap_hint) {
  if (drop_target_ == on && swap_hint_ == swap_hint) return;
  drop_target_ = on;
  swap_hint_ = swap_hint;
  refresh();
}

void TileWidget::flashEvent(const QString& type, int64_t ts_us) {
  event_type_ = type;
  event_ts_us_ = ts_us;
  event_until_us_ = monoUs() + int64_t{kEventShowMs} * 1000;
  refresh();
}

void TileWidget::setOverlayVisible(bool visible) { video_->setOverlayVisible(visible); }

bool TileWidget::eventActive() const { return !event_type_.isEmpty() && monoUs() < event_until_us_; }

std::set<TileState> TileWidget::states() const {
  TileFlags f;
  f.has_camera = cell_.camera.has_value();
  f.can_view = label_.can_view;
  f.recording = recording_;
  f.selected = selected_;
  f.event = eventActive();
  f.drop_target = drop_target_;
  f.decoder_overload = i_only_;
  return tileStates(status(), f);
}

std::vector<std::pair<QString, QColor>> TileWidget::badges() const {
  const auto st = states();
  const LiveStatus s = status();
  std::vector<std::pair<QString, QColor>> out;
  if (st.count(TileState::T3Event))
    out.emplace_back(QStringLiteral("⚑ %1 %2").arg(event_type_, formatTs(event_ts_us_, QStringLiteral("HH:mm:ss"))),
                     color(u"evt"));
  if (st.count(TileState::T8DecoderOverload)) out.emplace_back(QStringLiteral("I-ONLY"), color(u"evt"));
  if (st.count(TileState::T7MainSwitch)) {
    if (s.switching) out.emplace_back(QStringLiteral("⟳ 전환 중"), color(u"tx2"));
    if (s.main_stream) out.emplace_back(QStringLiteral("MAIN · 자동"), color(u"ac"));
  }
  if (st.count(TileState::T1Recording)) out.emplace_back(QStringLiteral("● REC"), color(u"rect"));
  else if (cell_.camera && label_.can_view && s.conn == Conn::Live)
    out.emplace_back(QStringLiteral("○ 녹화 안 됨"), color(u"tx3"));
  return out;
}

QString TileWidget::titleText() const {
  if (!cell_.camera) return {};
  const QString name = label_.name.isEmpty() ? camera_ : label_.name;
  return label_.area_path.isEmpty() ? name : name + QStringLiteral(" · ") + label_.area_path;
}

QString TileWidget::badgeText() const {
  QStringList parts;
  for (const auto& b : badges()) parts << b.first;
  return parts.join(QStringLiteral(" · "));
}

QString TileWidget::streamText() const {
  if (!handle_) return {};
  const LiveStatus s = status();
  const auto stats = handle_->pipeline()->latency();
  QStringList parts;
  if (const auto frame = handle_->pipeline()->slot()->latest())
    parts << formatTs(frame->ts_us, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
  parts << (s.main_stream ? QStringLiteral("MAIN") : QStringLiteral("SUB"));
  const QSize size = s.video_size.isValid() ? s.video_size : QSize(stats.width, stats.height);
  if (!size.isEmpty()) parts << QStringLiteral("%1×%2").arg(size.width()).arg(size.height());
  const double fps = s.fps > 0 ? s.fps : stats.fps;
  if (fps > 0) parts << QStringLiteral("%1fps").arg(std::lround(fps));
  return parts.join(QStringLiteral(" · "));
}

QString TileWidget::messageText() const {
  if (!cell_.camera) return drop_target_ ? QStringLiteral("놓으면 배치") : QStringLiteral("카메라를 끌어다 놓으세요");
  if (drop_target_) return swap_hint_ ? QStringLiteral("놓으면 바꾸기 · Shift 교환") : QStringLiteral("놓으면 바꾸기");
  const auto st = states();
  if (st.count(TileState::T6Forbidden)) return QStringLiteral("볼 권한 없음");
  const LiveStatus s = status();
  QStringList parts;
  switch (s.conn) {
    case Conn::AuthFailed:
      parts << QStringLiteral("✕ 인증 실패 · 재시도 멈춤");
      if (!s.reason.isEmpty()) parts << s.reason;
      if (s.next_retry_us > 0) parts << QStringLiteral("%1초 후 다시 시도").arg(secondsUntil(s.next_retry_us));
      break;
    case Conn::Reconnecting:
      parts << QStringLiteral("✕ 끊김");
      if (!s.reason.isEmpty()) parts << s.reason;
      if (s.attempt > 0) parts << QStringLiteral("%1회차").arg(s.attempt);
      if (s.next_retry_us > 0) parts << QStringLiteral("%1초 후 재시도").arg(secondsUntil(s.next_retry_us));
      break;
    case Conn::Error:
      parts << QStringLiteral("✕ 오류");
      if (!s.reason.isEmpty()) parts << s.reason;
      break;
    case Conn::Connecting:
      parts << QStringLiteral("… 연결 중");
      break;
    default:
      break;
  }
  return parts.join(QStringLiteral(" · "));
}

QColor TileWidget::color(QStringView token) const {
  return cell_.camera ? ui::themeColor(ui::Theme::Dark, token) : ui::ThemeManager::instance().color(token);
}

void TileWidget::refresh() {
  const LiveStatus s = status();
  const bool dim = dimmedConn(s.conn);
  video_->setVisible(cell_.camera.has_value());
  video_->setDimmed(dim);
  // 단계 전환(T7) · 재연결(T4) 동안 파이프라인이 비어도 마지막 화면을 둔다.
  video_->setHoldLastFrame(s.switching || dim);
  const bool ticking = handle_ || eventActive();
  if (ticking && !tick_.isActive()) tick_.start();
  else if (!ticking) tick_.stop();
  update();
  overlay_->update();
}

void TileWidget::paintEvent(QPaintEvent*) {
  if (cell_.camera) return;  // 영상 칸은 VideoWidget 이 덮는다
  QPainter p(this);
  p.fillRect(rect(), color(u"pn"));
}

void TileWidget::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  video_->setGeometry(rect());
  overlay_->setGeometry(rect());
}

}  // namespace nvr::client::gridview
