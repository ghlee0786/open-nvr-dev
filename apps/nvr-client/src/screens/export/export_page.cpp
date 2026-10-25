#include "screens/export/export_page.h"

#include <algorithm>
#include <utility>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDateTimeEdit>
#include <QDir>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QToolButton>
#include <QVBoxLayout>

#include "net/rest_client.h"
#include "screens/export/export_queue.h"
#include "screens/export/export_widgets.h"
#include "screens/export/requests_panel.h"
#include "ui/kit/buttons.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/form_row.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/kit/toolbar.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::exporting {

namespace m = ui::metrics;
using ui::kit::SectionHeader;

namespace {

constexpr int kSideWidth = 360;
constexpr qint64 kDefaultSpanUs = 5LL * 60 * 1'000'000;  // 의도에 구간이 없으면 최근 5분

QLabel* muted(const QString& text, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setProperty("muted", true);
  return l;
}

QWidget* section(const QString& title, const QString& help_title, const QString& help, QWidget* parent, QVBoxLayout** body) {
  auto* w = new QWidget(parent);
  auto* col = new QVBoxLayout(w);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(m::kSpaceSm);
  auto* head = new SectionHeader(title, SectionHeader::Level::Group, w);
  if (!help.isEmpty()) head->setHelp(help_title, help);
  col->addWidget(head);
  *body = col;
  return w;
}

}  // namespace

ExportPage::ExportPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S5"));
  if (deps_.folder.isEmpty()) deps_.folder = defaultFolder();
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);

  auto* bar = new ui::kit::Toolbar(this);
  bar->setObjectName(QStringLiteral("S5-head"));
  auto* title = new QLabel(QStringLiteral("영상 내보내기"), bar);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  bar->addWidget(title);
  auto* tabs = new QButtonGroup(this);
  tab_new_ = new QToolButton(bar);
  tab_new_->setObjectName(QStringLiteral("S5-tab-new"));
  tab_new_->setText(QStringLiteral("새 내보내기"));
  tab_req_ = new QToolButton(bar);
  tab_req_->setObjectName(QStringLiteral("S5-tab-requests"));
  tab_req_->setText(QStringLiteral("반출 요청"));
  for (QToolButton* b : {tab_new_, tab_req_}) {
    b->setCheckable(true);
    b->setFixedHeight(m::kControlSmall);
    tabs->addButton(b);
    bar->addWidget(b);
  }
  tab_new_->setChecked(true);
  connect(tab_new_, &QToolButton::clicked, this, [this] { showTab(Tab::New); });
  connect(tab_req_, &QToolButton::clicked, this, [this] { showTab(Tab::Requests); });
  bar->addStretch();
  bar->setHelp(QStringLiteral("S5 내보내기 · 반출 요청"),
               QStringLiteral("구간 · 카메라 · 형식을 고르고 사유를 넣어 서버에 내보내기 작업을 맡깁니다. 창을 닫아도 서버 작업은 "
                              "계속됩니다."),
               QStringLiteral("필요 권한: 카메라별 EXPORT · 결재는 export.approve. 권한이 모자란 카메라가 있으면 [반출 요청]으로 "
                              "바뀌어 결재 뒤에 만듭니다. 서버 보관 24시간. 받은 파일은 목록의 SHA-256 과 맞춰 봅니다. 서버: POST "
                              "%1/estimate · POST %1 · GET %1/{id} · GET %1/{id}/files/{n} · DELETE %1/{id} · POST "
                              "%1/{id}/approve · …/reject · …/close")
                   .arg(kExports));
  col->addWidget(bar);

  stack_ = new QStackedWidget;
  stack_->addWidget(buildNew());
  RequestsPanel::Deps rd;
  rd.rest = deps_.rest;
  rd.can = deps_.can;
  rd.me = deps_.me;
  rd.zone = deps_.zone;
  rd.now = deps_.now;
  rd.camera_name = [this](const QString& id) { return cameraName(id); };
  requests_ = new RequestsPanel(std::move(rd));
  connect(requests_, &RequestsPanel::notice, this, &ExportPage::notice);
  connect(requests_, &RequestsPanel::waitingCountChanged, this, [this](int n) {
    tab_req_->setText(n > 0 ? QStringLiteral("반출 요청 %1").arg(n) : QStringLiteral("반출 요청"));
  });
  stack_->addWidget(requests_);
  state_ = new ui::kit::ScreenState(stack_, this);
  state_->setObjectName(QStringLiteral("S5-state"));
  connect(state_, &ui::kit::ScreenState::retryRequested, this, &ExportPage::reload);
  col->addWidget(state_, 1);

  if (deps_.queue)
    connect(deps_.queue, &ExportQueue::tasksChanged, this, [this] {
      refresh();  // 동시 작업 수가 바뀌었다
    });

  ui::kit::setThemedStyle(this, QStringLiteral("#S5-side { background: {{pn}}; border-left: 1px solid {{ln}}; }"
                                               " QLabel[muted=\"true\"] { color: {{tx3}}; }"
                                               " QLabel[tone=\"warn\"] { color: {{evt}}; }"
                                               " QLabel[tone=\"ok\"] { color: {{okt}}; }"
                                               " QLabel[tone=\"bad\"] { color: {{rect}}; }"
                                               " #S5-03-nvb, #S5-03-mp4 { text-align: left; padding: %1px %2px; }")
                                    .arg(m::kSpaceMd)
                                    .arg(m::kSpaceLg));
  const qint64 t = now();
  setEditUs(from_, t - kDefaultSpanUs, deps_.zone);
  setEditUs(to_, t, deps_.zone);
  refresh();
}

