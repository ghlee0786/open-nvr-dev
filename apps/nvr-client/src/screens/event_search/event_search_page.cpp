#include "screens/event_search/event_search_page.h"

#include <algorithm>
#include <utility>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDateTimeEdit>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QStandardItemModel>
#include <QTimeEdit>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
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
constexpr int kDistributionHeight = 150;
constexpr int kLoadMoreRows = 5;  // 아래 끝에서 이만큼 남으면 다음 묶음을 부른다
const QString kEventsEndpoint = QStringLiteral("GET /api/v1/events");

enum Column { ColTime, ColType, ColCamera, ColAck, ColCount };

QToolButton* chip(const QString& id, const QString& text, QWidget* parent) {
  auto* b = new QToolButton(parent);
  b->setObjectName(id);
  b->setText(text);
  b->setCheckable(true);
  b->setFixedHeight(m::kControlSmall);
  return b;
}

QLabel* muted(const QString& text, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setProperty("muted", true);
  return l;
}

QWidget* group(const QString& title, QWidget* parent, QVBoxLayout** box) {
  auto* w = new QWidget(parent);
  *box = new QVBoxLayout(w);
  (*box)->setContentsMargins(0, 0, 0, 0);
  (*box)->setSpacing(m::kSpaceSm);
  if (!title.isEmpty()) (*box)->addWidget(new SectionHeader(title, SectionHeader::Level::Group, w));
  return w;
}

QString clipLabel() { return QStringLiteral("−%1초 · +%2초").arg(kClipBeforeUs / 1'000'000).arg(kClipAfterUs / 1'000'000); }

}  // namespace

EventSearchPage::EventSearchPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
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
                                               " QLabel[muted=\"true\"] { color: {{tx3}}; }"
                                               " #S6-06-search[dirty=\"true\"] { border: 2px solid {{act}}; }")
                                    .arg(m::kRadiusLg)
                                    .arg(m::kRadiusMd));
  setPeriod(Period::Today);
  setPhase(QStringLiteral("idle"));
  result_state_->showEmpty(QStringLiteral("조건을 고르고 [검색]을 누르세요"), QStringLiteral("Enter = 검색"));
  refreshHeader();
  refreshDetail();
}

