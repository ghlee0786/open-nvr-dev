#include "screens/export/download_page.h"

#include <algorithm>
#include <utility>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDateTimeEdit>
#include <QDir>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "screens/export/export_queue.h"
#include "screens/export/export_widgets.h"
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
using nlohmann::json;
using ui::kit::SectionHeader;

namespace {

constexpr int kCamerasWidth = 260;
constexpr int kQueueWidth = 380;
constexpr qint64 kHourUs = 3600LL * 1'000'000;
constexpr qint64 kGB = 1024LL * 1024 * 1024;
const QString kCameras = QStringLiteral("/api/v1/cameras");
const QString kRegions = QStringLiteral("/api/v1/regions");

QLabel* muted(const QString& text, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setProperty("muted", true);
  return l;
}

QVBoxLayout* group(const QString& title, const QString& help_title, const QString& help, QVBoxLayout* into, QWidget* parent) {
  auto* head = new SectionHeader(title, SectionHeader::Level::Group, parent);
  if (!help.isEmpty()) head->setHelp(help_title, help);
  into->addWidget(head);
  auto* body = new QVBoxLayout;
  body->setSpacing(m::kSpaceSm);
  into->addLayout(body);
  return body;
}

}  // namespace

DownloadPage::DownloadPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S23"));
  if (deps_.folder.isEmpty()) deps_.folder = defaultFolder();
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);

  // 노드 전환 알림(자동 재로그인 뒤 — 받는 중이던 작업은 확인을 기다린다)
  banner_ = new QWidget(this);
  banner_->setObjectName(QStringLiteral("S23-banner"));
  banner_->setAttribute(Qt::WA_StyledBackground);
  auto* brow = new QHBoxLayout(banner_);
  brow->setContentsMargins(m::kSpaceLg, m::kSpaceXs, m::kSpaceLg, m::kSpaceXs);
  banner_text_ = new QLabel(banner_);
  banner_text_->setObjectName(QStringLiteral("S23-banner-text"));
  brow->addWidget(banner_text_, 1);
  QPushButton* bclose = ui::kit::ghostButton(QStringLiteral("닫기"), banner_);
  bclose->setObjectName(QStringLiteral("S23-banner-close"));
  connect(bclose, &QPushButton::clicked, this, [this] {
    if (deps_.queue) deps_.queue->clearSwitchNotice();
  });
  brow->addWidget(bclose);
  banner_->hide();
  col->addWidget(banner_);

  auto* bar = new ui::kit::Toolbar(this);
  bar->setObjectName(QStringLiteral("S23-head"));
  auto* title = new QLabel(QStringLiteral("녹화 다운로드"), bar);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  bar->addWidget(title);
  bar->addStretch();
  QPushButton* requests = ui::kit::ghostButton(QStringLiteral("반출 요청"), bar);
  requests->setObjectName(QStringLiteral("S23-requests"));
  connect(requests, &QPushButton::clicked, this, [this] { emit intentRequested(QStringLiteral("export.requests"), {}); });
  bar->addWidget(requests);
  bar->setHelp(QStringLiteral("S23 녹화 다운로드"),
               QStringLiteral("날짜 · 시각을 정해 여러 카메라의 녹화를 내려받습니다. 서버가 파일을 만드는 대로 받고, 받은 파일은 "
                              "SHA-256 으로 확인합니다."),
               QStringLiteral("필요 권한: 카메라별 EXPORT(없으면 ⊘). 한 작업 최대 7일 · 동시 작업 사용자당 2개 · 서버 보관 24시간. "
                              "끊기면 Range 로 이어받습니다. 노드가 바뀌면 받은 파일은 그대로 두고 확인 뒤 남은 것을 받습니다. "
                              "서버: POST %1/estimate · POST %1 {origin:\"download\"} · GET %1/{id} · GET %1/{id}/files/{n}")
                   .arg(kExports));
  col->addWidget(bar);

  auto* body = new QWidget;
  auto* row = new QHBoxLayout(body);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(0);
  row->addWidget(buildCameras());
  auto* scroll = new QScrollArea(body);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setWidget(buildForm());
  row->addWidget(scroll, 1);
  row->addWidget(buildQueue());
  state_ = new ui::kit::ScreenState(body, this);
  state_->setObjectName(QStringLiteral("S23-state"));
  connect(state_, &ui::kit::ScreenState::retryRequested, this, &DownloadPage::reload);
  col->addWidget(state_, 1);

  if (deps_.queue) {
    connect(deps_.queue, &ExportQueue::tasksChanged, this, [this] {
      rebuildQueue();
      refresh();
    });
    connect(deps_.queue, &ExportQueue::taskChanged, this, &DownloadPage::refresh);
    connect(deps_.queue, &ExportQueue::switchNoticeChanged, this, &DownloadPage::refreshBanner);
  }

  ui::kit::setThemedStyle(this, QStringLiteral("#S23-01-panel { background: {{pn}}; border-right: 1px solid {{ln}}; }"
                                               " #S23-08 { background: {{pn}}; border-left: 1px solid {{ln}}; }"
                                               " #S23-banner { background: {{acb}}; border-bottom: 1px solid {{ln}}; }"
                                               " #S23-banner-text { color: {{act}}; }"
                                               " QLabel[muted=\"true\"] { color: {{tx3}}; }"
                                               " QLabel[tone=\"warn\"] { color: {{evt}}; }"
                                               " QLabel[tone=\"ok\"] { color: {{okt}}; }"
                                               " #S23-04-mp4, #S23-04-nvb { text-align: left; padding: %1px %2px; }")
                                    .arg(m::kSpaceMd)
                                    .arg(m::kSpaceLg));
  applyQuick(Quick::LastHour);
  rebuildQueue();
  refreshBanner();
}

