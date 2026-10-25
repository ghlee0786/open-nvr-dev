#include "screens/export/export_page.h"

#include <algorithm>
#include <utility>

#include <QButtonGroup>
#include <QComboBox>
#include <QDateTime>
#include <QDateTimeEdit>
#include <QDir>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include "net/rest_client.h"
#include "screens/export/export_queue.h"
#include "screens/export/export_widgets.h"
#include "screens/export/requests_panel.h"
#include "ui/kit/buttons.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/kit/toolbar.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::exporting {

namespace m = ui::metrics;
using ui::kit::SectionHeader;

namespace {

constexpr int kSideWidth = 330;
constexpr int kTimeWidth = 180;
constexpr int kRecentMax = 4;
constexpr qint64 kDefaultSpanUs = 5LL * 60 * 1'000'000;  // 의도에 구간이 없으면 최근 5분

QHBoxLayout* group(const QString& title, const QString& help_title, const QString& body, const QString& detail, QWidget* parent,
                   int px = m::kTextSm) {
  return headRow(title, help_title, body, detail, parent, px);
}

QLabel* fieldLabel(const QString& text, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setFont(ui::uiFont(m::kTextSm));
  l->setProperty("meta", true);
  return l;
}

// 최근 작업 한 줄(서버 목록) — 제목 · 상태 / 막대 5 / 설명
QWidget* recentRow(const ExportJob& j, const QString& id, const QString& first_name, const QTimeZone& zone, QWidget* parent) {
  auto* w = new QWidget(parent);
  w->setObjectName(id);
  auto* col = new QVBoxLayout(w);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(m::kSpaceXs);
  auto* head = new QHBoxLayout;
  auto* title = new ElidedLabel(Qt::ElideRight, w);  // 좁으면 "…"(전체는 툴팁)
  title->setText(jobTitle(j, first_name, zone));
  title->setObjectName(id + QStringLiteral("-title"));
  title->setFont(ui::uiFont(m::kTextSm));
  title->setToolTip(title->text());
  auto* st = new StatusLabel(w);
  st->setObjectName(id + QStringLiteral("-state"));
  st->setText(stateLabel(j.state, j.progress), j.state == QLatin1String("awaiting_approval") ? QStringLiteral("warn") : QString());
  head->addWidget(title, 1);
  head->addWidget(st);
  col->addLayout(head);
  auto* bar = new DualProgress(w);
  bar->setFixedHeight(m::kSpaceXs + 1);
  const bool done = j.state == QLatin1String("ready") || j.state == QLatin1String("partial");
  const bool failed = j.state == QLatin1String("failed") || j.state == QLatin1String("rejected");
  bar->setValues(0, done ? 1.0 : std::max(j.progress, failed ? 0.4 : 0.0), failed, done);
  col->addWidget(bar);
  QString detail;
  if (failed) detail = j.error.isEmpty() ? stateLabel(j.state).mid(2) : j.error;
  else if (j.state == QLatin1String("preparing")) detail = QStringLiteral("서버에서 만드는 중 %1%").arg(qRound(j.progress * 100));
  else if (j.state == QLatin1String("awaiting_approval")) detail = QStringLiteral("결재자 승인 뒤 만듭니다");
  else if (done) {
    qint64 bytes = 0;
    for (const ExportFile& f : j.files) bytes += f.bytes;
    detail = QStringLiteral("파일 %1개 · %2 · 서버 보관 24시간").arg(j.files.size()).arg(sizeLabel(bytes));
  }
  auto* d = mutedLabel(detail, w, m::kTextXs);
  d->setObjectName(id + QStringLiteral("-detail"));
  d->setWordWrap(true);
  d->setVisible(!detail.isEmpty());
  col->addWidget(d);
  return w;
}

}  // namespace

ExportPage::ExportPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S5"));
  setAttribute(Qt::WA_StyledBackground);
  if (deps_.folder.isEmpty()) deps_.folder = defaultFolder();
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildHead());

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
  connect(requests_, &RequestsPanel::intentRequested, this, &ExportPage::intentRequested);
  connect(requests_, &RequestsPanel::waitingCountChanged, this,
          [this](int n) { tab_req_->setText(QStringLiteral("반출 요청 %1").arg(n)); });
  stack_->addWidget(requests_);
  state_ = new ui::kit::ScreenState(stack_, this);
  state_->setObjectName(QStringLiteral("S5-state"));
  connect(state_, &ui::kit::ScreenState::retryRequested, this, &ExportPage::reload);
  col->addWidget(state_, 1);

  if (deps_.queue)
    connect(deps_.queue, &ExportQueue::tasksChanged, this, [this] {
      refresh();  // 동시 작업 수가 바뀌었다
    });

  ui::kit::setThemedStyle(this, QStringLiteral("#S5 { background: {{pn}}; }"
                                               " #S5-head { background: {{pn}}; border-bottom: 1px solid {{ln}}; }"
                                               " #S5-side { background: {{tb}}; border-left: 1px solid {{ln}}; }"
                                               " #S5-recent-box { border-top: 1px solid {{ln}}; }"
                                               " QLabel[meta=\"true\"] { color: {{tx2}}; }") +
                                    exportStyle());
  const qint64 t = now();
  setEditUs(from_, t - kDefaultSpanUs, deps_.zone);
  setEditUs(to_, t, deps_.zone);
  refresh();
}