QWidget* EventSearchPage::buildSavedBar() {
  auto* bar = new ui::kit::Toolbar(this);
  bar->setObjectName(QStringLiteral("S6-01"));
  bar->addWidget(muted(QStringLiteral("저장한 필터"), bar));
  // 저장한 필터는 계정 레이아웃(saved_filters)에 두는데 지금 레이아웃 문서에 그 칸이 없다 — 가짜 칩을 두지 않는다
  auto* pending = muted(QStringLiteral("서버 준비 중 — 계정 레이아웃 saved_filters"), bar);
  pending->setObjectName(QStringLiteral("S6-01-state"));
  pending->setProperty("screenState", QStringLiteral("server_pending"));
  bar->addWidget(pending);
  bar->addStretch();
  bar->setHelp(QStringLiteral("S6-01 저장한 필터"),
               QStringLiteral("자주 쓰는 조건을 이름으로 저장해 한 번에 불러옵니다. 누르면 바로 검색합니다."),
               QStringLiteral("본인 필터와 팀에 공유된 필터가 함께 보입니다. 필터는 계정 레이아웃(saved_filters)에 저장되어 "
                              "다른 PC 에서도 같습니다. 서버 준비 중: PUT /api/v1/me/layout 의 saved_filters"));
  return bar;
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
  QPushButton* reset = ui::kit::ghostButton(QStringLiteral("필터 초기화"), head);
  reset->setObjectName(QStringLiteral("S6-reset"));
  connect(reset, &QPushButton::clicked, this, &EventSearchPage::resetFilter);
  head->addWidget(reset);
  head->setHelp(QStringLiteral("검색 필터"),
                QStringLiteral("조건을 고른 뒤 [검색]을 누릅니다. 결과는 서버가 권한으로 거른 이벤트만 돌아옵니다."),
                QStringLiteral("Enter = 검색. 조건을 바꾸면 결과는 그대로 두고 [검색] 버튼이 강조됩니다. 서버 요청: GET "
                               "/api/v1/events?from · to · tod_from · tod_to · cameras · types · severity · acked · cursor"));
  head->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  col->addWidget(head);

  auto* scroll = new QScrollArea(panel);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  auto* inner = new QWidget(scroll);
  auto* box = new QVBoxLayout(inner);
  box->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  box->setSpacing(m::kSpaceXl);

  // S6-02 기간
  QVBoxLayout* g = nullptr;
  QWidget* period = group(QStringLiteral("기간"), inner, &g);
  period->setObjectName(QStringLiteral("S6-02"));
  // 좁은 패널에서 잘리지 않게 두 줄(오늘 어제 최근 7일 / 이번 달 직접)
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
    QToolButton* b = chip(QStringLiteral("S6-02-%1").arg(QLatin1String(ids[i])), QString::fromUtf8(periods[i].second), period);
    period_group_->addButton(b, static_cast<int>(periods[i].first));
    chips->addWidget(b, i / 3, i % 3);
  }
  chips->setColumnStretch(3, 1);
  connect(period_group_, &QButtonGroup::idClicked, this, [this](int id) { setPeriod(static_cast<Period>(id)); });
  g->addLayout(chips);
  auto* range = new QGridLayout;
  range->setHorizontalSpacing(m::kSpaceSm);
  from_edit_ = new QDateTimeEdit(period);
  from_edit_->setObjectName(QStringLiteral("S6-02-from"));
  to_edit_ = new QDateTimeEdit(period);
  to_edit_->setObjectName(QStringLiteral("S6-02-to"));
  for (QDateTimeEdit* e : {from_edit_, to_edit_}) {
    e->setDisplayFormat(QStringLiteral("yyyy-MM-dd HH:mm"));
    e->setCalendarPopup(true);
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
  range->addWidget(muted(QStringLiteral("시작"), period), 0, 0);
  range->addWidget(from_edit_, 0, 1);
  range->addWidget(muted(QStringLiteral("끝"), period), 1, 0);
  range->addWidget(to_edit_, 1, 1);
  range->setColumnStretch(1, 1);
  g->addLayout(range);
  box->addWidget(period);

  // S6-03 매일 시각대 · 요일
  QWidget* tod = group({}, inner, &g);
  tod->setObjectName(QStringLiteral("S6-03"));
  auto* tod_head = new QWidget(tod);
  auto* tod_head_box = new QHBoxLayout(tod_head);
  tod_head_box->setContentsMargins(0, 0, 0, 0);
  tod_btn_ = chip(QStringLiteral("S6-03-toggle"), QStringLiteral("매일 이 시각대만"), tod_head);
  connect(tod_btn_, &QToolButton::toggled, this, [this] {
    refreshTodRow();
    markDirty();
  });
  tod_head_box->addWidget(tod_btn_);
  tod_head_box->addStretch();
  tod_head_box->addWidget(new ui::HelpButton(QStringLiteral("S6-03 시각대 · 요일"),
                    QStringLiteral("기간 안에서 매일 같은 시각대만 찾습니다. 끝이 시작보다 이르면 자정을 넘긴 것으로 봅니다."),
                    QStringLiteral("예: 22:00 ~ 06:00 은 밤 10시부터 다음 날 아침 6시까지. 요일은 시작 시각 기준입니다"
                                   "(금 22:00 ~ 토 06:00 은 금요일). 서버 인자 tod_from · tod_to, 요일은 받은 뒤 거릅니다."),
                                             tod_head));
  g->addWidget(tod_head);
  tod_row_ = new QWidget(tod);
  auto* tod_box = new QVBoxLayout(tod_row_);
  tod_box->setContentsMargins(0, 0, 0, 0);
  tod_box->setSpacing(m::kSpaceSm);
  auto* times = new QHBoxLayout;
  tod_from_ = new QTimeEdit(QTime(22, 0), tod_row_);
  tod_from_->setObjectName(QStringLiteral("S6-03-from"));
  tod_from_->setAccessibleName(QStringLiteral("시각대 시작"));
  tod_to_ = new QTimeEdit(QTime(6, 0), tod_row_);
  tod_to_->setObjectName(QStringLiteral("S6-03-to"));
  tod_to_->setAccessibleName(QStringLiteral("시각대 끝"));
  tod_next_day_ = muted(QStringLiteral("+1일"), tod_row_);
  tod_next_day_->setObjectName(QStringLiteral("S6-03-nextDay"));
  for (QTimeEdit* e : {tod_from_, tod_to_}) {
    e->setDisplayFormat(QStringLiteral("HH:mm"));
    connect(e, &QTimeEdit::timeChanged, this, [this] {
      refreshTodRow();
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
  dows->setSpacing(m::kSpace2xs);
  const QStringList names = {QStringLiteral("월"), QStringLiteral("화"), QStringLiteral("수"), QStringLiteral("목"),
                             QStringLiteral("금"), QStringLiteral("토"), QStringLiteral("일")};
  for (int i = 0; i < names.size(); ++i) {
    QToolButton* b = chip(QStringLiteral("S6-03-dow-%1").arg(i + 1), names[i], tod_row_);
    b->setChecked(true);
    connect(b, &QToolButton::toggled, this, &EventSearchPage::markDirty);
    dow_btns_ << b;
    dows->addWidget(b);
  }
  dows->addStretch();
  tod_box->addLayout(dows);
  g->addWidget(tod_row_);
  box->addWidget(tod);

  // S6-04 카메라 — 아무것도 고르지 않으면 권한 있는 전부
  QWidget* cams = group({}, inner, &g);
  cams->setObjectName(QStringLiteral("S6-04"));
  auto* cam_head = new SectionHeader(QStringLiteral("카메라"), SectionHeader::Level::Group, cams);
  camera_count_ = muted(QString(), cam_head);
  camera_count_->setObjectName(QStringLiteral("S6-04-count"));
  cam_head->addWidget(camera_count_);
  cam_head->setHelp(QStringLiteral("S6-04 카메라"), QStringLiteral("고르지 않으면 볼 수 있는 카메라 전부에서 찾습니다."),
                    QStringLiteral("볼 권한이 없는 카메라는 목록에 나오지 않고 검색 결과에서도 빠집니다(서버가 거름)."));
  g->addWidget(cam_head);
  camera_list_ = new QListWidget(cams);
  camera_list_->setObjectName(QStringLiteral("S6-04-list"));
  camera_list_->setMinimumHeight(m::kTreeRow * 5);
  connect(camera_list_, &QListWidget::itemChanged, this, [this] {
    refreshHeader();
    markDirty();
  });
  g->addWidget(camera_list_);
  box->addWidget(cams);

  // S6-05 유형 · 심각도
  QWidget* types = group({}, inner, &g);
  types->setObjectName(QStringLiteral("S6-05"));
  auto* type_head = new SectionHeader(QStringLiteral("유형"), SectionHeader::Level::Group, types);
  type_head->setHelp(QStringLiteral("S6-05 유형"), QStringLiteral("고르지 않으면 모든 유형을 찾습니다."),
                     QStringLiteral("연결 끊김 · 녹화 실패는 카메라 이벤트가 아니라 시스템 이벤트입니다. 기호 ◆ 심각 · ▲ 높음 · "
                                    "● 보통. 유형별 건수는 서버 준비 중(GET /api/v1/events?facets=type)."));
  g->addWidget(type_head);
  for (const QString& t : knownEventTypes()) {
    auto* cb = new QCheckBox(eventTypeName(t), types);
    cb->setObjectName(QStringLiteral("S6-05-%1").arg(t));
    connect(cb, &QCheckBox::toggled, this, &EventSearchPage::markDirty);
    type_boxes_[t] = cb;
    g->addWidget(cb);
  }
  auto* sev_label = new QLabel(QStringLiteral("심각도"), types);
  severity_ = new QComboBox(types);
  severity_->setObjectName(QStringLiteral("S6-05-severity"));
  severity_->addItem(QStringLiteral("전체"), 0);
  severity_->addItem(QStringLiteral("▲ 높음 이상"), 2);
  severity_->addItem(QStringLiteral("◆ 심각만"), 3);
  sev_label->setBuddy(severity_);
  connect(severity_, &QComboBox::currentIndexChanged, this, &EventSearchPage::markDirty);
  g->addWidget(sev_label);
  g->addWidget(severity_);
  box->addWidget(types);

  // S6-06 확인 상태
  QWidget* ack = group({}, inner, &g);
  ack->setObjectName(QStringLiteral("S6-06"));
  auto* ack_label = new QLabel(QStringLiteral("확인 상태"), ack);
  ack_label->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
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

  auto* foot = new QHBoxLayout;
  foot->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  search_btn_ = ui::kit::primaryButton(QStringLiteral("검색"), panel);
  search_btn_->setObjectName(QStringLiteral("S6-06-search"));
  search_btn_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("검색"), QKeySequence(Qt::Key_Return)));
  connect(search_btn_, &QPushButton::clicked, this, &EventSearchPage::search);
  QPushButton* save = ui::kit::secondaryButton(QStringLiteral("필터 저장"), panel);
  save->setObjectName(QStringLiteral("S6-06-save"));
  save->setEnabled(false);
  save->setProperty("screenState", QStringLiteral("server_pending"));
  save->setToolTip(QStringLiteral("서버 준비 중 — 계정 레이아웃 saved_filters"));
  foot->addWidget(search_btn_, 1);
  foot->addWidget(save);
  col->addLayout(foot);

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

  // S6-07 시각대별 분포 — 서버가 facets=hour 를 주지 않아 받은 쪽만으로 그리면 거짓 분포가 된다
  auto* dist = new QWidget(center);
  dist->setObjectName(QStringLiteral("S6-07"));
  dist->setAttribute(Qt::WA_StyledBackground);
  dist->setFixedHeight(kDistributionHeight);
  auto* dist_box = new QVBoxLayout(dist);
  dist_box->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  auto* dist_head = new SectionHeader(QStringLiteral("시각대별 분포"), SectionHeader::Level::Group, dist);
  dist_head->setHelp(QStringLiteral("S6-07 시각대별 분포"),
                     QStringLiteral("24시간 막대로 이벤트가 몰리는 시각을 봅니다. 막대를 누르면 그 한 시간만 결과에 남깁니다."),
                     QStringLiteral("서버 facets=hour 로 받습니다. 시각은 이 PC 의 시간대로 표시합니다."));
  dist_box->addWidget(dist_head);
  auto* dist_state = new ui::kit::ScreenState(nullptr, dist);
  dist_state->setObjectName(QStringLiteral("S6-07-state"));
  dist_state->showServerPending({QStringLiteral("GET /api/v1/events?facets=hour")});
  dist_box->addWidget(dist_state, 1);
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
  cancel_btn_ = ui::kit::ghostButton(QStringLiteral("취소"), result_head_);
  cancel_btn_->setObjectName(QStringLiteral("S6-08-cancel"));
  connect(cancel_btn_, &QPushButton::clicked, this, &EventSearchPage::cancelSearch);
  head->addWidget(count_);
  head->addWidget(meta_);
  head->addWidget(cancel_btn_);
  head->addStretch();
  download_btn_ = ui::kit::secondaryButton(QStringLiteral("다운로드"), result_head_);
  download_btn_->setObjectName(QStringLiteral("S6-08-download"));
  download_btn_->setToolTip(QStringLiteral("고른 이벤트 구간의 녹화를 내려받기"));
  connect(download_btn_, &QPushButton::clicked, this, &EventSearchPage::downloadSelected);
  export_btn_ = ui::kit::secondaryButton(QStringLiteral("내보내기"), result_head_);
  export_btn_->setObjectName(QStringLiteral("S6-08-export"));
  export_btn_->setToolTip(QStringLiteral("고른 이벤트 구간을 내보내기(반출)"));
  connect(export_btn_, &QPushButton::clicked, this, &EventSearchPage::exportSelected);
  QPushButton* thumbs = ui::kit::ghostButton(QStringLiteral("썸네일"), result_head_);
  thumbs->setObjectName(QStringLiteral("S6-08-thumbs"));
  thumbs->setEnabled(false);
  thumbs->setToolTip(QStringLiteral("서버 준비 중 — GET /api/v1/events/{id}/snapshot"));
  QPushButton* csv = ui::kit::ghostButton(QStringLiteral("CSV"), result_head_);
  csv->setObjectName(QStringLiteral("S6-08-csv"));
  csv->setEnabled(false);
  csv->setToolTip(QStringLiteral("서버 준비 중 — GET /api/v1/events?format=csv(최대 10만 건 · 감사 기록)"));
  head->addWidget(download_btn_);
  head->addWidget(export_btn_);
  head->addWidget(thumbs);
  head->addWidget(csv);
  auto* help = new ui::HelpButton(
      QStringLiteral("S6-08 결과"),
      QStringLiteral("최신순으로 보이고, 아래로 스크롤하면 다음 묶음을 이어서 불러옵니다. 여러 줄을 골라 내려받거나 내보냅니다."),
      QStringLiteral("줄을 두 번 누르거나 Enter = 그 시점 재생(5초 전부터). 검색 중에는 [취소]. 오류면 직전 결과를 흐리게 "
                     "남기고 다시 시도를 보입니다."),
      result_head_);
  head->addWidget(help);
  col->addWidget(result_head_);

  // S6-09 결과 표
  model_ = new QStandardItemModel(0, ColCount, this);
  model_->setHorizontalHeaderLabels(
      {QStringLiteral("시각"), QStringLiteral("유형"), QStringLiteral("카메라"), QStringLiteral("확인")});
  table_ = new ui::kit::DataTable;
  table_->setObjectName(QStringLiteral("S6-09"));
  table_->setModel(model_);
  // 서버가 최신순으로 이어 주는 목록이라 머리 정렬은 끈다(정렬하면 다음 묶음이 엉뚱한 자리에 붙는다)
  table_->setSortingEnabled(false);
  table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->horizontalHeader()->resizeSection(ColTime, 150);
  table_->horizontalHeader()->resizeSection(ColType, 160);
  table_->horizontalHeader()->resizeSection(ColCamera, 220);
  connect(table_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
    refreshHeader();
    refreshDetail();
  });
  connect(table_->selectionModel(), &QItemSelectionModel::currentChanged, this, &EventSearchPage::refreshDetail);
  connect(table_, &QAbstractItemView::activated, this, &EventSearchPage::playSelected);
  connect(table_->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int v) {
    if (v >= table_->verticalScrollBar()->maximum() - kLoadMoreRows) loadMore();
  });
  result_state_ = new ui::kit::ScreenState(table_, center);
  result_state_->setObjectName(QStringLiteral("S6-09-state"));
  connect(result_state_, &ui::kit::ScreenState::retryRequested, this, &EventSearchPage::search);
  connect(result_state_, &ui::kit::ScreenState::actionRequested, this, [this] {
    setPeriod(Period::ThisMonth);
    search();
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
                QStringLiteral("원천 정보를 봅니다. [이 시점 재생]은 이벤트 5초 전부터 재생 화면을 엽니다."),
                QStringLiteral("원천은 이벤트를 만든 곳(ONVIF 토픽 · 규칙 · 수집기)입니다. 스냅샷은 서버 준비 중"
                               "(GET /api/v1/events/{id}/snapshot)."));
  col->addWidget(head);

  auto* body = new QVBoxLayout;
  body->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  body->setSpacing(m::kSpaceLg);
  auto* snapshot = new QWidget(panel);
  snapshot->setObjectName(QStringLiteral("S6-10-snapshot"));
  snapshot->setAttribute(Qt::WA_StyledBackground);
  snapshot->setFixedHeight(kSnapshotHeight);
  auto* snap_box = new QVBoxLayout(snapshot);
  auto* snap_state = new ui::kit::ScreenState(nullptr, snapshot);
  snap_state->setObjectName(QStringLiteral("S6-10-snapshot-state"));
  snap_state->showServerPending({QStringLiteral("GET /api/v1/events/{id}/snapshot")});
  snap_box->addWidget(snap_state);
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
  grid->setColumnStretch(1, 1);
  dcol->addLayout(grid);

  // 알람에 연결된 이벤트의 확인 — 라이브 이벤트 패널 · 알람 화면과 같은 조치 메모(필수)
  memo_box_ = new QWidget(detail_body_);
  memo_box_->setObjectName(QStringLiteral("S6-11-memo"));
  memo_box_->setAttribute(Qt::WA_StyledBackground);
  auto* memo_col = new QVBoxLayout(memo_box_);
  memo_col->setContentsMargins(m::kSpaceMd, m::kSpaceMd, m::kSpaceMd, m::kSpaceMd);
  memo_col->setSpacing(m::kSpaceMd);
  auto* memo_label = new QLabel(QStringLiteral("조치 메모 *"), memo_box_);
  memo_label->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  memo_ = new QPlainTextEdit(memo_box_);
  memo_->setObjectName(QStringLiteral("S6-11-memo-text"));
  memo_->setAccessibleName(QStringLiteral("조치 메모 필수"));
  memo_->setPlaceholderText(QStringLiteral("예: 순찰조 확인, 외부인 귀가 조치"));
  memo_->setFixedHeight(m::kRow * 2 + m::kSpaceMd);
  memo_label->setBuddy(memo_);
  auto* memo_btns = new QHBoxLayout;
  memo_ok_ = ui::kit::primaryButton(QStringLiteral("확인 기록"), memo_box_);
  memo_ok_->setObjectName(QStringLiteral("S6-11-memo-ok"));
  QPushButton* memo_cancel = ui::kit::ghostButton(QStringLiteral("취소"), memo_box_);
  memo_cancel->setObjectName(QStringLiteral("S6-11-memo-cancel"));
  connect(memo_, &QPlainTextEdit::textChanged, this,
          [this] { memo_ok_->setEnabled(!memo_->toPlainText().trimmed().isEmpty()); });
  connect(memo_ok_, &QPushButton::clicked, this, [this] {
    if (const EventItem* ev = currentEvent()) ack(*ev, memo_->toPlainText().trimmed());
  });
  connect(memo_cancel, &QPushButton::clicked, this, [this] {
    memo_box_->hide();
    refreshDetail();
  });
  memo_btns->addWidget(memo_ok_);
  memo_btns->addWidget(memo_cancel);
  memo_btns->addStretch();
  memo_col->addWidget(memo_label);
  memo_col->addWidget(memo_);
  memo_col->addLayout(memo_btns);
  memo_box_->hide();
  memo_ok_->setEnabled(false);
  dcol->addWidget(memo_box_);

  // S6-11 조치
  auto* acts = new QHBoxLayout;
  acts->setSpacing(m::kSpaceSm);
  play_btn_ = ui::kit::primaryButton(QStringLiteral("이 시점 재생"), detail_body_);
  play_btn_->setObjectName(QStringLiteral("S6-11-play"));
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
  bookmark_btn_ = ui::kit::ghostButton(QStringLiteral("북마크"), detail_body_);
  bookmark_btn_->setObjectName(QStringLiteral("S6-11-bookmark"));
  connect(bookmark_btn_, &QPushButton::clicked, this, [this] {
    if (const EventItem* ev = currentEvent())
      emit intentRequested(QStringLiteral("bookmark.add"), {{QStringLiteral("camera"), ev->camera},
                                                            {QStringLiteral("at_us"), ev->start_us},
                                                            {QStringLiteral("end_us"), ev->end_us}});
  });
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
  q.min_severity = severity_->currentData().toInt();
  q.acked = static_cast<Acked>(acked_->currentData().toInt());
  if (tod_btn_->isChecked()) {
    q.tod_from_s = tod_from_->time().msecsSinceStartOfDay() / 1000;
    q.tod_to_s = tod_to_->time().msecsSinceStartOfDay() / 1000;
    q.dow_mask = 0;
    for (int i = 0; i < dow_btns_.size(); ++i)
      if (dow_btns_[i]->isChecked()) q.dow_mask |= 1 << i;
  }
  return q;
}

