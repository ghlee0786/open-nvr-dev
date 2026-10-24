#include "screens/playback/playback_page.h"

#include <algorithm>
#include <memory>
#include <utility>

#include <QAbstractButton>
#include <QButtonGroup>
#include <QCursor>
#include <QDateTime>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "layout/mime.h"
#include "net/rest_client.h"
#include "screens/playback/calendar_popup.h"
#include "screens/playback/playback_tile.h"
#include "timeline/recording_index.h"
#include "timeline/timeline_widget.h"
#include "ui/help_button.h"
#include "ui/kit/buttons.h"
#include "ui/kit/format_time.h"
#include "ui/kit/style.h"
#include "ui/kit/toolbar.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::playback {

namespace m = ui::metrics;
using nlohmann::json;
using ui::kit::Probe;
using State = TileStatus::State;

namespace {

constexpr int kMaxSplit = 4;  // 4×4 = 동기 재생 한도 16
const QString kBookmarksPath = QStringLiteral("/api/v1/bookmarks");

QString speedId(double speed) {
  return speed < 0 ? QStringLiteral("r%1").arg(-speed) : QString::number(speed, 'g', 3);
}

QString encode(const QString& s) { return QString::fromLatin1(QUrl::toPercentEncoding(s)); }

QFrame* vline(QWidget* parent) {
  auto* line = new QFrame(parent);
  line->setObjectName(QStringLiteral("toolbarSeparator"));
  line->setFixedSize(1, m::kControlSmall - m::kSpaceXs);
  ui::kit::setThemedStyle(line, QStringLiteral("background:{{ln2}};"));
  return line;
}

QToolButton* toolButton(const QString& id, const QString& text, const QString& tip, QWidget* parent,
                        bool checkable = false) {
  auto* b = new QToolButton(parent);
  b->setObjectName(id);
  b->setText(text);
  b->setToolTip(tip);
  b->setAccessibleName(tip);
  b->setCheckable(checkable);
  b->setFixedHeight(m::kControl);
  b->setMinimumWidth(m::kControl);
  return b;
}

// 카메라 목록 — 끌면 카메라 MIME(라이브 그리드와 같은 형식)
class CameraList : public QListWidget {
 public:
  using QListWidget::QListWidget;

 protected:
  QStringList mimeTypes() const override { return {QString::fromLatin1(layout::kCameraMimeType)}; }
  QMimeData* mimeData(const QList<QListWidgetItem*>& items) const override {
    QStringList ids;
    for (const QListWidgetItem* it : items) ids << it->data(Qt::UserRole).toString();
    return layout::makeCameraMime(ids);
  }
};

QIcon dot(QStringView token) {
  QPixmap pm(12, 12);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(Qt::NoPen);
  p.setBrush(ui::ThemeManager::instance().color(token));
  p.drawEllipse(QRectF(2.5, 2.5, 7, 7));
  return QIcon(pm);
}

}  // namespace