QWidget* ExportPage::buildHead() {
  auto* bar = new ui::kit::Toolbar(this);
  bar->setObjectName(QStringLiteral("S5-head"));
  bar->setFixedHeight(m::kToolbar + m::kSpaceMd + m::kSpace2xs);
  auto* title = new QLabel(QStringLiteral("영상 내보내기"), bar);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  bar->addWidget(title);
  // 캔버스: ? 는 제목 바로 옆, 그 뒤 탭 세그먼트
  bar->setHelp(QStringLiteral("S5 영상 내보내기"),
               QStringLiteral("재생 중인 구간을 파일로 만듭니다. 서버가 작업을 만들고, 창을 닫아도 작업은 계속됩니다."),
               QStringLiteral("열기: 재생 화면 [내보내기] 또는 X. 필요 권한: 카메라별 EXPORT. 같은 서버 작업을 날짜 · 시각으로 고르는 화면은 "
                              "녹화 다운로드(S23)입니다. 완료 알림은 알림 센터로 옵니다. 서버: POST %1/estimate · POST %1 · GET %1/{id} · "
                              "GET %1/{id}/files/{n} · DELETE %1/{id} · POST %1/{id}/approve · …/reject · …/close")
                   .arg(kExports));
  tab_new_ = new QToolButton;
  tab_new_->setObjectName(QStringLiteral("S5-tab-new"));
  tab_new_->setText(QStringLiteral("새 내보내기"));
  tab_req_ = new QToolButton;
  tab_req_->setObjectName(QStringLiteral("S5-tab-requests"));
  tab_req_->setText(QStringLiteral("반출 요청 0"));
  QWidget* seg = segmentBox({tab_new_, tab_req_}, bar);
  seg->setObjectName(QStringLiteral("S5-tabs"));
  auto* tabs = new QButtonGroup(this);
  tabs->addButton(tab_new_);
  tabs->addButton(tab_req_);
  tab_new_->setChecked(true);
  connect(tab_new_, &QToolButton::clicked, this, [this] { showTab(Tab::New); });
  connect(tab_req_, &QToolButton::clicked, this, [this] { showTab(Tab::Requests); });
  bar->addWidget(seg);
  bar->addStretch();
  QToolButton* close = ui::kit::iconButton(QStringLiteral("x"), QStringLiteral("닫기"), bar, ui::kit::IconSize::Normal,
                                           QKeySequence(Qt::Key_Escape));
  close->setObjectName(QStringLiteral("S5-close"));
  connect(close, &QToolButton::clicked, this, [this] { window()->close(); });
  bar->addWidget(close);
  return bar;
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
  form->setObjectName(QStringLiteral("S5-form"));
  auto* col = new QVBoxLayout(form);
  col->setContentsMargins(m::kSpaceXl + m::kSpace2xs, m::kSpaceXl, m::kSpaceXl + m::kSpace2xs, m::kSpaceXl);
  col->setSpacing(m::kSpaceXl);

  // S5-01 구간
  auto* g1 = new QVBoxLayout;
  g1->setSpacing(m::kSpaceMd);
  g1->addLayout(group(QStringLiteral("구간"), QStringLiteral("S5-01 구간"),
                      QStringLiteral("시작 · 끝 시각을 입력하거나 재생 타임라인에서 끌어 고릅니다."),
                      QStringLiteral("Shift+드래그 = 타임라인에서 구간 지정. 레인은 고른 카메라의 실제 녹화입니다. 공백(장애) · 권한 밖 · "
                                     "다른 노드 구간은 파일에 들어가지 않고, 공백 자리에서 파일이 나뉩니다. 계산 중에는 계산 중…, 서버에 "
                                     "닿지 않으면 예상 불가 · 다시 계산이 보입니다."),
                      form));
  auto* times = new QHBoxLayout;
  times->setSpacing(m::kSpaceMd);
  from_ = timeEdit(QStringLiteral("S5-01-from"), form);
  to_ = timeEdit(QStringLiteral("S5-01-to"), form);
  for (QDateTimeEdit* e : {from_, to_}) e->setFixedWidth(kTimeWidth);
  QLabel* lf = mutedLabel(QStringLiteral("시작"), form, m::kTextSm);
  lf->setBuddy(from_);
  QLabel* lt = mutedLabel(QStringLiteral("끝"), form, m::kTextSm);
  lt->setBuddy(to_);
  from_->setAccessibleName(QStringLiteral("시작 시각"));
  to_->setAccessibleName(QStringLiteral("끝 시각"));
  duration_ = chipLabel(QStringLiteral("S5-01-dur"), form);
  times->addWidget(lf);
  times->addWidget(from_);
  times->addWidget(lt);
  times->addWidget(to_);
  times->addWidget(duration_);
  times->addStretch();
  g1->addLayout(times);
  estimate_ = new EstimateView(deps_.rest, QStringLiteral("S5-01"), deps_.estimate_debounce_ms, form, EstimateView::Layout::Boxed);
  estimate_->setZone(deps_.zone);
  connect(estimate_, &EstimateView::changed, this, &ExportPage::refresh);
  g1->addWidget(estimate_);
  col->addLayout(g1);
  for (QDateTimeEdit* e : {from_, to_}) connect(e, &QDateTimeEdit::dateTimeChanged, this, &ExportPage::refresh);

  // S5-02 카메라
  auto* g2 = new QVBoxLayout;
  g2->setSpacing(m::kSpaceSm);
  QHBoxLayout* h2 = group(QStringLiteral("카메라"), QStringLiteral("S5-02 카메라"),
                          QStringLiteral("재생 중인 카메라 중에서 고릅니다."),
                          QStringLiteral("EXPORT 권한이 없는 카메라는 보이되 고를 수 없습니다(툴팁 \"권한: EXPORT 필요\")."), form);
  cams_count_ = mutedLabel(QString(), form, m::kTextSm);
  cams_count_->setObjectName(QStringLiteral("S5-02-count"));
  headAdd(h2, cams_count_);
  g2->addLayout(h2);
  cams_ = new QWidget(form);
  cams_->setObjectName(QStringLiteral("S5-02"));
  auto* flow = new QHBoxLayout(cams_);
  flow->setContentsMargins(0, 0, 0, 0);
  flow->setSpacing(m::kSpaceMd);
  flow->addStretch();
  g2->addWidget(cams_);
  col->addLayout(g2);

  // S5-03 형식
  auto* g3 = new QVBoxLayout;
  g3->setSpacing(m::kSpaceSm);
  g3->addLayout(group(QStringLiteral("형식"), QStringLiteral("S5-03 형식"),
                      QStringLiteral("원본은 저장된 암호화 세그먼트를 그대로 묶고, MP4 는 복호화해 어느 재생기에서나 열리게 합니다."),
                      QStringLiteral("원본: .nvb 레코드를 작업마다 새 반출 키로 다시 암호화 + 내보내기 비밀번호로 감싼 키 + 전용 재생기"
                                     "(NVRPlayer.exe) + SHA-256 무결성 목록. 저장 키는 넣지 않습니다. 받는 쪽에는 비밀번호를 따로 "
                                     "전달합니다. MP4: 기본은 재인코딩 없는 리먹스(화질 손실 없음). 복호화 반출이므로 사유 필수, "
                                     "결재(export.approve)를 거칩니다 — 요청 · 결재 · 만들기 · 받기 4단계. 원본은 결재 없이 2단계."),
                      form));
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
  g3->addLayout(fmts);
  col->addLayout(g3);

  // S5-04 비밀번호(원본) · 가림 · 워터마크(MP4)
  auto* g4 = new QHBoxLayout;
  g4->setSpacing(m::kSpaceLg + m::kSpace2xs);
  password_box_ = new QWidget(form);
  auto* pc = new QVBoxLayout(password_box_);
  pc->setContentsMargins(0, 0, 0, 0);
  pc->setSpacing(m::kSpaceSm);
  password_ = new QLineEdit(password_box_);
  password_->setObjectName(QStringLiteral("S5-04-password"));
  password_->setEchoMode(QLineEdit::Password);
  password_->setAccessibleName(QStringLiteral("내보내기 비밀번호 필수"));
  connect(password_, &QLineEdit::textChanged, this, &ExportPage::refresh);
  QLabel* pl = fieldLabel(QStringLiteral("내보내기 비밀번호"), password_box_);
  pl->setBuddy(password_);
  pc->addWidget(pl);
  pc->addWidget(password_);
  pc->addWidget(mutedLabel(QStringLiteral("받는 쪽에 따로 전달 · 9자 이상"), password_box_, m::kTextXs));
  g4->addWidget(password_box_, 1);

  auto* pixel_col = new QVBoxLayout;
  pixel_col->setSpacing(m::kSpaceSm);
  pixel_col->addLayout(group(QStringLiteral("가림 · 워터마크"), QStringLiteral("S5-04 가림 · 워터마크"),
                             QStringLiteral("가림 · 워터마크는 영상 픽셀을 바꾸므로 그 작업만 디코딩 · 재인코딩합니다."),
                             QStringLiteral("켜지 않으면 MP4 는 리먹스로 빠르게 만들어집니다. 켜면 export 워커가 디코딩 · 재인코딩하며, "
                                            "시간이 더 걸리고 화질이 약간 떨어집니다. 가림을 적용하지 못하면 작업을 실패로 끝내고 원본을 "
                                            "대신 내보내지 않습니다. 원본 형식에는 넣을 수 없습니다. 얼굴 · 번호판 자동 가림은 2단계 "
                                            "기능입니다. 정보주체 열람 요구에는 제3자 가림이 필요합니다."),
                             form));
  pixel_box_ = new QWidget(form);
  auto* px = new QHBoxLayout(pixel_box_);
  px->setContentsMargins(0, 0, 0, 0);
  px->setSpacing(m::kSpaceMd);
  const char* mask_ids[] = {"none", "manual", "auto"};
  const QString mask_text[] = {QStringLiteral("가림 없음"), QStringLiteral("지정 영역 가림"), QStringLiteral("얼굴 · 번호판 자동")};
  auto* mask_group = new QButtonGroup(this);
  for (int i = 0; i < 3; ++i) {
    mask_[i] = new QToolButton;
    mask_[i]->setObjectName(QStringLiteral("S5-04-mask-%1").arg(QLatin1String(mask_ids[i])));
    mask_[i]->setText(mask_text[i]);
    mask_group->addButton(mask_[i], i);
  }
  QWidget* mseg = segmentBox({mask_[0], mask_[1], mask_[2]}, pixel_box_);
  mseg->setObjectName(QStringLiteral("S5-04-mask"));
  mseg->setAccessibleName(QStringLiteral("가림"));
  mask_[0]->setChecked(true);
  // 자동 가림은 2단계 — 숨기지 않고 비활성 + 툴팁
  mask_[2]->setEnabled(false);
  mask_[2]->setToolTip(QStringLiteral("2단계 기능"));
  connect(mask_group, &QButtonGroup::idClicked, this, &ExportPage::refresh);
  px->addWidget(mseg);
  watermark_ = new CheckChip(QStringLiteral("워터마크"), pixel_box_);
  watermark_->setObjectName(QStringLiteral("S5-04-watermark"));
  watermark_->setToolTip(QStringLiteral("반출자 · 반출 시각을 영상에 새깁니다(재인코딩). 끄면 자막 트랙에만 넣습니다"));
  connect(watermark_, &QToolButton::toggled, this, &ExportPage::refresh);
  px->addWidget(watermark_);
  px->addStretch();
  pixel_col->addWidget(pixel_box_);
  processing_ = new NoticeBox(form);
  processing_->setObjectName(QStringLiteral("S5-04-path"));
  pixel_col->addWidget(processing_);
  nvb_note_ = mutedLabel(QStringLiteral("원본 형식 — 가림 · 워터마크 없음"), form, m::kTextSm);
  nvb_note_->setObjectName(QStringLiteral("S5-04-nvb-note"));
  pixel_col->addWidget(nvb_note_);
  g4->addLayout(pixel_col, 2);
  col->addLayout(g4);

  // S5-05 반출 종류 · 사유
  auto* g5 = new QHBoxLayout;
  g5->setSpacing(m::kSpaceLg + m::kSpace2xs);
  auto* kc = new QVBoxLayout;
  kc->setSpacing(m::kSpaceSm);
  kind_ = new QComboBox(form);
  kind_->setObjectName(QStringLiteral("S5-05-kind"));
  for (Kind k : {Kind::Investigation, Kind::General, Kind::SubjectRequest}) kind_->addItem(kindLabel(k), static_cast<int>(k));
  kind_->setCurrentIndex(0);
  connect(kind_, &QComboBox::currentIndexChanged, this, &ExportPage::refresh);
  QLabel* kl = fieldLabel(QStringLiteral("반출 종류"), form);
  kl->setBuddy(kind_);
  kc->addWidget(kl);
  kc->addWidget(kind_);
  g5->addLayout(kc, 2);
  auto* rc = new QVBoxLayout;
  rc->setSpacing(m::kSpaceSm);
  reason_ = new QLineEdit(form);
  reason_->setObjectName(QStringLiteral("S5-05-reason"));
  reason_->setPlaceholderText(QStringLiteral("예: 10-23 정문 접촉 사고 · 경찰서 제출"));
  reason_->setAccessibleName(QStringLiteral("반출 사유 필수"));
  connect(reason_, &QLineEdit::textChanged, this, &ExportPage::refresh);
  QHBoxLayout* rh = group(QStringLiteral("반출 사유"), QStringLiteral("S5-05 반출 사유"),
                          QStringLiteral("사유는 반출 대장에 남고, 결재자와 감사자가 봅니다."),
                          QStringLiteral("열람 요구는 접수 번호를 적으면 증거 보존(S21)의 요구 건과 이어집니다. 대장의 요청 · 결재 · 종결은 이 "
                                         "창과 S23 · S21 에서 하고, 감사 화면(S20)은 조회만 합니다."),
                          form);
  auto* req = new QLabel(QStringLiteral("필수"), form);
  req->setProperty("tone", QStringLiteral("req"));
  headAdd(rh, req);
  rc->addLayout(rh);
  rc->addWidget(reason_);
  g5->addLayout(rc, 5);
  col->addLayout(g5);
  col->addStretch();
  return form;
}

