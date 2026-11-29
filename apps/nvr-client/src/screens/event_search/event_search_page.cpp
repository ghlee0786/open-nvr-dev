#include "screens/event_search/event_search_page.h"

#include <QInputDialog>

#include "layout/layout_model.h"

#include <algorithm>
#include <utility>

#include <QBoxLayout>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDateTimeEdit>
#include <QEvent>
#include <QFileDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QListView>
#include <QLocale>
#include <QMenu>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QTimeEdit>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QUrl>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "net/tls_trust.h"
#include "screens/event_search/event_search_widgets.h"
#include "ui/help_button.h"
#include "ui/kit/buttons.h"
#include "ui/kit/data_table.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/format_time.h"
#include "ui/kit/require_permission.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/kit/toolbar.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::event_search {

namespace m = ui::metrics;
using nlohmann::json;
using ui::kit::Probe;
using ui::kit::SectionHeader;

namespace {

// 와이어프레임 1440 폭에서 왼쪽 필터 ≈ 260 · 오른쪽 상세 ≈ 320(flex 기준값), 나머지는 가운데
constexpr int kFilterWidth = 260;
constexpr int kDetailWidth = 320;
constexpr int kSnapshotHeight = 190;
constexpr int kDistributionHeight = 176;
constexpr int kCardMinWidth = 180;
constexpr int kLoadMoreRows = 5;  // 아래 끝에서 이만큼 남으면 다음 묶음을 부른다
constexpr int kMaxSnapshots = 300;
constexpr int kCsvMaxRows = 100000;
constexpr int kCsvPageSize = 1000;  // 서버 GET /events 의 limit 한도(1~1000) — CSV 는 이만큼씩 이어 받는다
constexpr int kTreeMaxRows = 10;  // 카메라 트리가 이보다 길면 트리 안에서 스크롤
const QString kEventsEndpoint = QStringLiteral("GET /api/v1/events");
const QString kSnapshotEndpoint = QStringLiteral("GET /api/v1/events/{id}/snapshot");
const QString kFacetsEndpoint = QStringLiteral("GET /api/v1/events?facets=hour,type");
const QString kCsvEndpoint = QStringLiteral("GET /api/v1/events");
const QString kLayoutPath = QStringLiteral("/api/v1/me/layout");

// 처음 조건(와이어프레임 처음 상태)
constexpr int kDefaultTodFrom = 22 * 3600, kDefaultTodTo = 6 * 3600;
constexpr int kDefaultDow = 0x1f;  // 월 ~ 금
const QStringList& defaultTypes() {
  static const QStringList t = {QStringLiteral("intrusion"), QStringLiteral("line_crossing"), QStringLiteral("motion")};
  return t;
}

enum Column { ColTime, ColType, ColCamera, ColAck, ColCount };
// 카메라 트리 항목 — UserRole = id, KindRole = "region" | "camera", CountRole = 아래 카메라 수
constexpr int kKindRole = Qt::UserRole + 1;
constexpr int kCountRole = Qt::UserRole + 2;

QLabel* muted(const QString& text, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setProperty("muted", true);
  return l;
}

QLabel* groupTitle(const QString& text, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  return l;
}

QWidget* group(QWidget* parent, QVBoxLayout** box, int spacing = m::kSpaceSm) {
  auto* w = new QWidget(parent);
  *box = new QVBoxLayout(w);
  (*box)->setContentsMargins(0, 0, 0, 0);
  (*box)->setSpacing(spacing);
  return w;
}

QFont monoFont(int px) {
  QFont f;
  f.setFamilies({QStringLiteral("IBM Plex Mono"), QStringLiteral("Consolas")});
  f.setPixelSize(px);
  return f;
}

QString clipLabel() { return QStringLiteral("−%1초 · +%2초").arg(kClipBeforeUs / 1'000'000).arg(kClipAfterUs / 1'000'000); }

const char16_t* severityToken(int severity) { return severity >= 3 ? u"rect" : severity == 2 ? u"evt" : u"ac"; }

QString hhmm(int secs) {
  return QStringLiteral("%1:%2").arg(secs / 3600 % 24, 2, 10, QLatin1Char('0')).arg(secs / 60 % 60, 2, 10, QLatin1Char('0'));
}

QWidget* swatch(const QString& token, const QString& text, QWidget* parent) {
  auto* w = new QWidget(parent);
  auto* box = new QHBoxLayout(w);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(m::kSpaceXs);
  auto* sw = new QWidget(w);
  sw->setObjectName(QStringLiteral("swatch"));
  sw->setAttribute(Qt::WA_StyledBackground);
  sw->setFixedSize(10, 8);
  ui::kit::setThemedStyle(sw, QStringLiteral("#swatch { background: {{%1}}; border-radius: 2px; }").arg(token));
  box->addWidget(sw);
  auto* l = muted(text, w);
  l->setFont(ui::uiFont(m::kTextXs));
  box->addWidget(l);
  return w;
}

// 트리 항목 아래(자기 포함) 카메라 항목들
void cameraItems(QTreeWidgetItem* it, QList<QTreeWidgetItem*>* out) {
  if (it->data(0, kKindRole).toString() == QLatin1String("camera")) out->append(it);
  for (int i = 0; i < it->childCount(); ++i) cameraItems(it->child(i), out);
}

}  // namespace

EventSearchPage::EventSearchPage(Deps deps, QWidget* parent)
    : QWidget(parent), deps_(std::move(deps)), nam_(new QNetworkAccessManager(this)) {
  setObjectName(QStringLiteral("S6"));
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildSavedBar());
  auto* body = new QHBoxLayout;
  body->setSpacing(0);
  body->addWidget(buildFilterPanel());
  body->addWidget(buildCenter(), 1);
  body->addWidget(buildDetail());
  col->addLayout(body, 1);

  ui::kit::setThemedStyle(this, QStringLiteral("#S6-filter, #S6-10 { background: {{pn}}; }"
                                               " #S6-filter { border-right: 1px solid {{ln}}; }"
                                               " #S6-10 { border-left: 1px solid {{ln}}; }"
                                               " #S6-07 { background: {{pn}}; border: 1px solid {{ln}}; border-radius: %1px; }"
                                               " #S6-08-progress { background: {{pn}}; border: 1px solid {{ln}}; border-radius: %1px; }"
                                               " #S6-10-snapshot { background: {{rs}}; border: 1px solid {{ln}}; border-radius: %2px; }"
                                               " #S6-11-memo { background: {{sel}}; border: 1px solid {{ac}}; border-radius: %1px; }"
                                               " #S6-11-memo-required { color: {{rect}}; }"
                                               " #S6-09-cards { background: transparent; border: 0; }"
                                               " #S6-08-count { color: {{tx}}; }"
                                               " #S6-04-list { background: transparent; border: 0; }"
                                               " #S6-04-list::item { padding: 1px 0; }"
                                               // 와이어프레임은 지역 줄에 꺾쇠가 없다 — 펴기 · 접기는 두 번 누르기 · ←/→
                                               " #S6-04-list::branch { image: none; border-image: none; background: transparent; }"
                                               " QCheckBox::indicator, QTreeWidget::indicator { width: 13px; height: 13px; border: 1px solid {{ln3}}; border-radius: 3px; background: {{bg}}; }"
                                               " QCheckBox::indicator:checked, QTreeWidget::indicator:checked { background: {{ac}}; border-color: {{ac}}; }"
                                               " QTreeWidget::indicator:indeterminate { background: {{acb}}; border-color: {{ac}}; }"
                                               " #S6-06-search[dirty=\"true\"] { border: 2px solid {{act}}; }")
                                        .arg(m::kRadiusLg)
                                        .arg(m::kRadiusMd) +
                                    chipStyleTemplate());
  if (deps_.session)
    connect(deps_.session, &net::SessionManager::sessionRestored, this, [this] {
      if (!retry_on_restore_) return;
      retry_on_restore_ = false;
      retrySearch();  // 실패한 그 검색(고른 시각 포함)을 다시
    });
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] {
    applyFacets();
    bookmark_btn_->setIcon(bookmarkIcon());
    refreshDetail();
  });
  applyDefaults();
  setPhase(QStringLiteral("idle"));
  result_state_->showEmpty(QStringLiteral("조건을 고르고 [검색]을 누르세요"), QStringLiteral("Enter = 검색"));
  dist_state_->showEmpty(QStringLiteral("검색하면 시각대별 건수가 보입니다"));
  setView(View::Thumb);
  applyFacets();
  refreshHeader();
  refreshDetail();
}

QWidget* EventSearchPage::buildSavedBar() {
  top_bar_ = new ui::kit::Toolbar(this);
  top_bar_->setObjectName(QStringLiteral("S6-01"));
  top_bar_->addWidget(muted(QStringLiteral("저장한 필터"), top_bar_));
  // 칩(sv.pick) — 계정 레이아웃의 saved_filters 를 받아 채운다. 그 칸이 없으면 '서버 준비 중'.
  saved_chips_ = new QWidget(top_bar_);
  saved_chips_->setObjectName(QStringLiteral("S6-01-chips"));
  saved_box_ = new QHBoxLayout(saved_chips_);
  saved_box_->setContentsMargins(0, 0, 0, 0);
  saved_box_->setSpacing(m::kSpaceSm);
  saved_group_ = new QButtonGroup(this);
  saved_group_->setExclusive(false);
  top_bar_->addWidget(saved_chips_);
  saved_state_ = muted(QStringLiteral("불러오는 중…"), top_bar_);
  saved_state_->setObjectName(QStringLiteral("S6-01-state"));
  saved_state_->setProperty("screenState", QStringLiteral("loading"));
  top_bar_->addWidget(saved_state_);
  // ? 는 칩 바로 뒤(와이어프레임)
  auto* help = new ui::HelpButton(
      QStringLiteral("S6-01 저장한 필터"),
      QStringLiteral("자주 쓰는 조건을 이름으로 저장해 한 번에 불러옵니다. 누르면 바로 검색합니다."),
      QStringLiteral("본인 필터와 팀에 공유된 필터가 함께 보입니다. 필터는 계정 레이아웃(saved_filters)에 저장되어 다른 PC 에서도 "
                     "같습니다. 왼쪽 아래 [필터 저장]으로 지금 조건을 저장합니다. 서버: GET · PUT /api/v1/me/layout 의 saved_filters"),
      top_bar_);
  help->setProperty("elementId", QStringLiteral("S6-01-help"));  // objectName 은 helpButton 그대로(공용 원 모양 QSS)
  top_bar_->addWidget(help);
  top_bar_->addStretch();
  return top_bar_;
}