PlaybackPage::PlaybackPage(Deps deps, QWidget* parent)
    : QWidget(parent), deps_(std::move(deps)), engine_(new PlaybackEngine(deps_.endpoint, this)),
      index_(new timeline::RecordingIndexClient(deps_.rest, this)) {
  setObjectName(QStringLiteral("S4"));
  day_ = dayOf(now(), deps_.zone);

  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildToolbar());

  auto* body = new QHBoxLayout;
  body->setSpacing(0);
  body->addWidget(buildCameraPanel());

  auto* center = new QVBoxLayout;
  center->setSpacing(0);
  grid_host_ = new QWidget(this);
  grid_host_->setObjectName(QStringLiteral("S4-07"));
  grid_host_->setAutoFillBackground(true);
  QPalette pal = grid_host_->palette();
  pal.setColor(QPalette::Window, ui::videoColor(u"vbg"));
  grid_host_->setPalette(pal);
  grid_ = new QGridLayout(grid_host_);
  grid_->setContentsMargins(2, 2, 2, 2);
  grid_->setSpacing(2);
  center->addWidget(grid_host_, 1);

  auto* bottom = new QWidget(this);
  bottom->setObjectName(QStringLiteral("S4-bottom"));
  bottom->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(bottom, QStringLiteral("#S4-bottom{background:{{pn}};border-top:1px solid {{ln}};}"));
  auto* bcol = new QVBoxLayout(bottom);
  bcol->setContentsMargins(0, 0, 0, 0);
  bcol->setSpacing(0);
  bcol->addWidget(buildTransport());

  // 타임라인 위에 '불러오는 중' · '녹화 없음' 을 겹쳐 놓는다(같은 칸에 가운데 정렬)
  auto* tl_host = new QWidget(bottom);
  auto* tl_grid = new QGridLayout(tl_host);
  tl_grid->setContentsMargins(0, 0, 0, 0);
  timeline_ = new timeline::TimelineWidget(tl_host);
  timeline_->setObjectName(QStringLiteral("S4-11"));
  timeline_->setTimeZone(deps_.zone);
  tl_grid->addWidget(timeline_, 0, 0);
  timeline_note_ = new QLabel(tl_host);
  timeline_note_->setObjectName(QStringLiteral("S4-11-note"));
  timeline_note_->setWordWrap(true);
  timeline_note_->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(timeline_note_, QStringLiteral("#S4-11-note{background:{{pn}};color:{{tx2}};border:1px solid {{ln2}};"
                                                         "border-radius:10px;padding:2px 10px;}"));
  tl_grid->addWidget(timeline_note_, 0, 0, Qt::AlignCenter);
  norec_ = new QWidget(tl_host);
  norec_->setObjectName(QStringLiteral("S4-11-norec"));
  norec_->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(norec_, QStringLiteral("#S4-11-norec{background:{{pn}};border:1px solid {{ln3}};border-radius:%1px;}")
                                      .arg(m::kRadiusLg));
  auto* nrow = new QHBoxLayout(norec_);
  nrow->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  nrow->setSpacing(m::kSpaceLg);
  norec_title_ = new QLabel(norec_);
  norec_title_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  norec_prev_ = ui::kit::secondaryButton(QString(), norec_);
  norec_prev_->setObjectName(QStringLiteral("S4-11-prevDay"));
  norec_next_ = ui::kit::secondaryButton(QString(), norec_);
  norec_next_->setObjectName(QStringLiteral("S4-11-nextDay"));
  nrow->addWidget(norec_title_);
  nrow->addWidget(norec_prev_);
  nrow->addWidget(norec_next_);
  tl_grid->addWidget(norec_, 0, 0, Qt::AlignCenter);
  norec_->hide();
  connect(norec_prev_, &QPushButton::clicked, this, [this] { setDay(day_.addDays(-1)); });
  connect(norec_next_, &QPushButton::clicked, this, [this] { setDay(day_.addDays(1)); });
  bcol->addWidget(tl_host);

  // 레인 범례 — 타임라인이 그리는 세 가지(연속 · 이벤트 녹화 · 없음)
  auto* legend = new QWidget(bottom);
  legend->setObjectName(QStringLiteral("S4-11-legend"));
  auto* lrow = new QHBoxLayout(legend);
  lrow->setContentsMargins(timeline::TimelineWidget::kLabelWidth + m::kSpaceMd, 2, m::kSpaceMd, m::kSpaceMd);
  lrow->setSpacing(m::kSpaceLg);
  for (const auto& [token, label] : {std::pair{"lane", "연속"}, std::pair{"laneev", "이벤트"}, std::pair{"rs", "없음"}}) {
    auto* sw = new QLabel(legend);
    sw->setFixedSize(14, QLatin1String(token) == QLatin1String("rs") ? 4 : 9);
    ui::kit::setThemedStyle(sw, QStringLiteral("background:{{%1}};border-radius:2px;").arg(QLatin1String(token)));
    auto* tx = new QLabel(QString::fromUtf8(label), legend);
    tx->setFont(ui::uiFont(m::kTextXs));
    ui::kit::setThemedStyle(tx, QStringLiteral("color:{{tx3}};"));
    lrow->addWidget(sw);
    lrow->addWidget(tx);
  }
  lrow->addWidget(new ui::HelpButton(
      QStringLiteral("S4-11 레인 · 빈 구간"),
      QStringLiteral("막대는 녹화 구간, 깃발은 이벤트입니다(◆ 심각 · ▲ 주의 · ● 정보). 빗금은 녹화가 없는 구간입니다."),
      QStringLiteral("깃발을 누르면 이벤트 5초 전으로 이동합니다. 레인 위를 끌어 구간을 고르면 내보내기 · 다운로드 · "
                     "북마크를 고를 수 있습니다. 축척은 +/− 나 휠로도 바뀝니다."),
      legend));
  lrow->addStretch(1);
  bcol->addWidget(legend);
  center->addWidget(bottom);
  body->addLayout(center, 1);
  body->addWidget(buildEventPanel());
  col->addLayout(body, 1);

  calendar_ = new CalendarPopup(this);
  calendar_->hide();
  connect(calendar_, &CalendarPopup::monthChanged, this, [this] { loadCalendar(); });
  connect(calendar_, &CalendarPopup::dayPicked, this, [this](QDate d) {
    calendar_->hide();
    const qint64 tod = engine_->position() - dayWindow(day_, deps_.zone).from_us;
    setDay(d);
    // 열려 있으면 새 날의 같은 시각으로(오지 않은 시각이면 지금)
    if (engine_->isOpen()) {
      const timeline::Window w = dayWindow(d, deps_.zone);
      seekTo(std::min(w.from_us + std::clamp<qint64>(tod, 0, w.span() - 1), now()));
    }
  });

  connect(engine_, &PlaybackEngine::tilesReset, this, [this] {
    for (int i = 0; i < tiles_.size(); ++i) tiles_[i]->setPipeline(engine_->pipeline(i));
    refreshTiles();
  });
  connect(engine_, &PlaybackEngine::tileChanged, this, &PlaybackPage::refreshTile);
  connect(engine_, &PlaybackEngine::positionChanged, this, [this](qint64 at) {
    timeline_->setPlayhead(at);
    refreshTime();
    // 자정을 넘어 재생하면 타임라인도 다음 날로
    if (at > 0 && dayOf(at, deps_.zone) != day_) {
      day_ = dayOf(at, deps_.zone);
      refreshDateLabel();
      loadDay();
      loadBookmarks();
    }
  });
  connect(engine_, &PlaybackEngine::playingChanged, this, &PlaybackPage::refreshTransport);
  connect(engine_, &PlaybackEngine::speedChanged, this, &PlaybackPage::refreshTransport);
  connect(engine_, &PlaybackEngine::commandUnsupported, this, &PlaybackPage::markCommandPending);

  connect(timeline_, &timeline::TimelineWidget::seekRequested, this, &PlaybackPage::seekTo);
  connect(timeline_, &timeline::TimelineWidget::flagActivated, this,
          [this](const timeline::Flag& f) { seekTo(f.at_us - kEventLeadUs); });
  connect(timeline_, &timeline::TimelineWidget::rangeSelected, this, &PlaybackPage::showRangeMenu);
  connect(timeline_, &timeline::TimelineWidget::scaleChanged, this, [this] { refreshEventPanel(); });

  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] {
    refreshTransport();
    setCameras(engine_->cameras());  // 목록 점 색
  });

  setSplit(2);
  refreshDateLabel();
  refreshTime();
  refreshTransport();
  loadDay();
}

qint64 PlaybackPage::now() const {
  return deps_.now ? deps_.now() : QDateTime::currentMSecsSinceEpoch() * 1000;
}

QString PlaybackPage::cameraName(const QString& id) const {
  const QString n = names_.value(id);
  return n.isEmpty() ? id : n;
}

PlaybackTile* PlaybackPage::tile(int index) const { return index >= 0 && index < tiles_.size() ? tiles_[index] : nullptr; }

