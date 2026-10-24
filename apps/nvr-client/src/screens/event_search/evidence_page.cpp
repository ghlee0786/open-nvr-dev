#include "screens/event_search/evidence_page.h"

#include <algorithm>
#include <utility>

#include <QButtonGroup>
#include <QDateTime>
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
#include <QToolButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "ui/kit/buttons.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/data_table.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/form_row.h"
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

constexpr int kDetailWidth = 380;
const QString kBookmarks = QStringLiteral("/api/v1/bookmarks");
const QString kRequests = QStringLiteral("/api/v1/subject-requests");

enum Column { ColTitle, ColCamera, ColRange, ColStatus, ColDue, ColCase, ColSize, ColNode, ColCount };

QString sizeText(qint64 bytes) {
  if (bytes <= 0) return QStringLiteral("—");
  return QLocale(QLocale::Korean).formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat);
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
                                               " #S21-05 { border: 1px solid {{pu}}; border-radius: %1px; }"
                                               " #S21-05-title { color: {{pu}}; font-weight: 600; }"
                                               " #S21-04-blocked { color: {{evt}}; }"
                                               " QLabel[muted=\"true\"] { color: {{tx3}}; }")
                                    .arg(m::kRadiusLg));
  refreshDetail();
}

QWidget* EvidencePage::buildHead() {
  auto* bar = new ui::kit::Toolbar(this);
  bar->setObjectName(QStringLiteral("S21-head"));
  auto* title = new QLabel(QStringLiteral("북마크 · 증거 보존"), bar);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  bar->addWidget(title);
  bar->addStretch();
  // 잠긴 구간 합계(n GB · 볼륨 n%)는 서버가 주는 값이 없다 — 목록 크기를 더해 볼륨 비율처럼 보이게 하지 않는다
  total_ = muted(QStringLiteral("잠긴 구간 —"), bar);
  total_->setObjectName(QStringLiteral("S21-01-total"));
  total_->setToolTip(QStringLiteral("서버 준비 중 — GET /api/v1/bookmarks 의 locked_bytes · volume_percent"));
  bar->addWidget(total_);
  intake_btn_ = ui::kit::secondaryButton(QStringLiteral("열람 요구 접수"), bar);
  intake_btn_->setObjectName(QStringLiteral("S21-05-intake"));
  connect(intake_btn_, &QPushButton::clicked, this, &EvidencePage::showIntake);
  bar->addWidget(intake_btn_);
  bar->setHelp(QStringLiteral("S21 북마크 · 증거 보존"),
               QStringLiteral("잠근 구간은 보존기간이 지나도 지워지지 않습니다. 정보주체 열람 요구도 여기서 접수하고 이어서 처리합니다."),
               QStringLiteral("필요 권한: 북마크 · 잠금 = BOOKMARK, 잠금 해제 = storage.manage + 사유 + 비밀번호 재확인, 열람 요구 = "
                              "request.manage. 잠금은 그 구간의 녹화 파일과 그 날짜의 암호 키(DEK)를 함께 지킵니다. 기한 7일 전에 "
                              "알림이 와서 연장하거나 해제합니다. 서버: GET %1 · POST %1/{id}/lock · POST %1/{id}/unlock · POST %2")
                   .arg(kBookmarks, kRequests));
  return bar;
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
      {BookmarkFilter::Request, QStringLiteral("◆ 열람 요구")}};
  const char* ids[] = {"all", "locked", "bookmark", "due", "request"};
  for (int i = 0; i < 5; ++i) {
    auto* b = new QToolButton(list);
    b->setObjectName(QStringLiteral("S21-01-filter-%1").arg(QLatin1String(ids[i])));
    b->setText(chips[i].second);
    b->setCheckable(true);
    b->setFixedHeight(m::kControlSmall);
    filter_group_->addButton(b, static_cast<int>(chips[i].first));
    filters->addWidget(b);
  }
  filter_group_->button(static_cast<int>(BookmarkFilter::All))->setChecked(true);
  connect(filter_group_, &QButtonGroup::idClicked, this, [this](int id) { setFilter(static_cast<BookmarkFilter>(id)); });
  filters->addStretch();
  auto* search_label = new QLabel(QStringLiteral("검색"), list);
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
  model_->setHorizontalHeaderLabels({QStringLiteral("제목"), QStringLiteral("카메라"), QStringLiteral("구간"),
                                     QStringLiteral("상태"), QStringLiteral("기한"), QStringLiteral("사건 · 담당"),
                                     QStringLiteral("크기"), QStringLiteral("저장 노드")});
  table_ = new ui::kit::DataTable(list);
  table_->setObjectName(QStringLiteral("S21-01"));
  table_->setModel(model_);
  table_->setSortingEnabled(false);
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->setNumericColumn(ColSize);
  table_->horizontalHeader()->resizeSection(ColTitle, 180);
  table_->horizontalHeader()->resizeSection(ColRange, 200);
  connect(table_->selectionModel(), &QItemSelectionModel::currentChanged, this, &EvidencePage::refreshDetail);
  col->addWidget(table_, 1);
  col->addWidget(muted(QStringLiteral("■ 잠금 · □ 북마크만 · ▲ 기한 임박 · ◆ 열람 요구"), list));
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
  auto* form_head = new SectionHeader(QStringLiteral("열람 요구 접수"), SectionHeader::Level::Group, intake_);
  form_head->setHelp(QStringLiteral("S21-05 열람 요구 접수"),
                     QStringLiteral("정보주체가 본인이 찍힌 영상을 요구하면 접수합니다. 기한은 접수일로부터 10일입니다."),
                     QStringLiteral("접수하면 구간을 찾아 잠그고, 제3자를 가린 MP4 로 내보낸 뒤 결재 · 제공 · 종결 순서로 "
                                    "진행합니다. 모든 단계는 열람 대장에 남습니다."));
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
  intake_due_->setObjectName(QStringLiteral("S21-05-due"));
  dates->addWidget(new ui::kit::FormRow(QStringLiteral("기한"), intake_due_, intake_), 1);
  form->addLayout(dates);
  intake_what_ = new QLineEdit(intake_);
  intake_what_->setObjectName(QStringLiteral("S21-05-what"));
  form->addWidget(new ui::kit::FormRow(QStringLiteral("요구 내용 · 대략의 시각 · 장소"), intake_what_, intake_, true));
  auto* form_btns = new QHBoxLayout;
  form_btns->addStretch();
  QPushButton* cancel = ui::kit::ghostButton(QStringLiteral("취소"), intake_);
  cancel->setObjectName(QStringLiteral("S21-05-cancel"));
  connect(cancel, &QPushButton::clicked, intake_, &QWidget::hide);
  intake_ok_ = ui::kit::primaryButton(QStringLiteral("접수"), intake_);
  intake_ok_->setObjectName(QStringLiteral("S21-05-submit"));
  connect(intake_ok_, &QPushButton::clicked, this, &EvidencePage::submitIntake);
  form_btns->addWidget(cancel);
  form_btns->addWidget(intake_ok_);
  form->addLayout(form_btns);
  auto refresh_form = [this] {
    const QDate d = QDate::fromString(intake_date_->text(), QStringLiteral("yyyy-MM-dd"));
    intake_due_->setText(d.isValid() ? d.addDays(kRequestDays).toString(QStringLiteral("yyyy-MM-dd")) : QStringLiteral("—"));
    intake_ok_->setEnabled(d.isValid() && !intake_who_->text().trimmed().isEmpty() &&
                           !intake_what_->text().trimmed().isEmpty());
  };
  for (QLineEdit* e : {intake_who_, intake_date_, intake_what_}) connect(e, &QLineEdit::textChanged, this, refresh_form);
  intake_->hide();
  col->addWidget(intake_);

  // S21-02 상세
  auto* box = new QVBoxLayout;
  box->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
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
  title_row->addWidget(d_title_, 1);
  title_row->addWidget(d_lock_);
  dcol->addLayout(title_row);
  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(m::kSpaceMd);
  grid->setVerticalSpacing(m::kSpaceSm);
  int row = 0;
  auto field = [&](const QString& name, const QString& id) {
    auto* v = new QLabel(detail_);
    v->setObjectName(id);
    v->setWordWrap(true);
    grid->addWidget(muted(name, detail_), row, 0, Qt::AlignTop);
    grid->addWidget(v, row++, 1);
    return v;
  };
  d_range_ = field(QStringLiteral("구간"), QStringLiteral("S21-02-range"));
  d_camera_ = field(QStringLiteral("카메라"), QStringLiteral("S21-02-camera"));
  d_due_ = field(QStringLiteral("잠금 기한"), QStringLiteral("S21-02-due"));
  d_case_ = field(QStringLiteral("사건 번호"), QStringLiteral("S21-02-case"));
  d_owner_ = field(QStringLiteral("담당"), QStringLiteral("S21-02-owner"));
  d_node_ = field(QStringLiteral("저장 노드"), QStringLiteral("S21-02-node"));
  grid->setColumnStretch(1, 1);
  dcol->addLayout(grid);

  // S21-05 열람 요구 처리 — 단계 상태는 서버가 아직 주지 않아 가림 내보내기로 넘기는 길만 연다
  request_box_ = new QWidget(detail_);
  request_box_->setObjectName(QStringLiteral("S21-05"));
  request_box_->setAttribute(Qt::WA_StyledBackground);
  auto* rcol = new QVBoxLayout(request_box_);
  rcol->setContentsMargins(m::kSpaceMd, m::kSpaceMd, m::kSpaceMd, m::kSpaceMd);
  request_title_ = new QLabel(request_box_);
  request_title_->setObjectName(QStringLiteral("S21-05-title"));
  rcol->addWidget(request_title_);
  rcol->addWidget(muted(QStringLiteral("접수 → 잠금 → 가림 내보내기 → 결재 → 제공 · 종결"), request_box_));
  auto* rbtns = new QHBoxLayout;
  QPushButton* masked = ui::kit::primaryButton(QStringLiteral("가림 내보내기"), request_box_);
  masked->setObjectName(QStringLiteral("S21-05-export"));
  connect(masked, &QPushButton::clicked, this, [this] {
    if (const BookmarkItem* b = current())
      emit intentRequested(QStringLiteral("export.open"), {{QStringLiteral("cameras"), QStringList{b->camera}},
                                                           {QStringLiteral("start_us"), b->at_us},
                                                           {QStringLiteral("end_us"), b->end_us},
                                                           {QStringLiteral("request"), b->request}});
  });
  QPushButton* close = ui::kit::secondaryButton(QStringLiteral("제공 · 종결"), request_box_);
  close->setObjectName(QStringLiteral("S21-05-close"));
  close->setEnabled(false);
  close->setToolTip(QStringLiteral("결재 뒤에 할 수 있습니다"));
  rbtns->addWidget(masked);
  rbtns->addWidget(close);
  rbtns->addStretch();
  rcol->addLayout(rbtns);
  dcol->addWidget(request_box_);

  memo_ = new QPlainTextEdit(detail_);
  memo_->setObjectName(QStringLiteral("S21-02-memo"));
  memo_->setReadOnly(true);
  memo_->setFixedHeight(m::kRow * 3);
  dcol->addWidget(new ui::kit::FormRow(QStringLiteral("메모"), memo_, detail_));

  auto* acts = new QHBoxLayout;
  acts->setSpacing(m::kSpaceSm);
  QPushButton* play = ui::kit::primaryButton(QStringLiteral("재생"), detail_);
  play->setObjectName(QStringLiteral("S21-02-play"));
  connect(play, &QPushButton::clicked, this, [this] {
    if (const BookmarkItem* b = current())
      emit intentRequested(QStringLiteral("playback.open"),
                           {{QStringLiteral("cameras"), QStringList{b->camera}}, {QStringLiteral("at_us"), b->at_us}});
  });
  QPushButton* exp = ui::kit::secondaryButton(QStringLiteral("내보내기"), detail_);
  exp->setObjectName(QStringLiteral("S21-02-export"));
  connect(exp, &QPushButton::clicked, this, [this] {
    if (const BookmarkItem* b = current())
      emit intentRequested(QStringLiteral("export.open"), {{QStringLiteral("cameras"), QStringList{b->camera}},
                                                           {QStringLiteral("start_us"), b->at_us},
                                                           {QStringLiteral("end_us"), b->end_us}});
  });
  extend_btn_ = ui::kit::secondaryButton(QStringLiteral("기한 연장"), detail_);
  extend_btn_->setObjectName(QStringLiteral("S21-02-extend"));
  connect(extend_btn_, &QPushButton::clicked, this, &EvidencePage::extendCurrent);
  lock_btn_ = ui::kit::secondaryButton(QStringLiteral("증거 잠금"), detail_);
  lock_btn_->setObjectName(QStringLiteral("S21-02-lock"));
  connect(lock_btn_, &QPushButton::clicked, this, &EvidencePage::lockCurrent);
  acts->addWidget(play);
  acts->addWidget(exp);
  acts->addWidget(extend_btn_);
  acts->addWidget(lock_btn_);
  acts->addStretch();
  dcol->addLayout(acts);

  // S21-04 잠금 해제 — 확인 창 안에만 위험 단추를 둔다
  unlock_row_ = new QWidget(detail_);
  auto* ucol = new QVBoxLayout(unlock_row_);
  ucol->setContentsMargins(0, m::kSpaceMd, 0, 0);
  auto* uhead = new QHBoxLayout;
  unlock_btn_ = ui::kit::secondaryButton(QStringLiteral("잠금 해제"), unlock_row_);
  unlock_btn_->setObjectName(QStringLiteral("S21-04-unlock"));
  connect(unlock_btn_, &QPushButton::clicked, this, [this] { askUnlock(); });
  uhead->addWidget(unlock_btn_);
  uhead->addStretch();
  ucol->addLayout(uhead);
  unlock_blocked_ = new QLabel(unlock_row_);
  unlock_blocked_->setObjectName(QStringLiteral("S21-04-blocked"));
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
  state_->showLoading();
  const quint64 gen = ++gen_;
  QPointer<EvidencePage> self(this);
  deps_.rest->get(kBookmarks, [self, gen](net::ApiResult r) {
    if (!self || gen != self->gen_) return;
    const Probe probe = ui::kit::classifyProbe(r);
    self->intake_btn_->setEnabled(probe == Probe::Available);
    self->intake_btn_->setToolTip(probe == Probe::ServerPending ? QStringLiteral("서버 준비 중 — POST %1").arg(kRequests)
                                                                : QString());
    if (!ui::kit::applyProbe(self->state_, probe, r,
                             {QStringLiteral("GET %1").arg(kBookmarks), QStringLiteral("POST %1/{id}/lock").arg(kBookmarks),
                              QStringLiteral("POST %1/{id}/unlock").arg(kBookmarks), QStringLiteral("POST %1").arg(kRequests)},
                             QStringLiteral("BOOKMARK")))
      return;
    self->items_ = bookmarksFromJson(r.body);
    self->refreshList();
  });
}

