#include "screens/discovery/discovery_wizard.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIntValidator>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "screens/discovery/discovery_widgets.h"
#include "ui/help_button.h"
#include "ui/icons.h"
#include "ui/kit/buttons.h"
#include "ui/kit/data_table.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/require_permission.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::discovery {

namespace m = ui::metrics;
using nlohmann::json;
using ui::kit::Probe;

namespace {

// 캔버스(Discovery · Probe)의 크기 — 이름을 붙여 한 곳에 둔다
constexpr int kCardS8 = 1280;   // S8 카드 최대 너비
constexpr int kCardS9 = 1320;   // S9 카드 최대 너비
constexpr int kSideWidth = 380;  // S9 오른쪽(권고 · 기능 요약) 320~400
constexpr int kProbeRow = 44;    // 카메라 이름 · 주소 두 줄
constexpr int kProfileRow = m::kRow + m::kSpaceMd + m::kSpace2xs;  // 38(캔버스 pg height 38px)
constexpr int kResultRow = m::kRow + m::kSpaceMd;   // 36
constexpr int kIpInput = 120, kPortInput = 64, kUserInput = 150, kPasswordInput = 170;
constexpr int kAuthUser = 110, kAuthPassword = 130;
constexpr int kNicWidth = 170;
constexpr int kRangeParallel = 4;
constexpr int kSessionLimit = 3;  // 카메라가 세션 한도를 알리지 않으면 3
constexpr int kStateCard = 200;   // S9 조사 상태 카드(서버 준비 중 · 권한 없음) 높이

const QString kScanEndpoint = QStringLiteral("POST /api/v1/discovery/scan");
const QString kProbeEndpoint = QStringLiteral("POST /api/v1/discovery/probe");
const QString kNicsEndpoint = QStringLiteral("GET /api/v1/system/nics");
const QString kEncoderEndpoint = QStringLiteral("POST /api/v1/discovery/encoder");
const QString kNtpEndpoint = QStringLiteral("POST /api/v1/discovery/ntp");
// 오류 글로만 401 인 결과(서버 판정 auth_failed 없음)는 이만큼 이어지면 자동 재시도를 멈춘다. 서버가 auth_failed 로 멈췄으면
// 자동 재조사는 없다(설계 S9-02 — 3회에 잠그는 카메라).
constexpr int kAuthAutoRetries = 2;

// 인증 실패 칩 · 툴팁 — 「401 · 1회 · 재시도 멈춤」. 401 · 403 은 코드, 그 밖의 인증 Fault 는 「인증 거절」
QString authStopText(const nlohmann::json& probe, int failures) {
  const QString code = stepSub(probe, 1);
  const QString why = code == QLatin1String("401") || code == QLatin1String("403") ? code : QStringLiteral("인증 거절");
  return QStringLiteral("%1 · %2회 · 재시도 멈춤").arg(why).arg(failures);
}
const QString kPermission = QStringLiteral("camera.discover");
const QString kManage = QStringLiteral("camera.manage");

enum ResultColumn { ColCheck, ColAddress, ColVendor, ColModel, ColMac, ColOnvif, ColScopes, ColNote, ResultColumns };
enum ProfileColumn { PColToken, PColCodec, PColRes, PColFps, PColKbps, PColGop, PColRecord, PColLive, PColThird, PColumns };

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

// 입력 앞 라벨(.lb — 12 · tx2)
QLabel* fieldLabel(const QString& text, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setProperty("role", QStringLiteral("lb"));
  l->setFont(ui::uiFont(m::kTextSm));
  return l;
}

QWidget* divider(QWidget* parent) {
  auto* d = new QWidget(parent);
  d->setObjectName(QStringLiteral("divider"));
  d->setAttribute(Qt::WA_StyledBackground);
  d->setFixedSize(1, m::kControl - m::kSpaceSm);
  return d;
}

void setTone(QLabel* l, const QString& tone) {
  l->setProperty("tone", tone);
  ui::kit::repolish(l);
}

// 아이콘 라벨 — 이름 · 토큰을 속성으로 들고 있다가 테마가 바뀌면 다시 그린다(refreshIcons)
void setIconOf(QLabel* l, const QString& name, const QString& token, int px = m::kIcon) {
  l->setProperty("iconName", name);
  l->setProperty("iconToken", token);
  l->setProperty("iconPx", px);
  l->setVisible(!name.isEmpty());
  if (name.isEmpty()) {
    l->clear();
    return;
  }
  QPixmap pm = ui::iconPixmap(name, px, ui::ThemeManager::instance().color(token), l->devicePixelRatioF());
  l->setPixmap(pm);
  l->setFixedSize(px, px);
}

QLabel* iconLabel(QWidget* parent, const QString& name = {}, const QString& token = {}, int px = m::kIcon) {
  auto* l = new QLabel(parent);
  setIconOf(l, name, token, px);
  return l;
}

// 서버가 아직 주지 않는 기능을 드러내는 자리 — 화면 상태와 같은 속성을 달아 E2E 가 읽게 한다
void markPending(QWidget* w, const QString& endpoint) {
  w->setEnabled(false);
  w->setProperty("screenState", QStringLiteral("server_pending"));
  w->setToolTip(QStringLiteral("서버 준비 중 — ") + endpoint);
}

void markReady(QWidget* w) {
  w->setEnabled(true);
  w->setProperty("screenState", QStringLiteral("ready"));
  w->setToolTip({});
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

QString noteIcon(NoteKind k) {
  if (k == NoteKind::Warn) return QStringLiteral("triangle-fill");
  if (k == NoteKind::Bad) return QStringLiteral("x-circle-fill");
  return {};
}

// "⚠ 시각 −7분" → "시각 −7분"(기호는 아이콘으로 그린다)
QString stripMark(const QString& s) {
  for (const QString& mk : {QStringLiteral("⚠ "), QStringLiteral("✕ "), QStringLiteral("✓ ")})
    if (s.startsWith(mk)) return s.mid(mk.size());
  return s;
}

QString markToken(StepMark mk) {
  switch (mk) {
    case StepMark::Ok: return QStringLiteral("okt");
    case StepMark::Warn: return QStringLiteral("evt");
    case StepMark::Fail: return QStringLiteral("rect");
    case StepMark::Running: return QStringLiteral("ac");
    case StepMark::Waiting:
    case StepMark::Skipped: break;
  }
  return QStringLiteral("tx4");
}

QString markIcon(StepMark mk) {
  switch (mk) {
    case StepMark::Ok: return QStringLiteral("check-circle-fill");
    case StepMark::Warn: return QStringLiteral("triangle-fill");
    case StepMark::Fail: return QStringLiteral("x-circle-fill");
    case StepMark::Running: return QStringLiteral("circle-notch");
    case StepMark::Waiting:
    case StepMark::Skipped: break;
  }
  return {};
}

QString markWord(StepMark mk) {
  switch (mk) {
    case StepMark::Ok: return QStringLiteral("성공");
    case StepMark::Warn: return QStringLiteral("일부");
    case StepMark::Fail: return QStringLiteral("실패");
    case StepMark::Skipped: return QStringLiteral("해당 없음");
    case StepMark::Running: return QStringLiteral("진행 중");
    case StepMark::Waiting: break;
  }
  return QStringLiteral("대기");
}

QStandardItem* cell(const QString& text, const QString& token = {}) {
  auto* it = new QStandardItem(text);
  it->setEditable(false);
  if (!token.isEmpty()) it->setData(token, kTokenRole);
  return it;
}

QStandardItem* monoCell(const QString& text, const QString& token = {}) {
  auto* it = cell(text, token);
  it->setData(true, kMonoRole);
  return it;
}

QString profileLine(const Profile& p) { return QStringLiteral("%1 · %2fps").arg(p.codec).arg(p.fps, 0, 'g', 3); }

bool probeOk(const json& probe) {
  const QString state = field(probe, "probe_state");
  return reached(probe) && !authFailed(probe) && !authLocked(probe) && state != QLatin1String("failed");
}

// 검색 위치 글 — 캔버스 "서버 NODE-A · eth1 10.0.0.0/16"
QString nicText(const QString& node, const Nic& n) {
  const QString where = (n.name + QLatin1Char(' ') + n.cidr).trimmed();
  return node.isEmpty() ? QStringLiteral("서버 · ") + where : QStringLiteral("서버 %1 · %2").arg(node, where);
}

void fitTableHeight(ui::kit::DataTable* t, int rows, int row_h) {
  t->setFixedHeight(t->horizontalHeader()->height() + rows * row_h + 2);
}

}  // namespace

DiscoveryWizard::DiscoveryWizard(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("discoveryWizard"));
  setAttribute(Qt::WA_StyledBackground);
  poll_timer_.setSingleShot(true);

  auto* root = new QHBoxLayout(this);
  root->setContentsMargins(m::kSpaceXl, m::kSpaceXl + m::kSpaceXs, m::kSpaceXl, m::kSpaceXl + m::kSpaceXs);
  card_ = new QWidget(this);
  card_->setObjectName(QStringLiteral("discoveryCard"));
  card_->setAttribute(Qt::WA_StyledBackground);
  card_->setMaximumWidth(kCardS8);
  root->addWidget(card_);

  auto* col = new QVBoxLayout(card_);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildHeader());
  col->addWidget(buildSteps());
  pages_ = new QStackedWidget(card_);
  pages_->addWidget(buildSearchPage());
  pages_->addWidget(buildProbePage());
  col->addWidget(pages_, 1);

  ui::kit::setThemedStyle(
      this, QStringLiteral(
                "#discoveryWizard { background: {{bg}}; }"
                " #discoveryCard { background: {{pn}}; border: 1px solid {{ln2}}; border-radius: {{r-xl}}; }"
                " #discoveryHead, #S8-01, #S8-02 { border-bottom: 1px solid {{ln}}; }"
                " #S8-06, #S9-foot { border-top: 1px solid {{ln}}; }"
                " #S9-side { background: {{tb}}; border-left: 1px solid {{ln}}; }"
                " #S9-scroll, #S9-body, #S9-main { background: transparent; border: 0; }"
                " #divider { background: {{ln2}}; }"
                " #S8-04, #S9-01, #S9-03-table { border: 0; }"
                " QLabel[muted=\"true\"] { color: {{tx3}}; }"
                " QLabel[role=\"lb\"] { color: {{tx2}}; }"
                " QLabel[role=\"step\"] { color: {{tx3}}; }"
                " QLabel[role=\"step\"][stepState=\"on\"] { color: {{tx}}; font-weight: 600; }"
                " QLabel[role=\"step\"][stepState=\"done\"] { color: {{tx2}}; }"
                " QLabel[role=\"sep\"] { background: {{ln3}}; }"
                " #S8-02-modes { background: {{bg}}; border: 1px solid {{ln2}}; border-radius: {{r-md}}; }"
                " #S8-04-empty { border: 1px dashed {{ln3}}; border-radius: {{r-lg}}; }"
                " #S8-04-wait { color: {{tx3}}; border-bottom: 1px solid {{ln}}; }"
                " QLabel[role=\"chip\"] { color: {{tx2}}; border: 1px solid {{ln2}}; border-radius: 10px; padding: 1px 9px; }"
                " #S9-02 { background: {{bb}}; border: 1px solid {{bl}}; border-radius: {{r-md}}; }"
                " #S8-03-net, #S9-01-basic { background: {{wb}}; border: 1px solid {{wl}}; border-radius: {{r-md}}; }"
                " #S9-04-gop[recState=\"todo\"], #S9-04-time[recState=\"todo\"] { background: {{wb}}; border: 1px solid {{wl}};"
                " border-radius: {{r-lg}}; }"
                " #S9-04-gop[recState=\"kept\"] { background: transparent; border: 1px solid {{ln2}}; border-radius: {{r-lg}}; }"
                // 적용됨(DCLogic gop=applied · ntp=set) — 초록 카드
                " #S9-04-gop[recState=\"applied\"], #S9-04-time[recState=\"set\"] { background: {{okb}}; border: 1px solid {{ok}};"
                " border-radius: {{r-lg}}; }"
                " QFrame[role=\"ladder\"] { background: transparent; border: 1px solid {{ln}}; border-radius: {{r-md}}; }"
                " QFrame[role=\"ladder\"][active=\"true\"] { background: {{bg}}; border-color: {{ln3}}; }"
                " QFrame[role=\"ladder\"] QLabel { border: 0; background: transparent; }"
                " QLabel[role=\"card\"] { color: {{tx3}}; border: 1px solid {{ln2}}; border-radius: {{r-lg}}; padding: 10px 12px; }"
                // [3단계 안 씀] — 표의 라디오(CellDelegate)와 같은 모양: ln3 테두리 · bg 바탕, 고르면 ac 테두리 + ac 점
                " #S9-03-third-none { color: {{tx2}}; spacing: 6px; }"
                " #S9-03-third-none::indicator { width: 12px; height: 12px; border: 1px solid {{ln3}}; border-radius: 7px;"
                " background: {{bg}}; }"
                " #S9-03-third-none::indicator:checked { border-color: {{ac}}; background: qradialgradient(cx:0.5, cy:0.5,"
                " radius:0.5, fx:0.5, fy:0.5, stop:0 {{ac}}, stop:0.55 {{ac}}, stop:0.6 {{bg}}, stop:1 {{bg}}); }"
                " #S9-03-empty { color: {{tx3}}; border: 1px dashed {{ln3}}; border-radius: {{r-lg}}; padding: 28px 16px; }"
                " QLabel[tone=\"okt\"] { color: {{okt}}; } QLabel[tone=\"evt\"] { color: {{evt}}; }"
                " QLabel[tone=\"rect\"] { color: {{rect}}; } QLabel[tone=\"tx\"] { color: {{tx}}; }"
                " QLabel[tone=\"tx2\"] { color: {{tx2}}; } QLabel[tone=\"tx3\"] { color: {{tx3}}; }"
                " QLabel[tone=\"ac\"] { color: {{ac}}; }"
                " #S9-06 { color: {{ac}}; text-decoration: underline; border: 0; background: transparent; padding: 0; }"));

  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] {
    refreshIcons();
    result_table_->viewport()->update();
    probe_table_->viewport()->update();
    profile_table_->viewport()->update();
  });
  reset();
}

void DiscoveryWizard::refreshIcons() {
  for (QLabel* l : findChildren<QLabel*>()) {
    const QString name = l->property("iconName").toString();
    if (!name.isEmpty())
      setIconOf(l, name, l->property("iconToken").toString(), l->property("iconPx").toInt());
  }
  scan_->setIcon(ui::themedIcon(QStringLiteral("arrows-clockwise")));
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
  help_s8_ = new ui::HelpButton(
      QStringLiteral("S8 카메라 추가"),
      QStringLiteral("서버가 카메라를 찾고, 고른 카메라를 조사 · 배치 · 녹화 설정까지 차례로 진행합니다."),
      QStringLiteral("권한 camera.discover 가 필요합니다(등록에는 camera.manage). 열기: 카메라 메뉴 또는 Ctrl+Shift+D. 마법사를 "
                     "중간에 닫아도 이미 등록한 카메라는 미배치 카메라(S11)로 남고, 녹화는 등록 즉시 시작합니다."),
      head);
  help_s8_->setProperty("elementId", QStringLiteral("S8"));  // objectName 은 부품 QSS(#helpButton)가 쓴다
  box->addWidget(help_s8_);
  help_s9_ = new ui::HelpButton(
      QStringLiteral("S9 기능 조사"),
      QStringLiteral("고른 카메라를 서버가 한 번 조사해 저장합니다. 조사가 끝난 카메라부터 다음 단계로 넘어갈 수 있습니다."),
      QStringLiteral("조사는 등록 때 한 번 하고 DB 에 저장합니다. 서버를 다시 시작해도 다시 묻지 않고, 수동 재조사나 펌웨어 변경을 "
                     "감지했을 때만 다시 합니다. 인증이 안 된 카메라는 지역 배치만 하고 넘어갈 수 있으며, 녹화는 인증이 된 뒤 "
                     "시작합니다."),
      head);
  help_s9_->setProperty("elementId", QStringLiteral("S9"));
  box->addWidget(help_s9_);
  summary_ = muted({}, head, QStringLiteral("discoverySummary"));
  summary_->setFont(ui::uiFont(m::kTextSm));
  box->addWidget(summary_);
  box->addStretch();
  QToolButton* close = ui::kit::iconButton(QStringLiteral("x"), QStringLiteral("닫기"), head);
  close->setObjectName(QStringLiteral("S8-close"));
  connect(close, &QToolButton::clicked, this, &DiscoveryWizard::closeRequested);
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
  box->setSpacing(m::kSpaceMd + m::kSpace2xs);
  const QStringList names = {QStringLiteral("검색"), QStringLiteral("인증 · 기능 조사"), QStringLiteral("지역 · 그룹"),
                             QStringLiteral("녹화 설정"), QStringLiteral("완료")};
  for (int i = 0; i < names.size(); ++i) {
    auto* item = new QHBoxLayout;
    item->setSpacing(m::kSpaceMd);
    auto* dot = new StepDot(i + 1, bar);
    dot->setObjectName(QStringLiteral("S8-01-dot%1").arg(i + 1));
    auto* label = new QLabel(names[i], bar);
    label->setObjectName(QStringLiteral("S8-01-%1").arg(i + 1));
    label->setProperty("role", QStringLiteral("step"));
    item->addWidget(dot);
    item->addWidget(label);
    step_dots_.push_back(dot);
    step_labels_.push_back(label);
    if (i + 1 < names.size()) {
      auto* sep = new QLabel(bar);
      sep->setProperty("role", QStringLiteral("sep"));
      sep->setFixedSize(m::kControl, 1);
      item->addWidget(sep);
    }
    box->addLayout(item);
  }
  box->addStretch();
  return bar;
}