QWidget* PlaybackPage::buildToolbar() {
  auto* bar = new ui::kit::Toolbar(this);
  split_group_ = new QButtonGroup(this);
  for (int n = 1; n <= kMaxSplit; ++n) {
    const QString label = n == 1 ? QStringLiteral("1") : QStringLiteral("%1×%1").arg(n);
    auto* b = toolButton(QStringLiteral("S4-01-%1").arg(n), label, n == 1 ? QStringLiteral("1분할") : label + QStringLiteral(" 분할"),
                         bar, true);
    split_group_->addButton(b, n);
    bar->addWidget(b);
  }
  connect(split_group_, &QButtonGroup::idClicked, this, &PlaybackPage::setSplit);
  bar->addSeparator();

  date_btn_ = ui::kit::secondaryButton(QString(), bar);
  date_btn_->setObjectName(QStringLiteral("S4-02"));
  date_btn_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("날짜"), QKeySequence(QStringLiteral("Ctrl+D"))));
  connect(date_btn_, &QPushButton::clicked, this, &PlaybackPage::showCalendar);
  bar->addWidget(date_btn_);

  time_btn_ = ui::kit::ghostButton(QString(), bar);
  time_btn_->setObjectName(QStringLiteral("S4-03"));
  time_btn_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("시각 직접 입력"), QKeySequence(QStringLiteral("Ctrl+G"))));
  QFont mono = ui::uiFont(m::kTextLg, QFont::Medium);
  mono.setFamilies({QStringLiteral("IBM Plex Mono"), QStringLiteral("Consolas"), QStringLiteral("monospace")});
  ui::setTabularNumbers(mono);
  time_btn_->setFont(mono);
  connect(time_btn_, &QPushButton::clicked, this, &PlaybackPage::showGoto);
  bar->addWidget(time_btn_);

  goto_edit_ = new QLineEdit(bar);
  goto_edit_->setObjectName(QStringLiteral("S4-03-input"));
  goto_edit_->setPlaceholderText(QStringLiteral("어제 14:30 · -15m"));
  goto_edit_->setAccessibleName(QStringLiteral("이동할 시각"));
  goto_edit_->setFixedWidth(160);
  goto_edit_->hide();
  goto_btn_ = ui::kit::primaryButton(QStringLiteral("이동"), bar);
  goto_btn_->setObjectName(QStringLiteral("S4-03-go"));
  goto_btn_->hide();
  auto go = [this] { gotoText(goto_edit_->text()); };
  connect(goto_edit_, &QLineEdit::returnPressed, this, go);
  connect(goto_btn_, &QPushButton::clicked, this, go);
  bar->addWidget(goto_edit_);
  bar->addWidget(goto_btn_);

  mode_badge_ = new QLabel(bar);
  mode_badge_->setObjectName(QStringLiteral("S4-04"));
  mode_badge_->setFont(ui::uiFont(m::kTextXs));
  bar->addWidget(mode_badge_);
  bar->addStretch();

  sync_btn_ = new QPushButton(QStringLiteral("동기"), bar);
  sync_btn_->setObjectName(QStringLiteral("S4-05-sync"));
  sync_btn_->setCheckable(true);
  sync_btn_->setChecked(true);
  sync_btn_->setToolTip(QStringLiteral("동기 재생 — 켜면 모든 타일이 같은 시각, 끄면 고른 타일만 제어"));
  ui::kit::setThemedStyle(sync_btn_, QStringLiteral("QPushButton:checked{background:{{acb}};border-color:{{ac}};color:{{act}};font-weight:600;}"));
  connect(sync_btn_, &QPushButton::toggled, this, [this](bool on) { engine_->setSync(on); });
  bar->addWidget(sync_btn_);

  bookmark_btn_ = ui::kit::ghostButton(QStringLiteral("북마크"), bar);
  bookmark_btn_->setObjectName(QStringLiteral("S4-05-bookmark"));
  bookmark_btn_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("북마크"), QKeySequence(QStringLiteral("B"))));
  connect(bookmark_btn_, &QPushButton::clicked, this, &PlaybackPage::bookmarkHere);
  bar->addWidget(bookmark_btn_);

  auto* exp = ui::kit::primaryButton(QStringLiteral("내보내기"), bar);
  exp->setObjectName(QStringLiteral("S4-05-export"));
  exp->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("내보내기"), QKeySequence(QStringLiteral("X"))));
  connect(exp, &QPushButton::clicked, this, &PlaybackPage::exportSelection);
  bar->addWidget(exp);
  return bar;
}

QWidget* PlaybackPage::buildCameraPanel() {
  auto* panel = new QWidget(this);
  panel->setObjectName(QStringLiteral("S4-06"));
  panel->setAttribute(Qt::WA_StyledBackground);
  panel->setMinimumWidth(210);
  panel->setMaximumWidth(250);
  ui::kit::setThemedStyle(panel, QStringLiteral("#S4-06{background:{{pn}};border-right:1px solid {{ln}};}"));
  auto* col = new QVBoxLayout(panel);
  col->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  col->setSpacing(m::kSpaceMd);
  auto* head = new ui::kit::SectionHeader(QStringLiteral("카메라"), ui::kit::SectionHeader::Level::Panel, panel);
  head->setHelp(QStringLiteral("재생할 카메라 놓기"),
                QStringLiteral("카메라를 그리드로 끌어다 놓거나 두 번 누르면 고른 날짜의 0시~24시 타임라인이 열립니다."),
                QStringLiteral("파란 점 = 지금 재생 중인 카메라. 재생 중 녹화가 없는 구간을 만나면 타일에 '이 시각 녹화 없음 · "
                               "다음 녹화 시각' 이 뜨고 자동으로 이어 재생합니다."));
  col->addWidget(head);
  camera_search_ = new QLineEdit(panel);
  camera_search_->setObjectName(QStringLiteral("S4-06-search"));
  camera_search_->setPlaceholderText(QStringLiteral("카메라 검색"));
  camera_search_->setClearButtonEnabled(true);
  col->addWidget(camera_search_);
  camera_list_ = new CameraList(panel);
  camera_list_->setObjectName(QStringLiteral("S4-06-list"));
  camera_list_->setDragEnabled(true);
  camera_list_->setDragDropMode(QAbstractItemView::DragOnly);
  camera_list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  camera_list_->setFrameShape(QFrame::NoFrame);
  col->addWidget(camera_list_, 1);
  connect(camera_search_, &QLineEdit::textChanged, this, [this](const QString& text) {
    for (int i = 0; i < camera_list_->count(); ++i) {
      QListWidgetItem* it = camera_list_->item(i);
      it->setHidden(!text.isEmpty() && !it->text().contains(text, Qt::CaseInsensitive) &&
                    !it->data(Qt::UserRole).toString().contains(text, Qt::CaseInsensitive));
    }
  });
  // 두 번 누르기 = 다음 빈 칸에 놓기(이미 놓인 카메라면 그대로)
  auto place = [this](QListWidgetItem* it) {
    const QString id = it->data(Qt::UserRole).toString();
    const int n = static_cast<int>(engine_->cameras().size());
    dropOnTile(engine_->cameras().contains(id) ? engine_->cameras().indexOf(id) : n, {id});
  };
  connect(camera_list_, &QListWidget::itemActivated, this, place);
  // 검색 칸에서 Enter = 맨 위에 보이는 카메라를 놓는다(키보드만으로 놓기)
  connect(camera_search_, &QLineEdit::returnPressed, this, [this, place] {
    for (int i = 0; i < camera_list_->count(); ++i)
      if (!camera_list_->item(i)->isHidden()) return place(camera_list_->item(i));
  });
  return panel;
}

