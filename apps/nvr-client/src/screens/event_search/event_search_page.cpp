#include "screens/event_search/event_search_page.h"

#include <algorithm>
#include <utility>

#include <QBoxLayout>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDateTimeEdit>
#include <QEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QListView>
#include <QListWidget>
#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QTimeEdit>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/event_search/event_search_widgets.h"
#include "ui/help_button.h"
#include "ui/kit/buttons.h"
#include "ui/kit/data_table.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/format_time.h"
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

constexpr int kFilterWidth = 290;
constexpr int kDetailWidth = 340;
constexpr int kSnapshotHeight = 190;
constexpr int kDistributionHeight = 176;
constexpr int kCardMinWidth = 180;
constexpr int kLoadMoreRows = 5;  // 아래 끝에서 이만큼 남으면 다음 묶음을 부른다
constexpr int kMaxSnapshots = 300;
const QString kEventsEndpoint = QStringLiteral("GET /api/v1/events");
const QString kSnapshotEndpoint = QStringLiteral("GET /api/v1/events/{id}/snapshot");
const QString kFacetsEndpoint = QStringLiteral("GET /api/v1/events?facets=hour,type");

enum Column { ColTime, ColType, ColCamera, ColAck, ColCount };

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
                                               " #S6-10-snapshot { background: {{rs}}; border: 1px solid {{ln}}; border-radius: %2px; }"
                                               " #S6-11-memo { background: {{sel}}; border: 1px solid {{ac}}; border-radius: %1px; }"
                                               " #S6-11-memo-required { color: {{rect}}; }"
                                               " #S6-09-cards { background: transparent; border: 0; }"
                                               " #S6-08-count { color: {{tx}}; }"
                                               " QCheckBox::indicator, QListWidget::indicator { width: 13px; height: 13px; border: 1px solid {{ln3}}; border-radius: 3px; background: {{bg}}; }"
                                               " QCheckBox::indicator:checked, QListWidget::indicator:checked { background: {{ac}}; border-color: {{ac}}; }"
                                               " #S6-06-search[dirty=\"true\"] { border: 2px solid {{act}}; }")
                                        .arg(m::kRadiusLg)
                                        .arg(m::kRadiusMd) +
                                    chipStyleTemplate());
  if (deps_.session)
    connect(deps_.session, &net::SessionManager::sessionRestored, this, [this] {
      if (!retry_on_restore_) return;
      retry_on_restore_ = false;
      search();
    });
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] {
    applyFacets();
    bookmark_btn_->setIcon(bookmarkIcon());
  });
  setPeriod(Period::Today);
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
  // 저장한 필터는 계정 레이아웃(saved_filters)에 두는데 지금 레이아웃 문서에 그 칸이 없다 — 가짜 칩을 두지 않는다
  auto* pending = muted(QStringLiteral("서버 준비 중 — 계정 레이아웃 saved_filters"), top_bar_);
  pending->setObjectName(QStringLiteral("S6-01-state"));
  pending->setProperty("screenState", QStringLiteral("server_pending"));
  top_bar_->addWidget(pending);
  top_bar_->addStretch();
  top_bar_->setHelp(QStringLiteral("S6-01 저장한 필터"),
                    QStringLiteral("자주 쓰는 조건을 이름으로 저장해 한 번에 불러옵니다. 누르면 바로 검색합니다."),
                    QStringLiteral("본인 필터와 팀에 공유된 필터가 함께 보입니다. 필터는 계정 레이아웃(saved_filters)에 저장되어 "
                                   "다른 PC 에서도 같습니다. 서버 준비 중: PUT /api/v1/me/layout 의 saved_filters"));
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
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  auto* inner = new QWidget(scroll);
  auto* box = new QVBoxLayout(inner);
  box->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  box->setSpacing(m::kSpaceXl);

  // S6-02 기간
  QVBoxLayout* g = nullptr;
  QWidget* period = group(inner, &g);
  period->setObjectName(QStringLiteral("S6-02"));
  g->addWidget(groupTitle(QStringLiteral("기간"), period));
  auto* chips = new QGridLayout;
  chips->setSpacing(m::kSpaceXs);
  period_group_ = new QButtonGroup(this);
  const std::pair<Period, const char*> periods[] = {{Period::Today, "오늘"},
                                                    {Period::Yesterday, "어제"},
                                                    {Period::Last7Days, "최근 7일"},
                                                    {Period::ThisMonth, "이번 달"},
                                                    {Period::Custom, "직접"}};
  const char* ids[] = {"today", "yesterday", "7d", "month", "custom"};
  for (int i = 0; i < 5; ++i) {
    QToolButton* b = chipButton(QStringLiteral("S6-02-%1").arg(QLatin1String(ids[i])), QString::fromUtf8(periods[i].second), period);
    period_group_->addButton(b, static_cast<int>(periods[i].first));
    chips->addWidget(b, i / 4, i % 4);
  }
  chips->setColumnStretch(4, 1);
  connect(period_group_, &QButtonGroup::idClicked, this, [this](int id) { setPeriod(static_cast<Period>(id)); });
  g->addLayout(chips);
  auto* range = new QHBoxLayout;
  range->setSpacing(m::kSpaceSm);
  from_edit_ = new QDateTimeEdit(period);
  from_edit_->setObjectName(QStringLiteral("S6-02-from"));
  to_edit_ = new QDateTimeEdit(period);
  to_edit_->setObjectName(QStringLiteral("S6-02-to"));
  for (QDateTimeEdit* e : {from_edit_, to_edit_}) {
    e->setDisplayFormat(QStringLiteral("yyyy-MM-dd HH:mm"));
    e->setCalendarPopup(true);
    e->setButtonSymbols(QAbstractSpinBox::NoButtons);
    e->setFont(ui::uiFont(m::kTextSm));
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

  // S6-04 카메라 — 아무것도 고르지 않으면 권한 있는 전부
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
  cam_head->addWidget(new ui::HelpButton(QStringLiteral("S6-04 카메라"),
                                         QStringLiteral("고르지 않으면 볼 수 있는 카메라 전부에서 찾습니다."),
                                         QStringLiteral("볼 권한이 없는 카메라는 목록에 나오지 않고 검색 결과에서도 빠집니다"
                                                        "(서버가 거름). 권한 밖으로 빠진 대수는 결과 머리에 따로 표시합니다."),
                                         cams));
  g->addLayout(cam_head);
  camera_list_ = new QListWidget(cams);
  camera_list_->setObjectName(QStringLiteral("S6-04-list"));
  camera_list_->setFixedHeight(m::kTreeRow * 5);
  camera_list_->setFrameShape(QFrame::NoFrame);
  connect(camera_list_, &QListWidget::itemChanged, this, [this] {
    refreshHeader();
    markDirty();
  });
  g->addWidget(camera_list_);
  box->addWidget(cams);

  // S6-05 유형 — 심각도 기호(규칙 우선순위) + 이름 + 건수(facets=type)
  QWidget* types = group(inner, &g, m::kSpaceXs);
  types->setObjectName(QStringLiteral("S6-05"));
  auto* type_head = new QHBoxLayout;
  type_head->addWidget(groupTitle(QStringLiteral("유형"), types));
  type_head->addStretch();
  type_head->addWidget(new ui::HelpButton(QStringLiteral("S6-05 유형"),
                                          QStringLiteral("오른쪽 숫자는 지금 기간 · 카메라 조건에서의 건수입니다."),
                                          QStringLiteral("건수는 서버 facets=type 로 받습니다(서버가 주지 않으면 비어 있음). 연결 "
                                                         "끊김 · 녹화 실패는 카메라 이벤트가 아니라 시스템 이벤트입니다. 기호 ◆ 심각 · "
                                                         "▲ 높음 · ● 보통 은 규칙(S19)에서 정한 우선순위입니다."),
                                          types));
  g->addLayout(type_head);
  for (const QString& t : knownEventTypes()) {
    auto* row = new QHBoxLayout;
    row->setSpacing(m::kSpaceSm);
    auto* cb = new QCheckBox(types);
    cb->setObjectName(QStringLiteral("S6-05-%1").arg(t));
    cb->setAccessibleName(eventTypeName(t));
    connect(cb, &QCheckBox::toggled, this, &EventSearchPage::markDirty);
    auto* name = new QLabel(types);
    name->setObjectName(QStringLiteral("S6-05-%1-name").arg(t));
    name->setProperty("typeId", t);
    name->installEventFilter(this);
    auto* count = muted(QString(), types);
    count->setObjectName(QStringLiteral("S6-05-%1-count").arg(t));
    QFont f;
    f.setFamilies({QStringLiteral("IBM Plex Mono"), QStringLiteral("Consolas")});
    f.setPixelSize(m::kTextSm);
    count->setFont(f);
    type_boxes_[t] = cb;
    type_names_[t] = name;
    type_counts_[t] = count;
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
  QPushButton* save = ui::kit::secondaryButton(QStringLiteral("필터 저장"), foot_w);
  save->setObjectName(QStringLiteral("S6-06-save"));
  save->setEnabled(false);
  save->setProperty("screenState", QStringLiteral("server_pending"));
  save->setToolTip(QStringLiteral("서버 준비 중 — 계정 레이아웃 saved_filters"));
  foot->addWidget(search_btn_, 1);
  foot->addWidget(save);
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

  // S6-08 결과 머리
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
  cancel_btn_ = ui::kit::ghostButton(QStringLiteral("취소"), result_head_);
  cancel_btn_->setObjectName(QStringLiteral("S6-08-cancel"));
  connect(cancel_btn_, &QPushButton::clicked, this, &EventSearchPage::cancelSearch);
  head->addWidget(count_);
  head->addWidget(meta_);
  head->addWidget(hour_chip_);
  head->addWidget(excluded_);
  head->addWidget(cancel_btn_);
  head->addStretch();
  download_btn_ = ui::kit::ghostButton(QStringLiteral("다운로드"), result_head_);
  download_btn_->setObjectName(QStringLiteral("S6-08-download"));
  download_btn_->setToolTip(QStringLiteral("고른 이벤트 구간의 녹화를 내려받기"));
  connect(download_btn_, &QPushButton::clicked, this, &EventSearchPage::downloadSelected);
  export_btn_ = ui::kit::ghostButton(QStringLiteral("내보내기"), result_head_);
  export_btn_->setObjectName(QStringLiteral("S6-08-export"));
  export_btn_->setToolTip(QStringLiteral("고른 이벤트 구간을 내보내기(반출)"));
  connect(export_btn_, &QPushButton::clicked, this, &EventSearchPage::exportSelected);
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
  QPushButton* csv = ui::kit::secondaryButton(QStringLiteral("CSV"), result_head_);
  csv->setObjectName(QStringLiteral("S6-08-csv"));
  csv->setEnabled(false);
  csv->setToolTip(QStringLiteral("서버 준비 중 — GET /api/v1/events?format=csv(최대 10만 건 · 감사 기록)"));
  head->addWidget(download_btn_);
  head->addWidget(export_btn_);
  head->addWidget(seg);
  head->addWidget(csv);
  auto* help = new ui::HelpButton(
      QStringLiteral("S6-08 결과"),
      QStringLiteral("최신순으로 보이고, 아래로 스크롤하면 다음 묶음을 이어서 불러옵니다. 여러 개를 골라 내려받거나 내보냅니다."),
      QStringLiteral("검색 중: 진행 표시와 [취소]. 0건: 원인과 넓히기 버튼. 오류: 서버 응답이 없으면 '검색하지 못했습니다 · 다시 "
                     "시도', 결과는 직전 것을 흐리게 유지. 서버 전환 중이면 전환 뒤 자동으로 다시 요청합니다. 두 번 누르거나 "
                     "Enter = 그 시점 재생(5초 전부터). CSV 는 지금 조건의 전체 결과(최대 10만 건)를 내려받고 감사 로그에 남깁니다."),
      result_head_);
  head->addWidget(help);
  col->addWidget(result_head_);

  // S6-09 결과 — 카드(썸네일) · 표(목록)가 같은 모델 · 선택을 쓴다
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
  views_->addWidget(cards_);
  views_->addWidget(table_);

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
  }
  result_state_ = new ui::kit::ScreenState(views_, center);
  result_state_->setObjectName(QStringLiteral("S6-09-state"));
  connect(result_state_, &ui::kit::ScreenState::retryRequested, this, &EventSearchPage::search);
  connect(result_state_, &ui::kit::ScreenState::actionRequested, this, [this] {
    setPeriod(Period::ThisMonth);
    search();
  });
  // 0건 카드에 [필터 초기화] 를 [이번 달로 넓히기] 아래에 더한다(공용 ScreenState 의 행동 버튼은 하나뿐)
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
                               "원천은 ONVIF 토픽과 규칙 이름입니다. 클립은 규칙에서 정한 사전 · 사후 길이로 저장됩니다."));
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
  QFont mono;
  mono.setFamilies({QStringLiteral("IBM Plex Mono"), QStringLiteral("Consolas")});
  mono.setPixelSize(m::kTextSm);
  d_range_->setFont(mono);
  mono.setPixelSize(m::kTextXs);
  d_source_->setFont(mono);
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
  connect(detail_export_, &QPushButton::clicked, this, [this] {
    if (const EventItem* ev = currentEvent()) {
      const Selection s = selectionOf({*ev});
      emit intentRequested(QStringLiteral("export.open"), {{QStringLiteral("cameras"), s.cameras},
                                                           {QStringLiteral("start_us"), s.start_us},
                                                           {QStringLiteral("end_us"), s.end_us}});
    }
  });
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
  const int cols = std::max(1, w / (kCardMinWidth + EventCardDelegate::kGap));
  // QListView 는 칸 끝이 뷰포트 너비와 같으면 줄을 바꾼다 — 1px 남긴다
  const int cw = std::max(kCardMinWidth, (w - 1) / cols);
  card_delegate_->setCardWidth(cw);
  cards_->setGridSize(QSize(cw, EventCardDelegate::cardHeight() + EventCardDelegate::kGap));
}

