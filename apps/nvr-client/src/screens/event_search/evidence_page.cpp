#include "screens/event_search/evidence_page.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QButtonGroup>
#include <QDateTime>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QStandardItemModel>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/event_search/event_search_widgets.h"
#include "ui/help_button.h"
#include "ui/kit/buttons.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/data_table.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/form_row.h"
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

// 와이어프레임 상세 = flex: 1 1 340px(목록이 flex-grow 999 라 사실상 340) — 단계 알약도 이 폭에서 캔버스처럼 줄을 바꾼다
constexpr int kDetailWidth = 340;
const QString kBookmarks = QStringLiteral("/api/v1/bookmarks");
const QString kRequests = QStringLiteral("/api/v1/subject-requests");
const QString kStorageManage = QStringLiteral("storage.manage");
const QString kRequestManage = QStringLiteral("request.manage");
const QString kSwitchingTip = QStringLiteral("서버 전환 중 — 전환되면 다시 보냅니다");

// 와이어프레임 6열 — 제목(+ 다른 노드 칩) · 카메라 · 구간(두 줄) · 상태 · 기한 · 사건 · 담당 · 크기
enum Column { ColTitle, ColCamRange, ColStatus, ColDue, ColCase, ColSize, ColCount };
constexpr int kSub = EvidenceCellDelegate::kSubRole;

// 저장 크기 — 10진(디스크 관례). 1억 바이트부터 GB(0.4 GB · 3.1 GB · 412 GB)
QString sizeText(qint64 bytes) {
  if (bytes <= 0) return QStringLiteral("—");
  const QLocale c = QLocale::c();
  auto num = [&](double v) { return c.toString(v, 'f', v >= 100 ? 0 : 1); };
  if (bytes >= 1'000'000'000'000LL) return num(bytes / 1e12) + QStringLiteral(" TB");
  if (bytes >= 100'000'000LL) return num(bytes / 1e9) + QStringLiteral(" GB");
  if (bytes >= 1'000'000LL) return num(bytes / 1e6) + QStringLiteral(" MB");
  return num(bytes / 1e3) + QStringLiteral(" KB");
}

// 서버 전환 중(연결 끊김 · 대기 노드 503 not_active) — 오류가 아니라 전환 뒤 다시 보낼 것
bool serverSwitching(const net::ApiResult& r) {
  return r.error.code == QLatin1String("offline") || r.error.code == QLatin1String("not_active") || r.status == 503;
}

QLabel* muted(const QString& text, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setProperty("muted", true);
  return l;
}

}  // namespace

EvidencePage::EvidencePage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S21"));
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildHead());

  auto* content = new QWidget;
  auto* body = new QHBoxLayout(content);
  body->setContentsMargins(0, 0, 0, 0);
  body->setSpacing(0);
  body->addWidget(buildList(), 1);
  body->addWidget(buildDetail());
  state_ = new ui::kit::ScreenState(content, this);
  state_->setObjectName(QStringLiteral("S21-state"));
  connect(state_, &ui::kit::ScreenState::retryRequested, this, &EvidencePage::reload);
  col->addWidget(state_, 1);

  ui::kit::setThemedStyle(this, QStringLiteral("#S21-02 { background: {{pn}}; border-left: 1px solid {{ln}}; }"
                                               " #S21-05-form { background: {{tb}}; border-bottom: 1px solid {{ln}}; }"
                                               " #S21-05 { background: {{bg}}; border: 1px solid {{pu}}; border-radius: %1px; }"
                                               " #S21-05-title { color: {{pu}}; font-weight: 600; }"
                                               " #S21-05-due[soon=\"true\"] { color: {{evt}}; font-weight: 600; }"
                                               " #S21-05-due { color: {{tx2}}; }"
                                               // 단계 알약 — 좌우 여백은 contentsMargins(크기 계산에 확실히 들어간다)
                                               " QLabel[step=\"done\"] { color: {{okt}}; border: 1px solid {{ln2}}; border-radius: 10px; }"
                                               " QLabel[step=\"cur\"] { color: {{act}}; background: {{acb}}; border: 1px solid {{ac}}; border-radius: 10px; }"
                                               " QLabel[step=\"todo\"] { color: {{tx3}}; border: 1px solid {{ln2}}; border-radius: 10px; }"
                                               " QLabel[stepSep=\"true\"] { color: {{tx4}}; }"
                                               " #S21-04 { border-top: 1px solid {{ln}}; }"
                                               // [잠금 해제] = 와이어프레임 class="b d"(bb 바탕 · bl 테두리 · rect 글자). 실행 버튼(rec 바탕)은
                                               // 확인 창 안에만 있고, 이것은 확인 창을 여는 단추다.
                                               " QPushButton#S21-04-unlock { background: {{bb}}; border: 1px solid {{bl}}; color: {{rect}}; }"
                                               " QPushButton#S21-04-unlock:hover { border-color: {{rect}}; }"
                                               " QPushButton#S21-04-unlock:disabled { background: {{rs}}; border-color: {{ln2}}; color: {{txd}}; }"
                                               " #S21-04-blocked { color: {{evt}}; }"
                                               " #S21-02-due[soon=\"true\"] { color: {{evt}}; font-weight: 600; }"
                                               " #S21-01-total b { color: {{tx}}; }")
                                        .arg(m::kRadiusLg) +
                                    chipStyleTemplate());
  if (deps_.session) {
    connect(deps_.session, &net::SessionManager::loggedIn, this, &EvidencePage::refreshPermissions);
    // 서버 전환 중 = 변경 잠김, 전환이 끝나면 모아 둔 요청을 다시 보낸다
    connect(deps_.session, &net::SessionManager::stateChanged, this, [this](net::SessionManager::State s) {
      if (s == net::SessionManager::State::Reconnecting) enterSwitching();
    });
    connect(deps_.session, &net::SessionManager::sessionRestored, this, [this] {
      if (switching_) leaveSwitching();
    });
  }
  refreshPermissions();
  refreshDetail();
}

QWidget* EvidencePage::buildHead() {
  top_bar_ = new ui::kit::Toolbar(this);
  top_bar_->setObjectName(QStringLiteral("S21-head"));
  // 와이어프레임: [세그먼트](작업 공간이 맨 앞에 붙인다) · ? · ⟷ · 잠긴 구간 합계 · [열람 요구 접수]
  auto* help = new ui::HelpButton(
      QStringLiteral("S21 북마크 · 증거 보존"),
      QStringLiteral("잠근 구간은 보존기간이 지나도 지워지지 않습니다. 정보주체 열람 요구도 여기서 접수하고 이어서 처리합니다."),
      QStringLiteral("필요 권한: 북마크 · 잠금 = BOOKMARK, 잠금 해제 = storage.manage + 사유 + 비밀번호 재확인, 열람 요구 = "
                     "request.manage. 잠금은 그 구간의 녹화 파일과 그 날짜의 암호 키(DEK)를 함께 지킵니다. 기한 7일 전에 "
                     "알림이 와서 연장하거나 해제합니다. 감사자는 감사 화면(S20)에서 조회만 합니다. 서버: GET %1 · PUT %1/{id} · "
                     "POST %1/{id}/lock · POST %1/{id}/unlock · POST %2")
          .arg(kBookmarks, kRequests),
      top_bar_);
  help->setProperty("elementId", QStringLiteral("S21-help"));  // objectName 은 helpButton 그대로(공용 원 모양 QSS)
  top_bar_->addWidget(help);
  top_bar_->addStretch();
  // 잠긴 구간 합계(n GB · 볼륨 n%)는 서버가 줄 때만 — 목록 크기를 더해 볼륨 비율처럼 보이게 하지 않는다
  total_ = new QLabel(QStringLiteral("잠긴 구간 —"), top_bar_);
  total_->setObjectName(QStringLiteral("S21-01-total"));
  total_->setProperty("muted", true);
  total_->setToolTip(QStringLiteral("GET /api/v1/bookmarks 의 locked_bytes · volume_percent"));
  top_bar_->addWidget(total_);
  intake_btn_ = ui::kit::secondaryButton(QStringLiteral("열람 요구 접수"), top_bar_);
  intake_btn_->setObjectName(QStringLiteral("S21-05-intake"));
  connect(intake_btn_, &QPushButton::clicked, this, &EvidencePage::showIntake);
  top_bar_->addWidget(intake_btn_);
  return top_bar_;
}