QWidget* PlaybackPage::buildTransport() {
  auto* row = new QWidget(this);
  row->setObjectName(QStringLiteral("S4-08"));
  row->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(row, QStringLiteral("#S4-08{border-bottom:1px solid {{ln}};}"));
  // 전송 단추 줄 + 배속 줄 — 좁은 창에서 배속 글자가 줄어 '…' 로 잘리지 않게 캔버스가 줄바꿈하는 자리에서 나눈다
  auto* rows = new QVBoxLayout(row);
  rows->setContentsMargins(m::kSpaceMd, m::kSpaceMd, m::kSpaceMd, m::kSpaceMd);
  rows->setSpacing(m::kSpaceSm);
  auto* box = new QHBoxLayout;
  box->setSpacing(m::kSpaceSm);
  rows->addLayout(box);
  // ⏮ ⏭ 은 앱 글꼴에 글리프가 없어 네모로 보인다 — 그려지는 ◀ ▶ 로 쓴다
  struct Def {
    const char* id;
    const char* text;
    const char* tip;
    const char* key;
  };
  const Def defs[] = {{"eventPrev", "|◀◀", "이전 이벤트", "PgUp"}, {"reverse", "◀", "역재생", "J"},
                      {"framePrev", "◁|", "이전 프레임", ","},   {"toggle", "", "재생/정지", "Space"},
                      {"frameNext", "|▷", "다음 프레임", "."},   {"forward", "▶", "재생", "L"},
                      {"eventNext", "▶▶|", "다음 이벤트", "PgDown"}};
  for (const Def& d : defs) {
    const QString id = QStringLiteral("S4-08-") + QLatin1String(d.id);
    const QString tip = ui::kit::tooltipWithKey(QString::fromUtf8(d.tip), QKeySequence(QString::fromLatin1(d.key)));
    QAbstractButton* b = nullptr;
    if (QLatin1String(d.id) == QLatin1String("toggle")) {
      toggle_btn_ = ui::kit::primaryButton(QString(), row);
      toggle_btn_->setFixedSize(40, m::kControl);
      b = toggle_btn_;
    } else {
      b = toolButton(id, QString::fromUtf8(d.text), tip, row);
    }
    b->setObjectName(id);
    b->setToolTip(tip);
    b->setAccessibleName(QString::fromUtf8(d.tip));
    transport_.insert(QLatin1String(d.id), b);
    box->addWidget(b);
  }
  connect(transport_.value(QStringLiteral("eventPrev")), &QAbstractButton::clicked, this, [this] { gotoEvent(false); });
  connect(transport_.value(QStringLiteral("eventNext")), &QAbstractButton::clicked, this, [this] { gotoEvent(true); });
  connect(transport_.value(QStringLiteral("reverse")), &QAbstractButton::clicked, this, &PlaybackPage::playReverse);
  connect(transport_.value(QStringLiteral("forward")), &QAbstractButton::clicked, this, &PlaybackPage::playForward);
  connect(transport_.value(QStringLiteral("framePrev")), &QAbstractButton::clicked, this, [this] { stepFrame(-1); });
  connect(transport_.value(QStringLiteral("frameNext")), &QAbstractButton::clicked, this, [this] { stepFrame(1); });
  connect(toggle_btn_, &QPushButton::clicked, this, &PlaybackPage::togglePlay);
  box->addStretch(1);

  auto* speeds = new QWidget(row);
  speeds->setObjectName(QStringLiteral("S4-09"));
  auto* sbox = new QHBoxLayout(speeds);
  sbox->setContentsMargins(0, 0, 0, 0);
  sbox->setSpacing(2);
  speed_group_ = new QButtonGroup(this);
  speed_group_->setExclusive(true);
  const QList<double>& steps = speedSteps();
  for (int i = 0; i < steps.size(); ++i) {
    auto* b = toolButton(QStringLiteral("S4-09-") + speedId(steps[i]), speedLabel(steps[i]),
                         QStringLiteral("배속 %1").arg(speedLabel(steps[i])), speeds, true);
    b->setFixedHeight(m::kControlSmall);
    b->setFont(ui::uiFont(m::kTextSm));
    b->setMinimumWidth(b->sizeHint().width());
    speed_group_->addButton(b, i);
    sbox->addWidget(b);
  }
  connect(speed_group_, &QButtonGroup::idClicked, this, [this](int i) { setSpeed(speedSteps()[i]); });
  auto* sbar = new QHBoxLayout;
  sbar->setSpacing(m::kSpaceSm);
  rows->addLayout(sbar);
  sbar->addWidget(speeds);
  sbar->addWidget(new ui::HelpButton(
      QStringLiteral("S4-09 배속"),
      QStringLiteral("6배속 이상은 I-frame 만 받아 빠르게 훑고(초당 최대 15장), 그 아래는 모든 프레임을 재생합니다."),
      QStringLiteral("J · K · L = 역재생 · 정지 · 재생(반복해 누르면 빨라짐), [ ] = 배속 내림 · 올림, , . = 프레임 단위 "
                     "이동. 역재생은 I-frame 을 거꾸로 보여 줍니다. 동기 재생을 끄면 고른 타일만 제어합니다."),
      row));
  sbar->addStretch(1);
  return row;
}

