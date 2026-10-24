#include "screens/discovery/discovery_wizard.h"

#include <algorithm>
#include <utility>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIntValidator>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "ui/help_button.h"
#include "ui/kit/buttons.h"
#include "ui/kit/data_table.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::discovery {

namespace m = ui::metrics;
using nlohmann::json;
using ui::kit::Probe;

namespace {

constexpr int kCardMaxWidth = 1280;
constexpr int kSideWidth = 360;
constexpr int kStepDot = 22;
constexpr int kProbeRow = 44;  // 카메라 이름 · 주소 두 줄
constexpr int kRangeParallel = 4;
constexpr int kSessionLimit = 3;  // 카메라가 세션 한도를 알리지 않으면 3

const QString kScanEndpoint = QStringLiteral("POST /api/v1/discovery/scan");
const QString kProbeEndpoint = QStringLiteral("POST /api/v1/discovery/probe");
const QString kPermission = QStringLiteral("camera.discover");
const QString kKeyRole = QStringLiteral("key");

enum ResultColumn { ColCheck, ColAddress, ColVendor, ColModel, ColMac, ColOnvif, ColScopes, ColNote, ResultColumns };
enum ProfileColumn { PColToken, PColCodec, PColRes, PColFps, PColKbps, PColGop, PColRecord, PColLive, PColThird };
QColor token(const char* name) { return ui::ThemeManager::instance().color(QString::fromLatin1(name)); }

// 응답 본문이 객체가 아니어도(빈 본문 · 배열) 예외 없이 빈 글자
QString field(const json& j, const char* key) {
  return j.is_object() && j.contains(key) && j[key].is_string() ? qs(j[key].get<std::string>()) : QString();
}

QLabel* muted(const QString& text, QWidget* parent, const QString& id = {}) {
  auto* l = new QLabel(text, parent);
  if (!id.isEmpty()) l->setObjectName(id);
  l->setProperty("muted", true);
  return l;
}

QLabel* strong(const QString& text, QWidget* parent, int px = m::kTextBody) {
  auto* l = new QLabel(text, parent);
  l->setFont(ui::uiFont(px, QFont::DemiBold));
  return l;
}

QWidget* divider(QWidget* parent) {
  auto* d = new QWidget(parent);
  d->setObjectName(QStringLiteral("divider"));
  d->setAttribute(Qt::WA_StyledBackground);
  d->setFixedSize(1, m::kControl - m::kSpaceSm);
  return d;
}

// 서버가 아직 주지 않는 기능을 드러내는 자리 — 화면 상태와 같은 속성을 달아 E2E 가 읽게 한다
void markPending(QWidget* w, const QString& endpoint) {
  w->setEnabled(false);
  w->setProperty("screenState", QStringLiteral("server_pending"));
  w->setToolTip(QStringLiteral("서버 준비 중 — ") + endpoint);
}

QString noteToken(NoteKind k) {
  switch (k) {
    case NoteKind::New: return QStringLiteral("okt");
    case NoteKind::Warn: return QStringLiteral("evt");
    case NoteKind::Bad: return QStringLiteral("rect");
    case NoteKind::Info: return QStringLiteral("tx2");
    case NoteKind::Registered: break;
  }
  return QStringLiteral("tx4");
}

QString markToken(StepMark mk) {
  switch (mk) {
    case StepMark::Ok: return QStringLiteral("okt");
    case StepMark::Fail: return QStringLiteral("rect");
    case StepMark::Waiting:
    case StepMark::Skipped: break;
  }
  return QStringLiteral("tx4");
}

QString markWord(StepMark mk) {
  switch (mk) {
    case StepMark::Ok: return QStringLiteral("성공");
    case StepMark::Fail: return QStringLiteral("실패");
    case StepMark::Skipped: return QStringLiteral("해당 없음");
    case StepMark::Waiting: break;
  }
  return QStringLiteral("대기");
}

QStandardItem* cell(const QString& text, const QString& color = {}) {
  auto* it = new QStandardItem(text);
  it->setEditable(false);
  if (!color.isEmpty()) it->setForeground(ui::ThemeManager::instance().color(color));
  return it;
}

QString profileLine(const Profile& p) {
  return QStringLiteral("%1 · %2fps").arg(p.codec).arg(p.fps, 0, 'g', 3);
}

}  // namespace

DiscoveryWizard::DiscoveryWizard(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("discoveryWizard"));
  setAttribute(Qt::WA_StyledBackground);
  poll_timer_.setSingleShot(true);

  auto* root = new QHBoxLayout(this);
  root->setContentsMargins(m::kSpaceXl, m::kSpaceXl + m::kSpaceXs, m::kSpaceXl, m::kSpaceXl + m::kSpaceXs);
  auto* card = new QWidget(this);
  card->setObjectName(QStringLiteral("discoveryCard"));
  card->setAttribute(Qt::WA_StyledBackground);
  card->setMaximumWidth(kCardMaxWidth);
  root->addWidget(card);

  auto* col = new QVBoxLayout(card);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildHeader());
  col->addWidget(buildSteps());
  pages_ = new QStackedWidget(card);
  pages_->addWidget(buildSearchPage());
  pages_->addWidget(buildProbePage());
  col->addWidget(pages_, 1);

  ui::kit::setThemedStyle(
      this, QStringLiteral("#discoveryWizard { background: {{bg}}; }"
                           " #discoveryCard { background: {{pn}}; border: 1px solid {{ln2}}; border-radius: %1px; }"
                           " #discoveryHead, #S8-01, #S8-02 { border-bottom: 1px solid {{ln}}; }"
                           " #S8-06, #S9-foot { border-top: 1px solid {{ln}}; }"
                           " #S9-side { background: {{tb}}; border-left: 1px solid {{ln}}; border-bottom-right-radius: %1px; }"
                           " #divider { background: {{ln2}}; }"
                           " QLabel[muted=\"true\"] { color: {{tx3}}; }"
                           " QLabel[role=\"dot\"] { border: 1px solid {{ln3}}; border-radius: %2px; color: {{tx3}}; }"
                           " QLabel[role=\"dot\"][stepState=\"on\"] { background: {{ac}}; border-color: {{ac}}; color: {{inv}}; }"
                           " QLabel[role=\"dot\"][stepState=\"done\"] { background: {{okb}}; border-color: {{ok}}; color: {{okt}}; }"
                           " QLabel[role=\"step\"] { color: {{tx3}}; }"
                           " QLabel[role=\"step\"][stepState=\"on\"] { color: {{tx}}; font-weight: 600; }"
                           " QLabel[role=\"step\"][stepState=\"done\"] { color: {{tx2}}; }"
                           " QLabel[role=\"sep\"] { background: {{ln3}}; }"
                           " #S8-02-modes { background: {{bg}}; border: 1px solid {{ln2}}; border-radius: %3px; }"
                           " QLabel[role=\"chip\"] { color: {{tx2}}; border: 1px solid {{ln2}}; border-radius: 10px; padding: 1px 9px; }"
                           " #S9-02 { background: {{bb}}; border: 1px solid {{bl}}; border-radius: %3px; }"
                           " #S9-04-gop, #S9-04-time { background: {{wb}}; border: 1px solid {{wl}}; border-radius: %4px; }"
                           " QLabel[role=\"card\"] { border: 1px solid {{ln2}}; border-radius: %3px; padding: 6px 10px; }"
                           " QLabel[role=\"warn\"] { color: {{evt}}; font-weight: 600; }"
                           " QLabel[role=\"bad\"] { color: {{rect}}; font-weight: 600; }"
                           " #S9-06 { color: {{ac}}; text-decoration: underline; border: 0; background: transparent; }")
                .arg(m::kRadiusXl)
                .arg(kStepDot / 2)
                .arg(m::kRadiusMd)
                .arg(m::kRadiusLg));

  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] {
    refreshResults();
    refreshProbe();
  });
  reset();
}

// ---- 머리 · 단계 ----

QWidget* DiscoveryWizard::buildHeader() {
  auto* head = new QWidget(this);
  head->setObjectName(QStringLiteral("discoveryHead"));
  head->setAttribute(Qt::WA_StyledBackground);
  auto* box = new QHBoxLayout(head);
  box->setContentsMargins(m::kSpaceXl, m::kSpaceLg, m::kSpaceXl, m::kSpaceLg);
  box->setSpacing(m::kSpaceMd);
  box->addWidget(strong(QStringLiteral("카메라 추가"), head, m::kTextMd));
  box->addWidget(new ui::HelpButton(
      QStringLiteral("카메라 추가"),
      QStringLiteral("서버가 카메라를 찾고, 고른 카메라를 조사 · 배치 · 녹화 설정까지 차례로 진행합니다."),
      QStringLiteral("권한 camera.discover 가 필요하고, 등록에는 camera.manage 가 필요합니다. 열기: 설정 › 카메라 추가 또는 "
                     "Ctrl+Shift+D. 마법사를 중간에 닫아도 이미 등록한 카메라는 미배치 카메라로 남고, 녹화는 등록 즉시 "
                     "시작합니다."),
      head));
  summary_ = muted({}, head, QStringLiteral("discoverySummary"));
  box->addWidget(summary_);
  box->addStretch();
  QPushButton* close = ui::kit::ghostButton(QStringLiteral("✕"), head);
  close->setObjectName(QStringLiteral("S8-close"));
  close->setAccessibleName(QStringLiteral("닫기"));
  close->setToolTip(QStringLiteral("닫기"));
  connect(close, &QPushButton::clicked, this, &DiscoveryWizard::closeRequested);
  box->addWidget(close);
  return head;
}

