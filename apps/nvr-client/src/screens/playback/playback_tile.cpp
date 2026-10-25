#include "screens/playback/playback_tile.h"

#include <algorithm>

#include <QDragEnterEvent>
#include <QDropEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QMouseEvent>
#include <QPainter>

#include "layout/mime.h"
#include "screens/playback/playback_icons.h"
#include "screens/playback/playback_logic.h"
#include "ui/icons.h"
#include "ui/kit/format_time.h"
#include "ui/metrics.h"
#include "ui/theme.h"
#include "video/video_widget.h"

namespace nvr::client::screens::playback {

namespace m = ui::metrics;
using State = TileStatus::State;

namespace {

constexpr int kHeadHeight = 26;

// 영상 위 색(테마와 무관) → QSS 값
QString vcss(QStringView token) {
  const QColor c = ui::videoColor(token);
  return QStringLiteral("rgba(%1,%2,%3,%4)").arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alpha());
}

QString centerFor(const TileStatus& s) {
  if (s.camera.isEmpty()) return QStringLiteral("카메라를 끌어다 놓으면 재생합니다");
  switch (s.state) {
    case State::Empty:
    case State::Playing:
    case State::Paused: return {};
    case State::Loading: return QStringLiteral("불러오는 중 · 첫 I-frame 대기");
    case State::Gap:
      if (s.next_us < 0) return QStringLiteral("이 시각 이후 녹화 없음");
      return QStringLiteral("이 시각 녹화 없음 · 다음 녹화 %1 · 자동으로 이어 재생")
          .arg(ui::kit::formatTime(s.next_us, ui::kit::TimeFormat::Time));
    case State::Ended: return QStringLiteral("녹화 끝");
    case State::Error:
      return s.message.isEmpty() ? QStringLiteral("재생 오류 · 재생을 누르면 다시 엽니다")
                                 : QStringLiteral("%1 · 재생을 누르면 다시 엽니다").arg(s.message);
    case State::NoPermission: return QStringLiteral("이 카메라의 재생 권한이 없습니다");
    case State::ServerPending: return QStringLiteral("서버 준비 중 — 재생 미디어를 열 수 없습니다");
  }
  return {};
}

}  // namespace

PlaybackTile::PlaybackTile(int index, QWidget* parent)
    : QWidget(parent), index_(index), video_(new video::VideoWidget(this)), head_(new QWidget(this)),
      name_(new QLabel(head_)), state_icon_(new QLabel(head_)), speed_(new QLabel(head_)), center_box_(new QWidget(this)),
      center_icon_(new QLabel(center_box_)), center_(new QLabel(center_box_)),
      osd_(new QLabel(this)), codec_(new QLabel(this)), zoom_chip_(new QLabel(this)) {
  setObjectName(QStringLiteral("S4-07-%1").arg(index + 1));
  setProperty("zoom", 1);
  setAcceptDrops(true);
  setMinimumSize(80, 60);
  video_->setHoldLastFrame(true);
  video_->setOverlayTopInset(kHeadHeight);
  // 영상 위 글 · 띠가 마우스를 가로채지 않게 한다(누르기 · 끌어 놓기는 타일이 받는다)
  for (QWidget* w : std::initializer_list<QWidget*>{video_, head_, center_box_, osd_, codec_, zoom_chip_})
    w->setAttribute(Qt::WA_TransparentForMouseEvents);

  auto* row = new QHBoxLayout(head_);
  row->setContentsMargins(m::kSpaceMd, 0, m::kSpaceMd, 0);
  row->setSpacing(m::kSpaceXs);
  row->addWidget(name_, 1);
  row->addWidget(state_icon_);
  row->addWidget(speed_);
  name_->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  speed_->setFont(ui::uiFont(m::kTextXs, QFont::DemiBold));
  state_icon_->setFixedSize(m::kIconXs, m::kIconXs);
  // 가운데 띠: 늘이개 · 아이콘 · 글 · 늘이개(캔버스 flex 가운데 정렬 · 안쪽 0 10)
  center_box_->setAttribute(Qt::WA_StyledBackground);
  center_box_->setObjectName(QStringLiteral("S4-07-center"));
  auto* cbox = new QHBoxLayout(center_box_);
  cbox->setContentsMargins(m::kSpaceMd + 2, 0, m::kSpaceMd + 2, 0);
  cbox->setSpacing(m::kSpaceXs + 2);
  cbox->addStretch(1);
  cbox->addWidget(center_icon_);
  cbox->addWidget(center_);
  cbox->addStretch(1);
  center_icon_->setFixedSize(m::kIcon, m::kIcon);
  center_icon_->hide();
  center_->setAlignment(Qt::AlignCenter);
  center_->setWordWrap(true);
  center_->setFont(ui::uiFont(m::kTextSm));
  QFont mono = ui::monoFont(m::kTextXs);
  ui::setTabularNumbers(mono);
  osd_->setFont(mono);
  codec_->setFont(mono);
  zoom_chip_->setFont(ui::uiFont(m::kTextXs, QFont::DemiBold));
  zoom_chip_->hide();
  restyle();
  setStatus({}, {});
}