QWidget* EvidencePage::buildList() {
  auto* list = new QWidget(this);
  auto* col = new QVBoxLayout(list);
  col->setContentsMargins(m::kSpaceXl, m::kSpaceLg, m::kSpaceXl, m::kSpaceLg);
  col->setSpacing(m::kSpaceMd);

  auto* filters = new QHBoxLayout;
  filters->setSpacing(m::kSpaceSm);
  filter_group_ = new QButtonGroup(this);
  const std::pair<BookmarkFilter, QString> chips[] = {
      {BookmarkFilter::All, QStringLiteral("전체")},
      {BookmarkFilter::Locked, QStringLiteral("■ 잠금")},
      {BookmarkFilter::BookmarkOnly, QStringLiteral("□ 북마크만")},
      {BookmarkFilter::DueSoon, QStringLiteral("▲ 기한 임박")},
      {BookmarkFilter::Request, QStringLiteral("◆ 열람 요구")},
      {BookmarkFilter::Expired, QStringLiteral("기한 지남")}};
  const char* ids[] = {"all", "locked", "bookmark", "due", "request", "expired"};
  for (int i = 0; i < 6; ++i) {
    QToolButton* b = chipButton(QStringLiteral("S21-01-filter-%1").arg(QLatin1String(ids[i])), chips[i].second, list);
    fitChip(b);
    filter_group_->addButton(b, static_cast<int>(chips[i].first));
    filters->addWidget(b);
  }
  filter_group_->button(static_cast<int>(BookmarkFilter::All))->setChecked(true);
  connect(filter_group_, &QButtonGroup::idClicked, this, [this](int id) { setFilter(static_cast<BookmarkFilter>(id)); });
  filters->addStretch();
  auto* search_label = muted(QStringLiteral("검색"), list);
  search_ = new QLineEdit(list);
  search_->setObjectName(QStringLiteral("S21-01-search"));
  search_->setPlaceholderText(QStringLiteral("제목 · 사건 번호"));
  search_->setFixedWidth(200);
  search_label->setBuddy(search_);
  connect(search_, &QLineEdit::textChanged, this, &EvidencePage::refreshList);
  filters->addWidget(search_label);
  filters->addWidget(search_);
  col->addLayout(filters);

  model_ = new QStandardItemModel(0, ColCount, this);
  model_->setHorizontalHeaderLabels({QStringLiteral("제목"), QStringLiteral("카메라 · 구간"), QStringLiteral("상태"),
                                     QStringLiteral("기한"), QStringLiteral("사건 · 담당"), QStringLiteral("크기")});
  table_ = new ui::kit::DataTable(list);
  table_->setObjectName(QStringLiteral("S21-01"));
  table_->setModel(model_);
  table_->setSortingEnabled(false);
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  table_->setWordWrap(false);
  // 두 줄 칸(카메라 위 · 구간 아래 mono 흐림) — 이 표만 줄을 높인다
  table_->verticalHeader()->setDefaultSectionSize(kRowHeight);
  table_->verticalHeader()->setMinimumSectionSize(kRowHeight);
  // 모든 칸을 같은 delegate 로 — 글의 위 줄이 칸마다 같다(와이어프레임 td vertical-align: top). 공용 숫자 칸(세로 가운데)은
  // 쓰지 않고 크기 칸은 오른쪽 맞춤 · mono(와이어프레임 td.mono). 고른 줄 막대도 이 delegate 가 0번 칸에 그린다.
  table_->setItemDelegateForColumn(ColTitle, new EvidenceCellDelegate(EvidenceCellDelegate::Kind::Title, table_));
  table_->setItemDelegateForColumn(ColCamRange, new EvidenceCellDelegate(EvidenceCellDelegate::Kind::TwoLine, table_));
  for (int c : {ColStatus, ColDue, ColCase, ColSize})
    table_->setItemDelegateForColumn(c, new EvidenceCellDelegate(EvidenceCellDelegate::Kind::Plain, table_));
  fitTable();
  connect(table_->selectionModel(), &QItemSelectionModel::currentChanged, this, [this] {
    saveMemo();  // 다른 항목으로 옮기기 전에 고친 메모를 저장한다
    refreshDetail();
  });
  col->addWidget(table_, 1);
  list_empty_ = muted(QStringLiteral("해당하는 항목이 없습니다"), list);
  list_empty_->setObjectName(QStringLiteral("S21-01-empty"));
  list_empty_->setAlignment(Qt::AlignCenter);
  list_empty_->hide();
  col->addWidget(list_empty_);
  legend_ = muted(QString(), list);
  legend_->setObjectName(QStringLiteral("S21-01-legend"));
  legend_->setFont(ui::uiFont(m::kTextXs));
  col->addWidget(legend_);
  col->addStretch(0);  // 표가 최대 높이(줄 수)에 닿으면 남는 높이는 범례 아래로
  refreshLegend();
  return list;
}