QWidget* DiscoveryWizard::buildSteps() {
  auto* bar = new QWidget(this);
  bar->setObjectName(QStringLiteral("S8-01"));
  bar->setAttribute(Qt::WA_StyledBackground);
  bar->setAccessibleName(QStringLiteral("마법사 단계"));
  auto* box = new QHBoxLayout(bar);
  box->setContentsMargins(m::kSpaceXl, m::kSpaceLg, m::kSpaceXl, m::kSpaceLg);
  box->setSpacing(m::kSpaceMd);
  const QStringList names = {QStringLiteral("검색"), QStringLiteral("인증 · 기능 조사"), QStringLiteral("지역 · 그룹"),
                             QStringLiteral("녹화 설정"), QStringLiteral("완료")};
  for (int i = 0; i < names.size(); ++i) {
    auto* dot = new QLabel(QString::number(i + 1), bar);
    dot->setProperty("role", QStringLiteral("dot"));
    dot->setAlignment(Qt::AlignCenter);
    dot->setFixedSize(kStepDot, kStepDot);
    dot->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
    auto* label = new QLabel(names[i], bar);
    label->setObjectName(QStringLiteral("S8-01-%1").arg(i + 1));
    label->setProperty("role", QStringLiteral("step"));
    box->addWidget(dot);
    box->addWidget(label);
    step_dots_.push_back(dot);
    step_labels_.push_back(label);
    if (i + 1 < names.size()) {
      auto* sep = new QLabel(bar);
      sep->setProperty("role", QStringLiteral("sep"));
      sep->setFixedSize(28, 1);
      box->addWidget(sep);
    }
  }
  box->addWidget(new ui::HelpButton(
      QStringLiteral("마법사 단계"), QStringLiteral("검색 → 인증 · 기능 조사 → 지역 · 그룹 → 녹화 설정 → 완료 순서로 진행합니다."),
      QStringLiteral("기능 조사 단계의 [다음] 에서 카메라를 서버에 등록하고 지역 · 그룹 화면으로 넘어갑니다. 중간에 닫아도 등록한 "
                     "카메라는 미배치로 남습니다."),
      bar));
  box->addStretch();
  return bar;
}

void DiscoveryWizard::refreshStepBar() {
  const int cur = step_ == Step::Search ? 1 : 2;
  for (size_t i = 0; i < step_dots_.size(); ++i) {
    const int n = static_cast<int>(i) + 1;
    const QString state = n < cur ? QStringLiteral("done") : n == cur ? QStringLiteral("on") : QStringLiteral("todo");
    step_dots_[i]->setText(n < cur ? QStringLiteral("✓") : QString::number(n));
    for (QLabel* l : {step_dots_[i], step_labels_[i]}) {
      l->setProperty("stepState", state);
      ui::kit::repolish(l);
    }
  }
}

// ---- S8 검색 ----

QWidget* DiscoveryWizard::buildSearchPage() {
  auto* page = new QWidget(this);
  page->setObjectName(QStringLiteral("S8"));
  auto* col = new QVBoxLayout(page);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildSearchBar(page));

  auto* head = new QHBoxLayout;
  head->setContentsMargins(m::kSpaceXl, m::kSpaceLg, m::kSpaceXl, m::kSpaceMd);
  head->setSpacing(m::kSpaceMd);
  head->addWidget(strong(QStringLiteral("결과"), page));
  count_ = muted({}, page, QStringLiteral("S8-04-count"));
  head->addWidget(count_);
  head->addWidget(new ui::HelpButton(
      QStringLiteral("결과 표"),
      QStringLiteral("ONVIF 칸은 카메라가 지원하는 프로파일입니다. S 영상 · T 고급 영상 · G 엣지 녹화 · M 메타데이터."),
      QStringLiteral("Scopes 는 카메라가 스스로 알린 이름 · 위치입니다. 이미 등록된 카메라는 같은 EPR 주소나 IP · 포트로 가려내고, "
                     "기본으로 숨깁니다. 세 검색 방식의 결과는 이 표에 함께 모입니다."),
      page));
  head->addWidget(new ui::HelpButton(
      QStringLiteral("비고"), QStringLiteral("⚠ 는 등록은 되지만 확인할 것, ✕ 는 등록할 수 없는 것입니다."),
      QStringLiteral("시각 오차: 등록 때 인증 시각만 보정하고 NTP 설정을 권고합니다 — 녹화 시각은 서버 시계 기준. "
                     "Profile S 만: 이벤트 · 엣지 녹화 불가. 멀티 센서: 채널이 여럿인 카메라. 응답 없음: 주소 · 포트가 맞는지, "
                     "카메라의 ONVIF 가 켜져 있는지 확인합니다. 계정 확인 필요: 넣은 계정으로 장치 정보를 읽지 못했습니다."),
      page));
  head->addStretch();
  all_ = new QCheckBox(QStringLiteral("전체 선택"), page);
  all_->setObjectName(QStringLiteral("S8-04-all"));
  connect(all_, &QCheckBox::clicked, this, [this](bool on) {
    selected_.clear();
    if (on)
      for (const Found& f : found_)
        if (selectable(f)) selected_ << f.key;
    refreshResults();
  });
  head->addWidget(all_);
  hide_ = new QCheckBox(QStringLiteral("등록됨 숨기기"), page);
  hide_->setObjectName(QStringLiteral("S8-04-hide"));
  hide_->setChecked(hide_registered_);
  connect(hide_, &QCheckBox::toggled, this, [this](bool on) {
    hide_registered_ = on;
    refreshResults();
  });
  head->addWidget(hide_);
  col->addLayout(head);

  results_ = new QStandardItemModel(0, ResultColumns, this);
  results_->setHorizontalHeaderLabels({QString(), QStringLiteral("IP · 포트"), QStringLiteral("제조사"), QStringLiteral("모델"),
                                       QStringLiteral("MAC"), QStringLiteral("ONVIF"), QStringLiteral("Scopes"),
                                       QStringLiteral("비고")});
  result_table_ = new ui::kit::DataTable;
  result_table_->setObjectName(QStringLiteral("S8-04"));
  result_table_->setModel(results_);
  result_table_->setSortingEnabled(false);
  result_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  result_table_->horizontalHeader()->resizeSection(ColCheck, 36);
  result_table_->horizontalHeader()->resizeSection(ColAddress, 150);
  result_table_->horizontalHeader()->resizeSection(ColVendor, 130);
  result_table_->horizontalHeader()->resizeSection(ColModel, 150);
  result_table_->horizontalHeader()->resizeSection(ColMac, 150);
  result_table_->horizontalHeader()->resizeSection(ColOnvif, 90);
  result_table_->horizontalHeader()->resizeSection(ColScopes, 260);
  result_table_->verticalHeader()->setDefaultSectionSize(m::kRow + m::kSpaceMd);
  connect(results_, &QStandardItemModel::itemChanged, this, [this](QStandardItem* item) {
    if (item->column() != ColCheck) return;
    setSelected(item->data(Qt::UserRole).toString(), item->checkState() == Qt::Checked);
  });
  result_state_ = new ui::kit::ScreenState(result_table_);
  result_state_->setObjectName(QStringLiteral("S8-04-state"));
  connect(result_state_, &ui::kit::ScreenState::retryRequested, this, &DiscoveryWizard::startSearch);
  connect(result_state_, &ui::kit::ScreenState::actionRequested, this, [this] {
    // 빈 상태의 버튼: 등록된 카메라만 숨겨져 있으면 보이고, 아니면 IP 범위로
    const bool hidden = std::any_of(found_.begin(), found_.end(), [](const Found& f) { return f.kind == NoteKind::Registered; });
    if (hidden && hide_registered_)
      hide_->setChecked(false);
    else
      setMode(Mode::Range);
  });
  auto* table_box = new QHBoxLayout;
  table_box->setContentsMargins(m::kSpaceXl, 0, m::kSpaceXl, m::kSpaceMd);
  table_box->addWidget(result_state_);
  col->addLayout(table_box, 1);
  col->addWidget(buildAccount(page));
  return page;
}

