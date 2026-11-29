#include "screens/playback/playback_page.h"

#include <algorithm>
#include <memory>
#include <utility>

#include <QAbstractButton>
#include <QButtonGroup>
#include <QCursor>
#include <QDateTime>
#include <QDir>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPushButton>
#include <QRegularExpression>
#include <QShortcut>
#include <QStandardPaths>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "layout/mime.h"
#include "net/rest_client.h"
#include "net/tls_trust.h"
#include "nvrcore/dto.h"
#include "screens/playback/calendar_popup.h"
#include "screens/playback/flow_row.h"
#include "screens/playback/playback_icons.h"
#include "screens/playback/playback_tile.h"
#include "screens/playback/playback_timeline.h"
#include "timeline/recording_index.h"
#include "ui/help_button.h"
#include "ui/icons.h"
#include "ui/kit/buttons.h"
#include "ui/kit/format_time.h"
#include "ui/kit/require_permission.h"
#include "ui/kit/style.h"
#include "ui/kit/toast.h"
#include "ui/kit/toolbar.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::playback {

namespace m = ui::metrics;
using nlohmann::json;
using ui::kit::Probe;
using State = TileStatus::State;
using camera_tree::Mode;

namespace {

constexpr int kMaxSplit = 4;  // 4×4 = 동기 재생 한도 16
const QString kBookmarksPath = QStringLiteral("/api/v1/bookmarks");
const QString kSnapshotPath = QStringLiteral("/api/v1/snapshots/save");
constexpr int kPanelMin = 210, kPanelMax = 250;        // S4-06 폭(캔버스 flex 230 · 210~250)
constexpr int kEventMin = 260, kEventMax = 310;        // S4-14 폭(캔버스 flex 290 · 260~310)
constexpr int kRailWidth = 38;                         // S4-14 접힌 레일
constexpr int kTimeInputWidth = 160;                   // S4-03 직접 입력 칸
constexpr int kToggleWidth = 40;                       // S4-08 재생/정지(주 버튼)
constexpr int kThumbW = 104, kThumbH = 58;             // S4-14 카드 썸네일
constexpr int kChipHeight = 22;                        // 칩(배지 · 필터)
constexpr double kStaleOpacity = 0.45;                 // 오류 때 흐리게 남기는 직전 값(디자인 시스템 '비활성 45%')
// 서버 전환 중 타일 안내 — 글꼴 글리프(⟳) 대신 아이콘(res/icons arrows-clockwise) + 글(디자인 시스템 7절)
const QString kSwitchingNote = QStringLiteral("서버 전환 중 · 정지 화면");
const QString kSwitchingIcon = QStringLiteral("arrows-clockwise");

// 카메라 트리 항목 역할
constexpr int kRoleId = Qt::UserRole;            // 카메라 id(폴더는 빈 값)
constexpr int kRolePlaying = Qt::UserRole + 1;   // 지금 재생 중(파란 점 · sel 바탕)
constexpr int kRoleFolder = Qt::UserRole + 2;
constexpr int kRoleDepth = Qt::UserRole + 3;
constexpr int kRoleKey = Qt::UserRole + 4;       // 폴더 key(접기)
constexpr int kRoleNoPerm = Qt::UserRole + 5;    // PLAYBACK 없음(회색 · 끌 수 없음)
constexpr int kRoleExpanded = Qt::UserRole + 6;
// 이벤트 카드 항목 역할(UserRole = 시각 · +1 = 카메라)
constexpr int kRoleEventId = Qt::UserRole + 2;

QString speedId(double speed) {
  return speed < 0 ? QStringLiteral("r%1").arg(-speed) : QString::number(speed, 'g', 3);
}

QString encode(const QString& s) { return QString::fromLatin1(QUrl::toPercentEncoding(s)); }

QColor tc(QStringView token) { return ui::ThemeManager::instance().color(token); }

QFrame* vline(QWidget* parent) {
  auto* line = new QFrame(parent);
  line->setObjectName(QStringLiteral("toolbarSeparator"));
  line->setFixedSize(1, m::kControlSmall - m::kSpaceXs);
  ui::kit::setThemedStyle(line, QStringLiteral("background:{{ln2}};"));
  return line;
}

// 작은(24) 보조 버튼 — 분할 · 배속 · 동기 · 이동 · 상태 칩 등. 켜짐 = acb 바탕 · ac 테두리 · act 600(페이지 QSS).
QPushButton* smallButton(const QString& id, const QString& text, const QString& tip, QWidget* parent,
                         bool checkable = false) {
  auto* b = ui::kit::secondaryButton(text, parent);
  ui::kit::setButtonSmall(b);
  b->setObjectName(id);
  b->setToolTip(tip);
  b->setAccessibleName(tip);
  b->setCheckable(checkable);
  b->setFont(ui::uiFont(m::kTextSm));
  return b;
}

// 아이콘만 있는 고스트 버튼(28×28 · 아이콘 16)
QToolButton* glyphButton(const QString& id, const QString& name, const QKeySequence& key, QWidget* parent) {
  auto* b = new QToolButton(parent);
  b->setObjectName(id);
  b->setAccessibleName(name);
  b->setToolTip(ui::kit::tooltipWithKey(name, key));
  b->setAutoRaise(true);
  b->setFixedSize(m::kControl, m::kControl);
  b->setIconSize(QSize(m::kIcon, m::kIcon));
  return b;
}

// 구역 머리(제목 + ? — 캔버스 .ph: 아래 ln 선 · 안쪽 10/12)
QWidget* panelHead(ui::kit::SectionHeader* header, QWidget* parent, const QString& id, QWidget* trailing = nullptr) {
  auto* w = new QWidget(parent);
  w->setObjectName(id);
  w->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(w, QStringLiteral("#%1{border-bottom:1px solid {{ln}};}").arg(id));
  auto* row = new QHBoxLayout(w);
  row->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg - (trailing ? m::kSpaceXs : 0), m::kSpaceMd);
  row->setSpacing(m::kSpaceXs);
  header->setParent(w);
  row->addWidget(header, 1);
  if (trailing) row->addWidget(trailing);
  return w;
}

// 카메라 트리 — 끌면 카메라 MIME(라이브 그리드와 같은 형식). 폴더 · 권한 없는 카메라는 끌 수 없다(항목 깃발).
class CameraList : public QListWidget {
 public:
  using QListWidget::QListWidget;

 protected:
  QStringList mimeTypes() const override { return {QString::fromLatin1(layout::kCameraMimeType)}; }
  QMimeData* mimeData(const QList<QListWidgetItem*>& items) const override {
    QStringList ids;
    for (const QListWidgetItem* it : items)
      if (!it->data(kRoleFolder).toBool() && !it->data(kRoleNoPerm).toBool()) ids << it->data(kRoleId).toString();
    return ids.isEmpty() ? nullptr : layout::makeCameraMime(ids);
  }
};

// 트리 행 그리기 — 캔버스: 들여쓰기 12 + 깊이 × 16, 폴더 = 접기 화살표 + 이름, 카메라 = 7px 점(ok · 재생 중 ac · 권한 없음 tx4)
// + 이름, 재생 중 행은 sel 바탕.
class TreeDelegate : public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::QStyledItemDelegate;

  QSize sizeHint(const QStyleOptionViewItem& opt, const QModelIndex& idx) const override {
    return QSize(QStyledItemDelegate::sizeHint(opt, idx).width(), m::kTreeRow);
  }

  void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override {
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    const QRect r = opt.rect;
    const bool folder = idx.data(kRoleFolder).toBool();
    const bool playing = idx.data(kRolePlaying).toBool();
    const bool noperm = idx.data(kRoleNoPerm).toBool();
    if (playing || (opt.state & QStyle::State_Selected)) p->fillRect(r, tc(u"sel"));
    else if (opt.state & QStyle::State_MouseOver) p->fillRect(r, tc(u"rs"));
    if (opt.state & QStyle::State_HasFocus) {
      p->setPen(tc(u"ac"));
      p->drawRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5));
    }
    int x = r.left() + m::kSpaceLg + idx.data(kRoleDepth).toInt() * m::kSpaceXl;
    const int cy = r.center().y();
    if (folder) {
      QPixmap caret = ui::iconPixmap(QStringLiteral("caret-down"), m::kIconXs, tc(u"tx3"), p->device()->devicePixelRatioF());
      if (!idx.data(kRoleExpanded).toBool()) caret = caret.transformed(QTransform().rotate(-90), Qt::SmoothTransformation);
      caret.setDevicePixelRatio(p->device()->devicePixelRatioF());
      p->drawPixmap(QPointF(x, cy - m::kIconXs / 2.0), caret);
      x += m::kIconXs + m::kSpaceXs;
    } else {
      p->setPen(Qt::NoPen);
      p->setBrush(noperm ? tc(u"tx4") : playing ? tc(u"ac") : tc(u"ok"));
      p->drawEllipse(QPointF(x + 3.5, cy), 3.5, 3.5);
      x += 7 + m::kSpaceSm;
    }
    p->setFont(ui::uiFont(m::kTextBody, folder ? QFont::Medium : QFont::Normal));
    p->setPen(noperm ? tc(u"txd") : tc(u"tx"));
    const QRect text(x, r.top(), r.right() - x - m::kSpaceLg, r.height());
    p->drawText(text, Qt::AlignVCenter | Qt::AlignLeft,
                p->fontMetrics().elidedText(idx.data(Qt::DisplayRole).toString(), Qt::ElideRight, text.width()));
    p->restore();
  }
};

// 범례 견본(14×9 · 없음은 4) — 타임라인 막대와 같은 무늬(paintSpanFill)
QLabel* swatch(const QString& kind, QWidget* parent) {
  auto* sw = new QLabel(parent);
  sw->setObjectName(QStringLiteral("S4-11-swatch-") + kind);
  auto paint = [sw, kind] {
    const qreal dpr = sw->devicePixelRatioF();
    QPixmap pm(QSize(14, 9) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    if (kind == QLatin1String("none")) {
      p.fillRect(QRectF(0, 2.5, 14, 4), tc(u"rs"));
    } else {
      for (SpanKind k : {SpanKind::Continuous, SpanKind::Event, SpanKind::Fail, SpanKind::Schedule, SpanKind::Denied,
                         SpanKind::Elsewhere})
        if (spanKindId(k) == kind) paintSpanFill(p, k, QRectF(0, 0, 14, 9));
    }
    p.end();
    sw->setPixmap(pm);
  };
  paint();
  QObject::connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, sw, paint);
  return sw;
}

QString sevToken(const QString& severity) {
  const int r = timeline::severityRank(severity);
  return r >= 3 ? QStringLiteral("rect") : r == 2 ? QStringLiteral("evt") : QStringLiteral("ac");
}

Glyph sevGlyph(const QString& severity) {
  const int r = timeline::severityRank(severity);
  return r >= 3 ? Glyph::SevCritical : r == 2 ? Glyph::SevWarning : Glyph::SevInfo;
}