QWidget* EventSearchPage::buildFilterPanel() {
  auto* panel = new QWidget(this);
  panel->setObjectName(QStringLiteral("S6-filter"));
  panel->setAttribute(Qt::WA_StyledBackground);
  panel->setFixedWidth(kFilterWidth);
  auto* col = new QVBoxLayout(panel);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);

  auto* head = new SectionHeader(QStringLiteral("필터"), SectionHeader::Level::Panel, panel);
  head->setHelp(QStringLiteral("검색 필터"),
                QStringLiteral("조건을 고른 뒤 [검색]을 누릅니다. 결과는 서버가 권한으로 거른 이벤트만 돌아옵니다."),
                QStringLiteral("Enter = 검색. 조건을 바꾸면 결과는 그대로 두고 [검색] 버튼이 강조됩니다. 서버 요청: GET "
                               "/api/v1/events?from · to · tod_from · tod_to · dow · cameras · types · acked · cursor"));
  head->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  col->addWidget(head);

  auto* scroll = new QScrollArea(panel);
  scroll->setObjectName(QStringLiteral("S6-filter-scroll"));
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  filter_inner_ = new QWidget(scroll);
  filter_inner_->setObjectName(QStringLiteral("S6-filter-inner"));
  QWidget* inner = filter_inner_;
  auto* box = new QVBoxLayout(inner);
  box->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  box->setSpacing(m::kSpaceXl);

  // S6-02 기간
  QVBoxLayout* g = nullptr;
  QWidget* period = group(inner, &g);
  period->setObjectName(QStringLiteral("S6-02"));
  g->addWidget(groupTitle(QStringLiteral("기간"), period));
  // 칩은 한 줄로 흐르고 넘치면 다음 줄(와이어프레임 flex-wrap) — 고정 격자는 패널 폭을 넘겨 오른쪽이 잘렸다
  auto* chips_w = new QWidget(period);
  chips_w->setObjectName(QStringLiteral("S6-02-chips"));
  auto* chips = new FlowLayout(chips_w, m::kSpaceXs, m::kSpaceXs);
  period_group_ = new QButtonGroup(this);
  const std::pair<Period, const char*> periods[] = {{Period::Today, "오늘"},
                                                    {Period::Yesterday, "어제"},
                                                    {Period::Last7Days, "최근 7일"},
                                                    {Period::ThisMonth, "이번 달"},
                                                    {Period::Custom, "직접"}};
  const char* ids[] = {"today", "yesterday", "7d", "month", "custom"};
  for (int i = 0; i < 5; ++i) {
    QToolButton* b = chipButton(QStringLiteral("S6-02-%1").arg(QLatin1String(ids[i])), QString::fromUtf8(periods[i].second), chips_w);
    fitChip(b);
    period_group_->addButton(b, static_cast<int>(periods[i].first));
    chips->addWidget(b);
  }
  connect(period_group_, &QButtonGroup::idClicked, this, [this](int id) { setPeriod(static_cast<Period>(id)); });
  g->addWidget(chips_w);
  auto* range = new QHBoxLayout;
  range->setSpacing(m::kSpaceSm);
  from_edit_ = new QDateTimeEdit(period);
  from_edit_->setObjectName(QStringLiteral("S6-02-from"));
  to_edit_ = new QDateTimeEdit(period);
  to_edit_->setObjectName(QStringLiteral("S6-02-to"));
  for (QDateTimeEdit* e : {from_edit_, to_edit_}) {
    e->setDisplayFormat(QStringLiteral("yyyy-MM-dd HH:mm"));
    e->setButtonSymbols(QAbstractSpinBox::NoButtons);
    e->setFont(monoFont(m::kTextSm));
    // 패널 폭을 넘지 않게 — 두 칸이 반씩 나눈다(글이 길면 칸 안에서 밀린다)
    e->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    // 손으로 고치면 '직접' 이 된다(빠른 선택이 채울 때는 신호를 막는다)
    connect(e, &QDateTimeEdit::dateTimeChanged, this, [this] {
      period_ = Period::Custom;
      if (QAbstractButton* b = period_group_->button(static_cast<int>(Period::Custom))) b->setChecked(true);
      markDirty();
    });
  }
  from_edit_->setAccessibleName(QStringLiteral("시작"));
  to_edit_->setAccessibleName(QStringLiteral("끝"));
  range->addWidget(from_edit_, 1);
  range->addWidget(muted(QStringLiteral("~"), period));
  range->addWidget(to_edit_, 1);
  g->addLayout(range);
  box->addWidget(period);

  // S6-03 매일 시각대 · 요일
  QWidget* tod = group(inner, &g);
  tod->setObjectName(QStringLiteral("S6-03"));
  auto* tod_head = new QHBoxLayout;
  tod_head->setSpacing(m::kSpaceSm);
  tod_btn_ = chipButton(QStringLiteral("S6-03-toggle"), QStringLiteral("매일 이 시각대만"), tod);
  connect(tod_btn_, &QToolButton::toggled, this, [this] {
    refreshTodRow();
    refreshBars();
    markDirty();
  });
  tod_head->addWidget(tod_btn_);
  tod_head->addWidget(new ui::HelpButton(QStringLiteral("S6-03 시각대 · 요일"),
                    QStringLiteral("기간 안에서 매일 같은 시각대만 찾습니다. 끝이 시작보다 이르면 자정을 넘긴 것으로 봅니다."),
                    QStringLiteral("예: 22:00 ~ 06:00 은 밤 10시부터 다음 날 아침 6시까지. 요일은 시작 시각 기준입니다"
                                   "(금 22:00 ~ 토 06:00 은 금요일). 서버 인자 tod_from · tod_to · dow."),
                                         tod));
  tod_head->addStretch();
  g->addLayout(tod_head);
  tod_row_ = new QWidget(tod);
  tod_row_->setObjectName(QStringLiteral("S6-03-row"));
  auto* tod_box = new QVBoxLayout(tod_row_);
  tod_box->setContentsMargins(0, 0, 0, 0);
  tod_box->setSpacing(m::kSpaceSm);
  auto* times = new QHBoxLayout;
  times->setSpacing(m::kSpaceSm);
  tod_from_ = new QTimeEdit(QTime(22, 0), tod_row_);
  tod_from_->setObjectName(QStringLiteral("S6-03-from"));
  tod_from_->setAccessibleName(QStringLiteral("시각대 시작"));
  tod_to_ = new QTimeEdit(QTime(6, 0), tod_row_);
  tod_to_->setObjectName(QStringLiteral("S6-03-to"));
  tod_to_->setAccessibleName(QStringLiteral("시각대 끝"));
  tod_next_day_ = new QLabel(QStringLiteral("+1일"), tod_row_);
  tod_next_day_->setObjectName(QStringLiteral("S6-03-nextDay"));
  tod_next_day_->setProperty("chipLabel", true);
  for (QTimeEdit* e : {tod_from_, tod_to_}) {
    e->setDisplayFormat(QStringLiteral("HH:mm"));
    e->setButtonSymbols(QAbstractSpinBox::NoButtons);
    e->setFont(monoFont(m::kTextBody));
    e->setFixedWidth(72);
    connect(e, &QTimeEdit::timeChanged, this, [this] {
      refreshTodRow();
      refreshBars();
      markDirty();
    });
  }
  times->addWidget(tod_from_);
  times->addWidget(muted(QStringLiteral("~"), tod_row_));
  times->addWidget(tod_to_);
  times->addWidget(tod_next_day_);
  times->addStretch();
  tod_box->addLayout(times);
  auto* dows = new QHBoxLayout;
  dows->setSpacing(3);
  const QStringList names = {QStringLiteral("월"), QStringLiteral("화"), QStringLiteral("수"), QStringLiteral("목"),
                             QStringLiteral("금"), QStringLiteral("토"), QStringLiteral("일")};
  for (int i = 0; i < names.size(); ++i) {
    QToolButton* b = chipButton(QStringLiteral("S6-03-dow-%1").arg(i + 1), names[i], tod_row_);
    b->setChecked(true);
    b->setAccessibleName(names[i] + QStringLiteral("요일"));
    b->setFixedWidth(m::kControl);
    connect(b, &QToolButton::toggled, this, &EventSearchPage::markDirty);
    dow_btns_ << b;
    dows->addWidget(b);
  }
  dows->addStretch();
  tod_box->addLayout(dows);
  g->addWidget(tod_row_);
  box->addWidget(tod);

  // S6-04 카메라 — 지역 트리(하위 일부만 고르면 상위에 "일부"). 아무것도 고르지 않으면 권한 있는 전부.
  QWidget* cams = group(inner, &g, m::kSpaceXs);
  cams->setObjectName(QStringLiteral("S6-04"));
  auto* cam_head = new QHBoxLayout;
  cam_head->setSpacing(m::kSpaceSm);
  cam_head->addWidget(groupTitle(QStringLiteral("카메라"), cams));
  camera_count_ = muted(QString(), cams);
  camera_count_->setObjectName(QStringLiteral("S6-04-count"));
  camera_count_->setFont(ui::uiFont(m::kTextSm));
  cam_head->addWidget(camera_count_);
  cam_head->addStretch();
  auto* cam_help = new ui::HelpButton(QStringLiteral("S6-04 카메라"),
                                      QStringLiteral("지역 트리에서 고릅니다. 하위 일부만 고르면 상위에 '일부' 가 붙습니다."),
                                      QStringLiteral("고르지 않으면 볼 수 있는 카메라 전부에서 찾습니다. 볼 권한이 없는 카메라는 트리에 "
                                                     "나오지 않고 검색 결과에서도 빠집니다(서버가 거름). 권한 밖으로 빠진 대수는 결과 "
                                                     "머리에 따로 표시합니다. 서버: GET /api/v1/regions · GET /api/v1/cameras"),
                                      cams);
  cam_help->setProperty("elementId", QStringLiteral("S6-04-help"));  // objectName 은 helpButton 그대로(공용 원 모양 QSS)
  cam_head->addWidget(cam_help);
  g->addLayout(cam_head);
  camera_tree_ = new QTreeWidget(cams);
  camera_tree_->setObjectName(QStringLiteral("S6-04-list"));
  camera_tree_->setAccessibleName(QStringLiteral("카메라 지역 트리"));
  camera_tree_->setColumnCount(2);
  camera_tree_->setHeaderHidden(true);
  camera_tree_->setRootIsDecorated(false);
  camera_tree_->setIndentation(20);
  camera_tree_->setFrameShape(QFrame::NoFrame);
  camera_tree_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  // 높이 = 보이는 줄 수만큼(fitCameraTree) — 고정 높이는 줄 아래에 빈 띠를 남겼다(와이어프레임: 줄 다음 바로 간격 16)
  camera_tree_->setFixedHeight(m::kTreeRow);
  camera_tree_->setExpandsOnDoubleClick(true);
  camera_tree_->header()->setStretchLastSection(false);
  camera_tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  camera_tree_->header()->setSectionResizeMode(1, QHeaderView::Fixed);
  camera_tree_->header()->resizeSection(1, 40);
  camera_tree_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  connect(camera_tree_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem*, int column) {
    if (column != 0) return;
    refreshTreeMarks();
    refreshHeader();
    markDirty();
  });
  connect(camera_tree_, &QTreeWidget::itemExpanded, this, &EventSearchPage::fitCameraTree);
  connect(camera_tree_, &QTreeWidget::itemCollapsed, this, &EventSearchPage::fitCameraTree);
  g->addWidget(camera_tree_);
  box->addWidget(cams);

  // S6-05 유형 — 심각도 기호(규칙 우선순위) + 이름 + 건수(facets=type)
  QWidget* types = group(inner, &g, m::kSpaceXs);
  types->setObjectName(QStringLiteral("S6-05"));
  auto* type_head = new QHBoxLayout;
  type_head->addWidget(groupTitle(QStringLiteral("유형"), types));
  type_head->addStretch();
  auto* type_help = new ui::HelpButton(QStringLiteral("S6-05 유형"),
                                       QStringLiteral("오른쪽 숫자는 지금 기간 · 카메라 조건에서의 건수입니다."),
                                       QStringLiteral("건수는 서버 facets=type 로 받습니다(서버가 주지 않으면 비어 있음). 연결 끊김 · "
                                                      "녹화 실패는 카메라 이벤트가 아니라 시스템 이벤트입니다. 기호 ◆ 심각 · ▲ 높음 · "
                                                      "● 보통 은 규칙(S19)에서 정한 우선순위입니다."),
                                       types);
  type_help->setProperty("elementId", QStringLiteral("S6-05-help"));  // objectName 은 helpButton 그대로(공용 원 모양 QSS)
  type_head->addWidget(type_help);
  g->addLayout(type_head);
  for (const TypeRow& t : typeRows()) {
    auto* row = new QHBoxLayout;
    row->setSpacing(m::kSpaceSm);
    auto* cb = new QCheckBox(types);
    cb->setObjectName(QStringLiteral("S6-05-%1").arg(t.id));
    cb->setAccessibleName(t.label);
    connect(cb, &QCheckBox::toggled, this, &EventSearchPage::markDirty);
    auto* name = new QLabel(types);
    name->setObjectName(QStringLiteral("S6-05-%1-name").arg(t.id));
    name->setProperty("typeId", t.id);
    name->installEventFilter(this);
    name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto* count = muted(QString(), types);
    count->setObjectName(QStringLiteral("S6-05-%1-count").arg(t.id));
    count->setFont(monoFont(m::kTextSm));
    count->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    type_boxes_[t.id] = cb;
    type_names_[t.id] = name;
    type_counts_[t.id] = count;
    row->addWidget(cb);
    row->addWidget(name, 1);
    row->addWidget(count);
    g->addLayout(row);
  }
  box->addWidget(types);

  // S6-06 확인 상태
  QWidget* ack = group(inner, &g);
  ack->setObjectName(QStringLiteral("S6-06"));
  auto* ack_label = groupTitle(QStringLiteral("확인 상태"), ack);
  acked_ = new QComboBox(ack);
  acked_->setObjectName(QStringLiteral("S6-06-acked"));
  acked_->addItem(QStringLiteral("전체"), static_cast<int>(Acked::Any));
  acked_->addItem(QStringLiteral("미확인만"), static_cast<int>(Acked::Unacked));
  acked_->addItem(QStringLiteral("확인됨만"), static_cast<int>(Acked::Acked));
  acked_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  ack_label->setBuddy(acked_);
  connect(acked_, &QComboBox::currentIndexChanged, this, &EventSearchPage::markDirty);
  g->addWidget(ack_label);
  g->addWidget(acked_);
  box->addWidget(ack);
  box->addStretch();
  scroll->setWidget(inner);
  col->addWidget(scroll, 1);

  auto* foot_w = new QWidget(panel);
  foot_w->setObjectName(QStringLiteral("S6-filter-foot"));
  foot_w->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(foot_w, QStringLiteral("#S6-filter-foot { border-top: 1px solid {{ln}}; }"));
  auto* foot = new QHBoxLayout(foot_w);
  foot->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  foot->setSpacing(m::kSpaceMd);
  search_btn_ = ui::kit::primaryButton(QStringLiteral("검색"), foot_w);
  search_btn_->setObjectName(QStringLiteral("S6-06-search"));
  search_btn_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("검색"), QKeySequence(Qt::Key_Return)));
  connect(search_btn_, &QPushButton::clicked, this, &EventSearchPage::search);
  save_btn_ = ui::kit::secondaryButton(QStringLiteral("필터 저장"), foot_w);
  save_btn_->setObjectName(QStringLiteral("S6-06-save"));
  save_btn_->setEnabled(false);
  save_btn_->setProperty("screenState", QStringLiteral("server_pending"));
  save_btn_->setToolTip(QStringLiteral("서버 준비 중 — 계정 레이아웃 saved_filters"));
  foot->addWidget(search_btn_, 1);
  foot->addWidget(save_btn_);
  connect(save_btn_, &QPushButton::clicked, this, &EventSearchPage::saveFilter);
  if (deps_.model) {
    // 다른 PC · 이 PC 의 저장으로 모델이 바뀌면 칩을 다시 채운다
    connect(deps_.model, &layout::LayoutModel::replaced, this, &EventSearchPage::loadSavedFilters);
    connect(deps_.model, &layout::LayoutModel::changed, this, &EventSearchPage::loadSavedFilters);
  }
  col->addWidget(foot_w);

  for (auto key : {Qt::Key_Return, Qt::Key_Enter}) {
    auto* sc = new QShortcut(QKeySequence(key), panel);
    sc->setContext(Qt::WidgetWithChildrenShortcut);
    connect(sc, &QShortcut::activated, this, &EventSearchPage::search);
  }
  refreshTodRow();
  return panel;
}