QWidget* ExportPage::buildNew() {
  auto* w = new QWidget;
  auto* row = new QHBoxLayout(w);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(0);
  auto* scroll = new QScrollArea(w);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setWidget(buildForm());
  row->addWidget(scroll, 1);
  row->addWidget(buildSide());
  return w;
}

QWidget* ExportPage::buildForm() {
  auto* form = new QWidget;
  auto* col = new QVBoxLayout(form);
  col->setContentsMargins(m::kSpaceXl, m::kSpaceLg, m::kSpaceXl, m::kSpaceLg);
  col->setSpacing(m::kSpaceXl);

  // S5-01 구간
  QVBoxLayout* body = nullptr;
  col->addWidget(section(QStringLiteral("구간"), QStringLiteral("S5-01 구간"),
                         QStringLiteral("시작 · 끝을 넣거나 재생 타임라인에서 Shift+끌기로 고릅니다. 공백 자리에서 파일이 나뉩니다."),
                         form, &body));
  auto* times = new QHBoxLayout;
  times->setSpacing(m::kSpaceMd);
  from_ = timeEdit(QStringLiteral("S5-01-from"), form);
  to_ = timeEdit(QStringLiteral("S5-01-to"), form);
  times->addWidget(new ui::kit::FormRow(QStringLiteral("시작"), from_, form, true));
  times->addWidget(new ui::kit::FormRow(QStringLiteral("끝"), to_, form, true));
  duration_ = new QLabel(form);
  duration_->setObjectName(QStringLiteral("S5-01-dur"));
  times->addWidget(duration_, 0, Qt::AlignBottom);
  times->addStretch();
  body->addLayout(times);
  estimate_ = new EstimateView(deps_.rest, QStringLiteral("S5-01"), deps_.estimate_debounce_ms, form);
  estimate_->setObjectName(QStringLiteral("S5-01-preview"));
  connect(estimate_, &EstimateView::changed, this, &ExportPage::refresh);
  body->addWidget(estimate_);
  for (QDateTimeEdit* e : {from_, to_}) connect(e, &QDateTimeEdit::dateTimeChanged, this, &ExportPage::refresh);

  // S5-02 카메라
  col->addWidget(section(QStringLiteral("카메라"), QStringLiteral("S5-02 카메라"),
                         QStringLiteral("재생 중인 카메라 중에서 고릅니다. EXPORT 권한이 없는 카메라는 결재를 거쳐야 합니다."), form,
                         &body));
  cams_ = new QWidget(form);
  cams_->setObjectName(QStringLiteral("S5-02"));
  auto* flow = new QHBoxLayout(cams_);
  flow->setContentsMargins(0, 0, 0, 0);
  flow->setSpacing(m::kSpaceSm);
  flow->addStretch();
  body->addWidget(cams_);
  cams_empty_ = new QLabel(QStringLiteral("카메라를 하나 이상 고르세요"), form);
  cams_empty_->setObjectName(QStringLiteral("S5-02-empty"));
  cams_empty_->setProperty("tone", QStringLiteral("warn"));
  body->addWidget(cams_empty_);

  // S5-03 형식
  col->addWidget(section(QStringLiteral("형식"), QStringLiteral("S5-03 형식"),
                         QStringLiteral("원본은 작업마다 새 반출 키로 다시 암호화해 전용 재생기와 묶습니다(저장 키는 넣지 않음). MP4 "
                                        "는 서버가 복호화해 재인코딩 없이 묶습니다."),
                         form, &body));
  auto* fmts = new QHBoxLayout;
  fmts->setSpacing(m::kSpaceMd);
  fmt_nvb_ = choiceButton(QStringLiteral("S5-03-nvb"), QStringLiteral("암호화 원본 + 전용 재생기"),
                          QStringLiteral("원본 그대로 · 증거 제출용"), form);
  fmt_mp4_ = choiceButton(QStringLiteral("S5-03-mp4"), QStringLiteral("표준 MP4"), QStringLiteral("복호화 · 어느 재생기나"), form);
  auto* fmt_group = new QButtonGroup(this);
  fmt_group->addButton(fmt_nvb_);
  fmt_group->addButton(fmt_mp4_);
  fmt_mp4_->setChecked(true);
  connect(fmt_group, &QButtonGroup::buttonClicked, this, &ExportPage::refresh);
  fmts->addWidget(fmt_nvb_);
  fmts->addWidget(fmt_mp4_);
  body->addLayout(fmts);

  // S5-04 비밀번호 · 가림 · 워터마크
  password_ = new QLineEdit(form);
  password_->setObjectName(QStringLiteral("S5-04-password"));
  password_->setEchoMode(QLineEdit::Password);
  connect(password_, &QLineEdit::textChanged, this, &ExportPage::refresh);
  password_row_ = new ui::kit::FormRow(QStringLiteral("내보내기 비밀번호"), password_, form, true);
  password_row_->setHelpText(QStringLiteral("받는 쪽에 따로 전달 · 9자 이상"));
  body->addWidget(password_row_);
  pixel_box_ = new QWidget(form);
  auto* px = new QHBoxLayout(pixel_box_);
  px->setContentsMargins(0, 0, 0, 0);
  px->setSpacing(m::kSpaceMd);
  mask_ = new QComboBox(pixel_box_);
  mask_->setObjectName(QStringLiteral("S5-04-mask"));
  mask_->addItem(QStringLiteral("가림 없음"));
  mask_->addItem(QStringLiteral("지정 영역 가림"));
  mask_->addItem(QStringLiteral("얼굴 · 번호판 자동 — 2단계 기능"));
  // 자동 가림은 2단계 — 숨기지 않고 비활성
  if (auto* model = qobject_cast<QStandardItemModel*>(mask_->model())) model->item(2)->setEnabled(false);
  connect(mask_, &QComboBox::currentIndexChanged, this, &ExportPage::refresh);
  px->addWidget(new ui::kit::FormRow(QStringLiteral("가림"), mask_, pixel_box_));
  watermark_ = new QCheckBox(QStringLiteral("화면에 워터마크 입히기"), pixel_box_);
  watermark_->setObjectName(QStringLiteral("S5-04-watermark"));
  watermark_->setToolTip(QStringLiteral("끄면 반출자 · 반출 시각을 자막 트랙에만 넣습니다(재인코딩 없음)"));
  connect(watermark_, &QCheckBox::toggled, this, &ExportPage::refresh);
  px->addWidget(watermark_, 0, Qt::AlignBottom);
  px->addStretch();
  body->addWidget(pixel_box_);
  processing_ = new QLabel(form);
  processing_->setObjectName(QStringLiteral("S5-04-path"));
  body->addWidget(processing_);

  // S5-05 반출 종류 · 사유
  col->addWidget(section(QStringLiteral("반출 종류 · 사유"), QStringLiteral("S5-05 반출 종류 · 사유"),
                         QStringLiteral("사유는 반출 대장에 남습니다(필수). 열람 요구는 접수 번호로 S21 요구 건과 이어집니다."), form,
                         &body));
  auto* kind_row = new QHBoxLayout;
  kind_ = new QComboBox(form);
  kind_->setObjectName(QStringLiteral("S5-05-kind"));
  for (Kind k : {Kind::Investigation, Kind::General, Kind::SubjectRequest}) kind_->addItem(kindLabel(k), static_cast<int>(k));
  kind_->setCurrentIndex(1);
  connect(kind_, &QComboBox::currentIndexChanged, this, &ExportPage::refresh);
  kind_row->addWidget(new ui::kit::FormRow(QStringLiteral("반출 종류"), kind_, form));
  reason_ = new QLineEdit(form);
  reason_->setObjectName(QStringLiteral("S5-05-reason"));
  reason_->setPlaceholderText(QStringLiteral("예: 10-23 정문 접촉 사고 · 경찰서 제출"));
  connect(reason_, &QLineEdit::textChanged, this, &ExportPage::refresh);
  kind_row->addWidget(new ui::kit::FormRow(QStringLiteral("반출 사유"), reason_, form, true), 1);
  body->addLayout(kind_row);
  col->addStretch();
  return form;
}