// S4-14 카드 — 썸네일(스냅샷 자리) · 심각도 기호 + 유형 · 시각 · 카메라. 누르기 · 두 번 누르기는 목록이 받는다.
QWidget* eventCard(const timeline::Flag& f, const QString& time, const QString& camera, int index) {
  auto* card = new QFrame;
  card->setObjectName(QStringLiteral("S4-14-card-%1").arg(index));
  card->setAttribute(Qt::WA_TransparentForMouseEvents);
  card->setProperty("selected", false);
  ui::kit::setThemedStyle(card, QStringLiteral("QFrame#S4-14-card-%1{background:{{pn}};border:1px solid {{ln}};border-radius:{{r-md}};}"
                                               "QFrame#S4-14-card-%1[selected=\"true\"]{background:{{sel}};border-color:{{ac}};}")
                                    .arg(index));
  auto* row = new QHBoxLayout(card);
  row->setContentsMargins(m::kSpaceSm, m::kSpaceSm, m::kSpaceSm, m::kSpaceSm);
  row->setSpacing(m::kSpaceMd + 2);
  auto* thumb = new QLabel(card);
  thumb->setObjectName(QStringLiteral("S4-14-thumb"));
  thumb->setFixedSize(kThumbW, kThumbH);
  {
    QPixmap pm(QSize(kThumbW, kThumbH) * 2);
    pm.setDevicePixelRatio(2);
    pm.fill(ui::videoColor(u"vbg"));
    QPainter p(&pm);
    p.drawPixmap(QPointF((kThumbW - m::kIcon) / 2.0, (kThumbH - m::kIcon) / 2.0),
                 glyphPixmap(Glyph::Camera, m::kIcon, ui::videoColor(u"vtx3"), 2));
    p.end();
    thumb->setPixmap(pm);
  }
  row->addWidget(thumb);
  auto* col = new QVBoxLayout;
  col->setSpacing(m::kSpace2xs);
  auto* typeRow = new QHBoxLayout;
  typeRow->setSpacing(m::kSpaceXs);
  auto* sev = new QLabel(card);
  // 기호 면 색 = 의미 색(rec · ev · ac), 글자 = 짝 글자 색(rect · evt · ac) — 디자인 시스템 3절
  const int rank = timeline::severityRank(f.severity);
  sev->setPixmap(glyphPixmap(sevGlyph(f.severity), m::kIconXs, tc(rank >= 3 ? u"rec" : rank == 2 ? u"ev" : u"ac"), 2));
  sev->setAccessibleName(timeline::severitySymbol(f.severity));
  auto* type = new QLabel(eventTypeLabel(f.type), card);
  type->setObjectName(QStringLiteral("S4-14-type"));
  type->setFont(ui::uiFont(m::kTextXs, QFont::DemiBold));
  ui::kit::setThemedStyle(type, QStringLiteral("color:{{%1}};").arg(sevToken(f.severity)));
  typeRow->addWidget(sev);
  typeRow->addWidget(type, 1);
  col->addLayout(typeRow);
  auto* at = new QLabel(time, card);
  at->setObjectName(QStringLiteral("S4-14-time"));
  QFont mono = ui::monoFont(m::kTextXs);
  ui::setTabularNumbers(mono);
  at->setFont(mono);
  ui::kit::setThemedStyle(at, QStringLiteral("color:{{tx}};"));
  col->addWidget(at);
  auto* cam = new QLabel(camera, card);
  cam->setObjectName(QStringLiteral("S4-14-camera"));
  cam->setFont(ui::uiFont(m::kTextXs));
  ui::kit::setThemedStyle(cam, QStringLiteral("color:{{tx3}};"));
  col->addWidget(cam);
  col->addStretch(1);
  row->addLayout(col, 1);
  return card;
}

}  // namespace

PlaybackPage::PlaybackPage(Deps deps, QWidget* parent)
    : QWidget(parent), deps_(std::move(deps)), engine_(new PlaybackEngine(deps_.endpoint, this)),
      nam_(new QNetworkAccessManager(this)) {
  setObjectName(QStringLiteral("S4"));
  engine_->setPlan(deps_.plan);
  day_ = dayOf(now(), deps_.zone);
  // 화면 공통 모양 — 켜짐 단추 · 칩 · 세그먼트 · 축척 단추(색 · 크기는 토큰 이름만)
  ui::kit::setThemedStyle(
      this, QStringLiteral(
                "#S4 QPushButton:checked{background:{{acb}};border-color:{{ac}};color:{{act}};font-weight:600;}"
                "#S4 QPushButton[chip=\"true\"]{border-radius:{{r-xl}};padding:0 {{p-btn-sm}};min-height:0;"
                "font-size:{{t-xs}};color:{{tx2}};background:transparent;}"
                "#S4 QPushButton[chip=\"true\"]:checked{background:{{acb}};border-color:{{ac}};color:{{act}};font-weight:400;}"
                "#S4 QPushButton[transport=\"true\"]{padding:0;}"
                "#S4 QPushButton[link=\"true\"]{border:none;background:transparent;color:{{ac}};padding:0;min-height:0;"
                "text-decoration:underline;font-size:{{t-xs}};}"
                "#S4-06-mode{background:{{bg}};border:1px solid {{ln2}};border-radius:{{r-md}};}"
                "#S4-06-mode QToolButton{color:{{tx3}};border-radius:{{r-sm}};min-height:0;padding:0 12px;}"
                "#S4-06-mode QToolButton:checked{background:{{acb}};color:{{act}};font-weight:600;}"
                "#S4 QToolButton[scale=\"true\"]{background:{{pn}};color:{{tx}};border:1px solid {{ln2}};border-radius:{{r-md}};"
                "padding:0 {{p-btn-sm}};min-height:{{h-ctl-sm}};font-size:{{t-sm}};}"
                "#S4 QToolButton[scale=\"true\"]:hover{background:{{rs}};}"
                "#S4 QToolButton[scale=\"true\"]:checked{background:{{acb}};border-color:{{ac}};color:{{act}};font-weight:600;}"
                "#S4-06-list, #S4-14-list{background:transparent;border:none;}"));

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

  // 타임라인 위에 '불러오는 중' · '녹화 없음' 을 겹쳐 놓는다 — 캔버스처럼 레인 칸(왼쪽 150 · 오른쪽 10 · 눈금 줄 24 아래 ·
  // 바닥 6 위)의 가운데. 격자 3×3 의 가운데 칸에 놓고 타임라인은 아홉 칸 전체에 깐다.
  auto* tl_host = new QWidget(bottom);
  auto* tl_grid = new QGridLayout(tl_host);
  tl_grid->setContentsMargins(0, 0, 0, 0);
  tl_grid->setSpacing(0);
  tl_grid->setColumnMinimumWidth(0, PlaybackTimeline::kLabelWidth);
  tl_grid->setColumnMinimumWidth(2, PlaybackTimeline::laneRightPad());
  tl_grid->setColumnStretch(1, 1);
  tl_grid->setRowMinimumHeight(0, PlaybackTimeline::kRulerHeight);
  tl_grid->setRowMinimumHeight(2, PlaybackTimeline::kBottomPad);
  tl_grid->setRowStretch(1, 1);
  timeline_ = new PlaybackTimeline(tl_host);
  timeline_->setTimeZone(deps_.zone);
  tl_grid->addWidget(timeline_, 0, 0, 3, 3, Qt::AlignTop);
  bcol->addWidget(buildTransport());
  timeline_note_ = new QWidget(tl_host);
  timeline_note_->setObjectName(QStringLiteral("S4-11-note"));
  timeline_note_->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(timeline_note_, QStringLiteral("#S4-11-note{background:{{pn}};border:1px solid {{ln2}};"
                                                         "border-radius:{{r-xl}};}"));
  auto* nl = new QHBoxLayout(timeline_note_);
  nl->setContentsMargins(m::kSpaceMd + 2, m::kSpace2xs, m::kSpaceMd + 2, m::kSpace2xs);
  nl->setSpacing(m::kSpaceMd);
  timeline_note_text_ = new QLabel(timeline_note_);
  timeline_note_text_->setObjectName(QStringLiteral("S4-11-note-text"));
  timeline_note_text_->setWordWrap(false);  // 캔버스 칩은 한 줄
  timeline_note_text_->setFont(ui::uiFont(m::kTextXs));
  ui::kit::setThemedStyle(timeline_note_text_, QStringLiteral("color:{{tx2}};background:transparent;"));
  timeline_retry_ = smallButton(QStringLiteral("S4-11-retry"), QStringLiteral("다시 시도"), QStringLiteral("타임라인 다시 불러오기"),
                                timeline_note_);
  timeline_retry_->hide();
  connect(timeline_retry_, &QPushButton::clicked, this, [this] { loadDay(); });
  nl->addWidget(timeline_note_text_);
  nl->addWidget(timeline_retry_);
  tl_grid->addWidget(timeline_note_, 1, 1, Qt::AlignCenter);
  norec_ = new QWidget(tl_host);
  norec_->setObjectName(QStringLiteral("S4-11-norec"));
  norec_->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(norec_, QStringLiteral("#S4-11-norec{background:{{pn}};border:1px solid {{ln3}};border-radius:{{r-lg}};}"));
  auto* nrow = new QHBoxLayout(norec_);
  nrow->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  nrow->setSpacing(m::kSpaceMd + 2);
  norec_title_ = new QLabel(norec_);
  norec_title_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  norec_prev_ = smallButton(QStringLiteral("S4-11-prevDay"), QString(), QStringLiteral("전날"), norec_);
  norec_next_ = smallButton(QStringLiteral("S4-11-nextDay"), QString(), QStringLiteral("다음 날"), norec_);
  nrow->addWidget(norec_title_);
  nrow->addWidget(norec_prev_);
  nrow->addWidget(norec_next_);
  tl_grid->addWidget(norec_, 1, 1, Qt::AlignCenter);
  norec_->hide();
  connect(norec_prev_, &QPushButton::clicked, this, [this] { setDay(day_.addDays(-1)); });
  connect(norec_next_, &QPushButton::clicked, this, [this] { setDay(day_.addDays(1)); });
  bcol->addWidget(tl_host);
  bcol->addWidget(buildLegend());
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

  connect(timeline_, &PlaybackTimeline::seekRequested, this, &PlaybackPage::seekTo);
  connect(timeline_, &PlaybackTimeline::flagActivated, this,
          [this](const timeline::Flag& f) { seekTo(f.at_us - kEventLeadUs); });
  connect(timeline_, &PlaybackTimeline::rangeSelected, this, &PlaybackPage::showRangeMenu);
  connect(timeline_, &PlaybackTimeline::scaleChanged, this, [this] {
    syncScaleButtons();
    refreshEventPanel();
  });

  // S · Z · Ctrl+Z — 키맵(ActionRegistry)에 재생 동작이 없어 이 화면 안 단축키로 둔다(install.cpp: 키맵에 생기면 이것은 끈다)
  for (const auto& [id, key] : {std::pair{"S4-key-snapshot", "S"}, std::pair{"S4-key-zoom", "Z"}, std::pair{"S4-key-undo", "Ctrl+Z"}}) {
    auto* sc = new QShortcut(QKeySequence(QString::fromLatin1(key)), this);
    sc->setObjectName(QString::fromLatin1(id));
    sc->setContext(Qt::WidgetWithChildrenShortcut);
    if (QLatin1String(id) == QLatin1String("S4-key-snapshot")) connect(sc, &QShortcut::activated, this, &PlaybackPage::takeSnapshot);
    else if (QLatin1String(id) == QLatin1String("S4-key-zoom")) connect(sc, &QShortcut::activated, this, &PlaybackPage::cycleZoom);
    else connect(sc, &QShortcut::activated, this, [this] {
      if (!undoLayout()) emit notice(QStringLiteral("되돌릴 레이아웃 변경이 없습니다"));
    });
  }

  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] {
    refreshIcons();
    refreshTransport();
    refreshTime();
    refreshEventPanel();
    camera_list_->viewport()->update();
  });

  setSplit(2);
  syncScaleButtons();
  refreshIcons();
  refreshDateLabel();
  refreshTime();
  refreshTransport();
  refreshPermissions();
  refreshSegmentInfo();
  loadDay();
}

qint64 PlaybackPage::now() const {
  return deps_.now ? deps_.now() : QDateTime::currentMSecsSinceEpoch() * 1000;
}

QString PlaybackPage::cameraName(const QString& id) const {
  const QString n = names_.value(id);
  return n.isEmpty() ? id : n;
}

bool PlaybackPage::cameraAllows(const QString& id, uint32_t bit) const {
  auto it = perms_.find(id);
  return it == perms_.end() || (it.value() & bit) != 0;
}

QString PlaybackPage::targetCamera() const {
  const int t = engine_->target();
  return t >= 0 && t < engine_->tileCount() ? engine_->status(t).camera : QString();
}

PlaybackTile* PlaybackPage::tile(int index) const { return index >= 0 && index < tiles_.size() ? tiles_[index] : nullptr; }