QWidget* DownloadPage::buildCameras() {
  auto* panel = new QWidget;
  panel->setObjectName(QStringLiteral("S23-01-panel"));
  panel->setAttribute(Qt::WA_StyledBackground);
  panel->setFixedWidth(kCamerasWidth);
  auto* col = new QVBoxLayout(panel);
  col->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  col->setSpacing(m::kSpaceSm);
  auto* head = new SectionHeader(QStringLiteral("카메라"), SectionHeader::Level::Group, panel);
  head->setHelp(QStringLiteral("S23-01 카메라"),
                QStringLiteral("지역 단위로 고를 수 있습니다. 내보내기 권한이 없는 카메라는 ⊘ 로 보이고 고를 수 없습니다."));
  cam_count_ = muted(QStringLiteral("0대"), panel);
  cam_count_->setObjectName(QStringLiteral("S23-01-count"));
  head->addWidget(cam_count_);
  col->addWidget(head);
  search_ = new QLineEdit(panel);
  search_->setObjectName(QStringLiteral("S23-01-search"));
  search_->setPlaceholderText(QStringLiteral("검색 — 이름"));
  search_->setAccessibleName(QStringLiteral("카메라 검색"));
  connect(search_, &QLineEdit::textChanged, this, &DownloadPage::filterTree);
  col->addWidget(search_);
  tree_ = new QTreeWidget;
  tree_->setObjectName(QStringLiteral("S23-01"));
  tree_->setHeaderHidden(true);
  tree_->setUniformRowHeights(true);
  connect(tree_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* changed) {
    if (building_) return;
    // 지역을 체크하면 Qt 가 자식 모두에 내려보낸다 — 권한 없는(비활성) 카메라는 다시 끈다
    building_ = true;
    if (changed && changed->childCount())
      for (int k = 0; k < changed->childCount(); ++k)
        if (!(changed->child(k)->flags() & Qt::ItemIsEnabled)) changed->child(k)->setCheckState(0, Qt::Unchecked);
    building_ = false;
    refresh();
  });
  cam_state_ = new ui::kit::ScreenState(tree_, panel);
  cam_state_->setObjectName(QStringLiteral("S23-01-state"));
  connect(cam_state_, &ui::kit::ScreenState::retryRequested, this, &DownloadPage::loadCameras);
  col->addWidget(cam_state_, 1);
  return panel;
}

