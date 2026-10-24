#include "gridview/tile_widget.h"

#include <algorithm>
#include <cmath>

#include <QDateTime>
#include <QPainter>
#include <QTimeZone>

#include "common/clock.h"
#include "common/json_util.h"
#include "ui/icons.h"
#include "ui/metrics.h"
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

QColor vc(QStringView token) { return ui::videoColor(token); }

QFont titleFont() { return ui::uiFont(ui::metrics::kTextXs, QFont::DemiBold); }

QFont osdFont() {
  QFont f = ui::uiFont(ui::metrics::kTextXs);
  ui::setTabularNumbers(f);  // 매초 바뀌는 OSD 시각 · fps 의 폭이 흔들리지 않게
  return f;
}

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
    using namespace ui::metrics;
    QPainter p(this);
    const auto st = tile_->states();
    const bool has = tile_->cell_.camera.has_value();
    const qreal dpr = devicePixelRatioF();
    const QFont title_font = titleFont();
    const QFontMetrics fm(title_font);
    const int bar = tile_->barHeight();
    // 영상 위 글자는 모두 vov 바탕 위에 둔다(밝은 영상에서도 대비 유지). 빈 칸은 테마 색을 따른다.
    const QColor band = vc(u"vov");
    const auto& theme = ui::ThemeManager::instance();
    auto drawIcon = [&](const QString& name, const QColor& color, int x, int center_y) {
      p.drawPixmap(x, center_y - kIconXs / 2, ui::iconPixmap(name, kIconXs, color, dpr));
    };

    if (has) {
      // 상단: 오른쪽부터 배지, 남은 자리에 이름(고밀도 칸에서는 지역 경로를 빼고 줄인다)
      p.fillRect(QRect(0, 0, width(), bar), band);
      p.setFont(title_font);
      int right = width() - kSpaceSm;
      const auto badges = tile_->badges();
      for (auto it = badges.rbegin(); it != badges.rend(); ++it) {
        const int tw = fm.horizontalAdvance(it->text);
        p.setPen(it->text_color);
        p.drawText(QRect(right - tw, 0, tw, bar), Qt::AlignRight | Qt::AlignVCenter, it->text);
        right -= tw;
        if (!it->icon.isEmpty()) {
          right -= kSpaceXs + kIconXs;
          drawIcon(it->icon, it->icon_color, right, bar / 2);
        }
        right -= kSpaceMd;
      }
      const QString title = width() < 260 ? tile_->label_.name : tile_->titleText();
      const int title_w = std::max(0, right - kSpaceSm);
      p.setPen(vc(u"vtx"));
      p.drawText(QRect(kSpaceSm, 0, title_w, bar), Qt::AlignLeft | Qt::AlignVCenter,
                 fm.elidedText(title, Qt::ElideRight, title_w));

      const QString stream = tile_->streamText();
      if (!stream.isEmpty()) {
        const QRect bottom(0, height() - bar, width(), bar);
        p.fillRect(bottom, band);
        const QFont osd = osdFont();
        p.setFont(osd);
        p.setPen(vc(u"vtx2"));
        p.drawText(bottom.adjusted(kSpaceSm, 0, -kSpaceSm, 0), Qt::AlignLeft | Qt::AlignVCenter,
                   QFontMetrics(osd).elidedText(stream, Qt::ElideRight, width() - 2 * kSpaceSm));
      }
    }

    const QString msg = tile_->messageText();
    if (!msg.isEmpty()) {
      p.setFont(title_font);
      const QString icon = tile_->messageIcon();
      const int icon_w = icon.isEmpty() ? 0 : kIconXs + kSpaceXs;
      const QRect area = rect().adjusted(kSpaceMd + icon_w, bar, -kSpaceMd, -bar);
      // 아이콘까지 한 덩어리로 가운데에 오도록 글 상자를 아이콘 폭의 반만큼 오른쪽으로 민다.
      const QRect text_box = fm.boundingRect(area, Qt::AlignCenter | Qt::TextWordWrap, msg).translated(icon_w / 2, 0);
      QColor pen = has ? vc(u"vtx3") : theme.color(u"tx3");
      if (st.count(TileState::T9DropTarget)) pen = has ? vc(u"vact") : theme.color(u"ac");
      else if (st.count(TileState::T4Reconnecting) || st.count(TileState::T5AuthFailed)) pen = vc(u"vrec");
      if (has) p.fillRect(text_box.adjusted(-kSpaceMd - icon_w, -kSpaceXs, kSpaceMd, kSpaceXs), band);
      if (!icon.isEmpty()) drawIcon(icon, pen, text_box.left() - icon_w, text_box.top() + fm.height() / 2);
      p.setPen(pen);
      p.drawText(text_box, Qt::AlignCenter | Qt::TextWordWrap, msg);
    }

    // 테두리: 끊김 · 인증 실패(vbl 1px) 또는 과부하 · 전환(vwl 1px) → 이벤트(vevl 2px) → 선택(vac 2px + 바깥 검정 1px).
    // 선택의 검정 1px 은 밝은 영상에서도 파란 테두리가 보이게 한다. 드롭 대상은 파란 점선.
    auto border = [&](const QColor& color, int w, Qt::PenStyle style, int inset) {
      QPen pen(color, w, style);
      pen.setJoinStyle(Qt::MiterJoin);
      p.setPen(pen);
      p.setBrush(Qt::NoBrush);
      const qreal half = w / 2.0;
      p.drawRect(QRectF(rect()).adjusted(inset + half, inset + half, -inset - half, -inset - half));
    };
    const bool selected = st.count(TileState::T2Selected) > 0;
    if (has && (st.count(TileState::T4Reconnecting) || st.count(TileState::T5AuthFailed)))
      border(vc(u"vbl"), 1, Qt::SolidLine, 0);
    else if (has && (st.count(TileState::T8DecoderOverload) || tile_->status().switching))
      border(vc(u"vwl"), 1, Qt::SolidLine, 0);
    if (st.count(TileState::T3Event)) border(vc(u"vevl"), 2, Qt::SolidLine, selected ? 3 : 0);
    if (selected) {
      border(QColor(Qt::black), 1, Qt::SolidLine, 0);
      border(has ? vc(u"vac") : theme.color(u"ac"), 2, Qt::SolidLine, 1);
    }
    if (st.count(TileState::T9DropTarget)) border(has ? vc(u"vac") : theme.color(u"ac"), 2, Qt::DashLine, 0);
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