QWidget* PlaybackPage::buildEventPanel() {
  auto* holder = new QWidget(this);
  auto* hbox = new QHBoxLayout(holder);
  hbox->setContentsMargins(0, 0, 0, 0);
  hbox->setSpacing(0);

  event_panel_ = new QWidget(holder);
  event_panel_->setObjectName(QStringLiteral("S4-14"));
  event_panel_->setAttribute(Qt::WA_StyledBackground);
  event_panel_->setMinimumWidth(260);
  event_panel_->setMaximumWidth(310);
  ui::kit::setThemedStyle(event_panel_, QStringLiteral("#S4-14{background:{{pn}};border-left:1px solid {{ln}};}"));
  auto* col = new QVBoxLayout(event_panel_);
  col->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  col->setSpacing(m::kSpaceMd);
  auto* head = new ui::kit::SectionHeader(QStringLiteral("이벤트"), ui::kit::SectionHeader::Level::Panel, event_panel_);
  event_count_ = new QLabel(event_panel_);
  event_count_->setObjectName(QStringLiteral("S4-14-count"));
  ui::kit::setThemedStyle(event_count_, QStringLiteral("color:{{tx3}};"));
  head->addWidget(event_count_);
  head->setHelp(QStringLiteral("S4-14 이벤트"),
                QStringLiteral("누르면 그 이벤트 5초 전으로 이동하고, 두 번 누르면 해당 카메라만 크게 봅니다."),
                QStringLiteral("N 으로 패널을 접고 펼칩니다. '범위만' 을 켜면 지금 보이는 축척 안의 이벤트만 남깁니다. "
                               "심각도 = ◆ 심각 · ▲ 주의 · ● 정보."));
  auto* close = toolButton(QStringLiteral("S4-14-close"), QStringLiteral("»"),
                           ui::kit::tooltipWithKey(QStringLiteral("패널 닫기"), QKeySequence(QStringLiteral("N"))), event_panel_);
  close->setAutoRaise(true);
  head->addWidget(close);
  col->addWidget(head);
  event_range_ = new QPushButton(QStringLiteral("범위만"), event_panel_);
  event_range_->setObjectName(QStringLiteral("S4-14-range"));
  event_range_->setCheckable(true);
  ui::kit::setThemedStyle(event_range_, QStringLiteral("QPushButton{border-radius:10px;padding:2px 9px;}"
                                                       "QPushButton:checked{background:{{acb}};border-color:{{ac}};color:{{act}};}"));
  connect(event_range_, &QPushButton::toggled, this, &PlaybackPage::refreshEventPanel);
  auto* chips = new QHBoxLayout;
  chips->addWidget(event_range_);
  chips->addStretch(1);
  col->addLayout(chips);
  event_list_ = new QListWidget(event_panel_);
  event_list_->setObjectName(QStringLiteral("S4-14-list"));
  event_list_->setFrameShape(QFrame::NoFrame);
  event_list_->setSpacing(2);
  col->addWidget(event_list_, 1);
  event_empty_ = new QLabel(event_panel_);
  event_empty_->setObjectName(QStringLiteral("S4-14-empty"));
  event_empty_->setAlignment(Qt::AlignCenter);
  ui::kit::setThemedStyle(event_empty_, QStringLiteral("color:{{tx3}};"));
  col->addWidget(event_empty_, 1);
  connect(event_list_, &QListWidget::itemClicked, this,
          [this](QListWidgetItem* it) { seekTo(it->data(Qt::UserRole).toLongLong() - kEventLeadUs); });
  connect(event_list_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* it) {
    const int i = static_cast<int>(engine_->cameras().indexOf(it->data(Qt::UserRole + 1).toString()));
    if (i >= 0 && maximized_ != i) toggleMaximize(i);
  });
  connect(close, &QToolButton::clicked, this, &PlaybackPage::toggleEventPanel);

  event_rail_ = new QWidget(holder);
  event_rail_->setObjectName(QStringLiteral("S4-14-rail"));
  event_rail_->setAttribute(Qt::WA_StyledBackground);
  event_rail_->setFixedWidth(38);
  ui::kit::setThemedStyle(event_rail_, QStringLiteral("#S4-14-rail{background:{{pn}};border-left:1px solid {{ln}};}"));
  auto* rcol = new QVBoxLayout(event_rail_);
  rcol->setContentsMargins(4, m::kSpaceMd, 4, 0);
  auto* open = toolButton(QStringLiteral("S4-14-open"), QStringLiteral("«"),
                          ui::kit::tooltipWithKey(QStringLiteral("이벤트 패널 열기"), QKeySequence(QStringLiteral("N"))),
                          event_rail_);
  open->setAutoRaise(true);
  rcol->addWidget(open);
  rcol->addStretch(1);
  connect(open, &QToolButton::clicked, this, &PlaybackPage::toggleEventPanel);
  event_rail_->hide();

  hbox->addWidget(event_panel_);
  hbox->addWidget(event_rail_);
  return holder;
}

void PlaybackPage::refreshCameras() {
  if (!deps_.rest) return;
  QPointer<PlaybackPage> self(this);
  deps_.rest->get(QStringLiteral("/api/v1/cameras"), [self](net::ApiResult r) {
    if (!self || !r.ok || !r.body.is_array()) return;
    self->camera_ids_.clear();
    self->camera_list_->clear();
    for (const json& c : r.body) {
      if (!c.is_object() || !c.contains("id") || !c["id"].is_string()) continue;
      const QString id = qs(c["id"].get<std::string>());
      const QString name = c.contains("name") && c["name"].is_string() ? qs(c["name"].get<std::string>()) : QString();
      self->names_[id] = name;
      self->camera_ids_ << id;
      auto* it = new QListWidgetItem(name.isEmpty() ? id : name, self->camera_list_);
      it->setData(Qt::UserRole, id);
    }
    self->setCameras(self->engine_->cameras());  // 이름 · 점을 다시
    self->loadDay();
  });
}

void PlaybackPage::setCameras(const QStringList& cameras) {
  engine_->setCameras(cameras);
  const QStringList playing = engine_->cameras();
  for (int i = 0; i < camera_list_->count(); ++i) {
    QListWidgetItem* it = camera_list_->item(i);
    const bool on = playing.contains(it->data(Qt::UserRole).toString());
    it->setIcon(dot(on ? u"ac" : u"ok"));
    it->setData(Qt::UserRole + 1, on);
  }
  refreshTiles();
}

void PlaybackPage::dropOnTile(int index, const QStringList& cameras) {
  QStringList list = engine_->cameras();
  int at = std::clamp(index, 0, static_cast<int>(list.size()));
  for (const QString& c : cameras) {
    if (c.isEmpty()) continue;
    const auto existing = list.indexOf(c);
    if (existing >= 0) {
      // 이미 놓인 카메라 — 그 칸으로 옮긴다(자리 바꿈)
      if (at < list.size()) list.swapItemsAt(existing, at);
    } else if (at < list.size()) {
      list[at] = c;
    } else {
      list << c;
    }
    ++at;
  }
  while (list.size() > kMaxSplit * kMaxSplit) list.removeLast();
  const bool was_open = engine_->isOpen();
  const bool grow = list.size() > split_ * split_;
  setCameras(list);
  if (grow) {
    int n = split_;
    while (n * n < list.size() && n < kMaxSplit) ++n;
    setSplit(n);
  }
  if (!was_open && !list.isEmpty()) {
    // 처음 놓을 때 — 고른 날의 지금 위치, 없으면 오늘은 1분 전 · 지난 날은 0시
    const timeline::Window w = dayWindow(day_, deps_.zone);
    qint64 at_us = engine_->position();
    if (at_us < w.from_us || at_us >= w.to_us) at_us = day_ == dayOf(now(), deps_.zone) ? now() - 60'000'000 : w.from_us;
    engine_->open(std::max(at_us, w.from_us));
  }
  loadDay();
  loadBookmarks();
  if (calendar_->isVisible()) loadCalendar();
}

void PlaybackPage::openAt(const QStringList& cameras, qint64 at_us) {
  if (at_us > 0 && dayOf(at_us, deps_.zone) != day_) {
    day_ = dayOf(at_us, deps_.zone);
    refreshDateLabel();
  }
  QStringList list;
  for (const QString& c : cameras)
    if (!c.isEmpty() && !list.contains(c)) list << c;
  while (list.size() > kMaxSplit * kMaxSplit) list.removeLast();
  if (list.isEmpty()) list = engine_->cameras();
  setCameras(list);
  int n = 1;
  while (n * n < list.size() && n < kMaxSplit) ++n;
  if (n > split_ || list.size() == 1) setSplit(n);
  if (!list.isEmpty()) {
    const timeline::Window w = dayWindow(day_, deps_.zone);
    engine_->open(at_us > 0 ? at_us : w.from_us);
  }
  loadDay();
  loadBookmarks();
}

void PlaybackPage::setSplit(int n) {
  n = std::clamp(n, 1, kMaxSplit);
  if (QAbstractButton* b = split_group_->button(n)) b->setChecked(true);
  if (n == split_ && tiles_.size() == n * n) return;
  split_ = n;
  maximized_ = -1;
  layoutTiles();
}