QWidget* ExportPage::buildSide() {
  auto* side = new QWidget;
  side->setObjectName(QStringLiteral("S5-side"));
  side->setAttribute(Qt::WA_StyledBackground);
  side->setFixedWidth(kSideWidth);
  auto* col = new QVBoxLayout(side);
  col->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  col->setSpacing(m::kSpaceMd);

  // S5-06 요약
  auto* head = new SectionHeader(QStringLiteral("요약"), SectionHeader::Level::Group, side);
  head->setObjectName(QStringLiteral("S5-06"));
  head->setHelp(QStringLiteral("S5-06 요약"), QStringLiteral("서버 미리보기로 계산한 예상 값입니다. 결재가 필요하면 결재자 승인 뒤 만듭니다."));
  col->addWidget(head);
  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(m::kSpaceMd);
  grid->setVerticalSpacing(m::kSpaceXs);
  int row = 0;
  auto field = [&](const QString& name, const QString& id) {
    auto* v = new QLabel(side);
    v->setObjectName(id);
    v->setWordWrap(true);
    grid->addWidget(muted(name, side), row, 0, Qt::AlignTop);
    grid->addWidget(v, row++, 1);
    return v;
  };
  sum_cams_ = field(QStringLiteral("카메라"), QStringLiteral("S5-06-cams"));
  sum_segs_ = field(QStringLiteral("파일"), QStringLiteral("S5-06-files"));
  sum_size_ = field(QStringLiteral("예상 크기"), QStringLiteral("S5-06-size"));
  sum_path_ = field(QStringLiteral("처리"), QStringLiteral("S5-06-path"));
  sum_integrity_ = field(QStringLiteral("무결성"), QStringLiteral("S5-06-integrity"));
  sum_folder_ = field(QStringLiteral("저장 위치"), QStringLiteral("S5-06-folder"));
  sum_approval_ = field(QStringLiteral("결재"), QStringLiteral("S5-06-approval"));
  grid->setColumnStretch(1, 1);
  col->addLayout(grid);

  // S5-07 진행 · 최근 작업
  auto* phead = new SectionHeader(QStringLiteral("진행"), SectionHeader::Level::Group, side);
  phead->setObjectName(QStringLiteral("S5-07"));
  phead->setHelp(QStringLiteral("S5-07 진행 · 최근 작업"),
                 QStringLiteral("서버 작업이라 창을 닫아도 계속됩니다. 실패하면 원인과 [다시 시도]가 보입니다. 서버 보관 24시간."));
  col->addWidget(phead);
  steps_ = new QLabel(side);
  steps_->setObjectName(QStringLiteral("S5-07-steps"));
  steps_->setWordWrap(true);
  col->addWidget(steps_);
  task_box_ = new QWidget(side);
  auto* tb = new QVBoxLayout(task_box_);
  tb->setContentsMargins(0, 0, 0, 0);
  col->addWidget(task_box_);
  auto* rhead = new SectionHeader(QStringLiteral("최근 작업"), SectionHeader::Level::Group, side);
  col->addWidget(rhead);
  recent_ = muted(QStringLiteral("—"), side);
  recent_->setObjectName(QStringLiteral("S5-07-recent"));
  recent_->setWordWrap(true);
  col->addWidget(recent_);
  col->addStretch();

  problem_ = new QLabel(side);
  problem_->setObjectName(QStringLiteral("S5-problem"));
  problem_->setProperty("tone", QStringLiteral("warn"));
  problem_->setWordWrap(true);
  col->addWidget(problem_);
  auto* btns = new QHBoxLayout;
  btns->addStretch();
  QPushButton* close = ui::kit::secondaryButton(QStringLiteral("닫기"), side);
  close->setObjectName(QStringLiteral("S5-close"));
  connect(close, &QPushButton::clicked, this, [this] { window()->close(); });
  submit_ = ui::kit::primaryButton(QStringLiteral("내보내기"), side);
  submit_->setObjectName(QStringLiteral("S5-submit"));
  connect(submit_, &QPushButton::clicked, this, &ExportPage::submit);
  btns->addWidget(close);
  btns->addWidget(submit_);
  col->addLayout(btns);
  return side;
}