QWidget* DownloadPage::buildForm() {
  auto* form = new QWidget;
  auto* col = new QVBoxLayout(form);
  col->setContentsMargins(m::kSpaceXl, m::kSpaceLg, m::kSpaceXl, m::kSpaceLg);
  col->setSpacing(m::kSpaceLg);

  // S23-02 날짜 · 시각
  QVBoxLayout* b = group(QStringLiteral("날짜 · 시각"), QStringLiteral("S23-02 날짜 · 시각"),
                         QStringLiteral("자정을 넘기거나 여러 날을 고를 수 있습니다. 한 작업은 최대 7일입니다."), col, form);
  auto* quick = new QHBoxLayout;
  quick->setSpacing(m::kSpaceSm);
  auto* qgroup = new QButtonGroup(this);
  const std::pair<Quick, QString> qs_[] = {{Quick::LastHour, QStringLiteral("최근 1시간")},
                                           {Quick::Today, QStringLiteral("오늘")},
                                           {Quick::Yesterday, QStringLiteral("어제")},
                                           {Quick::Custom, QStringLiteral("직접")}};
  const char* ids[] = {"hour", "today", "yday", "custom"};
  for (int i = 0; i < 4; ++i) {
    auto* q = new QToolButton(form);
    q->setObjectName(QStringLiteral("S23-02-%1").arg(QLatin1String(ids[i])));
    q->setText(qs_[i].second);
    q->setCheckable(true);
    q->setFixedHeight(m::kControlSmall);
    qgroup->addButton(q, i);
    quick->addWidget(q);
    quick_[i] = q;
  }
  connect(qgroup, &QButtonGroup::idClicked, this, [this](int id) { applyQuick(static_cast<Quick>(id)); });
  quick->addStretch();
  b->addLayout(quick);
  auto* times = new QHBoxLayout;
  times->setSpacing(m::kSpaceMd);
  from_ = timeEdit(QStringLiteral("S23-02-from"), form);
  to_ = timeEdit(QStringLiteral("S23-02-to"), form);
  times->addWidget(new ui::kit::FormRow(QStringLiteral("시작"), from_, form, true));
  times->addWidget(new ui::kit::FormRow(QStringLiteral("끝"), to_, form, true));
  duration_ = new QLabel(form);
  duration_->setObjectName(QStringLiteral("S23-02-dur"));
  times->addWidget(duration_, 0, Qt::AlignBottom);
  times->addStretch();
  b->addLayout(times);
  for (QDateTimeEdit* e : {from_, to_})
    connect(e, &QDateTimeEdit::dateTimeChanged, this, [this] {
      if (building_) return;
      quick_[static_cast<int>(Quick::Custom)]->setChecked(true);
      refresh();
    });

  // S23-03 녹화 구간
  b = group(QStringLiteral("녹화 구간"), QStringLiteral("S23-03 녹화 구간"),
            QStringLiteral("카메라별로 녹화 · 공백 · 권한 밖을 미리 봅니다. 공백에서는 파일이 나뉩니다."), col, form);
  estimate_ = new EstimateView(deps_.rest, QStringLiteral("S23-03"), deps_.estimate_debounce_ms, form);
  connect(estimate_, &EstimateView::changed, this, &DownloadPage::refresh);
  b->addWidget(estimate_);

  // S23-04 형식 · 화질
  b = group(QStringLiteral("형식 · 화질"), QStringLiteral("S23-04 형식 · 화질"),
            QStringLiteral("MP4 는 서버가 복호화해 재인코딩 없이 묶습니다. 원본은 내보내기 비밀번호로 감싼 전용 재생기 묶음입니다."),
            col, form);
  auto* fmts = new QHBoxLayout;
  fmt_mp4_ = choiceButton(QStringLiteral("S23-04-mp4"), QStringLiteral("표준 MP4"),
                          QStringLiteral("복호화 · 어느 재생기나 · 사유 필수"), form);
  fmt_nvb_ = choiceButton(QStringLiteral("S23-04-nvb"), QStringLiteral("암호화 원본 + 전용 재생기"),
                          QStringLiteral("원본 그대로 · 증거 제출용"), form);
  auto* fgroup = new QButtonGroup(this);
  fgroup->addButton(fmt_mp4_);
  fgroup->addButton(fmt_nvb_);
  fmt_mp4_->setChecked(true);
  connect(fgroup, &QButtonGroup::buttonClicked, this, &DownloadPage::refresh);
  fmts->addWidget(fmt_mp4_);
  fmts->addWidget(fmt_nvb_);
  b->addLayout(fmts);
  auto* fmt_row = new QHBoxLayout;
  password_ = new QLineEdit(form);
  password_->setObjectName(QStringLiteral("S23-04-password"));
  password_->setEchoMode(QLineEdit::Password);
  connect(password_, &QLineEdit::textChanged, this, &DownloadPage::refresh);
  password_row_ = new ui::kit::FormRow(QStringLiteral("내보내기 비밀번호"), password_, form, true);
  password_row_->setHelpText(QStringLiteral("받는 쪽에 따로 전달 · 9자 이상"));
  fmt_row->addWidget(password_row_, 1);
  stream_ = new QComboBox(form);
  stream_->setObjectName(QStringLiteral("S23-04-stream"));
  stream_->addItem(QStringLiteral("메인 — 원본 화질"), QStringLiteral("main"));
  stream_->addItem(QStringLiteral("서브 — 이중 스트림 카메라만"), QStringLiteral("sub"));
  connect(stream_, &QComboBox::currentIndexChanged, this, &DownloadPage::refresh);
  fmt_row->addWidget(new ui::kit::FormRow(QStringLiteral("화질"), stream_, form), 1);
  b->addLayout(fmt_row);

  // S23-05 파일 나누기
  b = group(QStringLiteral("파일 나누기"), QStringLiteral("S23-05 파일 나누기"),
            QStringLiteral("길이 · 크기 단위로 파일을 나눕니다. 공백에서 끊으면 파일마다 이어진 녹화만 담깁니다."), col, form);
  auto* split = new QHBoxLayout;
  unit_ = new QComboBox(form);
  unit_->setObjectName(QStringLiteral("S23-05-unit"));
  unit_->addItem(QStringLiteral("60분"), 60);
  unit_->addItem(QStringLiteral("30분"), 30);
  unit_->addItem(QStringLiteral("나누지 않음"), 0);
  max_ = new QComboBox(form);
  max_->setObjectName(QStringLiteral("S23-05-max"));
  max_->addItem(QStringLiteral("최대 4 GB"), 4 * kGB);
  max_->addItem(QStringLiteral("최대 2 GB"), 2 * kGB);
  max_->addItem(QStringLiteral("크기 제한 없음"), 0LL);
  gap_ = new QCheckBox(QStringLiteral("공백에서 끊기"), form);
  gap_->setObjectName(QStringLiteral("S23-05-gap"));
  gap_->setChecked(true);
  split->addWidget(new ui::kit::FormRow(QStringLiteral("단위"), unit_, form));
  split->addWidget(new ui::kit::FormRow(QStringLiteral("크기"), max_, form));
  split->addWidget(gap_, 0, Qt::AlignBottom);
  split->addStretch();
  b->addLayout(split);
  name_preview_ = muted(QString(), form);
  name_preview_->setObjectName(QStringLiteral("S23-05-name"));
  b->addWidget(name_preview_);
  for (QComboBox* c : {unit_, max_}) connect(c, &QComboBox::currentIndexChanged, this, &DownloadPage::refresh);
  connect(gap_, &QCheckBox::toggled, this, &DownloadPage::refresh);

  // S23-06 옵션
  b = group(QStringLiteral("옵션"), QStringLiteral("S23-06 옵션"),
            QStringLiteral("시각 자막은 별도 트랙이라 재인코딩이 없습니다. 워터마크 · 가림을 켜면 재인코딩 작업이 됩니다."), col, form);
  auto* opts = new QHBoxLayout;
  subs_ = new QCheckBox(QStringLiteral("시각 자막"), form);
  subs_->setObjectName(QStringLiteral("S23-06-subs"));
  subs_->setChecked(true);
  wm_ = new QCheckBox(QStringLiteral("워터마크"), form);
  wm_->setObjectName(QStringLiteral("S23-06-wm"));
  mask_ = new QCheckBox(QStringLiteral("가림(S22 마스크)"), form);
  mask_->setObjectName(QStringLiteral("S23-06-mask"));
  for (QCheckBox* c : {subs_, wm_, mask_}) {
    opts->addWidget(c);
    connect(c, &QCheckBox::toggled, this, &DownloadPage::refresh);
  }
  opts->addStretch();
  b->addLayout(opts);
  processing_ = new QLabel(form);
  processing_->setObjectName(QStringLiteral("S23-06-path"));
  b->addWidget(processing_);

  // S23-07 사유 · 저장 위치 · 예상 · 결재
  b = group(QStringLiteral("사유 · 저장 위치"), QStringLiteral("S23-07 사유 · 저장 위치"),
            QStringLiteral("사유는 반출 대장에 남습니다(필수). 권한이 모자라면 결재 요청이 되고, 승인되면 자동으로 받습니다."), col, form);
  reason_ = new QLineEdit(form);
  reason_->setObjectName(QStringLiteral("S23-07-reason"));
  reason_->setPlaceholderText(QStringLiteral("예: 10/21 야간 외곽 침입 확인"));
  connect(reason_, &QLineEdit::textChanged, this, &DownloadPage::refresh);
  b->addWidget(new ui::kit::FormRow(QStringLiteral("반출 사유"), reason_, form, true));
  auto* place = new QHBoxLayout;
  folder_ = new QLineEdit(QDir::toNativeSeparators(deps_.folder), form);
  folder_->setObjectName(QStringLiteral("S23-07-folder"));
  connect(folder_, &QLineEdit::textChanged, this, &DownloadPage::refresh);
  place->addWidget(new ui::kit::FormRow(QStringLiteral("저장 위치"), folder_, form, true), 1);
  QPushButton* browse = ui::kit::secondaryButton(QStringLiteral("찾아보기"), form);
  browse->setObjectName(QStringLiteral("S23-07-browse"));
  connect(browse, &QPushButton::clicked, this, [this] {
    const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("저장 위치"), folder_->text());
    if (!dir.isEmpty()) folder_->setText(QDir::toNativeSeparators(dir));
  });
  place->addWidget(browse, 0, Qt::AlignBottom);
  b->addLayout(place);
  auto* foot = new QHBoxLayout;
  auto* info = new QVBoxLayout;
  estimate_label_ = new QLabel(form);
  estimate_label_->setObjectName(QStringLiteral("S23-07-estimate"));
  approval_ = new QLabel(form);
  approval_->setObjectName(QStringLiteral("S23-07-approval"));
  problem_ = new QLabel(form);
  problem_->setObjectName(QStringLiteral("S23-problem"));
  problem_->setProperty("tone", QStringLiteral("warn"));
  problem_->setWordWrap(true);
  info->addWidget(estimate_label_);
  info->addWidget(approval_);
  info->addWidget(problem_);
  foot->addLayout(info, 1);
  start_ = ui::kit::primaryButton(QStringLiteral("다운로드 시작"), form);
  start_->setObjectName(QStringLiteral("S23-07-start"));
  connect(start_, &QPushButton::clicked, this, &DownloadPage::start);
  foot->addWidget(start_, 0, Qt::AlignBottom);
  b->addLayout(foot);
  col->addStretch();
  return form;
}