QWidget* DiscoveryWizard::buildSearchBar(QWidget* parent) {
  auto* bar = new QWidget(parent);
  bar->setObjectName(QStringLiteral("S8-02"));
  bar->setAttribute(Qt::WA_StyledBackground);
  auto* box = new QHBoxLayout(bar);
  box->setContentsMargins(m::kSpaceXl, m::kSpaceLg, m::kSpaceXl, m::kSpaceLg);
  box->setSpacing(m::kSpaceMd + 2);

  auto* seg = new QWidget(bar);
  seg->setObjectName(QStringLiteral("S8-02-modes"));
  seg->setAttribute(Qt::WA_StyledBackground);
  seg->setAccessibleName(QStringLiteral("검색 방식"));
  auto* seg_box = new QHBoxLayout(seg);
  seg_box->setContentsMargins(m::kSpace2xs, m::kSpace2xs, m::kSpace2xs, m::kSpace2xs);
  seg_box->setSpacing(m::kSpace2xs);
  modes_ = new QButtonGroup(this);
  const std::pair<Mode, std::pair<const char*, QString>> modes[] = {
      {Mode::Auto, {"S8-02-auto", QStringLiteral("자동 검색")}},
      {Mode::Range, {"S8-02-range", QStringLiteral("IP 범위")}},
      {Mode::Manual, {"S8-02-manual", QStringLiteral("직접 입력")}}};
  for (const auto& [mode, def] : modes) {
    auto* b = new QToolButton(seg);
    b->setObjectName(QString::fromLatin1(def.first));
    b->setText(def.second);
    b->setCheckable(true);
    b->setFixedHeight(m::kControlSmall);
    modes_->addButton(b, static_cast<int>(mode));
    seg_box->addWidget(b);
  }
  connect(modes_, &QButtonGroup::idClicked, this, [this](int id) { setMode(static_cast<Mode>(id)); });
  box->addWidget(seg);
  box->addWidget(new ui::HelpButton(
      QStringLiteral("검색 방식"),
      QStringLiteral("자동 검색은 서버와 같은 망의 ONVIF 카메라를 3초 동안 찾습니다. 다른 대역은 IP 범위나 직접 입력을 씁니다."),
      QStringLiteral("자동 검색 = WS-Discovery(멀티캐스트 239.255.255.250:3702). IP 범위 = 각 주소의 HTTP 80 에서 "
                     "/onvif/device_service 를 조사(최대 256개, 아래 공통 계정으로). 직접 입력 = IP · 포트 하나. 세 방식의 결과는 "
                     "같은 표에 모입니다."),
      bar));

  range_box_ = new QWidget(bar);
  auto* rb = new QHBoxLayout(range_box_);
  rb->setContentsMargins(0, 0, 0, 0);
  rb->setSpacing(m::kSpaceSm);
  range_from_ = new QLineEdit(range_box_);
  range_from_->setObjectName(QStringLiteral("S8-02-from"));
  range_from_->setAccessibleName(QStringLiteral("시작 IP"));
  range_from_->setPlaceholderText(QStringLiteral("시작 IP"));
  range_from_->setFixedWidth(130);
  range_to_ = new QLineEdit(range_box_);
  range_to_->setObjectName(QStringLiteral("S8-02-to"));
  range_to_->setAccessibleName(QStringLiteral("끝 IP"));
  range_to_->setPlaceholderText(QStringLiteral("끝 IP"));
  range_to_->setFixedWidth(130);
  rb->addWidget(range_from_);
  rb->addWidget(muted(QStringLiteral("~"), range_box_));
  rb->addWidget(range_to_);
  box->addWidget(range_box_);

  manual_box_ = new QWidget(bar);
  auto* mb = new QHBoxLayout(manual_box_);
  mb->setContentsMargins(0, 0, 0, 0);
  mb->setSpacing(m::kSpaceSm);
  manual_host_ = new QLineEdit(manual_box_);
  manual_host_->setObjectName(QStringLiteral("S8-02-host"));
  manual_host_->setAccessibleName(QStringLiteral("IP"));
  manual_host_->setPlaceholderText(QStringLiteral("IP 또는 이름"));
  manual_host_->setFixedWidth(150);
  manual_port_ = new QLineEdit(QStringLiteral("80"), manual_box_);
  manual_port_->setObjectName(QStringLiteral("S8-02-port"));
  manual_port_->setAccessibleName(QStringLiteral("포트"));
  manual_port_->setValidator(new QIntValidator(1, 65535, manual_port_));
  manual_port_->setFixedWidth(70);
  mb->addWidget(manual_host_);
  mb->addWidget(manual_port_);
  box->addWidget(manual_box_);
  for (QLineEdit* e : {range_from_, range_to_, manual_host_, manual_port_})
    connect(e, &QLineEdit::returnPressed, this, &DiscoveryWizard::startSearch);

  box->addWidget(divider(bar));
  box->addWidget(new QLabel(QStringLiteral("검색 위치"), bar));
  auto* nic = new QComboBox(bar);
  nic->setObjectName(QStringLiteral("S8-03"));
  nic->setAccessibleName(QStringLiteral("검색 위치"));
  nic->addItem(QStringLiteral("서버"));
  nic->setMinimumWidth(160);
  // 서버 NIC 목록을 주는 엔드포인트가 아직 없다 — 서버의 기본 경로로만 검색한다
  markPending(nic, QStringLiteral("GET /api/v1/system/nics"));
  box->addWidget(nic);
  box->addWidget(new ui::HelpButton(
      QStringLiteral("검색 위치"), QStringLiteral("검색은 이 PC 가 아니라 서버가 합니다."),
      QStringLiteral("관제 PC 와 카메라 망이 분리된 현장이 많아, 카메라와 통신하는 것은 언제나 서버입니다. 자동 검색 신호는 "
                     "라우터를 넘지 못하므로 다른 대역은 IP 범위로 검색합니다. 서버 NIC 고르기 · '망 다름' 안내는 서버 준비 중: "
                     "GET /api/v1/system/nics"),
      bar));

  scan_ = ui::kit::secondaryButton(QStringLiteral("검색"), bar);
  scan_->setObjectName(QStringLiteral("S8-02-scan"));
  connect(scan_, &QPushButton::clicked, this, &DiscoveryWizard::startSearch);
  box->addWidget(scan_);
  stop_ = ui::kit::secondaryButton(QStringLiteral("중지"), bar);
  stop_->setObjectName(QStringLiteral("S8-02-stop"));
  connect(stop_, &QPushButton::clicked, this, &DiscoveryWizard::stopSearch);
  box->addWidget(stop_);
  box->addStretch();
  status_ = new QLabel(bar);
  status_->setObjectName(QStringLiteral("S8-02-status"));
  status_->setFont(ui::uiFont(m::kTextSm));
  box->addWidget(status_);
  return bar;
}

QWidget* DiscoveryWizard::buildAccount(QWidget* parent) {
  auto* foot = new QWidget(parent);
  foot->setObjectName(QStringLiteral("S8-06"));
  foot->setAttribute(Qt::WA_StyledBackground);
  auto* box = new QHBoxLayout(foot);
  box->setContentsMargins(m::kSpaceXl, m::kSpaceLg + 2, m::kSpaceXl, m::kSpaceLg + 2);
  box->setSpacing(m::kSpaceLg);

  auto* left = new QVBoxLayout;
  left->setSpacing(m::kSpaceSm);
  auto* title = new QHBoxLayout;
  title->setSpacing(m::kSpaceSm);
  title->addWidget(strong(QStringLiteral("카메라 계정"), foot));
  account_count_ = muted({}, foot, QStringLiteral("S8-06-count"));
  title->addWidget(account_count_);
  title->addWidget(new ui::HelpButton(
      QStringLiteral("공통 계정"),
      QStringLiteral("고른 카메라 모두에 같은 계정으로 접속합니다. 계정이 다른 카메라는 다음 단계에서 따로 입력합니다."),
      QStringLiteral("비밀번호는 서버가 암호화해 저장하고 이 PC 에는 남지 않습니다. RTSP Basic 인증은 기본으로 꺼져 있고 Digest 를 "
                     "씁니다. 인증이 실패하면 카메라 계정 잠김을 막으려고 자동으로 다시 시도하지 않습니다. Basic 허용 스위치는 "
                     "서버 준비 중: 카메라 rtsp_basic_allowed 필드"),
      foot));
  title->addStretch();
  left->addLayout(title);
  auto* fields = new QHBoxLayout;
  fields->setSpacing(m::kSpaceMd);
  fields->addWidget(new QLabel(QStringLiteral("사용자"), foot));
  user_ = new QLineEdit(foot);
  user_->setObjectName(QStringLiteral("S8-06-user"));
  user_->setAccessibleName(QStringLiteral("카메라 사용자"));
  user_->setFixedWidth(150);
  fields->addWidget(user_);
  fields->addWidget(new QLabel(QStringLiteral("비밀번호"), foot));
  password_ = new QLineEdit(foot);
  password_->setObjectName(QStringLiteral("S8-06-password"));
  password_->setAccessibleName(QStringLiteral("카메라 비밀번호"));
  password_->setEchoMode(QLineEdit::Password);
  password_->setFixedWidth(170);
  fields->addWidget(password_);
  fields->addWidget(divider(foot));
  auto* basic = new QCheckBox(QStringLiteral("Basic 허용 · 꺼짐 · Digest"), foot);
  basic->setObjectName(QStringLiteral("S8-06-basic"));
  basic->setAccessibleName(QStringLiteral("RTSP Basic 인증 허용"));
  markPending(basic, QStringLiteral("카메라 rtsp_basic_allowed 필드"));
  fields->addWidget(basic);
  left->addLayout(fields);
  box->addLayout(left);
  box->addStretch();

  QPushButton* cancel = ui::kit::ghostButton(QStringLiteral("취소"), foot);
  cancel->setObjectName(QStringLiteral("S8-cancel"));
  connect(cancel, &QPushButton::clicked, this, &DiscoveryWizard::closeRequested);
  box->addWidget(cancel, 0, Qt::AlignBottom);
  next_ = ui::kit::primaryButton(QStringLiteral("다음: 기능 조사"), foot);
  next_->setObjectName(QStringLiteral("S8-next"));
  connect(next_, &QPushButton::clicked, this, &DiscoveryWizard::goProbe);
  box->addWidget(next_, 0, Qt::AlignBottom);
  return foot;
}

void DiscoveryWizard::setMode(Mode mode) {
  if (mode_ != mode && status_->property("scanPhase").toString() == QLatin1String("running")) stopSearch();
  mode_ = mode;
  if (QAbstractButton* b = modes_->button(static_cast<int>(mode))) b->setChecked(true);
  range_box_->setVisible(mode == Mode::Range);
  manual_box_->setVisible(mode == Mode::Manual);
  if (mode == Mode::Range)
    range_from_->setFocus();
  else if (mode == Mode::Manual)
    manual_host_->setFocus();
}

void DiscoveryWizard::setPhase(const QString& phase, const QString& text) {
  const bool running = phase == QLatin1String("running");
  status_->setProperty("scanPhase", phase);
  status_->setText(text);
  scan_->setVisible(!running);
  scan_->setText(searched_ ? QStringLiteral("다시 검색") : QStringLiteral("검색"));
  stop_->setVisible(running);
}

void DiscoveryWizard::loadCameras(std::function<void()> then) {
  QPointer<DiscoveryWizard> self(this);
  deps_.rest->get(QStringLiteral("/api/v1/cameras"), [self, then = std::move(then)](net::ApiResult r) {
    if (!self) return;
    // 목록을 못 받아도 검색은 한다 — 등록 여부는 서버가 붙여 주는 camera_id 로만 가린다
    if (r.ok && r.body.is_array()) self->cameras_ = r.body;
    then();
  });
}

