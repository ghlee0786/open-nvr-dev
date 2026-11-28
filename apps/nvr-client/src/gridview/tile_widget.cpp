#include "gridview/tile_widget.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QDateTime>
#include <QPainter>
#include <QPainterPath>
#include <QTimeZone>

#include "common/clock.h"
#include "common/json_util.h"
#include "ui/icons.h"
#include "ui/metrics.h"
#include "ui/motion.h"
#include "ui/theme.h"

namespace nvr::client::gridview {

namespace {

using Conn = LiveStatus::Conn;
using S = TileState;

// 깜박임 반 주기(켜짐 · 꺼짐 각각) — 1초 주기
constexpr int64_t kBlinkHalfUs = 500'000;
// 연결 중 경과 ms · 깜박임은 이 간격으로, 그 밖에는 1초마다 다시 그린다
constexpr int kFastTickMs = 250, kSlowTickMs = 1000;

// 화면 시각은 서버 표준시 기준(디자인 공통 규칙, 기본 Asia/Seoul). 설정 연동은 서버 설정 화면이 생길 때 붙인다.
QString formatTs(int64_t ts_us, const QString& fmt) {
  static const QTimeZone tz = [] {
    QTimeZone z(QByteArrayLiteral("Asia/Seoul"));
    return z.isValid() ? z : QTimeZone(QTimeZone::UTC);
  }();
  return QDateTime::fromMSecsSinceEpoch(ts_us / 1000, tz).toString(fmt);
}

// now 부터 deadline(같은 단조 시계)까지 남은 초(올림, 0 이상)
int64_t secondsUntil(int64_t deadline_us, int64_t now_us) {
  return std::max<int64_t>(0, (deadline_us - now_us + 999'999) / 1'000'000);
}

bool dimmedConn(Conn c) { return c == Conn::Reconnecting || c == Conn::Error || c == Conn::AuthFailed; }

QColor vc(QStringView token) { return ui::videoColor(token); }

QFont titleFont() { return ui::uiFont(ui::metrics::kTextSm, QFont::DemiBold); }
QFont badgeFont() { return ui::uiFont(ui::metrics::kTextXs, QFont::DemiBold); }
QFont messageFont() { return ui::uiFont(ui::metrics::kTextSm); }

QFont osdFont() {
  QFont f = ui::uiFont(ui::metrics::kTextXs);
  ui::setTabularNumbers(f);  // 매초 바뀌는 OSD 시각 · fps 의 폭이 흔들리지 않게
  return f;
}

// 상단 · 하단 칩 안 여백(캔버스: 띠 5px 8px, 칩 1px 4px)
constexpr int kBarPadY = 5, kChipPadX = 4, kChipPadY = 1, kChipMarginY = 6;

}  // namespace

std::set<TileState> tileStates(const LiveStatus& s, const TileFlags& f) {
  std::set<TileState> out;
  if (f.selected) out.insert(S::T2Selected);
  if (f.drop_target) out.insert(S::T9DropTarget);
  if (f.locked) out.insert(S::T13Locked);
  if (!f.has_camera) return out;
  if (f.event) out.insert(f.critical ? S::T3sCritical : S::T3Event);
  if (!f.can_view || s.conn == Conn::Forbidden) {
    out.insert(S::T6Forbidden);
    return out;
  }
  // 서버 전환 중에는 연결 · 녹화 상태를 믿을 수 없다(새 노드가 확인할 때까지)
  if (f.failover) {
    out.insert(S::T12Failover);
    return out;
  }
  if (f.recording) out.insert(S::T1Recording);
  else if (f.recording_gap) out.insert(S::T11RecordingGap);
  else if (f.not_recording) out.insert(S::T10NotRecording);
  switch (s.conn) {
    case Conn::AuthFailed: out.insert(S::T5AuthFailed); break;
    case Conn::Reconnecting:
    case Conn::Error: out.insert(S::T4Reconnecting); break;
    case Conn::Connecting: out.insert(f.connect_timed_out ? S::T4Reconnecting : S::T0Connecting); break;
    case Conn::Live:
      if (f.awaiting_frame) {
        out.insert(f.connect_timed_out ? S::T4Reconnecting : S::T0Connecting);
        break;
      }
      if (f.stalled) {
        out.insert(S::T4Reconnecting);
        break;
      }
      if (s.main_stream || s.switching) out.insert(S::T7MainSwitch);
      if (s.i_only || f.decoder_overload) out.insert(S::T8DecoderOverload);
      break;
    default: break;
  }
  return out;
}

std::optional<TileState> primaryTileState(const std::set<TileState>& states) {
  // 끄는 중 · 볼 수 없음 · 영상이 없는 상태가 먼저, 그다음 이벤트 · 녹화 이상, 조작 표시, 마지막이 평상 녹화 표시.
  static constexpr TileState kOrder[] = {S::T9DropTarget,  S::T6Forbidden,       S::T12Failover,   S::T5AuthFailed,
                                         S::T4Reconnecting, S::T0Connecting,     S::T3sCritical,   S::T3Event,
                                         S::T11RecordingGap, S::T13Locked,       S::T8DecoderOverload, S::T7MainSwitch,
                                         S::T2Selected,     S::T1Recording,      S::T10NotRecording};
  for (TileState t : kOrder)
    if (states.count(t)) return t;
  return std::nullopt;
}

int64_t TileClock::mono() const { return mono_us ? mono_us() : monoUs(); }
int64_t TileClock::wall() const { return wall_us ? wall_us() : wallUs(); }

bool eventBorderVisible(int64_t elapsed_us) {
  if (elapsed_us >= int64_t{TileWidget::kEventBlinkMs} * 1000) return true;
  return (std::max<int64_t>(0, elapsed_us) / kBlinkHalfUs) % 2 == 0;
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
    const bool compact = width() < TileWidget::kCompactWidth;
    const qreal dpr = devicePixelRatioF();
    const int bar = tile_->barHeight();
    // 영상 위 글자는 모두 vov 바탕 위에 둔다(밝은 영상에서도 대비 유지). 빈 칸은 테마 색을 따른다.
    const QColor band = vc(u"vov");
    const auto& theme = ui::ThemeManager::instance();
    auto drawIcon = [&](const QString& name, const QColor& color, int x, int center_y) {
      p.drawPixmap(x, center_y - kIconXs / 2, ui::iconPixmap(name, kIconXs, color, dpr));
    };
    const QFont osd = osdFont();
    const QFontMetrics ofm(osd);
    const int chip_h = ofm.height() + 2 * kChipPadY;
    const int bottom_inset = chip_h + kChipMarginY;

    if (has) {
      // 상단 띠: 오른쪽부터 배지 · 잠김, 남은 자리에 이름(좁으면 지역 경로를 빼고 배지는 기호만)
      p.fillRect(QRect(0, 0, width(), bar), band);
      const QFont bf = badgeFont();
      const QFontMetrics bfm(bf);
      p.setFont(bf);
      int right = width() - kSpaceMd;
      const auto badges = tile_->badges();
      for (auto it = badges.rbegin(); it != badges.rend(); ++it) {
        const bool text = !compact || it->icon.isEmpty();
        if (text) {
          const int tw = bfm.horizontalAdvance(it->text);
          p.setPen(it->text_color);
          p.drawText(QRect(right - tw, 0, tw, bar), Qt::AlignRight | Qt::AlignVCenter, it->text);
          right -= tw;
        }
        if (!it->icon.isEmpty()) {
          right -= (text ? kSpaceXs : 0) + kIconXs;
          drawIcon(it->icon, it->icon_color, right, bar / 2);
        }
        right -= kSpaceMd;
      }
      if (st.count(S::T13Locked)) {
        const QString lock = QStringLiteral("잠김");
        if (!compact) {
          const int tw = bfm.horizontalAdvance(lock);
          p.setPen(vc(u"vact"));
          p.drawText(QRect(right - tw, 0, tw, bar), Qt::AlignRight | Qt::AlignVCenter, lock);
          right -= tw + kSpaceXs;
        }
        right -= kIconXs;
        drawIcon(QStringLiteral("lock-simple"), vc(u"vact"), right, bar / 2);
        right -= kSpaceMd;
      }
      const QFont tf = titleFont();
      p.setFont(tf);
      const QString title = compact ? tile_->label_.name : tile_->titleText();
      const int title_w = std::max(0, right - kSpaceMd);
      p.setPen(vc(u"vtx"));
      p.drawText(QRect(kSpaceMd, 0, title_w, bar), Qt::AlignLeft | Qt::AlignVCenter,
                 QFontMetrics(tf).elidedText(title, Qt::ElideRight, title_w));

      // 하단 칩: 왼쪽 OSD 시각, 오른쪽 스트림. 둘이 겹칠 만큼 좁으면 스트림을 줄이고, 그래도 안 되면 뺀다.
      p.setFont(osd);
      p.setRenderHint(QPainter::Antialiasing);
      auto chip = [&](const QString& t, const QColor& color, int x, int w) {
        const QRect r(x, height() - kChipMarginY - chip_h, w, chip_h);
        p.setPen(Qt::NoPen);
        p.setBrush(band);
        p.drawRoundedRect(r, kRadiusXs, kRadiusXs);
        p.setPen(color);
        p.drawText(r.adjusted(kChipPadX, 0, -kChipPadX, 0), Qt::AlignCenter, ofm.elidedText(t, Qt::ElideRight, w - 2 * kChipPadX));
      };
      int left = kSpaceMd;
      if (const QString t = tile_->osdText(); !t.isEmpty()) {
        const int w = std::min(ofm.horizontalAdvance(t) + 2 * kChipPadX, width() - 2 * kSpaceMd);
        chip(t, vc(u"vtx"), left, w);
        left += w + kSpaceMd;
      }
      if (const QString t = tile_->streamText(); !t.isEmpty()) {
        const int need = ofm.horizontalAdvance(t) + 2 * kChipPadX, avail = width() - kSpaceMd - left;
        // 줄여야 하면 'SUB' 정도는 남을 때만 그린다(말줄임표만 남은 칩은 뜻이 없다)
        const int w = std::min(need, avail);
        if (need <= avail || w >= 3 * kChipPadX + ofm.horizontalAdvance(QStringLiteral("SUB")))
          chip(t, vc(u"vtx2"), width() - kSpaceMd - w, w);
      }
      p.setRenderHint(QPainter::Antialiasing, false);
    }

    const QString msg = tile_->messageText();
    if (!msg.isEmpty()) {
      const QString icon = tile_->messageIcon();
      if (!has && !st.count(S::T9DropTarget)) {
        // 빈 칸 = 가운데 '+'
        p.setFont(ui::uiFont(kTextXl));
        p.setPen(theme.color(u"tx4"));
        p.drawText(rect(), Qt::AlignCenter, msg);
      } else {
        QColor pen = vc(u"vtx2");
        if (st.count(S::T9DropTarget)) pen = has ? vc(u"vact") : theme.color(u"ac");
        else if (st.count(S::T4Reconnecting) || st.count(S::T5AuthFailed)) pen = vc(u"vrec");
        else if (st.count(S::T12Failover)) pen = vc(u"vev");
        const QFont mf = messageFont();
        const QFontMetrics mfm(mf);
        p.setFont(mf);
        const int icon_w = icon.isEmpty() ? 0 : kIconXs + kSpaceXs;
        const QRect area = has ? QRect(0, bar, width(), std::max(0, height() - bar - bottom_inset)) : rect();
        // 아이콘까지 한 덩어리로 가운데에 오도록 글 상자를 아이콘 폭의 반만큼 오른쪽으로 민다.
        const QRect text_box = mfm.boundingRect(area.adjusted(kSpaceLg + icon_w, 0, -kSpaceLg, 0),
                                                Qt::AlignCenter | Qt::TextWordWrap, msg)
                                   .translated(icon_w / 2, 0);
        // 캔버스는 위아래 띠 사이(inset 28px 0 22px)를 vov 로 덮는다 — 디코더 과부하(T8) 안내도 같은 띠다.
        if (has) p.fillRect(area, band);
        if (!icon.isEmpty()) drawIcon(icon, pen, text_box.left() - icon_w, text_box.top() + mfm.height() / 2);
        p.setPen(pen);
        p.drawText(text_box, Qt::AlignCenter | Qt::TextWordWrap, msg);
      }
    }

    // 테두리: 끊김 · 인증 실패 · 녹화 공백(vbl 1px) 또는 과부하 · 서버 전환 · 단계 전환(vwl 1px)
    // → 이벤트(vevl 2px, 심각은 vrecl 이중선) → 선택(vac 2px + 바깥 검정 1px) → 드롭 대상(vac 2px 점선).
    // 선택의 검정 1px 은 밝은 영상에서도 파란 테두리가 보이게 한다.
    auto border = [&](const QColor& color, int w, Qt::PenStyle style, int inset) {
      QPen pen(color, w, style);
      pen.setJoinStyle(Qt::MiterJoin);
      p.setPen(pen);
      p.setBrush(Qt::NoBrush);
      const qreal half = w / 2.0;
      p.drawRect(QRectF(rect()).adjusted(inset + half, inset + half, -inset - half, -inset - half));
    };
    const bool selected = st.count(S::T2Selected) > 0;
    if (has && (st.count(S::T4Reconnecting) || st.count(S::T5AuthFailed) || st.count(S::T11RecordingGap)))
      border(vc(u"vbl"), 1, Qt::SolidLine, 0);
    else if (has && (st.count(S::T8DecoderOverload) || st.count(S::T12Failover) || tile_->status().switching))
      border(vc(u"vwl"), 1, Qt::SolidLine, 0);
    if (tile_->eventBorderShown()) {
      const int inset = selected ? 3 : 0;
      if (st.count(S::T3sCritical)) {
        // 이중선(캔버스 3px double) — 움직임 줄이기의 강조 구간은 바깥선을 2px 로
        const int outer = tile_->eventBorderWidth() - 1;
        border(vc(u"vrecl"), outer, Qt::SolidLine, inset);
        border(vc(u"vrecl"), 1, Qt::SolidLine, inset + outer + 1);
      } else {
        border(vc(u"vevl"), tile_->eventBorderWidth(), Qt::SolidLine, inset);
      }
    }
    if (selected) {
      border(QColor(Qt::black), 1, Qt::SolidLine, 0);
      border(has ? vc(u"vac") : theme.color(u"ac"), 2, Qt::SolidLine, 1);
    }
    if (st.count(S::T9DropTarget)) border(has ? vc(u"vac") : theme.color(u"ac"), 2, Qt::DashLine, 0);
  }

 private:
  TileWidget* tile_;
};

TileWidget::TileWidget(QWidget* parent)
    : QWidget(parent), video_(new video::VideoWidget(this)), overlay_(new TileOverlay(this)) {
  setProperty("zoom", 1);
  // 클릭 · 끌기 · 드롭은 GridView 가 위치로 판단한다(자식까지 통째로 건너뛴다).
  setAttribute(Qt::WA_TransparentForMouseEvents);
  video_->hide();
  tick_.setInterval(kSlowTickMs);
  connect(&tick_, &QTimer::timeout, this, &TileWidget::refresh);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] {
    update();
    overlay_->update();
  });
  refresh();
}