QWidget* EventSearchPage::buildCenter() {
  auto* center = new QWidget(this);
  auto* col = new QVBoxLayout(center);
  col->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  col->setSpacing(m::kSpaceLg);

  // S6-07 시각대별 분포 — 서버 facets=hour 가 있을 때만 막대(받은 쪽만으로 그리면 거짓 분포가 된다)
  auto* dist = new QWidget(center);
  dist->setObjectName(QStringLiteral("S6-07"));
  dist->setAttribute(Qt::WA_StyledBackground);
  dist->setFixedHeight(kDistributionHeight);
  auto* dist_box = new QVBoxLayout(dist);
  dist_box->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceLg);
  dist_box->setSpacing(m::kSpaceXs);
  auto* dist_head = new QHBoxLayout;
  dist_head->setSpacing(m::kSpaceMd);
  dist_head->addWidget(groupTitle(QStringLiteral("시각대별 분포"), dist));
  dist_period_ = muted(QString(), dist);
  dist_period_->setObjectName(QStringLiteral("S6-07-period"));
  dist_period_->setFont(ui::uiFont(m::kTextSm));
  dist_head->addWidget(dist_period_);
  dist_head->addStretch();
  dist_head->addWidget(swatch(QStringLiteral("ac"), QStringLiteral("포함"), dist));
  dist_head->addWidget(swatch(QStringLiteral("ln3"), QStringLiteral("제외"), dist));
  dist_head->addWidget(new ui::HelpButton(
      QStringLiteral("S6-07 시각대별 분포"),
      QStringLiteral("24시간 막대로 이벤트가 몰리는 시각을 봅니다. 막대를 누르면 그 한 시간만 결과에 남깁니다."),
      QStringLiteral("다시 누르거나 결과 머리의 칩 ✕ 로 해제합니다. 시각대 조건 밖의 막대는 흐리게 보입니다. 서버 facets=hour "
                     "로 받으며, 시각은 이 PC 의 시간대로 표시합니다. 키보드: ←/→ 로 막대, Enter 로 고르기."),
      dist));
  dist_box->addLayout(dist_head);
  bars_ = new HourBars;
  connect(bars_, &HourBars::hourClicked, this, &EventSearchPage::pickHour);
  dist_state_ = new ui::kit::ScreenState(bars_, dist);
  dist_state_->setObjectName(QStringLiteral("S6-07-state"));
  dist_box->addWidget(dist_state_, 1);
  col->addWidget(dist);

  // S6-08 결과 머리 — 건수 · 소요 · 시각 칩 · 권한 밖 · 썸네일/목록 · CSV · ?(와이어프레임 그대로)
  result_head_ = new QWidget(center);
  result_head_->setObjectName(QStringLiteral("S6-08"));
  auto* head = new QHBoxLayout(result_head_);
  head->setContentsMargins(0, 0, 0, 0);
  head->setSpacing(m::kSpaceMd);
  count_ = new QLabel(result_head_);
  count_->setObjectName(QStringLiteral("S6-08-count"));
  count_->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  meta_ = muted(QString(), result_head_);
  meta_->setObjectName(QStringLiteral("S6-08-meta"));
  meta_->setFont(ui::uiFont(m::kTextSm));
  hour_chip_ = chipButton(QStringLiteral("S6-08-hour"), QString(), result_head_);
  hour_chip_->setChecked(true);
  hour_chip_->setAccessibleName(QStringLiteral("시각 거름 해제"));
  hour_chip_->setToolTip(QStringLiteral("시각 거름 해제"));
  connect(hour_chip_, &QToolButton::clicked, this, [this] { pickHour(-1); });
  excluded_ = new QLabel(result_head_);
  excluded_->setObjectName(QStringLiteral("S6-08-excluded"));
  excluded_->setProperty("chipLabel", true);
  head->addWidget(count_);
  head->addWidget(meta_);
  head->addWidget(hour_chip_);
  head->addWidget(excluded_);
  head->addStretch();
  view_group_ = new QButtonGroup(this);
  auto* thumbs = new QToolButton;
  thumbs->setObjectName(QStringLiteral("S6-08-thumbs"));
  thumbs->setText(QStringLiteral("썸네일"));
  thumbs->setCheckable(true);
  auto* list = new QToolButton;
  list->setObjectName(QStringLiteral("S6-08-list"));
  list->setText(QStringLiteral("목록"));
  list->setCheckable(true);
  QWidget* seg = segmentWidget(QStringLiteral("S6-08-view"), view_group_,
                               {{thumbs, static_cast<int>(View::Thumb)}, {list, static_cast<int>(View::List)}}, result_head_);
  seg->setAccessibleName(QStringLiteral("결과 보기"));
  connect(view_group_, &QButtonGroup::idClicked, this, [this](int id) { setView(static_cast<View>(id)); });
  csv_btn_ = ui::kit::secondaryButton(QStringLiteral("CSV"), result_head_);
  csv_btn_->setObjectName(QStringLiteral("S6-08-csv"));
  connect(csv_btn_, &QPushButton::clicked, this, &EventSearchPage::exportCsv);
  head->addWidget(seg);
  head->addWidget(csv_btn_);
  auto* help = new ui::HelpButton(
      QStringLiteral("S6-08 결과"),
      QStringLiteral("최신순으로 보이고, 아래로 스크롤하면 다음 묶음을 이어서 불러옵니다."),
      QStringLiteral("검색 중: 진행 표시와 [취소]. 0건: 원인과 넓히기 버튼. 오류: 서버 응답이 없으면 '검색하지 못했습니다 · 다시 "
                     "시도', 결과는 직전 것을 흐리게 유지. 서버 전환 중이면 전환 뒤 자동으로 다시 요청합니다. 두 번 누르거나 "
                     "Enter = 그 시점 재생(5초 전부터). 여러 개를 골라(Ctrl · Shift) 오른쪽 단추 메뉴로 내려받기 · 내보내기. CSV 는 "
                     "지금 조건의 전체 결과(최대 10만 건)를 내려받고 감사 로그에 남깁니다."),
      result_head_);
  head->addWidget(help);
  col->addWidget(result_head_);

  // S6-09 결과 — 카드(썸네일) · 표(목록)가 같은 모델 · 선택을 쓴다. 검색 중이면 진행 카드 + 자리표시 카드.
  model_ = new QStandardItemModel(0, ColCount, this);
  model_->setHorizontalHeaderLabels(
      {QStringLiteral("시각"), QStringLiteral("유형"), QStringLiteral("카메라"), QStringLiteral("확인")});
  views_ = new QStackedWidget;
  views_->setObjectName(QStringLiteral("S6-09"));
  table_ = new ui::kit::DataTable;
  table_->setObjectName(QStringLiteral("S6-09-list"));
  table_->setModel(model_);
  // 서버가 최신순으로 이어 주는 목록이라 머리 정렬은 끈다(정렬하면 다음 묶음이 엉뚱한 자리에 붙는다)
  table_->setSortingEnabled(false);
  table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->horizontalHeader()->resizeSection(ColTime, 150);
  table_->horizontalHeader()->resizeSection(ColType, 140);
  table_->horizontalHeader()->resizeSection(ColCamera, 240);

  card_delegate_ = new EventCardDelegate(
      {[this](int row) { return row < events_.size() ? snapshots_.value(events_[row].id) : QPixmap(); },
       [this](int row) {
         return row < events_.size() ? QDateTime::fromMSecsSinceEpoch(events_[row].start_us / 1000, deps_.zone)
                                           .toString(QStringLiteral("MM-dd HH:mm:ss"))
                                     : QString();
       },
       [this] {
         if (snapshot_state_ == QLatin1String("server_pending")) return QStringLiteral("스냅샷 서버 준비 중");
         if (snapshot_state_ == QLatin1String("no_permission")) return QStringLiteral("스냅샷 권한 없음");
         if (snapshot_state_ == QLatin1String("available")) return QStringLiteral("스냅샷 없음");
         return QString();
       }},
      this);
  cards_ = new QListView;
  cards_->setObjectName(QStringLiteral("S6-09-cards"));
  cards_->setViewMode(QListView::IconMode);
  cards_->setFlow(QListView::LeftToRight);
  cards_->setWrapping(true);
  cards_->setResizeMode(QListView::Adjust);
  cards_->setMovement(QListView::Static);
  cards_->setUniformItemSizes(true);
  cards_->setSpacing(0);
  cards_->setFrameShape(QFrame::NoFrame);
  cards_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  cards_->setSelectionBehavior(QAbstractItemView::SelectRows);
  cards_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  cards_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  cards_->setItemDelegate(card_delegate_);
  cards_->setModel(model_);
  cards_->setSelectionModel(table_->selectionModel());
  cards_->viewport()->installEventFilter(this);
  cards_->setAccessibleName(QStringLiteral("결과 카드"));

  // 검색 중(와이어프레임 isSearching) — 진행 카드(스피너 · "검색 중…" · n대 · 기간 · [취소]) + 자리표시 카드 8장
  progress_ = new QWidget;
  progress_->setObjectName(QStringLiteral("S6-08-searching"));
  auto* pcol = new QVBoxLayout(progress_);
  pcol->setContentsMargins(0, 0, 0, 0);
  pcol->setSpacing(m::kSpaceMd + 2);
  auto* pcard = new QWidget(progress_);
  pcard->setObjectName(QStringLiteral("S6-08-progress"));
  pcard->setAttribute(Qt::WA_StyledBackground);
  auto* prow = new QHBoxLayout(pcard);
  prow->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
  prow->setSpacing(m::kSpaceMd + 2);
  prow->addWidget(new Spinner(pcard));
  auto* ptext = new QLabel(QStringLiteral("검색 중…"), pcard);
  ptext->setObjectName(QStringLiteral("S6-08-progress-text"));
  prow->addWidget(ptext);
  progress_meta_ = muted(QString(), pcard);
  progress_meta_->setObjectName(QStringLiteral("S6-08-progress-meta"));
  progress_meta_->setFont(ui::uiFont(m::kTextSm));
  prow->addWidget(progress_meta_);
  prow->addStretch();
  cancel_btn_ = ui::kit::ghostButton(QStringLiteral("취소"), pcard);
  cancel_btn_->setObjectName(QStringLiteral("S6-08-cancel"));
  cancel_btn_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("검색 취소"), QKeySequence(Qt::Key_Escape)));
  connect(cancel_btn_, &QPushButton::clicked, this, &EventSearchPage::cancelSearch);
  prow->addWidget(cancel_btn_);
  pcol->addWidget(pcard);
  skeletons_ = new SkeletonGrid(kSkeletons, progress_);
  pcol->addWidget(skeletons_, 1);
  auto* esc = new QShortcut(QKeySequence(Qt::Key_Escape), progress_);
  esc->setContext(Qt::WidgetWithChildrenShortcut);
  connect(esc, &QShortcut::activated, this, &EventSearchPage::cancelSearch);

  views_->addWidget(cards_);
  views_->addWidget(table_);
  views_->addWidget(progress_);

  connect(table_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
    refreshHeader();
    refreshDetail();
  });
  connect(table_->selectionModel(), &QItemSelectionModel::currentChanged, this, &EventSearchPage::refreshDetail);
  connect(table_, &QAbstractItemView::activated, this, &EventSearchPage::playSelected);
  connect(cards_, &QAbstractItemView::activated, this, &EventSearchPage::playSelected);
  for (QAbstractItemView* v : {static_cast<QAbstractItemView*>(table_), static_cast<QAbstractItemView*>(cards_)}) {
    connect(v->verticalScrollBar(), &QScrollBar::valueChanged, this, [this, v](int value) {
      const int rows_px = v == cards_ ? EventCardDelegate::cardHeight() * 2 : m::kRow * kLoadMoreRows;
      if (value >= v->verticalScrollBar()->maximum() - rows_px) loadMore();
    });
    // 여러 개를 골라 내려받기 · 내보내기(다운로드 S23 · 반출 S5 진입점) — 머리 줄에 두지 않고 오른쪽 단추 메뉴로
    v->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(v, &QWidget::customContextMenuRequested, this,
            [this, v](const QPoint& pos) { showResultMenu(v->viewport()->mapToGlobal(pos)); });
  }
  result_state_ = new ui::kit::ScreenState(views_, center);
  result_state_->setObjectName(QStringLiteral("S6-09-state"));
  connect(result_state_, &ui::kit::ScreenState::retryRequested, this, &EventSearchPage::retrySearch);
  connect(result_state_, &ui::kit::ScreenState::actionRequested, this, [this] {
    setPeriod(Period::ThisMonth);
    search();
  });
  // 0건 카드에 [필터 초기화] 를 [이번 달로 넓히기] 옆에 더한다(공용 ScreenState 의 행동 버튼은 하나뿐)
  if (auto* action = result_state_->findChild<QPushButton*>(QStringLiteral("stateAction"))) {
    if (auto* lay = qobject_cast<QBoxLayout*>(action->parentWidget()->layout())) {
      empty_reset_ = ui::kit::secondaryButton(QStringLiteral("필터 초기화"), action->parentWidget());
      empty_reset_->setObjectName(QStringLiteral("S6-08-reset"));
      lay->insertWidget(lay->indexOf(action) + 1, empty_reset_, 0, Qt::AlignHCenter);
      empty_reset_->hide();
      connect(empty_reset_, &QPushButton::clicked, this, [this] {
        resetFilter();
        search();
      });
    }
    connect(result_state_, &ui::kit::ScreenState::stateChanged, action, [action](ui::kit::ScreenState::State s) {
      // 0건의 [이번 달로 넓히기] 는 주 버튼(와이어프레임), 오류의 [다시 시도] 는 보조
      action->setProperty("kind", s == ui::kit::ScreenState::State::Empty ? "primary" : "secondary");
      ui::kit::repolish(action);
    });
  }
  connect(result_state_, &ui::kit::ScreenState::stateChanged, this, [this](ui::kit::ScreenState::State s) {
    if (empty_reset_ && s != ui::kit::ScreenState::State::Empty) empty_reset_->hide();
  });
  col->addWidget(result_state_, 1);
  return center;
}