void ExportPage::open(const OpenArgs& args) {
  offered_ = args.cameras;
  picked_ = args.cameras;
  request_no_ = args.request;
  if (args.from_us > 0 && args.to_us > args.from_us) {
    setEditUs(from_, args.from_us, deps_.zone);
    setEditUs(to_, args.to_us, deps_.zone);
  }
  if (!args.reason.isEmpty()) reason_->setText(args.reason);
  if (!request_no_.isEmpty()) {
    kind_->setCurrentIndex(kind_->findData(static_cast<int>(Kind::SubjectRequest)));
    // 열람 요구는 제3자를 가린 MP4 로 낸다(S21-05)
    fmt_mp4_->setChecked(true);
    mask_->setCurrentIndex(1);
  }
  showTab(Tab::New);
  rebuildCameras();
  reload();
}

void ExportPage::showTab(Tab tab) {
  stack_->setCurrentIndex(tab == Tab::New ? 0 : 1);
  (tab == Tab::New ? tab_new_ : tab_req_)->setChecked(true);
  if (tab == Tab::Requests) requests_->reload();
}

ExportPage::Tab ExportPage::tab() const { return stack_->currentIndex() == 0 ? Tab::New : Tab::Requests; }

void ExportPage::reload() {
  if (!deps_.rest) return;
  state_->showLoading();
  const quint64 gen = ++gen_;
  QPointer<ExportPage> self(this);
  deps_.rest->get(kExports + QStringLiteral("?mine=1&limit=20"), [self, gen](net::ApiResult r) {
    if (!self || gen != self->gen_) return;
    if (!ui::kit::applyProbe(self->state_, ui::kit::classifyProbe(r), r,
                             {QStringLiteral("GET %1").arg(kExports), QStringLiteral("POST %1/estimate").arg(kExports),
                              QStringLiteral("POST %1").arg(kExports), QStringLiteral("GET %1/{id}").arg(kExports),
                              QStringLiteral("GET %1/{id}/files/{n}").arg(kExports)},
                             QStringLiteral("EXPORT")))
      return;
    self->state_->showReady();
    QStringList lines;
    for (const ExportJob& j : jobsFromJson(r.body))
      lines << QStringLiteral("%1  %2 · %3").arg(stateLabel(j.state, j.progress), j.id, rangeLabel(j.from_us, j.to_us, self->deps_.zone));
    self->recent_->setText(lines.isEmpty() ? QStringLiteral("최근 작업이 없습니다") : lines.mid(0, 8).join(QLatin1Char('\n')));
    self->loadCameras();
    self->requests_->reload();
  });
}