QWidget* EvidencePage::buildDetail() {
  auto* panel = new QWidget(this);
  panel->setObjectName(QStringLiteral("S21-02"));
  panel->setAttribute(Qt::WA_StyledBackground);
  panel->setFixedWidth(kDetailWidth);
  auto* col = new QVBoxLayout(panel);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);

  // S21-05 열람 요구 접수
  intake_ = new QWidget(panel);
  intake_->setObjectName(QStringLiteral("S21-05-form"));
  intake_->setAttribute(Qt::WA_StyledBackground);
  auto* form = new QVBoxLayout(intake_);
  form->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  form->setSpacing(m::kSpaceMd);
  auto* form_head = new SectionHeader(QStringLiteral("열람 요구 접수"), SectionHeader::Level::Panel, intake_);
  form_head->setHelp(QStringLiteral("S21-05 열람 요구 접수"),
                     QStringLiteral("정보주체가 본인이 찍힌 영상을 요구하면 접수합니다. 기한은 접수일로부터 10일입니다."),
                     QStringLiteral("접수하면 구간을 찾아 잠그고, 제3자를 가린 MP4 로 내보낸 뒤 결재 · 제공 · 종결 순서로 "
                                    "진행합니다. 열람을 거절 · 연기하면 사유를 통지합니다. 모든 단계는 열람 대장에 남습니다."));
  form->addWidget(form_head);
  intake_who_ = new QLineEdit(intake_);
  intake_who_->setObjectName(QStringLiteral("S21-05-who"));
  intake_who_->setPlaceholderText(QStringLiteral("성명 · 연락처"));
  form->addWidget(new ui::kit::FormRow(QStringLiteral("요구자"), intake_who_, intake_, true));
  auto* dates = new QHBoxLayout;
  intake_date_ = new QLineEdit(intake_);
  intake_date_->setObjectName(QStringLiteral("S21-05-date"));
  intake_date_->setInputMask(QStringLiteral("0000-00-00"));
  dates->addWidget(new ui::kit::FormRow(QStringLiteral("접수일"), intake_date_, intake_), 1);
  intake_due_ = new QLabel(intake_);
  intake_due_->setObjectName(QStringLiteral("S21-05-due-date"));
  dates->addWidget(new ui::kit::FormRow(QStringLiteral("기한"), intake_due_, intake_), 1);
  form->addLayout(dates);
  intake_what_ = new QLineEdit(intake_);
  intake_what_->setObjectName(QStringLiteral("S21-05-what"));
  form->addWidget(new ui::kit::FormRow(QStringLiteral("요구 내용 · 대략의 시각 · 장소"), intake_what_, intake_, true));
  auto* form_btns = new QHBoxLayout;
  form_btns->addStretch();
  QPushButton* cancel = ui::kit::ghostButton(QStringLiteral("취소"), intake_);
  cancel->setObjectName(QStringLiteral("S21-05-cancel"));
  connect(cancel, &QPushButton::clicked, this, &EvidencePage::closeIntake);
  intake_ok_ = ui::kit::primaryButton(QStringLiteral("접수"), intake_);
  intake_ok_->setObjectName(QStringLiteral("S21-05-submit"));
  connect(intake_ok_, &QPushButton::clicked, this, &EvidencePage::submitIntake);
  form_btns->addWidget(cancel);
  form_btns->addWidget(intake_ok_);
  form->addLayout(form_btns);
  for (QLineEdit* e : {intake_who_, intake_date_, intake_what_})
    connect(e, &QLineEdit::textChanged, this, &EvidencePage::refreshIntakeOk);
  intake_->hide();
  col->addWidget(intake_);

  // S21-02 상세
  auto* box = new QVBoxLayout;
  box->setContentsMargins(m::kSpaceLg + 2, m::kSpaceLg + 2, m::kSpaceLg + 2, m::kSpaceLg + 2);
  box->setSpacing(m::kSpaceMd);
  detail_empty_ = muted(QStringLiteral("목록에서 항목을 고르세요"), panel);
  detail_empty_->setObjectName(QStringLiteral("S21-02-empty"));
  box->addWidget(detail_empty_);
  detail_ = new QWidget(panel);
  auto* dcol = new QVBoxLayout(detail_);
  dcol->setContentsMargins(0, 0, 0, 0);
  dcol->setSpacing(m::kSpaceMd);
  auto* title_row = new QHBoxLayout;
  d_title_ = new QLabel(detail_);
  d_title_->setObjectName(QStringLiteral("S21-02-title"));
  d_title_->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  d_lock_ = new QLabel(detail_);
  d_lock_->setObjectName(QStringLiteral("S21-02-lock-state"));
  d_lock_->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  title_row->addWidget(d_title_, 1);
  title_row->addWidget(d_lock_);
  dcol->addLayout(title_row);
  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(m::kSpaceMd);
  grid->setVerticalSpacing(m::kSpaceSm);
  int row = 0;
  auto field = [&](const QString& name, const QString& id, QLabel** label = nullptr) {
    auto* v = new QLabel(detail_);
    v->setObjectName(id);
    v->setWordWrap(true);
    v->setTextInteractionFlags(Qt::TextSelectableByMouse);
    QLabel* n = muted(name, detail_);
    if (label) *label = n;
    grid->addWidget(n, row, 0, Qt::AlignTop);
    grid->addWidget(v, row++, 1);
    return v;
  };
  d_range_ = field(QStringLiteral("구간"), QStringLiteral("S21-02-range"));
  QFont mono;
  mono.setFamilies({QStringLiteral("IBM Plex Mono"), QStringLiteral("Consolas")});
  mono.setPixelSize(m::kTextSm);
  d_range_->setFont(mono);
  d_camera_ = field(QStringLiteral("카메라"), QStringLiteral("S21-02-camera"));
  d_due_ = field(QStringLiteral("잠금 기한"), QStringLiteral("S21-02-due"));
  d_case_ = field(QStringLiteral("사건 번호"), QStringLiteral("S21-02-case"));
  d_owner_ = field(QStringLiteral("담당"), QStringLiteral("S21-02-owner"));
  d_link_ = field(QStringLiteral("연결"), QStringLiteral("S21-02-link"));
  d_node_ = field(QStringLiteral("저장 노드"), QStringLiteral("S21-02-node"), &d_node_label_);
  grid->setColumnStretch(1, 1);
  dcol->addLayout(grid);

  // S21-05 열람 요구 처리 — 단계(지금 단계만 강조) · 기한 · 가림 내보내기 · 제공 · 종결
  request_box_ = new QWidget(detail_);
  request_box_->setObjectName(QStringLiteral("S21-05"));
  request_box_->setAttribute(Qt::WA_StyledBackground);
  auto* rcol = new QVBoxLayout(request_box_);
  rcol->setContentsMargins(m::kSpaceLg - 2, m::kSpaceLg - 2, m::kSpaceLg - 2, m::kSpaceLg - 2);
  rcol->setSpacing(m::kSpaceMd);
  auto* rhead = new QHBoxLayout;
  rhead->setSpacing(m::kSpaceSm);
  request_title_ = new QLabel(request_box_);
  request_title_->setObjectName(QStringLiteral("S21-05-title"));
  request_due_ = new QLabel(request_box_);
  request_due_->setObjectName(QStringLiteral("S21-05-due"));
  request_due_->setFont(ui::uiFont(m::kTextSm));
  rhead->addWidget(request_title_);
  rhead->addWidget(request_due_);
  rhead->addStretch();
  rhead->addWidget(new ui::HelpButton(
      QStringLiteral("S21-05 열람 요구 처리"), QStringLiteral("단계를 따라 처리합니다. 지금 단계의 버튼만 누를 수 있습니다."),
      QStringLiteral("가림 내보내기는 S5 에서 MP4 + 지정 영역 가림(재인코딩)으로 만듭니다. 결재는 S5 반출 요청 탭에서 "
                     "export.approve 권한자가 합니다. 제공 · 종결은 결재 뒤에만 됩니다(request.manage). 요구 건이 열려 있는 "
                     "동안 이 구간의 잠금은 해제할 수 없습니다."),
      request_box_));
  rcol->addLayout(rhead);
  // 단계 알약 — 한 줄로 흐르고 넘치면 다음 줄(와이어프레임 flex-wrap), 사이에 ›
  const auto& steps = requestSteps();
  auto* steps_w = new QWidget(request_box_);
  steps_w->setObjectName(QStringLiteral("S21-05-steps"));
  auto* flow = new FlowLayout(steps_w, m::kSpaceXs, m::kSpaceXs);
  for (int i = 0; i < steps.size(); ++i) {
    if (i > 0) {
      auto* sep = new QLabel(QStringLiteral("›"), steps_w);
      sep->setProperty("stepSep", true);
      sep->setFont(ui::uiFont(m::kTextXs));
      sep->setFixedHeight(20);
      flow->addWidget(sep);
    }
    auto* pill = new QLabel(steps_w);
    pill->setObjectName(QStringLiteral("S21-05-step-%1").arg(QLatin1String(steps[i].id)));
    pill->setFont(ui::uiFont(m::kTextXs));
    pill->setFixedHeight(20);
    // 와이어프레임 padding 2px 8px — QSS padding 은 크기 계산에 늦게 들어가 글이 테두리에 붙었다
    pill->setContentsMargins(m::kSpaceMd, 0, m::kSpaceMd, 0);
    pill->setAlignment(Qt::AlignCenter);
    request_steps_ << pill;
    flow->addWidget(pill);
  }
  rcol->addWidget(steps_w);
  request_note_ = muted(QString(), request_box_);
  request_note_->setObjectName(QStringLiteral("S21-05-note"));
  request_note_->setFont(ui::uiFont(m::kTextSm));
  request_note_->setWordWrap(true);
  rcol->addWidget(request_note_);
  auto* rbtns = new QHBoxLayout;
  rbtns->setSpacing(m::kSpaceSm);
  QPushButton* masked = ui::kit::primaryButton(QStringLiteral("가림 내보내기 상태"), request_box_);
  request_export_ = masked;
  masked->setObjectName(QStringLiteral("S21-05-export"));
  masked->setFixedHeight(m::kControlSmall);
  connect(masked, &QPushButton::clicked, this, [this] {
    if (const BookmarkItem* b = current(); b && cameraAllows(*b, nvr::perm::EXPORT))
      emit intentRequested(QStringLiteral("export.open"), {{QStringLiteral("cameras"), QStringList{b->camera}},
                                                           {QStringLiteral("start_us"), b->at_us},
                                                           {QStringLiteral("end_us"), b->end_us},
                                                           {QStringLiteral("request"), b->request}});
  });
  request_close_ = ui::kit::secondaryButton(QStringLiteral("제공 · 종결"), request_box_);
  request_close_->setObjectName(QStringLiteral("S21-05-close"));
  request_close_->setFixedHeight(m::kControlSmall);
  connect(request_close_, &QPushButton::clicked, this, &EvidencePage::closeRequest);
  rbtns->addWidget(masked);
  rbtns->addWidget(request_close_);
  rbtns->addStretch();
  rcol->addLayout(rbtns);
  dcol->addWidget(request_box_);

  memo_ = new QPlainTextEdit(detail_);
  memo_->setObjectName(QStringLiteral("S21-02-memo"));
  memo_->setAccessibleName(QStringLiteral("메모"));
  memo_->setFixedHeight(m::kRow * 3);
  memo_->setToolTip(QStringLiteral("고치면 잠시 뒤 저장됩니다(PUT %1/{id})").arg(kBookmarks));
  dcol->addWidget(new ui::kit::FormRow(QStringLiteral("메모"), memo_, detail_));
  // 고친 뒤 잠깐 쉬면 저장 — 다른 항목으로 옮길 때도 저장(currentChanged)
  memo_timer_ = new QTimer(this);
  memo_timer_->setSingleShot(true);
  memo_timer_->setInterval(kMemoSaveMs);
  connect(memo_timer_, &QTimer::timeout, this, &EvidencePage::saveMemo);
  connect(memo_, &QPlainTextEdit::textChanged, this, [this] {
    if (memo_loading_ || memo_pending_ || shown_id_.isEmpty()) return;
    memo_id_ = shown_id_;
    memo_timer_->start();
  });

  auto* acts = new QHBoxLayout;
  acts->setSpacing(m::kSpaceSm);
  QPushButton* play = ui::kit::primaryButton(QStringLiteral("재생"), detail_);
  play_btn_ = play;
  play->setObjectName(QStringLiteral("S21-02-play"));
  connect(play, &QPushButton::clicked, this, [this] {
    if (const BookmarkItem* b = current(); b && cameraAllows(*b, nvr::perm::PLAYBACK))
      emit intentRequested(QStringLiteral("playback.open"),
                           {{QStringLiteral("cameras"), QStringList{b->camera}}, {QStringLiteral("at_us"), b->at_us}});
  });
  QPushButton* exp = ui::kit::secondaryButton(QStringLiteral("내보내기"), detail_);
  export_btn_ = exp;
  exp->setObjectName(QStringLiteral("S21-02-export"));
  connect(exp, &QPushButton::clicked, this, [this] {
    if (const BookmarkItem* b = current(); b && cameraAllows(*b, nvr::perm::EXPORT))
      emit intentRequested(QStringLiteral("export.open"), {{QStringLiteral("cameras"), QStringList{b->camera}},
                                                           {QStringLiteral("start_us"), b->at_us},
                                                           {QStringLiteral("end_us"), b->end_us}});
  });
  extend_btn_ = ui::kit::secondaryButton(QStringLiteral("기한 연장"), detail_);
  extend_btn_->setObjectName(QStringLiteral("S21-02-extend"));
  extend_btn_->setToolTip(QStringLiteral("잠금 기한을 6개월 늘립니다"));
  connect(extend_btn_, &QPushButton::clicked, this, &EvidencePage::extendCurrent);
  lock_btn_ = ui::kit::secondaryButton(QStringLiteral("증거 잠금"), detail_);
  lock_btn_->setObjectName(QStringLiteral("S21-02-lock"));
  lock_btn_->setToolTip(QStringLiteral("보존기간이 지나도 지워지지 않게 6개월 잠급니다"));
  connect(lock_btn_, &QPushButton::clicked, this, &EvidencePage::lockCurrent);
  acts->addWidget(play);
  acts->addWidget(exp);
  acts->addWidget(extend_btn_);
  acts->addWidget(lock_btn_);
  acts->addStretch();
  dcol->addLayout(acts);

  // S21-04 잠금 해제 — 위험 단추는 확인 창 안에만 둔다
  unlock_row_ = new QWidget(detail_);
  unlock_row_->setObjectName(QStringLiteral("S21-04"));
  unlock_row_->setAttribute(Qt::WA_StyledBackground);
  auto* ucol = new QVBoxLayout(unlock_row_);
  ucol->setContentsMargins(0, m::kSpaceMd + 2, 0, 0);
  ucol->setSpacing(m::kSpaceMd);
  auto* uhead = new QHBoxLayout;
  uhead->setSpacing(m::kSpaceSm);
  unlock_btn_ = ui::kit::secondaryButton(QStringLiteral("잠금 해제"), unlock_row_);
  unlock_btn_->setObjectName(QStringLiteral("S21-04-unlock"));
  connect(unlock_btn_, &QPushButton::clicked, this, [this] { askUnlock(); });
  uhead->addWidget(unlock_btn_);
  uhead->addWidget(new ui::HelpButton(
      QStringLiteral("S21-04 잠금 해제"),
      QStringLiteral("해제하면 보존기간에 따라 지워질 수 있습니다. 되돌릴 수 없으므로 사유와 비밀번호를 다시 받습니다."),
      QStringLiteral("권한: storage.manage. 보존기간이 이미 지난 구간은 다음 정리 때 바로 삭제되고, 그 날짜의 키(DEK)도 "
                     "파기됩니다(해제 뒤 24시간 유예). 열린 열람 요구 · 결재 대기 반출이 걸린 구간은 해제할 수 없습니다. 해제는 "
                     "감사 로그와 파기 대장에 남습니다."),
      unlock_row_));
  uhead->addStretch();
  ucol->addLayout(uhead);
  unlock_blocked_ = new QLabel(unlock_row_);
  unlock_blocked_->setObjectName(QStringLiteral("S21-04-blocked"));
  unlock_blocked_->setFont(ui::uiFont(m::kTextSm));
  unlock_blocked_->setWordWrap(true);
  ucol->addWidget(unlock_blocked_);
  dcol->addWidget(unlock_row_);
  box->addWidget(detail_);
  box->addStretch();
  col->addLayout(box, 1);
  return panel;
}