void EventSearchPage::markDirty() {
  if (!search_btn_) return;
  search_btn_->setProperty("dirty", true);
  search_btn_->setToolTip(QStringLiteral("조건이 바뀌었습니다 — 검색 (Enter)"));
  ui::kit::repolish(search_btn_);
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

void EventSearchPage::fetch(bool more) {
  if (!deps_.rest) return;
  const EventQuery q = query();
  if (!more) {
    if (q.to_us <= q.from_us) {
      result_state_->showEmpty(QStringLiteral("끝이 시작보다 앞입니다"), QStringLiteral("기간을 고친 뒤 다시 검색하세요"));
      return;
    }
    search_btn_->setProperty("dirty", false);
    search_btn_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("검색"), QKeySequence(Qt::Key_Return)));
    ui::kit::repolish(search_btn_);
    setPhase(QStringLiteral("searching"));
    result_state_->showLoading(QStringLiteral("검색 중…"));
    took_.start();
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
      if (probe == Probe::Error && self->model_->rowCount() > 0)
        self->result_state_->showError(QStringLiteral("검색하지 못했습니다 · 다시 시도"));
      else
        ui::kit::applyProbe(self->result_state_, probe, r, {kEventsEndpoint}, QStringLiteral("EVENT"));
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
      self->memo_box_->hide();
    }
    self->appendRows(got);
    self->setPhase(QStringLiteral("done"));
    if (self->events_.isEmpty()) {
      self->result_state_->showEmpty(QStringLiteral("조건에 맞는 이벤트가 없습니다"),
                                     QStringLiteral("기간 · 카메라 · 유형 조건을 넓혀 보세요"),
                                     QStringLiteral("이번 달로 넓히기"));
    } else {
      self->result_state_->showReady();
      if (!more) self->table_->selectRow(0);
    }
    self->refreshHeader();
    // 요일로 거르고 나니 화면이 다 차지 않았으면 이어서 받는다
    if (!self->cursor_.isEmpty() && self->table_->verticalScrollBar()->maximum() == 0) self->loadMore();
  });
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
  {
    const QSignalBlocker block(camera_list_);
    for (int i = 0; i < camera_list_->count(); ++i) camera_list_->item(i)->setCheckState(Qt::Unchecked);
  }
  for (QCheckBox* cb : type_boxes_) cb->setChecked(false);
  severity_->setCurrentIndex(0);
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
    type->setForeground(theme.color(ev.severity >= 3 ? u"rect" : ev.severity == 2 ? u"evt" : u"ac"));
    auto* cam = new QStandardItem(cameraName(ev.camera));
    auto* ack = new QStandardItem(ev.acked() ? QStringLiteral("✓ 확인됨") : QStringLiteral("○ 미확인"));
    ack->setForeground(theme.color(ev.acked() ? u"okt" : u"tx2"));
    row << time << type << cam << ack;
    for (QStandardItem* it : row) it->setEditable(false);
    model_->appendRow(row);
  }
}