void PlaybackPage::layoutTiles() {
  const int want = std::max(split_ * split_, static_cast<int>(engine_->cameras().size()));
  while (tiles_.size() > want) delete tiles_.takeLast();
  while (tiles_.size() < want) {
    auto* t = new PlaybackTile(static_cast<int>(tiles_.size()), grid_host_);
    connect(t, &PlaybackTile::activated, this, &PlaybackPage::selectTile);
    connect(t, &PlaybackTile::maximizeRequested, this, &PlaybackPage::toggleMaximize);
    connect(t, &PlaybackTile::cameraDropped, this, &PlaybackPage::dropOnTile);
    tiles_.push_back(t);
  }
  for (PlaybackTile* t : tiles_) grid_->removeWidget(t);
  for (int i = 0; i < tiles_.size(); ++i) {
    PlaybackTile* t = tiles_[i];
    t->setPipeline(engine_->pipeline(i));
    const bool shown = maximized_ < 0 ? i < split_ * split_ : i == maximized_;
    t->setVisible(shown);
    if (!shown) continue;
    if (maximized_ >= 0)
      grid_->addWidget(t, 0, 0);
    else
      grid_->addWidget(t, i / split_, i % split_);
  }
  for (int r = 0; r < kMaxSplit; ++r) {
    grid_->setRowStretch(r, maximized_ < 0 && r < split_ ? 1 : (maximized_ >= 0 && r == 0 ? 1 : 0));
    grid_->setColumnStretch(r, maximized_ < 0 && r < split_ ? 1 : (maximized_ >= 0 && r == 0 ? 1 : 0));
  }
  refreshTiles();
}

void PlaybackPage::refreshTile(int index) {
  PlaybackTile* t = tile(index);
  if (!t) return;
  if (index < engine_->tileCount()) {
    const TileStatus& s = engine_->status(index);
    t->setStatus(s, cameraName(s.camera));
    t->setSelected(index == engine_->target());
  } else {
    t->setStatus({}, {});
    t->setSelected(false);
  }
}

void PlaybackPage::refreshTiles() {
  // 카메라가 타일 수보다 많아지면(놓기 · 의도) 칸을 늘린다
  if (tiles_.size() < engine_->tileCount()) return layoutTiles();
  for (int i = 0; i < tiles_.size(); ++i) {
    tiles_[i]->setPipeline(engine_->pipeline(i));
    refreshTile(i);
  }
}

void PlaybackPage::selectTile(int index) {
  if (index >= engine_->tileCount()) return;
  engine_->setTarget(index);
  refreshTiles();
  refreshTransport();
}

void PlaybackPage::toggleMaximize(int index) {
  if (index >= engine_->tileCount()) return;
  maximized_ = maximized_ == index ? -1 : index;
  selectTile(index);
  layoutTiles();
}

void PlaybackPage::refreshTransport() {
  const double speed = engine_->speed();
  const bool playing = engine_->playing();
  toggle_btn_->setText(playing ? QStringLiteral("❚❚") : QStringLiteral("▶"));
  toggle_btn_->setAccessibleName(playing ? QStringLiteral("일시정지") : QStringLiteral("재생"));
  toggle_btn_->setProperty("playing", playing);
  const int i = static_cast<int>(speedSteps().indexOf(speed));
  if (QAbstractButton* b = speed_group_->button(i)) b->setChecked(true);
  mode_badge_->setText(modeBadge(speed));
  mode_badge_->setProperty("keyframeOnly", keyframeOnly(speed));
  ui::kit::setThemedStyle(mode_badge_, keyframeOnly(speed)
                                           ? QStringLiteral("color:{{evt}};border:1px solid {{wl}};border-radius:10px;padding:2px 9px;")
                                           : QStringLiteral("color:{{tx2}};border:1px solid {{ln2}};border-radius:10px;padding:2px 9px;"));
}

void PlaybackPage::refreshTime() {
  const qint64 pos = engine_->position();
  time_btn_->setText(pos > 0 ? ui::kit::formatTime(pos, ui::kit::TimeFormat::TimeMillis, deps_.zone)
                             : QStringLiteral("--:--:--.---"));
}

void PlaybackPage::refreshDateLabel() {
  static const char* kDows[] = {"월", "화", "수", "목", "금", "토", "일"};
  date_btn_->setText(QStringLiteral("%1 (%2)").arg(day_.toString(QStringLiteral("yyyy-MM-dd")),
                                                   QString::fromUtf8(kDows[day_.dayOfWeek() - 1])));
}

void PlaybackPage::setDay(QDate day) {
  if (!day.isValid() || day > dayOf(now(), deps_.zone)) return;
  if (day == day_) return;
  day_ = day;
  refreshDateLabel();
  calendar_->setSelected(day_);
  loadDay();
  loadBookmarks();
}

void PlaybackPage::loadDay() {
  const quint64 gen = ++day_gen_;
  const timeline::Window w = dayWindow(day_, deps_.zone);
  timeline_->setRange(w.from_us, w.to_us);
  if (engine_->position() > 0) timeline_->setPlayhead(engine_->position());
  showNoRecording(false);
  const QStringList cams = engine_->cameras();
  if (cams.isEmpty()) {
    timeline_->setLanes({});
    timeline_->setFlags({});
    flags_.clear();
    refreshEventPanel();
    timeline_note_->setText(QStringLiteral("카메라를 끌어다 놓으면 고른 날의 0시~24시 타임라인이 열립니다"));
    timeline_note_->setProperty("screenState", QStringLiteral("empty"));
    timeline_note_->show();
    return;
  }
  timeline_note_->setText(QStringLiteral("타임라인 불러오는 중…"));
  timeline_note_->setProperty("screenState", QStringLiteral("loading"));
  timeline_note_->show();
  // 화면 폭(약 1200 px)에 맞는 개수로 서버가 틈을 잇게 한다
  const qint64 res_ms = std::max<qint64>(1, w.span() / 1000 / 1200);
  QPointer<PlaybackPage> self(this);
  index_->fetch(cams, w.from_us, w.to_us, res_ms, [self, gen, cams](const timeline::RecordingIndexClient::Result& r) {
    if (!self || gen != self->day_gen_) return;
    switch (r.probe) {
      case Probe::Available: break;
      case Probe::ServerPending:
        self->timeline_note_->setText(QStringLiteral("서버 준비 중 — %1").arg(timeline::RecordingIndexClient::endpoint()));
        self->timeline_note_->setProperty("screenState", QStringLiteral("server_pending"));
        return;
      case Probe::NoPermission:
        self->timeline_note_->setText(QStringLiteral("재생 권한이 있는 카메라가 없습니다"));
        self->timeline_note_->setProperty("screenState", QStringLiteral("no_permission"));
        return;
      case Probe::Error:
        self->timeline_note_->setText(QStringLiteral("타임라인을 불러오지 못했습니다 · %1").arg(r.api.error.message));
        self->timeline_note_->setProperty("screenState", QStringLiteral("error"));
        return;
    }
    QList<timeline::Lane> lanes = r.lanes;
    bool any = false;
    for (timeline::Lane& l : lanes) {
      l.label = self->cameraName(l.camera);
      for (const timeline::Span& s : l.spans) any = any || s.kind != timeline::SpanKind::Gap;
    }
    self->timeline_->setLanes(lanes);
    self->flags_ = r.flags;
    self->timeline_->setFlags(r.flags);
    self->timeline_note_->hide();
    self->timeline_note_->setProperty("screenState", QStringLiteral("ready"));
    self->showNoRecording(!any);
    self->refreshEventPanel();
  });
}