void EvidencePage::reload() {
  if (!deps_.rest) return;
  saveMemo();  // 고치던 메모가 새 목록에 덮이지 않게 먼저 보낸다
  state_->showLoading();
  const quint64 gen = ++gen_;
  QPointer<EvidencePage> self(this);
  deps_.rest->get(kBookmarks, [self, gen](net::ApiResult r) {
    if (!self || gen != self->gen_) return;
    if (serverSwitching(r)) {
      // 서버 전환 중 — 보던 목록을 남기고(띠) 변경을 잠근다. 전환이 끝나면 다시 받는다.
      self->enterSwitching();
      if (!self->items_.isEmpty()) self->state_->showReady();
      self->state_->showError(QStringLiteral("서버 전환 중 — 전환되면 다시 받습니다"));
      return;
    }
    const Probe probe = ui::kit::classifyProbe(r);
    self->server_ok_ = probe == Probe::Available;
    self->refreshPermissions();
    if (!ui::kit::applyProbe(self->state_, probe, r,
                             {QStringLiteral("GET %1").arg(kBookmarks), QStringLiteral("POST %1/{id}/lock").arg(kBookmarks),
                              QStringLiteral("POST %1/{id}/unlock").arg(kBookmarks), QStringLiteral("POST %1").arg(kRequests)},
                             QStringLiteral("BOOKMARK")))
      return;
    self->items_ = bookmarksFromJson(r.body);
    self->locked_bytes_ = r.body.is_object() && r.body.contains("locked_bytes") && r.body["locked_bytes"].is_number()
                              ? r.body["locked_bytes"].get<qint64>()
                              : -1;
    self->volume_percent_ = r.body.is_object() && r.body.contains("volume_percent") && r.body["volume_percent"].is_number()
                                ? r.body["volume_percent"].get<double>()
                                : -1;
    for (const BookmarkItem& b : self->items_) self->saved_us_ = std::max(self->saved_us_, b.updated_us);
    self->refreshList();
    // 세션 신호 없이도(다른 노드로 바로 붙었다) 받기가 되면 전환이 끝난 것 — 모아 둔 요청을 보낸다
    if (self->switching_) self->leaveSwitching(false);
  });
}