void EvidencePage::setCameraNames(const QMap<QString, QString>& names) {
  names_ = names;
  refreshList();
}

void EvidencePage::setFilter(BookmarkFilter filter) {
  filter_ = filter;
  if (QAbstractButton* b = filter_group_->button(static_cast<int>(filter))) b->setChecked(true);
  refreshList();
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
  int select = -1;
  for (const BookmarkItem& b : shown_) {
    QList<QStandardItem*> row;
    row << new QStandardItem(b.name.isEmpty() ? QStringLiteral("(제목 없음)") : b.name)
        << new QStandardItem(cameraName(b.camera))
        << new QStandardItem(ui::kit::formatTime(b.at_us, ui::kit::TimeFormat::DateTime, deps_.zone) + QStringLiteral(" ~ ") +
                             ui::kit::formatTime(b.end_us, ui::kit::TimeFormat::Time, deps_.zone))
        << new QStandardItem(bookmarkStatus(b, t))
        << new QStandardItem(b.locked ? ui::kit::formatTime(b.lock_until_us, ui::kit::TimeFormat::Date, deps_.zone)
                                      : QStringLiteral("—"))
        << new QStandardItem(QStringList{b.case_no, b.owner}.join(QStringLiteral(" · ")))
        << new QStandardItem(sizeText(b.size_bytes)) << new QStandardItem(b.node.isEmpty() ? QStringLiteral("—") : b.node);
    if (dueSoon(b, t)) row[ColDue]->setForeground(theme.color(u"evt"));
    for (QStandardItem* it : row) it->setEditable(false);
    if (b.id == keep) select = model_->rowCount();
    model_->appendRow(row);
  }
  total_->setText(QStringLiteral("잠금 %1건").arg(std::count_if(items_.begin(), items_.end(),
                                                                [](const BookmarkItem& b) { return b.locked; })));
  if (items_.isEmpty())
    state_->showEmpty(QStringLiteral("북마크가 없습니다"), QStringLiteral("재생 화면에서 B 로 북마크를 더합니다"));
  else
    state_->showReady();
  selectRow(select >= 0 ? select : 0);
  refreshDetail();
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

void EvidencePage::refreshDetail() {
  const BookmarkItem* b = current();
  detail_empty_->setVisible(!b);
  detail_->setVisible(b);
  if (!b) return;
  const qint64 t = now();
  d_title_->setText(b->name.isEmpty() ? QStringLiteral("(제목 없음)") : b->name);
  d_lock_->setText(bookmarkStatus(*b, t));
  d_range_->setText(ui::kit::formatTime(b->at_us, ui::kit::TimeFormat::DateTime, deps_.zone) + QStringLiteral(" ~ ") +
                    ui::kit::formatTime(b->end_us, ui::kit::TimeFormat::DateTime, deps_.zone));
  d_camera_->setText(cameraName(b->camera));
  d_due_->setText(b->locked ? ui::kit::formatTime(b->lock_until_us, ui::kit::TimeFormat::Date, deps_.zone) +
                                  (dueSoon(*b, t) ? QStringLiteral(" · ▲ 기한 임박") : QString())
                            : QStringLiteral("—"));
  d_case_->setText(b->case_no.isEmpty() ? QStringLiteral("—") : b->case_no);
  d_owner_->setText(b->owner.isEmpty() ? QStringLiteral("—") : b->owner);
  d_node_->setText(b->node.isEmpty() ? QStringLiteral("—") : b->node);
  request_box_->setVisible(!b->request.isEmpty());
  request_title_->setText(QStringLiteral("◆ 열람 요구 #%1").arg(b->request));
  memo_->setPlainText(b->memo);
  extend_btn_->setVisible(b->locked);
  lock_btn_->setVisible(!b->locked);
  unlock_row_->setVisible(b->locked);
  // 열린 열람 요구가 걸린 구간은 풀 수 없다(서버도 막지만 누르기 전에 이유를 보인다)
  const bool blocked = !b->request.isEmpty();
  unlock_btn_->setEnabled(!blocked);
  unlock_blocked_->setVisible(blocked);
  unlock_blocked_->setText(QStringLiteral("⊘ 열람 요구 #%1 이 걸려 있어 해제할 수 없습니다").arg(b->request));
}

void EvidencePage::lockCurrent() {
  const BookmarkItem* b = current();
  if (!b) return;
  post(QStringLiteral("%1/%2/lock").arg(kBookmarks, b->id), {{"lock_until_us", now() + kLockUs}},
       QStringLiteral("증거 잠금 — 보존기간이 지나도 지워지지 않습니다"));
}

void EvidencePage::extendCurrent() {
  const BookmarkItem* b = current();
  if (!b) return;
  post(QStringLiteral("%1/%2/lock").arg(kBookmarks, b->id), {{"lock_until_us", std::max(b->lock_until_us, now()) + kLockUs}},
       QStringLiteral("잠금 기한을 늘렸습니다"));
}

ui::kit::DangerConfirm* EvidencePage::askUnlock() {
  const BookmarkItem* b = current();
  if (!b || !b->locked || !b->request.isEmpty()) return nullptr;
  const QString id = b->id;
  auto* dlg = new ui::kit::DangerConfirm(
      QStringLiteral("잠금을 해제할까요?"),
      QStringLiteral("▲ 해제하면 보존기간에 따라 지워질 수 있습니다. 보존기간이 이미 지난 구간은 다음 정리 때 바로 삭제되고 그 "
                     "날짜의 키(DEK)도 파기됩니다. 되돌릴 수 없습니다."),
      b->name.isEmpty() ? b->id : b->name, QStringLiteral("해제"), this);
  dlg->setObjectName(QStringLiteral("S21-04"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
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
  intake_who_->clear();
  intake_what_->clear();
  intake_date_->setText(QDateTime::fromMSecsSinceEpoch(now() / 1000, deps_.zone).date().toString(QStringLiteral("yyyy-MM-dd")));
  intake_->show();
  intake_who_->setFocus();
}

void EvidencePage::submitIntake() {
  const QDate d = QDate::fromString(intake_date_->text(), QStringLiteral("yyyy-MM-dd"));
  if (!d.isValid()) return;
  const json body = {{"requester", ss(intake_who_->text().trimmed())},
                     {"received", ss(d.toString(Qt::ISODate))},
                     {"due", ss(d.addDays(kRequestDays).toString(Qt::ISODate))},
                     {"detail", ss(intake_what_->text().trimmed())}};
  intake_->hide();
  post(kRequests, body, QStringLiteral("열람 요구를 접수했습니다 — 기한 %1").arg(d.addDays(kRequestDays).toString(Qt::ISODate)));
}

void EvidencePage::post(const QString& path, const json& body, const QString& done_text) {
  if (!deps_.rest) return;
  QPointer<EvidencePage> self(this);
  deps_.rest->post(path, body, [self, path, done_text](net::ApiResult r) {
    if (!self) return;
    switch (ui::kit::classifyProbe(r)) {
      case Probe::Available:
        emit self->notice(done_text);
        return self->reload();
      case Probe::ServerPending:
        return emit self->notice(QStringLiteral("서버 준비 중 — POST %1").arg(path));
      case Probe::NoPermission:
        return emit self->notice(path.endsWith(QLatin1String("/unlock")) ? QStringLiteral("권한: storage.manage 필요")
                                                                          : QStringLiteral("권한: BOOKMARK 필요"));
      case Probe::Error:
        return emit self->notice(QStringLiteral("처리하지 못했습니다 — %1").arg(r.error.message));
    }
  });
}

qint64 EvidencePage::now() const { return deps_.now ? deps_.now() : QDateTime::currentMSecsSinceEpoch() * 1000; }

QString EvidencePage::cameraName(const QString& id) const {
  const QString n = names_.value(id);
  return n.isEmpty() ? id : n;
}

}  // namespace nvr::client::screens::event_search