void TileWidget::setCell(const layout::Cell& cell) {
  if (cell.camera != cell_.camera) {
    event_type_.clear();
    event_start_us_ = 0;
  }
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
  connect_since_us_ = 0;
  last_frame_us_ = 0;
  if (handle_) {
    connect(handle_, &LiveHandle::statusChanged, this, &TileWidget::refresh);
    // 디코더 스레드에서 나오는 신호 — 받는 쪽 문맥(this)이 있으니 큐 연결이 된다.
    connect(handle_->pipeline(), &video::LivePipeline::overloadChanged, this, [this](bool i_only) {
      i_only_ = i_only;
      refresh();
    });
    connect(handle_->pipeline(), &video::LivePipeline::firstFrame, this, &TileWidget::refresh);
    // 화면마다 오므로 시각만 적고, 무수신(T4)에서 돌아올 때만 다시 그린다.
    connect(handle_->pipeline(), &video::LivePipeline::frameReady, this, [this] {
      const bool was = stalled();
      last_frame_us_ = clock_.mono();
      if (was) refresh();
    });
    i_only_ = handle_->pipeline()->iOnly();
  } else {
    requested_px_ = {};
  }
  video_->setPipeline(handle_ ? handle_->pipeline() : nullptr);
  refresh();
}

void TileWidget::setRecording(std::optional<bool> recording) {
  setRecordingState(!recording ? RecordingState::Unknown
                               : (*recording ? RecordingState::Recording : RecordingState::NotRecording));
}