void EventSearchPage::refreshHeader() {
  const QString phase = result_head_->property("searchPhase").toString();
  const bool searching = phase == QLatin1String("searching");
  if (searching) {
    count_->setText(QStringLiteral("— 건"));
    const int cams = static_cast<int>(query().cameras.size());
    meta_->setText(cams ? QStringLiteral("카메라 %1대에서 찾는 중").arg(cams) : QStringLiteral("모든 카메라에서 찾는 중"));
  } else if (phase == QLatin1String("done")) {
    // 전체 건수는 서버가 주지 않는다 — 받은 수와 '더 있음' 만 쓴다
    count_->setText(QStringLiteral("%1건%2").arg(QLocale(QLocale::Korean).toString(events_.size()),
                                                cursor_.isEmpty() ? QString() : QStringLiteral("+")));
    meta_->setText(QStringLiteral("%1초 · 최신순%2")
                       .arg(QString::number(took_ms_ / 1000.0, 'f', 2),
                            cursor_.isEmpty() ? QString() : QStringLiteral(" · 아래로 스크롤하면 더 불러옵니다")));
  } else {
    count_->setText(phase == QLatin1String("error") ? QStringLiteral("— 건") : QString());
    meta_->clear();
  }
  const int checked = static_cast<int>(query().cameras.size());
  camera_count_->setText(checked ? QStringLiteral("%1 / %2대").arg(checked).arg(camera_list_->count())
                                 : QStringLiteral("전체 %1대").arg(camera_list_->count()));
  const bool any = !selectedEvents().isEmpty();
  download_btn_->setEnabled(any);
  export_btn_->setEnabled(any);
}