void ExportPage::loadCameras() {
  QPointer<ExportPage> self(this);
  deps_.rest->get(QStringLiteral("/api/v1/cameras"), [self](net::ApiResult r) {
    if (!self) return;
    if (r.ok) self->cameras_ = camerasFromJson(r.body);
    // 못 불러와도 의도로 받은 id 로 고를 수 있게 둔다(이름 대신 id)
    self->rebuildCameras();
  });
}

void ExportPage::rebuildCameras() {
  auto* flow = static_cast<QHBoxLayout*>(cams_->layout());
  while (flow->count() > 1) {
    QLayoutItem* it = flow->takeAt(0);
    delete it->widget();
    delete it;
  }
  const QStringList ids = shownIds();
  picked_.erase(std::remove_if(picked_.begin(), picked_.end(), [&](const QString& id) { return !ids.contains(id); }), picked_.end());
  int i = 0;
  for (const QString& id : ids) {
    auto* b = new QToolButton(cams_);
    b->setObjectName(QStringLiteral("S5-02-cam-%1").arg(id));
    b->setCheckable(true);
    b->setChecked(picked_.contains(id));
    bool can = true;
    for (const CameraInfo& c : cameras_)
      if (c.id == id) can = c.can_export;
    b->setText((can ? QString() : QStringLiteral("⊘ ")) + cameraName(id));
    if (!can) b->setToolTip(QStringLiteral("이 카메라는 EXPORT 권한이 없습니다 — 고르면 반출 요청(결재)으로 바뀝니다"));
    b->setFixedHeight(m::kControl);
    connect(b, &QToolButton::toggled, this, [this, id](bool on) {
      picked_.removeAll(id);
      if (on) picked_ << id;
      refresh();
    });
    flow->insertWidget(i++, b);
  }
  refresh();
}