void TileWidget::setRecordingState(RecordingState state, int64_t gap_since_us) {
  if (state == RecordingState::Gap) {
    // 이미 공백 중이면 처음 시각을 지킨다(경과 초가 다시 0 으로 가지 않게)
    if (rec_ != RecordingState::Gap || gap_since_us > 0)
      gap_since_us_ = gap_since_us > 0 ? gap_since_us : clock_.wall();
  }
  if (rec_ == state && state != RecordingState::Gap) return;
  rec_ = state;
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

void TileWidget::flashEvent(const QString& type, int64_t ts_us, bool critical) {
  // 심각 알람 위에 정보 이벤트가 오면 심각 표시를 지키고 시각만 새로 하지 않는다(조치 메모 없이 못 지운다).
  if (event_start_us_ && event_critical_ && !critical) return;
  event_type_ = type;
  event_ts_us_ = ts_us;
  event_critical_ = critical;
  event_start_us_ = clock_.mono();
  refresh();
}

void TileWidget::clearEvent() {
  if (!event_start_us_) return;
  event_type_.clear();
  event_start_us_ = 0;
  event_critical_ = false;
  refresh();
}

void TileWidget::setFailover(bool on) {
  if (failover_ == on) return;
  failover_ = on;
  refresh();
}

void TileWidget::setLocked(bool on) {
  if (locked_ == on) return;
  locked_ = on;
  refresh();
}

void TileWidget::setOverlayMode(video::OverlayMode mode) { video_->setOverlayMode(mode); }

void TileWidget::setClock(TileClock clock) {
  // 진행 중인 경과(T0 · T3 · 무수신)는 새 시계 기준으로 다시 잰다 — 두 시계의 값은 서로 비교할 수 없다.
  clock_ = std::move(clock);
  if (event_start_us_) event_start_us_ = clock_.mono();
  if (last_frame_us_) last_frame_us_ = clock_.mono();
  connect_since_us_ = 0;
  refresh();
}

bool TileWidget::awaitingFrame() const {
  if (!handle_) return false;
  const LiveStatus s = status();
  // 단계 전환(T7) 중에는 비어 있어도 이전 화면을 보이므로 연결 중이 아니다.
  return s.conn == Conn::Live && !s.switching && !handle_->pipeline()->slot()->latest();
}

bool TileWidget::stalled() const {
  if (!handle_ || !last_frame_us_) return false;
  const LiveStatus s = status();
  // 단계 전환(T7) 중에는 새 첫 화면까지 비는 것이 정상이다.
  return s.conn == Conn::Live && !s.switching && clock_.mono() - last_frame_us_ > int64_t{kStallMs} * 1000;
}

bool TileWidget::eventBorderShown() const {
  if (!event_start_us_) return false;
  // 움직임 줄이기: 깜박이지 않고 늘 그린다(처음 10초는 3px 로 강조 — eventBorderWidth)
  return reduce_motion_ || eventBorderVisible(clock_.mono() - event_start_us_);
}

int TileWidget::eventBorderWidth() const {
  const bool fresh = event_start_us_ && clock_.mono() - event_start_us_ < int64_t{kEventBlinkMs} * 1000;
  return reduce_motion_ && fresh ? ui::motion::kStaticEmphasis : kEventBorder;
}

std::set<TileState> TileWidget::states() const {
  TileFlags f;
  f.has_camera = cell_.camera.has_value();
  f.can_view = label_.can_view;
  f.recording = rec_ == RecordingState::Recording;
  f.not_recording = rec_ == RecordingState::NotRecording;
  f.recording_gap = rec_ == RecordingState::Gap;
  f.selected = selected_;
  f.event = event_start_us_ != 0;
  f.critical = event_critical_;
  f.drop_target = drop_target_;
  f.decoder_overload = i_only_;
  f.awaiting_frame = awaitingFrame();
  f.stalled = stalled();
  f.connect_timed_out = connect_since_us_ != 0 && clock_.mono() - connect_since_us_ > int64_t{kConnectTimeoutMs} * 1000;
  f.failover = failover_;
  f.locked = locked_;
  return tileStates(status(), f);
}

std::vector<TileBadge> TileWidget::badges() const {
  const auto st = states();
  const LiveStatus s = status();
  std::vector<TileBadge> out;
  // 색만으로 구분하지 않는다 — 상태마다 모양이 다른 아이콘을 붙인다(녹화 = 채운 원, 공백 = 삼각형, 이벤트 = 깃발 …).
  // 이벤트 배지가 있으면 그 자리를 이벤트가 쓴다(캔버스 T3 · T3s) — 평상 표시(REC · 녹화 상태 모름)는 빼고,
  // 녹화 · 연결 이상(공백 · 녹화 안 됨 · 끊김 · 인증 · 확인 중)은 이벤트가 가리지 않게 함께 둔다.
  const bool event_badge = st.count(S::T3sCritical) || st.count(S::T3Event);
  if (st.count(S::T3sCritical))
    out.push_back({QStringLiteral("diamond-fill"),
                   QStringLiteral("심각 %1 %2").arg(event_type_, formatTs(event_ts_us_, QStringLiteral("HH:mm:ss"))),
                   vc(u"vrecl"), vc(u"vrec")});
  else if (st.count(S::T3Event))
    out.push_back({QStringLiteral("flag-fill"),
                   QStringLiteral("%1 %2").arg(event_type_, formatTs(event_ts_us_, QStringLiteral("HH:mm:ss"))),
                   vc(u"vevl"), vc(u"vev")});
  if (st.count(S::T6Forbidden)) return out;
  // 연결이 없으면 연결 상태가 녹화 배지 자리를 쓴다(캔버스 T0 · T4 · T5 · T12)
  if (st.count(S::T12Failover)) {
    out.push_back({{}, QStringLiteral("… 확인 중"), {}, vc(u"vtx3")});
  } else if (st.count(S::T5AuthFailed)) {
    out.push_back({QStringLiteral("x-circle-fill"), QStringLiteral("인증"), vc(u"vrecl"), vc(u"vrec")});
  } else if (st.count(S::T4Reconnecting)) {
    out.push_back({QStringLiteral("x-circle-fill"),
                   s.conn == Conn::Error ? QStringLiteral("오류") : QStringLiteral("끊김"), vc(u"vrecl"), vc(u"vrec")});
  } else if (st.count(S::T0Connecting)) {
    out.push_back({{}, QStringLiteral("… 연결 중"), {}, vc(u"vtx3")});
  } else if (st.count(S::T1Recording)) {
    if (!event_badge) out.push_back({QStringLiteral("record-fill"), QStringLiteral("REC"), vc(u"vrecl"), vc(u"vrec")});
  } else if (st.count(S::T11RecordingGap)) {
    const int64_t gap_s = std::max<int64_t>(0, (clock_.wall() - gap_since_us_) / 1'000'000);
    // 녹화 공백 = warning(⚠ — 디자인 시스템 3절). 주의 ▲(triangle-fill)와 모양이 다르다.
    out.push_back({QStringLiteral("warning"), QStringLiteral("녹화 공백 %1초").arg(gap_s), vc(u"vrecl"), vc(u"vrec")});
  } else if (st.count(S::T10NotRecording)) {
    out.push_back({QStringLiteral("circle"), QStringLiteral("녹화 안 됨"), vc(u"vtx3"), vc(u"vtx3")});
  } else if (cell_.camera && s.conn == Conn::Live && !event_badge) {
    // 서버가 녹화 상태를 아직 보내지 않았으면 잘못된 경보가 되지 않게 중립으로 둔다.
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

QString TileWidget::osdText() const {
  if (!handle_) return {};
  const auto frame = handle_->pipeline()->slot()->latest();
  return frame ? formatTs(frame->ts_us, QStringLiteral("yyyy-MM-dd HH:mm:ss")) : QString();
}

QString TileWidget::streamText() const {
  if (!cell_.camera) return {};
  const auto st = states();
  // 영상이 없는 상태는 스트림 자리를 비워 두지 않고 '—'(캔버스 T4 · T5 · T6)
  if (st.count(S::T6Forbidden) || st.count(S::T4Reconnecting) || st.count(S::T5AuthFailed))
    return QStringLiteral("—");
  if (!handle_) return {};
  const LiveStatus s = status();
  const QString name = s.main_stream ? QStringLiteral("MAIN") : QStringLiteral("SUB");
  if (st.count(S::T0Connecting) || st.count(S::T12Failover)) return name;
  const auto stats = handle_->pipeline()->latency();
  const double fps = s.fps > 0 ? s.fps : stats.fps;
  const QString fps_text = fps > 0 ? QStringLiteral("%1fps").arg(std::lround(fps)) : QString();
  // T8: 스스로 낮춘 품질을 숨기지 않는다 — 스트림 이름 대신 I-ONLY
  if (st.count(S::T8DecoderOverload))
    return fps_text.isEmpty() ? QStringLiteral("I-ONLY") : QStringLiteral("I-ONLY ") + fps_text;
  const QSize size = s.video_size.isValid() ? s.video_size : QSize(stats.width, stats.height);
  QStringList parts{size.isEmpty() ? name : QStringLiteral("%1 %2×%3").arg(name).arg(size.width()).arg(size.height())};
  if (!fps_text.isEmpty()) parts << fps_text;
  if (s.main_stream) parts << QStringLiteral("자동");
  if (s.switching) parts << QStringLiteral("전환 중");
  return parts.join(QStringLiteral(" · "));
}

QString TileWidget::messageText() const {
  if (!cell_.camera) return drop_target_ ? QStringLiteral("놓으면 배치") : QStringLiteral("+");
  if (drop_target_) return swap_hint_ ? QStringLiteral("놓으면 바꾸기 · Shift 교환") : QStringLiteral("놓으면 바꾸기");
  const auto st = states();
  if (st.count(S::T6Forbidden)) return QStringLiteral("볼 권한 없음");
  if (st.count(S::T12Failover)) return QStringLiteral("서버 전환 중\n정지 화면");
  const LiveStatus s = status();
  const int64_t now = clock_.mono();
  auto join = [](const QStringList& first, const QString& second) {
    const QString line = first.join(QStringLiteral(" · "));
    return second.isEmpty() ? line : line + QLatin1Char('\n') + second;
  };
  if (st.count(S::T5AuthFailed)) {
    // 캔버스 T5 "카메라 인증 실패\n5분 대기" — 남은 대기를 1분 이상이면 분(올림), 그 아래는 초로
    if (s.next_retry_us <= 0) return QStringLiteral("카메라 인증 실패");
    const int64_t left_s = secondsUntil(s.next_retry_us, now);
    return join({QStringLiteral("카메라 인증 실패")}, left_s >= 60 ? QStringLiteral("%1분 대기").arg((left_s + 59) / 60)
                                                                  : QStringLiteral("%1초 대기").arg(left_s));
  }
  if (st.count(S::T4Reconnecting)) {
    if (s.conn == Conn::Live && stalled())
      return join({QStringLiteral("연결 끊김"), QStringLiteral("무수신")},
                  QStringLiteral("%1초째 화면 없음").arg((now - last_frame_us_) / 1'000'000));
    if (s.conn == Conn::Connecting || s.conn == Conn::Live)  // 연결 중이 너무 길다
      return join({QStringLiteral("연결 끊김"), QStringLiteral("시간 초과")},
                  QStringLiteral("%1초째 연결 중").arg((now - connect_since_us_) / 1'000'000));
    QStringList first{s.conn == Conn::Error ? QStringLiteral("오류") : QStringLiteral("연결 끊김")};
    if (!s.reason.isEmpty()) first << s.reason;
    if (s.attempt > 0) first << QStringLiteral("%1회차").arg(s.attempt);
    return join(first, s.next_retry_us > 0 ? QStringLiteral("%1초 후 재시도").arg(secondsUntil(s.next_retry_us, now))
                                           : QString());
  }
  if (st.count(S::T0Connecting)) {
    // 단계: Connecting = 세션 · 스트림 요청 중, Live 인데 화면 없음 = 첫 I-frame 대기
    const QString stage = s.conn == Conn::Live ? QStringLiteral("첫 I-frame 대기") : QStringLiteral("스트림 요청");
    const int64_t ms = connect_since_us_ ? (now - connect_since_us_) / 1000 : 0;
    return join({stage}, QStringLiteral("%1 ms").arg(ms));
  }
  if (st.count(S::T8DecoderOverload)) return QStringLiteral("I-frame 전용 표시 중");
  return {};
}

QString TileWidget::messageIcon() const {
  if (cell_.camera && !drop_target_ && states().count(S::T12Failover)) return QStringLiteral("arrows-clockwise");
  return {};
}

int TileWidget::barHeight() const { return QFontMetrics(titleFont()).height() + 2 * kBarPadY; }

void TileWidget::refresh() {
  const LiveStatus s = status();
  const bool dim = dimmedConn(s.conn) || stalled();
  video_->setVisible(cell_.camera.has_value());
  video_->setDimmed(dim);
  // 단계 전환(T7) · 재연결(T4) · 서버 전환(T12) 동안 파이프라인이 비어도 마지막 화면을 둔다.
  video_->setHoldLastFrame(s.switching || dim || failover_);

  // 무수신은 Live 동안만 잰다. 재연결로 Live 에 돌아왔는데 이전 화면이 남아 있으면 그때부터 잰다(바로 끊김으로 보이지 않게).
  if (s.conn != Conn::Live) last_frame_us_ = 0;
  else if (!last_frame_us_ && handle_ && handle_->pipeline()->slot()->latest()) last_frame_us_ = clock_.mono();
  const bool connecting = handle_ && (s.conn == Conn::Connecting || awaitingFrame());
  if (!connecting) connect_since_us_ = 0;
  else if (!connect_since_us_) connect_since_us_ = clock_.mono();
  // 움직임 줄이기 설정은 이벤트가 있을 때만 읽는다(설정 파일을 타일마다 매 틱 읽지 않게). 실행 중에 바꿔도 다음 틱에 따른다.
  reduce_motion_ = event_start_us_ != 0 && ui::motion::reducedMotion();
  const bool fresh_event = event_start_us_ != 0 && clock_.mono() - event_start_us_ < int64_t{kEventBlinkMs} * 1000;
  const bool blinking = fresh_event && !reduce_motion_;
  // 줄이기여도 10초 뒤 3px → 2px 로 바뀌어야 하므로 이벤트 처음 10초 동안은 돈다(느린 틱)
  const bool ticking = handle_ || fresh_event || rec_ == RecordingState::Gap;
  const int interval = connecting || blinking ? kFastTickMs : kSlowTickMs;
  if (tick_.interval() != interval) tick_.setInterval(interval);
  if (ticking && !tick_.isActive()) tick_.start();
  else if (!ticking) tick_.stop();

  // E2E 드라이버는 objectName 과 이 속성으로 타일 상태를 본다(계약: tileState = 대표 하나, tileStates = 목록).
  const auto st = states();
  const auto primary = primaryTileState(st);
  QStringList all;
  for (TileState t : st) all << tileStateId(t);
  setProperty("tileState", primary ? tileStateId(*primary) : QString());
  setProperty("tileStates", all);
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

int TileWidget::zoom() const { return video_->zoom(); }

void TileWidget::setZoom(int factor) {
  video_->setZoom(factor);
  setProperty("zoom", video_->zoom());
}

void TileWidget::cycleZoom() { setZoom(zoom() == 1 ? 2 : zoom() == 2 ? 4 : 1); }

void TileWidget::stepZoom(int dir) {
  if (dir > 0) setZoom(zoom() == 1 ? 2 : 4);
  else if (dir < 0) setZoom(zoom() == 4 ? 2 : 1);
}

}  // namespace nvr::client::gridview