void PlaybackPage::showNoRecording(bool show) {
  norec_->setVisible(show);
  if (!show) return;
  norec_title_->setText(QStringLiteral("%1 녹화 없음").arg(day_.toString(QStringLiteral("M월 d일"))));
  norec_prev_->setText(QStringLiteral("‹ %1").arg(day_.addDays(-1).toString(QStringLiteral("M월 d일"))));
  norec_next_->setText(QStringLiteral("%1 ›").arg(day_.addDays(1).toString(QStringLiteral("M월 d일"))));
  norec_next_->setEnabled(day_.addDays(1) <= dayOf(now(), deps_.zone));
}

void PlaybackPage::loadCalendar() {
  const QStringList cams = engine_->cameras();
  const quint64 gen = ++cal_gen_;
  calendar_->setDays({});
  if (cams.isEmpty() || !deps_.rest) return;
  const QDate month = calendar_->month();
  const int tz = deps_.zone.offsetFromUtc(QDateTime(month.addDays(14), QTime(12, 0), deps_.zone)) / 60;
  auto acc = std::make_shared<QMap<QDate, CalendarDay>>();
  auto left = std::make_shared<int>(static_cast<int>(cams.size()));
  QPointer<PlaybackPage> self(this);
  for (const QString& c : cams) {
    const QString path = QStringLiteral("/api/v1/recordings/calendar?camera=%1&month=%2&tz_offset_min=%3")
                             .arg(encode(c), month.toString(QStringLiteral("yyyy-MM")))
                             .arg(tz);
    deps_.rest->get(path, [self, gen, acc, left](net::ApiResult r) {
      if (!self || gen != self->cal_gen_) return;
      if (r.ok) mergeCalendar(*acc, calendarDays(r.body));
      if (--*left == 0) self->calendar_->setDays(*acc);
    });
  }
}

void PlaybackPage::loadBookmarks() {
  const QStringList cams = engine_->cameras();
  if (cams.isEmpty() || !deps_.rest) return timeline_->setBookmarks({});
  const timeline::Window w = dayWindow(day_, deps_.zone);
  QStringList enc;
  for (const QString& c : cams) enc << encode(c);
  const QString path = QStringLiteral("%1?cameras=%2&from=%3&to=%4").arg(kBookmarksPath, enc.join(QLatin1Char(','))).arg(w.from_us).arg(w.to_us);
  QPointer<PlaybackPage> self(this);
  const quint64 gen = day_gen_;
  deps_.rest->get(path, [self, gen, cams](net::ApiResult r) {
    if (!self || gen != self->day_gen_) return;
    self->bookmark_probe_ = ui::kit::classifyProbe(r);
    const bool pending = self->bookmark_probe_ == Probe::ServerPending;
    self->bookmark_btn_->setProperty("screenState", pending ? QStringLiteral("server_pending") : QString());
    self->bookmark_btn_->setToolTip(pending ? QStringLiteral("북마크 (B) — 서버 준비 중: GET · POST %1").arg(kBookmarksPath)
                                            : ui::kit::tooltipWithKey(QStringLiteral("북마크"), QKeySequence(QStringLiteral("B"))));
    self->timeline_->setBookmarks(self->bookmark_probe_ == Probe::Available ? bookmarksFromJson(r.body, cams)
                                                                             : QList<timeline::Bookmark>{});
  });
}

void PlaybackPage::refreshEventPanel() {
  QList<timeline::Flag> list = flags_;
  if (event_range_->isChecked()) {
    const timeline::Window w = timeline_->window();
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&](const timeline::Flag& f) { return f.at_us < w.from_us || f.at_us > w.to_us; }),
               list.end());
  }
  // 최근 것이 위
  std::sort(list.begin(), list.end(), [](const timeline::Flag& a, const timeline::Flag& b) { return a.at_us > b.at_us; });
  event_list_->clear();
  for (const timeline::Flag& f : list) {
    auto* it = new QListWidgetItem(QStringLiteral("%1 %2\n%3 · %4")
                                       .arg(timeline::severitySymbol(f.severity), f.type,
                                            ui::kit::formatTime(f.at_us, ui::kit::TimeFormat::Time, deps_.zone),
                                            cameraName(f.camera)),
                                   event_list_);
    it->setData(Qt::UserRole, f.at_us);
    it->setData(Qt::UserRole + 1, f.camera);
  }
  event_count_->setText(QString::number(list.size()));
  event_list_->setVisible(!list.isEmpty());
  event_empty_->setVisible(list.isEmpty());
  event_empty_->setText(engine_->cameras().isEmpty() ? QStringLiteral("카메라를 놓으면 그날 이벤트가 보입니다")
                                                     : QStringLiteral("이 날 이벤트 없음"));
}

void PlaybackPage::seekTo(qint64 at_us) {
  if (at_us <= 0) return;
  if (engine_->tileCount() == 0) {
    timeline_->setPlayhead(at_us);
    return;
  }
  engine_->seek(at_us);
}

void PlaybackPage::togglePlay() { engine_->togglePlay(); }

void PlaybackPage::playForward() {
  const double s = jklForward(engine_->speed(), engine_->playing());
  setSpeed(s);
  if (!engine_->playing()) engine_->play();
}

void PlaybackPage::playReverse() {
  const double s = jklReverse(engine_->speed(), engine_->playing());
  setSpeed(s);
  if (!engine_->playing()) engine_->play();
}

void PlaybackPage::stop() { engine_->pause(); }

void PlaybackPage::stepFrame(int dir) { engine_->step(dir); }

void PlaybackPage::speedUp() { setSpeed(playback::speedUp(engine_->speed())); }

void PlaybackPage::speedDown() { setSpeed(playback::speedDown(engine_->speed())); }

void PlaybackPage::setSpeed(double speed) {
  engine_->setSpeed(speed);
  refreshTransport();
}

void PlaybackPage::gotoEvent(bool next) {
  const auto t = eventTarget(flags_, engine_->position(), next);
  if (!t) return emit notice(next ? QStringLiteral("다음 이벤트가 없습니다") : QStringLiteral("이전 이벤트가 없습니다"));
  seekTo(*t);
}