void DiscoveryWizard::refreshStepBar() {
  const int cur = step_ == Step::Search ? 1 : 2;
  for (size_t i = 0; i < step_dots_.size(); ++i) {
    const int n = static_cast<int>(i) + 1;
    const QString state = n < cur ? QStringLiteral("done") : n == cur ? QStringLiteral("on") : QStringLiteral("todo");
    step_dots_[i]->setState(state);
    step_labels_[i]->setProperty("stepState", state);
    ui::kit::repolish(step_labels_[i]);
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

  // 망 다름(S8-03) — 고른 서버 NIC 이 카메라 대역에 닿지 않아 응답 0(캔버스 '망 다름' · DCLogic useEth2)
  auto* net_holder = new QWidget(page);
  auto* nh = new QVBoxLayout(net_holder);
  nh->setContentsMargins(m::kSpaceXl, m::kSpaceLg, m::kSpaceXl, 0);
  net_bar_ = new QWidget(net_holder);
  net_bar_->setObjectName(QStringLiteral("S8-03-net"));
  net_bar_->setAttribute(Qt::WA_StyledBackground);
  net_bar_->setAccessibleName(QStringLiteral("망 다름"));
  {
    auto* nb = new QHBoxLayout(net_bar_);
    nb->setContentsMargins(m::kSpaceLg, m::kSpaceMd + m::kSpace2xs, m::kSpaceLg, m::kSpaceMd + m::kSpace2xs);
    nb->setSpacing(m::kSpaceMd + m::kSpace2xs);
    auto* icon = iconLabel(net_bar_, QStringLiteral("triangle-fill"), QStringLiteral("evt"), m::kIconXs);
    nb->addWidget(icon);
    auto* word = new QLabel(QStringLiteral("망 다름"), net_bar_);
    word->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
    setTone(word, QStringLiteral("evt"));
    nb->addWidget(word);
    net_text_ = new QLabel(net_bar_);
    net_text_->setObjectName(QStringLiteral("S8-03-net-text"));
    net_text_->setFont(ui::monoFont(m::kTextSm));
    nb->addWidget(net_text_);
    nb->addWidget(new ui::HelpButton(
        QStringLiteral("망 다름"),
        QStringLiteral("고른 서버 NIC 과 찾으려는 카메라 대역이 다릅니다. 자동 검색 신호가 라우터를 넘지 못해 응답이 오지 않습니다."),
        QStringLiteral("해결 순서: 1) 카메라 대역에 닿는 NIC 으로 바꿔 다시 검색. 2) 라우팅만 되면 IP 범위로 검색. 3) 서버에 그 대역으로 "
                       "가는 길이 없으면 망 관리자에게 라우팅 · 방화벽(TCP 80 · 554) 허용을 요청합니다."),
        net_bar_));
    nb->addStretch();
    net_switch_ = ui::kit::secondaryButton({}, net_bar_);
    net_switch_->setObjectName(QStringLiteral("S8-03-net-switch"));
    ui::kit::setButtonSmall(net_switch_);
    connect(net_switch_, &QPushButton::clicked, this, [this] {
      // DCLogic useEth2: 그 NIC 으로 바꿔 다시 검색(view = scan)
      if (!mismatch_ || mismatch_->suggest.isEmpty()) return;
      setNic(mismatch_->suggest);
      if (mode_ != Mode::Auto) setMode(Mode::Auto);
      startSearch();
    });
    nb->addWidget(net_switch_);
    auto* to_range = ui::kit::secondaryButton(QStringLiteral("IP 범위로 검색"), net_bar_);
    to_range->setObjectName(QStringLiteral("S8-03-net-range"));
    ui::kit::setButtonSmall(to_range);
    connect(to_range, &QPushButton::clicked, this, [this] { emptyAction(QStringLiteral("range")); });
    nb->addWidget(to_range);
  }
  nh->addWidget(net_bar_);
  net_holder->setVisible(false);  // refreshNet 이 net_bar_->parentWidget() 를 켠다
  col->addWidget(net_holder);

  results_head_ = new QWidget(page);
  results_head_->setObjectName(QStringLiteral("S8-04-head"));
  auto* head = new QHBoxLayout(results_head_);
  head->setContentsMargins(m::kSpaceXl, m::kSpaceLg, m::kSpaceXl, m::kSpaceMd);
  head->setSpacing(m::kSpaceMd);
  head->addWidget(strong(QStringLiteral("결과"), page));
  count_ = muted({}, page, QStringLiteral("S8-04-count"));
  head->addWidget(count_);
  head->addWidget(new ui::HelpButton(
      QStringLiteral("S8-04 결과 표"),
      QStringLiteral("ONVIF 칸은 카메라가 지원하는 프로파일입니다. S 영상 · T 고급 영상 · G 엣지 녹화 · M 메타데이터."),
      QStringLiteral("Scopes 는 카메라가 스스로 알린 이름 · 위치입니다. 위치가 있으면 다음 단계의 지역 배치에서 제안으로 씁니다. "
                     "이미 등록된 카메라는 같은 EPR 주소나 IP · 포트로 가려내고, 기본으로 숨깁니다. 세 검색 방식의 결과는 이 표에 "
                     "함께 모입니다."),
      page));
  head->addWidget(new ui::HelpButton(
      QStringLiteral("S8-05 비고"), QStringLiteral("주의 표시는 등록은 되지만 확인할 것, ✕ 표시는 등록할 수 없는 것입니다."),
      QStringLiteral("시각 오차: 등록 때 인증 시각만 보정하고 NTP 설정을 권고(S9) — 녹화 시각은 서버 시계 기준. Profile S 만: "
                     "이벤트 · 엣지 녹화 불가. 멀티 센서: 채널 수만큼 카메라로 등록. 응답 없음: HTTP 는 열렸으나 ONVIF 가 꺼졌을 수 "
                     "있음. 계정 확인 필요: 넣은 계정으로 장치 정보를 읽지 못했습니다. 기본 비밀번호 의심: 제조사 기본 계정으로 응답 — "
                     "등록 뒤 변경을 권고합니다."),
      page));
  head->addStretch();
  hide_ = new CheckBox(QStringLiteral("등록됨 숨기기"), page);  // 표 행 체크와 같은 모양(켜면 ac 채움)
  hide_->setObjectName(QStringLiteral("S8-04-hide"));
  hide_->setFont(ui::uiFont(m::kTextSm));
  hide_->setChecked(hide_registered_);
  connect(hide_, &QCheckBox::toggled, this, [this](bool on) {
    hide_registered_ = on;
    refreshResults();
  });
  head->addWidget(hide_);
  col->addWidget(results_head_);

  results_ = new QStandardItemModel(0, ResultColumns, this);
  results_->setHorizontalHeaderLabels({QString(), QStringLiteral("IP · 포트"), QStringLiteral("제조사"), QStringLiteral("모델"),
                                       QStringLiteral("MAC"), QStringLiteral("ONVIF"), QStringLiteral("Scopes"),
                                       QStringLiteral("비고")});
  result_table_ = new ui::kit::DataTable;
  result_table_->setObjectName(QStringLiteral("S8-04"));
  result_table_->setItemDelegate(new CellDelegate(result_table_));
  result_table_->setModel(results_);
  result_table_->setSortingEnabled(false);
  result_table_->setSelectionMode(QAbstractItemView::NoSelection);
  result_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  result_table_->setFrameShape(QFrame::NoFrame);
  auto* rh = result_table_->horizontalHeader();
  rh->setFixedHeight(m::kRow + m::kSpaceSm);
  rh->setStretchLastSection(false);
  const int widths[] = {36, 140, 120, 150, 150, 100, 0, 190};  // 캔버스 grid-template-columns
  for (int c = 0; c < ResultColumns; ++c)
    if (widths[c] > 0) rh->resizeSection(c, widths[c]);
  rh->setSectionResizeMode(ColScopes, QHeaderView::Stretch);
  result_table_->verticalHeader()->setDefaultSectionSize(kResultRow);
  connect(results_, &QStandardItemModel::itemChanged, this, [this](QStandardItem* item) {
    if (syncing_ || item->column() != ColCheck) return;
    setSelected(item->data(Qt::UserRole).toString(), item->checkState() == Qt::Checked);
  });
  // 전체 선택 — 표 머리 첫 칸 안의 체크 상자
  all_ = new CheckBox({}, rh);
  all_->setObjectName(QStringLiteral("S8-04-all"));
  all_->setAccessibleName(QStringLiteral("전체 선택"));
  all_->setToolTip(QStringLiteral("전체 선택"));
  const auto placeAll = [this, rh] {
    const QSize s = all_->sizeHint();
    all_->setGeometry(rh->sectionViewportPosition(ColCheck) + (rh->sectionSize(ColCheck) - s.width()) / 2,
                      (rh->height() - s.height()) / 2, s.width(), s.height());
  };
  connect(rh, &QHeaderView::sectionResized, all_, placeAll);
  connect(rh, &QHeaderView::geometriesChanged, all_, placeAll);
  placeAll();
  connect(all_, &QCheckBox::clicked, this, [this](bool on) {
    selected_.clear();
    if (on)
      for (const Found& f : found_)
        if (selectable(f)) selected_ << f.key;
    refreshSelection();
  });

  auto* table_page = new QWidget;
  auto* tp = new QVBoxLayout(table_page);
  tp->setContentsMargins(0, 0, 0, 0);
  tp->setSpacing(0);
  tp->addWidget(result_table_, 1);  // 높이는 줄 수에 맞춘다("응답 기다리는 중…" 이 마지막 줄 바로 밑에 오게)
  waiting_ = new QLabel(QStringLiteral("응답 기다리는 중…"), table_page);
  waiting_->setObjectName(QStringLiteral("S8-04-wait"));
  waiting_->setFont(ui::uiFont(m::kTextSm));
  waiting_->setContentsMargins(m::kSpaceMd + m::kSpace2xs, m::kSpaceMd + m::kSpace2xs, 0, m::kSpaceMd + m::kSpace2xs);
  tp->addWidget(waiting_);
  tp->addStretch();

  result_body_ = new QStackedWidget;
  result_body_->addWidget(table_page);
  result_body_->addWidget(buildEmpty(result_body_));
  result_state_ = new ui::kit::ScreenState(result_body_);
  result_state_->setObjectName(QStringLiteral("S8-04-state"));
  connect(result_state_, &ui::kit::ScreenState::retryRequested, this, &DiscoveryWizard::startSearch);
  auto* table_box = new QHBoxLayout;
  table_box->setContentsMargins(m::kSpaceXl, 0, m::kSpaceXl, m::kSpaceMd);
  table_box->addWidget(result_state_);
  col->addLayout(table_box, 1);
  col->addWidget(buildAccount(page));
  return page;
}

QWidget* DiscoveryWizard::buildEmpty(QWidget* parent) {
  auto* holder = new QWidget(parent);
  auto* hv = new QVBoxLayout(holder);
  hv->setContentsMargins(0, m::kSpaceXl, 0, 0);
  empty_ = new QFrame(holder);
  empty_->setObjectName(QStringLiteral("S8-04-empty"));
  auto* v = new QVBoxLayout(empty_);
  v->setContentsMargins(m::kSpaceXl, m::kSpace3xl + m::kSpaceLg, m::kSpaceXl, m::kSpace3xl + m::kSpaceLg);
  v->setSpacing(m::kSpaceMd + m::kSpace2xs);
  auto* empty_icon = new EmptySearchIcon(empty_);  // 캔버스 magnifying-glass-minus(돋보기 안 '−')
  empty_icon->setObjectName(QStringLiteral("S8-04-empty-icon"));
  v->addWidget(empty_icon, 0, Qt::AlignHCenter);
  auto* title_row = new QHBoxLayout;
  title_row->setSpacing(m::kSpaceSm);
  title_row->addStretch();
  empty_title_ = strong({}, empty_, m::kTextMd);
  empty_title_->setObjectName(QStringLiteral("S8-04-empty-title"));
  title_row->addWidget(empty_title_);
  title_row->addWidget(new ui::HelpButton(
      QStringLiteral("응답이 없을 때"), QStringLiteral("이 대역에서 ONVIF 카메라가 응답하지 않았습니다."),
      QStringLiteral("흔한 원인: 스위치가 멀티캐스트를 막음 · 카메라가 다른 VLAN · 카메라의 ONVIF 기능이 꺼짐 · 카메라 Discovery 모드가 "
                     "Non-discoverable. IP 범위나 직접 입력은 멀티캐스트 없이 찾습니다."),
      empty_));
  title_row->addStretch();
  v->addLayout(title_row);
  empty_sub_ = muted({}, empty_, QStringLiteral("S8-04-empty-sub"));
  empty_sub_->setFont(ui::monoFont(m::kTextSm));
  empty_sub_->setAlignment(Qt::AlignCenter);
  v->addWidget(empty_sub_);
  auto* buttons = new QHBoxLayout;
  buttons->setSpacing(m::kSpaceMd);
  buttons->addStretch();
  empty_primary_ = ui::kit::primaryButton({}, empty_);
  empty_primary_->setObjectName(QStringLiteral("S8-04-empty-primary"));
  empty_secondary_ = ui::kit::secondaryButton({}, empty_);
  empty_secondary_->setObjectName(QStringLiteral("S8-04-empty-secondary"));
  for (QPushButton* b : {empty_primary_, empty_secondary_}) {
    connect(b, &QPushButton::clicked, this, [this, b] { emptyAction(b->property("action").toString()); });
    buttons->addWidget(b);
  }
  buttons->addStretch();
  v->addSpacing(m::kSpaceXs);
  v->addLayout(buttons);
  hv->addWidget(empty_);
  hv->addStretch();
  return holder;
}

void DiscoveryWizard::emptyAction(const QString& action) {
  // 캔버스 DCLogic: toRange / toManual = 방식을 바꾸고 결과 보기로, 등록됨 보이기 = 숨기기 끔
  if (action == QLatin1String("range") || action == QLatin1String("manual")) {
    empty_dismissed_ = true;
    mismatch_.reset();  // 결과 보기로 — 망 다름 줄도 닫는다(DCLogic toRange view='result')
    moveFocusOff(empty_, nullptr);  // 빈 카드가 사라진다 — 포커스는 setMode 가 입력 칸으로
    moveFocusOff(net_bar_, nullptr);
    refreshNet();
    setMode(action == QLatin1String("range") ? Mode::Range : Mode::Manual);
  }
  else if (action == QLatin1String("show_registered"))
    hide_->setChecked(false);
  else if (action == QLatin1String("search"))
    startSearch();
}

QWidget* DiscoveryWizard::buildSearchBar(QWidget* parent) {
  auto* bar = new QWidget(parent);
  bar->setObjectName(QStringLiteral("S8-02"));
  bar->setAttribute(Qt::WA_StyledBackground);
  auto* box = new QHBoxLayout(bar);
  box->setContentsMargins(m::kSpaceXl, m::kSpaceLg, m::kSpaceXl, m::kSpaceLg);
  box->setSpacing(m::kSpaceMd + m::kSpace2xs);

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
      QStringLiteral("S8-02 검색 방식"),
      QStringLiteral("자동 검색은 같은 망의 ONVIF 카메라를 3초 동안 찾습니다. 다른 대역은 IP 범위나 직접 입력을 씁니다."),
      QStringLiteral("자동 검색 = WS-Discovery(멀티캐스트 239.255.255.250:3702, 1초 간격 2회 전송). IP 범위 = 각 주소의 HTTP 80 에서 "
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
  range_to_ = new QLineEdit(range_box_);
  range_to_->setObjectName(QStringLiteral("S8-02-to"));
  range_to_->setAccessibleName(QStringLiteral("끝 IP"));
  range_to_->setPlaceholderText(QStringLiteral("끝 IP"));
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
  manual_port_ = new QLineEdit(QStringLiteral("80"), manual_box_);
  manual_port_->setObjectName(QStringLiteral("S8-02-port"));
  manual_port_->setAccessibleName(QStringLiteral("포트"));
  manual_port_->setValidator(new QIntValidator(1, 65535, manual_port_));
  mb->addWidget(manual_host_);
  mb->addWidget(manual_port_);
  box->addWidget(manual_box_);
  for (QLineEdit* e : {range_from_, range_to_, manual_host_, manual_port_}) {
    e->setFont(ui::monoFont(m::kTextBody));
    e->setFixedWidth(e == manual_port_ ? kPortInput : kIpInput);
    connect(e, &QLineEdit::returnPressed, this, &DiscoveryWizard::startSearch);
  }

  box->addWidget(divider(bar));
  box->addWidget(fieldLabel(QStringLiteral("검색 위치"), bar));
  nic_ = new QComboBox(bar);
  nic_->setObjectName(QStringLiteral("S8-03"));
  nic_->setAccessibleName(QStringLiteral("검색 위치"));
  nic_->addItem(QStringLiteral("서버 · 기본 경로"));
  nic_->setMinimumWidth(kNicWidth);
  nic_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
  // NIC 목록(GET /system/nics)을 받기 전 · 서버에 없으면 서버 기본 경로로만 검색한다(loadNics 가 켠다)
  markPending(nic_, kNicsEndpoint);
  connect(nic_, &QComboBox::currentIndexChanged, this, [this] {
    mismatch_.reset();  // 다른 NIC 을 고르면 앞 검색의 '망 다름' 은 뜻이 없다
    refreshNet();
  });
  box->addWidget(nic_);
  box->addWidget(new ui::HelpButton(
      QStringLiteral("S8-03 검색 위치"),
      QStringLiteral("검색은 이 PC 가 아니라 서버가 합니다. 카메라 망에 닿는 서버 NIC 을 고르세요."),
      QStringLiteral("관제 PC 와 카메라 망이 분리된 현장이 많아, 카메라와 통신하는 것은 언제나 서버입니다. 자동 검색 신호는 "
                     "라우터를 넘지 못하므로 다른 대역은 IP 범위로 검색합니다. 응답이 없고 고른 NIC 이 카메라 대역(시스템 설정 "
                     "camera_subnets)에 닿지 않으면 '망 다름' 과 닿는 NIC 을 알려 줍니다."),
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

  // 상태 — 기호(아이콘) + 굵은 낱말 + 흐린 설명, 검색 중이면 진행 막대
  auto* status = new QWidget(bar);
  status->setObjectName(QStringLiteral("S8-02-state"));
  status->setAccessibleName(QStringLiteral("검색 상태"));
  auto* sb = new QHBoxLayout(status);
  sb->setContentsMargins(0, 0, 0, 0);
  sb->setSpacing(m::kSpaceSm);
  status_icon_ = iconLabel(status);
  status_icon_->setObjectName(QStringLiteral("S8-02-status-icon"));
  status_word_ = new QLabel(status);
  status_word_->setObjectName(QStringLiteral("S8-02-status-word"));
  status_word_->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  status_ = muted({}, status, QStringLiteral("S8-02-status"));
  status_->setFont(ui::uiFont(m::kTextSm));
  progress_ = new ProgressStrip(status);
  progress_->setObjectName(QStringLiteral("S8-02-progress"));
  // 기호 · 낱말 · 설명을 한 덩어리로 오른쪽에 붙인다(캔버스 '○ 응답 0 3.0초') — 남는 너비는 앞 늘임이 받는다
  for (QLabel* l : {status_word_, status_}) l->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
  sb->addStretch(1);
  sb->addWidget(status_icon_);
  sb->addWidget(status_word_);
  sb->addWidget(status_);
  sb->addWidget(progress_);
  box->addWidget(status, 1);
  return bar;
}

QWidget* DiscoveryWizard::buildAccount(QWidget* parent) {
  auto* foot = new QWidget(parent);
  foot->setObjectName(QStringLiteral("S8-06"));
  foot->setAttribute(Qt::WA_StyledBackground);
  auto* box = new QHBoxLayout(foot);
  box->setContentsMargins(m::kSpaceXl, m::kSpaceLg + m::kSpace2xs, m::kSpaceXl, m::kSpaceLg + m::kSpace2xs);
  box->setSpacing(m::kSpaceLg + m::kSpace2xs);

  auto* left = new QVBoxLayout;
  left->setSpacing(m::kSpaceSm);
  auto* title = new QHBoxLayout;
  title->setSpacing(m::kSpaceSm);
  title->addWidget(strong(QStringLiteral("카메라 계정"), foot));
  account_count_ = muted({}, foot, QStringLiteral("S8-06-count"));
  title->addWidget(account_count_);
  title->addWidget(new ui::HelpButton(
      QStringLiteral("S8-06 공통 계정"),
      QStringLiteral("고른 카메라 모두에 같은 계정으로 접속합니다. 계정이 다른 카메라는 다음 단계에서 따로 입력합니다."),
      QStringLiteral("비밀번호는 서버가 암호화해 저장하고 이 PC 에는 남지 않습니다. RTSP Basic 인증은 기본으로 꺼져 있고 Digest 를 "
                     "씁니다. 켜면 고른 카메라 모두에 Basic 을 허용하므로(allow_basic_auth) 경고가 붙고 감사 로그에 남습니다. "
                     "인증이 실패하면 카메라 계정 잠김을 막으려고 자동으로 다시 시도하지 않습니다(S9-02)."),
      foot));
  title->addStretch();
  left->addLayout(title);
  auto* fields = new QHBoxLayout;
  fields->setSpacing(m::kSpaceMd);
  fields->addWidget(fieldLabel(QStringLiteral("사용자"), foot));
  user_ = new QLineEdit(foot);
  user_->setObjectName(QStringLiteral("S8-06-user"));
  user_->setAccessibleName(QStringLiteral("카메라 사용자"));
  user_->setFixedWidth(kUserInput);
  fields->addWidget(user_);
  fields->addWidget(fieldLabel(QStringLiteral("비밀번호"), foot));
  password_ = new QLineEdit(foot);
  password_->setObjectName(QStringLiteral("S8-06-password"));
  password_->setAccessibleName(QStringLiteral("카메라 비밀번호"));
  password_->setEchoMode(QLineEdit::Password);
  password_->setFixedWidth(kPasswordInput);
  fields->addWidget(password_);
  fields->addWidget(divider(foot));
  fields->addWidget(fieldLabel(QStringLiteral("Basic 허용"), foot));
  basic_ = new Switch(foot);
  basic_->setObjectName(QStringLiteral("S8-06-basic"));
  basic_->setAccessibleName(QStringLiteral("RTSP Basic 인증 허용"));
  connect(basic_, &Switch::toggled, this, [this] { refreshBasic(); });
  fields->addWidget(basic_);
  basic_icon_ = iconLabel(foot, {}, {}, m::kIconXs);
  basic_icon_->setObjectName(QStringLiteral("S8-06-basic-icon"));
  fields->addWidget(basic_icon_);
  basic_label_ = new QLabel(foot);
  basic_label_->setObjectName(QStringLiteral("S8-06-basic-label"));
  fields->addWidget(basic_label_);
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
  refreshBasic();
  return foot;
}

void DiscoveryWizard::refreshBasic() {
  // 캔버스 DCLogic toggleBasic: 꺼짐 · Digest ↔ ⚠ 허용 · 평문 자격 증명 · 감사 기록
  const bool on = basic_->isChecked();
  basic_->setProperty("basicAllowed", on);
  setIconOf(basic_icon_, on ? QStringLiteral("triangle-fill") : QString(), QStringLiteral("evt"), m::kIconXs);
  basic_label_->setText(on ? QStringLiteral("허용 · 평문 자격 증명 · 감사 기록") : QStringLiteral("꺼짐 · Digest"));
  basic_label_->setFont(ui::uiFont(m::kTextSm, on ? QFont::DemiBold : QFont::Normal));
  setTone(basic_label_, on ? QStringLiteral("evt") : QStringLiteral("tx3"));
}

void DiscoveryWizard::setMode(Mode mode) {
  if (mode_ != mode && status_->property("scanPhase").toString() == QLatin1String("running")) stopSearch();
  mode_ = mode;
  QAbstractButton* seg_button = modes_->button(static_cast<int>(mode));
  if (seg_button) seg_button->setChecked(true);
  if (mode != Mode::Range) moveFocusOff(range_box_, seg_button);
  if (mode != Mode::Manual) moveFocusOff(manual_box_, seg_button);
  range_box_->setVisible(mode == Mode::Range);
  manual_box_->setVisible(mode == Mode::Manual);
  if (mode == Mode::Range)
    range_from_->setFocus();
  else if (mode == Mode::Manual)
    manual_host_->setFocus();
  // 빈 결과 화면에서 방식을 바꾸면 결과 보기로(DCLogic toRange · toManual) — emptyAction 이 empty_dismissed_ 를 켠다
  if (result_body_ && result_body_->currentIndex() == 1) refreshResults();
}

void DiscoveryWizard::moveFocusOff(QWidget* leaving, QWidget* to) {
  QWidget* focus = QApplication::focusWidget();
  if (!leaving || !focus || (focus != leaving && !leaving->isAncestorOf(focus))) return;
  if (to && to->isVisible() && to->isEnabled()) {
    to->setFocus(Qt::OtherFocusReason);  // 키보드로 오던 중이면 링은 그대로 따라간다(focus_ring 은 직전 방식을 따른다)
  } else {
    focus->clearFocus();
  }
}

void DiscoveryWizard::setPhase(const QString& phase, const QString& text) {
  const bool running = phase == QLatin1String("running");
  status_->setProperty("scanPhase", phase);
  if (!text.isNull()) status_->setText(text);
  scan_->setVisible(!running);
  scan_->setText(searched_ ? QStringLiteral("다시 검색") : QStringLiteral("검색"));
  stop_->setVisible(running);
  progress_->setVisible(running);
  if (!running) progress_->setValue(0);
  if (phase == QLatin1String("idle") && text.isEmpty()) setStatus({}, {}, {}, {});
  if (next_) refreshSelection();  // 검색 중에는 [다음] 이 잠긴다
}

void DiscoveryWizard::setStatus(const QString& icon, const QString& tone, const QString& word, const QString& detail) {
  setIconOf(status_icon_, icon, tone.isEmpty() ? QStringLiteral("tx2") : tone, m::kIconXs + m::kSpace2xs);
  status_word_->setText(word);
  status_word_->setVisible(!word.isEmpty());
  setTone(status_word_, tone.isEmpty() ? QStringLiteral("tx") : tone);
  status_->setText(detail);
  status_->setProperty("tone", tone);
  status_->setFont(status_->property("scanPhase").toString() == QLatin1String("running") ? ui::monoFont(m::kTextSm)
                                                                                         : ui::uiFont(m::kTextSm));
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
  if (!deps_.rest || !allowed(kPermission)) return;
  poll_timer_.stop();
  const int gen = ++generation_;
  range_queue_.clear();
  range_inflight_ = 0;
  search_failed_ = false;

  if (mode_ == Mode::Range) {
    auto list = expandRange(range_from_->text(), range_to_->text());
    if (!list) {
      emit notice(QStringLiteral("IP 범위를 확인하세요 — 시작 ≤ 끝, 한 번에 최대 %1개").arg(kMaxRange));
      return;
    }
    beginRun();
    range_queue_ = *list;
    setPhase(QStringLiteral("running"));
    status_->setProperty("rangeTotal", range_queue_.size());
    setStatus(QStringLiteral("circle-notch"), QStringLiteral("ac"), QStringLiteral("조사 중"),
              QStringLiteral("0 / %1").arg(range_queue_.size()));
    refreshResults();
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
    beginRun();
    setPhase(QStringLiteral("running"));
    setStatus(QStringLiteral("circle-notch"), QStringLiteral("ac"), QStringLiteral("조사 중"),
              QStringLiteral("%1:%2").arg(host).arg(port));
    refreshResults();
    loadCameras([this, gen, host, port] {
      if (gen == generation_) probeHost(host, port, gen, true);
    });
    return;
  }

  beginRun();
  setPhase(QStringLiteral("running"));
  setStatus(QStringLiteral("circle-notch"), QStringLiteral("ac"), QStringLiteral("검색 중"),
            QStringLiteral("0.0 / %1초 · 응답 0").arg(kScanTimeoutMs / 1000.0, 0, 'f', 1));
  refreshResults();
  const auto scan = [this, gen] {
    if (gen != generation_) return;
    const qint64 started = QDateTime::currentMSecsSinceEpoch();
    QPointer<DiscoveryWizard> self(this);
    json body{{"timeout_ms", kScanTimeoutMs}};
    if (!nic().isEmpty()) body["nic"] = ss(nic());  // 검색 위치(S8-03) — 비면 서버 기본 경로
    deps_.rest->post(QStringLiteral("/api/v1/discovery/scan"), body,
                     [self, gen, started](net::ApiResult r) {
                       if (!self || gen != self->generation_) return;
                       const QString id = r.ok ? field(r.body, "scan_id") : QString();
                       if (id.isEmpty()) {
                         self->failSearch(r);
                         return;
                       }
                       self->pollScan(id, gen, started);
                     });
  };
  loadCameras([this, scan] {
    // NIC 목록을 묻는 중이면 답을 받은 뒤(고른 NIC 으로) 검색한다
    if (nics_pending_)
      nic_waiters_.push_back(scan);
    else
      scan();
  });
}

void DiscoveryWizard::beginRun() {
  searched_ = true;
  run_keys_.clear();
  empty_dismissed_ = false;
  stale_ = false;
  mismatch_.reset();
  refreshNet();
}

QString DiscoveryWizard::nic() const { return nic_ && nic_->isEnabled() ? nic_->currentData().toString() : QString(); }

void DiscoveryWizard::setNic(const QString& name) {
  const int i = nic_->findData(name);
  if (i >= 0) nic_->setCurrentIndex(i);
}

QString DiscoveryWizard::nicLabel() const {
  const QString name = nic();
  for (const Nic& n : nics_)
    if (n.name == name) return nicText(nic_node_, n);
  return QStringLiteral("서버 · 기본 경로");
}

void DiscoveryWizard::loadNics() {
  if (!deps_.rest || nics_pending_) return;
  nics_pending_ = true;
  QPointer<DiscoveryWizard> self(this);
  deps_.rest->get(QStringLiteral("/api/v1/system/nics"), [self](net::ApiResult r) {
    if (!self) return;
    self->nics_pending_ = false;
    // 기다리던 검색은 이 함수가 끝난 뒤(고른 NIC 이 정해진 뒤) 보낸다
    struct RunWaiters {
      QPointer<DiscoveryWizard> w;
      ~RunWaiters() {
        if (!w) return;
        auto waiters = std::move(w->nic_waiters_);
        w->nic_waiters_.clear();
        for (auto& f : waiters) f();
      }
    } run{self};
    const auto list = r.ok ? parseNics(r.body) : std::vector<Nic>{};
    if (list.empty()) {
      // 서버에 없거나(404) 권한 · 오류 — 서버 기본 경로로만 검색한다(비활성 + 원인 툴팁)
      const Probe p = ui::kit::classifyProbe(r);
      markPending(self->nic_, kNicsEndpoint);
      if (p == Probe::NoPermission) {
        self->nic_->setProperty("screenState", QStringLiteral("no_permission"));
        self->nic_->setToolTip(ui::kit::permissionTooltip(kPermission));
      } else if (p == Probe::Error) {
        self->nic_->setProperty("screenState", QStringLiteral("error"));
        self->nic_->setToolTip(QStringLiteral("NIC 목록을 받지 못해 서버 기본 경로로 검색합니다 — ") +
                               (r.error.message.isEmpty() ? QStringLiteral("서버 오류") : r.error.message));
      }
      return;
    }
    self->nics_ = list;
    self->camera_subnets_ = cameraSubnets(r.body);
    self->nic_node_ = field(r.body, "node");
    self->nics_loaded_ = true;
    const QSignalBlocker block(self->nic_);
    self->nic_->clear();
    for (const Nic& n : list) self->nic_->addItem(nicText(self->nic_node_, n), n.name);
    markReady(self->nic_);
    self->refreshNet();
    self->refreshResults();
  });
}

void DiscoveryWizard::refreshNet() {
  if (!net_bar_) return;
  const bool show = mismatch_.has_value() && step_ == Step::Search && !stale_ && !search_failed_;
  net_bar_->parentWidget()->setVisible(show);
  if (!show) return;
  QString cidr;
  for (const Nic& n : nics_)
    if (n.name == nic()) cidr = n.cidr;
  net_text_->setText(QStringLiteral("%1 %2 · 대상 %3").arg(nic(), cidr, mismatch_->target));
  net_switch_->setText(QStringLiteral("%1 로 다시 검색").arg(mismatch_->suggest));
  net_switch_->setVisible(!mismatch_->suggest.isEmpty());
  net_switch_->setEnabled(allowed(kPermission));
}

void DiscoveryWizard::mergeRun(std::vector<Found> rows) {
  markRegistered(rows, cameras_);
  for (Found& f : rows) {
    noteFor(f, cameras_);
    if (!run_keys_.contains(f.key)) run_keys_ << f.key;
    mergeFound(found_, std::move(f));
  }
  // 합친 줄은 직접 조사한 결과 · 자동 검색이 준 EPR 을 이어받으므로 합친 뒤에 등록 여부 · 비고를 다시 정한다
  markRegistered(found_, cameras_);
  for (Found& row : found_) noteFor(row, cameras_);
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
      const double total = kScanTimeoutMs / 1000.0;
      const double sec = std::min((QDateTime::currentMSecsSinceEpoch() - started_ms) / 1000.0, total);
      // 응답한 카메라는 검색 중에도 표에 쌓는다(캔버스 '수집 중 · n' · '응답 n')
      std::vector<Found> rows = parseScan(r.body);
      const size_t answered = rows.size();
      self->mergeRun(std::move(rows));
      self->setStatus(QStringLiteral("circle-notch"), QStringLiteral("ac"), QStringLiteral("검색 중"),
                      QStringLiteral("%1 / %2초 · 응답 %3").arg(sec, 0, 'f', 1).arg(total, 0, 'f', 1).arg(answered));
      self->progress_->setValue(sec / total);
      self->refreshResults();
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
  }
  mergeRun(std::move(rows));
  setPhase(QStringLiteral("done"));
  const QString secs = QStringLiteral("%1초").arg(kScanTimeoutMs / 1000.0, 0, 'f', 1);
  // 응답 0 + 고른 NIC 이 카메라 대역에 닿지 않으면 망 다름(캔버스 '⚠ 응답 0 · 망 다름')
  if (fresh + registered == 0) mismatch_ = netMismatch(nics_, nic(), camera_subnets_);
  if (fresh + registered == 0 && mismatch_)
    setStatus(QStringLiteral("triangle-fill"), QStringLiteral("evt"), QStringLiteral("응답 0"), QStringLiteral("망 다름"));
  else if (fresh + registered == 0)
    setStatus(QStringLiteral("circle"), QStringLiteral("tx2"), QStringLiteral("응답 0"), secs);
  else
    setStatus(QStringLiteral("check-circle-fill"), QStringLiteral("okt"), QStringLiteral("완료"),
              QStringLiteral("%1 · 응답 %2 (신규 %3 · 등록됨 %4)").arg(secs).arg(fresh + registered).arg(fresh).arg(registered));
  refreshNet();
  refreshResults();
}

void DiscoveryWizard::probeNextRange(int generation) {
  if (generation != generation_) return;
  if (range_queue_.isEmpty()) {
    if (range_inflight_ == 0) {
      const auto n = std::count_if(found_.begin(), found_.end(), [](const Found& f) { return !f.probe.is_null(); });
      setPhase(QStringLiteral("done"));
      setStatus(QStringLiteral("check-circle-fill"), QStringLiteral("okt"), QStringLiteral("완료"),
                QStringLiteral("응답 %1 · 조사 %2").arg(n).arg(status_->property("rangeTotal").toInt()));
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
                     const bool ok = reached(probe);
                     if (keep_unreached || ok) {
                       std::vector<Found> one;
                       one.push_back(std::move(f));
                       self->mergeRun(std::move(one));
                     }
                     if (keep_unreached) {
                       self->setPhase(QStringLiteral("done"));
                       const QString where = QStringLiteral("%1:%2").arg(host).arg(port);
                       if (ok)
                         self->setStatus(QStringLiteral("check-circle-fill"), QStringLiteral("okt"), QStringLiteral("완료"), where);
                       else
                         self->setStatus(QStringLiteral("x-circle-fill"), QStringLiteral("rect"), QStringLiteral("응답 없음"), where);
                       self->refreshResults();
                       return;
                     }
                     --self->range_inflight_;
                     const int total = self->status_->property("rangeTotal").toInt();
                     const int done = total - static_cast<int>(self->range_queue_.size()) - self->range_inflight_;
                     self->setStatus(QStringLiteral("circle-notch"), QStringLiteral("ac"), QStringLiteral("조사 중"),
                                     QStringLiteral("%1 / %2").arg(done).arg(total));
                     self->progress_->setValue(total > 0 ? double(done) / total : 0);
                     self->refreshResults();
                     self->probeNextRange(generation);
                   });
}

bool DiscoveryWizard::failSearch(const net::ApiResult& result) {
  ++generation_;
  range_queue_.clear();
  range_inflight_ = 0;
  search_failed_ = true;
  mismatch_.reset();
  refreshNet();
  setPhase(QStringLiteral("idle"), QString());
  const Probe kind = ui::kit::classifyProbe(result);
  if (kind != Probe::ServerPending && kind != Probe::NoPermission && !found_.empty()) {
    // 오류 — 직전 결과를 흐리게 남기고 원인 + [다시 검색](공통 규칙 '화면 상태: 오류')
    stale_ = true;
    search_failed_ = false;
    const QString why = result.error.message.isEmpty() ? QStringLiteral("서버 오류") : result.error.message;
    setStatus(QStringLiteral("x-circle-fill"), QStringLiteral("rect"), QStringLiteral("검색하지 못했습니다"),
              why + QStringLiteral(" · 직전 결과"));
    refreshResults();
    return true;
  }
  setStatus(QStringLiteral("x-circle-fill"), QStringLiteral("rect"), QStringLiteral("검색하지 못했습니다"), {});
  ui::kit::applyProbe(result_state_, kind, result, {kScanEndpoint, kProbeEndpoint}, kPermission);
  return true;
}

void DiscoveryWizard::stopSearch() {
  ++generation_;
  poll_timer_.stop();
  range_queue_.clear();
  range_inflight_ = 0;
  setPhase(QStringLiteral("done"));
  setStatus(QStringLiteral("circle"), QStringLiteral("tx2"), QStringLiteral("중지"), QStringLiteral("결과 %1").arg(found_.size()));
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
  const bool running = status_->property("scanPhase").toString() == QLatin1String("running");
  int hidden = 0;
  for (const Found& f : found_) {
    // 검색 중에는 이번 검색이 모은 줄만 쌓는다(캔버스 '수집 중 · n' — 끝나면 앞 결과와 합친 표)
    if (running && !run_keys_.contains(f.key)) continue;
    if (hide_registered_ && f.kind == NoteKind::Registered) {
      ++hidden;
      continue;
    }
    const bool reg = f.kind == NoteKind::Registered;
    const QString dim = reg ? QStringLiteral("tx4") : QString();
    auto* check = cell({});
    check->setData(f.key, Qt::UserRole);
    if (selectable(f)) {
      check->setCheckable(true);
      check->setCheckState(selected_.contains(f.key) ? Qt::Checked : Qt::Unchecked);
      check->setData(selected_.contains(f.key), kRowSelRole);
      check->setAccessibleText(hostPort(f) + QStringLiteral(" 선택"));
    } else {
      check->setText(QStringLiteral("—"));
      check->setData(QStringLiteral("tx4"), kTokenRole);
      check->setTextAlignment(Qt::AlignCenter);
    }
    const auto orDash = [](const QString& s) { return s.isEmpty() ? QStringLiteral("—") : s; };
    auto* onvif = cell(f.profiles.join(QLatin1Char(' ')));
    onvif->setData(f.profiles, kChipsRole);
    auto* note = cell(stripMark(f.note), noteToken(f.kind));
    note->setData(noteIcon(f.kind), kIconRole);
    note->setData(static_cast<int>(f.kind), Qt::UserRole + 1);
    note->setAccessibleText(f.note);
    QList<QStandardItem*> row{check,
                              monoCell(hostPort(f), dim),
                              cell(orDash(f.vendor), dim),
                              cell(orDash(f.model), dim),
                              monoCell(orDash(f.mac), reg ? dim : QStringLiteral("tx3")),
                              onvif,
                              // 응답 없음은 Scopes 를 모른다("—"), 응답했는데 알린 것이 없으면 "(없음)"
                              cell(!f.scopes.isEmpty()           ? f.scopes
                                   : f.kind == NoteKind::Bad ? QStringLiteral("—")
                                                             : QStringLiteral("(없음)"),
                                   reg ? dim : QStringLiteral("tx2")),
                              note};
    results_->appendRow(row);
  }
  const int shown = results_->rowCount();
  count_->setText(running       ? QStringLiteral("수집 중 · %1").arg(shown)
                  : hidden > 0 ? QStringLiteral("%1 표시 · 등록됨 숨김").arg(shown)
                               : QStringLiteral("%1 표시").arg(shown));
  count_->setProperty("shown", shown);
  count_->setProperty("hidden", hidden);
  result_table_->viewport()->update();
  result_table_->setMaximumHeight(result_table_->horizontalHeader()->height() + std::max(shown, 1) * kResultRow + 2);
  waiting_->setVisible(running);
  // 오류 뒤 직전 결과 — 흐리게(표를 잠가 델리게이트가 kDisabledOpacity 로 그린다), [다시 검색] 으로 풀린다
  result_table_->setEnabled(!stale_);
  result_table_->setToolTip(stale_ ? QStringLiteral("검색하지 못해 직전 결과를 보여 줍니다 — [다시 검색]") : QString());

  results_head_->setVisible(true);
  if (search_failed_ && shown == 0) {
    // 서버 준비 중 · 권한 없음 · 오류 카드는 그대로 둔다
  } else if (shown > 0 || running || empty_dismissed_) {
    // 빈 상태에서 [IP 범위로 검색] · [직접 입력] 을 누르면 결과 보기(빈 표)로 — DCLogic toRange · toManual view='result'
    result_body_->setCurrentIndex(0);
    result_state_->showReady();
    if (stale_) result_state_->setProperty("screenState", QStringLiteral("error"));
  } else {
    // 빈 상태 — 원인 + 다음 행동(캔버스 '0대': [IP 범위로 검색] [직접 입력])
    const QString where = nicLabel();  // 캔버스 "서버 NODE-A · eth1 10.0.0.0/16"
    auto setAction = [](QPushButton* b, const QString& text, const QString& action) {
      b->setText(text);
      b->setProperty("action", action);
      b->setVisible(!text.isEmpty());
    };
    if (!searched_) {
      empty_title_->setText(QStringLiteral("아직 검색하지 않았습니다"));
      empty_sub_->setText(QStringLiteral("%1 · 자동 검색 %2초").arg(where).arg(kScanTimeoutMs / 1000.0, 0, 'f', 1));
      setAction(empty_primary_, QStringLiteral("자동 검색"), QStringLiteral("search"));
      setAction(empty_secondary_, QStringLiteral("직접 입력"), QStringLiteral("manual"));
    } else if (hidden > 0) {
      empty_title_->setText(QStringLiteral("새 카메라가 없습니다"));
      empty_sub_->setText(QStringLiteral("응답한 %1대는 모두 이미 등록되어 있습니다").arg(hidden));
      setAction(empty_primary_, QStringLiteral("등록됨 보이기"), QStringLiteral("show_registered"));
      setAction(empty_secondary_, QStringLiteral("IP 범위로 검색"), QStringLiteral("range"));
    } else if (mismatch_) {
      // 망 다름(캔버스 '망 다름'): 고른 NIC 에서 대상 대역이 닿지 않는다
      empty_title_->setText(QStringLiteral("이 대역에서 응답 없음"));
      empty_sub_->setText(QStringLiteral("대상 %1 · %2 에서 닿지 않음").arg(mismatch_->target, nic()));
      setAction(empty_primary_, QStringLiteral("IP 범위로 검색"), QStringLiteral("range"));
      setAction(empty_secondary_, QStringLiteral("직접 입력"), QStringLiteral("manual"));
    } else {
      empty_title_->setText(QStringLiteral("응답한 카메라가 없습니다"));
      empty_sub_->setText(mode_ == Mode::Auto ? QStringLiteral("%1 · %2초").arg(where).arg(kScanTimeoutMs / 1000.0, 0, 'f', 1)
                                              : where);
      setAction(empty_primary_, mode_ == Mode::Range ? QString() : QStringLiteral("IP 범위로 검색"), QStringLiteral("range"));
      setAction(empty_secondary_, mode_ == Mode::Manual ? QString() : QStringLiteral("직접 입력"), QStringLiteral("manual"));
    }
    result_body_->setCurrentIndex(1);
    results_head_->setVisible(hidden > 0);  // 숨긴 것이 있을 때만 [등록됨 숨기기] 가 뜻이 있다
    result_state_->showReady();
    result_state_->setProperty("screenState", QStringLiteral("empty"));
  }
  refreshSelection();
}

void DiscoveryWizard::refreshSelection() {
  // 표의 체크 · 고른 행 바탕을 선택에 맞춘다
  syncing_ = true;
  for (int r = 0; r < results_->rowCount(); ++r) {
    QStandardItem* it = results_->item(r, ColCheck);
    if (!it || !it->isCheckable()) continue;
    const bool on = selected_.contains(it->data(Qt::UserRole).toString());
    if ((it->checkState() == Qt::Checked) != on) it->setCheckState(on ? Qt::Checked : Qt::Unchecked);
    if (it->data(kRowSelRole).toBool() != on) it->setData(on, kRowSelRole);
  }
  syncing_ = false;
  result_table_->viewport()->update();

  const int n = static_cast<int>(selected_.size());
  const bool can = allowed(kPermission);
  // 검색 중에는 넘어가지 않는다(캔버스 DCLogic: 검색 중 selCount = 0 — 계정 머리도 "선택 0대") — [중지] 하거나 끝나기를
  // 기다린다. 고른 것은 그대로 두었다가 검색이 끝나면 다시 센다.
  const bool scanning = status_->property("scanPhase").toString() == QLatin1String("running");
  account_count_->setText(QStringLiteral("· 선택 %1대").arg(scanning ? 0 : n));
  account_count_->setProperty("selCount", scanning ? 0 : n);
  next_->setEnabled(n > 0 && can && !scanning);
  next_->setText(n > 0 && !scanning ? QStringLiteral("다음: 기능 조사 · %1대").arg(n) : QStringLiteral("다음: 기능 조사"));
  next_->setToolTip(!can      ? ui::kit::permissionTooltip(kPermission)
                    : scanning ? QStringLiteral("검색이 끝나면 넘어갈 수 있습니다")
                    : n > 0    ? QString()
                               : QStringLiteral("카메라를 하나 이상 고르세요"));
  const int selectable_count =
      static_cast<int>(std::count_if(found_.begin(), found_.end(), [](const Found& f) { return selectable(f); }));
  const QSignalBlocker block(all_);
  all_->setEnabled(selectable_count > 0);
  all_->setChecked(selectable_count > 0 && n == selectable_count);
}

void DiscoveryWizard::refreshPermissions() {
  const bool discover = allowed(kPermission);
  scan_->setEnabled(discover);
  scan_->setToolTip(discover ? QString() : ui::kit::permissionTooltip(kPermission));
  refreshSelection();
  if (step_ == Step::Probe) refreshProbe();
}

// ---- S9 기능 조사 ----

QWidget* DiscoveryWizard::buildProbePage() {
  auto* page = new QWidget(this);
  page->setObjectName(QStringLiteral("S9"));
  auto* outer = new QVBoxLayout(page);
  outer->setContentsMargins(0, 0, 0, 0);
  outer->setSpacing(0);

  // 본문(조사 단계 · 사다리 | 권고 · 기능 요약)은 캔버스처럼 길어지면 함께 굴린다
  auto* scroll = new QScrollArea(page);
  scroll->setObjectName(QStringLiteral("S9-scroll"));
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  // 굴림 틀 자체는 포커스를 받지 않는다 — 받으면 바닥 줄 위에 화면 너비의 포커스 선이 생긴다(안의 표 · 버튼이 받는다)
  scroll->setFocusPolicy(Qt::NoFocus);
  auto* body_w = new QWidget;
  body_w->setObjectName(QStringLiteral("S9-body"));
  auto* body = new QHBoxLayout(body_w);
  body->setContentsMargins(0, 0, 0, 0);
  body->setSpacing(0);
  scroll->setWidget(body_w);
  outer->addWidget(scroll, 1);

  auto* main = new QWidget(body_w);
  main->setObjectName(QStringLiteral("S9-main"));
  auto* col = new QVBoxLayout(main);
  col->setContentsMargins(m::kSpaceXl, m::kSpaceLg + m::kSpace2xs, m::kSpaceXl, m::kSpaceLg + m::kSpace2xs);
  col->setSpacing(m::kSpaceLg);
  body->addWidget(main, 1);

  auto* head = new QHBoxLayout;
  head->setSpacing(m::kSpaceMd);
  head->addWidget(strong(QStringLiteral("조사 단계"), main));
  head->addWidget(new ui::HelpButton(
      QStringLiteral("S9-01 조사 단계"),
      QStringLiteral("서버가 카메라마다 ONVIF 10단계를 차례로 묻고 결과를 저장합니다. 칸 아래 숫자는 걸린 ms 입니다."),
      QStringLiteral("성공(✓) · 일부 지원(주의) · 실패(✕) · 진행 중(…) · 대기(·) · 해당 없음(—). 1 시각 · 2 장치 · 3 서비스 · 4 미디어 · "
                     "5 인코더 옵션 · 6 PTZ · 7 영상 · 8 이벤트 · 9 IO · 10 녹화(Profile G). 칸에 마우스를 올리면 실패 원인이 "
                     "보입니다(실패한 단계 아래 숫자는 HTTP 코드). 카메라 이름을 누르면 아래에 그 카메라의 프로파일이 나옵니다. "
                     "조사는 한 번에 끝나는 요청이라 조사 중에는 걸린 시간만 보이고, 응답이 오면 단계마다 결과를 그립니다. RTSP Basic 인증만 되는 카메라는 상태가 ⚠ basic_only 이며, "
                     "카메라별로 허용해야 녹화합니다(경고 · 감사)."),
      main));
  head->addStretch();
  reprobe_ = ui::kit::ghostButton(QStringLiteral("재조사"), main);
  ui::kit::setButtonSmall(reprobe_);
  reprobe_->setObjectName(QStringLiteral("S9-01-reprobe"));
  reprobe_->setToolTip(QStringLiteral("고른 카메라를 처음부터 다시 조사"));
  connect(reprobe_, &QPushButton::clicked, this, [this] { reprobe(current_); });
  head->addWidget(reprobe_);
  cancel_probe_ = ui::kit::ghostButton(QStringLiteral("조사 취소"), main);
  ui::kit::setButtonSmall(cancel_probe_);
  cancel_probe_->setObjectName(QStringLiteral("S9-01-cancel"));
  cancel_probe_->setToolTip(QStringLiteral("조사 중인 카메라의 응답을 더 기다리지 않습니다(서버의 조사는 끝까지 돌 수 있습니다)"));
  cancel_probe_->hide();
  connect(cancel_probe_, &QPushButton::clicked, this, &DiscoveryWizard::cancelProbes);
  head->addWidget(cancel_probe_);
  probe_tick_.setInterval(1000);
  probe_tick_.setTimerType(Qt::PreciseTimer);  // 초 글자가 건너뛰지 않게
  connect(&probe_tick_, &QTimer::timeout, this, &DiscoveryWizard::tickProbe);
  col->addLayout(head);

  probe_rows_ = new QStandardItemModel(0, kStepCount + 2, this);
  QStringList labels{QStringLiteral("카메라")};
  for (int i = 0; i < kStepCount; ++i) labels << QStringLiteral("%1\n%2").arg(i + 1).arg(stepName(i));
  labels << QStringLiteral("상태");
  probe_rows_->setHorizontalHeaderLabels(labels);
  probe_table_ = new ui::kit::DataTable(main);
  probe_table_->setObjectName(QStringLiteral("S9-01"));
  probe_table_->setItemDelegate(new CellDelegate(probe_table_));
  probe_table_->setModel(probe_rows_);
  probe_table_->setSortingEnabled(false);
  probe_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  probe_table_->setFrameShape(QFrame::NoFrame);
  probe_table_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  probe_table_->verticalHeader()->setDefaultSectionSize(kProbeRow);
  auto* ph = probe_table_->horizontalHeader();
  ph->setFixedHeight(m::kRow + m::kSpaceMd);  // 번호 · 단계 이름 두 줄
  ph->setDefaultAlignment(Qt::AlignCenter);
  ph->setStretchLastSection(false);
  ph->resizeSection(0, 170);
  for (int i = 1; i <= kStepCount; ++i) ph->setSectionResizeMode(i, QHeaderView::Stretch);
  ph->resizeSection(kStepCount + 1, 110);
  connect(probe_table_->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
          [this](const QModelIndex& cur) {
            if (cur.isValid() && cur.row() != current_) setCurrentTarget(cur.row());
          });
  col->addWidget(probe_table_);
  // 모든 카메라의 조사 요청이 서버 준비 중(404) · 권한 없음(403)이면 화면 상태 카드
  probe_state_ = new ui::kit::ScreenState(nullptr, main);
  probe_state_->setObjectName(QStringLiteral("S9-01-state"));
  probe_state_->setMinimumHeight(kStateCard);
  probe_state_->showReady();
  probe_state_->setVisible(false);
  col->addWidget(probe_state_);
  col->addWidget(buildAuth(main));

  // basic_only — RTSP Basic 인증만 되는 카메라는 카메라별로 허용해야 녹화한다(경고 · 감사, 설계 S9-01 · 569)
  basic_bar_ = new QWidget(main);
  basic_bar_->setObjectName(QStringLiteral("S9-01-basic"));
  basic_bar_->setAttribute(Qt::WA_StyledBackground);
  basic_bar_->setAccessibleName(QStringLiteral("Basic 인증만 되는 카메라"));
  {
    auto* bb = new QHBoxLayout(basic_bar_);
    bb->setContentsMargins(m::kSpaceLg, m::kSpaceMd + m::kSpace2xs, m::kSpaceLg, m::kSpaceMd + m::kSpace2xs);
    bb->setSpacing(m::kSpaceMd + m::kSpace2xs);
    bb->addWidget(iconLabel(basic_bar_, QStringLiteral("triangle-fill"), QStringLiteral("evt"), m::kIconXs));
    auto* title = new QLabel(QStringLiteral("Basic 인증만 지원"), basic_bar_);
    title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
    setTone(title, QStringLiteral("evt"));
    bb->addWidget(title);
    basic_bar_target_ = new QLabel(basic_bar_);
    basic_bar_target_->setObjectName(QStringLiteral("S9-01-basic-target"));
    bb->addWidget(basic_bar_target_);
    basic_bar_host_ = muted({}, basic_bar_);
    basic_bar_host_->setFont(ui::monoFont(m::kTextSm));
    bb->addWidget(basic_bar_host_);
    auto* chip = new QLabel(QStringLiteral("basic_only"), basic_bar_);
    chip->setProperty("role", QStringLiteral("chip"));
    chip->setFont(ui::monoFont(m::kTextXs));
    bb->addWidget(chip);
    bb->addWidget(new ui::HelpButton(
        QStringLiteral("basic_only"),
        QStringLiteral("이 카메라는 RTSP Basic 인증만 됩니다. Basic 은 자격 증명이 평문으로 오가므로 기본으로 막혀 있습니다."),
        QStringLiteral("허용하면 이 카메라에만 Basic 을 쓰고(allow_basic_auth) 감사 로그에 남습니다. 허용하지 않으면 접속 정보만 "
                       "등록하고 녹화는 하지 않습니다 — 카메라 펌웨어에서 Digest 를 켜는 것이 먼저입니다."),
        basic_bar_));
    bb->addStretch();
    basic_bar_state_ = new QLabel(basic_bar_);
    basic_bar_state_->setObjectName(QStringLiteral("S9-01-basic-state"));
    basic_bar_state_->setFont(ui::uiFont(m::kTextSm));
    bb->addWidget(basic_bar_state_);
    basic_bar_allow_ = ui::kit::secondaryButton({}, basic_bar_);
    basic_bar_allow_->setObjectName(QStringLiteral("S9-01-basic-allow"));
    ui::kit::setButtonSmall(basic_bar_allow_);
    connect(basic_bar_allow_, &QPushButton::clicked, this, [this] {
      const int i = basic_bar_->property("target").toInt();
      if (i < 0 || i >= static_cast<int>(targets_.size())) return;
      targets_[i].allow_basic = !targets_[i].allow_basic;
      refreshProbe();
    });
    bb->addWidget(basic_bar_allow_);
  }
  basic_bar_->setVisible(false);
  col->addWidget(basic_bar_);

  auto* lhead = new QHBoxLayout;
  lhead->setSpacing(m::kSpaceMd);
  auto* ltitle = strong(QStringLiteral("프로파일 사다리"), main);
  ltitle->setObjectName(QStringLiteral("S9-03"));
  lhead->addWidget(ltitle);
  ladder_camera_ = new QLabel(main);
  ladder_camera_->setObjectName(QStringLiteral("S9-03-camera"));
  ladder_camera_->setProperty("role", QStringLiteral("chip"));
  ladder_camera_->setFont(ui::uiFont(m::kTextXs));
  lhead->addWidget(ladder_camera_);
  lhead->addWidget(new ui::HelpButton(
      QStringLiteral("S9-03 프로파일 사다리"),
      QStringLiteral("녹화 채널은 항상 받고, 라이브는 타일 크기에 맞춰 사다리에서 고릅니다. 자동 표시는 서버가 고른 값입니다."),
      QStringLiteral("자동 규칙: 녹화 = 해상도 최대(같으면 H.265 우선) · 라이브 = 너비 1280 이하 중 최대 · 3단계 = 남은 것 중 "
                     "최대(큰 타일 · 전체 화면용). 카메라 세션 한도(조사 값, 없으면 3) 안에서만 엽니다. MJPEG 은 사다리에 넣지 "
                     "않습니다. 고른 단계는 등록 때 카메라 ladder 로 저장합니다."),
      main));
  lhead->addStretch();
  sessions_ = new QLabel(main);
  sessions_->setObjectName(QStringLiteral("S9-03-sessions"));
  sessions_->setFont(ui::uiFont(m::kTextSm, QFont::Medium));
  lhead->addWidget(sessions_);
  col->addLayout(lhead);

  ladder_box_ = new QWidget(main);
  auto* lb = new QVBoxLayout(ladder_box_);
  lb->setContentsMargins(0, 0, 0, 0);
  lb->setSpacing(m::kSpaceMd + m::kSpace2xs);
  auto* cards = new QHBoxLayout;
  cards->setSpacing(m::kSpaceMd);
  const char* ids[] = {"S9-03-record", "S9-03-live", "S9-03-third"};
  for (int i = 0; i < 3; ++i) {
    LadderCard& c = ladder_[i];
    c.box = new QFrame(ladder_box_);
    c.box->setObjectName(QString::fromLatin1(ids[i]));
    c.box->setProperty("role", QStringLiteral("ladder"));
    auto* v = new QVBoxLayout(c.box);
    v->setContentsMargins(m::kSpaceMd + m::kSpace2xs, m::kSpaceMd, m::kSpaceMd + m::kSpace2xs, m::kSpaceMd);
    v->setSpacing(m::kSpace2xs);
    c.role = muted({}, c.box);
    c.role->setFont(ui::uiFont(m::kTextXs));
    c.res = new QLabel(c.box);
    c.res->setFont(ui::monoFont(m::kTextBody, QFont::Medium));
    c.sub = muted({}, c.box);
    c.sub->setFont(ui::uiFont(m::kTextXs));
    v->addWidget(c.role);
    v->addWidget(c.res);
    v->addWidget(c.sub);
    cards->addWidget(c.box, 1);
  }
  lb->addLayout(cards);

  profile_rows_ = new QStandardItemModel(0, PColumns, this);
  profile_rows_->setHorizontalHeaderLabels({QStringLiteral("토큰"), QStringLiteral("코덱"), QStringLiteral("해상도"),
                                            QStringLiteral("fps"), QStringLiteral("비트레이트"), QStringLiteral("GOP"),
                                            QStringLiteral("녹화"), QStringLiteral("라이브"), QStringLiteral("3단계")});
  profile_table_ = new ui::kit::DataTable(ladder_box_);
  profile_table_->setObjectName(QStringLiteral("S9-03-table"));
  profile_table_->setItemDelegate(new CellDelegate(profile_table_));
  profile_table_->setModel(profile_rows_);
  profile_table_->setSortingEnabled(false);
  profile_table_->setSelectionMode(QAbstractItemView::NoSelection);
  profile_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  profile_table_->setFrameShape(QFrame::NoFrame);
  profile_table_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  profile_table_->verticalHeader()->setDefaultSectionSize(kProfileRow);
  auto* hh = profile_table_->horizontalHeader();
  hh->setFixedHeight(m::kRow + m::kSpaceXs);
  hh->setStretchLastSection(false);
  const int pw[] = {130, 70, 100, 50, 130, 100};  // 캔버스 grid-template-columns
  for (int c = 0; c <= PColGop; ++c) hh->resizeSection(c, pw[c]);
  for (int c = PColRecord; c < PColumns; ++c) hh->setSectionResizeMode(c, QHeaderView::Stretch);
  // 녹화 · 라이브 · 3단계 칸은 라디오 — 누른 칸의 프로파일을 그 역할로 고른다
  const auto pick = [this](const QModelIndex& index) {
    if (!index.isValid() || index.column() < PColRecord) return;
    const QModelIndex tok = profile_rows_->index(index.row(), PColToken);
    if (!profile_rows_->data(tok, Qt::UserRole).toBool()) return;  // MJPEG
    const QString token = profile_rows_->data(tok, Qt::UserRole + 1).toString();
    if (index.column() == PColThird)
      pickThird(token);
    else
      pickProfile(token, index.column() == PColRecord);
  };
  connect(profile_table_, &QAbstractItemView::clicked, this, pick);
  connect(profile_table_, &QAbstractItemView::activated, this, pick);
  lb->addWidget(profile_table_);
  third_none_ = new QRadioButton(QStringLiteral("3단계 안 씀"), ladder_box_);
  third_none_->setObjectName(QStringLiteral("S9-03-third-none"));
  third_none_->setFont(ui::uiFont(m::kTextSm));
  third_none_->setAutoExclusive(false);
  connect(third_none_, &QRadioButton::clicked, this, [this] { pickThird(QStringLiteral("none")); });
  auto* none_row = new QHBoxLayout;
  none_row->addStretch();
  none_row->addWidget(third_none_);
  lb->addLayout(none_row);
  col->addWidget(ladder_box_);
  no_profile_ = new QLabel(main);
  no_profile_->setObjectName(QStringLiteral("S9-03-empty"));
  no_profile_->setAlignment(Qt::AlignCenter);
  no_profile_->setWordWrap(true);
  col->addWidget(no_profile_);
  col->addStretch();

  body->addWidget(buildSide(body_w));

  auto* foot = new QWidget(page);
  foot->setObjectName(QStringLiteral("S9-foot"));
  foot->setAttribute(Qt::WA_StyledBackground);
  auto* fb = new QHBoxLayout(foot);
  fb->setContentsMargins(m::kSpaceXl, m::kSpaceLg, m::kSpaceXl, m::kSpaceLg);
  fb->setSpacing(m::kSpaceMd + m::kSpace2xs);
  QPushButton* back = ui::kit::secondaryButton(QStringLiteral("이전"), foot);
  back->setObjectName(QStringLiteral("S9-back"));
  connect(back, &QPushButton::clicked, this, &DiscoveryWizard::goSearch);
  fb->addWidget(back);
  fb->addStretch();
  probe_note_ = muted({}, foot, QStringLiteral("S9-note"));
  probe_note_->setFont(ui::uiFont(m::kTextSm));
  fb->addWidget(probe_note_);
  register_ = ui::kit::primaryButton(QStringLiteral("다음: 지역 · 그룹"), foot);
  register_->setObjectName(QStringLiteral("S9-next"));
  connect(register_, &QPushButton::clicked, this, &DiscoveryWizard::registerAll);
  fb->addWidget(register_);
  outer->addWidget(foot);
  return page;
}

QWidget* DiscoveryWizard::buildAuth(QWidget* parent) {
  // 인증 실패 · 카메라 잠김 — 자동으로 다시 시도하지 않고 사람의 입력을 기다린다
  auth_ = new QWidget(parent);
  auth_->setObjectName(QStringLiteral("S9-02"));
  auth_->setAttribute(Qt::WA_StyledBackground);
  auth_->setAccessibleName(QStringLiteral("인증 실패"));
  auto* v = new QVBoxLayout(auth_);
  v->setContentsMargins(m::kSpaceLg, m::kSpaceMd + m::kSpace2xs, m::kSpaceLg, m::kSpaceMd + m::kSpace2xs);
  v->setSpacing(m::kSpaceMd);
  auto* top = new QHBoxLayout;
  top->setSpacing(m::kSpaceMd + m::kSpace2xs);
  auth_icon_ = iconLabel(auth_, QStringLiteral("x-circle-fill"), QStringLiteral("rect"), m::kIcon - 1);
  auth_icon_->setObjectName(QStringLiteral("S9-02-icon"));
  top->addWidget(auth_icon_);
  auth_title_ = new QLabel(auth_);
  auth_title_->setObjectName(QStringLiteral("S9-02-title"));
  auth_title_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  setTone(auth_title_, QStringLiteral("rect"));
  top->addWidget(auth_title_);
  auth_target_ = new QLabel(auth_);
  auth_target_->setObjectName(QStringLiteral("S9-02-target"));
  auth_target_->setTextFormat(Qt::PlainText);
  auth_host_ = muted({}, auth_, QStringLiteral("S9-02-host"));  // 캔버스: 이름 + 고정폭 흐린 주소
  auth_host_->setFont(ui::monoFont(m::kTextSm));
  auto* target = new QHBoxLayout;
  target->setSpacing(m::kSpaceXs);
  target->addWidget(auth_target_);
  target->addWidget(auth_host_);
  top->addLayout(target);
  auth_chip_ = new QLabel(auth_);
  auth_chip_->setObjectName(QStringLiteral("S9-02-chip"));
  auth_chip_->setProperty("role", QStringLiteral("chip"));
  auth_chip_->setFont(ui::uiFont(m::kTextXs));
  top->addWidget(auth_chip_);
  auth_help_fail_ = new ui::HelpButton(
      QStringLiteral("S9-02 인증 실패"), QStringLiteral("계정이 맞지 않아 조사를 멈췄습니다. 계정을 다시 넣고 다시 조사하세요."),
      QStringLiteral("잘못된 비밀번호로 계속 붙으면 카메라가 계정을 잠급니다(보통 5회 실패 시 30분). 그래서 자동으로 다시 시도하지 "
                     "않고 사람의 입력을 기다립니다. 계정을 모르면 [배치만] 으로 넘어가 나중에 카메라 설정(S10)에서 입력합니다."),
      auth_);
  auth_help_lock_ = new ui::HelpButton(
      QStringLiteral("카메라 잠김"),
      QStringLiteral("카메라가 로그인 시도를 잠갔습니다. 풀릴 때까지 이 카메라에 다시 묻지 않습니다."),
      QStringLiteral("다른 시스템이 같은 카메라에 틀린 비밀번호로 계속 붙고 있을 수 있습니다. 잠금 시간은 카메라가 정합니다. 급하면 "
                     "카메라 웹 화면에서 잠금을 풀고 [지금 다시 조사] 를 누릅니다. 녹화는 인증이 된 뒤 시작합니다."),
      auth_);
  top->addWidget(auth_help_fail_);
  top->addWidget(auth_help_lock_);
  top->addStretch();
  v->addLayout(top);
  auth_top_ = top;

  auto* row = new QHBoxLayout;
  row->setSpacing(m::kSpaceMd + m::kSpace2xs);
  row->addStretch();
  auth_row_ = row;
  auth_fields_ = new QWidget(auth_);
  auto* fields = new QHBoxLayout(auth_fields_);
  fields->setContentsMargins(0, 0, 0, 0);
  fields->setSpacing(m::kSpaceMd);
  fields->addWidget(fieldLabel(QStringLiteral("사용자"), auth_fields_));
  auth_user_ = new QLineEdit(auth_fields_);
  auth_user_->setObjectName(QStringLiteral("S9-02-user"));
  auth_user_->setAccessibleName(QStringLiteral("이 카메라의 사용자"));
  auth_user_->setFixedWidth(kAuthUser);
  fields->addWidget(auth_user_);
  fields->addWidget(fieldLabel(QStringLiteral("비밀번호"), auth_fields_));
  auth_password_ = new QLineEdit(auth_fields_);
  auth_password_->setObjectName(QStringLiteral("S9-02-password"));
  auth_password_->setAccessibleName(QStringLiteral("이 카메라의 비밀번호"));
  auth_password_->setPlaceholderText(QStringLiteral("비밀번호"));
  auth_password_->setEchoMode(QLineEdit::Password);
  auth_password_->setFixedWidth(kAuthPassword);
  fields->addWidget(auth_password_);
  row->addWidget(auth_fields_);
  // [다시 조사] · [배치만] — 인증 실패면 계정 칸 옆(둘째 줄), 잠김이면 계정 칸이 없어 첫 줄 끝(캔버스 한 줄)
  auth_buttons_ = new QWidget(auth_);
  auth_buttons_->setObjectName(QStringLiteral("S9-02-actions"));
  auto* actions = new QHBoxLayout(auth_buttons_);
  actions->setContentsMargins(0, 0, 0, 0);
  actions->setSpacing(m::kSpaceMd + m::kSpace2xs);
  auth_retry_ = ui::kit::secondaryButton(QStringLiteral("다시 조사"), auth_buttons_);
  auth_retry_->setObjectName(QStringLiteral("S9-02-retry"));
  connect(auth_retry_, &QPushButton::clicked, this, [this] {
    const int i = auth_->property("target").toInt();
    if (i < 0 || i >= static_cast<int>(targets_.size())) return;
    if (!auth_fields_->isHidden()) {  // 잠김 · 조사 오류면 계정 칸이 없다 — 넣어 둔 계정 그대로 다시 묻는다
      targets_[i].user = auth_user_->text();
      targets_[i].password = auth_password_->text();
      auth_password_->clear();
    }
    // 사람이 다시 누른 것 — 401 횟수는 계정이 바뀌면 probeTarget 이 다시 센다, 같은 계정이면 한 번만 더 묻는다
    targets_[i].auth_failures = std::min(targets_[i].auth_failures, kAuthAutoRetries - 1);
    reprobe(i);
  });
  actions->addWidget(auth_retry_);
  QPushButton* place = ui::kit::ghostButton(QStringLiteral("배치만"), auth_buttons_);
  auth_place_ = place;
  place->setObjectName(QStringLiteral("S9-02-place"));
  place->setToolTip(QStringLiteral("접속 정보만 등록하고 계정은 나중에 카메라 설정에서 넣습니다"));
  connect(place, &QPushButton::clicked, this, [this] {
    const int i = auth_->property("target").toInt();
    if (i < 0 || i >= static_cast<int>(targets_.size())) return;
    targets_[i].place_only = true;
    refreshProbe();
  });
  actions->addWidget(place);
  row->addWidget(auth_buttons_);
  v->addLayout(row);
  return auth_;
}

QWidget* DiscoveryWizard::buildSide(QWidget* parent) {
  auto* side = new QWidget(parent);
  side->setObjectName(QStringLiteral("S9-side"));
  side->setAttribute(Qt::WA_StyledBackground);
  side->setFixedWidth(kSideWidth);
  auto* col = new QVBoxLayout(side);
  col->setContentsMargins(m::kSpaceXl, m::kSpaceLg + m::kSpace2xs, m::kSpaceXl, m::kSpaceLg + m::kSpace2xs);
  col->setSpacing(m::kSpaceLg);

  auto* head = new QHBoxLayout;
  head->setSpacing(m::kSpaceMd);
  auto* title = strong(QStringLiteral("권고"), side);
  title->setObjectName(QStringLiteral("S9-04"));
  head->addWidget(title);
  rec_camera_ = muted({}, side, QStringLiteral("S9-04-camera"));
  rec_camera_->setFont(ui::uiFont(m::kTextSm));
  head->addWidget(rec_camera_);
  head->addWidget(new ui::HelpButton(
      QStringLiteral("S9-04 권고"),
      QStringLiteral("조사 결과로 녹화 품질에 영향을 주는 설정을 찾아 알려 줍니다. 적용하면 서버가 카메라 설정을 바꿉니다."),
      QStringLiteral("카메라 설정 변경은 ONVIF SetVideoEncoderConfiguration · SetNTP 로 하고, 결과는 재조사 해당 단계에서 다시 "
                     "확인합니다. 그대로 두어도 등록과 녹화는 됩니다. [그대로 두기] 와 [카메라에 적용] 은 [되돌리기] 로 되돌립니다."),
      side));
  head->addStretch();
  col->addLayout(head);

  auto* rec_box = new QVBoxLayout;
  rec_box->setSpacing(m::kSpaceMd + m::kSpace2xs);
  // GOP 권고 — todo(주의 카드 · 적용 · 그대로 두기) ↔ kept(평범한 카드 · 되돌리기)
  gop_card_ = new QWidget(side);
  gop_card_->setObjectName(QStringLiteral("S9-04-gop"));
  gop_card_->setAttribute(Qt::WA_StyledBackground);
  gop_card_->setProperty("recState", QStringLiteral("todo"));
  {
    auto* v = new QVBoxLayout(gop_card_);
    v->setContentsMargins(m::kSpaceLg, m::kSpaceMd + m::kSpace2xs, m::kSpaceLg, m::kSpaceMd + m::kSpace2xs);
    v->setSpacing(m::kSpaceMd);
    auto* top = new QHBoxLayout;
    top->setSpacing(m::kSpaceSm);
    gop_icon_ = iconLabel(gop_card_, QStringLiteral("triangle-fill"), QStringLiteral("evt"), m::kIconXs);
    gop_icon_->setObjectName(QStringLiteral("S9-04-gop-icon"));
    top->addWidget(gop_icon_);
    top->addWidget(strong(QStringLiteral("GOP"), gop_card_, m::kTextSm));
    gop_text_ = new QLabel(gop_card_);
    gop_text_->setObjectName(QStringLiteral("S9-04-gop-text"));
    gop_text_->setFont(ui::monoFont(m::kTextSm));
    top->addWidget(gop_text_, 1);
    top->addWidget(new ui::HelpButton(
        QStringLiteral("GOP 권고"),
        QStringLiteral("I-frame 간격을 1초로 줄이면 탐색과 재연결 뒤 첫 화면이 빨라집니다. 저장량은 약 6% 늘어납니다."),
        QStringLiteral("녹화 세그먼트(기본 4초)는 I-frame 에서 끊으므로 GOP 가 짧을수록 세그먼트 길이가 정확해지고, 재연결 뒤 첫 "
                       "I-frame 을 기다리는 시간도 줄어듭니다."),
        gop_card_));
    v->addLayout(top);
    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(m::kSpaceSm);
    gop_apply_ = ui::kit::primaryButton(QStringLiteral("카메라에 적용"), gop_card_);
    gop_apply_->setObjectName(QStringLiteral("S9-04-gop-apply"));
    connect(gop_apply_, &QPushButton::clicked, this, [this] { applyGop(false); });
    gop_keep_ = ui::kit::ghostButton(QStringLiteral("그대로 두기"), gop_card_);
    gop_keep_->setObjectName(QStringLiteral("S9-04-gop-keep"));
    gop_reset_ = ui::kit::ghostButton(QStringLiteral("되돌리기"), gop_card_);
    gop_reset_->setObjectName(QStringLiteral("S9-04-gop-reset"));
    for (QPushButton* b : {gop_apply_, gop_keep_, gop_reset_}) {
      ui::kit::setButtonSmall(b);
      buttons->addWidget(b);
    }
    buttons->addStretch();
    v->addLayout(buttons);
    const auto setRec = [this](const QString& state) {
      if (current_ < 0 || current_ >= static_cast<int>(targets_.size())) return;
      const QString k = targets_[current_].found.key + QStringLiteral("/gop");
      if (state == QLatin1String("todo"))
        rec_state_.remove(k);
      else
        rec_state_.insert(k, state);
      refreshRecommendations();
    };
    connect(gop_keep_, &QPushButton::clicked, this, [setRec] { setRec(QStringLiteral("kept")); });
    // [되돌리기] — 그대로 두기는 권고로만, 적용했으면 카메라 GOP 를 원래 값으로 다시 바꾼다(DCLogic resetGop)
    connect(gop_reset_, &QPushButton::clicked, this, [this, setRec] {
      if (recommendation(QStringLiteral("gop")) == QLatin1String("applied"))
        applyGop(true);
      else
        setRec(QStringLiteral("todo"));
    });
  }
  rec_box->addWidget(gop_card_);
  // 시각 권고 — NTP 를 서버로(캔버스에는 그대로 두기가 없다)
  time_card_ = new QWidget(side);
  time_card_->setObjectName(QStringLiteral("S9-04-time"));
  time_card_->setAttribute(Qt::WA_StyledBackground);
  {
    auto* v = new QVBoxLayout(time_card_);
    v->setContentsMargins(m::kSpaceLg, m::kSpaceMd + m::kSpace2xs, m::kSpaceLg, m::kSpaceMd + m::kSpace2xs);
    v->setSpacing(m::kSpaceMd);
    auto* top = new QHBoxLayout;
    top->setSpacing(m::kSpaceSm);
    time_icon_ = iconLabel(time_card_, QStringLiteral("triangle-fill"), QStringLiteral("evt"), m::kIconXs);
    time_icon_->setObjectName(QStringLiteral("S9-04-time-icon"));
    top->addWidget(time_icon_);
    top->addWidget(strong(QStringLiteral("시각"), time_card_, m::kTextSm));
    time_text_ = new QLabel(time_card_);
    time_text_->setObjectName(QStringLiteral("S9-04-time-text"));
    time_text_->setFont(ui::monoFont(m::kTextSm));
    top->addWidget(time_text_, 1);
    top->addWidget(new ui::HelpButton(
        QStringLiteral("시각 동기"),
        QStringLiteral("카메라 시계가 틀리면 카메라 OSD · 엣지 녹화 · 인증 시각이 어긋납니다. 서버 NTP 로 맞추기를 권합니다."),
        QStringLiteral("조사 1단계에서 오차를 재어 인증(WS-Security)은 보정해 통과했습니다. 녹화 시각은 서버 시계로 찍어 영향이 없고, "
                       "카메라 시계(RTCP SR)는 진단에만 씁니다. 등록 뒤에도 서버가 차이를 감시해 2초 넘는 차이가 1분 이어지면 "
                       "camera.clock_skew 경고를 냅니다(S18-04)."),
        time_card_));
    v->addLayout(top);
    // 캔버스 "NTP 를 서버 10.0.0.10 으로" — 서버 주소는 접속한 서버(baseUrl)의 호스트
    const QString server = deps_.rest ? deps_.rest->baseUrl().host() : QString();
    time_apply_ = ui::kit::secondaryButton(
        server.isEmpty() ? QStringLiteral("NTP 를 서버로") : QStringLiteral("NTP 를 서버 %1 으로").arg(server), time_card_);
    time_apply_->setObjectName(QStringLiteral("S9-04-time-apply"));
    ui::kit::setButtonSmall(time_apply_);
    connect(time_apply_, &QPushButton::clicked, this, &DiscoveryWizard::setNtp);
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(time_apply_);
    buttons->addStretch();
    v->addLayout(buttons);
  }
  rec_box->addWidget(time_card_);
  no_rec_ = new QLabel(QStringLiteral("권고 없음"), side);
  no_rec_->setObjectName(QStringLiteral("S9-04-none"));
  no_rec_->setProperty("role", QStringLiteral("card"));
  no_rec_->setFont(ui::uiFont(m::kTextSm));
  rec_box->addWidget(no_rec_);
  col->addLayout(rec_box);

  auto* fhead = new QHBoxLayout;
  fhead->setSpacing(m::kSpaceMd);
  auto* ftitle = strong(QStringLiteral("기능 요약"), side);
  ftitle->setObjectName(QStringLiteral("S9-05"));
  fhead->addWidget(ftitle);
  fhead->addWidget(new ui::HelpButton(
      QStringLiteral("S9-05 기능 요약"),
      QStringLiteral("조사로 알아낸 카메라 기능입니다. 이 값으로 PTZ · 이벤트 · 엣지 녹화 메뉴가 켜지고 꺼집니다."),
      QStringLiteral("오디오 녹음은 법적 이유로 기본 잠금이며 카메라 설정(S10)에서 사유와 함께 풉니다. 엣지 녹화(Profile G)가 있으면 "
                     "연결이 끊긴 구간을 카메라 SD 카드에서 채웁니다(백필). 이벤트 토픽: 모션 · 탬퍼 · 침입 · 라인 · 배회 · IO."),
      side));
  fhead->addStretch();
  col->addLayout(fhead);
  features_ = new QWidget(side);
  features_->setObjectName(QStringLiteral("S9-05-list"));
  auto* grid = new QGridLayout(features_);
  grid->setContentsMargins(0, 0, 0, 0);
  grid->setHorizontalSpacing(m::kSpaceLg);
  grid->setVerticalSpacing(m::kSpaceSm);
  grid->setColumnStretch(1, 1);
  col->addWidget(features_);

  raw_ = new QPushButton(QStringLiteral("조사 원본 JSON"), side);
  raw_->setObjectName(QStringLiteral("S9-06"));
  raw_->setFlat(true);
  raw_->setCursor(Qt::PointingHandCursor);
  raw_->setFont(ui::uiFont(m::kTextSm));
  connect(raw_, &QPushButton::clicked, this, [this] {
    if (current_ < 0 || current_ >= static_cast<int>(targets_.size())) return;
    const Target& t = targets_[current_];
    auto* dlg = new QDialog(this);
    dlg->setObjectName(QStringLiteral("S9-06-dialog"));
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowTitle(QStringLiteral("조사 원본 JSON — ") + cameraName(t.found));
    // 재조사했으면 전 · 후를 나란히(설계 S9-06 '재조사 전후 비교'), 처음 조사면 지금 결과 하나
    auto* v = new QHBoxLayout(dlg);
    v->setSpacing(m::kSpaceLg);
    const auto pane = [dlg, v](const QString& title, const json& probe, const char* id) {
      auto* col = new QVBoxLayout;
      col->setSpacing(m::kSpaceSm);
      col->addWidget(strong(title, dlg, m::kTextSm));
      auto* text = new QPlainTextEdit(qs(probe.dump(2)), dlg);
      text->setObjectName(QString::fromLatin1(id));
      text->setReadOnly(true);
      text->setFont(ui::monoFont(m::kTextSm));
      col->addWidget(text, 1);
      v->addLayout(col, 1);
    };
    const bool compare = t.previous_probe.is_object();
    if (compare) pane(QStringLiteral("재조사 전"), t.previous_probe, "S9-06-before");
    pane(compare ? QStringLiteral("지금") : QStringLiteral("조사 결과"), t.probe, "S9-06-after");
    dlg->setProperty("compare", compare);
    dlg->resize(compare ? m::kDialogLarge * 3 / 2 : m::kDialogLarge, m::kDialogMedium);
    dlg->open();
  });
  auto* raw_row = new QHBoxLayout;
  raw_row->setSpacing(m::kSpaceMd);
  raw_row->addWidget(raw_);
  raw_row->addWidget(new ui::HelpButton(
      QStringLiteral("S9-06 조사 원본"),
      QStringLiteral("저장된 조사 결과를 원본 그대로 봅니다. 재조사 전후를 나란히 비교할 수 있습니다."),
      QStringLiteral("[재조사] · [다시 조사] 를 한 카메라는 바로 앞 조사 결과와 지금 결과를 나란히 보여 줍니다."), side));
  raw_row->addStretch();
  col->addLayout(raw_row);
  col->addStretch();
  return side;
}

void DiscoveryWizard::goProbe() {
  if (selected_.isEmpty() || !allowed(kPermission)) return;
  ++generation_;
  poll_timer_.stop();
  range_queue_.clear();
  range_inflight_ = 0;
  if (status_->property("scanPhase").toString() == QLatin1String("running")) {
    setPhase(QStringLiteral("done"));
    setStatus(QStringLiteral("circle"), QStringLiteral("tx2"), QStringLiteral("중지"), QStringLiteral("결과 %1").arg(found_.size()));
  }
  targets_.clear();
  rec_state_.clear();
  for (const Found& f : found_)
    if (selected_.contains(f.key)) {
      Target t;
      t.found = f;
      t.allow_basic = basic_->isChecked();
      targets_.push_back(t);
    }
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

json DiscoveryWizard::targetAccess(const Target& t) const {
  json body = {{"username", ss(targetUser(t))}, {"password", ss(targetPassword(t))}};
  if (!t.found.onvif_url.isEmpty())
    body["onvif_url"] = ss(t.found.onvif_url);
  else
    body.update({{"host", ss(t.found.host)}, {"port", t.found.port}});
  return body;
}

void DiscoveryWizard::probeTarget(int index) {
  Target& t = targets_[index];
  // 재조사면 앞 결과를 남겨 둔다(S9-06 전후 비교) — 진행 중이던 것 · 요청 실패는 비교할 것이 아니다
  if (t.probe.is_object() && t.probe.contains("steps") && !t.running && t.error_kind.isEmpty()) t.previous_probe = t.probe;
  // 401 횟수는 같은 계정으로 연달아 받은 것만 센다 — 계정을 바꿔 다시 조사하면 처음부터
  if (t.tried_user != targetUser(t) || t.tried_password != targetPassword(t)) t.auth_failures = 0;
  t.tried_user = targetUser(t);
  t.tried_password = targetPassword(t);
  t.running = true;
  t.started_ms = QDateTime::currentMSecsSinceEpoch();
  t.probe = json();
  t.error_kind.clear();
  t.error_text.clear();
  t.place_only = false;
  refreshProbe();
  QPointer<DiscoveryWizard> self(this);
  const int gen = generation_;
  const QString key = t.found.key;
  const int seq = ++t.probe_seq;
  deps_.rest->post(QStringLiteral("/api/v1/discovery/probe"), targetAccess(t), [self, gen, index, key, seq](net::ApiResult r) {
    if (!self || gen != self->generation_ || index >= static_cast<int>(self->targets_.size())) return;
    Target& t = self->targets_[index];
    // 그 사이 다시 조사했거나 취소했다 — 앞 요청의 늦은 응답은 버린다
    if (t.found.key != key || t.probe_seq != seq || !t.running) return;
    self->finishProbe(index, r);  // 조사는 동기다(PRD R12) — 응답이 곧 결과
  });
}

void DiscoveryWizard::finishProbe(int index, const net::ApiResult& r) {
  Target& t = targets_[index];
  t.running = false;
  const Probe p = ui::kit::classifyProbe(r);
  if (!r.ok && r.status == 0 && r.error.code == QLatin1String("timeout")) {
    // 클라이언트가 기다린 상한을 넘었다 — 카메라 · 서버가 느린 것이라 조사 오류와 나눠 알린다
    t.error_kind = QStringLiteral("timeout");
    t.error_text = QStringLiteral("카메라 조사가 %1초 안에 끝나지 않았습니다").arg(deps_.rest->timeoutMs() / 1000.0);
    t.probe = json{{"probe_state", "failed"}, {"steps", json::array()}, {"error", ss(t.error_text)}};
    refreshProbe();
    return;
  }
  if (!r.ok || !r.body.is_object()) {
    // 조사 요청 자체가 실패 — 원인을 남겨 상태 칸 · 툴팁 · 오류 줄에 보인다(공통 규칙 '오류: 원인 + 다시 시도')
    t.error_kind = p == Probe::ServerPending  ? QStringLiteral("server_pending")
                   : p == Probe::NoPermission ? QStringLiteral("no_permission")
                                              : QStringLiteral("error");
    const QString why = r.error.message.isEmpty() ? QStringLiteral("서버 오류") : r.error.message;
    t.error_text = p == Probe::ServerPending  ? QStringLiteral("서버 준비 중 — ") + kProbeEndpoint
                   : p == Probe::NoPermission ? ui::kit::permissionTooltip(kPermission)
                   : r.status > 0             ? QStringLiteral("HTTP %1 · %2").arg(r.status).arg(why)
                                              : why;
    t.probe = json{{"probe_state", "failed"}, {"steps", json::array()}, {"error", ss(t.error_text)}};
    refreshProbe();
    return;
  }
  t.probe = r.body;
  // 자동 검색 줄은 제조사 · 모델 · 위치를 모를 수 있다 — 조사가 알려 주면 채워 조사 화면 이름("<위치> <모델>")에 쓴다
  const Found pf = fromProbe(t.found.host, t.found.port, t.probe);
  if (t.found.vendor.isEmpty()) t.found.vendor = pf.vendor;
  if (t.found.model.isEmpty()) t.found.model = pf.model;
  if (t.found.location.isEmpty()) t.found.location = pf.location;
  const auto [rec, live] = autoProfiles(t.probe);
  t.record = rec;
  t.live = live;
  const QString third = autoThird(t.probe, rec, live);
  t.third = third.isEmpty() ? QStringLiteral("none") : third;
  if (authFailed(t.probe)) {
    ++t.auth_failures;
    // 서버가 자격 증명 거절로 멈췄으면(auth_failed) 곧바로 사람의 입력을 기다린다 — 다시 조사하면 자격 증명을 또 보내 3회에
    // 잠그는 카메라가 잠긴다(설계 S9-02). 오류 글로만 401 이면 예전처럼 한 번 더 묻는다(시각 보정 · 일시 오류).
    const auto flag = t.probe.find("auth_failed");
    const bool server_stopped = flag != t.probe.end() && flag->is_boolean() && flag->get<bool>();
    if (!server_stopped && t.auth_failures < kAuthAutoRetries) {
      refreshProbe();
      probeTarget(index);
      return;
    }
  } else {
    t.auth_failures = 0;
  }
  refreshProbe();
}

void DiscoveryWizard::reprobe(int index) {
  if (index < 0 || index >= static_cast<int>(targets_.size()) || registering_ || !allowed(kPermission)) return;
  if (!targets_[index].registered_id.isEmpty()) return;
  probeTarget(index);
}

void DiscoveryWizard::setCurrentTarget(int index) {
  if (index < 0 || index >= static_cast<int>(targets_.size())) return;
  current_ = index;
  if (probe_table_->currentIndex().row() != index) probe_table_->setCurrentIndex(probe_rows_->index(index, 0));
  refreshProbe();
}

QString DiscoveryWizard::targetName(const Target& t) const {
  int same = 0;
  for (const Target& o : targets_) same += sameModel(o.found, t.found) ? 1 : 0;
  return displayName(t.found, same > 1);
}

namespace {

// 조사 중 상태 칸 — 걸린 시간(초, 버림). 조사는 동기라 단계 진행이 없다(PRD R12 · 총괄 결정 ②)
QString runningText(const DiscoveryWizard::Target& t) {
  return QStringLiteral("조사 중 · %1초").arg(std::max<qint64>(0, QDateTime::currentMSecsSinceEpoch() - t.started_ms) / 1000);
}

}  // namespace

void DiscoveryWizard::cancelProbes() {
  for (Target& t : targets_) {
    if (!t.running) continue;
    ++t.probe_seq;  // 늦게 오는 응답은 버린다
    t.running = false;
    t.error_kind = QStringLiteral("cancelled");
    t.error_text = QStringLiteral("조사를 취소했습니다");
    t.probe = json{{"probe_state", "failed"}, {"steps", json::array()}, {"error", ss(t.error_text)}};
  }
  refreshProbe();
}

void DiscoveryWizard::tickProbe() {
  if (!probe_rows_) return;
  for (int i = 0; i < static_cast<int>(targets_.size()) && i < probe_rows_->rowCount(); ++i)
    if (targets_[i].running)
      if (QStandardItem* st = probe_rows_->item(i, kStepCount + 1)) {
        st->setText(runningText(targets_[i]));
        st->setAccessibleText(st->text() + QStringLiteral(" · ") + st->toolTip());
      }
}

void DiscoveryWizard::refreshProbe() {
  if (!probe_rows_) return;
  {
    const QSignalBlocker block(probe_table_->selectionModel());
    probe_rows_->removeRows(0, probe_rows_->rowCount());
    for (const Target& t : targets_) {
      QList<QStandardItem*> row;
      // 캔버스 "주차 XNO-8082R"(같은 기종 둘) · "Hikvision DS-2CD2387"(하나) — targetName
      const QString display = targetName(t);
      auto* name = cell(display);
      name->setData(t.found.host, kSubRole);
      name->setData(true, kBoldRole);
      name->setData(t.found.key, Qt::UserRole);
      name->setAccessibleText(display + QLatin1Char(' ') + hostPort(t.found));
      name->setToolTip(display + QLatin1Char(' ') + hostPort(t.found));  // 칸이 좁아 줄임표로 잘리면 전체 이름
      row << name;
      const auto marks = stepMarks(t.probe);
      for (int i = 0; i < kStepCount; ++i) {
        auto* c = cell(markText(marks[i]), markToken(marks[i]));
        c->setData(markIcon(marks[i]), kIconRole);
        c->setTextAlignment(Qt::AlignCenter);
        // 칸 아래: 걸린 ms, 실패한 단계는 HTTP 코드(캔버스 Hikvision 2단계 '401' · '423')
        const QString ms = stepMs(t.probe, i);
        if (const QString sub = stepSub(t.probe, i); !sub.isEmpty()) c->setData(sub, kSubRole);
        QString tip = QStringLiteral("%1 %2 · %3").arg(i + 1).arg(stepName(i), markWord(marks[i]));
        if (!ms.isEmpty()) tip += QStringLiteral(" · %1ms").arg(ms);
        if (const QString e = stepError(t.probe, i); !e.isEmpty()) tip += QStringLiteral(" · ") + e;
        if (i == 0 && !t.error_text.isEmpty()) tip += QStringLiteral(" · 조사하지 못함 — ") + t.error_text;
        c->setToolTip(tip);
        c->setAccessibleText(tip);
        row << c;
      }
      QString status, token, icon, tip;
      const QString state = field(t.probe, "probe_state");
      if (!t.registered_id.isEmpty()) {
        status = QStringLiteral("등록됨"), token = QStringLiteral("okt"), icon = QStringLiteral("check-circle-fill");
      } else if (!t.register_error.isEmpty()) {
        status = QStringLiteral("등록 실패"), token = QStringLiteral("rect"), icon = QStringLiteral("x-circle-fill");
        tip = t.register_error;
      } else if (t.running) {
        // 조사는 동기다(PRD R12) — 단계 진행은 오지 않으므로 걸린 시간만(1초마다 tickProbe 가 이 칸만 고친다)
        status = runningText(t), token = QStringLiteral("ac"), icon = QStringLiteral("circle-notch");
        tip = QStringLiteral("서버가 10단계를 차례로 조사하고 있습니다 · 상한 %1초 — 넘으면 시간 초과").arg(deps_.rest->timeoutMs() / 1000.0);
      } else if (t.place_only) {
        status = QStringLiteral("배치만"), token = QStringLiteral("tx2");
      } else if (t.error_kind == QLatin1String("server_pending")) {
        status = QStringLiteral("서버 준비 중"), token = QStringLiteral("tx2"), icon = QStringLiteral("circle"), tip = t.error_text;
      } else if (t.error_kind == QLatin1String("no_permission")) {
        status = QStringLiteral("권한 없음"), token = QStringLiteral("tx2"), icon = QStringLiteral("lock-simple"), tip = t.error_text;
      } else if (t.error_kind == QLatin1String("timeout")) {
        status = QStringLiteral("시간 초과"), token = QStringLiteral("rect"), icon = QStringLiteral("x-circle-fill");
        tip = t.error_text + QStringLiteral(" — [다시 조사] 로 다시 시도");
      } else if (t.error_kind == QLatin1String("cancelled")) {
        status = QStringLiteral("취소됨"), token = QStringLiteral("tx2"), icon = QStringLiteral("circle");
        tip = t.error_text + QStringLiteral(" — [다시 조사] 로 다시 시도");
      } else if (t.error_kind == QLatin1String("error")) {
        status = QStringLiteral("조사 오류"), token = QStringLiteral("rect"), icon = QStringLiteral("x-circle-fill");
        tip = t.error_text + QStringLiteral(" — [다시 조사] 로 다시 시도");
      } else if (authLocked(t.probe)) {
        // 캔버스 '✕ 잠김'(실패 기호) — 자물쇠는 아래 잠김 줄에
        status = QStringLiteral("잠김"), token = QStringLiteral("rect"), icon = QStringLiteral("x-circle-fill");
        if (const QString until = lockedUntil(t.probe); !until.isEmpty()) tip = QStringLiteral("풀림 예상 ") + until;
      } else if (authFailed(t.probe)) {
        status = QStringLiteral("인증 실패"), token = QStringLiteral("rect"), icon = QStringLiteral("x-circle-fill");
        tip = authStopText(t.probe, t.auth_failures);
      } else if (basicOnly(t.probe) && probeOk(t.probe) && !t.allow_basic) {
        // RTSP Basic 만 되는 카메라 — 카메라별로 허용해야 영상을 받는다(설계 S9-01 · 569)
        status = QStringLiteral("basic_only"), token = QStringLiteral("evt"), icon = QStringLiteral("triangle-fill");
        tip = QStringLiteral("RTSP Basic 인증만 됩니다 — 이 카메라에 Basic 을 허용해야 녹화합니다");
      } else if (!reached(t.probe)) {
        status = QStringLiteral("응답 없음"), token = QStringLiteral("rect"), icon = QStringLiteral("x-circle-fill");
      } else if (state == QLatin1String("ok")) {
        // 캔버스 "✓ 완료 · 0.7초" — 단계 ms 를 주면 합, 아니면 "완료"
        const qint64 total = stepsTotalMs(t.probe);
        status = total > 0 ? QStringLiteral("완료 · %1초").arg(total / 1000.0, 0, 'f', 1) : QStringLiteral("완료");
        token = QStringLiteral("okt"), icon = QStringLiteral("check-circle-fill");
      } else if (state == QLatin1String("partial")) {
        status = QStringLiteral("일부"), token = QStringLiteral("evt"), icon = QStringLiteral("triangle-fill");
      } else {
        status = QStringLiteral("실패"), token = QStringLiteral("rect"), icon = QStringLiteral("x-circle-fill");
      }
      auto* st = cell(status, token);
      st->setData(icon, kIconRole);
      st->setData(true, kBoldRole);
      st->setToolTip(tip);
      st->setAccessibleText(tip.isEmpty() ? status : status + QStringLiteral(" · ") + tip);
      row << st;
      probe_rows_->appendRow(row);
    }
    if (current_ >= 0 && current_ < probe_rows_->rowCount()) probe_table_->setCurrentIndex(probe_rows_->index(current_, 0));
  }
  fitTableHeight(probe_table_, probe_rows_->rowCount(), kProbeRow);

  // 인증 실패 · 잠김 · 조사 오류 줄 — 고른 카메라가 실패했으면 그것, 아니면 처음 실패한 것
  const auto needsBar = [](const Target& t) {
    return !t.running && !t.place_only && t.registered_id.isEmpty() &&
           (authFailed(t.probe) || authLocked(t.probe) || !t.error_kind.isEmpty());
  };
  int auth = -1;
  for (int i = 0; i < static_cast<int>(targets_.size()); ++i) {
    if (!needsBar(targets_[i])) continue;
    if (auth < 0 || i == current_) auth = i;
  }
  // 모든 카메라의 조사 요청이 서버 준비 중 · 권한 없음이면 화면 상태 카드(공통 규칙 '서버 준비 중' · '권한 없음')
  const auto all_kind = [this](const char* kind) {
    return !targets_.empty() && std::all_of(targets_.begin(), targets_.end(), [kind](const Target& t) {
      return !t.running && t.error_kind == QLatin1String(kind);
    });
  };
  const bool pending_all = all_kind("server_pending"), denied_all = all_kind("no_permission");
  if (pending_all)
    probe_state_->showServerPending({kProbeEndpoint});
  else if (denied_all)
    probe_state_->showNoPermission(kPermission);
  else
    probe_state_->showReady();
  probe_state_->setVisible(pending_all || denied_all);
  if (pending_all || denied_all) auth = -1;  // 카드가 알린다 — 줄은 겹쳐 띄우지 않는다
  auth_->setVisible(auth >= 0);
  auth_->setProperty("target", auth);
  if (auth >= 0) {
    const Target& t = targets_[auth];
    const bool locked = t.error_kind.isEmpty() && authLocked(t.probe);
    const bool failed = t.error_kind.isEmpty() && !locked;
    const QString kind = locked ? QStringLiteral("locked") : failed ? QStringLiteral("failed") : t.error_kind;
    auth_->setProperty("authState", kind);
    setIconOf(auth_icon_,
              locked                                     ? QStringLiteral("lock-simple")
              : t.error_kind == QLatin1String("server_pending") ? QStringLiteral("circle")
                                                                 : QStringLiteral("x-circle-fill"),
              QStringLiteral("rect"), m::kIcon - 1);
    auth_title_->setText(locked                                            ? QStringLiteral("카메라 잠김")
                         : failed                                          ? QStringLiteral("인증 실패")
                         : t.error_kind == QLatin1String("server_pending") ? QStringLiteral("서버 준비 중")
                         : t.error_kind == QLatin1String("no_permission")  ? QStringLiteral("권한 없음")
                         : t.error_kind == QLatin1String("cancelled")      ? QStringLiteral("조사 취소됨")
                                                                           : QStringLiteral("조사하지 못했습니다"));
    auth_target_->setText(targetName(t));
    auth_host_->setText(t.found.host);
    // 계정 칸은 인증 실패에만 — 그 밖은 버튼을 첫 줄 끝으로 올려 캔버스처럼 한 줄로
    QHBoxLayout* want = failed ? auth_row_ : auth_top_;
    if (want->indexOf(auth_buttons_) < 0) {
      (failed ? auth_top_ : auth_row_)->removeWidget(auth_buttons_);
      want->addWidget(auth_buttons_);
    }
    const QString until = lockedUntil(t.probe);
    auth_chip_->setText(locked   ? (until.isEmpty() ? QStringLiteral("풀림 시각 모름") : QStringLiteral("풀림 예상 ") + until)
                        : failed ? authStopText(t.probe, std::max(1, t.auth_failures))
                                 : t.error_text);
    auth_help_fail_->setVisible(failed);
    auth_help_lock_->setVisible(locked);
    auth_fields_->setVisible(failed);
    auth_retry_->setText(locked ? QStringLiteral("지금 다시 조사") : QStringLiteral("다시 조사"));
    auth_retry_->setEnabled(allowed(kPermission));
    auth_retry_->setToolTip(allowed(kPermission) ? QString() : ui::kit::permissionTooltip(kPermission));
    if (auth_user_->text().isEmpty()) auth_user_->setText(targetUser(t));
  }
  refreshBasicBar();

  // 머리 요약 — "4대 중 2대 완료 · 1대 진행 중 · 1대 인증 실패"
  int done = 0, running = 0, auth_fail = 0, locked = 0, failed = 0, place = 0, auth_place = 0, basic_place = 0;
  for (const Target& t : targets_) {
    const bool pending = t.registered_id.isEmpty();
    if (t.running) {  // 조사 중인 카메라는 끝나기를 기다린다(그 전에 넘어가면 배치만 — [다음] 툴팁)
      ++running;
      continue;
    }
    const bool ok = probeOk(t.probe);
    if (ok)
      ++done;
    else if (authLocked(t.probe))
      ++locked;
    else if (authFailed(t.probe))
      ++auth_fail;
    else
      ++failed;
    const bool basic_block = ok && basicOnly(t.probe) && !t.allow_basic;
    if ((!ok || t.place_only || basic_block) && pending) {
      ++place;
      if (authFailed(t.probe) || authLocked(t.probe)) ++auth_place;
      if (basic_block && !t.place_only) ++basic_place;
    }
  }
  QStringList parts;
  if (done) parts << QStringLiteral("%1대 완료").arg(done);
  if (running) parts << QStringLiteral("%1대 진행 중").arg(running);
  if (auth_fail) parts << QStringLiteral("%1대 인증 실패").arg(auth_fail);
  if (locked) parts << QStringLiteral("%1대 잠김").arg(locked);
  if (failed) parts << QStringLiteral("%1대 실패").arg(failed);
  const bool trouble = auth_fail + locked + failed > 0;
  summary_->setText(targets_.empty() ? QString()
                                     : (trouble ? QStringLiteral("%1대 중 ").arg(targets_.size()) : QString()) +
                                           parts.join(QStringLiteral(" · ")));
  summary_->setProperty("running", running);
  cancel_probe_->setVisible(running > 0);
  if (running == 0)
    probe_tick_.stop();
  else if (!probe_tick_.isActive())
    probe_tick_.start();
  probe_note_->setText(place == 0              ? QString()
                       : auth_place == place  ? QStringLiteral("인증 안 된 %1대는 배치만 진행").arg(place)
                       : basic_place == place ? QStringLiteral("Basic 을 허용하지 않은 %1대는 배치만 진행").arg(place)
                                              : QStringLiteral("조사가 안 된 %1대는 배치만 진행").arg(place));
  const bool pending = std::any_of(targets_.begin(), targets_.end(), [](const Target& t) { return t.registered_id.isEmpty(); });
  const bool any_done = std::any_of(targets_.begin(), targets_.end(), [](const Target& t) { return !t.running; });
  const bool manage = allowed(kManage);
  // 조사가 끝난 카메라부터 넘어갈 수 있다 — 아직 조사 중인 카메라는 접속 정보만 등록한다
  register_->setEnabled(any_done && !registering_ && pending && manage);
  register_->setText(registering_ ? QStringLiteral("등록 중…") : QStringLiteral("다음: 지역 · 그룹"));
  register_->setToolTip(!manage     ? ui::kit::permissionTooltip(kManage)
                        : !any_done ? QStringLiteral("조사가 끝난 카메라가 생기면 넘어갈 수 있습니다")
                                    : QStringLiteral("카메라를 서버에 등록하고 지역 · 그룹 배치로"));
  reprobe_->setEnabled(allowed(kPermission) && current_ >= 0 && current_ < static_cast<int>(targets_.size()) &&
                       targets_[current_].registered_id.isEmpty() && !registering_);
  refreshTargetDetail();
}

void DiscoveryWizard::refreshBasicBar() {
  // 고른 카메라가 basic_only 면 그것, 아니면 아직 허용하지 않은 첫 카메라(없으면 허용한 첫 카메라)
  int at = -1;
  for (int i = 0; i < static_cast<int>(targets_.size()); ++i) {
    const Target& t = targets_[i];
    if (t.running || !t.registered_id.isEmpty() || t.place_only || !basicOnly(t.probe) || !probeOk(t.probe)) continue;
    if (i == current_) {
      at = i;
      break;
    }
    if (at < 0 || (targets_[at].allow_basic && !t.allow_basic)) at = i;
  }
  basic_bar_->setVisible(at >= 0);
  basic_bar_->setProperty("target", at);
  if (at < 0) return;
  const Target& t = targets_[at];
  basic_bar_->setProperty("allowed", t.allow_basic);
  basic_bar_target_->setText(targetName(t));
  basic_bar_host_->setText(t.found.host);
  basic_bar_state_->setText(t.allow_basic ? QStringLiteral("허용 · 평문 자격 증명 · 감사 기록")
                                          : QStringLiteral("허용하지 않으면 배치만"));
  basic_bar_state_->setFont(ui::uiFont(m::kTextSm, t.allow_basic ? QFont::DemiBold : QFont::Normal));
  setTone(basic_bar_state_, t.allow_basic ? QStringLiteral("evt") : QStringLiteral("tx3"));
  basic_bar_allow_->setText(t.allow_basic ? QStringLiteral("허용 취소") : QStringLiteral("이 카메라 Basic 허용"));
  basic_bar_allow_->setEnabled(allowed(kManage) && !registering_);
  basic_bar_allow_->setToolTip(allowed(kManage) ? QString() : ui::kit::permissionTooltip(kManage));
}

void DiscoveryWizard::refreshTargetDetail() {
  const Target* t = current_ >= 0 && current_ < static_cast<int>(targets_.size()) ? &targets_[current_] : nullptr;
  const QString name = t ? targetName(*t) + QStringLiteral(" · ") + t->found.host : QString();
  ladder_camera_->setText(name);
  ladder_camera_->setVisible(t != nullptr);
  rec_camera_->setText(name);

  const std::vector<Profile> list = t ? profiles(t->probe) : std::vector<Profile>{};
  const auto [auto_rec, auto_live] = t ? autoProfiles(t->probe) : std::pair<QString, QString>{};
  const QString auto_third = t ? autoThird(t->probe, auto_rec, auto_live) : QString();
  const Profile* rec = nullptr;
  const Profile* live = nullptr;
  const Profile* third = nullptr;
  for (const Profile& p : list) {
    if (t && p.token == t->record) rec = &p;
    if (t && p.token == t->live) live = &p;
    if (t && p.token == t->third) third = &p;
  }
  profile_rows_->removeRows(0, profile_rows_->rowCount());
  profile_table_->clearSpans();
  for (const Profile& p : list) {
    const QString dim = p.usable ? QString() : QStringLiteral("tx4");
    auto* tok = monoCell(p.token, dim);
    tok->setToolTip(p.token);
    tok->setData(p.usable, Qt::UserRole);
    tok->setData(p.token, Qt::UserRole + 1);
    const bool in_use = p.usable && t && (p.token == t->record || p.token == t->live || p.token == t->third);
    tok->setData(in_use, kRowSelRole);
    const bool gop_warn = p.usable && !gopAdvice(p).isEmpty();
    auto* gop = monoCell(gopText(p), gop_warn ? QStringLiteral("evt") : dim);
    if (gop_warn) gop->setData(QStringLiteral("triangle-fill"), kIconRole);
    QList<QStandardItem*> row{tok,
                              cell(p.codec, dim),
                              monoCell(resolution(p), dim),
                              monoCell(QString::number(p.fps, 'g', 3), dim),
                              monoCell(bitrateText(p), dim),  // 캔버스 "6,144 kbps VBR"
                              gop};
    if (p.usable) {
      const QString roles[] = {QStringLiteral(" 녹화"), QStringLiteral(" 라이브"), QStringLiteral(" 3단계")};
      const QString chosen[] = {t->record, t->live, t->third};
      const QString autos[] = {auto_rec, auto_live, auto_third};
      for (int k = 0; k < 3; ++k) {
        auto* c = cell({});
        c->setData(p.token == chosen[k] ? Qt::Checked : Qt::Unchecked, Qt::CheckStateRole);
        c->setData(true, kRadioRole);
        c->setData(p.token == autos[k], kAutoRole);
        c->setAccessibleText(p.token + roles[k]);
        row << c;
      }
    } else {
      row << cell(QStringLiteral("사다리 제외 · MJPEG"), QStringLiteral("tx4")) << cell({}) << cell({});
    }
    profile_rows_->appendRow(row);
    if (!p.usable) profile_table_->setSpan(profile_rows_->rowCount() - 1, PColRecord, 1, 3);
  }
  fitTableHeight(profile_table_, profile_rows_->rowCount(), kProfileRow);
  profile_table_->viewport()->update();

  const bool has_profiles = t && !t->running && !list.empty();
  ladder_box_->setVisible(has_profiles);
  no_profile_->setVisible(!has_profiles);
  if (!t || t->running)
    no_profile_->setText(QStringLiteral("조사 중 · 응답이 오면 표시"));
  else if (authFailed(t->probe) || authLocked(t->probe))
    no_profile_->setText(QStringLiteral("인증이 된 뒤 조사합니다"));
  else
    no_profile_->setText(QStringLiteral("미디어 프로파일이 없습니다 — 카메라의 ONVIF 미디어 서비스 · 계정 권한을 확인하세요"));
  third_none_->setChecked(t && t->third == QLatin1String("none"));

  // 사다리 카드 — 녹화 · 항상 / 라이브 · 시청 중 / 3단계 · 시청 중(안 쓰면 세션 1개 절약)
  const auto fill = [](LadderCard& c, const QString& role, const Profile* p, const QString& extra, const QString& none_res,
                       const QString& none_sub) {
    c.role->setText(role);
    c.res->setText(p ? resolution(*p) : none_res);
    c.sub->setText(p ? profileLine(*p) + extra : none_sub);
    c.box->setProperty("active", p != nullptr);
    ui::kit::repolish(c.box);
  };
  fill(ladder_[0], QStringLiteral("녹화 · 항상"), rec, {}, QStringLiteral("—"), {});
  fill(ladder_[1], QStringLiteral("라이브 · 시청 중"), live, live && live == rec ? QStringLiteral(" · 녹화와 같음") : QString(),
       QStringLiteral("—"), {});
  fill(ladder_[2], QStringLiteral("3단계 · 시청 중"), third, {}, QStringLiteral("안 씀"), QStringLiteral("세션 1개 절약"));
  QStringList used;
  for (const Profile* p : {rec, live, third})
    if (p && !used.contains(p->token)) used << p->token;
  sessions_->setText(has_profiles ? QStringLiteral("카메라 세션 %1/%2").arg(used.size()).arg(kSessionLimit) : QString());
  setTone(sessions_, used.size() >= kSessionLimit ? QStringLiteral("evt") : QStringLiteral("tx2"));
  sessions_->setVisible(has_profiles);

  refreshRecommendations();

  raw_->setEnabled(t && t->probe.is_object());
  // 기능 요약 — 값이 바뀔 때만 다시 만든다(조사 진행 폴링마다 다시 만들면 깜박이고, 새 위젯은 다음 이벤트에야 보인다)
  const auto feats = t ? features(t->probe) : std::vector<std::pair<QString, QString>>{};
  QStringList sig{t && t->running ? QStringLiteral("running") : QStringLiteral("idle")};
  for (const auto& [k, v] : feats) sig << k + QLatin1Char('=') + v;
  const QString signature = sig.join(QLatin1Char('\n'));
  if (features_->property("signature").toString() == signature && features_->layout()->count() > 0) return;
  features_->setProperty("signature", signature);
  auto* grid = static_cast<QGridLayout*>(features_->layout());
  while (QLayoutItem* item = grid->takeAt(0)) {
    delete item->widget();
    delete item;
  }
  int r = 0;
  for (const auto& [k, v] : feats) {
    auto* key = muted(k, features_);
    key->setFont(ui::uiFont(m::kTextSm));
    grid->addWidget(key, r, 0);
    auto* value_box = new QWidget(features_);
    auto* vb = new QHBoxLayout(value_box);
    vb->setContentsMargins(0, 0, 0, 0);
    vb->setSpacing(m::kSpaceXs);
    const bool ok = v.startsWith(QStringLiteral("✓"));
    const bool wait = v.startsWith(QStringLiteral("… "));  // 그 단계가 아직 조사 중(캔버스 '… 조사 중' tx3)
    if (ok) vb->addWidget(iconLabel(value_box, QStringLiteral("check-circle-fill"), QStringLiteral("okt"), m::kIconXs));
    auto* value = new QLabel(wait ? v.mid(2) : stripMark(v), value_box);
    value->setObjectName(QStringLiteral("S9-05-value"));
    value->setProperty("feature", k);
    value->setFont(ui::uiFont(m::kTextSm));
    value->setWordWrap(true);
    if (ok) setTone(value, QStringLiteral("okt"));
    if (wait) setTone(value, QStringLiteral("tx3"));
    vb->addWidget(value, 1);
    grid->addWidget(value_box, r++, 1);
  }
  if (r == 0) {
    auto* none = muted(t && t->running ? QStringLiteral("조사 중") : QStringLiteral("조사 전"), features_);
    none->setFont(ui::uiFont(m::kTextSm));
    grid->addWidget(none, 0, 0, 1, 2);
  }
}

void DiscoveryWizard::refreshRecommendations() {
  const Target* t = current_ >= 0 && current_ < static_cast<int>(targets_.size()) ? &targets_[current_] : nullptr;
  const Profile* rec = nullptr;
  const std::vector<Profile> list = t ? profiles(t->probe) : std::vector<Profile>{};
  for (const Profile& p : list)
    if (t && p.token == t->record) rec = &p;
  const QString gop = rec ? gopAdvice(*rec) : QString();
  const QString time = t && !t->running ? timeAdvice(t->probe) : QString();
  const QString state = recommendation(QStringLiteral("gop"));
  const QString key = t ? t->found.key : QString();
  const bool busy_gop = t && rec_busy_ == key + QStringLiteral("/gop");
  const bool busy_time = t && rec_busy_ == key + QStringLiteral("/time");
  const bool manage = allowed(kManage);
  gop_card_->setProperty("recState", state);
  ui::kit::repolish(gop_card_);
  // DCLogic gopT: todo ⚠ "60 (3초) → 20 (1초)" · applied ✓ "20 (1초) 적용됨"(초록) · kept ○ "60 (3초) 그대로"
  const bool kept = state == QLatin1String("kept"), applied = state == QLatin1String("applied");
  setIconOf(gop_icon_,
            applied ? QStringLiteral("check-circle-fill") : kept ? QStringLiteral("circle") : QStringLiteral("triangle-fill"),
            applied ? QStringLiteral("okt") : kept ? QStringLiteral("tx3") : QStringLiteral("evt"), m::kIconXs);
  gop_text_->setText(applied && rec ? gopShort(*rec) + QStringLiteral(" 적용됨")
                     : kept && rec  ? gopShort(*rec) + QStringLiteral(" 그대로")
                                    : gop);
  setTone(gop_text_, applied ? QStringLiteral("okt") : QStringLiteral("tx"));
  gop_apply_->setVisible(!kept && !applied);
  gop_keep_->setVisible(!kept && !applied);
  gop_reset_->setVisible(kept || applied);
  gop_apply_->setText(busy_gop && !applied ? QStringLiteral("적용 중…") : QStringLiteral("카메라에 적용"));
  gop_reset_->setText(busy_gop && applied ? QStringLiteral("되돌리는 중…") : QStringLiteral("되돌리기"));
  for (QPushButton* b : {gop_apply_, gop_reset_}) {
    if (b->property("screenState").toString() == QLatin1String("server_pending")) continue;  // 서버에 없음 — 그대로 둔다
    b->setEnabled(manage && !busy_gop);
    b->setToolTip(manage ? QString() : ui::kit::permissionTooltip(kManage));
  }
  gop_keep_->setEnabled(!busy_gop);
  const bool show_gop = !gop.isEmpty() || kept || applied;
  gop_card_->setVisible(show_gop);

  // DCLogic ntpT: todo ⚠ "+2.4초 · NTP 없음" · set ✓ "NTP 10.0.0.10 · 오차 0.1초"(초록, 버튼 없음)
  const QString time_state = recommendation(QStringLiteral("time"));
  const bool set = time_state == QLatin1String("set");
  time_card_->setProperty("recState", set ? QStringLiteral("set") : QStringLiteral("todo"));
  ui::kit::repolish(time_card_);
  setIconOf(time_icon_, set ? QStringLiteral("check-circle-fill") : QStringLiteral("triangle-fill"),
            set ? QStringLiteral("okt") : QStringLiteral("evt"), m::kIconXs);
  time_text_->setText(set ? ntp_text_.value(key) : time.isEmpty() ? QString() : time + QStringLiteral(" · ") + ntpState(t->probe));
  setTone(time_text_, set ? QStringLiteral("okt") : QStringLiteral("tx"));
  time_apply_->setVisible(!set);
  const QString ntp = ntpServerAddress();
  time_apply_->setText(busy_time       ? QStringLiteral("맞추는 중…")
                       : ntp.isEmpty() ? QStringLiteral("NTP 를 서버로")
                                       : QStringLiteral("NTP 를 서버 %1 으로").arg(ntp));
  if (time_apply_->property("screenState").toString() != QLatin1String("server_pending")) {
    time_apply_->setEnabled(manage && !busy_time);
    time_apply_->setToolTip(manage ? QString() : ui::kit::permissionTooltip(kManage));
  }
  const bool show_time = !time.isEmpty() || set;
  time_card_->setVisible(show_time);
  no_rec_->setVisible(!show_gop && !show_time);
  no_rec_->setText(!t || t->running || t->probe.is_null()       ? QStringLiteral("조사 전")
                   : authFailed(t->probe) || authLocked(t->probe) ? QStringLiteral("인증 뒤 표시")
                                                                  : QStringLiteral("권고 없음"));
}

QString DiscoveryWizard::recommendation(const QString& kind) const {
  if (current_ < 0 || current_ >= static_cast<int>(targets_.size())) return QStringLiteral("todo");
  return rec_state_.value(targets_[current_].found.key + QLatin1Char('/') + kind, QStringLiteral("todo"));
}

QString DiscoveryWizard::ntpServerAddress() const {
  const Target* t = current_ >= 0 && current_ < static_cast<int>(targets_.size()) ? &targets_[current_] : nullptr;
  // 카메라 망 쪽 서버 주소(캔버스 "NTP 를 서버 10.0.0.10 으로") — 카메라 주소를 품는 NIC, 없으면 고른 NIC
  for (const Nic& n : nics_)
    if (t && !n.address.isEmpty() && cidrContains(n.cidr, t->found.host)) return n.address;
  for (const Nic& n : nics_)
    if (n.name == nic() && !n.address.isEmpty()) return n.address;
  return deps_.rest ? deps_.rest->baseUrl().host() : QString();
}

void DiscoveryWizard::applyGop(bool undo) {
  if (current_ < 0 || current_ >= static_cast<int>(targets_.size()) || !rec_busy_.isEmpty() || !allowed(kManage)) return;
  Target& t = targets_[current_];
  const QString key = t.found.key;
  const Profile* rec = nullptr;
  const auto list = profiles(t.probe);
  for (const Profile& p : list)
    if (p.token == t.record) rec = &p;
  if (!rec || rec->fps <= 0) return;
  // 적용 = fps × 1초(PRD R5 권고 GOP 1~2초), 되돌리기 = 적용 전 값
  const int gov = undo ? gop_original_.value(key, rec->gov) : static_cast<int>(std::lround(rec->fps));
  if (!undo) gop_original_.insert(key, rec->gov);
  json body = targetAccess(t);
  body["profile"] = ss(rec->token);
  body["gov"] = gov;
  rec_busy_ = key + QStringLiteral("/gop");
  refreshRecommendations();
  QPointer<DiscoveryWizard> self(this);
  const int gen = generation_;
  const QString token = rec->token;
  deps_.rest->post(QStringLiteral("/api/v1/discovery/encoder"), body, [self, gen, key, token, gov, undo](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    self->rec_busy_.clear();
    auto t = std::find_if(self->targets_.begin(), self->targets_.end(), [&](const Target& x) { return x.found.key == key; });
    if (t == self->targets_.end()) return;
    if (!r.ok) {
      const Probe p = ui::kit::classifyProbe(r);
      if (p == Probe::ServerPending) {
        markPending(self->gop_apply_, kEncoderEndpoint);  // 서버에 없음 — 버튼에 드러내고 알림
        emit self->notice(QStringLiteral("서버 준비 중 — ") + kEncoderEndpoint);
      } else {
        // 카메라 인증 잠금으로 보내지 않음(502 camera_failed reason auth_locked · retry_ms, R3.4-5) — 설계 S9-02 잠김 문구로
        const json err = r.body.is_object() ? r.body.value("error", json::object()) : json::object();
        const json details = err.is_object() ? err.value("details", json::object()) : json::object();
        const bool locked = details.is_object() && details.value("reason", "") == "auth_locked";
        const qint64 retry_ms = locked && details.contains("retry_ms") && details["retry_ms"].is_number()
                                    ? details["retry_ms"].get<qint64>()
                                    : 0;
        const QString why =
            locked ? (retry_ms > 0 ? QStringLiteral("카메라 잠김 · 풀림 예상 ") +
                                         QDateTime::currentDateTime().addMSecs(retry_ms).toString(QStringLiteral("HH:mm"))
                                   : QStringLiteral("카메라 잠김 · 풀림 시각 모름"))
            : p == Probe::NoPermission ? ui::kit::permissionTooltip(kManage)
            : r.error.message.isEmpty() ? QStringLiteral("서버 오류")
                                        : r.error.message;
        emit self->notice(QStringLiteral("GOP 를 바꾸지 못했습니다 — ") + why);
      }
      if (!undo) self->gop_original_.remove(key);
      self->refreshRecommendations();
      return;
    }
    // 카메라가 받아들인 값(서버가 돌려주면 그것) — 표 · 권고 글이 따라간다
    const int now = r.body.is_object() && r.body.contains("gov") && r.body["gov"].is_number() ? r.body["gov"].get<int>() : gov;
    setProfileGov(t->probe, token, now);
    if (undo) {
      self->rec_state_.remove(key + QStringLiteral("/gop"));
      self->gop_original_.remove(key);
    } else {
      self->rec_state_.insert(key + QStringLiteral("/gop"), QStringLiteral("applied"));
    }
    emit self->notice(undo ? QStringLiteral("GOP 를 되돌렸습니다") : QStringLiteral("카메라 GOP 를 바꿨습니다 — 재조사 때 다시 확인합니다"));
    self->refreshTargetDetail();
  });
}

void DiscoveryWizard::setNtp() {
  if (current_ < 0 || current_ >= static_cast<int>(targets_.size()) || !rec_busy_.isEmpty() || !allowed(kManage)) return;
  Target& t = targets_[current_];
  const QString key = t.found.key;
  const QString server = ntpServerAddress();
  if (server.isEmpty()) return;
  json body = targetAccess(t);
  body["ntp_server"] = ss(server);
  rec_busy_ = key + QStringLiteral("/time");
  refreshRecommendations();
  QPointer<DiscoveryWizard> self(this);
  const int gen = generation_;
  deps_.rest->post(QStringLiteral("/api/v1/discovery/ntp"), body, [self, gen, key, server](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    self->rec_busy_.clear();
    if (!r.ok) {
      const Probe p = ui::kit::classifyProbe(r);
      if (p == Probe::ServerPending) {
        markPending(self->time_apply_, kNtpEndpoint);
        emit self->notice(QStringLiteral("서버 준비 중 — ") + kNtpEndpoint);
      } else {
        emit self->notice(QStringLiteral("NTP 를 맞추지 못했습니다 — ") +
                          (p == Probe::NoPermission ? ui::kit::permissionTooltip(kManage)
                                                    : (r.error.message.isEmpty() ? QStringLiteral("서버 오류") : r.error.message)));
      }
      self->refreshRecommendations();
      return;
    }
    // "NTP 10.0.0.10 · 오차 0.1초" — 서버가 맞춘 뒤 다시 잰 오차(offset_ms)를 주면 함께
    QString text = QStringLiteral("NTP ") + (field(r.body, "ntp_server").isEmpty() ? server : field(r.body, "ntp_server"));
    if (r.body.is_object() && r.body.contains("offset_ms") && r.body["offset_ms"].is_number())
      text += QStringLiteral(" · 오차 %1초").arg(std::abs(r.body["offset_ms"].get<double>()) / 1000.0, 0, 'f', 1);
    self->ntp_text_.insert(key, text);
    self->rec_state_.insert(key + QStringLiteral("/time"), QStringLiteral("set"));
    emit self->notice(QStringLiteral("카메라 시각을 서버 NTP 로 맞췄습니다"));
    self->refreshRecommendations();
  });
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

void DiscoveryWizard::pickThird(const QString& token) {
  if (current_ < 0 || current_ >= static_cast<int>(targets_.size())) return;
  Target& t = targets_[current_];
  if (token.isEmpty() || token == QLatin1String("none")) {
    t.third = QStringLiteral("none");
    refreshTargetDetail();
    return;
  }
  for (const Profile& p : profiles(t.probe))
    if (p.token == token && p.usable) {
      t.third = token;
      refreshTargetDetail();
      return;
    }
}

void DiscoveryWizard::registerAll() {
  if (registering_ || targets_.empty() || !allowed(kManage)) return;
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
  // 배치만 · 조사 중 · 조사 실패 · Basic 을 허용하지 않은 basic_only 면 조사 결과를 싣지 않는다 — 접속 정보만 두고
  // 카메라 설정에서 다시 조사한다
  const bool place = it->place_only || it->running || !probeOk(it->probe) || (basicOnly(it->probe) && !it->allow_basic);
  f.probe = place ? json() : it->probe;
  const json body = cameraBody(f, targetUser(*it), targetPassword(*it), it->record, it->live, it->third, it->allow_basic);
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

void DiscoveryWizard::setStep(Step step) {
  step_ = step;
  // 떠나는 쪽이 포커스를 갖고 있으면 새 쪽의 첫 요소로(S9 = 조사 단계 표, S8 = [다시 검색]) — Qt 의 Tab 이동에 맡기지 않는다
  QWidget* leaving = pages_->widget(step == Step::Search ? 1 : 0);
  moveFocusOff(leaving, nullptr);
  pages_->setCurrentIndex(step == Step::Search ? 0 : 1);
  if (QWidget* focus = QApplication::focusWidget(); !focus && isVisible())
    (step == Step::Search ? static_cast<QWidget*>(scan_) : static_cast<QWidget*>(probe_table_))->setFocus(Qt::OtherFocusReason);
  card_->setMaximumWidth(step == Step::Search ? kCardS8 : kCardS9);
  help_s8_->setVisible(step == Step::Search);
  help_s9_->setVisible(step == Step::Probe);
  refreshStepBar();
  refreshNet();
  if (step == Step::Search) summary_->clear();
  if (step == Step::Probe) refreshProbe();
}

void DiscoveryWizard::reset() {
  ++generation_;
  poll_timer_.stop();
  found_.clear();
  selected_.clear();
  targets_.clear();
  rec_state_.clear();
  range_queue_.clear();
  range_inflight_ = 0;
  current_ = -1;
  registering_ = false;
  searched_ = false;
  search_failed_ = false;
  run_keys_.clear();
  empty_dismissed_ = false;
  stale_ = false;
  mismatch_.reset();
  gop_original_.clear();
  ntp_text_.clear();
  rec_busy_.clear();
  if (!nics_loaded_) loadNics();
  password_->clear();
  auth_user_->clear();
  auth_password_->clear();
  basic_->setChecked(false);
  setMode(Mode::Auto);
  setPhase(QStringLiteral("idle"), QString());
  setStatus({}, {}, {}, {});
  setStep(Step::Search);
  refreshPermissions();
  refreshIcons();
  refreshResults();
}

void DiscoveryWizard::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  // 처음 열 때 자동 검색을 바로 한다 — 같은 망의 카메라는 대개 이것으로 끝난다
  if (!searched_ && step_ == Step::Search && mode_ == Mode::Auto && allowed(kPermission)) startSearch();
}

}  // namespace nvr::client::screens::discovery
