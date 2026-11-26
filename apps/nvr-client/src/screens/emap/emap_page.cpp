#include "screens/emap/emap_page.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QComboBox>
#include <QDateTime>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QSpinBox>
#include <QStyledItemDelegate>
#include <QSvgRenderer>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#ifdef _WIN32
#include <windows.h>  // NOMINMAX 는 빌드 전체에 정의돼 있다
#endif

#include "common/json_util.h"
#include "gridview/live_source.h"
#include "layout/mime.h"
#include "net/session_manager.h"
#include "net/sse_client.h"
#include "screens/camera_settings/settings_widgets.h"
#include "screens/emap/emap_canvas.h"
#include "screens/emap/emap_state_view.h"
#include "screens/health/health_widgets.h"
#include "screens/live/event_panel.h"
#include "ui/help_button.h"
#include "ui/icons.h"
#include "ui/kit/buttons.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/format_time.h"
#include "ui/kit/require_permission.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/kit/toast.h"
#include "ui/kit/toolbar.h"
#include "ui/metrics.h"
#include "ui/theme.h"
#include "video/video_widget.h"

namespace nvr::client::screens::emap {

namespace m = ui::metrics;
using health::Tone;
using nlohmann::json;
using ui::kit::Probe;

namespace {

const QString kRegions = QStringLiteral("/api/v1/regions");
const QString kCameras = QStringLiteral("/api/v1/cameras");
const QString kMaps = QStringLiteral("/api/v1/maps");
const QString kAlarms = QStringLiteral("/api/v1/alarms?state=open");
const QString kCameraManage = QStringLiteral("camera.manage");
constexpr int kIdRole = Qt::UserRole;
constexpr int kTickMs = 30000;          // 이벤트 유지 시간이 지난 카메라를 정상으로 되돌린다
constexpr int kPreviewWidth = 236;      // 캔버스 미리보기 폭
constexpr int kPreviewVideo = 120;
constexpr int kSvgLongSide = 2048;      // SVG 평면도를 이 크기로 그려 둔다
constexpr qint64 kPlaybackLeadUs = 5'000'000;  // 이벤트 5초 전부터(S16-02 와 같은 규칙)

QString failReason(const net::ApiResult& r) {
  if (r.error.http_status == 0) return QStringLiteral("서버 응답 없음");
  if (r.error.http_status == 403) return QStringLiteral("권한 없음 · camera.manage 필요");
  if (r.error.http_status == 413) return QStringLiteral("평면도가 너무 큽니다(20 MB 이하)");
  return r.error.message.isEmpty() ? QStringLiteral("HTTP %1").arg(r.error.http_status) : r.error.message;
}

QColor statusColor(Status s) {
  auto& t = ui::ThemeManager::instance();
  switch (s) {
    case Status::Event: return t.color(u"evt");
    case Status::Offline:
    case Status::Alarm: return t.color(u"rect");
    case Status::Ok: break;
  }
  return t.color(u"ok");
}

QImage decodePlan(const QByteArray& bytes, const QString& type) {
  if (type == QLatin1String("image/svg+xml")) {
    QSvgRenderer svg(bytes);
    if (!svg.isValid()) return {};
    QSize size = svg.defaultSize().isValid() ? svg.defaultSize() : QSize(kSvgLongSide, kSvgLongSide * 10 / 16);
    size.scale(kSvgLongSide, kSvgLongSide, Qt::KeepAspectRatio);
    QImage img(size, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    svg.render(&p);
    return img;
  }
  return QImage::fromData(bytes);
}

constexpr int kSubRole = Qt::UserRole + 1;     // 행 오른쪽 작은 글(모션 · 끊김 · 18대 · 이벤트 1 …)
constexpr int kStatusRole = Qt::UserRole + 2;  // Status(int) — 기호 · 색

int rowHeight() { return m::kRow + 3; }  // 캔버스 행: 위아래 7 + 12.5px 한 줄

// 목록 행(캔버스 S17-02): 상태 기호(14 칸) · 이름 · 오른쪽 작은 글(상태 색, 정상은 tx4). 고른 행 = sel 바탕 + 왼쪽 3px ac.
class RowDelegate : public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::QStyledItemDelegate;

  QSize sizeHint(const QStyleOptionViewItem& opt, const QModelIndex&) const override {
    return {opt.rect.width(), rowHeight()};
  }

  void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& index) const override {
    auto& t = ui::ThemeManager::instance();
    const QRect r = opt.rect;
    p->save();
    if (opt.state & QStyle::State_Selected) {
      p->fillRect(r, t.color(u"sel"));
      p->fillRect(QRect(r.left(), r.top(), 3, r.height()), t.color(u"ac"));
    } else if (opt.state & QStyle::State_MouseOver) {
      p->fillRect(r, t.color(u"rs"));
    }
    const auto s = Status(index.data(kStatusRole).toInt());
    const QRect body = r.adjusted(m::kSpaceLg, 0, -m::kSpaceLg, 0);
    const QRect glyph(body.left(), r.center().y() - m::kIconXs / 2, m::kIconXs + 2, m::kIconXs);
    p->drawPixmap(QRect(glyph.left() + 1, glyph.top(), m::kIconXs, m::kIconXs),
                  ui::iconPixmap(statusIconName(s), m::kIconXs, statusColor(s), p->device()->devicePixelRatioF()));
    const QFont subFont = ui::uiFont(m::kTextXs);
    // 오른쪽 작은 글은 행의 40% 까지(설치 자리 설명이 길면 줄인다) — 이름이 먼저 보인다
    const QString sub = QFontMetrics(subFont).elidedText(index.data(kSubRole).toString(), Qt::ElideRight, body.width() * 2 / 5);
    const int subW = sub.isEmpty() ? 0 : QFontMetrics(subFont).horizontalAdvance(sub);
    if (!sub.isEmpty()) {
      p->setFont(subFont);
      p->setPen(s == Status::Ok ? t.color(u"tx4") : statusColor(s));
      p->drawText(QRect(body.right() - subW, r.top(), subW, r.height()), Qt::AlignRight | Qt::AlignVCenter, sub);
    }
    const QFont nameFont = ui::uiFontF(m::kTextHelp);
    p->setFont(nameFont);
    p->setPen(t.color(u"tx"));
    const QRect nameRect(glyph.right() + m::kSpaceMd, r.top(), body.right() - subW - m::kSpaceMd - glyph.right() - m::kSpaceMd,
                         r.height());
    p->drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter,
                QFontMetrics(nameFont).elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideRight, nameRect.width()));
    p->restore();
  }
};

// 끌면 카메라 MIME(그리드 칸 · 편집 중인 평면도가 받는다).
// 높이는 행 수만큼만 원한다(나머지는 아래 편집 칸 · 빈 자리) — 넘치면 레이아웃이 줄이고 스크롤한다.
class CameraList : public QListWidget {
 public:
  using QListWidget::QListWidget;
  QSize sizeHint() const override { return {QListWidget::sizeHint().width(), rowHeight() * count() + m::kSpaceMd}; }
  QSize minimumSizeHint() const override { return {0, rowHeight() * std::min(count(), 3) + m::kSpaceMd}; }

 protected:
  QStringList mimeTypes() const override { return {QString::fromLatin1(layout::kCameraMimeType)}; }
  QMimeData* mimeData(const QList<QListWidgetItem*>& items) const override {
    QStringList ids;
    for (const QListWidgetItem* it : items)
      if (!it->data(kIdRole).toString().isEmpty()) ids << it->data(kIdRole).toString();
    return ids.isEmpty() ? nullptr : layout::makeCameraMime(ids);
  }
};

QListWidget* makeList(QListWidget* list, const QString& name, const QString& accessible, QWidget* parent) {
  list->setParent(parent);
  list->setObjectName(name);
  list->setAccessibleName(accessible);
  list->setProperty("s17list", true);
  list->setFrameShape(QFrame::NoFrame);
  list->setIconSize(QSize(m::kIconXs, m::kIconXs));
  list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  list->setItemDelegate(new RowDelegate(list));
  list->setMouseTracking(true);
  list->setContentsMargins(0, m::kSpaceXs, 0, m::kSpaceXs);
  return list;
}

// 행 자리표 — E2E 드라이버는 objectName 으로만 찾으므로 행마다 투명한 위젯(objectName <목록>-row-<n>)을 덮는다.
// 마우스는 통과시켜 누름 · 끌기는 목록이 그대로 받는다.
void anchorRow(QListWidget* list, QListWidgetItem* item, int row) {
  auto* anchor = new QWidget;
  anchor->setObjectName(QStringLiteral("%1-row-%2").arg(list->objectName()).arg(row));
  anchor->setAttribute(Qt::WA_TransparentForMouseEvents);
  list->setItemWidget(item, anchor);
}

// 켬 · 끔 단추(캔버스 .b.s · 켬 = .on: acb 바탕 · ac 테두리 · act 글자 600) — QSS QPushButton[s17toggle="true"]:checked
QPushButton* toggle(const QString& text, const QString& name, QWidget* parent) {
  auto* b = ui::kit::secondaryButton(text, parent);
  b->setObjectName(name);
  b->setProperty("s17toggle", true);
  ui::kit::setButtonSmall(b);
  b->setCheckable(true);
  b->setChecked(true);
  return b;
}

}  // namespace

bool systemReducedMotion() {
#ifdef _WIN32
  BOOL animate = TRUE;
  if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0)) return !animate;
#endif
  return false;
}