QStringList ExportPage::shownIds() const {
  if (!offered_.isEmpty()) return offered_;
  QStringList all;
  for (const CameraInfo& c : cameras_) all << c.id;
  return all;
}

ExportRequest ExportPage::draft() const {
  ExportRequest r;
  r.origin = QStringLiteral("playback");
  // 고른 순서가 아니라 보이는 순서로 보낸다(같은 조건이면 같은 본문)
  for (const QString& id : shownIds())
    if (picked_.contains(id)) r.cameras << id;
  r.from_us = editUs(from_, deps_.zone);
  r.to_us = editUs(to_, deps_.zone);
  r.format = fmt_nvb_->isChecked() ? Format::NvbPlayer : Format::Mp4;
  r.mask = r.format == Format::Mp4 && mask_->currentIndex() == 1;
  r.watermark = watermark_->isChecked() ? Watermark::BurnIn : Watermark::Subtitle;
  r.kind = static_cast<Kind>(kind_->currentData().toInt());
  r.reason = reason_->text();
  r.password = r.format == Format::NvbPlayer ? password_->text() : QString();
  r.subject = request_no_;
  return r;
}

bool ExportPage::needsApproval() const {
  const ExportRequest r = draft();
  for (const CameraInfo& c : cameras_)
    if (r.cameras.contains(c.id) && !c.can_export) return true;
  return false;
}

QString ExportPage::problem() const {
  const QString p = validate(draft());
  if (!p.isEmpty()) return p;
  if (deps_.queue && deps_.queue->activeCount() >= kMaxActivePerUser)
    return QStringLiteral("동시 작업은 사용자당 %1개까지입니다 — 앞 작업이 끝나면 시작합니다").arg(kMaxActivePerUser);
  if (state_ && state_->state() != ui::kit::ScreenState::State::Ready) return QStringLiteral("서버 확인 전입니다");
  return {};
}