QWidget* DownloadPage::buildQueue() {
  auto* panel = new QWidget;
  panel->setObjectName(QStringLiteral("S23-08"));
  panel->setAttribute(Qt::WA_StyledBackground);
  panel->setFixedWidth(kQueueWidth);
  auto* col = new QVBoxLayout(panel);
  col->setContentsMargins(0, m::kSpaceLg, 0, m::kSpaceLg);
  col->setSpacing(m::kSpaceSm);
  auto* head = new SectionHeader(QStringLiteral("대기열"), SectionHeader::Level::Group, panel);
  head->setContentsMargins(m::kSpaceLg, 0, m::kSpaceLg, 0);
  head->setHelp(QStringLiteral("S23-08 다운로드 대기열"),
                QStringLiteral("옅은 막대 = 서버 준비, 진한 막대 = 받은 양. 일시정지 · 끊김 뒤에는 이어받고, 다 받으면 SHA-256 으로 "
                               "확인합니다."));
  queue_count_ = muted(QStringLiteral("0"), panel);
  queue_count_->setObjectName(QStringLiteral("S23-08-count"));
  head->addWidget(queue_count_);
  col->addWidget(head);
  queue_list_ = new QWidget;
  queue_box_ = new QVBoxLayout(queue_list_);
  queue_box_->setContentsMargins(0, 0, 0, 0);
  queue_box_->setSpacing(0);
  queue_box_->addStretch();
  auto* scroll = new QScrollArea(panel);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setWidget(queue_list_);
  col->addWidget(scroll, 1);
  queue_empty_ = muted(QStringLiteral("대기열이 비어 있습니다"), panel);
  queue_empty_->setObjectName(QStringLiteral("S23-08-empty"));
  queue_empty_->setAlignment(Qt::AlignCenter);
  col->addWidget(queue_empty_);
  return panel;
}