void DiscoveryWizard::startSearch() {
  if (!deps_.rest) return;
  poll_timer_.stop();
  const int gen = ++generation_;
  range_queue_.clear();
  range_inflight_ = 0;

  if (mode_ == Mode::Range) {
    auto list = expandRange(range_from_->text(), range_to_->text());
    if (!list) {
      emit notice(QStringLiteral("IP 범위를 확인하세요 — 시작 ≤ 끝, 한 번에 최대 %1개").arg(kMaxRange));
      return;
    }
    searched_ = true;
    range_queue_ = *list;
    setPhase(QStringLiteral("running"), QStringLiteral("조사 중 0 / %1").arg(range_queue_.size()));
    status_->setProperty("rangeTotal", range_queue_.size());
    loadCameras([this, gen] {
      if (gen != generation_) return;
      for (int i = 0; i < kRangeParallel; ++i) probeNextRange(gen);
    });
    return;
  }
  if (mode_ == Mode::Manual) {
    const QString host = manual_host_->text().trimmed();
    const int port = manual_port_->text().toInt();
    if (host.isEmpty() || port <= 0 || port > 65535) {
      emit notice(QStringLiteral("IP 와 포트(1~65535)를 넣으세요"));
      manual_host_->setFocus();
      return;
    }
    searched_ = true;
    setPhase(QStringLiteral("running"), QStringLiteral("조사 중 %1:%2").arg(host).arg(port));
    loadCameras([this, gen, host, port] {
      if (gen == generation_) probeHost(host, port, gen, true);
    });
    return;
  }

  searched_ = true;
  setPhase(QStringLiteral("running"), QStringLiteral("검색 중 0.0 / %1초").arg(kScanTimeoutMs / 1000.0, 0, 'f', 1));
  loadCameras([this, gen] {
    if (gen != generation_) return;
    const qint64 started = QDateTime::currentMSecsSinceEpoch();
    QPointer<DiscoveryWizard> self(this);
    deps_.rest->post(QStringLiteral("/api/v1/discovery/scan"), json{{"timeout_ms", kScanTimeoutMs}},
                     [self, gen, started](net::ApiResult r) {
                       if (!self || gen != self->generation_) return;
                       const QString id = r.ok ? field(r.body, "scan_id") : QString();
                       if (id.isEmpty()) {
                         self->failSearch(r);
                         return;
                       }
                       self->pollScan(id, gen, started);
                     });
  });
}

void DiscoveryWizard::pollScan(const QString& scan_id, int generation, qint64 started_ms) {
  poll_timer_.disconnect();
  connect(&poll_timer_, &QTimer::timeout, this, [this, scan_id, generation, started_ms] {
    if (generation != generation_) return;
    QPointer<DiscoveryWizard> self(this);
    deps_.rest->get(QStringLiteral("/api/v1/discovery/") + scan_id, [self, scan_id, generation, started_ms](net::ApiResult r) {
      if (!self || generation != self->generation_) return;
      if (!r.ok) {
        self->failSearch(r);
        return;
      }
      if (field(r.body, "state") == QLatin1String("done")) return self->finishScan(r, generation);
      const double sec = (QDateTime::currentMSecsSinceEpoch() - started_ms) / 1000.0;
      self->setPhase(QStringLiteral("running"), QStringLiteral("검색 중 %1 / %2초")
                                                    .arg(std::min(sec, kScanTimeoutMs / 1000.0), 0, 'f', 1)
                                                    .arg(kScanTimeoutMs / 1000.0, 0, 'f', 1));
      self->pollScan(scan_id, generation, started_ms);
    });
  });
  poll_timer_.start(deps_.poll_ms);
}

void DiscoveryWizard::finishScan(const net::ApiResult& result, int generation) {
  if (generation != generation_) return;
  std::vector<Found> rows = parseScan(result.body);
  markRegistered(rows, cameras_);
  int fresh = 0, registered = 0;
  for (Found& f : rows) {
    noteFor(f, cameras_);
    ++(f.kind == NoteKind::Registered ? registered : fresh);
    mergeFound(found_, std::move(f));
  }
  setPhase(QStringLiteral("done"), QStringLiteral("✓ 완료 %1초 · 응답 %2 (신규 %3 · 등록됨 %4)")
                                       .arg(kScanTimeoutMs / 1000.0, 0, 'f', 1)
                                       .arg(fresh + registered)
                                       .arg(fresh)
                                       .arg(registered));
  refreshResults();
}

void DiscoveryWizard::probeNextRange(int generation) {
  if (generation != generation_) return;
  if (range_queue_.isEmpty()) {
    if (range_inflight_ == 0) {
      const auto n = std::count_if(found_.begin(), found_.end(), [](const Found& f) { return !f.probe.is_null(); });
      setPhase(QStringLiteral("done"), QStringLiteral("✓ 완료 · 응답 %1").arg(n));
      refreshResults();
    }
    return;
  }
  ++range_inflight_;
  probeHost(range_queue_.takeFirst(), 80, generation, false);
}

void DiscoveryWizard::probeHost(const QString& host, int port, int generation, bool keep_unreached) {
  QPointer<DiscoveryWizard> self(this);
  json body = {{"host", ss(host)}, {"port", port}, {"username", ss(user_->text())}, {"password", ss(password_->text())}};
  deps_.rest->post(QStringLiteral("/api/v1/discovery/probe"), body,
                   [self, host, port, generation, keep_unreached](net::ApiResult r) {
                     if (!self || generation != self->generation_) return;
                     const Probe p = ui::kit::classifyProbe(r);
                     if (p == Probe::ServerPending || p == Probe::NoPermission) {
                       self->failSearch(r);
                       return;
                     }
                     // 요청이 실패(시간 초과 · 서버 오류)한 주소는 단계가 없는 조사로 둔다 — 비고가 "응답 없음"이 된다
                     const json probe = r.ok && r.body.is_object() ? r.body : json{{"probe_state", "failed"}, {"steps", json::array()}};
                     Found f = fromProbe(host, port, probe);
                     if (keep_unreached || reached(probe)) {
                       mergeFound(self->found_, std::move(f));
                       // 합친 줄은 자동 검색이 준 EPR · camera_id 를 이어받으므로 합친 뒤에 등록 여부 · 비고를 다시 정한다
                       markRegistered(self->found_, self->cameras_);
                       for (Found& row : self->found_) noteFor(row, self->cameras_);
                     }
                     if (keep_unreached) {
                       self->setPhase(QStringLiteral("done"), QStringLiteral("✓ 완료 %1:%2").arg(host).arg(port));
                       self->refreshResults();
                       return;
                     }
                     --self->range_inflight_;
                     const int total = self->status_->property("rangeTotal").toInt();
                     const int done = total - static_cast<int>(self->range_queue_.size()) - self->range_inflight_;
                     self->setPhase(QStringLiteral("running"), QStringLiteral("조사 중 %1 / %2").arg(done).arg(total));
                     self->refreshResults();
                     self->probeNextRange(generation);
                   });
}

bool DiscoveryWizard::failSearch(const net::ApiResult& result) {
  ++generation_;
  range_queue_.clear();
  range_inflight_ = 0;
  setPhase(QStringLiteral("idle"), QStringLiteral("검색하지 못했습니다"));
  ui::kit::applyProbe(result_state_, ui::kit::classifyProbe(result), result, {kScanEndpoint, kProbeEndpoint}, kPermission);
  return true;
}

void DiscoveryWizard::stopSearch() {
  ++generation_;
  poll_timer_.stop();
  range_queue_.clear();
  range_inflight_ = 0;
  setPhase(QStringLiteral("done"), QStringLiteral("중지 · 결과 %1").arg(found_.size()));
  refreshResults();
}

QStringList DiscoveryWizard::selectedKeys() const { return selected_; }

void DiscoveryWizard::setSelected(const QString& key, bool on) {
  auto it = std::find_if(found_.begin(), found_.end(), [&](const Found& f) { return f.key == key; });
  if (it == found_.end() || !selectable(*it)) return;
  if (on && !selected_.contains(key)) selected_ << key;
  if (!on) selected_.removeAll(key);
  refreshSelection();
}