void EventSearchPage::refreshCameras() {
  if (!deps_.rest) return;
  QPointer<EventSearchPage> self(this);
  deps_.rest->get(QStringLiteral("/api/v1/cameras"), [self](net::ApiResult r) {
    if (!self || !r.ok || !r.body.is_array()) return;
    QStringList checked = self->pending_cameras_;
    self->pending_cameras_.clear();
    for (int i = 0; i < self->camera_list_->count(); ++i)
      if (self->camera_list_->item(i)->checkState() == Qt::Checked)
        checked << self->camera_list_->item(i)->data(Qt::UserRole).toString();
    const QSignalBlocker block(self->camera_list_);
    self->camera_list_->clear();
    for (const json& c : r.body) {
      if (!c.is_object() || !c.contains("id") || !c["id"].is_string()) continue;
      const QString id = qs(c["id"].get<std::string>());
      const QString name = c.contains("name") && c["name"].is_string() ? qs(c["name"].get<std::string>()) : QString();
      self->names_[id] = name;
      auto* it = new QListWidgetItem(name.isEmpty() ? id : name, self->camera_list_);
      it->setData(Qt::UserRole, id);
      it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
      it->setCheckState(checked.contains(id) ? Qt::Checked : Qt::Unchecked);
    }
    emit self->cameraNamesChanged(self->names_);
    self->refreshHeader();
    // 이름이 새로 왔으면 결과 표의 카메라 칸도 다시
    for (int row = 0; row < self->model_->rowCount() && row < self->events_.size(); ++row)
      self->model_->item(row, ColCamera)->setText(self->cameraName(self->events_[row].camera));
    self->refreshDetail();
  });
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
  {
    const QSignalBlocker block(camera_list_);
    for (int i = 0; i < camera_list_->count(); ++i) {
      QListWidgetItem* it = camera_list_->item(i);
      it->setCheckState(cameras.contains(it->data(Qt::UserRole).toString()) ? Qt::Checked : Qt::Unchecked);
    }
  }
  // 목록이 아직 오지 않았으면 오면 체크한다
  pending_cameras_ = camera_list_->count() == 0 ? cameras : QStringList();
  for (auto it = type_boxes_.begin(); it != type_boxes_.end(); ++it) {
    const QSignalBlocker block(it.value());
    it.value()->setChecked(!type.isEmpty() && it.key() == type);
  }
  pending_type_ = type_boxes_.contains(type) ? QString() : type;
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
  for (int i = 0; i < camera_list_->count(); ++i)
    if (camera_list_->item(i)->checkState() == Qt::Checked) q.cameras << camera_list_->item(i)->data(Qt::UserRole).toString();
  // 목록이 오기 전에 의도로 받은 카메라 · 칸이 없는 유형도 그대로 싣는다
  q.cameras << pending_cameras_;
  for (auto it = type_boxes_.begin(); it != type_boxes_.end(); ++it)
    if (it.value()->isChecked()) q.types << it.key();
  if (!pending_type_.isEmpty()) q.types << pending_type_;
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
  search_btn_->setProperty("dirty", true);
  search_btn_->setToolTip(QStringLiteral("조건이 바뀌었습니다 — 검색 (Enter)"));
  ui::kit::repolish(search_btn_);
  refreshBars();
}