QWidget* EventSearchPage::buildDetail() {
  auto* panel = new QWidget(this);
  panel->setObjectName(QStringLiteral("S6-10"));
  panel->setAttribute(Qt::WA_StyledBackground);
  panel->setFixedWidth(kDetailWidth);
  auto* col = new QVBoxLayout(panel);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  auto* head = new SectionHeader(QStringLiteral("선택한 이벤트"), SectionHeader::Level::Panel, panel);
  head->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  head->setHelp(QStringLiteral("S6-10 이벤트 상세"),
                QStringLiteral("스냅샷과 원천 정보를 봅니다. [이 시점 재생]은 이벤트 5초 전부터 재생 화면(S4)을 엽니다."),
                QStringLiteral("스냅샷은 카메라가 보낸 JPEG 를 서버에서 복호화해 보여 줍니다(GET /api/v1/events/{id}/snapshot). "
                               "원천은 ONVIF 토픽과 규칙 이름입니다. 클립은 규칙에서 정한 사전 · 사후 길이로 저장됩니다. 알람 번호를 "
                               "누르면 알람 콘솔(S16)에서 그 알람을 엽니다."));
  col->addWidget(head);

  auto* body = new QVBoxLayout;
  body->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  body->setSpacing(m::kSpaceLg);
  auto* snapshot = new QWidget(panel);
  snapshot->setObjectName(QStringLiteral("S6-10-snapshot"));
  snapshot->setAttribute(Qt::WA_StyledBackground);
  snapshot->setFixedHeight(kSnapshotHeight);
  auto* snap_box = new QVBoxLayout(snapshot);
  snap_box->setContentsMargins(1, 1, 1, 1);
  snap_view_ = new SnapshotView;
  snap_state_ = new ui::kit::ScreenState(snap_view_, snapshot);
  snap_state_->setObjectName(QStringLiteral("S6-10-snapshot-state"));
  snap_box->addWidget(snap_state_);
  body->addWidget(snapshot);

  detail_empty_ = muted(QStringLiteral("결과에서 이벤트를 고르세요"), panel);
  detail_empty_->setObjectName(QStringLiteral("S6-10-empty"));
  body->addWidget(detail_empty_);

  detail_body_ = new QWidget(panel);
  auto* dcol = new QVBoxLayout(detail_body_);
  dcol->setContentsMargins(0, 0, 0, 0);
  dcol->setSpacing(m::kSpaceLg);
  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(m::kSpaceLg);
  grid->setVerticalSpacing(m::kSpaceSm);
  int row = 0;
  auto field = [&](const QString& name, const QString& id) {
    auto* v = new QLabel(detail_body_);
    v->setObjectName(id);
    v->setWordWrap(true);
    v->setTextInteractionFlags(Qt::TextSelectableByMouse);
    v->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    grid->addWidget(muted(name, detail_body_), row, 0, Qt::AlignTop);
    grid->addWidget(v, row++, 1);
    return v;
  };
  d_type_ = field(QStringLiteral("유형"), QStringLiteral("S6-10-type"));
  d_range_ = field(QStringLiteral("시각"), QStringLiteral("S6-10-range"));
  d_camera_ = field(QStringLiteral("카메라"), QStringLiteral("S6-10-camera"));
  d_source_ = field(QStringLiteral("원천"), QStringLiteral("S6-10-source"));
  field(QStringLiteral("클립"), QStringLiteral("S6-10-clip"))->setText(clipLabel());
  d_ack_ = field(QStringLiteral("확인"), QStringLiteral("S6-10-ack"));
  d_alarm_ = field(QStringLiteral("알람"), QStringLiteral("S6-10-alarm"));
  // 알람 번호 = 알람 콘솔(S16) 링크
  d_alarm_->setTextFormat(Qt::RichText);
  d_alarm_->setTextInteractionFlags(Qt::TextBrowserInteraction);
  d_alarm_->setOpenExternalLinks(false);
  connect(d_alarm_, &QLabel::linkActivated, this, [this](const QString&) { openAlarm(); });
  d_range_->setFont(monoFont(m::kTextSm));
  d_source_->setFont(monoFont(m::kTextXs));
  grid->setColumnStretch(1, 1);
  dcol->addLayout(grid);

  // 알람에 연결된 이벤트의 확인 — 라이브 이벤트 패널 · 알람 화면과 같은 조치 메모(필수)
  memo_box_ = new QWidget(detail_body_);
  memo_box_->setObjectName(QStringLiteral("S6-11-memo"));
  memo_box_->setAttribute(Qt::WA_StyledBackground);
  auto* memo_col = new QVBoxLayout(memo_box_);
  memo_col->setContentsMargins(m::kSpaceMd + 2, m::kSpaceMd + 2, m::kSpaceMd + 2, m::kSpaceMd + 2);
  memo_col->setSpacing(m::kSpaceMd);
  auto* memo_head = new QHBoxLayout;
  memo_head->setSpacing(m::kSpaceSm);
  auto* memo_label = groupTitle(QStringLiteral("조치 메모"), memo_box_);
  auto* required = new QLabel(QStringLiteral("필수"), memo_box_);
  required->setObjectName(QStringLiteral("S6-11-memo-required"));
  required->setFont(ui::uiFont(m::kTextXs));
  memo_head->addWidget(memo_label);
  memo_head->addWidget(required);
  memo_head->addStretch();
  memo_head->addWidget(new ui::HelpButton(
      QStringLiteral("알람 연결 이벤트 확인"),
      QStringLiteral("알람으로 올라간 이벤트는 메모 없이 확인할 수 없습니다. 여기서 확인하면 알람 콘솔(S16)의 조치 완료와 같은 "
                     "기록이 남습니다."),
      QStringLiteral("라이브 이벤트 패널(S1) · 알람 콘솔 · 이 화면 어디서 확인해도 같은 메모 창이 열립니다. 메모 · 담당자 · "
                     "시각은 감사 로그와 근무 일지로 갑니다. 정보 이벤트(알람 아님)는 메모 없이 한 번에 확인됩니다."),
      memo_box_));
  memo_ = new QPlainTextEdit(memo_box_);
  memo_->setObjectName(QStringLiteral("S6-11-memo-text"));
  memo_->setAccessibleName(QStringLiteral("조치 메모 필수"));
  memo_->setPlaceholderText(QStringLiteral("예: 순찰조 확인, 외부인 귀가 조치"));
  memo_->setFixedHeight(m::kRow * 2 + m::kSpaceMd);
  memo_label->setBuddy(memo_);
  auto* memo_btns = new QHBoxLayout;
  memo_btns->setSpacing(m::kSpaceSm);
  memo_ok_ = ui::kit::primaryButton(QStringLiteral("확인 기록"), memo_box_);
  memo_ok_->setObjectName(QStringLiteral("S6-11-memo-ok"));
  QPushButton* memo_cancel = ui::kit::ghostButton(QStringLiteral("취소"), memo_box_);
  memo_cancel->setObjectName(QStringLiteral("S6-11-memo-cancel"));
  connect(memo_, &QPlainTextEdit::textChanged, this, [this] {
    const bool ok = !memo_->toPlainText().trimmed().isEmpty();
    memo_ok_->setEnabled(ok);
    memo_ok_->setToolTip(ok ? QString() : QStringLiteral("조치 메모를 적어야 확인할 수 있습니다"));
  });
  connect(memo_ok_, &QPushButton::clicked, this, [this] {
    if (const EventItem* ev = currentEvent()) ack(*ev, memo_->toPlainText().trimmed());
  });
  connect(memo_cancel, &QPushButton::clicked, this, &EventSearchPage::hideMemo);
  memo_btns->addWidget(memo_ok_);
  memo_btns->addWidget(memo_cancel);
  memo_btns->addStretch();
  memo_col->addLayout(memo_head);
  memo_col->addWidget(memo_);
  memo_col->addLayout(memo_btns);
  memo_box_->hide();
  memo_ok_->setEnabled(false);
  memo_ok_->setToolTip(QStringLiteral("조치 메모를 적어야 확인할 수 있습니다"));
  dcol->addWidget(memo_box_);

  // S6-11 조치
  auto* acts = new QHBoxLayout;
  acts->setSpacing(m::kSpaceSm);
  play_btn_ = ui::kit::primaryButton(QStringLiteral("이 시점 재생"), detail_body_);
  play_btn_->setObjectName(QStringLiteral("S6-11-play"));
  play_btn_->setToolTip(QStringLiteral("이벤트 5초 전부터 재생 화면(S4)"));
  connect(play_btn_, &QPushButton::clicked, this, &EventSearchPage::playSelected);
  ack_btn_ = ui::kit::secondaryButton(QStringLiteral("확인"), detail_body_);
  ack_btn_->setObjectName(QStringLiteral("S6-11-ack"));
  connect(ack_btn_, &QPushButton::clicked, this, &EventSearchPage::acknowledgeCurrent);
  detail_export_ = ui::kit::secondaryButton(QStringLiteral("내보내기"), detail_body_);
  detail_export_->setObjectName(QStringLiteral("S6-11-export"));
  // 고른 이벤트(여러 개면 모두)의 구간을 내보내기(S5)
  connect(detail_export_, &QPushButton::clicked, this, &EventSearchPage::exportSelected);
  bookmark_btn_ = new QToolButton(detail_body_);
  bookmark_btn_->setObjectName(QStringLiteral("S6-11-bookmark"));
  bookmark_btn_->setIcon(bookmarkIcon());
  bookmark_btn_->setIconSize(QSize(m::kIcon, m::kIcon));
  bookmark_btn_->setFixedSize(m::kControl, m::kControl);
  bookmark_btn_->setAccessibleName(QStringLiteral("북마크"));
  bookmark_btn_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("북마크"), QKeySequence(Qt::Key_B)));
  connect(bookmark_btn_, &QToolButton::clicked, this, &EventSearchPage::bookmarkCurrent);
  auto* bsc = new QShortcut(QKeySequence(Qt::Key_B), this);
  bsc->setContext(Qt::WidgetWithChildrenShortcut);
  connect(bsc, &QShortcut::activated, this, &EventSearchPage::bookmarkCurrent);
  acts->addWidget(play_btn_);
  acts->addWidget(ack_btn_);
  acts->addWidget(detail_export_);
  acts->addWidget(bookmark_btn_);
  acts->addStretch();
  dcol->addLayout(acts);
  body->addWidget(detail_body_);
  body->addStretch();
  col->addLayout(body, 1);
  return panel;
}

bool EventSearchPage::eventFilter(QObject* watched, QEvent* event) {
  if (cards_ && watched == cards_->viewport() && event->type() == QEvent::Resize) layoutCards();
  if (event->type() == QEvent::MouseButtonRelease) {
    const QString type = watched->property("typeId").toString();
    if (!type.isEmpty())
      if (QCheckBox* cb = type_boxes_.value(type)) cb->toggle();
  }
  return QWidget::eventFilter(watched, event);
}

void EventSearchPage::layoutCards() {
  const int w = cards_->viewport()->width();
  // CSS repeat(auto-fill, minmax(180px, 1fr)) 와 같은 열 수 — 마지막 열 뒤에는 간격이 없다
  const int cols = std::max(1, (w + EventCardDelegate::kGap) / (kCardMinWidth + EventCardDelegate::kGap));
  // QListView 는 칸 끝이 뷰포트 너비와 같으면 줄을 바꾼다 — 1px 남긴다
  const int cw = std::max(kCardMinWidth, (w - 1) / cols);
  card_delegate_->setCardWidth(cw);
  cards_->setGridSize(QSize(cw, EventCardDelegate::cardHeight() + EventCardDelegate::kGap));
}

// ---------------------------------------------------------------- 카메라 · 지역 · 저장한 필터

void EventSearchPage::refreshCameras() {
  if (!deps_.rest) return;
  QPointer<EventSearchPage> self(this);
  // 지역(트리) — 없거나 권한이 없으면 평면 목록
  deps_.rest->get(QStringLiteral("/api/v1/regions"), [self](net::ApiResult r) {
    if (!self) return;
    self->regions_json_ = r.ok && r.body.is_array() ? r.body : json();
    self->region_paths_ = regionPaths(self->regions_json_);
    if (self->cameras_json_.is_array()) {
      QStringList checked = self->pending_cameras_;
      for (const QString& id : self->query().cameras)
        if (!checked.contains(id)) checked << id;
      self->rebuildCameraTree(checked);
    }
    self->refreshDetail();
  });
  deps_.rest->get(QStringLiteral("/api/v1/cameras"), [self](net::ApiResult r) {
    if (!self || !r.ok || !r.body.is_array()) return;
    QStringList checked = self->pending_cameras_;
    self->pending_cameras_.clear();
    for (const QString& id : self->query().cameras)
      if (!checked.contains(id)) checked << id;
    self->cameras_json_ = r.body;
    self->camera_perms_.clear();
    for (const json& c : r.body) {
      if (!c.is_object() || !c.contains("id") || !c["id"].is_string()) continue;
      const QString id = qs(c["id"].get<std::string>());
      if (c.contains("effective_perms") && c["effective_perms"].is_number_unsigned())
        self->camera_perms_[id] = c["effective_perms"].get<quint32>();
      self->names_[id] = c.contains("name") && c["name"].is_string() ? qs(c["name"].get<std::string>()) : QString();
      if (c.contains("region_id") && c["region_id"].is_string()) self->camera_region_[id] = qs(c["region_id"].get<std::string>());
    }
    self->rebuildCameraTree(checked);
    emit self->cameraNamesChanged(self->names_);
    emit self->cameraPermsChanged(self->camera_perms_);
    self->refreshHeader();
    // 이름이 새로 왔으면 결과 표의 카메라 칸도 다시
    for (int row = 0; row < self->model_->rowCount() && row < self->events_.size(); ++row)
      self->model_->item(row, ColCamera)->setText(self->cameraShort(self->events_[row].camera));
    self->refreshDetail();
  });
  loadSavedFilters();
}