void DiscoveryWizard::refreshResults() {
  if (!results_) return;
  // 사라진 줄 · 고를 수 없게 된 줄의 선택은 뺀다
  selected_.erase(std::remove_if(selected_.begin(), selected_.end(),
                                 [this](const QString& k) {
                                   auto it = std::find_if(found_.begin(), found_.end(), [&](const Found& f) { return f.key == k; });
                                   return it == found_.end() || !selectable(*it);
                                 }),
                  selected_.end());
  // 모델 신호는 막지 않는다 — 막으면 뷰가 새 줄을 모른다. 항목은 다 만든 뒤 넣으므로 itemChanged 는 나지 않는다.
  results_->removeRows(0, results_->rowCount());
  int hidden = 0;
  for (const Found& f : found_) {
    if (hide_registered_ && f.kind == NoteKind::Registered) {
      ++hidden;
      continue;
    }
    const QString dim = f.kind == NoteKind::Registered ? QStringLiteral("tx4") : QString();
    auto* check = cell({});
    check->setData(f.key, Qt::UserRole);
    if (selectable(f)) {
      check->setCheckable(true);
      check->setCheckState(selected_.contains(f.key) ? Qt::Checked : Qt::Unchecked);
      check->setAccessibleText(hostPort(f) + QStringLiteral(" 선택"));
    } else {
      check->setText(QStringLiteral("—"));
      check->setForeground(token("tx4"));
    }
    const auto orDash = [](const QString& s) { return s.isEmpty() ? QStringLiteral("—") : s; };
    QList<QStandardItem*> row{check,
                              cell(hostPort(f), dim),
                              cell(orDash(f.vendor), dim),
                              cell(orDash(f.model), dim),
                              cell(orDash(f.mac), dim.isEmpty() ? QStringLiteral("tx3") : dim),
                              cell(f.profiles.join(QLatin1Char(' ')), dim.isEmpty() ? QStringLiteral("tx2") : dim),
                              cell(f.scopes.isEmpty() ? QStringLiteral("(없음)") : f.scopes, dim.isEmpty() ? QStringLiteral("tx2") : dim),
                              cell(f.note, noteToken(f.kind))};
    row[ColAddress]->setFont(ui::uiFont(m::kTextSm));
    row[ColNote]->setData(static_cast<int>(f.kind), Qt::UserRole + 1);
    results_->appendRow(row);
  }
  const int shown = results_->rowCount();
  count_->setText(hidden > 0 ? QStringLiteral("%1 표시 · 등록됨 %2 숨김").arg(shown).arg(hidden) : QStringLiteral("%1대").arg(shown));
  count_->setProperty("shown", shown);
  count_->setProperty("hidden", hidden);
  result_table_->viewport()->update();

  const QString phase = status_->property("scanPhase").toString();
  if (shown > 0) {
    result_state_->showReady();
  } else if (phase == QLatin1String("running")) {
    result_state_->showLoading(QStringLiteral("응답 기다리는 중…"));
  } else if (!searched_) {
    result_state_->showEmpty(QStringLiteral("검색 방식을 고르고 [검색]을 누르세요"),
                             QStringLiteral("자동 검색은 서버와 같은 망의 ONVIF 카메라를 찾습니다"));
  } else if (hidden > 0) {
    result_state_->showEmpty(QStringLiteral("새 카메라가 없습니다"),
                             QStringLiteral("응답한 %1대는 모두 이미 등록되어 있습니다").arg(hidden), QStringLiteral("등록됨 보이기"));
  } else {
    result_state_->showEmpty(QStringLiteral("응답한 카메라가 없습니다"),
                             QStringLiteral("스위치가 멀티캐스트를 막았거나 카메라가 다른 대역일 수 있습니다"),
                             QStringLiteral("IP 범위로 검색"));
  }
  refreshSelection();
}

void DiscoveryWizard::refreshSelection() {
  const int n = static_cast<int>(selected_.size());
  account_count_->setText(QStringLiteral("· 선택 %1대").arg(n));
  next_->setEnabled(n > 0);
  next_->setText(n > 0 ? QStringLiteral("다음: 기능 조사 · %1대").arg(n) : QStringLiteral("다음: 기능 조사"));
  next_->setToolTip(n > 0 ? QString() : QStringLiteral("카메라를 하나 이상 고르세요"));
  const int can = static_cast<int>(std::count_if(found_.begin(), found_.end(), [](const Found& f) { return selectable(f); }));
  const QSignalBlocker block(all_);
  all_->setEnabled(can > 0);
  all_->setChecked(can > 0 && n == can);
}

// ---- S9 기능 조사 ----

QWidget* DiscoveryWizard::buildProbePage() {
  auto* page = new QWidget(this);
  page->setObjectName(QStringLiteral("S9"));
  auto* outer = new QVBoxLayout(page);
  outer->setContentsMargins(0, 0, 0, 0);
  outer->setSpacing(0);
  auto* body = new QHBoxLayout;
  body->setSpacing(0);
  outer->addLayout(body, 1);

  auto* main = new QWidget(page);
  auto* col = new QVBoxLayout(main);
  col->setContentsMargins(m::kSpaceXl, m::kSpaceLg + 2, m::kSpaceXl, m::kSpaceLg + 2);
  col->setSpacing(m::kSpaceLg);
  body->addWidget(main, 1);

  auto* head = new QHBoxLayout;
  head->setSpacing(m::kSpaceMd);
  head->addWidget(strong(QStringLiteral("조사 단계"), main));
  head->addWidget(new ui::HelpButton(
      QStringLiteral("조사 단계"), QStringLiteral("서버가 카메라마다 ONVIF 10단계를 차례로 묻습니다."),
      QStringLiteral("✓ 성공 · ✕ 실패 · · 대기 · — 해당 없음. 1 시각 · 2 장치 · 3 서비스 · 4 미디어 · 5 인코더 옵션 · 6 PTZ · "
                     "7 영상 · 8 이벤트 · 9 IO · 10 녹화(Profile G). 칸에 마우스를 올리면 실패 원인이 보입니다. 카메라 줄을 "
                     "고르면 아래에 그 카메라의 프로파일 · 권고 · 기능이 나옵니다. 단계별 진행 · 걸린 ms 는 서버 준비 중"
                     "(등록 전 조사의 진행 폴링)."),
      main));
  head->addStretch();
  QPushButton* again = ui::kit::ghostButton(QStringLiteral("재조사"), main);
  again->setObjectName(QStringLiteral("S9-01-reprobe"));
  again->setToolTip(QStringLiteral("고른 카메라를 처음부터 다시 조사"));
  connect(again, &QPushButton::clicked, this, [this] { reprobe(current_); });
  head->addWidget(again);
  col->addLayout(head);

  probe_rows_ = new QStandardItemModel(0, kStepCount + 2, this);
  QStringList labels{QStringLiteral("카메라")};
  for (int i = 0; i < kStepCount; ++i) labels << QStringLiteral("%1\n%2").arg(i + 1).arg(stepName(i));
  labels << QStringLiteral("상태");
  probe_rows_->setHorizontalHeaderLabels(labels);
  probe_table_ = new ui::kit::DataTable(main);
  probe_table_->setObjectName(QStringLiteral("S9-01"));
  probe_table_->setModel(probe_rows_);
  probe_table_->setSortingEnabled(false);
  probe_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  probe_table_->verticalHeader()->setDefaultSectionSize(kProbeRow);
  // 1540px 창에서도 상태 칸까지 가로 굴림 없이 보이게 단계 칸은 좁게(표시는 기호 하나)
  probe_table_->horizontalHeader()->setFixedHeight(kProbeRow - m::kSpaceXs);  // 번호 · 단계 이름 두 줄
  probe_table_->horizontalHeader()->setDefaultAlignment(Qt::AlignCenter);
  probe_table_->horizontalHeader()->resizeSection(0, 160);
  for (int i = 1; i <= kStepCount; ++i) probe_table_->horizontalHeader()->resizeSection(i, 46);
  connect(probe_table_->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
          [this](const QModelIndex& cur) {
            if (cur.isValid() && cur.row() != current_) setCurrentTarget(cur.row());
          });
  col->addWidget(probe_table_, 2);

  // 인증 실패 — 자동으로 다시 시도하지 않고 사람의 입력을 기다린다
  auth_ = new QWidget(main);
  auth_->setObjectName(QStringLiteral("S9-02"));
  auth_->setAttribute(Qt::WA_StyledBackground);
  auto* ab = new QHBoxLayout(auth_);
  ab->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
  ab->setSpacing(m::kSpaceMd + 2);
  auto* fail = new QLabel(QStringLiteral("✕ 인증 실패"), auth_);
  fail->setProperty("role", QStringLiteral("bad"));
  ab->addWidget(fail);
  auth_target_ = new QLabel(auth_);
  auth_target_->setObjectName(QStringLiteral("S9-02-target"));
  ab->addWidget(auth_target_);
  auto* stop_chip = new QLabel(QStringLiteral("401 · 재시도 멈춤"), auth_);
  stop_chip->setProperty("role", QStringLiteral("chip"));
  ab->addWidget(stop_chip);
  ab->addWidget(new ui::HelpButton(
      QStringLiteral("인증 실패"), QStringLiteral("계정이 맞지 않아 조사를 멈췄습니다. 계정을 다시 넣고 다시 조사하세요."),
      QStringLiteral("잘못된 비밀번호로 계속 붙으면 카메라가 계정을 잠급니다(보통 5회 실패 시 30분). 그래서 자동으로 다시 시도하지 "
                     "않습니다. 계정을 모르면 [배치만] 으로 접속 정보만 등록하고 나중에 카메라 설정에서 계정을 넣습니다."),
      auth_));
  ab->addStretch();
  ab->addWidget(new QLabel(QStringLiteral("사용자"), auth_));
  auth_user_ = new QLineEdit(auth_);
  auth_user_->setObjectName(QStringLiteral("S9-02-user"));
  auth_user_->setAccessibleName(QStringLiteral("이 카메라의 사용자"));
  auth_user_->setFixedWidth(110);
  ab->addWidget(auth_user_);
  ab->addWidget(new QLabel(QStringLiteral("비밀번호"), auth_));
  auth_password_ = new QLineEdit(auth_);
  auth_password_->setObjectName(QStringLiteral("S9-02-password"));
  auth_password_->setAccessibleName(QStringLiteral("이 카메라의 비밀번호"));
  auth_password_->setEchoMode(QLineEdit::Password);
  auth_password_->setFixedWidth(130);
  ab->addWidget(auth_password_);
  QPushButton* retry = ui::kit::secondaryButton(QStringLiteral("다시 조사"), auth_);
  retry->setObjectName(QStringLiteral("S9-02-retry"));
  connect(retry, &QPushButton::clicked, this, [this] {
    const int i = auth_->property("target").toInt();
    if (i < 0 || i >= static_cast<int>(targets_.size())) return;
    targets_[i].user = auth_user_->text();
    targets_[i].password = auth_password_->text();
    auth_password_->clear();
    reprobe(i);
  });
  ab->addWidget(retry);
  QPushButton* place = ui::kit::ghostButton(QStringLiteral("배치만"), auth_);
  place->setObjectName(QStringLiteral("S9-02-place"));
  connect(place, &QPushButton::clicked, this, [this] {
    const int i = auth_->property("target").toInt();
    if (i < 0 || i >= static_cast<int>(targets_.size())) return;
    targets_[i].place_only = true;
    refreshProbe();
  });
  ab->addWidget(place);
  col->addWidget(auth_);

  auto* lhead = new QHBoxLayout;
  lhead->setSpacing(m::kSpaceMd);
  auto* ltitle = strong(QStringLiteral("프로파일 사다리"), main);
  ltitle->setObjectName(QStringLiteral("S9-03"));
  lhead->addWidget(ltitle);
  ladder_camera_ = new QLabel(main);
  ladder_camera_->setObjectName(QStringLiteral("S9-03-camera"));
  ladder_camera_->setProperty("role", QStringLiteral("chip"));
  lhead->addWidget(ladder_camera_);
  lhead->addWidget(new ui::HelpButton(
      QStringLiteral("프로파일 사다리"),
      QStringLiteral("녹화 채널은 항상 받고, 라이브는 타일 크기에 맞춰 사다리에서 고릅니다. 자동 표시는 서버가 고른 값입니다."),
      QStringLiteral("녹화 · 라이브 칸을 눌러 바꿉니다. 자동 규칙: 녹화 = 해상도 최대(같으면 H.265 우선) · 라이브 = 너비 1280 "
                     "이하 중 최대. MJPEG 은 사다리에 넣지 않습니다. 3단계(큰 타일 · 전체 화면용)는 서버 준비 중: 카메라 "
                     "third_profile 필드"),
      main));
  lhead->addStretch();
  sessions_ = muted({}, main, QStringLiteral("S9-03-sessions"));
  lhead->addWidget(sessions_);
  col->addLayout(lhead);

  auto* cards = new QHBoxLayout;
  cards->setSpacing(m::kSpaceMd);
  record_card_ = new QLabel(main);
  record_card_->setObjectName(QStringLiteral("S9-03-record"));
  live_card_ = new QLabel(main);
  live_card_->setObjectName(QStringLiteral("S9-03-live"));
  auto* third = new QLabel(QStringLiteral("3단계 · 시청 중\n—\n서버 준비 중"), main);
  third->setObjectName(QStringLiteral("S9-03-third"));
  markPending(third, QStringLiteral("카메라 third_profile 필드"));
  for (QLabel* c : {record_card_, live_card_, third}) {
    c->setProperty("role", QStringLiteral("card"));
    c->setFont(ui::uiFont(m::kTextSm));
    cards->addWidget(c, 1);
  }
  col->addLayout(cards);

  profile_rows_ = new QStandardItemModel(0, PColThird + 1, this);
  profile_rows_->setHorizontalHeaderLabels({QStringLiteral("토큰"), QStringLiteral("코덱"), QStringLiteral("해상도"),
                                            QStringLiteral("fps"), QStringLiteral("비트레이트"), QStringLiteral("GOP"),
                                            QStringLiteral("녹화"), QStringLiteral("라이브"), QStringLiteral("3단계")});
  profile_table_ = new ui::kit::DataTable;
  profile_table_->setObjectName(QStringLiteral("S9-03-table"));
  profile_table_->setModel(profile_rows_);
  profile_table_->setSortingEnabled(false);
  profile_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  profile_table_->setNumericColumn(PColFps);
  profile_table_->setNumericColumn(PColKbps);
  profile_table_->horizontalHeader()->setDefaultSectionSize(64);
  profile_table_->horizontalHeader()->resizeSection(PColToken, 120);
  profile_table_->horizontalHeader()->resizeSection(PColRes, 90);
  profile_table_->horizontalHeader()->resizeSection(PColKbps, 96);
  profile_table_->horizontalHeader()->resizeSection(PColGop, 90);
  // 녹화 · 라이브 칸은 라디오처럼 — 누른 칸의 프로파일을 그 역할로 고른다
  const auto pick = [this](const QModelIndex& index) {
    if (!index.isValid() || (index.column() != PColRecord && index.column() != PColLive)) return;
    const QModelIndex tok = profile_rows_->index(index.row(), PColToken);
    if (!profile_rows_->data(tok, Qt::UserRole).toBool()) return;  // MJPEG
    pickProfile(profile_rows_->data(tok).toString(), index.column() == PColRecord);
  };
  connect(profile_table_, &QAbstractItemView::clicked, this, pick);
  connect(profile_table_, &QAbstractItemView::activated, this, pick);
  ladder_state_ = new ui::kit::ScreenState(profile_table_);
  ladder_state_->setObjectName(QStringLiteral("S9-03-state"));
  col->addWidget(ladder_state_, 3);

  body->addWidget(buildSide(page));

  auto* foot = new QWidget(page);
  foot->setObjectName(QStringLiteral("S9-foot"));
  foot->setAttribute(Qt::WA_StyledBackground);
  auto* fb = new QHBoxLayout(foot);
  fb->setContentsMargins(m::kSpaceXl, m::kSpaceLg + 2, m::kSpaceXl, m::kSpaceLg + 2);
  fb->setSpacing(m::kSpaceLg);
  QPushButton* back = ui::kit::ghostButton(QStringLiteral("이전"), foot);
  back->setObjectName(QStringLiteral("S9-back"));
  connect(back, &QPushButton::clicked, this, &DiscoveryWizard::goSearch);
  fb->addWidget(back);
  fb->addStretch();
  probe_note_ = muted({}, foot, QStringLiteral("S9-note"));
  fb->addWidget(probe_note_);
  register_ = ui::kit::primaryButton(QStringLiteral("다음: 지역 · 그룹"), foot);
  register_->setObjectName(QStringLiteral("S9-next"));
  register_->setToolTip(QStringLiteral("카메라를 서버에 등록하고 지역 · 그룹 배치로"));
  connect(register_, &QPushButton::clicked, this, &DiscoveryWizard::registerAll);
  fb->addWidget(register_);
  outer->addWidget(foot);
  return page;
}