void DownloadPage::open(const OpenArgs& args) {
  if (!args.cameras.isEmpty()) setPicked(args.cameras);
  if (args.from_us > 0 && args.to_us > args.from_us) {
    building_ = true;
    setEditUs(from_, args.from_us, deps_.zone);
    setEditUs(to_, args.to_us, deps_.zone);
    building_ = false;
    quick_[static_cast<int>(Quick::Custom)]->setChecked(true);
  }
  if (!args.reason.isEmpty()) reason_->setText(args.reason);
  reload();
}

void DownloadPage::reload() {
  if (!deps_.rest) return;
  state_->showLoading();
  const quint64 gen = ++gen_;
  QPointer<DownloadPage> self(this);
  deps_.rest->get(kExports + QStringLiteral("?mine=1&limit=1"), [self, gen](net::ApiResult r) {
    if (!self || gen != self->gen_) return;
    if (!ui::kit::applyProbe(self->state_, ui::kit::classifyProbe(r), r,
                             {QStringLiteral("GET %1").arg(kExports), QStringLiteral("POST %1/estimate").arg(kExports),
                              QStringLiteral("POST %1").arg(kExports), QStringLiteral("GET %1/{id}/files/{n}").arg(kExports)},
                             QStringLiteral("EXPORT")))
      return;
    self->state_->showReady();
    self->loadCameras();
    self->refresh();
  });
}