QWidget* PlaybackPage::buildToolbar() {
  auto* bar = new ui::kit::Toolbar(this);
  split_group_ = new QButtonGroup(this);
  for (int n = 1; n <= kMaxSplit; ++n) {
    const QString label = n == 1 ? QStringLiteral("1") : QStringLiteral("%1×%1").arg(n);
    auto* b = smallButton(QStringLiteral("S4-01-%1").arg(n), label, n == 1 ? QStringLiteral("1분할") : label + QStringLiteral(" 분할"),
                          bar, true);
    split_group_->addButton(b, n);
    bar->addWidget(b);
  }
  connect(split_group_, &QButtonGroup::idClicked, this, &PlaybackPage::setSplit);
  bar->addSeparator();

  date_btn_ = ui::kit::secondaryButton(QString(), bar);
  date_btn_->setObjectName(QStringLiteral("S4-02"));
  date_btn_->setIconSize(QSize(m::kIcon - 2, m::kIcon - 2));
  date_btn_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("날짜"), QKeySequence(QStringLiteral("Ctrl+D"))));
  connect(date_btn_, &QPushButton::clicked, this, &PlaybackPage::showCalendar);
  bar->addWidget(date_btn_);

  // 지금 시각 — 고정폭 큰 글자 + ms 는 작게 tx3(캔버스 S4-03). 누르면 직접 입력 칸 열기 · 닫기.
  time_btn_ = ui::kit::ghostButton(QString(), bar);
  time_btn_->setObjectName(QStringLiteral("S4-03"));
  time_btn_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("시각 직접 입력"), QKeySequence(QStringLiteral("Ctrl+G"))));
  auto* tl = new QHBoxLayout(time_btn_);
  tl->setContentsMargins(m::kSpaceSm, 0, m::kSpaceSm, 0);
  time_label_ = new QLabel(time_btn_);
  time_label_->setObjectName(QStringLiteral("S4-03-text"));
  time_label_->setTextFormat(Qt::RichText);
  time_label_->setAttribute(Qt::WA_TransparentForMouseEvents);
  QFont mono = ui::monoFont(m::kTextLg, QFont::Medium);
  ui::setTabularNumbers(mono);
  time_label_->setFont(mono);
  tl->addWidget(time_label_);
  connect(time_btn_, &QPushButton::clicked, this, &PlaybackPage::showGoto);
  bar->addWidget(time_btn_);

  goto_edit_ = new QLineEdit(bar);
  goto_edit_->setObjectName(QStringLiteral("S4-03-input"));
  goto_edit_->setPlaceholderText(QStringLiteral("어제 14:30 · -15m"));
  goto_edit_->setAccessibleName(QStringLiteral("이동할 시각"));
  goto_edit_->setFixedWidth(kTimeInputWidth);
  goto_edit_->hide();
  goto_btn_ = ui::kit::primaryButton(QStringLiteral("이동"), bar);
  ui::kit::setButtonSmall(goto_btn_);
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
  mode_badge_->setFixedHeight(kChipHeight);
  bar->addWidget(mode_badge_);
  bar->addStretch();

  // 저장 실패(공통 규칙): 원인 + [다시 시도] · [버리기]. 오류는 토스트로 내지 않고 여기와 단추 표시로 남긴다.
  save_fail_ = new QWidget(bar);
  save_fail_->setObjectName(QStringLiteral("S4-05-savefail"));
  save_fail_->setAttribute(Qt::WA_StyledBackground);
  save_fail_->setProperty("screenState", QStringLiteral("save_failed"));
  ui::kit::setThemedStyle(save_fail_, QStringLiteral("#S4-05-savefail{background:{{bb}};border:1px solid {{bl}};border-radius:{{r-md}};}"));
  auto* sf = new QHBoxLayout(save_fail_);
  sf->setContentsMargins(m::kSpaceSm, m::kSpace2xs, m::kSpace2xs, m::kSpace2xs);
  sf->setSpacing(m::kSpaceSm);
  auto* sfIcon = new QLabel(save_fail_);
  sfIcon->setObjectName(QStringLiteral("S4-05-savefail-icon"));
  auto paintSfIcon = [sfIcon] {
    sfIcon->setPixmap(ui::iconPixmap(QStringLiteral("warning"), m::kIconXs, tc(u"rect"), sfIcon->devicePixelRatioF()));
  };
  paintSfIcon();
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, sfIcon, paintSfIcon);
  save_fail_text_ = new QLabel(save_fail_);
  save_fail_text_->setObjectName(QStringLiteral("S4-05-savefail-text"));
  save_fail_text_->setFont(ui::uiFont(m::kTextSm));
  ui::kit::setThemedStyle(save_fail_text_, QStringLiteral("color:{{tx}};background:transparent;"));
  auto* sfRetry = smallButton(QStringLiteral("S4-05-savefail-retry"), QStringLiteral("다시 시도"),
                              QStringLiteral("같은 내용으로 다시 저장"), save_fail_);
  auto* sfDiscard = smallButton(QStringLiteral("S4-05-savefail-discard"), QStringLiteral("버리기"),
                                QStringLiteral("저장하지 않고 버리기"), save_fail_);
  connect(sfRetry, &QPushButton::clicked, this, &PlaybackPage::retrySave);
  connect(sfDiscard, &QPushButton::clicked, this, &PlaybackPage::discardSave);
  sf->addWidget(sfIcon);
  sf->addWidget(save_fail_text_);
  sf->addWidget(sfRetry);
  sf->addWidget(sfDiscard);
  save_fail_->hide();
  bar->addWidget(save_fail_);

  sync_btn_ = smallButton(QStringLiteral("S4-05-sync"), QStringLiteral("동기"),
                          QStringLiteral("동기 재생 — 켜면 모든 타일이 같은 시각, 끄면 고른 타일만 제어"), bar, true);
  sync_btn_->setChecked(true);
  connect(sync_btn_, &QPushButton::toggled, this, [this](bool on) { engine_->setSync(on); });
  bar->addWidget(sync_btn_);

  zoom_btn_ = glyphButton(QStringLiteral("S4-05-zoom"), QStringLiteral("디지털 줌"), QKeySequence(QStringLiteral("Z")), bar);
  connect(zoom_btn_, &QToolButton::clicked, this, &PlaybackPage::cycleZoom);
  bar->addWidget(zoom_btn_);
  snapshot_btn_ = glyphButton(QStringLiteral("S4-05-snapshot"), QStringLiteral("스냅샷"), QKeySequence(QStringLiteral("S")), bar);
  connect(snapshot_btn_, &QToolButton::clicked, this, &PlaybackPage::takeSnapshot);
  bar->addWidget(snapshot_btn_);
  bookmark_btn_ = glyphButton(QStringLiteral("S4-05-bookmark"), QStringLiteral("북마크"), QKeySequence(QStringLiteral("B")), bar);
  connect(bookmark_btn_, &QToolButton::clicked, this, &PlaybackPage::bookmarkHere);
  bar->addWidget(bookmark_btn_);

  export_btn_ = ui::kit::primaryButton(QStringLiteral("내보내기"), bar);
  export_btn_->setObjectName(QStringLiteral("S4-05-export"));
  export_btn_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("내보내기"), QKeySequence(QStringLiteral("X"))));
  connect(export_btn_, &QPushButton::clicked, this, &PlaybackPage::exportSelection);
  bar->addWidget(export_btn_);
  return bar;
}

QWidget* PlaybackPage::buildCameraPanel() {
  auto* panel = new QWidget(this);
  panel->setObjectName(QStringLiteral("S4-06"));
  panel->setAttribute(Qt::WA_StyledBackground);
  panel->setMinimumWidth(kPanelMin);
  panel->setMaximumWidth(kPanelMax);
  ui::kit::setThemedStyle(panel, QStringLiteral("#S4-06{background:{{pn}};border-right:1px solid {{ln}};}"));
  auto* col = new QVBoxLayout(panel);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  auto* head = new ui::kit::SectionHeader(QStringLiteral("카메라"), ui::kit::SectionHeader::Level::Panel);
  head->setHelp(QStringLiteral("재생할 카메라 놓기"),
                QStringLiteral("카메라를 그리드로 끌어다 놓으면 고른 날짜의 0시~24시 타임라인이 열립니다."),
                QStringLiteral("파란 점 = 지금 재생 중인 카메라. 회색 = 재생 권한이 없는 카메라(끌 수 없음). 두 번 누르거나 "
                               "검색 칸에서 Enter 로도 놓습니다. 재생 중 녹화가 없는 구간을 만나면 타일에 '이 시각 녹화 없음 · "
                               "다음 녹화 시각' 이 뜨고 자동으로 이어 재생합니다."));
  col->addWidget(panelHead(head, panel, QStringLiteral("S4-06-head")));

  // 지역 · 그룹 · 전체(캔버스 .seg)
  auto* segWrap = new QWidget(panel);
  auto* segRow = new QHBoxLayout(segWrap);
  segRow->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceXs);
  auto* seg = new QWidget(segWrap);
  seg->setObjectName(QStringLiteral("S4-06-mode"));
  seg->setAttribute(Qt::WA_StyledBackground);
  auto* sl = new QHBoxLayout(seg);
  sl->setContentsMargins(m::kSpace2xs, m::kSpace2xs, m::kSpace2xs, m::kSpace2xs);
  sl->setSpacing(m::kSpace2xs);
  mode_group_ = new QButtonGroup(this);
  for (auto [mode, id, label] : {std::tuple{Mode::Region, "region", "지역"}, std::tuple{Mode::Group, "group", "그룹"},
                                 std::tuple{Mode::All, "all", "전체"}}) {
    auto* b = new QToolButton(seg);
    b->setObjectName(QStringLiteral("S4-06-mode-") + QLatin1String(id));
    b->setText(QString::fromUtf8(label));
    b->setCheckable(true);
    b->setFixedHeight(m::kControlSmall);
    b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    b->setFont(ui::uiFont(m::kTextSm));
    mode_group_->addButton(b, static_cast<int>(mode));
    sl->addWidget(b, 1);
  }
  connect(mode_group_, &QButtonGroup::idClicked, this, [this](int id) {
    tree_mode_chosen_ = true;
    setTreeMode(static_cast<Mode>(id));
  });
  segRow->addWidget(seg);
  col->addWidget(segWrap);

  auto* searchWrap = new QWidget(panel);
  auto* srow = new QHBoxLayout(searchWrap);
  srow->setContentsMargins(m::kSpaceLg, m::kSpaceXs, m::kSpaceLg, m::kSpaceXs);
  camera_search_ = new QLineEdit(searchWrap);
  camera_search_->setObjectName(QStringLiteral("S4-06-search"));
  camera_search_->setPlaceholderText(QStringLiteral("카메라 검색"));
  camera_search_->setAccessibleName(QStringLiteral("카메라 검색 — Enter 로 맨 위 카메라를 놓습니다"));
  camera_search_->setClearButtonEnabled(true);
  srow->addWidget(camera_search_);
  col->addWidget(searchWrap);

  camera_list_ = new CameraList(panel);
  camera_list_->setObjectName(QStringLiteral("S4-06-list"));
  camera_list_->setItemDelegate(new TreeDelegate(camera_list_));
  camera_list_->setMouseTracking(true);
  camera_list_->setDragEnabled(true);
  camera_list_->setDragDropMode(QAbstractItemView::DragOnly);
  camera_list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  camera_list_->setFrameShape(QFrame::NoFrame);
  camera_list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  col->addWidget(camera_list_, 1);
  connect(camera_search_, &QLineEdit::textChanged, this, [this] { rebuildTree(); });
  // 폴더 누르기 = 접기 · 펴기, 카메라 두 번 누르기 = 다음 빈 칸에 놓기
  connect(camera_list_, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) {
    if (!it->data(kRoleFolder).toBool()) return;
    const QString key = it->data(kRoleKey).toString();
    if (it->data(kRoleExpanded).toBool()) {
      collapsed_.insert(key);
      expanded_.erase(key);
    } else {
      collapsed_.erase(key);
      expanded_.insert(key);
    }
    rebuildTree();
  });
  connect(camera_list_, &QListWidget::itemActivated, this, [this](QListWidgetItem* it) {
    if (!it->data(kRoleFolder).toBool()) placeCamera(it->data(kRoleId).toString());
  });
  // 검색 칸에서 Enter = 맨 위에 보이는 (재생 권한 있는) 카메라를 놓는다(키보드만으로 놓기)
  connect(camera_search_, &QLineEdit::returnPressed, this, [this] {
    for (int i = 0; i < camera_list_->count(); ++i) {
      QListWidgetItem* it = camera_list_->item(i);
      if (!it->data(kRoleFolder).toBool() && !it->data(kRoleNoPerm).toBool()) return placeCamera(it->data(kRoleId).toString());
    }
  });
  rebuildTree();
  return panel;
}

void PlaybackPage::placeCamera(const QString& id) {
  if (id.isEmpty()) return;
  if (!cameraAllows(id, nvr::perm::PLAYBACK)) return emit notice(ui::kit::permissionTooltip(QStringLiteral("PLAYBACK")));
  const int n = static_cast<int>(engine_->cameras().size());
  dropOnTile(engine_->cameras().contains(id) ? engine_->cameras().indexOf(id) : n, {id});
}