void EvidencePage::setCameraNames(const QMap<QString, QString>& names) {
  names_ = names;
  refreshList();
}

void EvidencePage::setCameraPerms(const QMap<QString, quint32>& perms) {
  camera_perms_ = perms;
  refreshDetail();
}

bool EvidencePage::cameraAllows(const BookmarkItem& b, quint32 bit) const {
  QStringList cams = b.cameras;
  if (cams.isEmpty() && !b.camera.isEmpty()) cams << b.camera;
  return std::all_of(cams.begin(), cams.end(), [&](const QString& c) {
    const auto it = camera_perms_.constFind(c);
    return it == camera_perms_.constEnd() || (*it & bit) != 0;
  });
}

void EvidencePage::enterSwitching() {
  if (switching_) return;
  switching_ = true;
  refreshPermissions();
  refreshDetail();
}

void EvidencePage::leaveSwitching(bool reload_after) {
  switching_ = false;
  refreshPermissions();
  refreshDetail();
  // 전환 중 실패한 요청을 차례로 다시 보낸다(각각 끝나면 목록을 다시 받는다) · 고치던 메모도
  const QList<Queued> queued = std::exchange(queued_, {});
  for (const Queued& q : queued) send(q.method, q.path, q.body, q.done_text, q.after);
  saveMemo();
  if (queued.isEmpty() && reload_after) reload();
}

void EvidencePage::setFilter(BookmarkFilter filter) {
  filter_ = filter;
  if (QAbstractButton* b = filter_group_->button(static_cast<int>(filter))) b->setChecked(true);
  refreshList();
}

QString EvidencePage::dueText(const BookmarkItem& b, qint64 t) const {
  if (!b.locked || b.lock_until_us <= 0) return QStringLiteral("—");
  const QString date = ui::kit::formatTime(b.lock_until_us, ui::kit::TimeFormat::Date, deps_.zone);
  if (lockExpired(b, t)) return QStringLiteral("▲ %1 · 만료").arg(date);
  if (dueSoon(b, t)) return QStringLiteral("▲ %1 · D-%2").arg(date.mid(5)).arg(daysLeft(b.lock_until_us, t));
  return date;
}

void EvidencePage::refreshList() {
  if (state_->state() == ui::kit::ScreenState::State::ServerPending ||
      state_->state() == ui::kit::ScreenState::State::NoPermission)
    return;
  const QString keep = current() ? current()->id : QString();
  const qint64 t = now();
  shown_.clear();
  for (const BookmarkItem& b : items_)
    if (matches(b, filter_, search_->text(), t)) shown_ << b;
  model_->removeRows(0, model_->rowCount());
  const ui::ThemeManager& theme = ui::ThemeManager::instance();
  QFont bold = table_->font();
  bold.setWeight(QFont::DemiBold);
  QFont mono = table_->font();  // 크기 칸(와이어프레임 td.mono) — 자리 맞춘 숫자
  mono.setFamilies({QStringLiteral("IBM Plex Mono"), QStringLiteral("Consolas")});
  ui::setTabularNumbers(mono);
  int select = -1;
  for (const BookmarkItem& b : shown_) {
    QList<QStandardItem*> row;
    QStringList case_parts;
    if (!b.case_no.isEmpty()) case_parts << b.case_no;
    if (!b.owner.isEmpty()) case_parts << b.owner;
    const QString range = ui::kit::formatTime(b.at_us, ui::kit::TimeFormat::DateTime, deps_.zone).mid(5, 11) +
                          QStringLiteral(" – ") + ui::kit::formatTime(b.end_us, ui::kit::TimeFormat::Time, deps_.zone).left(5);
    const QStringList cams = cameraNames(b);
    row << new QStandardItem(b.name.isEmpty() ? QStringLiteral("(제목 없음)") : b.name) << new QStandardItem(camerasShort(cams))
        << new QStandardItem(b.locked ? QStringLiteral("■ 잠금") : QStringLiteral("□ 북마크"))
        << new QStandardItem(dueText(b, t))
        << new QStandardItem((b.request.isEmpty() ? QString() : QStringLiteral("◆ ")) +
                             (case_parts.isEmpty() ? QStringLiteral("—") : case_parts.join(QStringLiteral(" · "))))
        << new QStandardItem(sizeText(b.size_bytes));
    // 제목 칸의 칩 = 다른 노드(NODE-B), 카메라 칸의 아래 줄 = 구간
    row[ColTitle]->setData(b.node, kSub);
    row[ColCamRange]->setData(range, kSub);
    row[ColCamRange]->setToolTip(cams.join(QStringLiteral(" · ")) + QStringLiteral("\n") + range);
    row[ColTitle]->setFont(bold);
    if (!b.node.isEmpty()) row[ColTitle]->setToolTip(QStringLiteral("다른 노드(%1)에서 만든 항목").arg(b.node));
    // 한 줄 칸은 두 줄 칸의 위 줄에 맞춘다(와이어프레임) — 크기는 오른쪽 맞춤
    for (int c : {ColStatus, ColDue, ColCase})
      row[c]->setData(QVariant::fromValue(Qt::Alignment(Qt::AlignLeft | Qt::AlignTop)), Qt::TextAlignmentRole);
    row[ColSize]->setData(QVariant::fromValue(Qt::Alignment(Qt::AlignRight | Qt::AlignTop)), Qt::TextAlignmentRole);
    row[ColSize]->setFont(mono);
    if (!b.locked) row[ColStatus]->setForeground(theme.color(u"tx3"));
    if (dueSoon(b, t) || lockExpired(b, t)) {
      row[ColDue]->setForeground(theme.color(u"evt"));
      row[ColDue]->setFont(bold);
    }
    row[ColCase]->setForeground(theme.color(u"tx2"));
    for (QStandardItem* it : row) it->setEditable(false);
    if (b.id == keep) select = model_->rowCount();
    model_->appendRow(row);
  }
  const auto locked = std::count_if(items_.begin(), items_.end(), [](const BookmarkItem& b) { return b.locked; });
  if (locked_bytes_ >= 0) {
    total_->setText(QStringLiteral("잠긴 구간 <b>%1</b>%2")
                        .arg(sizeText(locked_bytes_),
                             volume_percent_ >= 0 ? QStringLiteral(" · 볼륨 %1%").arg(QLocale::c().toString(volume_percent_, 'f', 1))
                                                  : QString()));
    total_->setToolTip(QStringLiteral("잠금 %1건").arg(locked));
  } else {
    total_->setText(QStringLiteral("잠금 %1건").arg(locked));
  }
  if (items_.isEmpty())
    state_->showEmpty(QStringLiteral("북마크가 없습니다"), QStringLiteral("재생 화면에서 B 로 북마크를 더합니다"));
  else
    state_->showReady();
  list_empty_->setVisible(!items_.isEmpty() && shown_.isEmpty());
  // 표는 줄만큼만 높이고(넘치면 남은 높이 안에서 스크롤) 범례가 바로 아래에 붙는다(와이어프레임)
  const int head_h = table_->horizontalHeader()->sizeHint().height();
  const int rows = std::max(1, static_cast<int>(model_->rowCount()));
  table_->setMaximumHeight(head_h + rows * kRowHeight + 2 * table_->frameWidth());
  selectRow(select >= 0 ? select : 0);
  refreshDetail();
  refreshLegend();
}