EmapPage::EmapPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S17"));
  ui::kit::setThemedStyle(
      this, camera_settings::settingsStyle() +
                QStringLiteral(" QFrame[side=\"true\"] { background: {{pn}}; border: none; border-left: 1px solid {{ln}}; }"
                               " QFrame[colhead=\"true\"] { background: transparent; border: none; border-bottom: 1px solid {{ln}}; }"
                               " QFrame[colhead=\"true\"] QLabel { background: transparent; }"
                               " QListWidget[s17list=\"true\"] { background: transparent; border: none; outline: none; }"
                               " QPushButton[s17toggle=\"true\"]:checked { background: {{acb}}; border: 1px solid {{ac}};"
                               " color: {{act}}; font-weight: 600; }"
                               " QFrame[overlay=\"true\"] { background: {{pn}}; border: 1px solid {{ln}}; border-radius: %1px; }"
                               " QFrame[overlay=\"true\"] QLabel { background: transparent; border: none; color: {{tx2}}; }"
                               " QFrame#S17-legend-cone { background: {{acb}}; border: 1px solid {{ac}}; border-radius: 0; }"
                               " QFrame#S17-05 { background: transparent; border: none; border-top: 1px solid {{ln}}; }"
                               " QWidget#S17-01-floors { background: {{bg}}; border: 1px solid {{ln2}}; border-radius: {{r-md}}; }"
                               " QFrame#S17-04 { background: {{pn}}; border: 1px solid {{ln3}}; border-radius: %2px; }"
                               " QFrame#S17-04[alert=\"true\"] { border-color: {{ev}}; }"
                               " QFrame#S17-04 QLabel { background: transparent; border: none; }"
                               " QWidget#S17-04-video { background: {{ch}}; }")
                    .arg(m::kRadiusMd)
                    .arg(m::kRadiusLg));
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildToolbar());
  col->addWidget(buildFailBand());
  auto* body = new QHBoxLayout;
  body->setSpacing(0);
  state_ = new ui::kit::ScreenState(buildMap(), this);
  state_->setObjectName(QStringLiteral("S17-state"));
  // 화면 전체(지역 · 카메라 불러오기) — 다시 시도 · 지역이 없으면 지역 · 그룹 열기
  connect(state_, &ui::kit::ScreenState::retryRequested, this, &EmapPage::reload);
  connect(state_, &ui::kit::ScreenState::actionRequested, this, [this] {
    emit intentRequested(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("region_group")}});
  });
  // 지도 판 안(평면도 오류 → 다시 시도 · 평면도 없음 → 편집 시작)
  map_state_->on_retry = [this] {
    image_failed_.clear();
    loadImage();
  };
  map_state_->on_action = [this] { setEditing(true); };
  body->addWidget(state_, 1);
  body->addWidget(buildSide());
  col->addLayout(body, 1);

  tick_ = new QTimer(this);
  tick_->setInterval(kTickMs);
  connect(tick_, &QTimer::timeout, this, [this] {
    refreshCanvas();
    refreshLists();
  });
  tick_->start();
  if (deps_.session) {
    connect(deps_.session, &net::SessionManager::sseEvent, this, &EmapPage::onSse);
    connect(deps_.session, &net::SessionManager::stateChanged, this, [this] { refreshAll(); });
    // 서버 전환 뒤: 보류한 저장을 다시 보내고(실패 띠가 있으면 그대로 다시 시도) 상태를 다시 읽는다
    connect(deps_.session, &net::SessionManager::sessionRestored, this, [this] {
      if (!pending_.isEmpty() && !busy_) retry();
      if (!editing_) reload();
    });
  }
  clock_tick_ = new QTimer(this);
  clock_tick_->setInterval(1000);
  connect(clock_tick_, &QTimer::timeout, this, &EmapPage::refreshClock);
  // E-map 전용 선 아이콘(화면에 맞춤 · 다른 모니터) — 테마가 바뀌면 다시 칠한다
  auto paintIcons = [this] {
    auto& t = ui::ThemeManager::instance();
    const qreal dpr = devicePixelRatioF();
    zoom_in_->setIcon(QIcon(lineIcon(kIconPlus, m::kIconXs + 2, t.color(u"tx"), dpr)));
    zoom_out_->setIcon(QIcon(lineIcon(kIconMinus, m::kIconXs + 2, t.color(u"tx"), dpr)));
    zoom_fit_->setIcon(QIcon(lineIcon(kIconFit, m::kIconXs + 2, t.color(u"tx"), dpr)));
    detach_->setIcon(QIcon(lineIcon(kIconDetach, m::kIcon, t.color(u"tx2"), dpr)));
  };
  paintIcons();
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this, paintIcons] {
    paintIcons();
    refreshLists();
    refreshPreview();
  });
  refreshAll();
}

EmapPage::~EmapPage() { closeLive(); }

// ---------------------------------------------------------------- 구성

QWidget* EmapPage::buildToolbar() {
  auto* bar = new ui::kit::Toolbar(this);
  bar->setObjectName(QStringLiteral("S17-head"));
  auto* title = new QLabel(QStringLiteral("E-map"), bar);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  bar->addWidget(title);
  bar->addWidget(new ui::HelpButton(
      QStringLiteral("S17 E-map"),
      QStringLiteral("지역마다 올린 평면도 위에 카메라 위치 · 방향 · 상태를 보여 줍니다. 카메라를 누르면 미리보기, 그리드로 끌면 "
                     "라이브 칸에 놓입니다."),
      QStringLiteral("창 › E-map 으로 별도 창에 띄워 다른 모니터에 상시 둘 수 있습니다. 보이는 카메라는 내 라이브 권한 안의 "
                     "것뿐입니다. 지도는 지역 · 그룹의 지역 계층과 같습니다."),
      bar));
  path_ = health::mutedLabel(QString(), bar);
  path_->setObjectName(QStringLiteral("S17-01-path"));
  bar->addWidget(path_);
  up_ = ui::kit::ghostButton(QStringLiteral("상위 지역"), bar);
  up_->setObjectName(QStringLiteral("S17-01-up"));
  ui::kit::setButtonSmall(up_);
  connect(up_, &QPushButton::clicked, this, [this] {
    if (const Region* r = index_.find(map_); r && index_.find(r->parent)) openMap(r->parent);
  });
  bar->addWidget(up_);
  floors_ = new QWidget(bar);
  floors_->setObjectName(QStringLiteral("S17-01-floors"));
  floors_->setAccessibleName(QStringLiteral("층"));
  floors_->setAttribute(Qt::WA_StyledBackground);  // 캔버스 .seg: bg 바탕 · ln2 테두리 · 안쪽 2
  floors_box_ = new QHBoxLayout(floors_);
  floors_box_->setContentsMargins(m::kSpace2xs, m::kSpace2xs, m::kSpace2xs, m::kSpace2xs);
  floors_box_->setSpacing(m::kSpace2xs);
  bar->addWidget(floors_);
  plan_chip_ = camera_settings::chipLabel(QStringLiteral("S17-01-plan"), bar);
  bar->addWidget(plan_chip_);
  bar->addStretch();
  cones_btn_ = toggle(QStringLiteral("시야각"), QStringLiteral("S17-01-cones"), bar);
  connect(cones_btn_, &QPushButton::toggled, this, [this](bool on) {
    cones_ = on;
    refreshCanvas();
  });
  bar->addWidget(cones_btn_);
  blink_btn_ = toggle(QStringLiteral("이벤트 깜박임"), QStringLiteral("S17-01-blink"), bar);
  connect(blink_btn_, &QPushButton::toggled, this, [this](bool on) {
    blink_ = on;
    refreshCanvas();
  });
  bar->addWidget(blink_btn_);
  bar->addSeparator();
  // [편집] 고스트 — 켜면 "편집 중"(켬 모양). 끄면 편집을 끝낸다(바꾼 것이 있으면 버리고 10초 되돌리기)
  edit_btn_ = ui::kit::ghostButton(QStringLiteral("편집"), bar);
  edit_btn_->setObjectName(QStringLiteral("S17-05-edit"));
  edit_btn_->setProperty("s17toggle", true);
  edit_btn_->setCheckable(true);
  connect(edit_btn_, &QPushButton::clicked, this, [this](bool on) {
    if (on)
      setEditing(true);
    else
      dropDraft(false);
  });
  bar->addWidget(edit_btn_);
  // 별도 창으로 분리(캔버스 링크 → MultiMonitor) — 창 배치(monitors.arrange, S3)를 열어 E-map 창을 둘 모니터를 고른다
  detach_ = ui::kit::ghostButton(QString(), bar);
  detach_->setObjectName(QStringLiteral("S17-detach"));
  detach_->setAccessibleName(QStringLiteral("별도 창으로 분리"));
  detach_->setToolTip(QStringLiteral("별도 창으로 분리"));
  detach_->setFixedSize(m::kControl + 2, m::kControl + 2);
  detach_->setIconSize(QSize(m::kIcon, m::kIcon));
  connect(detach_, &QPushButton::clicked, this, [this] {
    emit intentRequested(QStringLiteral("monitors.arrange"), {{QStringLiteral("window"), QStringLiteral("emap")}});
  });
  bar->addWidget(detach_);
  status_ = camera_settings::chipLabel(QStringLiteral("S17-05-status"), bar);
  bar->addWidget(status_);
  return bar;
}

QWidget* EmapPage::buildFailBand() {
  fail_band_ = new QFrame(this);
  fail_band_->setObjectName(QStringLiteral("S17-failed"));
  fail_band_->setProperty("strip", QStringLiteral("bad"));
  fail_band_->setAttribute(Qt::WA_StyledBackground);
  fail_band_->setAccessibleName(QStringLiteral("저장 실패"));
  auto* row = new QHBoxLayout(fail_band_);
  row->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  row->setSpacing(m::kSpaceMd + 2);
  auto* head_box = new QHBoxLayout;
  head_box->setSpacing(m::kSpaceXs);
  auto* head_icon = new QLabel(fail_band_);
  head_icon->setObjectName(QStringLiteral("S17-failed-icon"));
  head_icon->setProperty("statusIcon", int(Status::Offline));  // ✕ 기호(x-circle-fill) · rect — 테마가 바뀌면 다시 칠한다
  head_box->addWidget(head_icon);
  auto* head = new QLabel(QStringLiteral("저장 실패"), fail_band_);
  head->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  health::setTone(head, Tone::Bad);
  head_box->addWidget(head);
  row->addLayout(head_box);
  fail_text_ = health::mutedLabel(QString(), fail_band_);
  fail_text_->setObjectName(QStringLiteral("S17-failed-text"));
  fail_text_->setTextFormat(Qt::PlainText);  // 서버 글이 든다
  fail_text_->setFont(ui::uiFont(m::kTextSm));
  row->addWidget(fail_text_);
  row->addWidget(new ui::HelpButton(
      QStringLiteral("E-map 저장 실패"),
      QStringLiteral("평면도 · 카메라 배치가 서버에 반영되지 않았습니다. 다른 PC 의 E-map 에는 아직 이전 배치가 보입니다."),
      QStringLiteral("편집 내용은 이 화면에 남아 있으니 다시 시도하거나 버립니다. 여러 요청으로 나뉜 저장(평면도 · 카메라 위치 · "
                     "방향)은 성공한 것까지 반영되어 있고, 다시 시도하면 남은 것부터 보냅니다."),
      fail_band_));
  row->addStretch(1);
  auto* retry = ui::kit::secondaryButton(QStringLiteral("다시 시도"), fail_band_);
  retry->setObjectName(QStringLiteral("S17-retry"));
  retry_btn_ = retry;
  connect(retry, &QPushButton::clicked, this, &EmapPage::retry);
  row->addWidget(retry);
  auto* discard = ui::kit::ghostButton(QStringLiteral("변경 버리기"), fail_band_);
  discard->setObjectName(QStringLiteral("S17-discard"));
  connect(discard, &QPushButton::clicked, this, &EmapPage::discard);
  row->addWidget(discard);
  fail_band_->hide();
  return fail_band_;
}