QWidget* PlaybackPage::buildTransport() {
  auto* row = new QWidget(this);
  row->setObjectName(QStringLiteral("S4-08"));
  row->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(row, QStringLiteral("#S4-08{border-bottom:1px solid {{ln}};}"));
  // 캔버스: 한 줄 flex-wrap(gap 6 · 안쪽 8/10) — 전송 7 · │ · 배속 12 · ? · 늘이개 · 축척 9. 폭이 모자라면 뒤의 축척부터
  // 다음 줄 왼쪽으로 내려간다(1440 폭에서 24h 는 첫 줄 끝, 12h ~ 1m 은 둘째 줄).
  auto* box = new FlowRow(row, m::kSpaceSm, m::kSpaceSm);
  box->setContentsMargins(m::kSpaceMd + 2, m::kSpaceMd, m::kSpaceMd + 2, m::kSpaceMd);
  struct Def {
    const char* id;
    const char* tip;
    const char* key;
  };
  const Def defs[] = {{"eventPrev", "이전 이벤트", "PgUp"}, {"reverse", "역재생", "J"},  {"framePrev", "이전 프레임", ","},
                      {"toggle", "재생/정지", "Space"},     {"frameNext", "다음 프레임", "."}, {"forward", "재생", "L"},
                      {"eventNext", "다음 이벤트", "PgDown"}};
  for (const Def& d : defs) {
    const QString id = QStringLiteral("S4-08-") + QLatin1String(d.id);
    const QString tip = ui::kit::tooltipWithKey(QString::fromUtf8(d.tip), QKeySequence(QString::fromLatin1(d.key)));
    QPushButton* b = nullptr;
    if (QLatin1String(d.id) == QLatin1String("toggle")) {
      toggle_btn_ = ui::kit::primaryButton(QString(), row);
      toggle_btn_->setFixedSize(kToggleWidth, m::kControl);
      b = toggle_btn_;
    } else {
      b = ui::kit::secondaryButton(QString(), row);
      b->setFixedSize(m::kControl, m::kControl);
    }
    b->setProperty("transport", true);
    b->setIconSize(QSize(m::kIcon, m::kIcon));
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
  // 구분선(캔버스 margin 0 4px)
  auto* sep = new QWidget(row);
  auto* sepBox = new QHBoxLayout(sep);
  sepBox->setContentsMargins(m::kSpaceXs, 0, m::kSpaceXs, 0);
  sepBox->addWidget(vline(sep));
  box->addWidget(sep);

  auto* speeds = new QWidget(row);
  speeds->setObjectName(QStringLiteral("S4-09"));
  auto* sbox = new QHBoxLayout(speeds);
  sbox->setContentsMargins(0, 0, 0, 0);
  sbox->setSpacing(m::kSpaceSm);  // 캔버스 gap 6
  speed_group_ = new QButtonGroup(this);
  speed_group_->setExclusive(true);
  const QList<double>& steps = speedSteps();
  for (int i = 0; i < steps.size(); ++i) {
    auto* b = smallButton(QStringLiteral("S4-09-") + speedId(steps[i]), speedLabel(steps[i]),
                          QStringLiteral("배속 %1").arg(speedLabel(steps[i])), speeds, true);
    b->setMinimumWidth(b->sizeHint().width());
    speed_group_->addButton(b, i);
    sbox->addWidget(b);
  }
  connect(speed_group_, &QButtonGroup::idClicked, this, [this](int i) { setSpeed(speedSteps()[i]); });
  box->addWidget(speeds);
  box->addWidget(new ui::HelpButton(
      QStringLiteral("S4-09 배속"),
      QStringLiteral("6배속 이상은 I-frame 만 받아 빠르게 훑고(초당 최대 15장), 그 아래는 모든 프레임을 재생합니다."),
      QStringLiteral("J · K · L = 역재생 · 정지 · 재생(반복해 누르면 빨라짐), [ ] = 배속 내림 · 올림, , . = 프레임 단위 "
                     "이동. 역재생은 I-frame 을 거꾸로 보여 줍니다. 동기 재생을 끄면 고른 타일만 제어합니다."),
      row));
  box->addStretch();

  // S4-10 축척 9단계(24h 12h 6h 4h 1h 30m 10m 5m 1m) — 단추마다 줄바꿈 항목
  // 단추는 줄바꿈 항목이라 묶는 위젯이 없다 — 요소 ID S4-10 은 단추 묶음(QButtonGroup)이 갖는다
  scale_group_ = new QButtonGroup(this);
  scale_group_->setObjectName(QStringLiteral("S4-10"));
  scale_group_->setExclusive(true);
  for (const Scale s : allScales()) {
    auto* b = new QToolButton(row);
    b->setObjectName(QStringLiteral("S4-10-") + scaleName(s));
    b->setProperty("scale", true);
    b->setText(scaleName(s));
    b->setCheckable(true);
    b->setFixedHeight(m::kControlSmall);
    b->setToolTip(QStringLiteral("축척 %1 (+ − · 휠)").arg(scaleName(s)));
    b->setAccessibleName(QStringLiteral("축척 %1").arg(scaleName(s)));
    scale_group_->addButton(b, static_cast<int>(s));
    box->addWidget(b);
  }
  connect(scale_group_, &QButtonGroup::idClicked, this, [this](int id) {
    timeline_->setScale(static_cast<Scale>(id));
    syncScaleButtons();
    refreshEventPanel();
  });
  return row;
}

void PlaybackPage::syncScaleButtons() {
  if (QAbstractButton* b = scale_group_->button(static_cast<int>(timeline_->scale()))) b->setChecked(true);
}

QWidget* PlaybackPage::buildLegend() {
  auto* legend = new QWidget(this);
  legend->setObjectName(QStringLiteral("S4-11-legend"));
  // 캔버스 범례 줄은 flex-wrap(gap 12) — 폭이 모자라면 [길이 설정] 이 다음 줄로 내려간다
  auto* lrow = new FlowRow(legend, m::kSpaceLg, m::kSpaceXs);
  lrow->setContentsMargins(PlaybackTimeline::kLabelWidth, m::kSpace2xs, PlaybackTimeline::kRightPad, m::kSpaceMd);
  // 캔버스 범례 7종: 연속 · 이벤트 · ⚠ 장애 공백 · 스케줄 외 · 권한 밖 · 다른 노드 · 없음
  for (const auto& [kind, label] :
       {std::pair{"continuous", "연속"}, std::pair{"event", "이벤트"}, std::pair{"fail", "장애 공백"},
        std::pair{"schedule", "스케줄 외"}, std::pair{"denied", "권한 밖"}, std::pair{"elsewhere", "다른 노드"},
        std::pair{"none", "없음"}}) {
    auto* item = new QWidget(legend);
    item->setObjectName(QStringLiteral("S4-11-legend-") + QLatin1String(kind));
    auto* ib = new QHBoxLayout(item);
    ib->setContentsMargins(0, 0, 0, 0);
    ib->setSpacing(m::kSpaceXs);
    ib->addWidget(swatch(QString::fromLatin1(kind), item));
    if (QLatin1String(kind) == QLatin1String("fail")) {
      auto* warn = new QLabel(item);
      warn->setObjectName(QStringLiteral("S4-11-legend-warn"));
      auto paintWarn = [warn] {
        warn->setPixmap(ui::iconPixmap(QStringLiteral("warning"), m::kIconXs, tc(u"rect"), warn->devicePixelRatioF()));
      };
      paintWarn();
      connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, warn, paintWarn);
      ib->addWidget(warn);
    }
    auto* tx = new QLabel(QString::fromUtf8(label), item);
    tx->setFont(ui::uiFont(m::kTextXs));
    ui::kit::setThemedStyle(tx, QStringLiteral("color:{{tx3}};"));
    ib->addWidget(tx);
    lrow->addWidget(item);
  }
  lrow->addWidget(new ui::HelpButton(
      QStringLiteral("S4-11 레인 · 빈 구간"),
      QStringLiteral("막대는 녹화 구간, 깃발은 이벤트입니다(◆ 심각 · ▲ 주의 · ● 정보). 빈 구간은 원인마다 무늬가 다르고, "
                     "장애 공백만 ⚠ 와 함께 표시됩니다."),
      QStringLiteral("장애 공백 = 녹화해야 했는데 못 한 구간(연결 끊김 · 디스크 · 서버 전환), 막대에 올리면 원인. 스케줄 외 = "
                     "스케줄상 쉬는 구간. 권한 밖 = 내 역할의 재생 범위 밖, 영상을 요청하지 않음. 다른 노드 = 장애 조치 동안 "
                     "다른 노드가 녹화한 구간(1단계는 그 노드에 붙어야 재생). 없음 = 그 밖에 데이터가 없는 구간. 깃발에 올리면 "
                     "이벤트, 누르면 이벤트 5초 전으로 이동합니다. 레인 위를 끌어 구간을 고르면 내보내기 · 다운로드 · 북마크를 "
                     "고를 수 있습니다. 축척은 +/− 나 휠로도 바뀝니다."),
      legend));
  lrow->addStretch();
  // S4-13 세그먼트 정보 + 길이 설정(S10-05)
  segment_info_ = new QLabel(legend);
  segment_info_->setObjectName(QStringLiteral("S4-13"));
  segment_info_->setFont(ui::monoFont(m::kTextXs));
  ui::kit::setThemedStyle(segment_info_, QStringLiteral("color:{{tx3}};"));
  lrow->addWidget(segment_info_);
  auto* length = new QPushButton(QStringLiteral("길이 설정"), legend);
  length->setObjectName(QStringLiteral("S4-13-settings"));
  length->setProperty("link", true);
  length->setCursor(Qt::PointingHandCursor);
  length->setToolTip(QStringLiteral("카메라 설정 › 녹화 › 세그먼트 길이(S10-05)"));
  connect(length, &QPushButton::clicked, this, [this] {
    QString cam = targetCamera();
    if (cam.isEmpty() && !engine_->cameras().isEmpty()) cam = engine_->cameras().first();
    QVariantMap args{{QStringLiteral("page"), QStringLiteral("camera")}, {QStringLiteral("section"), QStringLiteral("recording")}};
    if (!cam.isEmpty()) args.insert(QStringLiteral("camera"), cam);
    emit intentRequested(QStringLiteral("settings.open"), args);
  });
  lrow->addWidget(length);
  return legend;
}