void EventSearchPage::rebuildCameraTree(const QStringList& checked) {
  const QSignalBlocker block(camera_tree_);
  camera_tree_->clear();
  QMap<QString, QTreeWidgetItem*> regions;
  // 지역 항목(부모가 먼저 오지 않아도 되게 두 번)
  if (regions_json_.is_array()) {
    for (const json& r : regions_json_) {
      if (!r.is_object() || !r.contains("id") || !r["id"].is_string()) continue;
      const QString id = qs(r["id"].get<std::string>());
      auto* it = new QTreeWidgetItem;
      it->setText(0, r.contains("name") && r["name"].is_string() ? qs(r["name"].get<std::string>()) : id);
      it->setData(0, Qt::UserRole, id);
      it->setData(0, kKindRole, QStringLiteral("region"));
      it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
      it->setCheckState(0, Qt::Unchecked);
      regions[id] = it;
    }
    for (const json& r : regions_json_) {
      if (!r.is_object() || !r.contains("id") || !r["id"].is_string()) continue;
      QTreeWidgetItem* it = regions.value(qs(r["id"].get<std::string>()));
      const QString parent = r.contains("parent_id") && r["parent_id"].is_string() ? qs(r["parent_id"].get<std::string>()) : QString();
      if (QTreeWidgetItem* p = regions.value(parent); p && p != it)
        p->addChild(it);
      else
        camera_tree_->addTopLevelItem(it);
    }
  }
  if (cameras_json_.is_array()) {
    for (const json& c : cameras_json_) {
      if (!c.is_object() || !c.contains("id") || !c["id"].is_string()) continue;
      const QString id = qs(c["id"].get<std::string>());
      auto* it = new QTreeWidgetItem;
      it->setText(0, cameraName(id));
      it->setData(0, Qt::UserRole, id);
      it->setData(0, kKindRole, QStringLiteral("camera"));
      it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
      it->setCheckState(0, checked.contains(id) ? Qt::Checked : Qt::Unchecked);
      if (QTreeWidgetItem* r = regions.value(camera_region_.value(id)))
        r->addChild(it);
      else
        camera_tree_->addTopLevelItem(it);
    }
  }
  // 카메라가 하나도 없는 지역은 뺀다(고를 것이 없다). 아래에서 위로 센다.
  std::function<int(QTreeWidgetItem*)> count = [&](QTreeWidgetItem* it) {
    if (it->data(0, kKindRole).toString() == QLatin1String("camera")) return 1;
    int n = 0;
    for (int i = it->childCount() - 1; i >= 0; --i) {
      const int c = count(it->child(i));
      if (c == 0) delete it->takeChild(i);
      n += c;
    }
    it->setData(0, kCountRole, n);
    return n;
  };
  for (int i = camera_tree_->topLevelItemCount() - 1; i >= 0; --i)
    if (count(camera_tree_->topLevelItem(i)) == 0) delete camera_tree_->takeTopLevelItem(i);
  camera_tree_->setRootIsDecorated(false);
  refreshTreeMarks();
  expandCameraTree();
}

void EventSearchPage::expandCameraTree() {
  // 와이어프레임: 지역까지만 보이고, 일부만 고른 지역은 펴서 무엇을 골랐는지 보인다(본관동 일부 › 정문).
  // 아무것도 고르지 않았으면 하위 지역이 있는 지역만 편다(구조가 보이게). 카메라만 있는 지역은 접는다.
  const bool none = query().cameras.isEmpty();
  std::function<void(QTreeWidgetItem*)> expand = [&](QTreeWidgetItem* it) {
    bool has_region = false;
    for (int i = 0; i < it->childCount(); ++i)
      if (it->child(i)->data(0, kKindRole).toString() == QLatin1String("region")) {
        has_region = true;
        expand(it->child(i));
      }
    it->setExpanded(has_region && (none || it->checkState(0) == Qt::PartiallyChecked));
  };
  {
    const QSignalBlocker block(camera_tree_);
    for (int i = 0; i < camera_tree_->topLevelItemCount(); ++i) expand(camera_tree_->topLevelItem(i));
  }
  fitCameraTree();
}

void EventSearchPage::fitCameraTree() {
  // 보이는 줄 수만큼 높인다(최대 kTreeMaxRows 줄 — 넘으면 트리 안에서 스크롤)
  int rows = 0;
  for (QTreeWidgetItemIterator it(camera_tree_); *it; ++it) {
    bool shown = true;
    for (QTreeWidgetItem* p = (*it)->parent(); p; p = p->parent())
      if (!p->isExpanded()) shown = false;
    if (shown) ++rows;
  }
  const int hint = camera_tree_->topLevelItemCount() > 0 ? camera_tree_->sizeHintForRow(0) : -1;
  const int row_h = hint > 0 ? hint : m::kTreeRow;
  camera_tree_->setFixedHeight(std::clamp(rows, 1, kTreeMaxRows) * row_h + 2 * camera_tree_->frameWidth());
}

void EventSearchPage::refreshTreeMarks() {
  const QSignalBlocker block(camera_tree_);
  const ui::ThemeManager& theme = ui::ThemeManager::instance();
  std::function<void(QTreeWidgetItem*)> mark = [&](QTreeWidgetItem* it) {
    if (it->data(0, kKindRole).toString() == QLatin1String("region")) {
      const Qt::CheckState st = it->checkState(0);
      // 일부만 골랐으면 "일부", 다 골랐으면 아래 카메라 수, 안 골랐으면 비움(와이어프레임)
      it->setText(1, st == Qt::PartiallyChecked ? QStringLiteral("일부")
                     : st == Qt::Checked       ? QString::number(it->data(0, kCountRole).toInt())
                                               : QString());
      it->setForeground(1, theme.color(st == Qt::PartiallyChecked ? u"tx2" : u"tx3"));
      it->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
      it->setFont(1, ui::uiFont(st == Qt::PartiallyChecked ? m::kTextXs : m::kTextSm));
      it->setToolTip(0, QStringLiteral("%1 — 카메라 %2대").arg(it->text(0)).arg(it->data(0, kCountRole).toInt()));
    }
    for (int i = 0; i < it->childCount(); ++i) mark(it->child(i));
  };
  for (int i = 0; i < camera_tree_->topLevelItemCount(); ++i) mark(camera_tree_->topLevelItem(i));
}

void EventSearchPage::setCheckedCameras(const QStringList& ids) {
  {
    const QSignalBlocker block(camera_tree_);
    QList<QTreeWidgetItem*> all;
    for (int i = 0; i < camera_tree_->topLevelItemCount(); ++i) cameraItems(camera_tree_->topLevelItem(i), &all);
    for (QTreeWidgetItem* it : all) it->setCheckState(0, ids.contains(it->data(0, Qt::UserRole).toString()) ? Qt::Checked : Qt::Unchecked);
  }
  refreshTreeMarks();
  // 목록이 아직 오지 않았으면 오면 체크한다
  pending_cameras_ = cameraTotal() == 0 ? ids : QStringList();
  expandCameraTree();
}

void EventSearchPage::setCheckedTypes(const QStringList& server_types) {
  pending_type_.clear();
  QStringList left = server_types;
  for (const TypeRow& t : typeRows()) {
    QCheckBox* cb = type_boxes_.value(t.id);
    // 줄의 유형이 모두 들어 있을 때만 그 줄을 켠다(묶음 줄의 한 유형만 원하면 칸 밖 유형으로 싣는다)
    const bool on = std::all_of(t.types.begin(), t.types.end(), [&](const QString& x) { return server_types.contains(x); });
    const QSignalBlocker block(cb);
    cb->setChecked(on);
    if (on)
      for (const QString& x : t.types) left.removeAll(x);
  }
  pending_type_ = left.join(QLatin1Char(','));
}

int EventSearchPage::cameraTotal() const {
  QList<QTreeWidgetItem*> all;
  for (int i = 0; i < camera_tree_->topLevelItemCount(); ++i) cameraItems(camera_tree_->topLevelItem(i), &all);
  return static_cast<int>(all.size());
}

void EventSearchPage::loadSavedFilters() {
  // 공용 계정 레이아웃 모델이 있으면 그것이 정본이다(저장도 그리로)
  if (deps_.model) return showSavedFilters(savedFiltersFromLayout(nlohmann::json{{"saved_filters", deps_.model->savedFilters()}}));
  if (!deps_.rest) return;
  QPointer<EventSearchPage> self(this);
  deps_.rest->get(kLayoutPath, [self](net::ApiResult r) {
    if (!self) return;
    self->showSavedFilters(r.ok ? savedFiltersFromLayout(r.body) : std::nullopt);
  });
}

void EventSearchPage::showSavedFilters(const std::optional<QList<SavedFilter>>& list) {
  EventSearchPage* self = this;
  {
    if (!list) {
      // 계정 레이아웃에 saved_filters 칸이 없다(또는 레이아웃 API 가 없다) — 가짜 칩을 두지 않는다
      self->saved_.clear();
      self->rebuildSavedChips();
      self->saved_state_->setText(QStringLiteral("서버 준비 중 — 계정 레이아웃 saved_filters"));
      self->saved_state_->setProperty("screenState", QStringLiteral("server_pending"));
      self->saved_state_->show();
      self->save_btn_->setProperty("screenState", QStringLiteral("server_pending"));
      self->save_btn_->setToolTip(QStringLiteral("서버 준비 중 — 계정 레이아웃 saved_filters"));
      return;
    }
    self->saved_ = *list;
    self->rebuildSavedChips();
    self->saved_state_->setText(QStringLiteral("저장한 필터가 없습니다"));
    self->saved_state_->setProperty("screenState", self->saved_.isEmpty() ? QStringLiteral("empty") : QStringLiteral("ready"));
    self->saved_state_->setVisible(self->saved_.isEmpty());
    // 저장은 공용 계정 레이아웃 모델(→ LayoutSync · If-Match)로만 — 모델이 없으면 비활성
    const bool can_save = self->deps_.model != nullptr;
    self->save_btn_->setEnabled(can_save);
    self->save_btn_->setProperty("screenState", can_save ? QStringLiteral("ready") : QStringLiteral("server_pending"));
    self->save_btn_->setToolTip(can_save ? QStringLiteral("지금 조건을 이름으로 저장 — 계정 레이아웃에 저장되어 다른 PC 에서도 같습니다")
                                         : QStringLiteral("준비 중 — 계정 레이아웃 동기화(PUT /api/v1/me/layout, If-Match)에 저장 경로가 필요합니다"));
  }
}

void EventSearchPage::rebuildSavedChips() {
  for (QAbstractButton* b : saved_group_->buttons()) {
    saved_group_->removeButton(b);
    delete b;
  }
  for (const SavedFilter& f : saved_) {
    QToolButton* b = chipButton(QStringLiteral("S6-01-%1").arg(f.id), f.name, saved_chips_);
    fitChip(b);
    b->setToolTip(f.shared ? QStringLiteral("팀에 공유된 필터 — 누르면 바로 검색") : QStringLiteral("누르면 바로 검색"));
    b->setChecked(f.id == saved_id_);
    saved_group_->addButton(b);
    saved_box_->addWidget(b);
    const QString id = f.id;
    connect(b, &QToolButton::clicked, this, [this, id] { pickSaved(id); });
  }
}

void EventSearchPage::pickSaved(const QString& id) {
  auto it = std::find_if(saved_.begin(), saved_.end(), [&](const SavedFilter& f) { return f.id == id; });
  if (it == saved_.end()) return;
  applySaved(*it);
  search();
}

void EventSearchPage::saveFilter() {
  if (!deps_.model) return;
  const QString name = (deps_.ask_name ? deps_.ask_name()
                                       : QInputDialog::getText(this, QStringLiteral("필터 저장"), QStringLiteral("이름")))
                           .trimmed();
  if (name.isEmpty()) return;
  const EventQuery q = query();
  SavedFilter f;
  f.id = QStringLiteral("f%1").arg(QDateTime::currentMSecsSinceEpoch(), 0, 36);
  f.name = name;
  if (period_ != Period::Custom) f.period = period_;
  f.tod_from_s = q.tod_from_s;
  f.tod_to_s = q.tod_to_s;
  f.dow_mask = q.dow_mask;
  f.cameras = q.cameras;
  f.types = q.types;
  f.acked = q.acked;
  nlohmann::json list = deps_.model->savedFilters();
  if (!list.is_array()) list = nlohmann::json::array();
  list.push_back(savedFilterToJson(f));
  deps_.model->setSavedFilters(list);  // changed → loadSavedFilters 가 칩을 다시 채운다
  saved_id_ = f.id;
}

void EventSearchPage::applySaved(const SavedFilter& f) {
  applying_ = true;
  hour_ = -1;
  if (f.period) setPeriod(*f.period);
  tod_btn_->setChecked(f.tod_from_s.has_value());
  if (f.tod_from_s) {
    tod_from_->setTime(QTime(0, 0).addSecs(*f.tod_from_s));
    tod_to_->setTime(QTime(0, 0).addSecs(*f.tod_to_s));
  }
  for (int i = 0; i < dow_btns_.size(); ++i) dow_btns_[i]->setChecked(f.dow_mask & (1 << i));
  setCheckedCameras(f.cameras);
  setCheckedTypes(f.types);
  acked_->setCurrentIndex(std::max(0, acked_->findData(static_cast<int>(f.acked))));
  applying_ = false;
  saved_id_ = f.id;
  for (QAbstractButton* b : saved_group_->buttons()) b->setChecked(b->objectName() == QStringLiteral("S6-01-%1").arg(f.id));
  refreshHeader();
}

// ---------------------------------------------------------------- 조건

void EventSearchPage::applyDefaults() {
  pending_cameras_.clear();
  pending_type_.clear();
  hour_ = -1;
  setCheckedCameras({});
  setCheckedTypes(defaultTypes());
  acked_->setCurrentIndex(0);
  tod_from_->setTime(QTime(0, 0).addSecs(kDefaultTodFrom));
  tod_to_->setTime(QTime(0, 0).addSecs(kDefaultTodTo));
  tod_btn_->setChecked(false);  // 처음은 시각대 꺼짐 — 22~06 은 미리 채움만(U-046 시연 결함 4, 디자인 S6-03)
  for (int i = 0; i < dow_btns_.size(); ++i) dow_btns_[i]->setChecked(kDefaultDow & (1 << i));
  setPeriod(Period::Last7Days);
}