void PlaybackTile::restyle() {
  head_->setStyleSheet(QStringLiteral("background:%1;").arg(vcss(u"vov")));
  name_->setStyleSheet(QStringLiteral("color:%1;background:transparent;").arg(vcss(u"vtx")));
  speed_->setStyleSheet(QStringLiteral("color:%1;background:transparent;").arg(vcss(u"vact")));
  center_box_->setStyleSheet(QStringLiteral("#S4-07-center{background:%1;}").arg(vcss(u"vov")));
  center_->setStyleSheet(QStringLiteral("color:%1;background:transparent;").arg(vcss(u"vtx2")));
  osd_->setStyleSheet(QStringLiteral("color:%1;background:transparent;").arg(vcss(u"vtx")));
  codec_->setStyleSheet(QStringLiteral("color:%1;background:%2;padding:1px 5px;border-radius:%3px;")
                            .arg(vcss(u"vtx2"), vcss(u"vov"))
                            .arg(m::kRadiusXs));
  zoom_chip_->setStyleSheet(QStringLiteral("color:%1;background:%2;padding:1px 5px;border-radius:%3px;")
                                .arg(vcss(u"vact"), vcss(u"vov"))
                                .arg(m::kRadiusXs));
}

void PlaybackTile::setStatus(const TileStatus& s, const QString& name) {
  const bool has = !s.camera.isEmpty();
  setProperty("playState", has ? tileStateId(s.state) : QStringLiteral("empty"));
  setProperty("camera", s.camera);
  head_->setVisible(has);
  name_->setText(name.isEmpty() ? s.camera : name);
  paused_ = s.state == State::Paused;
  // 글꼴 글리프(▶ ❚❚) 대신 직접 그린 아이콘 — 영상 위 고정색 vact
  state_icon_->setPixmap(glyphPixmap(paused_ ? Glyph::Pause : Glyph::Play, m::kIconXs, ui::videoColor(u"vact"),
                                     devicePixelRatioF()));
  state_icon_->setAccessibleName(paused_ ? QStringLiteral("일시정지") : QStringLiteral("재생"));
  speed_->setText(speedLabel(s.speed));
  const bool waiting = s.state == State::Loading || s.state == State::Gap || s.state == State::Ended;
  const bool blocked = has && !block_note_.isEmpty();
  const QString center = blocked                                  ? block_note_
                         : has && waiting && !day_note_.isEmpty() ? day_note_
                                                                  : centerFor(s);
  center_->setText(center);
  center_box_->setVisible(!center.isEmpty());
  center_icon_name_ = blocked ? block_icon_ : QString();
  center_icon_->setVisible(!center_icon_name_.isEmpty());
  if (!center_icon_name_.isEmpty())
    center_icon_->setPixmap(ui::iconPixmap(center_icon_name_, m::kIcon, ui::videoColor(u"vtx2"), devicePixelRatioF()));
  osd_->setVisible(has);
  osd_->setText(s.position_us > 0 ? ui::kit::formatTime(s.position_us, ui::kit::TimeFormat::TimeMillis)
                                  : QStringLiteral("--:--:--"));
  codec_->setVisible(has);
  codec_->setText(s.codec.isEmpty() ? QStringLiteral("—") : s.codec);
  if (!has && zoom_ != 1) setZoom(1);
  place();
}

void PlaybackTile::setPipeline(video::LivePipeline* pipeline) { video_->setPipeline(pipeline); }

void PlaybackTile::setSelected(bool selected) {
  if (selected_ == selected) return;
  selected_ = selected;
  setProperty("selected", selected);
  place();
  update();
}