QWidget* PlaybackPage::buildEventPanel() {
  auto* holder = new QWidget(this);
  auto* hbox = new QHBoxLayout(holder);
  hbox->setContentsMargins(0, 0, 0, 0);
  hbox->setSpacing(0);

  event_panel_ = new QWidget(holder);
  event_panel_->setObjectName(QStringLiteral("S4-14"));
  event_panel_->setAttribute(Qt::WA_StyledBackground);
  event_panel_->setMinimumWidth(kEventMin);
  event_panel_->setMaximumWidth(kEventMax);
  ui::kit::setThemedStyle(event_panel_, QStringLiteral("#S4-14{background:{{pn}};border-left:1px solid {{ln}};}"));
  auto* col = new QVBoxLayout(event_panel_);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  auto* head = new ui::kit::SectionHeader(QStringLiteral("이벤트 스냅샷"), ui::kit::SectionHeader::Level::Panel);
  event_count_ = new QLabel(head);
  event_count_->setObjectName(QStringLiteral("S4-14-count"));
  event_count_->setFont(ui::uiFont(m::kTextSm));
  ui::kit::setThemedStyle(event_count_, QStringLiteral("color:{{tx3}};"));
  // 개수는 제목 바로 뒤(캔버스 .ph: 제목 · 개수 · 늘이개 · ? · ») — SectionHeader 의 addWidget 은 늘이개 뒤라 제목 다음 칸에 끼운다
  if (auto* box = qobject_cast<QHBoxLayout*>(head->layout())) {
    const int at = box->indexOf(head->findChild<QLabel*>(QStringLiteral("sectionTitle")));
    box->insertWidget(at >= 0 ? at + 1 : 1, event_count_);  // 사이 8(SectionHeader 간격 = 캔버스 .ph gap)
  } else {
    head->addWidget(event_count_);
  }
  head->setHelp(QStringLiteral("S4-14 이벤트 스냅샷"),
                QStringLiteral("누르면 그 시각(이벤트 5초 전)으로 이동하고, 두 번 누르면 해당 카메라만 크게 봅니다."),
                QStringLiteral("N 으로 패널을 접고 펼칩니다. '범위만' 을 켜면 지금 보이는 축척 안의 이벤트만 남깁니다. "
                               "심각도 = ◆ 심각 · ▲ 주의 · ● 정보."));
  event_close_ = glyphButton(QStringLiteral("S4-14-close"), QStringLiteral("패널 닫기"), QKeySequence(QStringLiteral("N")), event_panel_);
  col->addWidget(panelHead(head, event_panel_, QStringLiteral("S4-14-head"), event_close_));
  connect(event_close_, &QToolButton::clicked, this, &PlaybackPage::toggleEventPanel);

  // 필터 칩: 전체 · 모션 · 침입 · 라인 + 범위만
  auto* chipsWrap = new QWidget(event_panel_);
  chipsWrap->setObjectName(QStringLiteral("S4-14-filters"));
  chipsWrap->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(chipsWrap, QStringLiteral("#S4-14-filters{border-bottom:1px solid {{ln}};}"));
  auto* chips = new QHBoxLayout(chipsWrap);
  chips->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  chips->setSpacing(m::kSpaceSm);
  filter_group_ = new QButtonGroup(this);
  for (auto [f, id, label] : {std::tuple{EventFilter::All, "all", "전체"}, std::tuple{EventFilter::Motion, "motion", "모션"},
                              std::tuple{EventFilter::Intrusion, "intrusion", "침입"}, std::tuple{EventFilter::Line, "line", "라인"}}) {
    auto* b = new QPushButton(QString::fromUtf8(label), chipsWrap);
    b->setObjectName(QStringLiteral("S4-14-filter-") + QLatin1String(id));
    b->setProperty("chip", true);
    b->setCheckable(true);
    b->setFixedHeight(kChipHeight);
    b->setChecked(f == EventFilter::All);
    filter_group_->addButton(b, static_cast<int>(f));
    chips->addWidget(b);
  }
  connect(filter_group_, &QButtonGroup::idClicked, this, [this](int id) { setEventFilter(static_cast<EventFilter>(id)); });
  event_range_ = new QPushButton(QStringLiteral("범위만"), chipsWrap);
  event_range_->setObjectName(QStringLiteral("S4-14-range"));
  event_range_->setProperty("chip", true);
  event_range_->setCheckable(true);
  event_range_->setFixedHeight(kChipHeight);
  event_range_->setToolTip(QStringLiteral("지금 보이는 축척 안의 이벤트만"));
  connect(event_range_, &QPushButton::toggled, this, &PlaybackPage::refreshEventPanel);
  chips->addWidget(event_range_);
  chips->addStretch(1);
  col->addWidget(chipsWrap);

  event_list_ = new QListWidget(event_panel_);
  event_list_->setObjectName(QStringLiteral("S4-14-list"));
  event_list_->setFrameShape(QFrame::NoFrame);
  event_list_->setSpacing(m::kSpaceXs);
  event_list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  event_list_->setSelectionMode(QAbstractItemView::SingleSelection);
  // 카드 목록 안쪽 8/12(캔버스) — 목록 둘레에 여백을 둔다
  auto* listWrap = new QVBoxLayout;
  listWrap->setContentsMargins(m::kSpaceMd, m::kSpaceXs, m::kSpaceMd, m::kSpaceXs);
  listWrap->addWidget(event_list_);
  col->addLayout(listWrap, 1);
  event_empty_ = new QLabel(event_panel_);
  event_empty_->setObjectName(QStringLiteral("S4-14-empty"));
  event_empty_->setAlignment(Qt::AlignCenter);
  event_empty_->setWordWrap(true);
  event_empty_->setFont(ui::uiFont(m::kTextSm));
  ui::kit::setThemedStyle(event_empty_, QStringLiteral("color:{{tx3}};padding:24px 12px;"));
  col->addWidget(event_empty_, 1);
  // 누르기 · Enter = 이벤트 5초 전으로(고른 카드는 ac 테두리 · sel 바탕, 목록을 다시 그려도 남는다)
  auto seekCard = [this](QListWidgetItem* it) {
    selected_event_ = it->data(kRoleEventId).toString();
    seekTo(it->data(Qt::UserRole).toLongLong() - kEventLeadUs);
  };
  connect(event_list_, &QListWidget::itemClicked, this, seekCard);
  connect(event_list_, &QListWidget::itemActivated, this, seekCard);
  // 오류 뒤 직전 카드는 흐리게(공통 규칙 '오류')
  stale_effect_ = new QGraphicsOpacityEffect(event_list_);
  stale_effect_->setOpacity(kStaleOpacity);
  stale_effect_->setEnabled(false);
  event_list_->setGraphicsEffect(stale_effect_);
  connect(event_list_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* it) {
    const int i = static_cast<int>(engine_->cameras().indexOf(it->data(Qt::UserRole + 1).toString()));
    if (i >= 0 && maximized_ != i) toggleMaximize(i);
  });
  connect(event_list_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* cur, QListWidgetItem* prev) {
    if (cur) selected_event_ = cur->data(kRoleEventId).toString();
    for (QListWidgetItem* it : {prev, cur}) {
      if (!it) continue;
      if (QWidget* card = event_list_->itemWidget(it)) {
        card->setProperty("selected", it == cur);
        ui::kit::repolish(card);
      }
    }
  });

  event_rail_ = new QWidget(holder);
  event_rail_->setObjectName(QStringLiteral("S4-14-rail"));
  event_rail_->setAttribute(Qt::WA_StyledBackground);
  event_rail_->setFixedWidth(kRailWidth);
  ui::kit::setThemedStyle(event_rail_, QStringLiteral("#S4-14-rail{background:{{pn}};border-left:1px solid {{ln}};}"));
  auto* rcol = new QVBoxLayout(event_rail_);
  rcol->setContentsMargins(m::kSpaceXs, m::kSpaceMd, m::kSpaceXs, 0);
  event_open_ = glyphButton(QStringLiteral("S4-14-open"), QStringLiteral("이벤트 스냅샷 패널 열기"), QKeySequence(QStringLiteral("N")),
                            event_rail_);
  rcol->addWidget(event_open_);
  rcol->addStretch(1);
  connect(event_open_, &QToolButton::clicked, this, &PlaybackPage::toggleEventPanel);
  event_rail_->hide();

  hbox->addWidget(event_panel_);
  hbox->addWidget(event_rail_);
  return holder;
}

void PlaybackPage::refreshIcons() {
  const QColor ghost = tc(u"tx2"), text = tc(u"tx");
  date_btn_->setIcon(glyphIcon(Glyph::Calendar, text));
  zoom_btn_->setIcon(glyphIcon(Glyph::Zoom, ghost));
  snapshot_btn_->setIcon(glyphIcon(Glyph::Camera, ghost));
  bookmark_btn_->setIcon(glyphIcon(Glyph::Bookmark, ghost));
  event_close_->setIcon(glyphIcon(Glyph::PanelClose, ghost));
  event_open_->setIcon(glyphIcon(Glyph::PanelOpen, ghost));
  const std::pair<const char*, Glyph> tr[] = {{"eventPrev", Glyph::EventPrev}, {"reverse", Glyph::Reverse},
                                              {"framePrev", Glyph::FramePrev}, {"frameNext", Glyph::FrameNext},
                                              {"forward", Glyph::Play},        {"eventNext", Glyph::EventNext}};
  for (const auto& [id, g] : tr)
    if (QAbstractButton* b = transport_.value(QLatin1String(id))) b->setIcon(glyphIcon(g, text));
}

void PlaybackPage::refreshCameras() {
  if (!deps_.rest) return;
  const quint64 gen = ++cam_gen_;
  auto left = std::make_shared<int>(3);
  QPointer<PlaybackPage> self(this);
  auto done = [self, gen, left] {
    if (!self || gen != self->cam_gen_ || --*left > 0) return;
    // 지역 · 그룹이 서버에 없으면 그 모드 단추는 비활성 + 서버 준비 중(사용자가 고르기 전이면 있는 모드로)
    const bool hasRegions = self->regions_probe_ == Probe::Available;
    const bool hasGroups = self->groups_probe_ == Probe::Available;
    auto pend = [](QAbstractButton* b, bool ok, const QString& endpoint) {
      b->setEnabled(ok);
      b->setToolTip(ok ? QString() : QStringLiteral("서버 준비 중 — %1").arg(endpoint));
    };
    pend(self->mode_group_->button(static_cast<int>(Mode::Region)), hasRegions, QStringLiteral("GET /api/v1/regions"));
    pend(self->mode_group_->button(static_cast<int>(Mode::Group)), hasGroups, QStringLiteral("GET /api/v1/groups"));
    Mode mode = self->tree_mode_;
    if (!self->tree_mode_chosen_) mode = hasRegions ? Mode::Region : Mode::All;
    if ((mode == Mode::Region && !hasRegions) || (mode == Mode::Group && !hasGroups)) mode = Mode::All;
    self->tree_mode_ = mode;
    self->rebuildTree();
    self->setCameras(self->engine_->cameras());  // 이름 · 점 · 권한
    self->loadDay();
  };
  deps_.rest->get(QStringLiteral("/api/v1/cameras"), [self, gen, done](net::ApiResult r) {
    if (!self || gen != self->cam_gen_) return;
    if (r.ok && r.body.is_array()) {
      self->names_.clear();
      self->perms_.clear();
      self->camera_json_.clear();
      for (const json& c : r.body) {
        if (!c.is_object() || !c.contains("id") || !c["id"].is_string()) continue;
        const QString id = qs(c["id"].get<std::string>());
        self->names_[id] = c.contains("name") && c["name"].is_string() ? qs(c["name"].get<std::string>()) : QString();
        if (c.contains("effective_perms") && c["effective_perms"].is_number())
          self->perms_[id] = static_cast<uint32_t>(c["effective_perms"].get<int64_t>());
        self->camera_json_[id] = c;
      }
      self->cams_ = camera_tree::camerasFromJson(r.body);
      for (camera_tree::Camera& c : self->cams_) c.perms = self->perms_.value(c.id, nvr::perm::ALL);
    }
    done();
  });
  deps_.rest->get(QStringLiteral("/api/v1/regions"), [self, gen, done](net::ApiResult r) {
    if (!self || gen != self->cam_gen_) return;
    self->regions_probe_ = ui::kit::classifyProbe(r);
    self->regions_ = self->regions_probe_ == Probe::Available ? camera_tree::regionsFromJson(r.body)
                                                              : std::vector<camera_tree::Region>{};
    done();
  });
  deps_.rest->get(QStringLiteral("/api/v1/groups"), [self, gen, done](net::ApiResult r) {
    if (!self || gen != self->cam_gen_) return;
    self->groups_probe_ = ui::kit::classifyProbe(r);
    self->groups_ = self->groups_probe_ == Probe::Available ? camera_tree::groupsFromJson(r.body)
                                                            : std::vector<camera_tree::Group>{};
    done();
  });
}

void PlaybackPage::setTreeMode(Mode mode) {
  if (QAbstractButton* b = mode_group_->button(static_cast<int>(mode)); b && !b->isEnabled()) mode = Mode::All;
  tree_mode_ = mode;
  rebuildTree();
}