QWidget* EmapPage::buildMap() {
  // 지도 틀은 둘레 14px(캔버스 padding 14) 안에 — 틀 모양(ch · ln · 둥근 8)은 판이 그린다
  auto* holder = new QWidget;
  holder->setObjectName(QStringLiteral("S17-01-holder"));
  auto* hl = new QVBoxLayout(holder);
  const int pad = m::kSpaceLg + 2;
  hl->setContentsMargins(pad, pad, pad, pad);
  canvas_ = new EmapCanvas(holder);
  hl->addWidget(canvas_);
  canvas_->installEventFilter(this);
  map_state_ = new MapStateView(canvas_);
  connect(canvas_, &EmapCanvas::hotspotDrawn, this, [this](const QRectF& r) {
    const QString region = region_box_->currentData().toString();
    if (!region.isEmpty()) setHotspot(region, r);
    setDrawing(false);
  });
  connect(canvas_, &EmapCanvas::cameraClicked, this, [this](const QString& id) {
    if (editing_) {
      edit_camera_ = id;
      canvas_->setSelected(id);
      refreshEditPanel();
      return;
    }
    selectCamera(id);
  });
  connect(canvas_, &EmapCanvas::hotspotClicked, this, &EmapPage::openMap);
  connect(canvas_, &EmapCanvas::backgroundClicked, this, &EmapPage::closePreview);
  connect(canvas_, &EmapCanvas::cameraMoved, this, &EmapPage::placeCamera);
  // 부채꼴 손잡이(S17-05) — 끄는 대로 초안에 넣고 편집 칸 숫자도 맞춘다
  connect(canvas_, &EmapCanvas::coneEdited, this, [this](const QString& id, const Cone& cone) {
    setCone(id, cone);
    refreshEditPanel();
  });
  connect(canvas_, &EmapCanvas::camerasDropped, this, [this](const QStringList& ids, QPointF pos) {
    // 여러 대를 함께 놓으면 오른쪽으로 조금씩 비켜 놓는다
    for (int i = 0; i < ids.size(); ++i) placeCamera(ids[i], QPointF(std::min(1.0, pos.x() + 0.03 * i), pos.y()));
  });

  // 범례(S17-01~04 지도 읽기) — 왼쪽 아래
  legend_ = new QFrame(canvas_);
  legend_->setObjectName(QStringLiteral("S17-legend"));
  legend_->setProperty("overlay", true);
  legend_->setAttribute(Qt::WA_StyledBackground);
  auto* lrow = new QHBoxLayout(legend_);
  lrow->setContentsMargins(m::kSpaceMd + 2, m::kSpaceXs, m::kSpaceMd + 2, m::kSpaceXs);
  lrow->setSpacing(m::kSpaceLg);
  // 기호 + 글자 한 묶음씩(캔버스: ● 정상 · ! 이벤트 · ✕ 끊김 · ▭ 시야각) — 알람(◆)은 처리 안 된 알람
  auto item = [&](QWidget* mark, const QString& text) {
    auto* box = new QHBoxLayout;
    box->setSpacing(m::kSpaceXs);
    box->addWidget(mark);
    auto* t = new QLabel(text, legend_);
    t->setFont(ui::uiFont(m::kTextXs));
    box->addWidget(t);
    lrow->addLayout(box);
  };
  for (Status s : {Status::Ok, Status::Event, Status::Offline, Status::Alarm}) {
    auto* icon = new QLabel(legend_);
    icon->setProperty("statusIcon", int(s));
    item(icon, statusName(s));
  }
  auto* swatch = new QFrame(legend_);
  swatch->setObjectName(QStringLiteral("S17-legend-cone"));
  swatch->setAttribute(Qt::WA_StyledBackground);
  swatch->setFixedSize(m::kIcon - 2, m::kSpaceMd);
  item(swatch, QStringLiteral("시야각"));
  lrow->addWidget(new ui::HelpButton(
      QStringLiteral("S17-01~04 지도 읽기"),
      QStringLiteral("원 = 카메라, 부채꼴 = 방향과 시야각입니다. 이벤트 · 알람이면 원 둘레 고리가 깜박이고 부채꼴이 주황 · "
                     "빨강이 됩니다."),
      QStringLiteral("카메라를 누르면 미리보기(S17-04), 그리드로 끌면 라이브 칸에 놓입니다. 점선 영역은 하위 지역(S17-03)이라 "
                     "누르면 그 지역 지도로 들어갑니다. 휠 또는 + − 로 확대합니다. 깜박임은 끌 수 있고, 시스템 동작 줄이기 "
                     "설정이면 깜박이지 않습니다(고리는 그대로 보입니다)."),
      legend_));

  zoom_box_ = new QWidget(canvas_);
  zoom_box_->setObjectName(QStringLiteral("S17-01-zoom"));
  auto* zcol = new QVBoxLayout(zoom_box_);
  zcol->setContentsMargins(0, 0, 0, 0);
  zcol->setSpacing(m::kSpaceXs);
  auto zoomButton = [&](const QString& text, const QString& name, const QString& tip, auto fn) {
    auto* b = ui::kit::secondaryButton(text, zoom_box_);
    b->setObjectName(name);
    b->setAccessibleName(tip);
    b->setToolTip(tip);
    b->setFixedSize(m::kControl + 2, m::kControl + 2);
    b->setIconSize(QSize(m::kIconXs + 2, m::kIconXs + 2));
    connect(b, &QPushButton::clicked, this, fn);
    zcol->addWidget(b);
    return b;
  };
  // 캔버스 zoomIn · zoomOut · zoomFit: ± 0.25 (0.75 ~ 2), 맞춤 = 1. 기호는 선 아이콘(테마 색)
  zoom_in_ = zoomButton(QString(), QStringLiteral("S17-01-zoom-in"), QStringLiteral("확대"), [this] { canvas_->zoomIn(); });
  zoom_out_ = zoomButton(QString(), QStringLiteral("S17-01-zoom-out"), QStringLiteral("축소"), [this] { canvas_->zoomOut(); });
  zoom_fit_ = zoomButton(QString(), QStringLiteral("S17-01-zoom-fit"), QStringLiteral("화면에 맞춤"),
                         [this] { canvas_->zoomFit(); });

  buildPreview(canvas_);
  return holder;
}

QWidget* EmapPage::buildPreview(QWidget* parent) {
  preview_ = new QFrame(parent);
  preview_->setObjectName(QStringLiteral("S17-04"));
  preview_->setAttribute(Qt::WA_StyledBackground);
  preview_->setFixedWidth(kPreviewWidth);
  auto* col = new QVBoxLayout(preview_);
  col->setContentsMargins(1, 1, 1, 1);
  col->setSpacing(0);
  auto* stage = new QWidget(preview_);
  stage->setFixedHeight(kPreviewVideo);
  auto* stack = new QVBoxLayout(stage);
  stack->setContentsMargins(0, 0, 0, 0);
  preview_video_ = new video::VideoWidget(stage);
  preview_video_->setObjectName(QStringLiteral("S17-04-stream"));
  preview_video_->hide();
  stack->addWidget(preview_video_);
  // 영상 자리 글(영상 없음 · 신호 없음) — 끊김이면 ✕ 기호 아이콘을 앞에(캔버스 "✕ 신호 없음")
  preview_placeholder_ = new QWidget(stage);
  preview_placeholder_->setObjectName(QStringLiteral("S17-04-video"));
  preview_placeholder_->setAttribute(Qt::WA_StyledBackground);
  auto* prow = new QHBoxLayout(preview_placeholder_);
  prow->setSpacing(m::kSpaceXs);
  prow->addStretch(1);
  preview_placeholder_icon_ = new QLabel(preview_placeholder_);
  preview_placeholder_icon_->setObjectName(QStringLiteral("S17-04-video-icon"));
  preview_placeholder_icon_->setProperty("statusIcon", int(Status::Offline));
  prow->addWidget(preview_placeholder_icon_);
  preview_placeholder_text_ = new QLabel(preview_placeholder_);
  preview_placeholder_text_->setObjectName(QStringLiteral("S17-04-video-text"));
  preview_placeholder_text_->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  prow->addWidget(preview_placeholder_text_);
  prow->addStretch(1);
  stack->addWidget(preview_placeholder_);
  // 영상 위 띠(캔버스: 이름 · 시각, 영상 고정색 vov · vtx — 테마와 무관)
  auto* bar = new QWidget(stage);
  bar->setObjectName(QStringLiteral("S17-04-bar"));
  bar->setAttribute(Qt::WA_StyledBackground);
  QColor vov = ui::videoColor(u"vov");
  bar->setStyleSheet(QStringLiteral("QWidget#S17-04-bar { background: %1; } QWidget#S17-04-bar QLabel { color: %2; }")
                         .arg(vov.name(QColor::HexArgb), ui::videoColor(u"vtx").name()));
  auto* brow = new QHBoxLayout(bar);
  brow->setContentsMargins(m::kSpaceSm, m::kSpaceXs, m::kSpaceSm, m::kSpaceXs);
  brow->setSpacing(m::kSpaceSm);
  preview_name_ = new QLabel(bar);
  preview_name_->setObjectName(QStringLiteral("S17-04-name"));
  preview_name_->setFont(ui::uiFont(m::kTextXs, QFont::DemiBold));
  brow->addWidget(preview_name_, 1);
  preview_clock_ = new QLabel(bar);
  preview_clock_->setObjectName(QStringLiteral("S17-04-clock"));
  QFont mono = ui::monoFont(m::kTextXs);
  ui::setTabularNumbers(mono);
  preview_clock_->setFont(mono);
  brow->addWidget(preview_clock_);
  bar->setGeometry(0, 0, kPreviewWidth - 2, bar->sizeHint().height());
  bar->raise();
  col->addWidget(stage);
  auto* body = new QVBoxLayout;
  body->setContentsMargins(m::kSpaceMd + 2, m::kSpaceMd, m::kSpaceMd + 2, m::kSpaceMd);
  body->setSpacing(m::kSpaceSm);
  // 상태 줄: 기호 아이콘 + 글(캔버스 "! 모션 감지 14:32:07 · 미확인" · "✕ 연결 끊김" · "● 정상")
  auto* srow = new QHBoxLayout;
  srow->setSpacing(m::kSpaceXs);
  preview_status_icon_ = new QLabel(preview_);
  preview_status_icon_->setObjectName(QStringLiteral("S17-04-status-icon"));
  preview_status_icon_->setProperty("statusIcon", int(Status::Ok));
  srow->addWidget(preview_status_icon_);
  preview_status_ = new QLabel(preview_);
  preview_status_->setObjectName(QStringLiteral("S17-04-status"));
  preview_status_->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  srow->addWidget(preview_status_, 1);
  body->addLayout(srow);
  auto* row = new QHBoxLayout;
  row->setSpacing(m::kSpaceSm);
  preview_live_ = ui::kit::secondaryButton(QStringLiteral("라이브"), preview_);
  preview_live_->setObjectName(QStringLiteral("S17-04-live"));
  ui::kit::setButtonSmall(preview_live_);
  preview_live_->setToolTip(QStringLiteral("라이브 그리드에서 이 카메라를 고릅니다"));
  connect(preview_live_, &QPushButton::clicked, this, [this] {
    if (!preview_camera_.isEmpty())
      emit intentRequested(QStringLiteral("live.focusCamera"), {{QStringLiteral("camera"), preview_camera_}});
  });
  row->addWidget(preview_live_);
  preview_playback_ = ui::kit::secondaryButton(QStringLiteral("재생"), preview_);
  preview_playback_->setObjectName(QStringLiteral("S17-04-playback"));
  ui::kit::setButtonSmall(preview_playback_);
  preview_playback_->setToolTip(QStringLiteral("이벤트가 있으면 그 5초 전부터, 없으면 1분 전부터 재생합니다"));
  connect(preview_playback_, &QPushButton::clicked, this, [this] {
    if (preview_camera_.isEmpty()) return;
    const qint64 at = book_.eventAt(preview_camera_, now());
    emit intentRequested(QStringLiteral("playback.open"),
                         {{QStringLiteral("cameras"), QStringList{preview_camera_}},
                          {QStringLiteral("at_us"), at > 0 ? at - kPlaybackLeadUs : now() - 60'000'000}});
  });
  row->addWidget(preview_playback_);
  row->addStretch(1);
  auto* close = ui::kit::ghostButton(QString(), preview_);
  close->setIcon(ui::themedIcon(QStringLiteral("x")));
  close->setIconSize(QSize(m::kIconXs + 2, m::kIconXs + 2));
  close->setObjectName(QStringLiteral("S17-04-close"));
  close->setAccessibleName(QStringLiteral("미리보기 닫기"));
  close->setToolTip(QStringLiteral("미리보기 닫기"));
  close->setFixedSize(m::kControlSmall + 2, m::kControlSmall + 2);
  connect(close, &QPushButton::clicked, this, &EmapPage::closePreview);
  row->addWidget(close);
  body->addLayout(row);
  col->addLayout(body);
  preview_->hide();
  return preview_;
}