void EventSearchPage::openSearch(const QStringList& cameras, qint64 from_us, qint64 to_us, const QString& type) {
  if (from_us > 0 && to_us > from_us) {
    const QSignalBlocker b1(from_edit_), b2(to_edit_);
    from_edit_->setDateTime(QDateTime::fromMSecsSinceEpoch(from_us / 1000, deps_.zone).toTimeZone(deps_.zone));
    to_edit_->setDateTime(QDateTime::fromMSecsSinceEpoch(to_us / 1000, deps_.zone).toTimeZone(deps_.zone));
    period_ = Period::Custom;
    period_group_->button(static_cast<int>(Period::Custom))->setChecked(true);
  } else {
    setPeriod(Period::Today);
  }
  // 다른 화면이 연 검색은 그 구간 전부(매일 시각대 · 요일은 끈다)
  tod_btn_->setChecked(false);
  for (QToolButton* b : dow_btns_) b->setChecked(true);
  setCheckedCameras(cameras);
  setCheckedTypes(type.isEmpty() ? QStringList() : QStringList{type});
  saved_id_.clear();
  for (QAbstractButton* b : saved_group_->buttons()) b->setChecked(false);
  hour_ = -1;
  search();
}

void EventSearchPage::setPeriod(Period period) {
  period_ = period;
  if (QAbstractButton* b = period_group_->button(static_cast<int>(period))) b->setChecked(true);
  if (period != Period::Custom) periodToEdits(period);
  markDirty();
}

void EventSearchPage::periodToEdits(Period period) {
  const timeline::Window w = periodWindow(period, now(), deps_.zone);
  const QSignalBlocker b1(from_edit_), b2(to_edit_);
  // 끝은 그 구간의 마지막 분(23:59)으로 보인다 — 요청은 끝 분의 다음 분 0초 미만까지
  from_edit_->setDateTime(QDateTime::fromMSecsSinceEpoch(w.from_us / 1000, deps_.zone));
  to_edit_->setDateTime(QDateTime::fromMSecsSinceEpoch(w.to_us / 1000 - 60'000, deps_.zone));
}

QString EventSearchPage::periodName() const {
  switch (period_) {
    case Period::Today: return QStringLiteral("오늘");
    case Period::Yesterday: return QStringLiteral("어제");
    case Period::Last7Days: return QStringLiteral("최근 7일");
    case Period::ThisMonth: return QStringLiteral("이번 달");
    case Period::Custom: break;
  }
  return QStringLiteral("직접 지정");
}

EventQuery EventSearchPage::query() const {
  EventQuery q;
  auto us = [this](const QDateTimeEdit* e) {
    return QDateTime(e->date(), QTime(e->time().hour(), e->time().minute()), deps_.zone).toMSecsSinceEpoch() * 1000;
  };
  q.from_us = us(from_edit_);
  q.to_us = us(to_edit_) + 60'000'000;  // 끝 칸의 분을 포함한다
  QList<QTreeWidgetItem*> all;
  for (int i = 0; i < camera_tree_->topLevelItemCount(); ++i) cameraItems(camera_tree_->topLevelItem(i), &all);
  for (QTreeWidgetItem* it : all)
    if (it->checkState(0) == Qt::Checked) q.cameras << it->data(0, Qt::UserRole).toString();
  // 목록이 오기 전에 의도로 받은 카메라 · 칸이 없는 유형도 그대로 싣는다
  for (const QString& c : pending_cameras_)
    if (!q.cameras.contains(c)) q.cameras << c;
  for (const TypeRow& t : typeRows())
    if (type_boxes_.value(t.id)->isChecked()) q.types << t.types;
  if (!pending_type_.isEmpty()) q.types << pending_type_.split(QLatin1Char(','), Qt::SkipEmptyParts);
  q.acked = static_cast<Acked>(acked_->currentData().toInt());
  if (tod_btn_->isChecked()) {
    q.tod_from_s = tod_from_->time().msecsSinceStartOfDay() / 1000;
    q.tod_to_s = tod_to_->time().msecsSinceStartOfDay() / 1000;
    q.dow_mask = 0;
    for (int i = 0; i < dow_btns_.size(); ++i)
      if (dow_btns_[i]->isChecked()) q.dow_mask |= 1 << i;
  }
  // 분포 막대로 고른 한 시간(결과 머리 칩 ✕ 로 푼다)
  if (hour_ >= 0) {
    q.tod_from_s = hour_ * 3600;
    q.tod_to_s = (hour_ + 1) % 24 * 3600;
  }
  return q;
}

void EventSearchPage::markDirty() {
  if (!search_btn_) return;
  // 손으로 조건을 바꾸면 저장한 필터 칩 선택이 풀린다(칩 = 지금 조건이 그 필터와 같다)
  if (!applying_ && !saved_id_.isEmpty()) {
    saved_id_.clear();
    for (QAbstractButton* b : saved_group_->buttons()) b->setChecked(false);
  }
  search_btn_->setProperty("dirty", true);
  search_btn_->setToolTip(QStringLiteral("조건이 바뀌었습니다 — 검색 (Enter)"));
  ui::kit::repolish(search_btn_);
  refreshBars();
}

// ---------------------------------------------------------------- 검색

void EventSearchPage::setPhase(const QString& phase) {
  result_head_->setProperty("searchPhase", phase);
  const bool searching = phase == QLatin1String("searching");
  if (searching) {
    views_->setCurrentWidget(progress_);
  } else if (views_->currentWidget() == progress_) {
    restoreView();
  }
}

void EventSearchPage::restoreView() {
  views_->setCurrentWidget(view_ == View::Thumb ? static_cast<QWidget*>(cards_) : table_);
}

void EventSearchPage::search() {
  // 와이어프레임 search(patch): { phase: searching, hour: -1, memo: false } — 막대로 고른 시각 거름을 풀고 메모 창을 닫는다
  hour_ = -1;
  hideMemo();
  refreshBars();
  fetch(false);
}

void EventSearchPage::retrySearch() { fetch(false); }

void EventSearchPage::loadMore() {
  if (loading_ || cursor_.isEmpty()) return;
  fetch(true);
}

void EventSearchPage::pickHour(int hour) {
  hour_ = hour < 0 || hour == hour_ ? -1 : hour;
  hideMemo();
  refreshBars();
  fetch(false);  // search() 는 시각을 풀므로 쓰지 않는다
}

void EventSearchPage::setView(View view) {
  view_ = view;
  if (QAbstractButton* b = view_group_->button(static_cast<int>(view))) b->setChecked(true);
  if (views_->currentWidget() != progress_) restoreView();
  views_->setProperty("view", view == View::Thumb ? QStringLiteral("thumb") : QStringLiteral("list"));
  if (view == View::Thumb) layoutCards();
}

EventSearchPage::View EventSearchPage::view() const { return view_; }

void EventSearchPage::fetch(bool more) {
  if (!deps_.rest) return;
  EventQuery q = query();
  q.facets = !more && hour_ < 0;
  if (!more) {
    if (q.to_us <= q.from_us) {
      result_state_->showEmpty(QStringLiteral("끝이 시작보다 앞입니다"), QStringLiteral("기간을 고친 뒤 다시 검색하세요"));
      return;
    }
    search_btn_->setProperty("dirty", false);
    search_btn_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("검색"), QKeySequence(Qt::Key_Return)));
    ui::kit::repolish(search_btn_);
    retry_on_restore_ = false;
    // 진행 카드 — "검색 중… 18대 · 최근 7일 합계" + [취소], 아래 자리표시 카드
    const int cams = static_cast<int>(q.cameras.size());
    progress_meta_->setText(QStringLiteral("%1대 · %2 합계").arg(cams ? cams : cameraTotal()).arg(periodName()));
    setPhase(QStringLiteral("searching"));
    result_state_->showReady();
    took_.start();
    refreshHeader();
  }
  loading_ = true;
  const quint64 gen = more ? gen_ : ++gen_;
  QPointer<EventSearchPage> self(this);
  deps_.rest->get(eventsPath(q, deps_.zone, more ? cursor_ : QString()), [self, gen, more, q](net::ApiResult r) {
    if (!self || gen != self->gen_) return;
    self->loading_ = false;
    const Probe probe = ui::kit::classifyProbe(r);
    if (probe != Probe::Available) {
      if (more) return emit self->notice(QStringLiteral("다음 결과를 불러오지 못했습니다"));
      self->setPhase(QStringLiteral("error"));
      const bool switching = r.error.code == QLatin1String("offline") || r.error.code == QLatin1String("not_active") ||
                             r.status == 503;
      // 직전 결과가 있으면 그것을 다시 보이고 흐리게(띠) — 진행 카드가 덮고 있었다
      const bool keep = self->model_->rowCount() > 0;
      if (keep && (switching || probe == Probe::Error)) self->result_state_->showReady();
      if (switching) {
        // 서버 전환 중 — 전환이 끝나면(sessionRestored) 다시 찾는다
        self->retry_on_restore_ = self->deps_.session != nullptr;
        self->result_state_->showError(QStringLiteral("서버 전환 중 — 전환되면 다시 검색합니다"));
      } else if (probe == Probe::Error && keep) {
        self->result_state_->showError(QStringLiteral("검색하지 못했습니다 · 다시 시도"));
      } else {
        ui::kit::applyProbe(self->result_state_, probe, r, {kEventsEndpoint}, QStringLiteral("EVENT"));
      }
      self->refreshHeader();
      return;
    }
    QString next;
    QList<EventItem> got = eventsFromJson(r.body, &next);
    got.erase(std::remove_if(got.begin(), got.end(),
                             [&](const EventItem& ev) { return !matchesDow(ev, q, self->deps_.zone); }),
              got.end());
    self->cursor_ = next;
    if (!more) {
      self->took_ms_ = self->took_.elapsed();
      self->events_.clear();
      self->model_->removeRows(0, self->model_->rowCount());
      self->hideMemo();
      // 시각을 고른 검색은 분포를 그대로 둔다(막대는 전체 조건의 분포)
      if (q.facets) {
        self->facets_ = facetsFromJson(r.body);
      } else {
        const EventFacets f = facetsFromJson(r.body);
        self->facets_.excluded_cameras = f.excluded_cameras;
      }
    }
    self->appendRows(got);
    self->setPhase(QStringLiteral("done"));
    if (!more) self->applyFacets();
    if (self->events_.isEmpty()) {
      self->showEmptyResult();
    } else {
      self->result_state_->showReady();
      if (!more) {
        self->table_->selectRow(0);
        self->table_->scrollToTop();
        self->cards_->scrollToTop();
      }
    }
    self->refreshHeader();
    self->loadSnapshots();
    // 요일로 거르고 나니 화면이 다 차지 않았으면 이어서 받는다
    QAbstractItemView* v = self->view() == View::Thumb ? static_cast<QAbstractItemView*>(self->cards_) : self->table_;
    if (!self->cursor_.isEmpty() && v->verticalScrollBar()->maximum() == 0) self->loadMore();
  });
}

void EventSearchPage::showEmptyResult() {
  const EventQuery q = query();
  QStringList cause{periodName()};
  if (q.tod_from_s && q.tod_to_s) cause << QStringLiteral("매일 %1~%2").arg(hhmm(*q.tod_from_s), hhmm(*q.tod_to_s));
  const int cams = static_cast<int>(q.cameras.size());
  cause << QStringLiteral("카메라 %1대 기준").arg(cams ? cams : cameraTotal());
  result_state_->showEmpty(QStringLiteral("조건에 맞는 이벤트가 없습니다"), cause.join(QStringLiteral(" · ")),
                           QStringLiteral("이번 달로 넓히기"));
  if (empty_reset_) empty_reset_->show();
}

void EventSearchPage::cancelSearch() {
  if (result_head_->property("searchPhase").toString() != QLatin1String("searching")) return;
  ++gen_;
  loading_ = false;
  setPhase(QStringLiteral("idle"));
  if (model_->rowCount() > 0)
    result_state_->showReady();
  else
    result_state_->showEmpty(QStringLiteral("검색을 취소했습니다"), QStringLiteral("조건을 고르고 [검색]을 누르세요"));
  refreshHeader();
}

void EventSearchPage::signedOut() {
  // 로그아웃 — 앞 사용자의 결과 · 조건 · 캐시를 모두 비우고 처음 상태로(다음 사용자에게 보이지 않게)
  ++gen_;  // 진행 중 검색 응답은 버린다
  loading_ = false;
  retry_on_restore_ = false;
  for (QNetworkReply* r : nam_->findChildren<QNetworkReply*>()) r->abort();  // 받는 중인 스냅샷
  snapshots_.clear();
  snapshot_asked_.clear();
  snapshot_missing_.clear();
  snapshot_state_ = QStringLiteral("unknown");
  views_->setProperty("snapshotState", snapshot_state_);
  events_.clear();
  model_->removeRows(0, model_->rowCount());
  cursor_.clear();
  facets_ = {};
  took_ms_ = 0;
  names_.clear();
  camera_region_.clear();
  camera_perms_.clear();
  ack_forbidden_ = false;
  region_paths_.clear();
  regions_json_ = json();
  cameras_json_ = json();
  rebuildCameraTree({});
  saved_id_.clear();
  showSavedFilters(QList<SavedFilter>{});  // 칩 없음
  memo_->clear();
  applying_ = true;
  applyDefaults();  // pending_* · hour_ 도 비운다
  applying_ = false;
  search_btn_->setProperty("dirty", false);
  ui::kit::repolish(search_btn_);
  setPhase(QStringLiteral("idle"));
  result_state_->showEmpty(QStringLiteral("조건을 고르고 [검색]을 누르세요"), QStringLiteral("Enter = 검색"));
  bars_->setCounts({});
  dist_state_->showEmpty(QStringLiteral("검색하면 시각대별 건수가 보입니다"));
  applyFacets();
  refreshHeader();
  hideMemo();  // 상세도 비운다(refreshDetail — 고른 이벤트가 없으면 본문을 숨긴다)
  for (QLabel* l : {d_type_, d_range_, d_camera_, d_source_, d_ack_, d_alarm_}) l->clear();  // 숨긴 본문의 앞 글도
  d_alarm_->setProperty("plainText", QString());
  d_alarm_->setToolTip(QString());
}

void EventSearchPage::resetFilter() {
  // 와이어프레임 resetFilter: search({ saved: 'night', period: '7d', tod: true }) — 처음 상태(첫 저장한 필터를 고른 상태)로.
  // 처음 조건을 깔고, 저장한 필터가 있으면 첫 칩의 조건을 채워 그 칩을 고른다(없으면 처음 조건만, 칩 없음).
  applying_ = true;
  applyDefaults();
  applying_ = false;
  saved_id_.clear();
  for (QAbstractButton* b : saved_group_->buttons()) b->setChecked(false);
  if (!saved_.isEmpty()) applySaved(saved_.first());
  refreshHeader();
}