void PlaybackPage::rebuildTree() {
  if (QAbstractButton* b = mode_group_->button(static_cast<int>(tree_mode_))) b->setChecked(true);
  const std::map<QString, camera_tree::LiveState> states;
  camera_tree::BuildInput in;
  in.mode = tree_mode_;
  in.cameras = &cams_;
  in.regions = &regions_;
  in.groups = &groups_;
  in.states = &states;
  in.query = camera_search_->text().trimmed();
  in.collapsed = &collapsed_;
  const QStringList playing = engine_->cameras();
  std::vector<camera_tree::Row> rows = camera_tree::buildRows(in);
  // 재생 중인 카메라가 있으면 그 카메라가 없는 맨 위 폴더는 접어 둔다(캔버스: 별관동 · 외곽 ▸). 사용자가 편 폴더 · 검색 중은 그대로.
  if (!playing.isEmpty() && in.query.isEmpty()) {
    std::set<QString> folded = collapsed_;
    for (const camera_tree::Row& r : rows) {
      if (!r.folder || r.depth != 0 || expanded_.count(r.key)) continue;
      const bool any = std::any_of(r.cameras.begin(), r.cameras.end(), [&](const QString& c) { return playing.contains(c); });
      if (!any) folded.insert(r.key);
    }
    if (folded != collapsed_) {
      in.collapsed = &folded;
      rows = camera_tree::buildRows(in);
    }
  }
  camera_list_->clear();
  for (const camera_tree::Row& row : rows) {
    auto* it = new QListWidgetItem(row.label, camera_list_);
    it->setData(kRoleFolder, row.folder);
    it->setData(kRoleDepth, row.depth);
    it->setData(kRoleExpanded, row.expanded);
    if (row.folder) {
      it->setData(kRoleKey, row.key);
      it->setFlags(Qt::ItemIsEnabled);
      it->setToolTip(QStringLiteral("%1 · 카메라 %2대").arg(row.path.isEmpty() ? row.label : row.path).arg(row.count));
      continue;
    }
    const bool noperm = !cameraAllows(row.key, nvr::perm::PLAYBACK);
    it->setData(kRoleId, row.key);
    it->setData(kRolePlaying, playing.contains(row.key));
    it->setData(kRoleNoPerm, noperm);
    it->setFlags(noperm ? Qt::ItemIsEnabled | Qt::ItemIsSelectable
                        : Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
    it->setToolTip(noperm ? ui::kit::permissionTooltip(QStringLiteral("PLAYBACK"))
                          : (row.path.isEmpty() ? row.label : row.path + QStringLiteral(" › ") + row.label));
  }
}

void PlaybackPage::setCameras(const QStringList& cameras) {
  engine_->setCameras(cameras);
  const QStringList playing = engine_->cameras();
  for (int i = 0; i < camera_list_->count(); ++i) {
    QListWidgetItem* it = camera_list_->item(i);
    if (it->data(kRoleFolder).toBool()) continue;
    it->setData(kRolePlaying, playing.contains(it->data(kRoleId).toString()));
  }
  // 재생 중 카메라가 없는 폴더 접기는 트리를 다시 만든다 — 항목 신호(두 번 누르기) 안에서 항목을 지우지 않게 다음 차례에
  QMetaObject::invokeMethod(this, [this] { rebuildTree(); }, Qt::QueuedConnection);
  refreshTiles();
  refreshPermissions();
  refreshSegmentInfo();
}

void PlaybackPage::dropOnTile(int index, const QStringList& cameras) {
  const QStringList before = engine_->cameras();
  QStringList list = before;
  QStringList replaced;
  int at = std::clamp(index, 0, static_cast<int>(list.size()));
  for (const QString& c : cameras) {
    if (c.isEmpty() || !cameraAllows(c, nvr::perm::PLAYBACK)) continue;
    const auto existing = list.indexOf(c);
    if (existing >= 0) {
      // 이미 놓인 카메라 — 그 칸으로 옮긴다(자리 바꿈)
      if (at < list.size()) list.swapItemsAt(existing, at);
    } else if (at < list.size()) {
      replaced << list[at];
      list[at] = c;
    } else {
      list << c;
    }
    ++at;
  }
  while (list.size() > kMaxSplit * kMaxSplit) list.removeLast();
  if (list == before) return;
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
  // 채운 칸을 바꾼 것은 레이아웃 변경 — 확인 대신 10초 되돌리기(공통 규칙 '위험 동작')
  if (!replaced.isEmpty()) {
    QStringList names;
    for (const QString& r : replaced) names << cameraName(r);
    QPointer<PlaybackPage> self(this);
    undo_toast_ = ui::kit::Toast::post(deps_.overlay ? deps_.overlay : this,
                                       QStringLiteral("%1 칸을 바꿨습니다").arg(names.join(QStringLiteral(" · "))), [self, before] {
                                         if (!self) return;
                                         self->setCameras(before);
                                         self->loadDay();
                                         self->loadBookmarks();
                                       });
  }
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
    if (switching_) t->setBlockNote(kSwitchingNote, kSwitchingIcon);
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
    t->setDayNote(no_recording_ ? QStringLiteral("이 날 녹화 없음") : QString());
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
  refreshPermissions();
  refreshSegmentInfo();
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
  toggle_btn_->setIcon(glyphIcon(playing ? Glyph::Pause : Glyph::Play, tc(u"inv")));
  toggle_btn_->setAccessibleName(playing ? QStringLiteral("일시정지") : QStringLiteral("재생"));
  toggle_btn_->setProperty("playing", playing);
  const int i = static_cast<int>(speedSteps().indexOf(speed));
  if (QAbstractButton* b = speed_group_->button(i)) b->setChecked(true);
  mode_badge_->setText(modeBadge(speed));
  mode_badge_->setProperty("keyframeOnly", keyframeOnly(speed));
  ui::kit::setThemedStyle(mode_badge_, keyframeOnly(speed)
                                           ? QStringLiteral("color:{{evt}};border:1px solid {{wl}};border-radius:{{r-xl}};padding:0 9px;")
                                           : QStringLiteral("color:{{tx2}};border:1px solid {{ln2}};border-radius:{{r-xl}};padding:0 9px;"));
}

void PlaybackPage::refreshTime() {
  const qint64 pos = engine_->position();
  time_text_ = pos > 0 ? ui::kit::formatTime(pos, ui::kit::TimeFormat::TimeMillis, deps_.zone) : QStringLiteral("--:--:--.---");
  const int dot = time_text_.lastIndexOf(QLatin1Char('.'));
  time_label_->setText(QStringLiteral("<span style=\"color:%1\">%2</span><span style=\"color:%3;font-size:%4px;\">%5</span>")
                           .arg(tc(u"tx").name(), time_text_.left(dot), tc(u"tx3").name())
                           .arg(m::kTextBody)
                           .arg(time_text_.mid(dot)));
  time_btn_->setAccessibleName(QStringLiteral("지금 시각 %1 — 눌러 직접 입력").arg(time_text_));
  time_btn_->setProperty("timeText", time_text_);
  time_btn_->setMinimumWidth(time_label_->sizeHint().width() + 2 * m::kSpaceSm);
}

void PlaybackPage::refreshDateLabel() {
  static const char* kDows[] = {"월", "화", "수", "목", "금", "토", "일"};
  date_btn_->setText(QStringLiteral("%1 (%2)").arg(day_.toString(QStringLiteral("yyyy-MM-dd")),
                                                   QString::fromUtf8(kDows[day_.dayOfWeek() - 1])));
}

void PlaybackPage::refreshPermissions() {
  // 권한 없는 단추는 숨기지 않고 비활성 + 툴팁(공통 규칙 '권한'). 판정은 카메라별 effective_perms.
  const QStringList cams = engine_->cameras();
  bool canExport = cams.isEmpty();
  for (const QString& c : cams) canExport = canExport || cameraAllows(c, nvr::perm::EXPORT);
  export_btn_->setEnabled(canExport);
  export_btn_->setToolTip(canExport ? ui::kit::tooltipWithKey(QStringLiteral("내보내기"), QKeySequence(QStringLiteral("X")))
                                    : ui::kit::permissionTooltip(QStringLiteral("EXPORT")));
  const QString t = targetCamera();
  const bool canSnap = t.isEmpty() || cameraAllows(t, nvr::perm::EXPORT);
  snapshot_btn_->setEnabled(canSnap);
  if (snapshot_probe_ != Probe::ServerPending)
    snapshot_btn_->setToolTip(canSnap ? ui::kit::tooltipWithKey(QStringLiteral("스냅샷"), QKeySequence(QStringLiteral("S")))
                                      : ui::kit::permissionTooltip(QStringLiteral("EXPORT")));
  const bool canMark = t.isEmpty() || cameraAllows(t, nvr::perm::BOOKMARK);
  bookmark_btn_->setEnabled(canMark);
  if (bookmark_probe_ != Probe::ServerPending)
    bookmark_btn_->setToolTip(canMark ? ui::kit::tooltipWithKey(QStringLiteral("북마크"), QKeySequence(QStringLiteral("B")))
                                      : ui::kit::permissionTooltip(QStringLiteral("BOOKMARK")));
  zoom_btn_->setEnabled(!t.isEmpty());
  // 서버 전환 중 — 저장하는 동작은 잠근다(공통 규칙 '서버 전환 중': 변경 잠김 · 전환 뒤 다시)
  if (switching_)
    for (QWidget* b : std::initializer_list<QWidget*>{export_btn_, snapshot_btn_, bookmark_btn_}) {
      b->setEnabled(false);
      b->setToolTip(QStringLiteral("서버 전환 중 — 전환되면 다시 누릅니다"));
    }
}

void PlaybackPage::refreshSegmentInfo() {
  QString cam = targetCamera();
  if (cam.isEmpty() && !engine_->cameras().isEmpty()) cam = engine_->cameras().first();
  segment_info_->setText(segmentInfo(camera_json_.value(cam)));
  segment_info_->setToolTip(cam.isEmpty() ? QStringLiteral("카메라를 놓으면 그 카메라의 녹화 설정이 보입니다")
                                          : QStringLiteral("%1 의 녹화 설정").arg(cameraName(cam)));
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

void PlaybackPage::setTimelineNote(const QString& state, const QString& text, bool retry) {
  timeline_note_->setProperty("screenState", state);
  timeline_note_text_->setText(text);
  timeline_retry_->setVisible(retry);
  timeline_note_->setVisible(state != QLatin1String("ready"));
}

void PlaybackPage::loadDay() {
  const quint64 gen = ++day_gen_;
  const timeline::Window w = dayWindow(day_, deps_.zone);
  timeline_->setRange(w.from_us, w.to_us);
  if (engine_->position() > 0) timeline_->setPlayhead(engine_->position());
  showNoRecording(false);
  const QStringList cams = engine_->cameras();
  if (cams.isEmpty()) {
    day_loading_ = false;
    setStale(false);
    timeline_->setLoading(false);
    timeline_->setLanes({});
    timeline_->setFlags({});
    flags_.clear();
    refreshEventPanel();
    setTimelineNote(QStringLiteral("empty"), QStringLiteral("카메라를 끌어다 놓으면 고른 날의 0시~24시 타임라인이 열립니다"));
    return;
  }
  if (switching_) {
    // 서버 전환 중 — 지난 레인은 그대로 두고 전환 뒤 다시 부른다(setServerSwitching(false))
    setTimelineNote(QStringLiteral("switching"), QStringLiteral("서버 전환 중 — 전환되면 타임라인을 다시 불러옵니다"));
    return;
  }
  // 불러오는 동안 레인 자리(이름 + 12px 회색 막대)를 먼저 보이고 재생 위치 · 깃발은 숨긴다(캔버스 '불러오는 중')
  setStale(false);
  QList<Lane> skeleton;
  for (const QString& c : cams) skeleton.push_back({c, cameraName(c), QString(), {}});
  timeline_->setLanes(skeleton);
  timeline_->setFlags({});
  timeline_->setLoading(true);
  flags_.clear();
  day_loading_ = true;
  refreshEventPanel();
  setTimelineNote(QStringLiteral("loading"), QStringLiteral("타임라인 불러오는 중…"));
  if (!deps_.rest) return;
  // 화면 폭(약 1200 px)에 맞는 개수로 서버가 틈을 잇게 한다
  const qint64 res_ms = std::max<qint64>(1, w.span() / 1000 / 1200);
  QUrlQuery q;
  q.addQueryItem(QStringLiteral("cameras"), cams.join(QLatin1Char(',')));
  q.addQueryItem(QStringLiteral("from"), QString::number(w.from_us));
  q.addQueryItem(QStringLiteral("to"), QString::number(w.to_us));
  q.addQueryItem(QStringLiteral("res_ms"), QString::number(res_ms));
  QPointer<PlaybackPage> self(this);
  const QDate day = day_;
  deps_.rest->get(QStringLiteral("/api/v1/recordings/timeline?") + q.toString(QUrl::FullyEncoded),
                  [self, gen, cams, w, day](net::ApiResult r) {
    if (!self || gen != self->day_gen_) return;
    self->day_loading_ = false;
    self->timeline_->setLoading(false);
    switch (ui::kit::classifyProbe(r)) {
      case Probe::Available: break;
      case Probe::ServerPending:
        self->setTimelineNote(QStringLiteral("server_pending"),
                              QStringLiteral("서버 준비 중 — %1").arg(timeline::RecordingIndexClient::endpoint()));
        return self->refreshEventPanel();
      case Probe::NoPermission:
        self->setTimelineNote(QStringLiteral("no_permission"), ui::kit::permissionTooltip(QStringLiteral("PLAYBACK")));
        return self->refreshEventPanel();
      case Probe::Error:
        // 오류 = 원인 + 다시 시도, 직전 값 흐리게 유지(공통 규칙) — 같은 날 · 같은 카메라의 직전 레인 · 깃발 · 카드를 되살려
        // 흐리게 둔다. 다른 날이나 다른 카메라의 값은 이 날 것처럼 보이면 안 되므로 되살리지 않는다(레인 자리만).
        if (self->shown_day_ == day && self->shown_cams_ == cams && !self->shown_lanes_.isEmpty()) {
          self->timeline_->setLanes(self->shown_lanes_);
          self->flags_ = self->shown_flags_;
          self->timeline_->setFlags(self->flags_);
          self->setStale(true);
        }
        self->setTimelineNote(QStringLiteral("error"), QStringLiteral("타임라인을 불러오지 못했습니다 · %1").arg(r.error.message),
                              true);
        return self->refreshEventPanel();
    }
    // 아직 오지 않은 시각(이 화면의 '지금' 뒤)은 그리지 않는다. 빈 구간은 원인별(권한 밖 · 다른 노드 · 스케줄 외 · 장애 공백).
    const qint64 until = std::min(w.to_us, self->now());
    QList<Lane> lanes = lanesFromTimeline(r.body, cams, w.from_us, until, day, self->deps_.zone,
                                          [&](const QString& id) { return self->camera_json_.value(id); });
    for (Lane& l : lanes) l.label = self->cameraName(l.camera);
    // 녹화가 하나도 없는 날은 장애 공백이 아니다 — 레인은 바탕만, 재생 위치 없이(캔버스 '녹화 없는 날')
    const bool any = hasRecording(lanes);
    // 녹화 모드 부제도 평상일 때만(캔버스 lanes: mode = normal ? mode : '')
    if (!any)
      for (Lane& l : lanes) {
        l.spans.clear();
        l.mode.clear();
      }
    self->timeline_->setLanes(lanes);
    self->flags_ = timeline::flagsFromTimeline(r.body);
    self->timeline_->setFlags(self->flags_);
    // 다음 오류 때 흐리게 남길 직전 값
    self->shown_day_ = day;
    self->shown_cams_ = cams;
    self->shown_lanes_ = lanes;
    self->shown_flags_ = self->flags_;
    self->setTimelineNote(QStringLiteral("ready"), QString());
    self->showNoRecording(!any);
    self->refreshEventPanel();
  });
}

void PlaybackPage::setStale(bool stale) {
  timeline_->setStale(stale);
  stale_effect_->setEnabled(stale);
  event_list_->setProperty("stale", stale);
}

bool PlaybackPage::stale() const { return timeline_->stale(); }

void PlaybackPage::showNoRecording(bool show) {
  norec_->setVisible(show);
  no_recording_ = show;
  timeline_->setPlayheadShown(!show);
  refreshTiles();
  if (!show) return;
  norec_title_->setText(QStringLiteral("%1 녹화 없음").arg(day_.toString(QStringLiteral("M월 d일"))));
  norec_prev_->setText(QStringLiteral("‹ %1").arg(day_.addDays(-1).toString(QStringLiteral("M월 d일"))));
  norec_next_->setText(QStringLiteral("%1 ›").arg(day_.addDays(1).toString(QStringLiteral("M월 d일"))));
  // 내일은 고를 수 없다 — 오늘이 녹화 없는 날이면 [다음 날] 비활성 + 툴팁
  const bool can_next = day_.addDays(1) <= dayOf(now(), deps_.zone);
  norec_next_->setEnabled(can_next);
  norec_next_->setToolTip(can_next ? QStringLiteral("다음 날") : QStringLiteral("오지 않은 날은 고를 수 없습니다"));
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
    if (pending) self->bookmark_btn_->setToolTip(QStringLiteral("북마크 (B) — 서버 준비 중: GET · POST %1").arg(kBookmarksPath));
    else self->refreshPermissions();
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
  list.erase(std::remove_if(list.begin(), list.end(),
                            [&](const timeline::Flag& f) { return !passesFilter(f.type, event_filter_); }),
             list.end());
  // 최근 것이 위
  std::sort(list.begin(), list.end(), [](const timeline::Flag& a, const timeline::Flag& b) { return a.at_us > b.at_us; });
  const QString remembered = selected_event_;
  event_list_->clear();
  selected_event_ = remembered;  // clear() 가 고른 카드를 잊게 하지 않는다
  QListWidgetItem* current = nullptr;
  const int width = event_list_->viewport()->width() > 0 ? event_list_->viewport()->width() : kEventMin;
  for (int i = 0; i < list.size(); ++i) {
    const timeline::Flag& f = list[i];
    const QString time = ui::kit::formatTime(f.at_us, ui::kit::TimeFormat::Time, deps_.zone);
    auto* it = new QListWidgetItem(event_list_);
    it->setData(Qt::UserRole, f.at_us);
    it->setData(Qt::UserRole + 1, f.camera);
    it->setData(kRoleEventId, f.id);
    it->setData(Qt::DisplayRole, QString());
    it->setData(Qt::AccessibleTextRole, QStringLiteral("%1 %2 %3 %4").arg(timeline::severitySymbol(f.severity),
                                                                         eventTypeLabel(f.type), time, cameraName(f.camera)));
    QWidget* card = eventCard(f, time, cameraName(f.camera), i);
    if (auto* thumb = card->findChild<QLabel*>(QStringLiteral("S4-14-thumb"))) {
      thumb->setProperty("eventId", f.id);
      if (thumbs_.contains(f.id)) {
        thumb->setPixmap(thumbs_.value(f.id));
        thumb->setProperty("loaded", true);
      } else if (thumb_probe_ == Probe::ServerPending) {
        thumb->setToolTip(QStringLiteral("서버 준비 중 — GET /api/v1/events/{id}/snapshot"));
      }
    }
    loadThumb(f.id);
    it->setSizeHint(QSize(width - 2 * m::kSpaceXs, kThumbH + 2 * m::kSpaceSm + 2));
    event_list_->setItemWidget(it, card);
    if (!selected_event_.isEmpty() && f.id == selected_event_) current = it;
  }
  if (current) {
    const QString keep = selected_event_;
    event_list_->setCurrentItem(current);
    selected_event_ = keep;
  }
  event_count_->setText(QString::number(list.size()));
  event_list_->setVisible(!list.isEmpty());
  event_empty_->setVisible(list.isEmpty());
  event_empty_->setText(engine_->cameras().isEmpty() ? QStringLiteral("카메라를 놓으면 그날 이벤트가 보입니다")
                        : day_loading_                ? QStringLiteral("불러오는 중…")
                        : flags_.isEmpty()            ? QStringLiteral("이 날 이벤트 없음")
                                                      : QStringLiteral("이 조건의 이벤트 없음"));
  event_empty_->setProperty("screenState", day_loading_ ? QStringLiteral("loading") : QStringLiteral("empty"));
}

// S4-14 썸네일 — GET /api/v1/events/{id}/snapshot(복호화된 JPEG). RestClient 는 JSON 만 받으므로 같은 주소 · 토큰 · TLS 신뢰로
// 직접 받는다(export_queue 와 같은 방식). 판정은 ui::kit::classifyStatus — 서버 준비 중(자리표시 + 툴팁) · 403 = 권한 툴팁 ·
// 404 no_snapshot = 그 카드만 '스냅샷 없음'.
void PlaybackPage::loadThumb(const QString& event_id) {
  if (event_id.isEmpty() || !deps_.rest || thumbs_.contains(event_id) || thumb_asked_.count(event_id) ||
      thumb_probe_ == Probe::ServerPending)
    return;
  thumb_asked_.insert(event_id);
  const QUrl base = deps_.rest->baseUrl();
  QNetworkRequest req(QUrl(base.toString() + QStringLiteral("/api/v1/events/%1/snapshot").arg(encode(event_id))));
  if (base.scheme() == QLatin1String("https")) req.setSslConfiguration(net::TlsTrust::instance().configuration());
  if (!deps_.rest->token().isEmpty()) req.setRawHeader("Authorization", "Bearer " + deps_.rest->token().toUtf8());
  req.setRawHeader("Accept", "image/jpeg");
  req.setTransferTimeout(deps_.rest->timeoutMs());
  QNetworkReply* reply = nam_->get(req);
  net::TlsTrust::instance().attach(reply);
  QPointer<PlaybackPage> self(this);
  connect(reply, &QNetworkReply::finished, this, [self, reply, event_id] {
    reply->deleteLater();
    if (!self) return;
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray body = reply->readAll();
    // 판정은 공통 규칙(classifyStatus) — 404 + details.reason(no_snapshot)은 그 항목만 없다(다른 썸네일은 계속 받는다),
    // details 없는 404 · 405 · 501 만 서버 준비 중으로 화면 전체를 멈춘다.
    const Probe probe = ui::kit::classifyStatus(status, body);
    QString tip;
    if (probe == Probe::ServerPending) {
      self->thumb_probe_ = Probe::ServerPending;
      tip = QStringLiteral("서버 준비 중 — GET /api/v1/events/{id}/snapshot");
    } else if (probe == Probe::NoPermission) {
      tip = ui::kit::permissionTooltip(QStringLiteral("EVENT"));
    } else if (probe == Probe::Error && status == 404) {
      tip = QStringLiteral("이 이벤트의 스냅샷이 없습니다");  // 그 항목만 — 다시 묻지 않는다
    } else if (probe == Probe::Available) {
      QImage img;
      if (img.loadFromData(body)) {
        // 104×58 에 가득 차게(가운데 기준 자르기 — 캔버스 preserveAspectRatio slice) · 모서리 3
        const qreal dpr = self->devicePixelRatioF();
        QPixmap pm(QSize(kThumbW, kThumbH) * dpr);
        pm.setDevicePixelRatio(dpr);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        QPainterPath clip;
        clip.addRoundedRect(QRectF(0, 0, kThumbW, kThumbH), m::kRadiusXs, m::kRadiusXs);
        p.setClipPath(clip);
        const QSizeF fit = QSizeF(img.size()).scaled(QSizeF(kThumbW, kThumbH), Qt::KeepAspectRatioByExpanding);
        p.drawImage(QRectF((kThumbW - fit.width()) / 2, (kThumbH - fit.height()) / 2, fit.width(), fit.height()), img);
        p.end();
        self->thumbs_.insert(event_id, pm);
      } else {
        tip = QStringLiteral("스냅샷을 읽지 못했습니다");
      }
    } else {
      tip = QStringLiteral("스냅샷을 받지 못했습니다 · %1").arg(status ? QString::number(status) : reply->errorString());
      self->thumb_asked_.erase(event_id);  // 다음에 다시 묻는다
    }
    for (QLabel* thumb : self->event_list_->findChildren<QLabel*>(QStringLiteral("S4-14-thumb"))) {
      if (thumb->property("eventId").toString() != event_id) continue;
      if (self->thumbs_.contains(event_id)) {
        thumb->setPixmap(self->thumbs_.value(event_id));
        thumb->setProperty("loaded", true);
      } else {
        thumb->setToolTip(tip);
      }
    }
  });
}
void PlaybackPage::setEventFilter(EventFilter filter) {
  event_filter_ = filter;
  if (QAbstractButton* b = filter_group_->button(static_cast<int>(filter))) b->setChecked(true);
  refreshEventPanel();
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
  refreshTiles();  // 타일 머리 배속(연결 전에는 엔진이 tileChanged 를 내지 않는다)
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
  if (!goto_edit_->isHidden()) {
    goto_edit_->hide();
    goto_btn_->hide();
    return;
  }
  goto_edit_->show();
  goto_btn_->show();
  goto_edit_->setFocus();
  goto_edit_->selectAll();
}

bool PlaybackPage::gotoText(const QString& text) {
  const auto t = parseGotoTime(text, now(), day_, deps_.zone);
  const bool bad = !t || *t > now();
  goto_edit_->setProperty("state", bad ? QStringLiteral("error") : QString());
  goto_edit_->setProperty("invalid", bad);
  ui::kit::repolish(goto_edit_);
  if (bad) {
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

void PlaybackPage::zoomTimeline(bool in) {
  timeline_->setScale(zoomed(timeline_->scale(), in));
  syncScaleButtons();
  refreshEventPanel();
}

void PlaybackPage::showCalendar() {
  if (calendar_->isVisible()) return calendar_->hide();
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
  const bool open = !eventPanelOpen();
  event_panel_->setVisible(open);
  event_rail_->setVisible(!open);
  (open ? static_cast<QWidget*>(event_close_) : event_open_)->setFocus();
}

bool PlaybackPage::eventPanelOpen() const { return !event_panel_->isHidden(); }

void PlaybackPage::addBookmark(const QString& camera, qint64 at_us, qint64 end_us) {
  if (camera.isEmpty() || at_us <= 0) return emit notice(QStringLiteral("북마크할 카메라 · 시각이 없습니다"));
  if (!cameraAllows(camera, nvr::perm::BOOKMARK)) return emit notice(ui::kit::permissionTooltip(QStringLiteral("BOOKMARK")));
  if (!deps_.rest) return;
  json body{{"camera", ss(camera)}, {"at_us", at_us}};
  if (end_us > at_us) body["end_us"] = end_us;
  QPointer<PlaybackPage> self(this);
  deps_.rest->post(kBookmarksPath, body, [self, camera, at_us, end_us](net::ApiResult r) {
    if (!self) return;
    // 목록(GET)이 된 서버의 404 = 카메라가 없거나 그 카메라에 BOOKMARK 가 없다(f304) — 기능을 서버 준비 중으로 굳히지 않는다
    if (r.error.http_status == 404 && self->bookmark_probe_ == Probe::Available)
      return emit self->notice(QStringLiteral("북마크 — 카메라가 없거나 북마크 권한이 없습니다"));
    switch (ui::kit::classifyProbe(r)) {
      case Probe::Available:
        if (self->save_fail_source_ == self->bookmark_btn_) self->clearSaveFailed();
        self->bookmark_btn_->setProperty("screenState", QString());
        emit self->notice(QStringLiteral("북마크를 더했습니다 · %1")
                              .arg(ui::kit::formatTime(at_us, ui::kit::TimeFormat::DateTime, self->deps_.zone)));
        return self->loadBookmarks();
      case Probe::ServerPending:
        self->bookmark_probe_ = Probe::ServerPending;
        self->bookmark_btn_->setProperty("screenState", QStringLiteral("server_pending"));
        self->bookmark_btn_->setToolTip(QStringLiteral("북마크 (B) — 서버 준비 중: GET · POST %1").arg(kBookmarksPath));
        return emit self->notice(QStringLiteral("북마크 — 서버 준비 중 (POST %1)").arg(kBookmarksPath));
      case Probe::NoPermission:
        self->bookmark_btn_->setProperty("screenState", QStringLiteral("no_permission"));
        return emit self->notice(ui::kit::permissionTooltip(QStringLiteral("BOOKMARK")));
      case Probe::Error:
        // 저장 실패 — 보낼 값(카메라 · 시각)은 남기고 [다시 시도] · [버리기](오류는 토스트로 내지 않는다)
        return self->showSaveFailed(self->bookmark_btn_, QStringLiteral("북마크"), r.error.message,
                                    [self, camera, at_us, end_us] {
                                      if (self) self->addBookmark(camera, at_us, end_us);
                                    });
    }
  });
}

void PlaybackPage::bookmarkHere() { addBookmark(targetCamera(), engine_->position()); }

bool PlaybackPage::undoLayout() {
  if (!undo_toast_ || undo_toast_->isDismissed()) return false;
  undo_toast_->undo();  // 토스트 [되돌리기] 와 같은 길 — 되돌리고 닫는다
  undo_toast_.clear();
  return true;
}

void PlaybackPage::setServerSwitching(bool on) {
  if (on == switching_) return;
  switching_ = on;
  for (PlaybackTile* t : tiles_) {
    if (on) t->setBlockNote(kSwitchingNote, kSwitchingIcon);
    else t->setBlockNote({});
  }
  refreshTiles();
  refreshPermissions();
  if (on) {
    setTimelineNote(QStringLiteral("switching"), QStringLiteral("서버 전환 중 — 전환되면 타임라인을 다시 불러옵니다"));
    return;
  }
  // 전환됨 — 타임라인 · 북마크를 다시 부르고 재생을 같은 위치에서 다시 연다(새 노드의 Media)
  loadDay();
  loadBookmarks();
  if (!engine_->cameras().isEmpty() && engine_->position() > 0) engine_->open(engine_->position());
}

void PlaybackPage::signedOut() {
  ++cam_gen_;  // 진행 중인 카메라 · 달력 응답은 버린다(타임라인 · 북마크는 아래 loadDay 가 세대를 올린다)
  ++cal_gen_;
  if (undo_toast_) undo_toast_->dismiss();  // [되돌리기] 가 앞 사용자의 배치를 되살리지 않게
  undo_toast_.clear();
  clearSaveFailed();  // 다시 시도가 앞 사용자의 값을 보내지 않게
  names_.clear();
  perms_.clear();
  camera_json_.clear();
  cams_.clear();
  regions_.clear();
  groups_.clear();
  tree_mode_chosen_ = false;
  collapsed_.clear();
  expanded_.clear();
  flags_.clear();
  shown_day_ = {};
  shown_cams_.clear();
  shown_lanes_.clear();
  shown_flags_.clear();
  selected_event_.clear();
  thumbs_.clear();
  thumb_asked_.clear();
  last_snapshot_.clear();
  timeline_->clearSelection();
  camera_search_->clear();
  setCameras({});             // 스트림을 닫고 타일을 비운다
  engine_->dropConnection();  // 앞 사용자 토큰으로 맺은 Media 연결도 끊는다
  setServerSwitching(false);
  day_ = dayOf(now(), deps_.zone);  // 처음처럼 오늘
  refreshDateLabel();
  calendar_->setSelected(day_);
  calendar_->hide();
  loadDay();  // 카메라가 없으니 레인 · 깃발 · 이벤트 패널을 비운다
  loadBookmarks();
  loadCalendar();
  rebuildTree();
}

void PlaybackPage::cycleZoom() {
  PlaybackTile* t = tile(engine_->target());
  if (!t || targetCamera().isEmpty()) return emit notice(QStringLiteral("줌할 타일을 먼저 고릅니다"));
  t->setZoom(t->zoom() == 1 ? 2 : t->zoom() == 2 ? 4 : 1);
  zoom_btn_->setProperty("zoom", t->zoom());
  emit notice(t->zoom() == 1 ? QStringLiteral("디지털 줌 끔") : QStringLiteral("디지털 줌 %1×").arg(t->zoom()));
}

void PlaybackPage::takeSnapshot() {
  const QString camera = targetCamera();
  const qint64 at = engine_->position();
  if (camera.isEmpty() || at <= 0) return emit notice(QStringLiteral("스냅샷할 카메라 · 시각이 없습니다"));
  if (!cameraAllows(camera, nvr::perm::EXPORT)) return emit notice(ui::kit::permissionTooltip(QStringLiteral("EXPORT")));
  if (!deps_.rest) return;
  // 저장 전에 서버가 허가 · 기록한다(PRD R8.9) — 200 일 때만 저장하고 응답의 워터마크를 넣는다
  const QImage image = tile(engine_->target()) ? tile(engine_->target())->videoImage() : QImage();
  saveSnapshot(camera, at, image);
}

void PlaybackPage::saveSnapshot(const QString& camera, qint64 at, const QImage& image) {
  if (!deps_.rest) return;
  QPointer<PlaybackPage> self(this);
  deps_.rest->post(kSnapshotPath, json{{"camera", ss(camera)}, {"ts_us", at}, {"source", "playback"}},
                   [self, camera, at, image](net::ApiResult r) {
                     if (!self) return;
                     self->snapshot_probe_ = ui::kit::classifyProbe(r);
                     switch (self->snapshot_probe_) {
                       case Probe::Available: break;
                       case Probe::ServerPending:
                         self->snapshot_btn_->setProperty("screenState", QStringLiteral("server_pending"));
                         self->snapshot_btn_->setToolTip(QStringLiteral("스냅샷 (S) — 서버 준비 중: POST %1").arg(kSnapshotPath));
                         return emit self->notice(QStringLiteral("스냅샷 — 서버 준비 중 (POST %1)").arg(kSnapshotPath));
                       case Probe::NoPermission:
                         self->snapshot_btn_->setProperty("screenState", QStringLiteral("no_permission"));
                         return emit self->notice(ui::kit::permissionTooltip(QStringLiteral("EXPORT")));
                       case Probe::Error:
                         return self->showSaveFailed(self->snapshot_btn_, QStringLiteral("스냅샷"), r.error.message,
                                                     [self, camera, at, image] {
                                                       if (self) self->saveSnapshot(camera, at, image);
                                                     });
                     }
                     if (self->save_fail_source_ == self->snapshot_btn_) self->clearSaveFailed();
                     self->snapshot_btn_->setProperty("screenState", QString());
                     const QString watermark = r.body.is_object() && r.body.contains("watermark") && r.body["watermark"].is_string()
                                                   ? qs(r.body["watermark"].get<std::string>())
                                                   : QString();
                     QImage out = image.isNull() ? QImage(QSize(640, 360), QImage::Format_RGB32) : image;
                     if (image.isNull()) out.fill(ui::videoColor(u"vbg"));
                     {
                       QPainter p(&out);
                       p.setFont(ui::uiFont(m::kTextSm));
                       const QString line = QStringLiteral("%1 · %2%3").arg(
                           self->cameraName(camera), ui::kit::formatTime(at, ui::kit::TimeFormat::DateTime, self->deps_.zone),
                           watermark.isEmpty() ? QString() : QStringLiteral(" · ") + watermark);
                       const QRect box(m::kSpaceMd, out.height() / out.devicePixelRatio() - 24, out.width(), 20);
                       p.setPen(ui::videoColor(u"vtx"));
                       p.drawText(box, Qt::AlignLeft | Qt::AlignVCenter, line);
                     }
                     QString dir = self->deps_.snapshot_dir;
                     if (dir.isEmpty())
                       dir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation) + QStringLiteral("/NVR");
                     QDir().mkpath(dir);
                     QString safe = self->cameraName(camera);
                     safe.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")), QStringLiteral("_"));
                     const QString path = QStringLiteral("%1/%2_%3.png").arg(
                         dir, safe,
                         QDateTime::fromMSecsSinceEpoch(at / 1000, self->deps_.zone).toString(QStringLiteral("yyyyMMdd-HHmmss-zzz")));
                     if (!out.save(path)) {
                       return self->showSaveFailed(self->snapshot_btn_, QStringLiteral("스냅샷"),
                                                   QStringLiteral("파일을 쓰지 못했습니다 %1").arg(QDir::toNativeSeparators(path)),
                                                   [self, camera, at, image] {
                                                     if (self) self->saveSnapshot(camera, at, image);
                                                   });
                     }
                     self->last_snapshot_ = path;
                     emit self->notice(QStringLiteral("스냅샷을 저장했습니다 · %1").arg(QDir::toNativeSeparators(path)));
                   });
}

void PlaybackPage::showSaveFailed(QToolButton* source, const QString& what, const QString& reason,
                                  std::function<void()> retry) {
  if (save_fail_source_ && save_fail_source_ != source) save_fail_source_->setProperty("screenState", QString());
  save_fail_source_ = source;
  save_what_ = what;
  save_retry_ = std::move(retry);
  const QString text = QStringLiteral("%1 저장 실패 · %2").arg(what, reason.isEmpty() ? QStringLiteral("원인 모름") : reason);
  source->setProperty("screenState", QStringLiteral("save_failed"));
  source->setToolTip(text + QStringLiteral(" — [다시 시도] · [버리기]"));
  save_fail_text_->setText(text);
  save_fail_->setToolTip(text);
  save_fail_->show();
  emit notice(text);
}

void PlaybackPage::clearSaveFailed() {
  if (save_fail_source_) save_fail_source_->setProperty("screenState", QString());
  save_fail_source_ = nullptr;
  save_retry_ = nullptr;
  save_fail_->hide();
  refreshPermissions();  // 단추 툴팁을 평소대로
}

void PlaybackPage::retrySave() {
  if (!save_retry_) return;
  const std::function<void()> again = save_retry_;
  clearSaveFailed();
  again();  // 또 실패하면 다시 이 띠가 뜬다
}

void PlaybackPage::discardSave() {
  if (!save_retry_) return;
  const QString what = save_what_;
  clearSaveFailed();
  emit notice(QStringLiteral("%1 저장을 버렸습니다").arg(what));
}

void PlaybackPage::exportSelection() {
  const QStringList cams = engine_->cameras();
  if (cams.isEmpty()) return emit notice(QStringLiteral("내보낼 카메라가 없습니다 — 카메라를 먼저 놓습니다"));
  if (!export_btn_->isEnabled()) return emit notice(ui::kit::permissionTooltip(QStringLiteral("EXPORT")));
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
  exp->setEnabled(export_btn_->isEnabled());
  if (!exp->isEnabled()) exp->setToolTip(ui::kit::permissionTooltip(QStringLiteral("EXPORT")));
  connect(exp, &QAction::triggered, this, [this, args] { emit intentRequested(QStringLiteral("export.open"), args); });
  QAction* dl = menu->addAction(QStringLiteral("이 구간 다운로드…"));
  dl->setObjectName(QStringLiteral("S4-range-download"));
  dl->setEnabled(export_btn_->isEnabled());
  connect(dl, &QAction::triggered, this, [this, args] { emit intentRequested(QStringLiteral("download.open"), args); });
  QAction* bm = menu->addAction(QStringLiteral("이 구간 북마크"));
  bm->setObjectName(QStringLiteral("S4-range-bookmark"));
  bm->setEnabled(bookmark_btn_->isEnabled());
  connect(bm, &QAction::triggered, this, [this, s, e] { addBookmark(targetCamera(), s, e); });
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