void TileWidget::setRecording(std::optional<bool> recording) {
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

void TileWidget::setOverlayMode(video::OverlayMode mode) { video_->setOverlayMode(mode); }

bool TileWidget::eventActive() const { return !event_type_.isEmpty() && monoUs() < event_until_us_; }

std::set<TileState> TileWidget::states() const {
  TileFlags f;
  f.has_camera = cell_.camera.has_value();
  f.can_view = label_.can_view;
  f.recording = recording_.value_or(false);
  f.selected = selected_;
  f.event = eventActive();
  f.drop_target = drop_target_;
  f.decoder_overload = i_only_;
  return tileStates(status(), f);
}

std::vector<TileBadge> TileWidget::badges() const {
  const auto st = states();
  const LiveStatus s = status();
  std::vector<TileBadge> out;
  // 색만으로 구분하지 않는다 — 상태마다 모양이 다른 아이콘을 붙인다(녹화 = 채운 원, 주의 = 삼각형, 이벤트 = 깃발 …).
  if (st.count(TileState::T3Event))
    out.push_back({QStringLiteral("flag-fill"),
                   QStringLiteral("%1 %2").arg(event_type_, formatTs(event_ts_us_, QStringLiteral("HH:mm:ss"))),
                   vc(u"vevl"), vc(u"vev")});
  if (st.count(TileState::T8DecoderOverload))
    out.push_back({QStringLiteral("triangle-fill"), QStringLiteral("I-ONLY"), vc(u"vevl"), vc(u"vev")});
  if (st.count(TileState::T7MainSwitch)) {
    if (s.switching)
      out.push_back({QStringLiteral("arrows-clockwise"), QStringLiteral("전환 중"), vc(u"vev"), vc(u"vev")});
    if (s.main_stream) out.push_back({{}, QStringLiteral("MAIN · 자동"), {}, vc(u"vact")});
  }
  if (st.count(TileState::T1Recording)) {
    out.push_back({QStringLiteral("record-fill"), QStringLiteral("REC"), vc(u"vrecl"), vc(u"vrec")});
  } else if (cell_.camera && label_.can_view && s.conn == Conn::Live) {
    // 서버가 녹화 상태를 아직 보내지 않았으면 잘못된 경보가 되지 않게 중립으로 둔다.
    if (recording_.has_value())
      out.push_back({QStringLiteral("circle"), QStringLiteral("녹화 안 됨"), vc(u"vtx3"), vc(u"vtx3")});
    else
      out.push_back({QStringLiteral("question"), QStringLiteral("녹화 상태 모름"), vc(u"vtx3"), vc(u"vtx3")});
  }
  return out;
}

QString TileWidget::titleText() const {
  if (!cell_.camera) return {};
  const QString name = label_.name.isEmpty() ? camera_ : label_.name;
  return label_.area_path.isEmpty() ? name : name + QStringLiteral(" · ") + label_.area_path;
}

QString TileWidget::badgeText() const {
  QStringList parts;
  for (const auto& b : badges()) parts << b.text;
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
      parts << QStringLiteral("인증 실패 · 재시도 멈춤");
      if (!s.reason.isEmpty()) parts << s.reason;
      if (s.next_retry_us > 0) parts << QStringLiteral("%1초 후 다시 시도").arg(secondsUntil(s.next_retry_us));
      break;
    case Conn::Reconnecting:
      parts << QStringLiteral("끊김");
      if (!s.reason.isEmpty()) parts << s.reason;
      if (s.attempt > 0) parts << QStringLiteral("%1회차").arg(s.attempt);
      if (s.next_retry_us > 0) parts << QStringLiteral("%1초 후 재시도").arg(secondsUntil(s.next_retry_us));
      break;
    case Conn::Error:
      parts << QStringLiteral("오류");
      if (!s.reason.isEmpty()) parts << s.reason;
      break;
    case Conn::Connecting:
      parts << QStringLiteral("연결 중");
      break;
    default:
      break;
  }
  return parts.join(QStringLiteral(" · "));
}

QString TileWidget::messageIcon() const {
  if (!cell_.camera || drop_target_ || states().count(TileState::T6Forbidden)) return {};
  switch (status().conn) {
    case Conn::AuthFailed:
    case Conn::Reconnecting:
    case Conn::Error:
      return QStringLiteral("x-circle-fill");
    default:
      return {};
  }
}

int TileWidget::barHeight() const { return QFontMetrics(titleFont()).height() + ui::metrics::kSpaceSm; }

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
  p.fillRect(rect(), ui::ThemeManager::instance().color(u"pn"));
}

void TileWidget::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  video_->setGeometry(rect());
  video_->setOverlayTopInset(barHeight());
  overlay_->setGeometry(rect());
}

}  // namespace nvr::client::gridview