QWidget* EmapPage::buildSide() {
  auto* side = new QFrame(this);
  side->setObjectName(QStringLiteral("S17-02"));
  side->setProperty("side", true);
  side->setAttribute(Qt::WA_StyledBackground);
  side->setMinimumWidth(250);
  side->setMaximumWidth(320);
  auto* col = new QVBoxLayout(side);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);

  // 하위 지역(S17-03) — 평면도가 없는 지도(캠퍼스 보기)이거나 핫스팟이 덮지 않은 하위가 있을 때 목록으로도 연다
  sub_box_ = new QWidget(side);
  sub_box_->setObjectName(QStringLiteral("S17-03"));
  auto* scol = new QVBoxLayout(sub_box_);
  scol->setContentsMargins(0, 0, 0, 0);
  scol->setSpacing(0);
  auto* shead = new QFrame(sub_box_);
  shead->setProperty("colhead", true);
  shead->setFixedHeight(m::kToolbar + 4);
  auto* srow = new QHBoxLayout(shead);
  srow->setContentsMargins(m::kSpaceLg, 0, m::kSpaceLg, 0);
  srow->setSpacing(m::kSpaceMd);
  auto* stitle = new QLabel(QStringLiteral("하위 지역"), shead);
  stitle->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  srow->addWidget(stitle);
  sub_count_ = health::mutedLabel(QString(), shead);
  sub_count_->setObjectName(QStringLiteral("S17-03-count"));
  sub_count_->setFont(ui::uiFont(m::kTextSm));
  srow->addWidget(sub_count_);
  srow->addStretch(1);
  srow->addWidget(new ui::HelpButton(QStringLiteral("S17-03 하위 지역"),
                                     QStringLiteral("이 지역 아래 지역의 지도입니다. 누르면 그 지도로 들어갑니다."),
                                     QStringLiteral("평면도 위 점선 영역(핫스팟) · 건물 상자와 같습니다. 숫자는 하위를 포함한 "
                                                    "카메라 수와 그중 이벤트 · 알람 중인 수입니다."),
                                     shead));
  scol->addWidget(shead);
  sub_list_ = makeList(new CameraList, QStringLiteral("S17-03-list"), QStringLiteral("하위 지역"), sub_box_);
  sub_list_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
  connect(sub_list_, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) {
    const QString id = it->data(kIdRole).toString();
    QMetaObject::invokeMethod(this, [this, id] { openMap(id); }, Qt::QueuedConnection);  // 목록을 다시 채우므로 미룬다
  });
  scol->addWidget(sub_list_);
  col->addWidget(sub_box_);

  auto* head = new QFrame(side);
  head->setObjectName(QStringLiteral("S17-02-head"));
  cam_head_ = head;
  head->setProperty("colhead", true);
  head->setFixedHeight(m::kToolbar + 4);
  auto* row = new QHBoxLayout(head);
  row->setContentsMargins(m::kSpaceLg, 0, m::kSpaceLg, 0);
  row->setSpacing(m::kSpaceMd);
  list_title_ = new QLabel(QStringLiteral("이 지역 카메라"), head);
  list_title_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  row->addWidget(list_title_);
  list_count_ = health::mutedLabel(QString(), head);
  list_count_->setObjectName(QStringLiteral("S17-02-count"));
  list_count_->setFont(ui::uiFont(m::kTextSm));
  row->addWidget(list_count_);
  row->addStretch(1);
  row->addWidget(new ui::HelpButton(
      QStringLiteral("S17-02 이 지역 카메라"),
      QStringLiteral("누르면 지도에서 그 카메라를 고르고 미리보기를 엽니다. 그리드로 끌어 놓을 수도 있습니다."),
      QStringLiteral("평면도가 없는 지역도 이 목록은 그대로 동작합니다. 상태는 색과 함께 기호로도 표시합니다(정상 원 · 이벤트 "
                     "깃발 · 끊김 X · 알람 마름모 — 범례와 같음). 지도에 아직 놓이지 않은 카메라는 '지도에 없음' 으로 보이고, 편집에서 지도로 끌어 놓습니다."),
      head));
  col->addWidget(head);
  cam_list_ = makeList(new CameraList, QStringLiteral("S17-02-list"), QStringLiteral("이 지역 카메라"), side);
  cam_list_->setDragEnabled(true);
  cam_list_->setDragDropMode(QAbstractItemView::DragOnly);
  connect(cam_list_, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) {
    const QString id = it->data(kIdRole).toString();
    if (editing_) {
      edit_camera_ = id;
      canvas_->setSelected(id);
      refreshEditPanel();
      return;
    }
    // 미리보기는 목록을 다시 채운다 — 클릭을 보내는 중인 행을 지우지 않게 이벤트 뒤로 미룬다
    QMetaObject::invokeMethod(this, [this, id] { selectCamera(id); }, Qt::QueuedConnection);
  });
  cam_list_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
  col->addWidget(cam_list_);
  col->addWidget(buildEditPanel(side));
  col->addStretch(1);  // 캔버스: 목록 · 편집 칸은 위에서부터, 남는 자리는 아래
  return side;
}

QWidget* EmapPage::buildEditPanel(QWidget* parent) {
  edit_panel_ = new QFrame(parent);
  edit_panel_->setObjectName(QStringLiteral("S17-05"));
  auto* col = new QVBoxLayout(edit_panel_);
  col->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  col->setSpacing(m::kSpaceMd);
  auto* head = new QHBoxLayout;
  auto* title = new QLabel(QStringLiteral("편집"), edit_panel_);
  title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  head->addWidget(title);
  head->addWidget(new ui::HelpButton(
      QStringLiteral("S17-05 E-map 편집"),
      QStringLiteral("평면도를 올리고, 카메라를 끌어 놓고, 방향 · 시야각 · 거리를 맞춥니다."),
      QStringLiteral("camera.manage 권한이 필요합니다. 트리 · 목록에서 카메라를 지도로 끌면 배치, 원을 끌면 이동합니다. "
                     "카메라를 누르면 아래 칸에서 방향 · 시야각 · 거리를 바꿉니다. 평면도는 PNG · SVG, 20 MB 이하입니다. "
                     "[하위 지역 그리기]를 켜고 판에서 영역을 끌면 위 칸에서 고른 하위 지역의 영역이 됩니다. "
                     "저장하면 다른 PC 의 E-map 에도 반영됩니다. 저장 실패 시 편집 내용은 남고 다시 저장할 수 있습니다. "
                     "[취소] · [편집 중] 으로 끝내면 바꾼 내용은 버려지고 10초 안에 되돌릴 수 있습니다."),
      edit_panel_));
  head->addStretch(1);
  col->addLayout(head);
  image_btn_ = ui::kit::secondaryButton(QStringLiteral("평면도 바꾸기"), edit_panel_);
  image_btn_->setObjectName(QStringLiteral("S17-05-image"));
  image_btn_->setStyleSheet(QStringLiteral("text-align: left;"));
  connect(image_btn_, &QPushButton::clicked, this, [this] {
    const QString path = deps_.pick_file
                             ? deps_.pick_file(this)
                             : QFileDialog::getOpenFileName(this, QStringLiteral("평면도 고르기"), QString(),
                                                            QStringLiteral("평면도 (*.png *.svg)"));
    if (!path.isEmpty()) loadPlanFile(path);
  });
  col->addWidget(image_btn_);
  image_error_ = new QLabel(edit_panel_);
  image_error_->setObjectName(QStringLiteral("S17-05-image-error"));
  image_error_->setWordWrap(true);
  image_error_->setFont(ui::uiFont(m::kTextSm));
  health::setTone(image_error_, Tone::Bad);
  image_error_->hide();
  col->addWidget(image_error_);
  // 하위 지역 그리기 — 켜면 판에서 영역을 끈다. 영역은 고른 하위 지역(S17-05-region)의 핫스팟이 된다.
  draw_btn_ = ui::kit::secondaryButton(QStringLiteral("하위 지역 그리기"), edit_panel_);
  draw_btn_->setObjectName(QStringLiteral("S17-05-draw"));
  draw_btn_->setProperty("s17toggle", true);
  draw_btn_->setCheckable(true);
  draw_btn_->setStyleSheet(QStringLiteral("text-align: left;"));
  connect(draw_btn_, &QPushButton::clicked, this, &EmapPage::setDrawing);
  col->addWidget(draw_btn_);
  region_box_ = new QComboBox(edit_panel_);
  region_box_->setObjectName(QStringLiteral("S17-05-region"));
  region_box_->setAccessibleName(QStringLiteral("그릴 하위 지역"));
  region_box_->setFixedHeight(m::kControl);
  col->addWidget(region_box_);
  auto* hint = health::mutedLabel(QStringLiteral("카메라를 트리 · 목록에서 지도로 끌어 놓기"), edit_panel_);
  hint->setFont(ui::uiFont(m::kTextSm));
  hint->setWordWrap(true);
  col->addWidget(hint);
  edit_target_ = health::mutedLabel(QString(), edit_panel_);
  edit_target_->setObjectName(QStringLiteral("S17-05-target"));
  edit_target_->setFont(ui::uiFont(m::kTextSm));
  col->addWidget(edit_target_);
  auto spin = [&](const QString& label, const QString& name, int lo, int hi, const QString& suffix) {
    auto* row = new QHBoxLayout;
    row->addWidget(camera_settings::fieldLabel(label, edit_panel_));
    row->addStretch(1);
    auto* s = new QSpinBox(edit_panel_);
    s->setObjectName(name);
    s->setRange(lo, hi);
    s->setSuffix(suffix);
    s->setFixedHeight(m::kControl);
    row->addWidget(s);
    col->addLayout(row);
    connect(s, &QSpinBox::valueChanged, this, [this] {
      if (filling_ || edit_camera_.isEmpty()) return;
      setCone(edit_camera_, Cone{double(dir_->value()), double(fov_->value()), range_->value() / 100.0});
    });
    return s;
  };
  dir_ = spin(QStringLiteral("방향"), QStringLiteral("S17-05-dir"), 0, 359, QStringLiteral("°"));
  dir_->setWrapping(true);
  fov_ = spin(QStringLiteral("시야각"), QStringLiteral("S17-05-fov"), 5, 360, QStringLiteral("°"));
  range_ = spin(QStringLiteral("거리"), QStringLiteral("S17-05-range"), 1, 100, QStringLiteral("%"));
  auto* buttons = new QHBoxLayout;
  buttons->addStretch(1);
  cancel_ = ui::kit::secondaryButton(QStringLiteral("취소"), edit_panel_);
  cancel_->setObjectName(QStringLiteral("S17-05-cancel"));
  connect(cancel_, &QPushButton::clicked, this, [this] { dropDraft(false); });
  buttons->addWidget(cancel_);
  save_ = ui::kit::primaryButton(QStringLiteral("저장"), edit_panel_);
  save_->setObjectName(QStringLiteral("S17-05-save"));
  connect(save_, &QPushButton::clicked, this, &EmapPage::save);
  buttons->addWidget(save_);
  col->addLayout(buttons);
  edit_panel_->hide();
  return edit_panel_;
}