void EventSearchPage::appendRows(const QList<EventItem>& items) {
  const ui::ThemeManager& theme = ui::ThemeManager::instance();
  for (const EventItem& ev : items) {
    events_ << ev;
    QList<QStandardItem*> row;
    auto* time = new QStandardItem(ui::kit::formatTime(ev.start_us, ui::kit::TimeFormat::DateTime, deps_.zone));
    auto* type = new QStandardItem(severitySymbol(ev.severity) + QLatin1Char(' ') + eventTypeName(ev.type));
    type->setForeground(theme.color(severityToken(ev.severity)));
    auto* cam = new QStandardItem(cameraShort(ev.camera));
    auto* ack = new QStandardItem(ev.acked() ? QStringLiteral("✓ 확인됨") : QStringLiteral("○ 미확인"));
    ack->setForeground(theme.color(ev.acked() ? u"okt" : u"tx2"));
    row << time << type << cam << ack;
    for (QStandardItem* it : row) it->setEditable(false);
    model_->appendRow(row);
  }
}

void EventSearchPage::applyFacets() {
  if (!dist_state_) return;
  // 유형 줄 — 심각도 기호(의미 색) + 이름, 건수(묶음 줄은 합)
  const ui::ThemeManager& theme = ui::ThemeManager::instance();
  const QLocale ko(QLocale::Korean);
  for (const TypeRow& t : typeRows()) {
    const int sev = typeRowSeverity(t, facets_);
    type_names_.value(t.id)->setText(QStringLiteral("<span style=\"color:%1; font-size:%2px\">%3</span>&nbsp; %4")
                                         .arg(theme.color(severityToken(sev)).name())
                                         .arg(m::kTextXs)
                                         .arg(severitySymbol(sev), t.label.toHtmlEscaped()));
    const int n = typeRowCount(t, facets_);
    type_counts_.value(t.id)->setText(n >= 0 ? ko.toString(n) : QString());
  }
  // 분포
  const auto st = dist_state_->state();
  if (facets_.hasHour()) {
    bars_->setCounts(facets_.hour);
    dist_state_->showReady();
  } else if (result_head_->property("searchPhase").toString() == QLatin1String("done") &&
             st != ui::kit::ScreenState::State::ServerPending) {
    dist_state_->showServerPending({kFacetsEndpoint});
  }
  refreshBars();
}

void EventSearchPage::refreshBars() {
  if (!bars_) return;
  if (tod_btn_ && tod_btn_->isChecked())
    bars_->setRange(tod_from_->time().msecsSinceStartOfDay() / 1000, tod_to_->time().msecsSinceStartOfDay() / 1000);
  else
    bars_->clearRange();
  bars_->setSelected(hour_);
  dist_period_->setText(periodName() + QStringLiteral(" 합계"));
}

void EventSearchPage::refreshHeader() {
  const QString phase = result_head_->property("searchPhase").toString();
  const bool searching = phase == QLatin1String("searching");
  const QLocale ko(QLocale::Korean);
  if (searching) {
    // 와이어프레임: 검색 중 = "— 건", 소요 글은 비운다(진행 카드가 말한다)
    count_->setText(QStringLiteral("— 건"));
    meta_->clear();
  } else if (phase == QLatin1String("done")) {
    if (events_.isEmpty())
      count_->setText(QStringLiteral("0건"));
    else if (hour_ >= 0 && facets_.hasHour())
      count_->setText(QStringLiteral("%1건").arg(ko.toString(facets_.hour[hour_])));
    else if (hour_ < 0 && facets_.total >= 0)
      count_->setText(QStringLiteral("%1건").arg(ko.toString(facets_.total)));
    else  // 전체 건수를 서버가 주지 않으면 받은 수와 '더 있음' 만 쓴다
      count_->setText(QStringLiteral("%1건%2").arg(ko.toString(events_.size()), cursor_.isEmpty() ? QString() : QStringLiteral("+")));
    meta_->setText(QStringLiteral("%1초 · 최신순").arg(QString::number(took_ms_ / 1000.0, 'f', 2)));
  } else {
    count_->setText(phase == QLatin1String("error") ? QStringLiteral("— 건") : QString());
    meta_->clear();
  }
  hour_chip_->setVisible(hour_ >= 0);
  hour_chip_->setText(QStringLiteral("%1시만 ✕").arg(hour_, 2, 10, QLatin1Char('0')));
  fitChip(hour_chip_);
  excluded_->setVisible(facets_.excluded_cameras > 0);
  excluded_->setText(QStringLiteral("권한 밖 %1대 제외").arg(facets_.excluded_cameras));
  excluded_->setToolTip(QStringLiteral("권한 밖 카메라 %1대는 검색에서 빠졌습니다").arg(facets_.excluded_cameras));
  const int checked = static_cast<int>(query().cameras.size());
  const int total = cameraTotal();
  camera_count_->setText(checked && checked < total ? QStringLiteral("%1 / %2대").arg(checked).arg(total)
                                                    : QStringLiteral("%1대").arg(total));
  // CSV — 결과가 있을 때만(지금 조건 전체를 받는다). 서버가 주지 않으면 비활성 + 이유.
  const bool has = phase == QLatin1String("done") && !events_.isEmpty();
  // 권한: 고른(없으면 전부) 카메라 중 EVENT 가 하나도 없으면 미리 비활성(서버가 effective_perms 를 줄 때만 판정)
  QStringList cams = query().cameras;
  if (cams.isEmpty()) cams = camera_perms_.keys();
  const bool csv_perm = camera_perms_.isEmpty() ||
                        std::any_of(cams.begin(), cams.end(), [this](const QString& c) { return cameraAllows(c, nvr::perm::EVENT); });
  csv_btn_->setEnabled(has && !csv_pending_ && csv_perm);
  csv_btn_->setToolTip(!csv_perm      ? ui::kit::permissionTooltip(QStringLiteral("EVENT"))
                       : csv_pending_ ? QStringLiteral("서버 준비 중 — %1(최대 10만 건 · 감사 기록)").arg(kCsvEndpoint)
                       : has        ? QStringLiteral("지금 조건의 전체 결과를 CSV 로(최대 10만 건 · 감사 기록)")
                                    : QStringLiteral("검색한 뒤 내려받을 수 있습니다"));
  csv_btn_->setProperty("screenState", csv_pending_ ? QStringLiteral("server_pending") : QStringLiteral("ready"));
}

int EventSearchPage::currentRow() const {
  const QModelIndex cur = table_->selectionModel()->currentIndex();
  if (!cur.isValid() || cur.row() >= events_.size()) return -1;
  return cur.row();
}

const EventItem* EventSearchPage::currentEvent() const {
  const int row = currentRow();
  return row < 0 ? nullptr : &events_[row];
}

QList<EventItem> EventSearchPage::selectedEvents() const {
  QList<int> rows;
  for (const QModelIndex& i : table_->selectionModel()->selectedIndexes())
    if (!rows.contains(i.row())) rows << i.row();
  std::sort(rows.begin(), rows.end());
  QList<EventItem> out;
  for (int r : rows)
    if (r < events_.size()) out << events_[r];
  return out;
}

void EventSearchPage::hideMemo() {
  if (!memo_box_->isHidden()) memo_box_->hide();
  refreshDetail();
}

void EventSearchPage::refreshDetail() {
  const EventItem* ev = currentEvent();
  detail_empty_->setVisible(!ev);
  detail_body_->setVisible(ev);
  const QString id = ev ? ev->id : QString();
  if (id != shown_event_) {
    shown_event_ = id;
    memo_box_->hide();  // 다른 이벤트를 고르면 메모 창을 닫는다
    if (ev) requestSnapshot(id);
  }
  refreshSnapshot();
  if (!ev) return;
  const ui::ThemeManager& theme = ui::ThemeManager::instance();
  d_type_->setText(QStringLiteral("%1 %2 · %3").arg(severitySymbol(ev->severity), eventTypeName(ev->type),
                                                    severityName(ev->severity)));
  d_type_->setStyleSheet(QStringLiteral("color: %1; font-weight: 600;").arg(theme.color(severityToken(ev->severity)).name()));
  d_range_->setText(ui::kit::formatTime(ev->start_us, ui::kit::TimeFormat::DateTime, deps_.zone) +
                    (ev->end_us > ev->start_us
                         ? QStringLiteral(" ~ ") + ui::kit::formatTime(ev->end_us, ui::kit::TimeFormat::Time, deps_.zone)
                         : QString()));
  d_camera_->setText(cameraWithRegion(ev->camera));
  d_source_->setText(ev->source.isEmpty() ? QStringLiteral("—") : ev->source);
  d_ack_->setText(ev->acked() ? QStringLiteral("✓ 확인됨%1").arg(ev->acked_by.isEmpty() ? QString() : QStringLiteral(" · ") + ev->acked_by)
                              : QStringLiteral("○ 미확인"));
  d_ack_->setStyleSheet(QStringLiteral("color: %1;").arg(theme.color(ev->acked() ? u"okt" : u"tx").name()));
  // 알람: 번호(알람 콘솔 링크) · 처리 담당 — 없으면 "없음 · 정보 이벤트"
  if (ev->alarm.isEmpty()) {
    d_alarm_->setText(QStringLiteral("<span style=\"color:%1\">없음 · 정보 이벤트</span>").arg(theme.color(u"tx3").name()));
    d_alarm_->setToolTip(QString());
  } else {
    d_alarm_->setText(QStringLiteral("<a href=\"alarm:%1\" style=\"color:%2\">%3</a> <span style=\"color:%4\">· %5</span>")
                          .arg(QString::fromLatin1(QUrl::toPercentEncoding(ev->alarm)), theme.color(u"ac").name(),
                               ev->alarm.toHtmlEscaped(), theme.color(u"tx3").name(), alarmHandlerText(*ev, me()).toHtmlEscaped()));
    d_alarm_->setToolTip(QStringLiteral("알람 콘솔(S16)에서 열기 — 확인에는 조치 메모가 필요합니다"));
  }
  d_alarm_->setProperty("plainText", ev->alarm.isEmpty() ? QStringLiteral("없음 · 정보 이벤트")
                                                         : ev->alarm + QStringLiteral(" · ") + alarmHandlerText(*ev, me()));
  ack_btn_->setVisible(!ev->acked() && memo_box_->isHidden());
  // 권한 없는 버튼은 숨기지 않고 비활성 + "권한: … 필요"(공통 규칙) — 카메라 권한 비트로 미리 판정
  gate(ack_btn_, !ack_forbidden_ && cameraAllows(ev->camera, nvr::perm::EVENT), QStringLiteral("EVENT"),
       ev->alarm.isEmpty() ? QStringLiteral("이벤트 확인") : QStringLiteral("알람 조치 메모를 적고 확인"));
  gate(play_btn_, cameraAllows(ev->camera, nvr::perm::PLAYBACK), QStringLiteral("PLAYBACK"),
       QStringLiteral("이벤트 5초 전부터 재생 화면(S4)"));
  gate(bookmark_btn_, cameraAllows(ev->camera, nvr::perm::BOOKMARK), QStringLiteral("BOOKMARK"),
       ui::kit::tooltipWithKey(QStringLiteral("북마크"), QKeySequence(Qt::Key_B)));
  const int n = static_cast<int>(selectedEvents().size());
  gate(detail_export_, selectionAllows(nvr::perm::EXPORT), QStringLiteral("EXPORT"),
       n > 1 ? QStringLiteral("고른 이벤트 %1건의 구간을 내보내기(S5)").arg(n) : QStringLiteral("이 이벤트 구간을 내보내기(S5)"));
}

bool EventSearchPage::cameraAllows(const QString& camera, quint32 bit) const {
  const auto it = camera_perms_.constFind(camera);
  return it == camera_perms_.constEnd() || (*it & bit) != 0;
}

bool EventSearchPage::selectionAllows(quint32 bit) const {
  QList<EventItem> sel = selectedEvents();
  if (sel.isEmpty())
    if (const EventItem* ev = currentEvent()) sel << *ev;
  return std::all_of(sel.begin(), sel.end(), [&](const EventItem& e) { return cameraAllows(e.camera, bit); });
}

void EventSearchPage::gate(QWidget* w, bool allowed, const QString& perm_label, const QString& tip) {
  w->setEnabled(allowed);
  w->setToolTip(allowed ? tip : ui::kit::permissionTooltip(perm_label));
}

void EventSearchPage::refreshSnapshot() {
  const EventItem* ev = currentEvent();
  using S = ui::kit::ScreenState::State;
  if (!ev) {
    if (snap_state_->state() != S::Empty) snap_state_->showEmpty(QStringLiteral("이벤트를 고르세요"));
    return;
  }
  if (snapshot_state_ == QLatin1String("server_pending")) {
    if (snap_state_->state() != S::ServerPending) snap_state_->showServerPending({kSnapshotEndpoint});
  } else if (snapshot_state_ == QLatin1String("no_permission")) {
    if (snap_state_->state() != S::NoPermission) snap_state_->showNoPermission(QStringLiteral("PLAYBACK"));
  } else if (snapshots_.contains(ev->id)) {
    snap_view_->setPixmap(snapshots_.value(ev->id));
    snap_state_->showReady();
  } else if (snapshot_missing_.contains(ev->id)) {
    snap_state_->showEmpty(QStringLiteral("스냅샷 없음"), QStringLiteral("이 이벤트는 스냅샷을 남기지 않았습니다"));
  } else {
    snap_state_->showLoading(QStringLiteral("스냅샷 불러오는 중…"));
  }
}