void PlaybackPage::gotoDayEdge(bool end) {
  const timeline::Window w = dayWindow(day_, deps_.zone);
  // 끝 = 그날 마지막 10초(오늘이면 지금 10초 전)
  seekTo(end ? std::min(w.to_us, now()) - 10'000'000 : w.from_us);
}

void PlaybackPage::showGoto() {
  goto_edit_->show();
  goto_btn_->show();
  goto_edit_->setFocus();
  goto_edit_->selectAll();
}

bool PlaybackPage::gotoText(const QString& text) {
  const auto t = parseGotoTime(text, now(), day_, deps_.zone);
  goto_edit_->setProperty("invalid", !t.has_value());
  ui::kit::repolish(goto_edit_);
  if (!t || *t > now()) {
    emit notice(QStringLiteral("시각을 알아듣지 못했습니다: %1 — 예: 어제 14:30 · -15m · 14:30:05").arg(text));
    return false;
  }
  goto_edit_->hide();
  goto_btn_->hide();
  const QDate d = dayOf(*t, deps_.zone);
  if (d != day_) setDay(d);
  if (engine_->tileCount() > 0 && !engine_->isOpen())
    engine_->open(*t);
  else
    seekTo(*t);
  return true;
}

void PlaybackPage::zoomTimeline(bool in) { timeline_->setScale(timeline::zoomed(timeline_->scale(), in)); }

void PlaybackPage::showCalendar() {
  const QDate today = dayOf(now(), deps_.zone);
  calendar_->setToday(today);
  calendar_->setSelected(day_);
  const QDate before = calendar_->month();
  calendar_->setMonth(day_);
  if (calendar_->month() == before) loadCalendar();  // 같은 달이면 monthChanged 가 오지 않는다
  calendar_->adjustSize();
  calendar_->move(date_btn_->mapToGlobal(QPoint(0, date_btn_->height() + m::kSpaceXs)));
  calendar_->show();
}

void PlaybackPage::toggleEventPanel() {
  const bool open = !event_panel_->isVisible();
  event_panel_->setVisible(open);
  event_rail_->setVisible(!open);
}

void PlaybackPage::addBookmark(const QString& camera, qint64 at_us, qint64 end_us) {
  if (camera.isEmpty() || at_us <= 0) return emit notice(QStringLiteral("북마크할 카메라 · 시각이 없습니다"));
  if (!deps_.rest) return;
  json body{{"camera", ss(camera)}, {"at_us", at_us}};
  if (end_us > at_us) body["end_us"] = end_us;
  QPointer<PlaybackPage> self(this);
  deps_.rest->post(kBookmarksPath, body, [self, at_us](net::ApiResult r) {
    if (!self) return;
    switch (ui::kit::classifyProbe(r)) {
      case Probe::Available:
        emit self->notice(QStringLiteral("북마크를 더했습니다 · %1")
                              .arg(ui::kit::formatTime(at_us, ui::kit::TimeFormat::DateTime, self->deps_.zone)));
        return self->loadBookmarks();
      case Probe::ServerPending:
        self->bookmark_probe_ = Probe::ServerPending;
        self->bookmark_btn_->setProperty("screenState", QStringLiteral("server_pending"));
        self->bookmark_btn_->setToolTip(QStringLiteral("북마크 (B) — 서버 준비 중: GET · POST %1").arg(kBookmarksPath));
        return emit self->notice(QStringLiteral("북마크 — 서버 준비 중 (POST %1)").arg(kBookmarksPath));
      case Probe::NoPermission: return emit self->notice(QStringLiteral("북마크 권한이 없습니다"));
      case Probe::Error:
        return emit self->notice(QStringLiteral("북마크를 더하지 못했습니다 · %1").arg(r.error.message));
    }
  });
}

void PlaybackPage::bookmarkHere() {
  const int t = engine_->target();
  addBookmark(t < engine_->tileCount() ? engine_->status(t).camera : QString(), engine_->position());
}

void PlaybackPage::exportSelection() {
  const QStringList cams = engine_->cameras();
  if (cams.isEmpty()) return emit notice(QStringLiteral("내보낼 카메라가 없습니다 — 카메라를 먼저 놓습니다"));
  timeline::Window w = timeline_->selection();
  if (w.span() <= 0) w = timeline_->window();
  emit intentRequested(QStringLiteral("export.open"), {{QStringLiteral("cameras"), cams},
                                                       {QStringLiteral("start_us"), w.from_us},
                                                       {QStringLiteral("end_us"), w.to_us}});
}

void PlaybackPage::showRangeMenu(qint64 s, qint64 e) {
  const QStringList cams = engine_->cameras();
  if (cams.isEmpty() || e <= s) return;
  auto* menu = new QMenu(this);
  menu->setObjectName(QStringLiteral("S4-range-menu"));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  const QVariantMap args{{QStringLiteral("cameras"), cams}, {QStringLiteral("start_us"), s}, {QStringLiteral("end_us"), e}};
  QAction* exp = menu->addAction(QStringLiteral("이 구간 내보내기…"));
  exp->setObjectName(QStringLiteral("S4-range-export"));
  connect(exp, &QAction::triggered, this, [this, args] { emit intentRequested(QStringLiteral("export.open"), args); });
  QAction* dl = menu->addAction(QStringLiteral("이 구간 다운로드…"));
  dl->setObjectName(QStringLiteral("S4-range-download"));
  connect(dl, &QAction::triggered, this, [this, args] { emit intentRequested(QStringLiteral("download.open"), args); });
  QAction* bm = menu->addAction(QStringLiteral("이 구간 북마크"));
  bm->setObjectName(QStringLiteral("S4-range-bookmark"));
  connect(bm, &QAction::triggered, this, [this, s, e] {
    const int t = engine_->target();
    addBookmark(t < engine_->tileCount() ? engine_->status(t).camera : QString(), s, e);
  });
  menu->popup(QCursor::pos());
}

void PlaybackPage::markCommandPending(const QString& op) {
  QList<QAbstractButton*> buttons;
  if (op == QLatin1String("speed")) buttons = speed_group_->buttons();
  else if (op == QLatin1String("step")) buttons = {transport_.value(QStringLiteral("framePrev")), transport_.value(QStringLiteral("frameNext"))};
  else buttons = {toggle_btn_};
  for (QAbstractButton* b : buttons) {
    if (!b) continue;
    b->setProperty("screenState", QStringLiteral("server_pending"));
    b->setToolTip(QStringLiteral("서버 준비 중 — Media CONTROL{op:\"%1\"}").arg(op));
  }
  emit notice(QStringLiteral("서버 준비 중 — 서버가 재생 명령 '%1' 을(를) 아직 모릅니다").arg(op));
}

}  // namespace nvr::client::screens::playback