// ---------------------------------------------------------------- 불러오기

void EmapPage::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  if (!loaded_ && waiting_ == 0) reload();
}

void EmapPage::reload() {
  if (!deps_.rest) return;
  const int gen = ++generation_;
  waiting_ = 3;
  ++tries_;
  if (!loaded_) state_->showLoading(QStringLiteral("지도 불러오는 중…"));
  QPointer<EmapPage> self(this);
  auto done = [self, gen](net::ApiResult* slot) {
    return [self, gen, slot](net::ApiResult r) {
      if (!self || gen != self->generation_) return;
      *slot = std::move(r);
      if (--self->waiting_ == 0) self->finishLoad();
    };
  };
  deps_.rest->get(kRegions, done(&load_regions_));
  deps_.rest->get(kCameras, done(&load_cameras_));
  deps_.rest->get(kMaps, done(&load_maps_));
  // 상태는 따로 온다 — 늦거나 없어도(알람은 2단계) 지도는 그린다
  const qint64 from = now() - kEventHoldUs;
  deps_.rest->get(QStringLiteral("/api/v1/events?from=%1&limit=500").arg(from), [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_ || !r.ok) return;
    self->book_.setEvents(r.body);
    self->refreshCanvas();
    self->refreshLists();
    self->refreshPreview();
  });
  deps_.rest->get(kAlarms, [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_ || !r.ok) return;
    self->book_.setAlarms(r.body);
    self->refreshCanvas();
    self->refreshLists();
    self->refreshPreview();
  });
}

void EmapPage::finishLoad() {
  for (const net::ApiResult* r : {&load_regions_, &load_cameras_}) {
    const Probe probe = ui::kit::classifyProbe(*r);
    if (probe == Probe::Available) continue;
    const QStringList endpoints{r == &load_regions_ ? QStringLiteral("GET /api/v1/regions")
                                                    : QStringLiteral("GET /api/v1/cameras")};
    if (probe == Probe::Error)
      state_->showError(QStringLiteral("%1 · 시도 %2회").arg(failReason(*r)).arg(tries_));
    else
      ui::kit::applyProbe(state_, probe, *r, endpoints, QStringLiteral("LIVE"));
    load_failed_ = true;
    refreshAll();
    return;
  }
  tries_ = 0;
  load_failed_ = false;
  region_list_ = region_group::regionsFromJson(load_regions_.body);
  index_ = RegionIndex(region_list_);
  cameras_ = mapCamerasFromJson(load_cameras_.body);
  // PRD 는 GET /cameras 에 연결 상태를 약속하지 않는다 — 있으면 처음 상태로 쓰고, 그 뒤는 SSE camera_state
  if (load_cameras_.body.is_array())
    for (const json& c : load_cameras_.body)
      if (c.is_object() && c.value("conn_state", json()).is_string() && c.value("id", json()).is_string())
        book_.setConnState(qs(c["id"].get<std::string>()), qs(c["conn_state"].get<std::string>()));
  // 지도 API: 없으면(서버 준비 중) 위치만 PRD 열로 보이고 평면도 · 부채꼴 · 핫스팟은 쓰지 않는다
  maps_ok_ = load_maps_.ok;
  plans_ = maps_ok_ ? plansFromJson(load_maps_.body) : QMap<QString, Plan>();
  loaded_ = true;

  QString target = pending_map_.isEmpty() ? map_ : pending_map_;
  pending_map_.clear();
  if (!index_.find(target)) {
    const QStringList roots = index_.children(QString());
    target = roots.isEmpty() ? QString() : roots.first();
  }
  if (target != map_) {
    map_ = target;
    closePreview();
  }
  if (!pending_camera_.isEmpty()) {
    const QString cam = std::exchange(pending_camera_, QString());
    focusCamera(cam);
    return;
  }
  loadImage();
  refreshAll();
}

void EmapPage::loadImage() {
  const Plan* plan = plans_.contains(map_) ? &plans_[map_] : nullptr;
  if (!plan || !plan->has_image || images_.contains(map_) || image_loading_ == map_ || !deps_.rest) {
    refreshMapState();
    return;
  }
  image_loading_ = map_;
  ++image_tries_;
  refreshMapState();
  const QString id = map_;
  QPointer<EmapPage> self(this);
  deps_.rest->get(kMaps + QLatin1Char('/') + id + QStringLiteral("/image"), [self, id](net::ApiResult r) {
    if (!self) return;
    self->image_loading_.clear();
    QImage img;
    if (r.ok && r.body.is_object() && r.body.contains("data_base64") && r.body["data_base64"].is_string()) {
      const QByteArray bytes = QByteArray::fromBase64(QByteArray::fromStdString(r.body["data_base64"].get<std::string>()));
      QString type = r.body.contains("content_type") && r.body["content_type"].is_string()
                         ? qs(r.body["content_type"].get<std::string>())
                         : QString();
      img = decodePlan(bytes, type);
    }
    if (img.isNull()) {
      self->image_failed_ = id;
      self->fail_reason_image_ = r.ok ? QStringLiteral("이미지를 읽지 못함") : failReason(r);
    } else {
      self->images_.insert(id, img);
      self->image_failed_.clear();
      self->image_tries_ = 0;
    }
    if (id == self->map_) self->refreshAll();
  });
}

void EmapPage::onSse(const net::SseEvent& ev) {
  if (ev.event == QLatin1String("event")) {
    book_.addEvent(ev.data);
  } else if (ev.event == QLatin1String("camera_state")) {
    book_.applyCameraState(ev.data);
  } else if (ev.event == QLatin1String("alarm")) {
    book_.applyAlarm(ev.data);
  } else if (ev.event == QLatin1String("config_changed") || ev.event == QLatin1String("reset")) {
    // 다른 PC 의 저장 · 지역 바뀜 — 편집 중이면 초안을 지키려고 미룬다(저장 · 취소 뒤 다시 받는다)
    const QString table = ev.data.is_object() && ev.data.contains("table") && ev.data["table"].is_string()
                              ? qs(ev.data["table"].get<std::string>())
                              : QString();
    if (!editing_ && (table.isEmpty() || table == QLatin1String("cameras") || table == QLatin1String("regions") ||
                      table == QLatin1String("maps"))) {
      images_.remove(map_);
      reload();
    }
    return;
  } else {
    return;
  }
  refreshCanvas();
  refreshLists();
  refreshPreview();
}

// ---------------------------------------------------------------- 탐색

void EmapPage::openMap(QString map) {
  if (!loaded_) {
    pending_map_ = map;
    return;
  }
  if (map.isEmpty() || map == map_ || !index_.find(map)) {
    refreshAll();
    return;
  }
  if (editing_ && !draft_.empty()) {
    emit notice(QStringLiteral("편집 중인 지도가 있습니다 — 저장하거나 취소한 뒤 다른 지도로 옮깁니다"));
    return;
  }
  setEditing(false);
  map_ = map;
  closePreview();
  image_tries_ = 0;
  loadImage();
  refreshAll();
}

void EmapPage::focusCamera(QString id) {
  if (!loaded_) {
    pending_camera_ = id;
    return;
  }
  const MapCamera* c = camera(id);
  if (!c) {
    emit notice(QStringLiteral("이 카메라는 볼 권한이 없거나 없는 카메라입니다"));
    return;
  }
  const QString target = c->pos && index_.find(c->map) ? c->map : c->region;
  if (index_.find(target) && target != map_) {
    map_.clear();  // openMap 이 같은 지도로 보고 건너뛰지 않게
    openMap(target);
  }
  loadImage();
  refreshAll();
  selectCamera(id);
}

void EmapPage::selectCamera(QString id) {
  if (!camera(id)) return;
  if (preview_camera_ != id) closeLive();
  preview_camera_ = id;
  canvas_->setSelected(id);
  refreshLists();
  refreshPreview();
  openLive();
}

void EmapPage::closePreview() {
  closeLive();
  preview_camera_.clear();
  if (canvas_) canvas_->setSelected(editing_ ? edit_camera_ : QString());
  if (preview_) preview_->hide();
  if (clock_tick_) clock_tick_->stop();
  if (cam_list_) refreshLists();
}

void EmapPage::openLive() {
  if (!deps_.live || live_ || preview_camera_.isEmpty() || book_.status(preview_camera_, now()) == Status::Offline) return;
  live_ = deps_.live->open(preview_camera_, QSize(kPreviewWidth, kPreviewVideo) * devicePixelRatioF(), this);
  preview_video_->setPipeline(live_ ? live_->pipeline() : nullptr);
  refreshPreview();
}

void EmapPage::closeLive() {
  if (!live_) return;
  preview_video_->setPipeline(nullptr);
  if (deps_.live) deps_.live->close(live_);
  live_->deleteLater();
  live_ = nullptr;
}

// ---------------------------------------------------------------- 편집

bool EmapPage::canEdit() const { return !deps_.session || deps_.session->hasGlobalPermission(kCameraManage); }

bool EmapPage::switching() const {
  return deps_.session && deps_.session->state() == net::SessionManager::State::Reconnecting;
}