QWidget* DiscoveryWizard::buildSide(QWidget* parent) {
  auto* side = new QWidget(parent);
  side->setObjectName(QStringLiteral("S9-side"));
  side->setAttribute(Qt::WA_StyledBackground);
  side->setFixedWidth(kSideWidth);
  auto* col = new QVBoxLayout(side);
  col->setContentsMargins(m::kSpaceXl, m::kSpaceLg + 2, m::kSpaceXl, m::kSpaceLg + 2);
  col->setSpacing(m::kSpaceLg);

  auto* head = new QHBoxLayout;
  head->setSpacing(m::kSpaceMd);
  auto* title = strong(QStringLiteral("권고"), side);
  title->setObjectName(QStringLiteral("S9-04"));
  head->addWidget(title);
  rec_camera_ = muted({}, side, QStringLiteral("S9-04-camera"));
  head->addWidget(rec_camera_, 1);
  head->addWidget(new ui::HelpButton(
      QStringLiteral("권고"), QStringLiteral("조사 결과에서 녹화 품질에 영향을 주는 설정을 찾아 알려 줍니다."),
      QStringLiteral("그대로 두어도 등록과 녹화는 됩니다. [카메라에 적용] 은 서버 준비 중: ONVIF SetVideoEncoderConfiguration · "
                     "SetNTP 를 부르는 카메라 설정 엔드포인트"),
      side));
  col->addLayout(head);

  const auto recCard = [this, side](const QString& id, const QString& name, QLabel** text, const QString& apply) {
    auto* card = new QWidget(side);
    card->setObjectName(id);
    card->setAttribute(Qt::WA_StyledBackground);
    auto* v = new QVBoxLayout(card);
    v->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
    v->setSpacing(m::kSpaceMd);
    auto* top = new QHBoxLayout;
    top->setSpacing(m::kSpaceSm);
    auto* mark = new QLabel(QStringLiteral("⚠ ") + name, card);
    mark->setProperty("role", QStringLiteral("warn"));
    top->addWidget(mark);
    *text = new QLabel(card);
    (*text)->setObjectName(id + QStringLiteral("-text"));
    top->addWidget(*text, 1);
    v->addLayout(top);
    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(m::kSpaceSm);
    QPushButton* go = ui::kit::primaryButton(apply, card);
    go->setObjectName(id + QStringLiteral("-apply"));
    markPending(go, id.endsWith(QLatin1String("gop")) ? QStringLiteral("ONVIF SetVideoEncoderConfiguration 엔드포인트")
                                                       : QStringLiteral("ONVIF SetNTP 엔드포인트"));
    QPushButton* keep = ui::kit::ghostButton(QStringLiteral("그대로 두기"), card);
    keep->setObjectName(id + QStringLiteral("-keep"));
    const QString kind = id.endsWith(QLatin1String("gop")) ? QStringLiteral("gop") : QStringLiteral("time");
    connect(keep, &QPushButton::clicked, this, [this, kind] {
      if (current_ < 0 || current_ >= static_cast<int>(targets_.size())) return;
      kept_ << targets_[current_].found.key + QLatin1Char('/') + kind;
      refreshTargetDetail();
    });
    buttons->addWidget(go);
    buttons->addWidget(keep);
    buttons->addStretch();
    v->addLayout(buttons);
    return card;
  };
  gop_card_ = recCard(QStringLiteral("S9-04-gop"), QStringLiteral("GOP"), &gop_text_, QStringLiteral("카메라에 적용"));
  time_card_ = recCard(QStringLiteral("S9-04-time"), QStringLiteral("시각"), &time_text_, QStringLiteral("NTP 를 서버로"));
  col->addWidget(gop_card_);
  col->addWidget(time_card_);
  no_rec_ = muted(QStringLiteral("권고 없음"), side, QStringLiteral("S9-04-none"));
  col->addWidget(no_rec_);

  auto* fhead = new QHBoxLayout;
  fhead->setSpacing(m::kSpaceMd);
  auto* ftitle = strong(QStringLiteral("기능 요약"), side);
  ftitle->setObjectName(QStringLiteral("S9-05"));
  fhead->addWidget(ftitle);
  fhead->addWidget(new ui::HelpButton(
      QStringLiteral("기능 요약"), QStringLiteral("조사로 알아낸 카메라 기능입니다. 등록하면 카메라 정보로 저장됩니다."),
      QStringLiteral("오디오는 들어오더라도 녹음은 기본으로 잠겨 있습니다(녹화 설정에서 켭니다). 엣지 녹화 = Profile G 의 녹화 · "
                     "검색 · 재생 서비스가 모두 있어 끊긴 구간을 카메라에서 받아 올 수 있음."),
      side));
  fhead->addStretch();
  col->addLayout(fhead);
  features_ = new QWidget(side);
  features_->setObjectName(QStringLiteral("S9-05-list"));
  auto* grid = new QGridLayout(features_);
  grid->setContentsMargins(0, 0, 0, 0);
  grid->setHorizontalSpacing(m::kSpaceLg);
  grid->setVerticalSpacing(m::kSpaceSm);
  grid->setColumnMinimumWidth(0, 70);
  grid->setColumnStretch(1, 1);
  col->addWidget(features_);

  raw_ = new QPushButton(QStringLiteral("조사 원본 JSON"), side);
  raw_->setObjectName(QStringLiteral("S9-06"));
  raw_->setFlat(true);
  raw_->setCursor(Qt::PointingHandCursor);
  connect(raw_, &QPushButton::clicked, this, [this] {
    if (current_ < 0 || current_ >= static_cast<int>(targets_.size())) return;
    const Target& t = targets_[current_];
    auto* dlg = new QDialog(this);
    dlg->setObjectName(QStringLiteral("S9-06-dialog"));
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowTitle(QStringLiteral("조사 원본 JSON — ") + cameraName(t.found));
    auto* v = new QVBoxLayout(dlg);
    auto* text = new QPlainTextEdit(qs(t.probe.dump(2)), dlg);
    text->setReadOnly(true);
    v->addWidget(text);
    dlg->resize(640, 560);
    dlg->open();
  });
  auto* raw_row = new QHBoxLayout;
  raw_row->addWidget(raw_);
  raw_row->addStretch();
  col->addLayout(raw_row);
  col->addStretch();
  return side;
}