void DownloadPage::loadCameras() {
  if (!deps_.rest) return;
  cam_state_->showLoading();
  QPointer<DownloadPage> self(this);
  deps_.rest->get(kCameras, [self](net::ApiResult r) {
    if (!self) return;
    if (!r.ok) return self->cam_state_->showError(QStringLiteral("카메라 목록을 불러오지 못했습니다"));
    self->cameras_ = camerasFromJson(r.body);
    // 지역은 이름만 쓴다 — 못 받으면 "지역 미지정" 한 묶음
    self->deps_.rest->get(kRegions, [self](net::ApiResult rr) {
      if (!self) return;
      self->regions_.clear();
      if (rr.ok && rr.body.is_array())
        for (const json& g : rr.body)
          if (g.is_object() && g.contains("id") && g["id"].is_string())
            self->regions_[qs(g["id"].get<std::string>())] = qs(g.value("name", std::string()));
      self->rebuildTree();
    });
  });
}

void DownloadPage::setPicked(const QStringList& cameras) {
  want_ = cameras;
  rebuildTree();
}

void DownloadPage::rebuildTree() {
  if (!tree_) return;
  const QStringList keep = tree_->topLevelItemCount() ? picked() : QStringList();
  QStringList want = want_.isEmpty() ? keep : want_;
  building_ = true;
  tree_->clear();
  QMap<QString, QTreeWidgetItem*> groups;
  int allowed = 0;
  for (const CameraInfo& c : cameras_) {
    const QString gname = regions_.value(c.region, c.region.isEmpty() ? QStringLiteral("지역 미지정") : c.region);
    QTreeWidgetItem*& g = groups[gname];
    if (!g) {
      g = new QTreeWidgetItem(tree_, {gname});
      g->setFlags(g->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
      g->setCheckState(0, Qt::Unchecked);
      g->setExpanded(true);
    }
    auto* it = new QTreeWidgetItem(g, {c.can_export ? c.name : QStringLiteral("%1  ⊘ 권한 없음").arg(c.name)});
    it->setData(0, Qt::UserRole, c.id);
    if (c.can_export) {
      ++allowed;
      it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
      it->setCheckState(0, want.contains(c.id) ? Qt::Checked : Qt::Unchecked);
    } else {
      // 숨기지 않고 비활성 + 툴팁(권한 규칙). 체크 값이 없는 자식이 있으면 지역의 "일부" 계산이 빈 값이 되어 Unchecked 를 둔다.
      it->setCheckState(0, Qt::Unchecked);
      it->setFlags(it->flags() & ~(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable));
      it->setToolTip(0, QStringLiteral("권한: EXPORT 필요"));
    }
  }
  building_ = false;
  if (!cameras_.isEmpty()) want_.clear();  // 목록이 오기 전에 받은 의도는 목록이 온 뒤에 체크한다
  if (cameras_.isEmpty())
    cam_state_->showEmpty(QStringLiteral("볼 수 있는 카메라가 없습니다"), QStringLiteral("카메라 · 권한은 관리자에게 요청합니다"));
  else
    cam_state_->showReady();
  cam_count_->setText(QStringLiteral("%1대 중 %2대 가능").arg(cameras_.size()).arg(allowed));
  filterTree();
  refresh();
}

void DownloadPage::filterTree() {
  const QString q = search_->text().trimmed();
  for (int i = 0; i < tree_->topLevelItemCount(); ++i) {
    QTreeWidgetItem* g = tree_->topLevelItem(i);
    int shown = 0;
    for (int k = 0; k < g->childCount(); ++k) {
      QTreeWidgetItem* it = g->child(k);
      const bool hit = q.isEmpty() || it->text(0).contains(q, Qt::CaseInsensitive) || g->text(0).contains(q, Qt::CaseInsensitive);
      it->setHidden(!hit);
      shown += hit;
    }
    g->setHidden(!shown);
  }
}

QStringList DownloadPage::picked() const {
  QStringList out;
  for (int i = 0; i < tree_->topLevelItemCount(); ++i) {
    QTreeWidgetItem* g = tree_->topLevelItem(i);
    for (int k = 0; k < g->childCount(); ++k)
      if (g->child(k)->checkState(0) == Qt::Checked && (g->child(k)->flags() & Qt::ItemIsEnabled))
        out << g->child(k)->data(0, Qt::UserRole).toString();
  }
  return out;
}

void DownloadPage::applyQuick(Quick q) {
  const qint64 t = now();
  const QDate today = QDateTime::fromMSecsSinceEpoch(t / 1000, deps_.zone).date();
  auto midnight = [&](const QDate& d) { return QDateTime(d, QTime(0, 0), deps_.zone).toMSecsSinceEpoch() * 1000; };
  qint64 a = 0, b = 0;
  switch (q) {
    case Quick::LastHour: a = t - kHourUs; b = t; break;
    case Quick::Today: a = midnight(today); b = t; break;
    case Quick::Yesterday: a = midnight(today.addDays(-1)); b = midnight(today); break;
    case Quick::Custom: break;
  }
  quick_[static_cast<int>(q)]->setChecked(true);
  if (b > a) {
    building_ = true;
    setEditUs(from_, a, deps_.zone);
    setEditUs(to_, b, deps_.zone);
    building_ = false;
  }
  refresh();
}

ExportRequest DownloadPage::draft() const {
  ExportRequest r;
  r.origin = QStringLiteral("download");
  r.cameras = picked();
  r.from_us = editUs(from_, deps_.zone);
  r.to_us = editUs(to_, deps_.zone);
  r.stream = stream_->currentData().toString();
  r.format = fmt_nvb_->isChecked() ? Format::NvbPlayer : Format::Mp4;
  r.split_minutes = unit_->currentData().toInt();
  r.split_max_bytes = max_->currentData().toLongLong();
  r.split_on_gap = gap_->isChecked();
  const bool mp4 = r.format == Format::Mp4;
  r.subtitles = mp4 && subs_->isChecked();
  r.watermark = !mp4 ? Watermark::None : wm_->isChecked() ? Watermark::BurnIn : r.subtitles ? Watermark::Subtitle : Watermark::None;
  r.mask = mp4 && mask_->isChecked();
  r.reason = reason_->text();
  r.password = mp4 ? QString() : password_->text();
  return r;
}

QString DownloadPage::problem() const {
  const ExportRequest r = draft();
  QString p = validate(r);
  if (!p.isEmpty()) return p;
  if (r.stream == QLatin1String("sub"))
    for (const CameraInfo& c : cameras_)
      if (r.cameras.contains(c.id) && !c.dual) return QStringLiteral("서브 화질은 이중 스트림 녹화 카메라만 됩니다 — %1").arg(c.name);
  if (folder_->text().trimmed().isEmpty()) return QStringLiteral("저장 위치를 고릅니다");
  if (deps_.queue && deps_.queue->activeCount() >= kMaxActivePerUser)
    return QStringLiteral("동시 작업은 사용자당 %1개까지입니다 — 앞 작업이 끝나면 시작합니다").arg(kMaxActivePerUser);
  if (state_ && state_->state() != ui::kit::ScreenState::State::Ready) return QStringLiteral("서버 확인 전입니다");
  return {};
}

void DownloadPage::refresh() {
  if (!start_ || building_) return;
  const ExportRequest r = draft();
  const bool mp4 = r.format == Format::Mp4;
  const qint64 span = r.to_us - r.from_us;
  const bool overnight = QDateTime::fromMSecsSinceEpoch(r.from_us / 1000, deps_.zone).date() !=
                         QDateTime::fromMSecsSinceEpoch(r.to_us / 1000, deps_.zone).date();
  duration_->setText(span > 0 ? durationLabel(span) + (overnight ? QStringLiteral(" · 자정 넘김") : QString()) : QStringLiteral("—"));
  QMap<QString, QString> names;
  for (const QString& id : r.cameras) names[id] = cameraName(id);
  estimate_->setQuery(r.cameras, names, r.from_us, r.to_us, r.stream);

  password_row_->setVisible(!mp4);
  for (QCheckBox* c : {subs_, wm_, mask_}) {
    c->setEnabled(mp4);
    c->setToolTip(mp4 ? QString() : QStringLiteral("원본 형식에는 넣을 수 없습니다"));
  }
  processing_->setText(processingLabel(r));
  processing_->setProperty("tone", needsReencode(r) ? QStringLiteral("warn") : mp4 ? QStringLiteral("ok") : QString());
  ui::kit::repolish(processing_);
  name_preview_->setText(r.cameras.isEmpty() ? QStringLiteral("파일 이름 — 카메라_날짜_시작-끝")
                                             : fileNamePreview(cameraName(r.cameras.first()), r.from_us,
                                                               r.split_minutes > 0 ? std::min(r.to_us, r.from_us + qint64(r.split_minutes) * 60'000'000)
                                                                                   : r.to_us,
                                                               r.format, deps_.zone));

  const Estimate& e = estimate_->estimate();
  switch (estimate_->status()) {
    case EstimateView::Status::Ready:
      estimate_label_->setText(QStringLiteral("예상 %1 · 파일 %2개 · 처리 약 %3분")
                                   .arg(sizeLabel(e.bytes()))
                                   .arg(e.files())
                                   .arg(estimatedMinutes(r)));
      break;
    case EstimateView::Status::Busy: estimate_label_->setText(QStringLiteral("예상 계산 중…")); break;
    default: estimate_label_->setText(QStringLiteral("예상 불가"));
  }
  // 트리가 EXPORT 없는 카메라를 막으므로 여기서 고른 것은 바로 준비된다. 서버 정책이 결재를 요구하면(2단계)
  // 작업이 ◔ 결재 대기로 대기열에 보이고, 승인되면 자동으로 받는다.
  approval_->setText(QStringLiteral("결재 — 서버 정책이 요구하면 대기열에 ◔ 결재 대기로 보입니다(승인되면 자동으로 받음)"));
  approval_->setProperty("muted", true);
  const QString p = problem();
  problem_->setText(p);
  problem_->setVisible(!p.isEmpty());
  start_->setEnabled(p.isEmpty());
}

ExportTask* DownloadPage::start() {
  if (!problem().isEmpty() || !deps_.queue) return nullptr;
  const ExportRequest r = draft();
  ExportTask* t = deps_.queue->add(r, QDir::fromNativeSeparators(folder_->text().trimmed()));
  emit notice(QStringLiteral("다운로드를 대기열에 넣었습니다 — 서버가 준비하는 대로 받습니다"));
  return t;
}

void DownloadPage::rebuildQueue() {
  while (queue_box_->count() > 1) {
    QLayoutItem* it = queue_box_->takeAt(0);
    delete it->widget();
    delete it;
  }
  const QList<ExportTask*> tasks = deps_.queue ? deps_.queue->tasks() : QList<ExportTask*>{};
  int i = 0;
  for (ExportTask* t : tasks) {
    auto* row = new TaskRow(t, QStringLiteral("S23-08-job-%1").arg(i), deps_.zone, queue_list_);
    connect(row, &TaskRow::ledgerRequested, this, [this] { emit intentRequested(QStringLiteral("export.requests"), {}); });
    queue_box_->insertWidget(i++, row);
  }
  queue_count_->setText(QString::number(tasks.size()));
  queue_empty_->setVisible(tasks.isEmpty());
}

void DownloadPage::refreshBanner() {
  const QString node = deps_.queue ? deps_.queue->switchedNode() : QString();
  banner_->setVisible(!node.isEmpty());
  banner_text_->setText(QStringLiteral("⇄ %1 로 전환됨 %2 · 자동 재로그인 완료")
                            .arg(node, QDateTime::fromMSecsSinceEpoch(now() / 1000, deps_.zone).toString(QStringLiteral("HH:mm:ss"))));
}

qint64 DownloadPage::now() const { return deps_.now ? deps_.now() : QDateTime::currentMSecsSinceEpoch() * 1000; }

QString DownloadPage::cameraName(const QString& id) const {
  for (const CameraInfo& c : cameras_)
    if (c.id == id) return c.name;
  return id;
}

}  // namespace nvr::client::screens::exporting