const EventItem* EventSearchPage::currentEvent() const {
  const QModelIndex cur = table_->selectionModel()->currentIndex();
  if (!cur.isValid() || cur.row() >= events_.size()) return nullptr;
  return &events_[cur.row()];
}

QList<EventItem> EventSearchPage::selectedEvents() const {
  QList<EventItem> out;
  QList<int> rows;
  for (const QModelIndex& i : table_->selectionModel()->selectedRows()) rows << i.row();
  std::sort(rows.begin(), rows.end());
  for (int r : rows)
    if (r < events_.size()) out << events_[r];
  return out;
}

void EventSearchPage::refreshDetail() {
  const EventItem* ev = currentEvent();
  detail_empty_->setVisible(!ev);
  detail_body_->setVisible(ev);
  if (!ev) return;
  const ui::ThemeManager& theme = ui::ThemeManager::instance();
  d_type_->setText(QStringLiteral("%1 %2 · %3").arg(severitySymbol(ev->severity), eventTypeName(ev->type),
                                                    severityName(ev->severity)));
  d_type_->setStyleSheet(QStringLiteral("color: %1; font-weight: 600;")
                             .arg(theme.color(ev->severity >= 3 ? u"rect" : ev->severity == 2 ? u"evt" : u"ac").name()));
  d_range_->setText(ui::kit::formatTime(ev->start_us, ui::kit::TimeFormat::DateTime, deps_.zone) +
                    (ev->end_us > ev->start_us
                         ? QStringLiteral(" ~ ") + ui::kit::formatTime(ev->end_us, ui::kit::TimeFormat::Time, deps_.zone)
                         : QString()));
  d_camera_->setText(cameraName(ev->camera));
  d_source_->setText(ev->source.isEmpty() ? QStringLiteral("—") : ev->source);
  d_ack_->setText(ev->acked() ? QStringLiteral("✓ 확인됨%1").arg(ev->acked_by.isEmpty() ? QString() : QStringLiteral(" · ") + ev->acked_by)
                              : QStringLiteral("○ 미확인"));
  d_ack_->setStyleSheet(QStringLiteral("color: %1;").arg(theme.color(ev->acked() ? u"okt" : u"tx").name()));
  d_alarm_->setText(ev->alarm.isEmpty() ? QStringLiteral("없음 · 정보 이벤트") : ev->alarm);
  ack_btn_->setVisible(!ev->acked() && memo_box_->isHidden());
  ack_btn_->setToolTip(ev->alarm.isEmpty() ? QStringLiteral("이벤트 확인") : QStringLiteral("알람 조치 메모를 적고 확인"));
}

void EventSearchPage::playSelected() {
  const EventItem* ev = currentEvent();
  if (!ev) return;
  emit intentRequested(QStringLiteral("playback.open"), {{QStringLiteral("cameras"), QStringList{ev->camera}},
                                                         {QStringLiteral("at_us"), ev->start_us - kClipBeforeUs}});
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
        return emit self->notice(QStringLiteral("권한: EVENT 필요"));
      case Probe::Error:
        return emit self->notice(QStringLiteral("확인하지 못했습니다 — %1").arg(r.error.message));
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