void DiscoveryWizard::goProbe() {
  if (selected_.isEmpty()) return;
  ++generation_;
  poll_timer_.stop();
  range_queue_.clear();
  range_inflight_ = 0;
  if (status_->property("scanPhase").toString() == QLatin1String("running"))
    setPhase(QStringLiteral("done"), QStringLiteral("중지 · 결과 %1").arg(found_.size()));
  targets_.clear();
  kept_.clear();
  for (const Found& f : found_)
    if (selected_.contains(f.key)) targets_.push_back({f, json(), false, false, {}, {}, {}, {}, {}, {}});
  current_ = 0;
  setStep(Step::Probe);
  for (int i = 0; i < static_cast<int>(targets_.size()); ++i) probeTarget(i);
  setCurrentTarget(0);
}

void DiscoveryWizard::goSearch() {
  ++generation_;  // 아직 오지 않은 조사 · 등록 응답은 버린다
  targets_.clear();
  current_ = -1;
  registering_ = false;
  setStep(Step::Search);
  refreshResults();
}

QString DiscoveryWizard::targetUser(const Target& t) const { return t.user.isEmpty() ? user_->text() : t.user; }

QString DiscoveryWizard::targetPassword(const Target& t) const {
  return t.user.isEmpty() ? password_->text() : t.password;
}

void DiscoveryWizard::probeTarget(int index) {
  Target& t = targets_[index];
  t.running = true;
  t.probe = json();
  t.place_only = false;
  json body = {{"username", ss(targetUser(t))}, {"password", ss(targetPassword(t))}};
  if (!t.found.onvif_url.isEmpty())
    body["onvif_url"] = ss(t.found.onvif_url);
  else
    body.update({{"host", ss(t.found.host)}, {"port", t.found.port}});
  refreshProbe();
  QPointer<DiscoveryWizard> self(this);
  const int gen = generation_;
  const QString key = t.found.key;
  deps_.rest->post(QStringLiteral("/api/v1/discovery/probe"), body, [self, gen, index, key](net::ApiResult r) {
    if (!self || gen != self->generation_ || index >= static_cast<int>(self->targets_.size())) return;
    Target& t = self->targets_[index];
    if (t.found.key != key) return;
    t.running = false;
    const Probe p = ui::kit::classifyProbe(r);
    if (p == Probe::ServerPending || p == Probe::NoPermission)
      emit self->notice(p == Probe::NoPermission ? QStringLiteral("권한 없음 — ") + kPermission
                                                 : QStringLiteral("서버 준비 중 — ") + kProbeEndpoint);
    t.probe = r.ok && r.body.is_object() ? r.body
                                         : json{{"probe_state", "failed"}, {"steps", json::array()}, {"error", ss(r.error.message)}};
    const auto [rec, live] = autoProfiles(t.probe);
    t.record = rec;
    t.live = live;
    self->refreshProbe();
  });
}

void DiscoveryWizard::reprobe(int index) {
  if (index < 0 || index >= static_cast<int>(targets_.size()) || registering_) return;
  if (!targets_[index].registered_id.isEmpty()) return;
  probeTarget(index);
}

void DiscoveryWizard::setCurrentTarget(int index) {
  if (index < 0 || index >= static_cast<int>(targets_.size())) return;
  current_ = index;
  if (probe_table_->currentIndex().row() != index) probe_table_->setCurrentIndex(probe_rows_->index(index, 0));
  refreshTargetDetail();
}

void DiscoveryWizard::refreshProbe() {
  if (!probe_rows_) return;
  {
    const QSignalBlocker block(probe_table_->selectionModel());
    probe_rows_->removeRows(0, probe_rows_->rowCount());
    for (const Target& t : targets_) {
      QList<QStandardItem*> row;
      auto* name = cell(cameraName(t.found) + QLatin1Char('\n') + hostPort(t.found));
      name->setData(t.found.key, Qt::UserRole);
      row << name;
      const auto marks = stepMarks(t.probe);
      for (int i = 0; i < kStepCount; ++i) {
        auto* c = cell(markText(marks[i]), markToken(marks[i]));
        c->setTextAlignment(Qt::AlignCenter);
        QString tip = QStringLiteral("%1 %2 · %3").arg(i + 1).arg(stepName(i), markWord(marks[i]));
        if (const QString e = stepError(t.probe, i); !e.isEmpty()) tip += QStringLiteral(" · ") + e;
        c->setToolTip(tip);
        row << c;
      }
      QString status, color;
      const QString state = field(t.probe, "probe_state");
      if (!t.registered_id.isEmpty()) {
        status = QStringLiteral("✓ 등록됨"), color = QStringLiteral("okt");
      } else if (!t.register_error.isEmpty()) {
        status = QStringLiteral("✕ 등록 실패"), color = QStringLiteral("rect");
      } else if (t.running) {
        status = QStringLiteral("… 조사 중"), color = QStringLiteral("ac");
      } else if (t.place_only) {
        status = QStringLiteral("배치만"), color = QStringLiteral("tx2");
      } else if (authFailed(t.probe)) {
        status = QStringLiteral("✕ 인증 실패"), color = QStringLiteral("rect");
      } else if (!reached(t.probe)) {
        status = QStringLiteral("✕ 응답 없음"), color = QStringLiteral("rect");
      } else if (state == QLatin1String("ok")) {
        status = QStringLiteral("✓ 완료"), color = QStringLiteral("okt");
      } else if (state == QLatin1String("partial")) {
        status = QStringLiteral("⚠ 일부"), color = QStringLiteral("evt");
      } else {
        status = QStringLiteral("✕ 실패"), color = QStringLiteral("rect");
      }
      auto* st = cell(status, color);
      st->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
      if (!t.register_error.isEmpty()) st->setToolTip(t.register_error);
      row << st;
      probe_rows_->appendRow(row);
    }
    if (current_ >= 0 && current_ < probe_rows_->rowCount()) probe_table_->setCurrentIndex(probe_rows_->index(current_, 0));
  }

  // 인증 실패 줄 — 고른 카메라가 실패했으면 그것, 아니면 처음 실패한 것
  int auth = -1;
  for (int i = 0; i < static_cast<int>(targets_.size()); ++i) {
    const Target& t = targets_[i];
    if (t.running || t.place_only || !t.registered_id.isEmpty() || !authFailed(t.probe)) continue;
    if (auth < 0 || i == current_) auth = i;
  }
  auth_->setVisible(auth >= 0);
  auth_->setProperty("target", auth);
  if (auth >= 0) {
    const Target& t = targets_[auth];
    auth_target_->setText(cameraName(t.found) + QStringLiteral("  ") + hostPort(t.found));
    if (auth_user_->text().isEmpty()) auth_user_->setText(targetUser(t));
  }

  int done = 0, running = 0, failed = 0, place = 0;
  for (const Target& t : targets_) {
    if (t.running) {
      ++running;
      continue;
    }
    const QString state = field(t.probe, "probe_state");
    const bool ok = reached(t.probe) && !authFailed(t.probe) && state != QLatin1String("failed");
    ++(ok ? done : failed);
    if (!ok && t.registered_id.isEmpty()) ++place;
  }
  summary_->setText(targets_.empty() ? QString()
                                     : QStringLiteral("%1대 중 %2대 완료 · %3대 진행 중 · %4대 실패")
                                           .arg(targets_.size())
                                           .arg(done)
                                           .arg(running)
                                           .arg(failed));
  summary_->setProperty("running", running);
  probe_note_->setText(place > 0 ? QStringLiteral("조사가 안 된 %1대는 배치만 진행").arg(place) : QString());
  const bool pending = std::any_of(targets_.begin(), targets_.end(), [](const Target& t) { return t.registered_id.isEmpty(); });
  register_->setEnabled(running == 0 && !registering_ && pending);
  register_->setText(registering_ ? QStringLiteral("등록 중…") : QStringLiteral("다음: 지역 · 그룹"));
  refreshTargetDetail();
}