void EvidencePage::refreshLegend() {
  // 범례 + 마지막 저장 시각(와이어프레임 "… · 저장됨 14:31")
  QString text = QStringLiteral("■ 잠금 · □ 북마크만 · ▲ 기한 임박 · ◆ 열람 요구");
  if (saved_us_ > 0) text += QStringLiteral(" · 저장됨 ") + QDateTime::fromMSecsSinceEpoch(saved_us_ / 1000, deps_.zone).toString(QStringLiteral("HH:mm"));
  legend_->setText(text);
}

void EvidencePage::fitTable() {
  // 와이어프레임 비율(1040 폭 표): 제목 · 카메라 · 구간 · 상태 · 기한 · 사건 · 담당(남는 폭) · 크기
  QHeaderView* h = table_->horizontalHeader();
  h->setStretchLastSection(false);
  h->resizeSection(ColTitle, 180);
  h->resizeSection(ColCamRange, 190);
  h->resizeSection(ColStatus, 80);
  h->resizeSection(ColDue, 120);
  h->resizeSection(ColSize, 72);
  h->setSectionResizeMode(ColCase, QHeaderView::Stretch);
}

void EvidencePage::selectRow(int row) {
  if (row < 0 || row >= model_->rowCount()) return;
  table_->selectionModel()->setCurrentIndex(model_->index(row, 0),
                                            QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
}

const BookmarkItem* EvidencePage::current() const {
  const QModelIndex cur = table_->selectionModel()->currentIndex();
  if (!cur.isValid() || cur.row() >= shown_.size()) return nullptr;
  return &shown_[cur.row()];
}

bool EvidencePage::can(const QString& perm) const {
  return !deps_.session || deps_.session->hasGlobalPermission(perm);
}

void EvidencePage::refreshPermissions() {
  const bool req = can(kRequestManage);
  intake_btn_->setEnabled(server_ok_ && req);
  intake_btn_->setToolTip(!req ? ui::kit::permissionTooltip(kRequestManage)
                               : !server_ok_ ? QStringLiteral("서버 준비 중 — POST %1").arg(kRequests) : QString());
  // 서버 전환 중에는 접수 칸을 닫지 않는다(적은 것을 남긴다) — [접수]만 잠긴다
  if (!intake_btn_->isEnabled() && !switching_) intake_->hide();
  refreshIntakeOk();
}

void EvidencePage::refreshIntakeOk() {
  const QDate d = QDate::fromString(intake_date_->text(), QStringLiteral("yyyy-MM-dd"));
  intake_due_->setText(d.isValid() ? d.addDays(kRequestDays).toString(QStringLiteral("yyyy-MM-dd")) : QStringLiteral("—"));
  const bool filled = d.isValid() && !intake_who_->text().trimmed().isEmpty() && !intake_what_->text().trimmed().isEmpty();
  intake_ok_->setEnabled(filled && !switching_ && !intake_busy_);
  intake_ok_->setToolTip(switching_     ? kSwitchingTip
                         : intake_busy_ ? QStringLiteral("보내는 중…")
                         : filled       ? QString()
                                        : QStringLiteral("요구자 · 접수일 · 요구 내용을 채우세요"));
}

void EvidencePage::refreshDetail() {
  const BookmarkItem* b = current();
  detail_empty_->setVisible(!b);
  detail_->setVisible(b);
  if (!b) {
    shown_id_.clear();
    return;
  }
  const qint64 t = now();
  d_title_->setText(b->name.isEmpty() ? QStringLiteral("(제목 없음)") : b->name);
  d_lock_->setText(b->locked ? QStringLiteral("■ 잠금") : QStringLiteral("□ 북마크만"));
  d_lock_->setStyleSheet(QStringLiteral("color: %1;").arg(ui::ThemeManager::instance().color(b->locked ? u"tx" : u"tx3").name()));
  d_range_->setText(ui::kit::formatTime(b->at_us, ui::kit::TimeFormat::DateTime, deps_.zone) + QStringLiteral(" – ") +
                    ui::kit::formatTime(b->end_us, ui::kit::TimeFormat::Time, deps_.zone));
  d_camera_->setText(cameraNames(*b).join(QStringLiteral(" · ")));
  QString due = QStringLiteral("—");
  if (b->locked && b->lock_until_us > 0) {
    due = ui::kit::formatTime(b->lock_until_us, ui::kit::TimeFormat::Date, deps_.zone);
    if (lockExpired(*b, t))
      due += QStringLiteral(" · ▲ 만료 — 연장 또는 해제 필요");
    else if (dueSoon(*b, t))
      due += QStringLiteral(" · ▲ D-%1").arg(daysLeft(b->lock_until_us, t));
  }
  d_due_->setText(due);
  d_due_->setProperty("soon", dueSoon(*b, t));
  ui::kit::repolish(d_due_);
  d_case_->setText(b->case_no.isEmpty() ? QStringLiteral("—") : b->case_no);
  d_owner_->setText(b->owner.isEmpty() ? QStringLiteral("—") : b->owner);
  d_link_->setText(b->links.isEmpty() ? QStringLiteral("—") : b->links);
  d_node_->setText(b->node);
  d_node_->setVisible(!b->node.isEmpty());
  d_node_label_->setVisible(!b->node.isEmpty());

  // 열람 요구 단계
  request_box_->setVisible(!b->request.isEmpty());
  request_title_->setText(QStringLiteral("◆ 열람 요구 #%1").arg(b->request));
  if (b->request_due_us > 0) {
    const int days = daysLeft(b->request_due_us, t);
    const bool soon = days <= 3;
    request_due_->setText(QStringLiteral("%1기한 %2 · %3")
                              .arg(soon ? QStringLiteral("▲ ") : QString(),
                                   QDateTime::fromMSecsSinceEpoch(b->request_due_us / 1000, deps_.zone).toString(QStringLiteral("MM-dd")),
                                   days > 0 ? QStringLiteral("D-%1").arg(days) : QStringLiteral("기한 지남")));
    request_due_->setProperty("soon", soon);
  } else {
    request_due_->clear();
    request_due_->setProperty("soon", false);
  }
  ui::kit::repolish(request_due_);
  const int ci = requestStepIndex(b->request_step);
  const auto& steps = requestSteps();
  for (int i = 0; i < request_steps_.size(); ++i) {
    const QString st = ci < 0 ? QStringLiteral("todo") : i < ci ? QStringLiteral("done") : i == ci ? QStringLiteral("cur") : QStringLiteral("todo");
    request_steps_[i]->setText((st == QLatin1String("done") ? QStringLiteral("✓ ") : st == QLatin1String("cur") ? QStringLiteral("● ") : QString()) +
                               QString::fromUtf8(steps[i].label));
    request_steps_[i]->setProperty("step", st);
    ui::kit::repolish(request_steps_[i]);
  }
  request_note_->setText(b->request_note);
  request_note_->setVisible(!b->request_note.isEmpty());
  const bool at_provide = ci == 5;
  const bool req_ok = can(kRequestManage);
  request_close_->setEnabled(at_provide && req_ok && !b->request_export.isEmpty() && !switching_);
  request_close_->setToolTip(!req_ok        ? ui::kit::permissionTooltip(kRequestManage)
                             : switching_  ? kSwitchingTip
                             : !at_provide ? QStringLiteral("결재 뒤에 할 수 있습니다")
                             : b->request_export.isEmpty() ? QStringLiteral("열람 요구 반출 작업이 없습니다")
                                                           : QStringLiteral("제공 기록 · 대장 종결"));

  // 메모 — 다른 항목이 오면(또는 고치는 중이 아니면) 서버 값으로. 고치는 중인 항목이면 글을 덮지 않는다.
  if (b->id != shown_id_ || (memo_id_ != b->id && memo_->toPlainText() != b->memo)) {
    memo_loading_ = true;
    memo_->setPlainText(b->memo);
    memo_loading_ = false;
  }
  shown_id_ = b->id;
  // 서버 전환 중에는 고치지 못하게(고치던 글은 남기고 전환 뒤 보낸다)
  memo_->setReadOnly(memo_pending_ || switching_);
  memo_->setToolTip(memo_pending_ ? QStringLiteral("서버 준비 중 — PUT %1/{id} {memo}").arg(kBookmarks)
                    : switching_  ? kSwitchingTip
                                  : QStringLiteral("고치면 잠시 뒤 저장됩니다(PUT %1/{id})").arg(kBookmarks));
  extend_btn_->setVisible(b->locked);
  lock_btn_->setVisible(!b->locked);
  unlock_row_->setVisible(b->locked);
  // 권한(카메라 비트)과 서버 전환 중 — 숨기지 않고 비활성 + 이유
  const bool bookmark_ok = cameraAllows(*b, nvr::perm::BOOKMARK);
  for (auto [btn, tip] : {std::pair{lock_btn_, QStringLiteral("보존기간이 지나도 지워지지 않게 6개월 잠급니다")},
                          std::pair{extend_btn_, QStringLiteral("잠금 기한을 6개월 늘립니다")}}) {
    btn->setEnabled(bookmark_ok && !switching_);
    btn->setToolTip(!bookmark_ok ? ui::kit::permissionTooltip(QStringLiteral("BOOKMARK")) : switching_ ? kSwitchingTip : tip);
  }
  const bool play_ok = cameraAllows(*b, nvr::perm::PLAYBACK), export_ok = cameraAllows(*b, nvr::perm::EXPORT);
  play_btn_->setEnabled(play_ok);
  play_btn_->setToolTip(play_ok ? QStringLiteral("이 구간을 재생 화면(S4)에서") : ui::kit::permissionTooltip(QStringLiteral("PLAYBACK")));
  for (QPushButton* btn : {export_btn_, request_export_}) {
    btn->setEnabled(export_ok);
    btn->setToolTip(export_ok ? QStringLiteral("내보내기(S5)") : ui::kit::permissionTooltip(QStringLiteral("EXPORT")));
  }
  // 열린 열람 요구 · 결재 대기 반출이 걸린 구간은 풀 수 없다(서버도 막지만 누르기 전에 이유를 보인다)
  const QString blocker = unlockBlocker(*b);
  const bool storage_ok = can(kStorageManage);
  unlock_btn_->setEnabled(blocker.isEmpty() && storage_ok && !switching_);
  unlock_btn_->setVisible(blocker.isEmpty());
  unlock_btn_->setToolTip(!storage_ok ? ui::kit::permissionTooltip(kStorageManage)
                          : switching_ ? kSwitchingTip
                                       : QStringLiteral("사유 · 대상 이름 · 비밀번호를 다시 받습니다"));
  unlock_blocked_->setVisible(!blocker.isEmpty());
  unlock_blocked_->setText(QStringLiteral("⊘ %1 이 걸려 있어 해제할 수 없습니다").arg(blocker));
}

void EvidencePage::lockCurrent() {
  const BookmarkItem* b = current();
  if (!b || !lock_btn_->isEnabled()) return;
  post(QStringLiteral("%1/%2/lock").arg(kBookmarks, b->id), {{"lock_until_us", now() + kLockUs}},
       QStringLiteral("증거 잠금 — 보존기간이 지나도 지워지지 않습니다"));
}

void EvidencePage::extendCurrent() {
  const BookmarkItem* b = current();
  if (!b || !b->locked || !extend_btn_->isEnabled()) return;
  post(QStringLiteral("%1/%2/lock").arg(kBookmarks, b->id), {{"lock_until_us", std::max(b->lock_until_us, now()) + kLockUs}},
       QStringLiteral("잠금 기한을 늘렸습니다"));
}

ui::kit::DangerConfirm* EvidencePage::askUnlock() {
  const BookmarkItem* b = current();
  if (!b || !b->locked || !unlockBlocker(*b).isEmpty() || !can(kStorageManage) || switching_) return nullptr;
  const QString id = b->id;
  auto* dlg = new ui::kit::DangerConfirm(
      QStringLiteral("잠금을 해제할까요?"),
      // 영향(S21-04 d.unlockEffect) — 그 카메라의 보존기간으로 언제 지워지는지
      QStringLiteral("▲ %1 · %2 — %3 되돌릴 수 없습니다.")
          .arg(camerasShort(cameraNames(*b)), ui::kit::formatTime(b->at_us, ui::kit::TimeFormat::DateTime, deps_.zone),
               unlockEffect(*b, now(), deps_.zone)),
      b->name.isEmpty() ? b->id : b->name, QStringLiteral("해제"), this);
  dlg->setObjectName(QStringLiteral("S21-04-confirm"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  dlg->reasonEdit()->setPlaceholderText(QStringLiteral("예: 사건 종결 — 보험 처리 완료"));
  // 비밀번호 재확인 — DangerConfirm 에는 그 칸이 없어 버튼 줄 앞에 끼운다
  auto* pw = new QLineEdit(dlg);
  pw->setObjectName(QStringLiteral("S21-04-password"));
  pw->setEchoMode(QLineEdit::Password);
  if (auto* box = qobject_cast<QVBoxLayout*>(dlg->layout()))
    box->insertWidget(box->count() - 1, new ui::kit::FormRow(QStringLiteral("비밀번호 재확인"), pw, dlg, true));
  auto gate = [dlg, pw] {
    if (pw->text().isEmpty()) dlg->executeButton()->setEnabled(false);
  };
  connect(dlg->nameEdit(), &QLineEdit::textChanged, dlg, gate);
  connect(dlg->reasonEdit(), &QLineEdit::textChanged, dlg, gate);
  // 비밀번호가 바뀌면 DangerConfirm 이 이름 · 사유로 다시 판정하게 하고(gate 도 그 신호에 붙어 있다) 비밀번호를 덧붙여 본다
  connect(pw, &QLineEdit::textChanged, dlg, [dlg] { emit dlg->nameEdit()->textChanged(dlg->nameEdit()->text()); });
  gate();
  QPointer<EvidencePage> self(this);
  connect(dlg, &QDialog::accepted, this, [self, dlg, pw, id] {
    if (!self) return;
    self->post(QStringLiteral("%1/%2/unlock").arg(kBookmarks, id), {{"reason", ss(dlg->reason())}, {"password", ss(pw->text())}},
               QStringLiteral("잠금을 해제했습니다"));
  });
  dlg->open();
  return dlg;
}

void EvidencePage::showIntake() {
  if (!intake_btn_->isEnabled()) return;
  // 이미 열려 있으면(저장 실패 뒤 · 보내는 중) 적은 것을 그대로 둔다
  if (!intake_->isHidden()) {
    intake_who_->setFocus();
    return;
  }
  intake_who_->clear();
  intake_what_->clear();
  intake_date_->setText(QDateTime::fromMSecsSinceEpoch(now() / 1000, deps_.zone).date().toString(QStringLiteral("yyyy-MM-dd")));
  intake_->show();
  intake_who_->setFocus();
}

void EvidencePage::closeIntake() { intake_->hide(); }

void EvidencePage::submitIntake() {
  const QDate d = QDate::fromString(intake_date_->text(), QStringLiteral("yyyy-MM-dd"));
  if (!d.isValid()) return;
  if (intake_busy_ || switching_) return;
  const json body = {{"requester", ss(intake_who_->text().trimmed())},
                     {"received", ss(d.toString(Qt::ISODate))},
                     {"due", ss(d.addDays(kRequestDays).toString(Qt::ISODate))},
                     {"detail", ss(intake_what_->text().trimmed())}};
  // 칸은 성공한 뒤에만 닫는다 — 실패하면 적은 것을 남기고(다시 [접수] = 다시 시도, [취소] = 버리기)
  intake_busy_ = true;
  refreshIntakeOk();
  post(kRequests, body, QStringLiteral("열람 요구를 접수했습니다 — 기한 %1").arg(d.addDays(kRequestDays).toString(Qt::ISODate)),
       [this](bool ok) {
         intake_busy_ = false;
         if (ok) {
           intake_who_->clear();
           intake_what_->clear();
           closeIntake();
         }
         refreshIntakeOk();
       });
}

void EvidencePage::closeRequest() {
  const BookmarkItem* b = current();
  if (!b || requestStepIndex(b->request_step) != 5 || b->request_export.isEmpty() || !can(kRequestManage)) return;
  post(QStringLiteral("/api/v1/exports/%1/close").arg(b->request_export), json::object(),
       QStringLiteral("열람 요구 #%1 을 제공 · 종결했습니다").arg(b->request));
}

void EvidencePage::post(const QString& path, const json& body, const QString& done_text, std::function<void(bool)> after) {
  send(QStringLiteral("POST"), path, body, done_text, std::move(after));
}

void EvidencePage::send(const QString& method, const QString& path, const json& body, const QString& done_text,
                        std::function<void(bool)> after) {
  if (!deps_.rest) return;
  if (switching_) {
    // 서버 전환 중 — 지금은 보내지 않고 전환 뒤 다시 보낸다
    queued_ << Queued{method, path, body, done_text, std::move(after)};
    return emit notice(kSwitchingTip);
  }
  QPointer<EvidencePage> self(this);
  auto done = [self, method, path, body, done_text, after](net::ApiResult r) {
    if (!self) return;
    if (serverSwitching(r)) {
      self->queued_ << Queued{method, path, body, done_text, after};
      self->enterSwitching();
      return emit self->notice(kSwitchingTip);
    }
    const Probe probe = ui::kit::classifyProbe(r);
    if (after) after(probe == Probe::Available);
    switch (probe) {
      case Probe::Available:
        if (!done_text.isEmpty()) emit self->notice(done_text);
        return self->reload();
      case Probe::ServerPending:
        return emit self->notice(QStringLiteral("서버 준비 중 — %1 %2").arg(method, path));
      case Probe::NoPermission:
        return emit self->notice(path.endsWith(QLatin1String("/unlock"))  ? ui::kit::permissionTooltip(kStorageManage)
                                 : path.endsWith(QLatin1String("/close")) ? ui::kit::permissionTooltip(kRequestManage)
                                 : path == kRequests                      ? ui::kit::permissionTooltip(kRequestManage)
                                                                          : ui::kit::permissionTooltip(QStringLiteral("BOOKMARK")));
      case Probe::Error:
        return emit self->notice(QStringLiteral("처리하지 못했습니다 — %1 · 다시 시도").arg(r.error.message));
    }
  };
  if (method == QLatin1String("PUT"))
    deps_.rest->put(path, body, std::move(done));
  else
    deps_.rest->post(path, body, std::move(done));
}

qint64 EvidencePage::now() const { return deps_.now ? deps_.now() : QDateTime::currentMSecsSinceEpoch() * 1000; }

QString EvidencePage::cameraName(const QString& id) const {
  const QString n = names_.value(id);
  return n.isEmpty() ? id : n;
}

QStringList EvidencePage::cameraNames(const BookmarkItem& b) const {
  QStringList out;
  for (const QString& id : b.cameras) out << cameraName(id);
  if (out.isEmpty() && !b.camera.isEmpty()) out << cameraName(b.camera);
  return out;
}

void EvidencePage::saveMemo() {
  if (memo_timer_) memo_timer_->stop();
  if (switching_) return;  // 고치던 항목(memo_id_)을 그대로 두고 전환이 끝나면(leaveSwitching) 보낸다
  const QString id = memo_id_;
  memo_id_.clear();
  if (id.isEmpty() || memo_pending_ || !deps_.rest) return;
  const QString text = memo_->toPlainText();
  auto it = std::find_if(items_.begin(), items_.end(), [&](const BookmarkItem& b) { return b.id == id; });
  if (it == items_.end() || it->memo == text) return;
  // 화면의 값은 바로 바꾼다(다시 받기 전까지) — 실패하면 알리고, 그 항목을 '고치는 중' 으로 되돌려 다음에 다시 보낸다
  const QString old = it->memo;
  auto setLocal = [this](const QString& bid, const QString& memo) {
    for (QList<BookmarkItem>* list : {&items_, &shown_})
      for (BookmarkItem& s : *list)
        if (s.id == bid) s.memo = memo;
  };
  setLocal(id, text);
  QPointer<EvidencePage> self(this);
  const QString path = QStringLiteral("%1/%2").arg(kBookmarks, id);
  deps_.rest->put(path, {{"memo", ss(text)}}, [self, path, id, old, text, setLocal](net::ApiResult r) {
    if (!self) return;
    if (serverSwitching(r)) {
      // 서버 전환 중 — 고친 글은 화면에 두고 전환 뒤 그대로 다시 보낸다
      self->queued_ << Queued{QStringLiteral("PUT"), path, {{"memo", ss(text)}}, QString(), [self](bool ok) {
                                if (self && ok) {
                                  self->saved_us_ = self->now();
                                  self->refreshLegend();
                                }
                              }};
      self->enterSwitching();
      return emit self->notice(kSwitchingTip);
    }
    // 목록(GET)이 된 서버의 404 = 그 북마크가 없거나(그새 지워짐) 볼 권한이 없다(f304) — 서버 준비 중이 아니다.
    // 메모는 되돌리고 목록을 다시 읽는다
    if (r.error.http_status == 404 && self->server_ok_) {
      setLocal(id, old);
      emit self->notice(QStringLiteral("북마크가 없거나 볼 권한이 없습니다 — 목록을 다시 읽습니다"));
      return self->reload();
    }
    const Probe probe = ui::kit::classifyProbe(r);
    if (probe == Probe::Error || probe == Probe::NoPermission) {
      setLocal(id, old);
      if (self->shown_id_ == id && self->memo_id_.isEmpty()) self->memo_id_ = id;
    }
    switch (probe) {
      case Probe::Available:
        self->saved_us_ = self->now();
        self->refreshLegend();
        return;
      case Probe::ServerPending:
        self->memo_pending_ = true;
        self->refreshDetail();
        return emit self->notice(QStringLiteral("서버 준비 중 — PUT %1 {memo}").arg(path));
      case Probe::NoPermission:
        return emit self->notice(ui::kit::permissionTooltip(QStringLiteral("BOOKMARK")));
      case Probe::Error:
        return emit self->notice(QStringLiteral("메모를 저장하지 못했습니다 — %1 · 다시 시도").arg(r.error.message));
    }
  });
}

}  // namespace nvr::client::screens::event_search