QWidget* ExportPage::buildSide() {
  auto* side = new QWidget;
  side->setObjectName(QStringLiteral("S5-side"));
  side->setAttribute(Qt::WA_StyledBackground);
  side->setFixedWidth(kSideWidth);
  auto* col = new QVBoxLayout(side);
  col->setContentsMargins(m::kSpaceXl + m::kSpace2xs, m::kSpaceXl, m::kSpaceXl + m::kSpace2xs, m::kSpaceXl);
  col->setSpacing(m::kSpaceLg);

  // S5-06 요약
  auto* head = group(QStringLiteral("요약"), QStringLiteral("S5-06 요약"), QStringLiteral("고른 조건으로 서버가 계산한 예상치입니다."),
                     QStringLiteral("무결성: 세그먼트별 GCM 태그 + SHA-256 목록. 결재가 필요한 반출은 승인 전에는 파일을 받을 수 "
                                    "없습니다. 본인 요청은 본인이 결재할 수 없습니다."),
                     side, m::kTextBody);
  col->addLayout(head);
  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(m::kSpaceLg);
  grid->setVerticalSpacing(m::kSpaceSm);
  int row = 0;
  auto field = [&](const QString& name, const QString& id, QLabel* v = nullptr) {
    if (!v) {
      v = new QLabel(side);
      v->setWordWrap(true);
    }
    v->setObjectName(id);
    v->setFont(ui::uiFont(m::kTextSm));
    grid->addWidget(mutedLabel(name, side, m::kTextSm), row, 0, Qt::AlignTop);
    grid->addWidget(v, row++, 1);
    return v;
  };
  sum_cams_ = field(QStringLiteral("카메라"), QStringLiteral("S5-06-cams"));
  sum_segs_ = field(QStringLiteral("파일"), QStringLiteral("S5-06-files"));
  sum_size_ = field(QStringLiteral("예상 크기"), QStringLiteral("S5-06-size"));
  sum_path_ = field(QStringLiteral("처리"), QStringLiteral("S5-06-path"));
  sum_integrity_ = field(QStringLiteral("무결성"), QStringLiteral("S5-06-integrity"));
  // 저장 위치는 한 줄 mono(캔버스) — 길면 가운데를 줄이고 원문은 툴팁
  sum_folder_ = field(QStringLiteral("저장 위치"), QStringLiteral("S5-06-folder"), new ElidedLabel(Qt::ElideMiddle, side));
  sum_folder_->setFont(ui::monoFont(m::kTextXs));
  sum_approval_ = field(QStringLiteral("결재"), QStringLiteral("S5-06-approval"));
  grid->setColumnStretch(1, 1);
  col->addLayout(grid);

  // S5-07 단계 · 최근 작업
  steps_ = new StepRow(side);
  steps_->setObjectName(QStringLiteral("S5-07-steps"));
  col->addWidget(steps_);
  auto* rbox = new QWidget(side);
  rbox->setObjectName(QStringLiteral("S5-recent-box"));
  rbox->setAttribute(Qt::WA_StyledBackground);
  auto* rcol = new QVBoxLayout(rbox);
  rcol->setContentsMargins(0, m::kSpaceMd + m::kSpace2xs, 0, 0);
  rcol->setSpacing(m::kSpaceMd);
  auto* rhead = group(QStringLiteral("최근 작업"), QStringLiteral("S5-07 진행"),
                      QStringLiteral("서버 작업의 진행률입니다. 창을 닫아도 계속되고 알림 센터에서 다시 받습니다."),
                      QStringLiteral("서버가 다른 노드로 전환되면 작업은 새 노드에서 구간을 다시 계산한 뒤 확인을 받아 재요청합니다. "
                                     "실패한 작업은 원인과 함께 남고 [다시 시도]로 같은 조건을 다시 보냅니다. 서버 보관 24시간."),
                      rbox);
  rcol->addLayout(rhead);
  task_box_ = new QWidget(rbox);
  auto* tb = new QVBoxLayout(task_box_);
  tb->setContentsMargins(0, 0, 0, 0);
  rcol->addWidget(task_box_);
  recent_ = new QWidget(rbox);
  recent_->setObjectName(QStringLiteral("S5-07-recent"));
  auto* rl = new QVBoxLayout(recent_);
  rl->setContentsMargins(0, 0, 0, 0);
  rl->setSpacing(m::kSpaceMd);
  rcol->addWidget(recent_);
  recent_empty_ = mutedLabel(QStringLiteral("최근 작업이 없습니다"), rbox, m::kTextSm);
  recent_empty_->setObjectName(QStringLiteral("S5-07-recent-empty"));
  rcol->addWidget(recent_empty_);
  col->addWidget(rbox);
  col->addStretch();

  problem_ = new QLabel(side);
  problem_->setObjectName(QStringLiteral("S5-problem"));
  problem_->setProperty("tone", QStringLiteral("warn"));
  problem_->setFont(ui::uiFont(m::kTextSm));
  problem_->setWordWrap(true);
  col->addWidget(problem_);

  // 아래 단추 — 단계마다 하나만 보인다
  auto makeRow = [&](const QString& id) {
    auto* w = new QWidget(side);
    w->setObjectName(id);
    auto* r = new QHBoxLayout(w);
    r->setContentsMargins(0, 0, 0, 0);
    r->setSpacing(m::kSpaceMd);
    col->addWidget(w);
    return r;
  };
  QHBoxLayout* d = makeRow(QStringLiteral("S5-draft"));
  draft_row_ = d->parentWidget();
  d->addStretch();
  QPushButton* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), draft_row_);
  cancel->setObjectName(QStringLiteral("S5-cancel"));
  connect(cancel, &QPushButton::clicked, this, [this] { window()->close(); });
  submit_ = ui::kit::primaryButton(QStringLiteral("내보내기 시작"), draft_row_);
  submit_->setObjectName(QStringLiteral("S5-submit"));
  connect(submit_, &QPushButton::clicked, this, &ExportPage::submit);
  d->addWidget(cancel);
  d->addWidget(submit_);

  QHBoxLayout* p = makeRow(QStringLiteral("S5-pending"));
  pending_row_ = p->parentWidget();
  pending_text_ = new StatusLabel(pending_row_);
  pending_text_->setObjectName(QStringLiteral("S5-pending-text"));
  pending_text_->setText(QStringLiteral("◔ 결재 대기"), QStringLiteral("warn"));
  p->addWidget(pending_text_, 1);
  QPushButton* cancel_req = ui::kit::secondaryButton(QStringLiteral("요청 취소"), pending_row_);
  cancel_req->setObjectName(QStringLiteral("S5-cancel-request"));
  connect(cancel_req, &QPushButton::clicked, this, &ExportPage::cancelRequest);
  p->addWidget(cancel_req);

  QHBoxLayout* r = makeRow(QStringLiteral("S5-running"));
  running_row_ = r->parentWidget();
  auto* run = new StatusLabel(running_row_);
  run->setObjectName(QStringLiteral("S5-running-text"));
  run->setText(QStringLiteral("▶ 서버에서 만드는 중"), QStringLiteral("run"));
  r->addWidget(run, 1);
  QPushButton* close = ui::kit::secondaryButton(QStringLiteral("닫기"), running_row_);
  close->setObjectName(QStringLiteral("S5-close-running"));
  connect(close, &QPushButton::clicked, this, [this] { window()->close(); });
  r->addWidget(close);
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
    mask_[1]->setChecked(true);
  }
  showTab(Tab::New);
  rebuildCameras();
  reload();
}