void DiscoveryWizard::refreshTargetDetail() {
  const Target* t = current_ >= 0 && current_ < static_cast<int>(targets_.size()) ? &targets_[current_] : nullptr;
  const QString name = t ? cameraName(t->found) + QStringLiteral(" · ") + t->found.host : QString();
  ladder_camera_->setText(name);
  ladder_camera_->setVisible(t != nullptr);
  rec_camera_->setText(name);

  const std::vector<Profile> list = t ? profiles(t->probe) : std::vector<Profile>{};
  const auto [auto_rec, auto_live] = t ? autoProfiles(t->probe) : std::pair<QString, QString>{};
  const Profile* rec = nullptr;
  const Profile* live = nullptr;
  for (const Profile& p : list) {
    if (t && p.token == t->record) rec = &p;
    if (t && p.token == t->live) live = &p;
  }
  {
    profile_rows_->removeRows(0, profile_rows_->rowCount());
    for (const Profile& p : list) {
      const QString dim = p.usable ? QString() : QStringLiteral("tx4");
      auto* tok = cell(p.token, dim);
      tok->setData(p.usable, Qt::UserRole);
      const bool gop_warn = p.usable && !gopAdvice(p).isEmpty();
      QList<QStandardItem*> row{tok,
                                cell(p.codec, dim),
                                cell(resolution(p), dim),
                                cell(QString::number(p.fps, 'g', 3), dim),
                                cell(p.kbps > 0 ? QStringLiteral("%L1 kbps").arg(p.kbps) : QStringLiteral("—"), dim),
                                cell((gop_warn ? QStringLiteral("⚠ ") : QString()) + gopText(p),
                                     gop_warn ? QStringLiteral("evt") : dim)};
      if (p.usable) {
        for (const bool record : {true, false}) {
          const QString chosen = record ? t->record : t->live;
          const QString autoTok = record ? auto_rec : auto_live;
          auto* c = cell(p.token == autoTok ? QStringLiteral("자동") : QString(), QStringLiteral("tx3"));
          c->setData(p.token == chosen ? Qt::Checked : Qt::Unchecked, Qt::CheckStateRole);
          c->setAccessibleText(p.token + (record ? QStringLiteral(" 녹화") : QStringLiteral(" 라이브")));
          row << c;
        }
        auto* third = cell(QStringLiteral("—"), QStringLiteral("tx4"));
        third->setToolTip(QStringLiteral("서버 준비 중 — 카메라 third_profile 필드"));
        row << third;
      } else {
        row << cell(QStringLiteral("사다리 제외 · MJPEG"), QStringLiteral("tx4")) << cell({}) << cell({});
      }
      profile_rows_->appendRow(row);
    }
  }
  profile_table_->viewport()->update();

  if (!t || t->running) {
    ladder_state_->showLoading(QStringLiteral("조사 중…"));
  } else if (list.empty()) {
    ladder_state_->showEmpty(QStringLiteral("미디어 프로파일이 없습니다"),
                             authFailed(t->probe) ? QStringLiteral("계정을 다시 넣고 다시 조사하세요")
                                                  : QStringLiteral("카메라의 ONVIF 미디어 서비스 · 계정 권한을 확인하세요"));
  } else {
    ladder_state_->showReady();
  }
  const auto card = [](const QString& role, const Profile* p) {
    return p ? QStringLiteral("%1\n%2\n%3").arg(role, resolution(*p), profileLine(*p)) : QStringLiteral("%1\n—\n").arg(role);
  };
  record_card_->setText(card(QStringLiteral("녹화 · 항상"), rec));
  live_card_->setText(card(QStringLiteral("라이브 · 시청 중"), live));
  QStringList used;
  for (const Profile* p : {rec, live})
    if (p && !used.contains(p->token)) used << p->token;
  sessions_->setText(t && !list.empty() ? QStringLiteral("카메라 세션 %1/%2").arg(used.size()).arg(kSessionLimit) : QString());

  const QString key = t ? t->found.key : QString();
  const QString gop = rec ? gopAdvice(*rec) : QString();
  const QString time = t ? timeAdvice(t->probe) : QString();
  gop_text_->setText(gop);
  time_text_->setText(time + QStringLiteral(" · NTP 확인"));
  gop_card_->setVisible(!gop.isEmpty() && !kept_.contains(key + QStringLiteral("/gop")));
  time_card_->setVisible(!time.isEmpty() && !kept_.contains(key + QStringLiteral("/time")));
  no_rec_->setVisible(!gop_card_->isVisibleTo(this) && !time_card_->isVisibleTo(this));
  no_rec_->setText(t && !t->running && !t->probe.is_null() ? QStringLiteral("권고 없음") : QStringLiteral("조사 전"));

  auto* grid = static_cast<QGridLayout*>(features_->layout());
  while (QLayoutItem* item = grid->takeAt(0)) {
    delete item->widget();
    delete item;
  }
  int r = 0;
  for (const auto& [k, v] : t ? features(t->probe) : std::vector<std::pair<QString, QString>>{}) {
    grid->addWidget(muted(k, features_), r, 0);
    auto* value = new QLabel(v, features_);
    value->setWordWrap(true);
    if (v.startsWith(QStringLiteral("✓"))) ui::kit::setThemedStyle(value, QStringLiteral("QLabel { color: {{okt}}; }"));
    grid->addWidget(value, r++, 1);
  }
  if (r == 0) grid->addWidget(muted(QStringLiteral("조사 전"), features_), 0, 0, 1, 2);
  raw_->setEnabled(t && t->probe.is_object());
}

void DiscoveryWizard::pickProfile(const QString& token, bool record) {
  if (current_ < 0 || current_ >= static_cast<int>(targets_.size())) return;
  Target& t = targets_[current_];
  for (const Profile& p : profiles(t.probe))
    if (p.token == token && p.usable) {
      (record ? t.record : t.live) = token;
      refreshTargetDetail();
      return;
    }
}

void DiscoveryWizard::registerAll() {
  if (registering_ || targets_.empty()) return;
  registering_ = true;
  for (Target& t : targets_) t.register_error.clear();
  refreshProbe();
  registerNext(generation_);
}

void DiscoveryWizard::registerNext(int generation) {
  if (generation != generation_) return;
  auto it = std::find_if(targets_.begin(), targets_.end(),
                         [](const Target& t) { return t.registered_id.isEmpty() && t.register_error.isEmpty(); });
  if (it == targets_.end()) {
    registering_ = false;
    const auto failed = std::count_if(targets_.begin(), targets_.end(), [](const Target& t) { return t.registered_id.isEmpty(); });
    if (failed > 0) {
      emit notice(QStringLiteral("%1대를 등록하지 못했습니다 — 상태 칸에 마우스를 올려 원인을 보세요").arg(failed));
      refreshProbe();
      return;
    }
    emit notice(QStringLiteral("카메라 %1대를 등록했습니다").arg(targets_.size()));
    emit intentRequested(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("region_group")}});
    reset();
    return;
  }
  Found f = it->found;
  // 배치만 · 조사 실패면 조사 결과를 싣지 않는다 — 접속 정보만 두고 카메라 설정에서 다시 조사한다
  f.probe = it->place_only || authFailed(it->probe) ? json() : it->probe;
  const json body = cameraBody(f, targetUser(*it), targetPassword(*it), it->record, it->live);
  const QString key = it->found.key;
  QPointer<DiscoveryWizard> self(this);
  deps_.rest->post(QStringLiteral("/api/v1/cameras"), body, [self, generation, key](net::ApiResult r) {
    if (!self || generation != self->generation_) return;
    auto t = std::find_if(self->targets_.begin(), self->targets_.end(), [&](const Target& x) { return x.found.key == key; });
    if (t == self->targets_.end()) return;
    if (r.ok) {
      t->registered_id = field(r.body, "id");
    } else {
      t->register_error = r.status == 403 ? QStringLiteral("권한 없음 — camera.manage")
                                          : (r.error.message.isEmpty() ? QStringLiteral("등록 실패") : r.error.message);
    }
    self->refreshProbe();
    self->registerNext(generation);
  });
}

void DiscoveryWizard::refreshSummary() {
  if (step_ == Step::Search) summary_->clear();
}

void DiscoveryWizard::setStep(Step step) {
  step_ = step;
  pages_->setCurrentIndex(step == Step::Search ? 0 : 1);
  refreshStepBar();
  refreshSummary();
  if (step == Step::Probe) refreshProbe();
}

void DiscoveryWizard::reset() {
  ++generation_;
  poll_timer_.stop();
  found_.clear();
  selected_.clear();
  targets_.clear();
  kept_.clear();
  range_queue_.clear();
  range_inflight_ = 0;
  current_ = -1;
  registering_ = false;
  searched_ = false;
  password_->clear();
  auth_user_->clear();
  auth_password_->clear();
  setMode(Mode::Auto);
  setPhase(QStringLiteral("idle"));
  setStep(Step::Search);
  refreshResults();
}

void DiscoveryWizard::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  // 처음 열 때 자동 검색을 바로 한다 — 같은 망의 카메라는 대개 이것으로 끝난다
  if (!searched_ && step_ == Step::Search && mode_ == Mode::Auto) startSearch();
}

}  // namespace nvr::client::screens::discovery