void EventSearchPage::requestSnapshot(const QString& id) {
  if (!deps_.rest || id.isEmpty() || snapshot_asked_.contains(id)) return;
  if (snapshot_state_ == QLatin1String("server_pending") || snapshot_state_ == QLatin1String("no_permission")) return;
  snapshot_asked_.insert(id);
  QUrl url = deps_.rest->baseUrl();
  url.setPath(url.path() + QStringLiteral("/api/v1/events/%1/snapshot").arg(QString::fromLatin1(QUrl::toPercentEncoding(id))));
  QNetworkRequest req(url);
  if (url.scheme() == QLatin1String("https")) req.setSslConfiguration(net::TlsTrust::instance().configuration());
  if (!deps_.rest->token().isEmpty()) req.setRawHeader("Authorization", "Bearer " + deps_.rest->token().toUtf8());
  req.setTransferTimeout(deps_.rest->timeoutMs());
  QNetworkReply* reply = nam_->get(req);
  net::TlsTrust::instance().attach(reply);
  QPointer<EventSearchPage> self(this);
  connect(reply, &QNetworkReply::finished, this, [self, reply, id] {
    reply->deleteLater();
    if (!self) return;
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const bool first = self->snapshot_state_ == QLatin1String("unknown");
    const QByteArray data = reply->readAll();
    // 공용 판정(classifyStatus) — 404 + error.details.reason(no_snapshot 등)은 라우트는 있고 그 이벤트만 없다(Error)
    const Probe probe = ui::kit::classifyStatus(status, data);
    QPixmap pm;
    if (status == 200 && pm.loadFromData(data)) {
      self->snapshots_.insert(id, pm);
      self->snapshot_state_ = QStringLiteral("available");
    } else if (first && probe == Probe::ServerPending) {
      self->snapshot_state_ = QStringLiteral("server_pending");
    } else if (first && probe == Probe::NoPermission) {
      self->snapshot_state_ = QStringLiteral("no_permission");
    } else {
      self->snapshot_missing_.insert(id);
      // 그 이벤트만 없다(404 no_snapshot) — 서버에 스냅샷 기능은 있으니 나머지는 계속 받는다
      if (first && status == 404 && probe == Probe::Error) self->snapshot_state_ = QStringLiteral("available");
      if (status == 0) self->snapshot_asked_.remove(id);  // 연결 실패 — 다음에 다시 묻는다
    }
    self->cards_->viewport()->update();
    self->views_->setProperty("snapshotState", self->snapshot_state_);
    if (id == self->shown_event_ || first) self->refreshSnapshot();
    if (first && self->snapshot_state_ == QLatin1String("available")) self->loadSnapshots();
  });
}

void EventSearchPage::loadSnapshots() {
  if (snapshot_state_ == QLatin1String("unknown")) {
    // 서버에 스냅샷이 있는지 먼저 한 장으로 본다
    if (!events_.isEmpty()) requestSnapshot(currentEvent() ? currentEvent()->id : events_.first().id);
    return;
  }
  if (snapshot_state_ != QLatin1String("available")) return;
  for (const EventItem& ev : events_) {
    if (snapshot_asked_.size() >= kMaxSnapshots) break;
    if (!snapshot_asked_.contains(ev.id)) requestSnapshot(ev.id);
  }
}

// ---------------------------------------------------------------- 조치

void EventSearchPage::playSelected() {
  const EventItem* ev = currentEvent();
  if (!ev || !cameraAllows(ev->camera, nvr::perm::PLAYBACK)) return;
  emit intentRequested(QStringLiteral("playback.open"), {{QStringLiteral("cameras"), QStringList{ev->camera}},
                                                         {QStringLiteral("at_us"), ev->start_us - kClipBeforeUs}});
}

void EventSearchPage::bookmarkCurrent() {
  if (const EventItem* ev = currentEvent(); ev && cameraAllows(ev->camera, nvr::perm::BOOKMARK))
    emit intentRequested(QStringLiteral("bookmark.add"), {{QStringLiteral("camera"), ev->camera},
                                                          {QStringLiteral("at_us"), ev->start_us},
                                                          {QStringLiteral("end_us"), ev->end_us}});
}

void EventSearchPage::openAlarm() {
  const EventItem* ev = currentEvent();
  if (!ev || ev->alarm.isEmpty()) return;
  emit intentRequested(QStringLiteral("alarm.open"), {{QStringLiteral("alarm"), ev->alarm}, {QStringLiteral("event"), ev->id}});
}

void EventSearchPage::acknowledgeCurrent() {
  const EventItem* ev = currentEvent();
  if (!ev || ev->acked() || ack_forbidden_ || !cameraAllows(ev->camera, nvr::perm::EVENT)) return;
  if (ev->alarm.isEmpty()) return ack(*ev, {});
  memo_->clear();
  memo_box_->show();
  ack_btn_->hide();
  memo_->setFocus();
}

void EventSearchPage::ack(const EventItem& ev, const QString& memo) {
  if (!deps_.rest) return;
  const bool alarm = !ev.alarm.isEmpty();
  const QString path = alarm ? QStringLiteral("/api/v1/alarms/%1/resolve").arg(ev.alarm)
                             : QStringLiteral("/api/v1/events/%1/ack").arg(ev.id);
  const json body = alarm ? json{{"memo", ss(memo)}, {"event_id", ss(ev.id)}} : json::object();
  QPointer<EventSearchPage> self(this);
  deps_.rest->post(path, body, [self, id = ev.id, path](net::ApiResult r) {
    if (!self) return;
    switch (ui::kit::classifyProbe(r)) {
      case Probe::Available:
        self->memo_box_->hide();
        return self->markAcked(id);
      case Probe::ServerPending:
        return emit self->notice(QStringLiteral("서버 준비 중 — POST %1").arg(path));
      case Probe::NoPermission:
        self->ack_forbidden_ = true;
        self->refreshDetail();
        return emit self->notice(ui::kit::permissionTooltip(QStringLiteral("EVENT")));
      case Probe::Error:
        // 저장 실패 — 메모는 그대로 두고 다시 누를 수 있다
        return emit self->notice(QStringLiteral("확인하지 못했습니다 — %1 · 다시 시도").arg(r.error.message));
    }
  });
}

void EventSearchPage::markAcked(const QString& id) {
  for (int row = 0; row < events_.size(); ++row) {
    if (events_[row].id != id) continue;
    events_[row].acked_us = now();
    QStandardItem* it = model_->item(row, ColAck);
    it->setText(QStringLiteral("✓ 확인됨"));
    it->setForeground(ui::ThemeManager::instance().color(u"okt"));
  }
  refreshDetail();
}

void EventSearchPage::downloadSelected() {
  QList<EventItem> sel = selectedEvents();
  if (sel.isEmpty())
    if (const EventItem* ev = currentEvent()) sel << *ev;
  if (sel.isEmpty()) return;
  const Selection s = selectionOf(sel);
  emit intentRequested(QStringLiteral("download.open"), {{QStringLiteral("cameras"), s.cameras},
                                                         {QStringLiteral("start_us"), s.start_us},
                                                         {QStringLiteral("end_us"), s.end_us}});
}

void EventSearchPage::exportSelected() {
  QList<EventItem> sel = selectedEvents();
  if (sel.isEmpty())
    if (const EventItem* ev = currentEvent()) sel << *ev;
  if (sel.isEmpty() || !selectionAllows(nvr::perm::EXPORT)) return;
  const Selection s = selectionOf(sel);
  emit intentRequested(QStringLiteral("export.open"), {{QStringLiteral("cameras"), s.cameras},
                                                       {QStringLiteral("start_us"), s.start_us},
                                                       {QStringLiteral("end_us"), s.end_us}});
}

void EventSearchPage::showResultMenu(const QPoint& global) {
  const int n = static_cast<int>(selectedEvents().size());
  if (n == 0) return;
  QMenu menu(this);
  menu.setObjectName(QStringLiteral("S6-09-menu"));
  menu.addAction(QStringLiteral("이 시점 재생"), this, &EventSearchPage::playSelected);
  menu.addSeparator();
  menu.addAction(QStringLiteral("내려받기 — %1건").arg(n), this, &EventSearchPage::downloadSelected);
  menu.addAction(QStringLiteral("내보내기 — %1건").arg(n), this, &EventSearchPage::exportSelected);
  menu.addAction(QStringLiteral("북마크"), this, &EventSearchPage::bookmarkCurrent);
  menu.exec(global);
}

void EventSearchPage::exportCsv() {
  if (!deps_.rest || csv_pending_) return;
  const QString path = deps_.csv_path ? deps_.csv_path()
                                      : QFileDialog::getSaveFileName(this, QStringLiteral("CSV 저장"),
                                                                     QStringLiteral("events.csv"), QStringLiteral("CSV (*.csv)"));
  if (path.isEmpty()) return;
  EventQuery q = query();
  q.facets = false;
  csv_btn_->setEnabled(false);
  exportCsvPage(q, path, {}, {});
}

void EventSearchPage::exportCsvPage(const EventQuery& q, const QString& path, const QString& cursor, QList<EventItem> rows) {
  // 서버 GET /events 는 JSON 만 · limit 1~1000 · cursor 로 이어 받는다(format=csv 는 없다) — 묶음마다 받아 여기서 CSV 로 쓴다
  QPointer<EventSearchPage> self(this);
  deps_.rest->get(eventsPath(q, deps_.zone, cursor, kCsvPageSize), [self, q, path, rows = std::move(rows)](net::ApiResult r) mutable {
    if (!self) return;
    switch (ui::kit::classifyProbe(r)) {
      case Probe::Available: break;
      case Probe::ServerPending:
        self->csv_pending_ = true;
        emit self->notice(QStringLiteral("서버 준비 중 — %1").arg(kCsvEndpoint));
        return self->refreshHeader();
      case Probe::NoPermission:
        emit self->notice(ui::kit::permissionTooltip(QStringLiteral("EVENT")));
        return self->refreshHeader();
      case Probe::Error:
        emit self->notice(QStringLiteral("CSV 를 받지 못했습니다 — %1 · 다시 시도").arg(r.error.message));
        return self->refreshHeader();
    }
    QString next;
    for (const EventItem& ev : eventsFromJson(r.body, &next))
      if (rows.size() < kCsvMaxRows && matchesDow(ev, q, self->deps_.zone)) rows << ev;  // 검색과 같이 요일은 받은 뒤 다시 거른다
    if (!next.isEmpty() && rows.size() < kCsvMaxRows) return self->exportCsvPage(q, path, next, std::move(rows));
    // 열 = 결과 표(시각 · 유형 · 카메라 · 확인) + 기계가 읽을 id 들. 엑셀이 한글을 읽도록 UTF-8 BOM.
    auto field = [](QString v) {
      // CSV 주입 — = + - @ · 탭 · CR 로 시작하는 칸은 엑셀이 수식으로 실행하므로 앞에 ' 를 붙여 글자로 둔다
      if (!v.isEmpty() && QStringLiteral("=+-@\t\r").contains(v.front())) v.prepend(QLatin1Char('\''));
      if (v.contains(QLatin1Char(',')) || v.contains(QLatin1Char('"')) || v.contains(QLatin1Char('\n')) ||
          v.contains(QLatin1Char('\r')))
        v = QStringLiteral("\"%1\"").arg(v.replace(QLatin1Char('"'), QStringLiteral("\"\"")));
      return v;
    };
    const QTimeZone zone = self->deps_.zone;
    auto time = [&zone](qint64 us) {
      return us > 0 ? ui::kit::formatTime(us, ui::kit::TimeFormat::DateTime, zone) : QString();
    };
    QByteArray data = QByteArrayLiteral("\xEF\xBB\xBF") +
                      QStringLiteral("id,시각,끝,유형,유형 id,심각도,카메라,카메라 id,확인 시각,확인자,알람 id\n").toUtf8();
    for (const EventItem& ev : rows) {
      const QStringList cols{ev.id,         time(ev.start_us), time(ev.end_us),          eventTypeName(ev.type),
                             ev.type,       QString::number(ev.severity), self->cameraName(ev.camera), ev.camera,
                             time(ev.acked_us), ev.acked_by,   ev.alarm};
      QStringList out;
      for (const QString& c : cols) out << field(c);
      data += out.join(QLatin1Char(',')).toUtf8() + '\n';
    }
    QSaveFile f(path);
    if (f.open(QIODevice::WriteOnly) && f.write(data) == data.size() && f.commit())
      emit self->notice(QStringLiteral("CSV 를 저장했습니다 — %1(%2줄)").arg(path).arg(rows.size()));
    else
      emit self->notice(QStringLiteral("CSV 를 저장하지 못했습니다 — %1 · 다시 시도").arg(path));
    self->refreshHeader();
  });
}

void EventSearchPage::refreshTodRow() {
  tod_row_->setVisible(tod_btn_->isChecked());
  tod_next_day_->setVisible(tod_to_->time() < tod_from_->time());
}

qint64 EventSearchPage::now() const {
  return deps_.now ? deps_.now() : QDateTime::currentMSecsSinceEpoch() * 1000;
}

QStringList EventSearchPage::me() const {
  if (!deps_.me.isEmpty()) return deps_.me;
  QStringList out;
  if (deps_.session) {
    const auto& u = deps_.session->loginInfo().user;
    for (const std::string& s : {u.id, u.username, u.display_name})
      if (!s.empty()) out << QString::fromStdString(s);
  }
  return out;
}

QString EventSearchPage::cameraName(const QString& id) const {
  const QString n = names_.value(id);
  return n.isEmpty() ? id : n;
}

QString EventSearchPage::cameraShort(const QString& id) const {
  // 카드 · 표: "주차 BulletCam7 · 지상 A구역"(지역의 마지막 이름)
  const QString path = region_paths_.value(camera_region_.value(id));
  if (path.isEmpty()) return cameraName(id);
  return cameraName(id) + QStringLiteral(" · ") + path.section(QStringLiteral(" › "), -1);
}

QString EventSearchPage::cameraWithRegion(const QString& id) const {
  // 상세: "주차 BulletCam7 · 주차장 › 지상 A구역"
  const QString path = region_paths_.value(camera_region_.value(id));
  return path.isEmpty() ? cameraName(id) : cameraName(id) + QStringLiteral(" · ") + path;
}

}  // namespace nvr::client::screens::event_search