void ExportPage::showTab(Tab tab) {
  stack_->setCurrentIndex(tab == Tab::New ? 0 : 1);
  (tab == Tab::New ? tab_new_ : tab_req_)->setChecked(true);
  requests_->clearAsk();  // 캔버스 tabNew · tabReq — ask = null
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
    self->recent_jobs_ = jobsFromJson(r.body);
    self->rebuildRecent();
    self->loadCameras();
    self->requests_->reload();
  });
}

void ExportPage::rebuildRecent() {
  auto* box = recent_->layout();
  while (QLayoutItem* it = box->takeAt(0)) {
    if (QWidget* w = it->widget()) {
      w->setParent(nullptr);
      w->deleteLater();
    }
    delete it;
  }
  int n = 0;
  const QString current = task_ ? task_->job().id : QString();
  for (const ExportJob& j : recent_jobs_) {
    if (n >= kRecentMax) break;
    if (!current.isEmpty() && j.id == current) continue;
    box->addWidget(recentRow(j, QStringLiteral("S5-07-recent-%1").arg(n), cameraName(j.cameras.value(0)), deps_.zone, recent_));
    ++n;
  }
  recent_empty_->setVisible(n == 0 && !task_row_);
}

void ExportPage::loadCameras() {
  QPointer<ExportPage> self(this);
  deps_.rest->get(QStringLiteral("/api/v1/cameras"), [self](net::ApiResult r) {
    if (!self) return;
    if (r.ok) self->cameras_ = camerasFromJson(r.body);
    // 못 불러와도 의도로 받은 id 로 고를 수 있게 둔다(이름 대신 id)
    self->rebuildCameras();
    self->rebuildRecent();
    self->requests_->redraw();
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
  auto canExport = [this](const QString& id) {
    for (const CameraInfo& c : cameras_)
      if (c.id == id) return c.can_export;
    return true;  // 목록을 못 받았으면 서버가 판단한다
  };
  // EXPORT 없는 카메라는 고를 수 없다(권한 규칙 — S23 트리와 같게 비활성 + 툴팁)
  picked_.erase(std::remove_if(picked_.begin(), picked_.end(), [&](const QString& id) { return !ids.contains(id) || !canExport(id); }),
                picked_.end());
  int i = 0;
  for (const QString& id : ids) {
    auto* b = new CheckChip(cameraName(id), cams_);
    // 이름은 보이는 순서(E2E 가 서버 id 를 몰라도 고를 수 있게), id 는 속성으로
    b->setObjectName(QStringLiteral("S5-02-cam-%1").arg(i));
    b->setProperty("cameraId", id);
    b->setChecked(picked_.contains(id));
    const bool can = canExport(id);
    b->setEnabled(can);
    if (!can) b->setToolTip(QStringLiteral("권한: EXPORT 필요"));
    connect(b, &QToolButton::toggled, this, [this, id](bool on) {
      picked_.removeAll(id);
      if (on) picked_ << id;
      refresh();
    });
    flow->insertWidget(i++, b);
  }
  cams_count_->setText(offered_.isEmpty() ? QStringLiteral("%1대").arg(ids.size()) : QStringLiteral("재생 중 %1대").arg(ids.size()));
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
  r.mask = r.format == Format::Mp4 && mask_[1]->isChecked();
  r.watermark = watermark_->isChecked() ? Watermark::BurnIn : Watermark::Subtitle;
  r.kind = static_cast<Kind>(kind_->currentData().toInt());
  r.reason = reason_->text();
  r.password = r.format == Format::NvbPlayer ? password_->text() : QString();
  r.subject = request_no_;
  return r;
}

bool ExportPage::needsApproval() const { return expectsApproval(draft()); }

ExportPage::Step ExportPage::step() const {
  if (!task_ || task_->finished()) return Step::Draft;
  if (task_->job().state == QLatin1String("awaiting_approval") ||
      (task_->phase() == ExportTask::Phase::Submitting && task_approval_))
    return Step::Pending;
  return Step::Running;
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

  // 원본이면 비밀번호, MP4 면 가림 · 워터마크(캔버스 isNvb · isMp4)
  password_box_->setVisible(!mp4);
  pixel_box_->setVisible(mp4);
  processing_->setVisible(mp4);
  nvb_note_->setVisible(!mp4);
  processing_->setNotice(needsReencode(r) ? QStringLiteral("warn") : QStringLiteral("ok"), processingHead(r), processingSub(r));

  const Estimate& e = estimate_->estimate();
  const bool ready = estimate_->status() == EstimateView::Status::Ready;
  sum_cams_->setText(QStringLiteral("%1대").arg(r.cameras.size()));
  sum_segs_->setText(ready ? QStringLiteral("%1개 · 공백 %2").arg(e.files()).arg(e.gapCount()) : QStringLiteral("—"));
  sum_size_->setText(ready ? sizeLabel(e.bytes()) : estimate_->status() == EstimateView::Status::Busy ? QStringLiteral("계산 중…")
                                                                                                        : QStringLiteral("예상 불가"));
  sum_path_->setText(processingSummary(r));
  sum_path_->setProperty("tone", needsReencode(r) ? QStringLiteral("warn") : QString());
  ui::kit::repolish(sum_path_);
  sum_integrity_->setText(r.format == Format::NvbPlayer ? QStringLiteral("SHA-256 목록 + 패키지 서명") : QStringLiteral("SHA-256 목록"));
  sum_folder_->setText(QDir::toNativeSeparators(taskFolder(r)));
  sum_folder_->setToolTip(sum_folder_->text());
  const bool approval = needsApproval();
  sum_approval_->setText(approval ? QStringLiteral("필요 — 결재자 승인 뒤 만듭니다") : QStringLiteral("불필요"));
  sum_approval_->setProperty("tone", approval ? QStringLiteral("warn") : QStringLiteral("ok"));
  ui::kit::repolish(sum_approval_);

  const QString p = problem();
  problem_->setText(p);
  problem_->setVisible(!p.isEmpty() && step() == Step::Draft);
  submit_->setEnabled(p.isEmpty());
  submit_->setText(approval ? QStringLiteral("결재 요청") : QStringLiteral("내보내기 시작"));
  submit_->setToolTip(approval ? QStringLiteral("결재자가 승인하면 서버가 만들고 자동으로 받습니다") : QString());
  refreshTask();
}

void ExportPage::refreshTask() {
  // 보내기 전 = 형식 규칙, 보내는 중 = 보낼 때의 규칙, 서버가 답한 뒤 = 서버(awaiting_approval 를 거쳤는가)
  // 취소한 작업은 없던 것으로 본다(draft — 지금 형식의 단계)
  const bool live = task_ && task_->phase() != ExportTask::Phase::Cancelled;
  bool approval = needsApproval();
  if (live) approval = task_->job().state.isEmpty() ? task_approval_ : task_->approval();
  const QStringList names = stepNames(approval);
  // 캔버스: 결재 흐름이면 draft 에서도 "● 요청" 이 지금 단계, 아니면 보내기 전에는 지금 단계가 없다
  int cur = approval ? 0 : -1;
  if (live) cur = currentStep(task_->job(), approval, task_->phase() == ExportTask::Phase::Done);
  steps_->setSteps(names, cur);
  const Step s = step();
  draft_row_->setVisible(s == Step::Draft);
  pending_row_->setVisible(s == Step::Pending);
  running_row_->setVisible(s == Step::Running);
  problem_->setVisible(!problem_->text().isEmpty() && s == Step::Draft);
  setProperty("step", s == Step::Draft ? QStringLiteral("draft") : s == Step::Pending ? QStringLiteral("pending") : QStringLiteral("running"));
}

void ExportPage::submit() {
  if (!problem().isEmpty() || !deps_.queue || step() != Step::Draft) return;
  const ExportRequest r = draft();
  task_approval_ = needsApproval();
  task_ = deps_.queue->add(r, taskFolder(r));
  delete task_row_;
  task_row_ = new TaskRow(task_, QStringLiteral("S5-07-job"), deps_.zone, task_box_, TaskRow::Style::Compact);
  task_row_->setCameraNames([this](const QString& id) { return cameraName(id); });
  connect(task_row_, &TaskRow::ledgerRequested, this, [this] { showTab(Tab::Requests); });
  task_box_->layout()->addWidget(task_row_);
  connect(task_.data(), &ExportTask::changed, this, &ExportPage::refreshTask);
  emit notice(task_approval_ ? QStringLiteral("결재 요청을 보냈습니다 — 승인되면 자동으로 준비합니다")
                             : QStringLiteral("내보내기를 시작했습니다 — 창을 닫아도 서버 작업은 계속됩니다"));
  rebuildRecent();
  refresh();
}

void ExportPage::cancelRequest() {
  if (!task_ || step() != Step::Pending) return;
  task_->cancel();
  emit notice(QStringLiteral("결재 요청을 거두었습니다"));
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