void ExportPage::refresh() {
  if (!submit_) return;  // 만드는 중
  const ExportRequest r = draft();
  const bool mp4 = r.format == Format::Mp4;
  const qint64 span = r.to_us - r.from_us;
  duration_->setText(span > 0 ? durationLabel(span) : QStringLiteral("—"));
  QMap<QString, QString> names;
  for (const QString& id : r.cameras) names[id] = cameraName(id);
  estimate_->setQuery(r.cameras, names, r.from_us, r.to_us, r.stream);
  cams_empty_->setVisible(r.cameras.isEmpty());

  password_row_->setVisible(!mp4);
  pixel_box_->setEnabled(mp4);
  pixel_box_->setToolTip(mp4 ? QString() : QStringLiteral("원본 형식에는 가림 · 워터마크를 넣을 수 없습니다"));
  processing_->setText(mp4 ? processingLabel(r) : QStringLiteral("원본 형식 — 가림 · 워터마크 없음"));
  processing_->setProperty("tone", needsReencode(r) ? QStringLiteral("warn") : mp4 ? QStringLiteral("ok") : QString());
  ui::kit::repolish(processing_);

  const Estimate& e = estimate_->estimate();
  const bool ready = estimate_->status() == EstimateView::Status::Ready;
  sum_cams_->setText(QStringLiteral("%1대").arg(r.cameras.size()));
  sum_segs_->setText(ready ? QStringLiteral("%1개 · 공백 %2").arg(e.files()).arg(e.gapCount()) : QStringLiteral("—"));
  sum_size_->setText(ready ? sizeLabel(e.bytes()) : estimate_->status() == EstimateView::Status::Busy ? QStringLiteral("계산 중…")
                                                                                                        : QStringLiteral("예상 불가"));
  sum_path_->setText(processingLabel(r));
  sum_integrity_->setText(r.format == Format::NvbPlayer ? QStringLiteral("SHA-256 목록 + 패키지 서명") : QStringLiteral("SHA-256 목록"));
  sum_folder_->setText(QDir::toNativeSeparators(taskFolder(r)));
  const bool approval = needsApproval();
  sum_approval_->setText(approval ? QStringLiteral("필요 — EXPORT 권한 없는 카메라 포함 · 결재자 승인 뒤 만듭니다")
                                  : QStringLiteral("불필요"));
  sum_approval_->setProperty("tone", approval ? QStringLiteral("warn") : QString());
  ui::kit::repolish(sum_approval_);

  const QString p = problem();
  problem_->setText(p);
  problem_->setVisible(!p.isEmpty());
  submit_->setEnabled(p.isEmpty());
  submit_->setText(approval ? QStringLiteral("반출 요청") : QStringLiteral("내보내기"));
  submit_->setToolTip(approval ? QStringLiteral("결재자가 승인하면 서버가 만들고 자동으로 받습니다") : QString());
  refreshTask();
}

void ExportPage::refreshTask() {
  const bool approval = task_ ? (task_approval_ || task_->approval()) : needsApproval();
  const QStringList names = stepNames(approval);
  const int cur = task_ ? currentStep(task_->job(), approval, task_->phase() == ExportTask::Phase::Done) : -1;
  QStringList parts;
  for (int i = 0; i < names.size(); ++i)
    parts << (i < cur ? QStringLiteral("✓ ") : i == cur ? QStringLiteral("● ") : QString()) + names[i];
  steps_->setText(parts.join(QStringLiteral(" › ")));
}

void ExportPage::submit() {
  if (!problem().isEmpty() || !deps_.queue) return;
  const ExportRequest r = draft();
  task_approval_ = needsApproval();
  task_ = deps_.queue->add(r, taskFolder(r));
  delete task_row_;
  task_row_ = new TaskRow(task_, QStringLiteral("S5-07-job"), deps_.zone, task_box_);
  connect(task_row_, &TaskRow::ledgerRequested, this, [this] { showTab(Tab::Requests); });
  task_box_->layout()->addWidget(task_row_);
  connect(task_.data(), &ExportTask::changed, this, &ExportPage::refreshTask);
  emit notice(task_approval_ ? QStringLiteral("반출 요청을 보냈습니다 — 결재 뒤 자동으로 준비합니다")
                             : QStringLiteral("내보내기를 시작했습니다 — 창을 닫아도 서버 작업은 계속됩니다"));
  refresh();
}

QString ExportPage::taskFolder(const ExportRequest& r) const {
  const QDateTime a = QDateTime::fromMSecsSinceEpoch(r.from_us / 1000, deps_.zone);
  const QDateTime b = QDateTime::fromMSecsSinceEpoch(r.to_us / 1000, deps_.zone);
  QString cam = r.cameras.isEmpty() ? QStringLiteral("export") : cameraName(r.cameras.first());
  // 폴더 이름에 쓸 수 없는 글자는 뺀다
  cam.remove(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>| ]")));
  return QDir(deps_.folder)
      .filePath(QStringLiteral("%1_%2_%3-%4")
                    .arg(a.toString(QStringLiteral("yyyyMMdd")), cam, a.toString(QStringLiteral("HHmm")), b.toString(QStringLiteral("HHmm"))));
}

QString ExportPage::cameraName(const QString& id) const {
  for (const CameraInfo& c : cameras_)
    if (c.id == id) return c.name;
  return id;
}

qint64 ExportPage::now() const { return deps_.now ? deps_.now() : QDateTime::currentMSecsSinceEpoch() * 1000; }

}  // namespace nvr::client::screens::exporting