void EmapPage::setEditing(bool on) {
  if (on && (!canEdit() || !loaded_ || map_.isEmpty() || switching())) {
    refreshToolbar();
    return;
  }
  if (on == editing_) return refreshAll();
  editing_ = on;
  if (on) {
    closePreview();
  } else {
    edit_camera_.clear();
    image_error_->hide();
    canvas_->setSelected(QString());
    if (pending_.isEmpty()) {
      draft_ = {};
      draft_image_ = {};
    }
  }
  refreshAll();
}

void EmapPage::placeCamera(const QString& camera_id, QPointF pos) {
  if (!editing_ || busy_ || !camera(camera_id)) return;
  draft_.moved.insert(camera_id, QPointF(std::clamp(pos.x(), 0.0, 1.0), std::clamp(pos.y(), 0.0, 1.0)));
  edit_camera_ = camera_id;
  canvas_->setSelected(camera_id);
  refreshAll();
}

void EmapPage::setCone(const QString& camera_id, const Cone& cone) {
  if (!editing_ || busy_ || !maps_ok_ || !camera(camera_id)) return;
  draft_.cones.insert(camera_id, cone);
  refreshCanvas();
  refreshSaveState();
}

bool EmapPage::loadPlanFile(const QString& path) {
  auto fail = [this](const QString& why) {
    image_error_->setText(QStringLiteral("✕ ") + why);
    image_error_->show();
    emit notice(why);
    return false;
  };
  if (!editing_ || busy_) return false;
  if (!maps_ok_) return fail(QStringLiteral("평면도 올리기는 서버 준비 중입니다"));
  const QFileInfo info(path);
  if (!info.exists()) return fail(QStringLiteral("파일이 없습니다"));
  // 크기 먼저 — 큰 파일은 읽지 않고 거부한다
  if (info.size() > kMaxPlanBytes)
    return fail(QStringLiteral("20 MB 를 넘는 평면도는 올릴 수 없습니다(%1)").arg(megabytes(info.size())));
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return fail(QStringLiteral("파일을 열지 못했습니다"));
  const QByteArray bytes = f.readAll();
  const QString type = planType(info.fileName(), bytes.left(512));
  if (type.isEmpty()) return fail(QStringLiteral("PNG · SVG 만 올릴 수 있습니다"));
  const QImage img = decodePlan(bytes, type);
  if (img.isNull()) return fail(QStringLiteral("평면도 이미지를 읽지 못했습니다"));
  image_error_->hide();
  draft_.image = bytes;
  draft_.image_type = type;
  draft_image_ = img;
  refreshAll();
  return true;
}

void EmapPage::save() {
  if (!editing_ || busy_ || !deps_.rest || switching()) return;
  if (!pending_.isEmpty()) return retry();
  pending_ = saveOps(map_, draft_, plans_.contains(map_) ? &plans_[map_] : nullptr);
  if (pending_.isEmpty()) return setEditing(false);
  fail_reason_.clear();
  gone_ = false;
  plan_skipped_ = false;
  step();
}

void EmapPage::retry() {
  if (busy_ || pending_.isEmpty() || switching()) return;
  fail_reason_.clear();
  step();
}

void EmapPage::discard() { dropDraft(true); }

void EmapPage::dropDraft(bool and_reload) {
  if (busy_) return;
  const Draft saved = draft_;
  const QImage saved_image = draft_image_;
  const QString saved_map = map_;
  const int n = draft_.count();
  pending_.clear();
  fail_reason_.clear();
  gone_ = false;
  draft_ = {};
  draft_image_ = {};
  setEditing(false);
  if (and_reload) reload();
  if (n == 0) return;
  // 레이아웃 변경 규칙과 같이 확인 대신 10초 되돌리기 — 되돌리면 그 지도에서 편집을 다시 열고 초안을 놓는다
  QPointer<EmapPage> self(this);
  ui::kit::Toast::post(this, QStringLiteral("E-map 에서 바꾼 내용 %1건을 버렸습니다").arg(n),
                       [self, saved, saved_image, saved_map] {
                         if (!self || self->busy_ || self->editing_) return;
                         self->openMap(saved_map);
                         self->setEditing(true);
                         if (!self->editing_ || self->map_ != saved_map) return;
                         self->draft_ = saved;
                         self->draft_image_ = saved_image;
                         self->refreshAll();
                       });
}

void EmapPage::setDrawing(bool on) {
  if (on && (!editing_ || busy_ || !maps_ok_ || region_box_->count() == 0)) on = false;
  canvas_->setDrawMode(on);
  draw_btn_->setChecked(canvas_->drawMode());
}

void EmapPage::setHotspot(const QString& region, const QRectF& rect) {
  if (!editing_ || busy_ || !maps_ok_ || !index_.find(region) || index_.find(region)->parent != map_) return;
  draft_.hotspots.insert(region, rect.normalized() & QRectF(0, 0, 1, 1));
  refreshAll();
}

void EmapPage::refreshClock() {
  if (preview_clock_) preview_clock_->setText(ui::kit::formatTime(now(), ui::kit::TimeFormat::Time));
}

void EmapPage::step() {
  if (pending_.isEmpty()) {
    busy_ = false;
    if (!plan_skipped_) saved_at_ = QDateTime::currentDateTime();
    if (!draft_.image.isEmpty()) images_.insert(map_, draft_image_);  // 다시 받지 않고 올린 것을 그대로 쓴다
    draft_ = {};
    draft_image_ = {};
    setEditing(false);
    reload();
    return;
  }
  busy_ = true;
  refreshAll();
  const Op op = pending_.first();
  QPointer<EmapPage> self(this);
  deps_.rest->request(op.method, op.path, op.body.is_null() ? std::nullopt : std::optional<json>(op.body),
                      [self, path = op.path](net::ApiResult r) {
                        if (!self) return;
                        if (r.ok) {
                          self->pending_.removeFirst();
                          return self->step();
                        }
                        if (path.endsWith(QStringLiteral("/image")) && ui::kit::classifyProbe(r) == Probe::ServerPending) {
                          // 평면도 경로만 서버에 없다 — 그 부분만 빼고 나머지(위치 · 방향)는 저장한다
                          self->image_pending_ = true;
                          self->pending_.removeFirst();
                          self->plan_skipped_ = self->pending_.isEmpty();  // 평면도가 첫 요청 — 남은 것이 없으면 저장된 것이 없다
                          self->draft_.image.clear();
                          ui::kit::Toast::post(self, QStringLiteral("평면도 올리기는 서버 준비 중입니다(PUT /api/v1/maps/{id}/image) — "
                                                                    "카메라 위치 · 방향은 저장합니다"));
                          return self->step();
                        }
                        self->busy_ = false;
                        // 목록을 읽은 뒤의 지도 PUT 404 = 그 지역이 없어짐 — 다시 보내도 같다
                        self->gone_ = r.error.http_status == 404 && self->maps_ok_ && path == kMaps + QLatin1Char('/') + self->map_;
                        self->fail_reason_ = self->gone_ ? QStringLiteral("이 지역이 없거나 볼 권한이 없습니다(다른 관리자가 지웠거나 권한이 바뀜) — "
                                                                          "변경을 버리면 다시 읽습니다")
                                                         : failReason(r);
                        self->fail_at_ = QDateTime::currentDateTime();
                        self->refreshAll();
                      });
}

// ---------------------------------------------------------------- 그리기

const MapCamera* EmapPage::camera(const QString& id) const {
  for (const MapCamera& c : cameras_)
    if (c.id == id) return &c;
  return nullptr;
}

QString EmapPage::mapName(const QString& id) const {
  const Region* r = index_.find(id);
  return r ? r->name : QString();
}

QString EmapPage::mapTitle(const QString& id) const {
  // 부모가 최상위가 아니고 평면도 없는 묶음(건물)이면 부모 이름을 앞에 — 캔버스 "본관동 2층"(층만으로는 어느 건물인지 모른다).
  // 부모에 평면도가 있으면(1층 › 정문 구역) 그 지도 안의 구역이므로 이름만(캔버스 "정문 구역").
  const Region* r = index_.find(id);
  if (!r) return {};
  const Region* parent = index_.find(r->parent);
  if (!parent || !index_.find(parent->parent)) return r->name;
  const auto plan = plans_.constFind(parent->id);
  const bool parent_has_plan = images_.contains(parent->id) || (plan != plans_.cend() && plan->has_image);
  return parent_has_plan ? r->name : parent->name + QLatin1Char(' ') + r->name;
}

qint64 EmapPage::now() const { return deps_.now ? deps_.now() : QDateTime::currentMSecsSinceEpoch() * 1000; }

QString EmapPage::noteOf(const QString& id, bool brief) const {
  const Status s = book_.status(id, now());
  if (s == Status::Offline) return statusName(s);
  const QString type = book_.eventType(id, now());
  if (type.isEmpty()) return s == Status::Alarm ? statusName(s) : QString();
  const QString name = brief ? shortEventName(live::eventTypeName(type)) : live::eventTypeName(type);
  const QString text = name + QLatin1Char(' ') +
                       ui::kit::formatTime(book_.eventAt(id, now()), ui::kit::TimeFormat::Time);
  return s == Status::Alarm ? statusName(s) + QStringLiteral(" · ") + text : text;
}

std::optional<Cone> EmapPage::coneOf(const QString& id) const {
  if (auto it = draft_.cones.find(id); it != draft_.cones.end()) return *it;
  if (auto p = plans_.find(map_); p != plans_.end())
    if (auto c = p->cones.find(id); c != p->cones.end()) return *c;
  return std::nullopt;
}

QList<MapCamera> EmapPage::visibleCameras() const {
  QList<MapCamera> out = camerasOf(cameras_, map_);
  // 트리에서 끌어 온(다른 지역) 카메라도 초안에 있으면 이 지도에 보인다
  for (auto it = draft_.moved.cbegin(); it != draft_.moved.cend(); ++it)
    if (std::none_of(out.begin(), out.end(), [&](const MapCamera& c) { return c.id == it.key(); }))
      if (const MapCamera* c = camera(it.key())) out << *c;
  for (MapCamera& c : out) {
    if (auto it = draft_.moved.find(c.id); it != draft_.moved.end()) {
      c.map = map_;
      c.pos = *it;
    } else if (c.map != map_) {
      c.pos.reset();
    }
  }
  return out;
}

void EmapPage::refreshAll() {
  refreshToolbar();
  refreshCanvas();
  refreshLists();
  refreshEditPanel();
  refreshPreview();
  refreshMapState();
  refreshSaveState();
}