void PlaybackTile::setZoom(int factor) {
  zoom_ = factor == 2 || factor == 4 ? factor : 1;
  setProperty("zoom", zoom_);
  zoom_chip_->setText(QStringLiteral("줌 %1×").arg(zoom_));
  zoom_chip_->setVisible(zoom_ > 1);
  place();
}

QString PlaybackTile::centerText() const { return center_box_->isHidden() ? QString() : center_->text(); }

QString PlaybackTile::centerIcon() const { return center_box_->isHidden() ? QString() : center_icon_name_; }

QString PlaybackTile::timeText() const { return osd_->text(); }

QString PlaybackTile::speedText() const { return speed_->text(); }

QImage PlaybackTile::videoImage() {
  const int b = selected_ ? 2 : 1;
  const QRect in = rect().adjusted(b, b + (head_->isVisible() ? kHeadHeight : 0), -b, -b);
  if (in.isEmpty()) return {};
  // 영상 위젯이 타일보다 클 수 있다(줌) — 타일 안에 보이는 부분만
  const QImage full = video_->grab().toImage();
  if (full.isNull()) return {};
  const QPoint off = in.topLeft() - video_->geometry().topLeft();
  const qreal dpr = full.devicePixelRatio();
  return full.copy(QRect(off * dpr, in.size() * dpr));
}

void PlaybackTile::place() {
  const int b = selected_ ? 2 : 1;
  const QRect in = rect().adjusted(b, b, -b, -b);
  if (zoom_ > 1) {
    // 가운데를 키운다 — 넘친 부분은 타일이 자른다
    const QSize big = in.size() * zoom_;
    video_->setGeometry(QRect(in.center() - QPoint(big.width() / 2, big.height() / 2), big));
  } else {
    video_->setGeometry(in);
  }
  head_->setGeometry(in.left(), in.top(), in.width(), kHeadHeight);
  center_box_->setGeometry(in.adjusted(0, head_->isVisible() ? kHeadHeight : 0, 0, 0));
  // 줄바꿈 글은 늘이개 사이에서 좁은 크기 힌트로 일찍 접힌다 — 한 줄에 들어가면 한 줄로(넘칠 때만 접는다)
  {
    const QMargins mg = center_box_->layout()->contentsMargins();
    int room = center_box_->width() - mg.left() - mg.right();
    if (!center_icon_->isHidden()) room -= center_icon_->width() + center_box_->layout()->spacing();
    const int want = center_->fontMetrics().horizontalAdvance(center_->text()) + 2;
    center_->setMinimumWidth(std::max(0, std::min(want, room)));
  }
  osd_->adjustSize();
  codec_->adjustSize();
  zoom_chip_->adjustSize();
  osd_->move(in.left() + m::kSpaceMd, in.bottom() - m::kSpaceSm - osd_->height());
  codec_->move(in.right() - m::kSpaceMd - codec_->width(), in.bottom() - m::kSpaceSm - codec_->height());
  zoom_chip_->move(in.left() + m::kSpaceMd, in.top() + kHeadHeight + m::kSpaceSm);
  // 가운데 글이 영상을 덮을 때도 시각 · 코덱은 보이게 위로 올린다
  head_->raise();
  osd_->raise();
  codec_->raise();
  zoom_chip_->raise();
}

void PlaybackTile::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  place();
}

void PlaybackTile::paintEvent(QPaintEvent*) {
  QPainter p(this);
  // 고르지 않은 타일은 테두리 없이 영상 바탕색 — 칸 사이 2px 틈(그리드 바탕)이 경계가 된다
  p.fillRect(rect(), selected_ ? ui::videoColor(u"vac") : ui::videoColor(u"vbg"));
}

void PlaybackTile::mousePressEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton) emit activated(index_);
  QWidget::mousePressEvent(event);
}

void PlaybackTile::mouseDoubleClickEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton) emit maximizeRequested(index_);
}

void PlaybackTile::dragEnterEvent(QDragEnterEvent* event) {
  if (layout::parseCameraMime(event->mimeData())) event->acceptProposedAction();
}

void PlaybackTile::dropEvent(QDropEvent* event) {
  const auto cams = layout::parseCameraMime(event->mimeData());
  if (!cams || cams->isEmpty()) return;
  event->acceptProposedAction();
  emit cameraDropped(index_, *cams);
}

}  // namespace nvr::client::screens::playback