void EventSearchPage::setPhase(const QString& phase) {
  result_head_->setProperty("searchPhase", phase);
  cancel_btn_->setVisible(phase == QLatin1String("searching"));
}

void EventSearchPage::search() { fetch(false); }

void EventSearchPage::loadMore() {
  if (loading_ || cursor_.isEmpty()) return;
  fetch(true);
}

void EventSearchPage::pickHour(int hour) {
  hour_ = hour < 0 || hour == hour_ ? -1 : hour;
  hideMemo();
  refreshBars();
  search();
}

void EventSearchPage::setView(View view) {
  if (QAbstractButton* b = view_group_->button(static_cast<int>(view))) b->setChecked(true);
  views_->setCurrentWidget(view == View::Thumb ? static_cast<QWidget*>(cards_) : table_);
  views_->setProperty("view", view == View::Thumb ? QStringLiteral("thumb") : QStringLiteral("list"));
  if (view == View::Thumb) layoutCards();
}

EventSearchPage::View EventSearchPage::view() const {
  return views_->currentWidget() == cards_ ? View::Thumb : View::List;
}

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
    setPhase(QStringLiteral("searching"));
    result_state_->showLoading(QStringLiteral("검색 중…"));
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
      // 직전 결과가 있으면 그것을 다시 보이고 흐리게(띠) — 검색 중 카드가 덮고 있었다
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
  cause << QStringLiteral("카메라 %1대 기준").arg(cams ? cams : camera_list_->count());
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