void EmapPage::refreshToolbar() {
  const Region* r = index_.find(map_);
  path_->setText(r ? index_.pathNames(map_).join(QStringLiteral(" › ")) : QString());
  up_->setVisible(r && index_.find(r->parent));
  // 층 단추 — 형제 지도. 목록이 바뀔 때만 다시 만든다.
  const QStringList floors = loaded_ ? siblingMaps(index_, map_) : QStringList();
  QStringList key;
  for (const QString& id : floors) key << id + QLatin1Char('=') + mapName(id);
  if (floors_->property("floors").toStringList() != key) {
    floors_->setProperty("floors", key);
    // 층 단추의 clicked 안에서도 불리므로 바로 지우지 않는다(이름은 지워 새 단추만 찾히게)
    while (QLayoutItem* it = floors_box_->takeAt(0)) {
      if (QWidget* w = it->widget()) {
        w->setObjectName(QString());
        w->hide();
        w->deleteLater();
      }
      delete it;
    }
    for (const QString& id : floors) {
      auto* b = health::segButton(mapName(id), QStringLiteral("S17-01-floor-") + id, floors_);
      b->setProperty("mapId", id);
      b->setAccessibleName(mapName(id) + QStringLiteral(" 지도"));
      connect(b, &QToolButton::clicked, this, [this, id] { openMap(id); });
      floors_box_->addWidget(b);
      b->show();
    }
  }
  for (int i = 0; i < floors_box_->count(); ++i)
    if (auto* b = qobject_cast<QToolButton*>(floors_box_->itemAt(i)->widget()))
      b->setChecked(b->property("mapId").toString() == map_);
  floors_->setVisible(floors.size() > 1);
  // 지도 API 가 없으면 평면도 · 방향 · 시야각을 쓸 수 없다는 것을 늘 보인다
  plan_chip_->setVisible(loaded_ && !maps_ok_);
  if (loaded_ && !maps_ok_) {
    camera_settings::setChip(plan_chip_, QStringLiteral("평면도 · 시야각 서버 준비 중"), Tone::Muted);
    plan_chip_->setToolTip(QStringLiteral("서버 준비 중 — ") + mapsEndpoints().join(QStringLiteral(" · ")));
  }
  cones_btn_->setEnabled(maps_ok_);
  cones_btn_->setToolTip(maps_ok_ ? QStringLiteral("부채꼴(방향 · 시야각) 보이기")
                                  : QStringLiteral("서버 준비 중 — GET /api/v1/maps"));

  const bool can = canEdit();
  edit_btn_->setChecked(editing_);
  edit_btn_->setText(editing_ ? QStringLiteral("편집 중") : QStringLiteral("편집"));
  edit_btn_->setEnabled(can && loaded_ && !map_.isEmpty() && !switching() && !busy_);
  if (!can)
    edit_btn_->setToolTip(ui::kit::permissionTooltip(kCameraManage));
  else if (switching())
    edit_btn_->setToolTip(QStringLiteral("서버 전환 중 — 전환이 끝나면 편집할 수 있습니다"));
  else
    edit_btn_->setToolTip(editing_ ? QStringLiteral("편집 끝내기(바꾼 내용은 버리고 10초 안에 되돌릴 수 있습니다)")
                                   : QStringLiteral("평면도 · 카메라 배치 편집"));
}

void EmapPage::refreshCanvas() {
  if (!canvas_) return;
  const QImage img = !draft_image_.isNull() ? draft_image_ : images_.value(map_);
  if (img.cacheKey() != canvas_->property("imageKey").toLongLong()) {
    canvas_->setPlanImage(img);
    canvas_->setProperty("imageKey", img.cacheKey());
  }
  QList<EmapCanvas::Pin> pins;
  int n = 0;
  for (const MapCamera& c : visibleCameras()) {
    ++n;
    if (!c.pos) continue;
    EmapCanvas::Pin p;
    p.id = c.id;
    p.name = c.name;
    p.pos = *c.pos;
    p.status = book_.status(c.id, now());
    p.note = noteOf(c.id, true);  // 이름표는 짧게(캔버스 "모션 14:32:07")
    p.cone = maps_ok_ ? coneOf(c.id) : std::nullopt;
    p.number = n;
    pins << p;
  }
  canvas_->setPins(pins);
  // 핫스팟: 서버 것 + 편집 초안, 둘 다 없고 평면도도 없으면 하위 지역을 건물 상자로(캠퍼스 보기)
  const Plan* plan = plans_.contains(map_) ? &plans_[map_] : nullptr;
  QList<Hotspot> spots = mergedHotspots(plan, draft_);
  bool building = false;
  if (spots.isEmpty() && img.isNull()) {
    spots = autoHotspots(index_.children(map_), pins.isEmpty());
    building = true;
  }
  QList<EmapCanvas::Spot> out;
  for (const Hotspot& h : spots) {
    if (!index_.find(h.region)) continue;
    // 건물 상자 덧붙임(캔버스 "카메라 18 · 1층 · 2층 · B1" · "카메라 6 · 평면도 없음"): 하위 지도 이름, 없으면 평면도 유무
    QString detail;
    if (building) {
      QStringList names;
      for (const QString& child : index_.children(h.region)) names << mapName(child);
      const auto pit = plans_.constFind(h.region);
      if (!names.isEmpty())
        detail = names.join(QStringLiteral(" · "));
      else if (maps_ok_ && (pit == plans_.cend() || !pit->has_image))
        detail = QStringLiteral("평면도 없음");
    }
    out << EmapCanvas::Spot{h, mapName(h.region), summarize(index_, cameras_, book_, h.region, now()), building, detail};
  }
  canvas_->setSpots(out);
  canvas_->setEditing(editing_);
  canvas_->setShowCones(cones_ && maps_ok_);
  canvas_->setBlinkEnabled(blink_);
  canvas_->setReducedMotion(deps_.reduced_motion && deps_.reduced_motion());
}

void EmapPage::refreshLists() {
  if (!cam_list_) return;
  // 하위 지역 — 평면도가 없으면(캠퍼스 보기) 늘, 평면도가 있으면 핫스팟이 덮지 않은 하위가 있을 때만
  sub_list_->clear();
  const QStringList children = loaded_ ? index_.children(map_) : QStringList();
  const bool has_image = !draft_image_.isNull() || images_.contains(map_);
  const QList<Hotspot> spots = mergedHotspots(plans_.contains(map_) ? &plans_[map_] : nullptr, draft_);
  const bool uncovered = std::any_of(children.begin(), children.end(), [&](const QString& id) {
    return std::none_of(spots.begin(), spots.end(), [&](const Hotspot& h) { return h.region == id; });
  });
  for (const QString& id : children) {
    const MapSummary s = summarize(index_, cameras_, book_, id, now());
    auto* it = new QListWidgetItem(mapName(id), sub_list_);
    const QString sub = s.events > 0 ? QStringLiteral("%1대 · 이벤트 %2").arg(s.cameras).arg(s.events)
                                     : QStringLiteral("%1대").arg(s.cameras);
    it->setData(kIdRole, id);
    it->setData(kSubRole, sub);
    it->setData(kStatusRole, int(s.events > 0 ? Status::Event : Status::Ok));
    it->setData(Qt::AccessibleTextRole, mapName(id) + QStringLiteral(" · ") + sub + QStringLiteral(" · 지도 열기"));
    it->setToolTip(mapName(id) + QStringLiteral(" 지도 열기"));
    it->setFlags(Qt::ItemIsEnabled);
    anchorRow(sub_list_, it, sub_list_->count() - 1);
  }
  sub_count_->setText(QString::number(children.size()));
  sub_box_->setVisible(!children.isEmpty() && (!has_image || uncovered));
  sub_list_->updateGeometry();

  cam_list_->clear();
  const QList<MapCamera> cams = loaded_ ? visibleCameras() : QList<MapCamera>();
  list_count_->setText(QString::number(cams.size()));
  // 하위 지역 목록을 보이는 지도(캠퍼스 보기)에 바로 속한 카메라가 없으면 카메라 칸은 숨긴다
  const bool cams_visible = !cams.isEmpty() || sub_box_->isHidden();
  cam_head_->setVisible(cams_visible);
  cam_list_->setVisible(cams_visible);
  int n = 0;
  for (const MapCamera& c : cams) {
    ++n;
    const Status s = book_.status(c.id, now());
    // 오른쪽 작은 글(캔버스 "모션" · "끊김" · "101호"): 이벤트 유형(짧게) · 끊김 · 알람(시각은 이름표 · 미리보기에),
    // 정상이면 설치 자리(cameras.description) · 지도에 아직 없음
    QString sub;
    if (s == Status::Offline || s == Status::Alarm)
      sub = statusName(s);
    else if (s == Status::Event)
      sub = shortEventName(live::eventTypeName(book_.eventType(c.id, now())));
    else
      sub = c.description;
    // 평면도가 없는 지도(빈 · 오류 · 불러오는 중)는 놓을 판이 없으므로 "지도에 없음" 을 붙이지 않는다(캔버스 f2 · b1 목록)
    if (!c.pos && has_image) sub = s == Status::Ok ? QStringLiteral("지도에 없음") : sub + QStringLiteral(" · 지도에 없음");
    auto* it = new QListWidgetItem(c.name, cam_list_);
    it->setData(kIdRole, c.id);
    it->setData(kSubRole, sub);
    it->setData(kStatusRole, int(s));
    it->setData(Qt::AccessibleTextRole,
                QStringLiteral("%1 · %2%3").arg(c.name, statusName(s), sub.isEmpty() ? QString() : QStringLiteral(" · ") + sub));
    it->setToolTip(QStringLiteral("%1 %2 · %3").arg(n).arg(c.name, statusName(s)));
    it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
    if (c.id == (editing_ ? edit_camera_ : preview_camera_)) it->setSelected(true);
    anchorRow(cam_list_, it, n - 1);
  }
  cam_list_->updateGeometry();
  cam_list_->setProperty("cameraIds", [&] {
    QStringList ids;
    for (const MapCamera& c : cams) ids << c.id;
    return ids;
  }());
  // 기호 아이콘(범례 · 저장 실패 띠 · 미리보기 상태 · 신호 없음) — 테마 색으로 다시 칠한다
  paintStatusIcons();
}

void EmapPage::paintStatusIcons() {
  for (QLabel* l : findChildren<QLabel*>())
    if (l->property("statusIcon").isValid()) {
      const auto s = Status(l->property("statusIcon").toInt());
      l->setPixmap(ui::iconPixmap(statusIconName(s), m::kIconXs, statusColor(s), devicePixelRatioF()));
    }
}

void EmapPage::refreshEditPanel() {
  if (!edit_panel_) return;
  edit_panel_->setVisible(editing_);
  if (!editing_) return;
  const QString pending_tip = QStringLiteral("서버 준비 중 — ");
  image_btn_->setEnabled(maps_ok_ && !image_pending_ && !busy_);
  image_btn_->setToolTip(maps_ok_ && !image_pending_ ? QStringLiteral("PNG · SVG, 20 MB 이하")
                                                     : pending_tip + QStringLiteral("PUT /api/v1/maps/{id}/image"));
  // 하위 지역 그리기: 이 지도의 하위 지역 목록(아직 영역이 없는 것 먼저)
  const QStringList children = index_.children(map_);
  const QString keep = region_box_->currentData().toString();
  region_box_->clear();
  const QList<Hotspot> spots = mergedHotspots(plans_.contains(map_) ? &plans_[map_] : nullptr, draft_);
  auto covered = [&](const QString& id) {
    return std::any_of(spots.begin(), spots.end(), [&](const Hotspot& h) { return h.region == id; });
  };
  for (bool pass : {false, true})
    for (const QString& id : children)
      if (covered(id) == pass)
        region_box_->addItem(mapName(id) + (pass ? QStringLiteral(" · 영역 있음") : QString()), id);
  if (const int at = region_box_->findData(keep); at >= 0) region_box_->setCurrentIndex(at);
  const bool can_draw = maps_ok_ && !busy_ && !children.isEmpty();
  draw_btn_->setEnabled(can_draw);
  region_box_->setEnabled(can_draw);
  region_box_->setVisible(!children.isEmpty());
  draw_btn_->setToolTip(!maps_ok_          ? pending_tip + QStringLiteral("PUT /api/v1/maps/{id}")
                        : children.isEmpty() ? QStringLiteral("하위 지역이 없습니다 — 지역 · 그룹에서 만듭니다")
                                             : QStringLiteral("켜고 판에서 영역을 끌면 고른 하위 지역의 영역이 됩니다"));
  draw_btn_->setChecked(canvas_->drawMode());
  const MapCamera* c = camera(edit_camera_);
  edit_target_->setText(c ? QStringLiteral("고른 카메라: ") + c->name : QStringLiteral("카메라를 누르면 방향 · 시야각을 바꿉니다"));
  const std::optional<Cone> cone = c ? coneOf(edit_camera_) : std::nullopt;
  filling_ = true;
  const Cone v = cone.value_or(Cone{});
  dir_->setValue(int(std::lround(v.dir_deg)) % 360);
  fov_->setValue(int(std::lround(v.fov_deg)));
  range_->setValue(int(std::lround(v.range * 100)));
  filling_ = false;
  for (QSpinBox* s : {dir_, fov_, range_}) {
    s->setEnabled(maps_ok_ && c && !busy_);
    s->setToolTip(maps_ok_ ? QString() : pending_tip + QStringLiteral("PUT /api/v1/maps/{id}"));
  }
  cancel_->setEnabled(!busy_);
  // 캔버스 [저장](주 버튼, 늘 켬 — toggleEdit): 바꾼 것이 없으면 누르면 편집만 끝낸다(요청 없음)
  save_->setEnabled(!busy_ && !switching());
  save_->setToolTip(switching()                              ? QStringLiteral("서버 전환 중 — 전환 뒤 저장합니다")
                    : busy_                                  ? QStringLiteral("저장 중…")
                    : draft_.empty() && pending_.isEmpty()   ? QStringLiteral("바꾼 내용이 없습니다 — 누르면 편집을 끝냅니다")
                                                             : QStringLiteral("바꾼 내용 %1건을 저장합니다").arg(
                                                                   std::max(draft_.count(), int(pending_.size()))));
}

void EmapPage::refreshPreview() {
  if (!preview_) return;
  const MapCamera* c = camera(preview_camera_);
  if (!c || editing_) {
    preview_->hide();
    clock_tick_->stop();
    return;
  }
  const Status s = book_.status(c->id, now());
  preview_name_->setText(c->name);
  refreshClock();
  clock_tick_->start();
  // 기호는 아이콘(S17-04-status-icon), 글은 기호 없이
  QString text;
  switch (s) {
    case Status::Ok: text = QStringLiteral("정상"); break;
    case Status::Event: text = noteOf(c->id, false) + QStringLiteral(" · 미확인"); break;
    case Status::Offline: text = QStringLiteral("연결 끊김"); break;
    case Status::Alarm: text = noteOf(c->id, false); break;
  }
  preview_status_->setText(text);
  preview_status_->setProperty("status", statusId(s));
  preview_status_icon_->setProperty("statusIcon", int(s));
  preview_status_icon_->setAccessibleName(statusName(s));
  health::setTone(preview_status_, s == Status::Ok ? Tone::Ok : s == Status::Event ? Tone::Warn : Tone::Bad);
  preview_->setProperty("alert", s == Status::Event || s == Status::Alarm);
  ui::kit::repolish(preview_);
  const bool video = live_ && s != Status::Offline;
  preview_video_->setVisible(video);
  preview_placeholder_->setVisible(!video);
  preview_placeholder_icon_->setVisible(s == Status::Offline);
  preview_placeholder_text_->setText(s == Status::Offline ? QStringLiteral("신호 없음")
                                     : deps_.live          ? QStringLiteral("영상을 열지 못했습니다")
                                                           : QStringLiteral("영상 없음"));
  health::setTone(preview_placeholder_text_, s == Status::Offline ? Tone::Bad : Tone::Muted);
  paintStatusIcons();
  preview_->show();
  preview_->raise();
  placePreview();
}

void EmapPage::placePreview() {
  if (!preview_ || preview_->isHidden()) return;
  preview_->adjustSize();
  const QSize sz = preview_->sizeHint().expandedTo(QSize(kPreviewWidth, 0));
  // 캔버스와 같은 자리: 왼쪽 = min(x + 3%, 72%), 위 = clamp(y − 30%, 3%, 52%) — 판(틀) 크기에 대한 비율
  QPoint at(m::kSpaceLg, m::kSpaceLg);
  if (auto c = canvas_->cameraCenter(preview_camera_)) {
    const double w = std::max(1, canvas_->width()), h = std::max(1, canvas_->height());
    const double fx = std::min(c->x() / w + 0.03, 0.72), fy = std::clamp(c->y() / h - 0.30, 0.03, 0.52);
    at = QPoint(int(fx * w), int(fy * h));
  }
  at.setX(std::clamp(at.x(), m::kSpaceMd, std::max(m::kSpaceMd, canvas_->width() - sz.width() - m::kSpaceMd)));
  at.setY(std::clamp(at.y(), m::kSpaceMd, std::max(m::kSpaceMd, canvas_->height() - sz.height() - m::kSpaceMd)));
  preview_->setGeometry(QRect(at, sz));
}

void EmapPage::refreshMapState() {
  if (!state_ || !loaded_ || load_failed_) return;
  // 화면 전체: 지역이 하나도 없으면 지도가 없다(지역 · 그룹으로)
  if (index_.isEmpty()) {
    map_state_->showReady();
    state_->showEmpty(QStringLiteral("지역이 없습니다"),
                      QStringLiteral("지역 · 그룹에서 지역을 만들면 지역마다 지도가 생깁니다"),
                      QStringLiteral("지역 · 그룹 열기"));
    return;
  }
  if (state_->state() != ui::kit::ScreenState::State::Ready) state_->showReady();
  // 지도 판 안(캔버스 isLoad · isError · isEmpty)
  bool overlay = true;
  if (image_loading_ == map_ && !editing_) {
    map_state_->showLoading(QStringLiteral("평면도 불러오는 중…"));
  } else if (image_failed_ == map_ && !editing_) {
    map_state_->showError(QStringLiteral("평면도를 불러오지 못했습니다"),
                          QStringLiteral("%1 · %2 · 시도 %3회").arg(mapName(map_), fail_reason_image_).arg(image_tries_));
  } else {
    const bool has_image = !draft_image_.isNull() || images_.contains(map_);
    const QList<MapCamera> cams = visibleCameras();
    const bool placed = std::any_of(cams.begin(), cams.end(), [](const MapCamera& c) { return c.pos.has_value(); });
    if (!editing_ && !has_image && !placed && index_.children(map_).isEmpty()) {
      // 권한이 없거나 서버 전환 중이면 버튼은 그대로 두고 끈다(공통 규칙: 숨기지 않고 비활성 + 툴팁)
      const bool can = canEdit() && !switching();
      const QString tip = !canEdit()  ? ui::kit::permissionTooltip(kCameraManage)
                          : switching() ? QStringLiteral("서버 전환 중 — 전환이 끝나면 올릴 수 있습니다")
                                        : QString();
      map_state_->showEmpty(QStringLiteral("평면도 없음 · ") + mapTitle(map_),
                            QStringLiteral("카메라 %1대 · 목록에서 보기").arg(cams.size()),
                            maps_ok_ ? QStringLiteral("평면도 올리기") : QStringLiteral("카메라 배치하기"), can, tip);
    } else {
      map_state_->showReady();
      overlay = false;
    }
  }
  // 범례 · 확대는 평면도 보기에만(캔버스 isPlan) — 판 안 상태 카드 · 건물 상자 보기(isCampus)에는 없다
  const bool plan_view = !overlay && !canvas_->property("buildingView").toBool();
  legend_->setVisible(plan_view);
  zoom_box_->setVisible(plan_view);
}

void EmapPage::refreshSaveState() {
  QString id, text;
  Tone tone = Tone::Muted;
  if (!canEdit()) {
    id = QStringLiteral("readonly");
    text = QStringLiteral("보기 전용");
  } else if (switching()) {
    id = QStringLiteral("switching");
    text = QStringLiteral("⟳ 서버 전환 중 · 변경 잠김");
    tone = Tone::Warn;
  } else if (busy_) {
    id = QStringLiteral("saving");
    text = QStringLiteral("저장 중…");
  } else if (!pending_.isEmpty()) {
    id = QStringLiteral("failed");
    text = QStringLiteral("✕ 저장 안 됨");
    tone = Tone::Bad;
  } else if (editing_ && !draft_.empty()) {
    id = QStringLiteral("dirty");
    text = QStringLiteral("바꾼 내용 %1건 · 저장 전").arg(draft_.count());
    tone = Tone::Warn;
  } else if (plan_skipped_) {
    id = QStringLiteral("plan_pending");
    text = QStringLiteral("평면도는 아직 올릴 수 없습니다");
    tone = Tone::Warn;
  } else if (saved_at_.isValid()) {
    id = QStringLiteral("saved");
    text = QStringLiteral("✓ 저장됨 · ") + saved_at_.toString(QStringLiteral("HH:mm:ss"));
    tone = Tone::Ok;
  }
  status_->setProperty("saveState", id);
  status_->setVisible(!text.isEmpty());
  if (!text.isEmpty()) camera_settings::setChip(status_, text, tone);
  const bool failed = !pending_.isEmpty() && !busy_;
  fail_band_->setVisible(failed);
  retry_btn_->setVisible(!gone_);
  if (failed)
    fail_text_->setText(QStringLiteral("%1 · %2 · 남은 요청 %3건")
                            .arg(fail_reason_, fail_at_.toString(QStringLiteral("HH:mm:ss")))
                            .arg(pending_.size()));
}

bool EmapPage::eventFilter(QObject* watched, QEvent* event) {
  if (watched == canvas_ && event->type() == QEvent::Resize) {
    legend_->adjustSize();
    legend_->move(m::kSpaceLg, canvas_->height() - legend_->height() - m::kSpaceMd);
    zoom_box_->adjustSize();
    zoom_box_->move(canvas_->width() - zoom_box_->width() - m::kSpaceLg,
                    canvas_->height() - zoom_box_->height() - m::kSpaceMd);
    placePreview();
  }
  return QWidget::eventFilter(watched, event);
}

}  // namespace nvr::client::screens::emap