void EventSearchPage::resetFilter() {
  pending_cameras_.clear();
  pending_type_.clear();
  hour_ = -1;
  {
    const QSignalBlocker block(camera_list_);
    for (int i = 0; i < camera_list_->count(); ++i) camera_list_->item(i)->setCheckState(Qt::Unchecked);
  }
  for (QCheckBox* cb : type_boxes_) cb->setChecked(false);
  acked_->setCurrentIndex(0);
  tod_btn_->setChecked(false);
  for (QToolButton* b : dow_btns_) b->setChecked(true);
  setPeriod(Period::Today);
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
    auto* cam = new QStandardItem(cameraName(ev.camera));
    auto* ack = new QStandardItem(ev.acked() ? QStringLiteral("✓ 확인됨") : QStringLiteral("○ 미확인"));
    ack->setForeground(theme.color(ev.acked() ? u"okt" : u"tx2"));
    row << time << type << cam << ack;
    for (QStandardItem* it : row) it->setEditable(false);
    model_->appendRow(row);
  }
}

void EventSearchPage::applyFacets() {
  if (!dist_state_) return;
  // 유형 줄 — 심각도 기호(의미 색) + 이름, 건수
  const ui::ThemeManager& theme = ui::ThemeManager::instance();
  for (auto it = type_names_.begin(); it != type_names_.end(); ++it) {
    const QString& t = it.key();
    const int sev = facets_.type_severity.value(t, defaultTypeSeverity(t));
    it.value()->setText(QStringLiteral("<span style=\"color:%1; font-size:%2px\">%3</span>&nbsp; %4")
                            .arg(theme.color(severityToken(sev)).name())
                            .arg(m::kTextXs)
                            .arg(severitySymbol(sev), eventTypeName(t).toHtmlEscaped()));
    QLabel* count = type_counts_.value(t);
    count->setText(facets_.type_count.contains(t) ? QLocale(QLocale::Korean).toString(facets_.type_count.value(t)) : QString());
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
    count_->setText(QStringLiteral("— 건"));
    const int cams = static_cast<int>(query().cameras.size());
    meta_->setText(QStringLiteral("%1 · %2 합계에서 찾는 중")
                       .arg(cams ? QStringLiteral("카메라 %1대").arg(cams) : QStringLiteral("모든 카메라"), periodName()));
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
  excluded_->setVisible(facets_.excluded_cameras > 0);
  excluded_->setText(QStringLiteral("권한 밖 %1대 제외").arg(facets_.excluded_cameras));
  excluded_->setToolTip(QStringLiteral("권한 밖 카메라 %1대는 검색에서 빠졌습니다").arg(facets_.excluded_cameras));
  const int checked = static_cast<int>(query().cameras.size());
  camera_count_->setText(checked ? QStringLiteral("%1 / %2대").arg(checked).arg(camera_list_->count())
                                 : QStringLiteral("%1대").arg(camera_list_->count()));
  const bool any = !selectedEvents().isEmpty();
  download_btn_->setEnabled(any);
  export_btn_->setEnabled(any);
  for (QPushButton* b : {download_btn_, export_btn_})
    if (!any) b->setToolTip(QStringLiteral("결과에서 이벤트를 고르세요"));
  if (any) {
    download_btn_->setToolTip(QStringLiteral("고른 이벤트 구간의 녹화를 내려받기"));
    export_btn_->setToolTip(QStringLiteral("고른 이벤트 구간을 내보내기(반출)"));
  }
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
  d_camera_->setText(cameraName(ev->camera));
  d_source_->setText(ev->source.isEmpty() ? QStringLiteral("—") : ev->source);
  d_ack_->setText(ev->acked() ? QStringLiteral("✓ 확인됨%1").arg(ev->acked_by.isEmpty() ? QString() : QStringLiteral(" · ") + ev->acked_by)
                              : QStringLiteral("○ 미확인"));
  d_ack_->setStyleSheet(QStringLiteral("color: %1;").arg(theme.color(ev->acked() ? u"okt" : u"tx").name()));
  d_alarm_->setText(ev->alarm.isEmpty() ? QStringLiteral("없음 · 정보 이벤트")
                                        : ev->alarm + QStringLiteral(" · 확인에 조치 메모 필요"));
  d_alarm_->setStyleSheet(ev->alarm.isEmpty() ? QStringLiteral("color: %1;").arg(theme.color(u"tx3").name()) : QString());
  ack_btn_->setVisible(!ev->acked() && memo_box_->isHidden());
  ack_btn_->setToolTip(ev->alarm.isEmpty() ? QStringLiteral("이벤트 확인") : QStringLiteral("알람 조치 메모를 적고 확인"));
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
  if (!deps_.rest->token().isEmpty()) req.setRawHeader("Authorization", "Bearer " + deps_.rest->token().toUtf8());
  req.setTransferTimeout(deps_.rest->timeoutMs());
  QNetworkReply* reply = nam_->get(req);
  QPointer<EventSearchPage> self(this);
  connect(reply, &QNetworkReply::finished, this, [self, reply, id] {
    reply->deleteLater();
    if (!self) return;
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const bool first = self->snapshot_state_ == QLatin1String("unknown");
    QPixmap pm;
    if (status == 200 && pm.loadFromData(reply->readAll())) {
      self->snapshots_.insert(id, pm);
      self->snapshot_state_ = QStringLiteral("available");
    } else if (first && (status == 404 || status == 405 || status == 501)) {
      self->snapshot_state_ = QStringLiteral("server_pending");
    } else if (first && status == 403) {
      self->snapshot_state_ = QStringLiteral("no_permission");
    } else {
      self->snapshot_missing_.insert(id);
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
  int asked = 0;
  for (const EventItem& ev : events_) {
    if (snapshot_asked_.size() >= kMaxSnapshots) break;
    if (!snapshot_asked_.contains(ev.id)) {
      requestSnapshot(ev.id);
      ++asked;
    }
  }
  Q_UNUSED(asked);
}

void EventSearchPage::playSelected() {
  const EventItem* ev = currentEvent();
  if (!ev) return;
  emit intentRequested(QStringLiteral("playback.open"), {{QStringLiteral("cameras"), QStringList{ev->camera}},
                                                         {QStringLiteral("at_us"), ev->start_us - kClipBeforeUs}});
}

void EventSearchPage::bookmarkCurrent() {
  if (const EventItem* ev = currentEvent())
    emit intentRequested(QStringLiteral("bookmark.add"), {{QStringLiteral("camera"), ev->camera},
                                                          {QStringLiteral("at_us"), ev->start_us},
                                                          {QStringLiteral("end_us"), ev->end_us}});
}

void EventSearchPage::acknowledgeCurrent() {
  const EventItem* ev = currentEvent();
  if (!ev || ev->acked()) return;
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
        self->ack_btn_->setEnabled(false);
        self->ack_btn_->setToolTip(QStringLiteral("권한: EVENT 필요"));
        return emit self->notice(QStringLiteral("권한: EVENT 필요"));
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
  const QList<EventItem> sel = selectedEvents();
  if (sel.isEmpty()) return;
  const Selection s = selectionOf(sel);
  emit intentRequested(QStringLiteral("download.open"), {{QStringLiteral("cameras"), s.cameras},
                                                         {QStringLiteral("start_us"), s.start_us},
                                                         {QStringLiteral("end_us"), s.end_us}});
}

void EventSearchPage::exportSelected() {
  const QList<EventItem> sel = selectedEvents();
  if (sel.isEmpty()) return;
  const Selection s = selectionOf(sel);
  emit intentRequested(QStringLiteral("export.open"), {{QStringLiteral("cameras"), s.cameras},
                                                       {QStringLiteral("start_us"), s.start_us},
                                                       {QStringLiteral("end_us"), s.end_us}});
}

void EventSearchPage::refreshTodRow() {
  tod_row_->setVisible(tod_btn_->isChecked());
  tod_next_day_->setVisible(tod_to_->time() < tod_from_->time());
}

qint64 EventSearchPage::now() const {
  return deps_.now ? deps_.now() : QDateTime::currentMSecsSinceEpoch() * 1000;
}

QString EventSearchPage::cameraName(const QString& id) const {
  const QString n = names_.value(id);
  return n.isEmpty() ? id : n;
}

}  // namespace nvr::client::screens::event_search
