#include "screens/audit/audit_page.h"

#include <algorithm>
#include <utility>

#include <QAccessible>
#include <QApplication>
#include <QComboBox>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "net/tls_trust.h"
#include "screens/camera_settings/settings_widgets.h"
#include "ui/help_button.h"
#include "ui/kit/buttons.h"
#include "ui/kit/data_table.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/require_permission.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::audit {

namespace m = ui::metrics;
using health::Tone;
using nlohmann::json;

namespace {

const QString kPerm = QStringLiteral("audit.view");
const QString kVerifyPath = QStringLiteral("/api/v1/audit/verify");
const QStringList kEndpoints = {QStringLiteral("GET /api/v1/audit"), QStringLiteral("POST /api/v1/audit/verify"),
                                QStringLiteral("GET /api/v1/audit/export")};
constexpr int kDetailWidth = 300;  // 캔버스 오른쪽 판(flex 1 1 300px)
constexpr int kKeyWidth = 76;      // 상세 이름 열
constexpr int kGutter = 14;        // 머리 · 조건 줄 · 표 바깥 여백

// 결과 · 상태 글자는 기호(✓ ✕ ○ ◔ ⟳)로 뜻을 가른다(색만으로 가르지 않음) — 본문 글꼴(맑은 고딕)에 없는 기호가
// 상자로 그려지지 않게 기호 글꼴을 대체 목록 끝에 둔다(글자마다 앞 글꼴부터 찾는다).
const QString kSymbolFamily = QStringLiteral("Segoe UI Symbol");

QFont textFont(int px, QFont::Weight w = QFont::Normal) {
  QFont f = ui::uiFont(px, w);
  QStringList fams = f.families();
  if (!fams.contains(kSymbolFamily)) fams << kSymbolFamily;
  f.setFamilies(fams);
  return f;
}

QFont monoFont(int px, QFont::Weight w = QFont::Normal) {
  QFont f = ui::uiFont(px, w);
  f.setFamilies({QStringLiteral("IBM Plex Mono"), QStringLiteral("Consolas"), kSymbolFamily, QStringLiteral("monospace")});
  return f;
}

QLabel* muted(const QString& text, QWidget* parent, int px = m::kTextSm) {
  QLabel* l = health::mutedLabel(text, parent);
  l->setFont(textFont(px));
  return l;
}

Tone toneOf(Mark mk) {
  switch (mk) {
    case Mark::Ok: return Tone::Ok;
    case Mark::Bad: return Tone::Bad;
    case Mark::Warn: return Tone::Warn;
    case Mark::Plain: break;
  }
  return Tone::Normal;
}

// 탭별 ? 도움말(캔버스 defs.head · body · detail)
struct TabHelp {
  QString head, body, detail;
};
TabHelp tabHelp(Tab t) {
  switch (t) {
    case Tab::View:
      return {QStringLiteral("S20-03 열람 대장"),
              QStringLiteral("재생 세션마다 누가 · 어느 카메라의 · 어느 구간을 · 얼마나 봤는지 자동으로 남습니다."),
              QStringLiteral("라이브 시청은 남기지 않고, 녹화 재생 · 이벤트 재생 · 내려받기 미리보기를 남깁니다. 권한 때문에 거부된 "
                             "시도도 한 줄로 남습니다.")};
    case Tab::Export:
      return {QStringLiteral("S20-03 반출 대장"),
              QStringLiteral("내보내기 · 녹화 다운로드 · 정보주체 열람 요구마다 사유 · 승인자 · 파일 해시와 처리 상태가 남습니다."),
              QStringLiteral("이 표는 조회만 합니다. 요청 · 결재 · 제공 · 종결은 담당자가 운영 화면(S5 · S23 · S21)에서 처리하고, 그 "
                             "기록이 여기로 들어옵니다. 열람 요구는 처리 기한(접수 후 10일)을 D-일로 보여 주며 기한 3일 전부터 "
                             "주황입니다.")};
    case Tab::Destroy:
      return {QStringLiteral("S20-03 파기 대장"),
              QStringLiteral("보존기간이 지나 삭제한 날마다 대상 날짜 · 카메라 수 · 파일 수 · 키(DEK) 삭제가 남습니다."),
              QStringLiteral("증거 보존 잠금(S21)이 걸린 영상은 삭제에서 빠지고, 그 날짜 DEK 도 유지됩니다. 빠진 건수는 비고에 "
                             "남습니다.")};
    case Tab::Log: break;
  }
  return {QStringLiteral("S20-01 감사 로그"),
          QStringLiteral("누가 · 어디서 · 무엇을 · 결과가 어땠는지 모든 보안 관련 행위를 시간 순으로 남깁니다."),
          QStringLiteral("분류: 인증 · 권한 · 설정 · 영상 · 반출 · 파기 · 시스템. 실패한 시도와 권한 거부도 기록합니다. 보관 기간은 "
                         "3년이며 행은 지울 수 없습니다.")};
}

// 열 모양(캔버스 styles) — 0 보통 · 1 흐림(tx3) · 2 고정폭(tx2) · 3 결과
enum class ColStyle { Plain, Dim, Mono, Result };
QList<ColStyle> colStyles(Tab t) {
  using S = ColStyle;
  switch (t) {
    case Tab::View: return {S::Mono, S::Dim, S::Plain, S::Mono, S::Mono, S::Dim, S::Result};
    case Tab::Export: return {S::Mono, S::Mono, S::Plain, S::Dim, S::Plain, S::Result, S::Mono};
    case Tab::Destroy: return {S::Mono, S::Mono, S::Plain, S::Mono, S::Mono, S::Result, S::Dim};
    case Tab::Log: break;
  }
  return {S::Mono, S::Plain, S::Dim, S::Plain, S::Plain, S::Result, S::Dim};
}
// 열 폭(캔버스 1440 에서 잰 값 — 마지막 열은 늘림)
QList<int> colWidths(Tab t) {
  switch (t) {
    case Tab::View: return {136, 172, 130, 150, 96, 200};
    case Tab::Export: return {136, 110, 130, 200, 236, 130};
    case Tab::Destroy: return {136, 110, 80, 80, 80, 100};
    case Tab::Log: break;
  }
  // 본문 글꼴이 맑은 고딕(캔버스 Pretendard 보다 넓다)이라 결과 · 분류 · 사용자 열을 넓힘. 행위 열은 캔버스의 가장 긴 글
  // ("오디오 녹음 잠금 해제 시도" · "내보내기 · 암호화 원본")이 잘리지 않게.
  return {136, 172, 64, 186, 206, 76};
}

// 고른 행에서도 결과 열의 의미 색(✓ okt · ✕ rect · ! evt)을 지킨다 — 앱 QSS 의 item:selected 글자색이 칸 색을 덮기 때문에
// 바탕 · 선택은 스타일로 그리고 글자는 모델의 ForegroundRole 로 직접 쓴다. 고른 행은 캔버스처럼 sel 바탕만(왼쪽 막대 없음).
class CellDelegate : public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::QStyledItemDelegate;
  void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
    QStyleOptionViewItem opt(option);
    initStyleOption(&opt, index);
    const QString text = opt.text;
    opt.text.clear();
    const QWidget* w = opt.widget;
    QStyle* style = w ? w->style() : QApplication::style();
    style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, w);
    const QRect r = style->subElementRect(QStyle::SE_ItemViewItemText, &opt, w).adjusted(4, 0, -4, 0);
    const QVariant fg = index.data(Qt::ForegroundRole);
    painter->save();
    painter->setFont(opt.font);
    painter->setPen(fg.isValid() ? fg.value<QBrush>().color() : ui::ThemeManager::instance().color(u"tx"));
    painter->drawText(r, Qt::AlignLeft | Qt::AlignVCenter, QFontMetrics(opt.font).elidedText(text, Qt::ElideRight, r.width()));
    painter->restore();
  }
};

QString failText(const net::ApiResult& r) {
  if (r.error.http_status == 0) return QStringLiteral("서버 응답 없음");
  if (r.error.http_status == 403) return QStringLiteral("권한 없음 · audit.view 필요");
  if (r.error.http_status == 404 || r.error.http_status == 405 || r.error.http_status == 501)
    return QStringLiteral("서버 준비 중");
  return r.error.message.isEmpty() ? QStringLiteral("HTTP %1").arg(r.error.http_status) : r.error.message;
}

}  // namespace

// ---------------------------------------------------------------- 화면

AuditPage::AuditPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S20"));
  nam_ = new QNetworkAccessManager(this);
  ui::kit::setThemedStyle(
      this, camera_settings::settingsStyle() +
                QStringLiteral(
                    " #S20-head { background: {{tb}}; border: none; border-bottom: 1px solid {{ln}}; }"
                    " #S20-filters { border: none; border-bottom: 1px solid {{ln}}; }"
                    " #S20-tabs { background: {{bg}}; border: 1px solid {{ln2}}; border-radius: 7px; }"
                    " #S20-tabs QPushButton { background: transparent; border: none; border-radius: 5px; color: {{tx3}};"
                    "   padding: 0 12px; min-height: %1px; }"
                    " #S20-tabs QPushButton:hover { color: {{tx}}; }"
                    " #S20-tabs QPushButton:checked { background: {{acb}}; color: {{act}}; font-weight: 600; }"
                    " QPushButton#S20-01-fail:checked { background: {{acb}}; border-color: {{ac}}; color: {{act}}; font-weight: 600; }"
                    " #S20-01-card { background: {{pn}}; border: 1px solid {{ln}}; border-radius: %2px; }"
                    " #S20-01-table { background: transparent; border: none; }"
                    " #S20-01-table::item { border: none; border-bottom: 1px solid {{ln}}; padding: 0 6px; }"
                    " #S20-01-table QHeaderView::section { font-weight: 500; border: none; border-bottom: 1px solid {{ln}};"
                    "   padding: 0 6px; }"
                    " #S20-01-empty { background: transparent; }"
                    " #S20-03 { background: {{pn}}; border: none; border-left: 1px solid {{ln}}; }"
                    " #S20-03-head { border: none; border-bottom: 1px solid {{ln}}; }"
                    " #S20-03-chain { border: none; border-top: 1px solid {{ln}}; }"
                    " #S20-04 { border: none; border-top: 1px solid {{ln}}; }")
                    .arg(m::kControlSmall)
                    .arg(m::kRadiusLg));

  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildHead());
  col->addWidget(buildFailoverBand());

  auto* content = new QWidget;
  auto* ccol = new QVBoxLayout(content);
  ccol->setContentsMargins(0, 0, 0, 0);
  ccol->setSpacing(0);
  ccol->addWidget(buildFilters());
  auto* body = new QWidget(content);
  auto* split = new QHBoxLayout(body);
  split->setContentsMargins(0, 0, 0, 0);
  split->setSpacing(0);
  split->addWidget(buildTable(body), 1);
  split->addWidget(buildDetail(body));
  ccol->addWidget(body, 1);

  state_ = new ui::kit::ScreenState(content, this);
  state_->setObjectName(QStringLiteral("S20-state"));
  connect(state_, &ui::kit::ScreenState::retryRequested, this, &AuditPage::reload);
  col->addWidget(state_, 1);

  period_->setText(defaultPeriod());
  parsePeriod(period_->text(), deps_.zone, &from_us_, &to_us_);

  if (deps_.session) {
    ui::kit::requirePermission(verify_btn_, deps_.session, kPerm);
    ui::kit::requirePermission(csv_btn_, deps_.session, kPerm);
    connect(deps_.session, &net::SessionManager::loggedIn, this, [this] {
      refreshPermission();
      if (isVisible()) {
        reload();
        fetchLastVerify();
      }
    });
    connect(deps_.session, &net::SessionManager::stateChanged, this,
            [this](net::SessionManager::State s) { setOnline(s != net::SessionManager::State::Reconnecting); });
    connect(deps_.session, &net::SessionManager::sessionRestored, this, [this] {
      setOnline(true);
      reload();
    });
  }
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] { refreshTable(); });

  refreshTabs();
  refreshPermission();
  refreshVerify();
  refreshTable();
  refreshDetail();
}

QWidget* AuditPage::buildHead() {
  auto* head = new QFrame(this);
  head->setObjectName(QStringLiteral("S20-head"));
  head->setAttribute(Qt::WA_StyledBackground);
  auto* row = new QHBoxLayout(head);
  row->setContentsMargins(kGutter, m::kSpaceMd, kGutter, m::kSpaceMd);
  row->setSpacing(m::kSpaceMd + 2);
  auto* title = new QLabel(QStringLiteral("감사"), head);
  title->setObjectName(QStringLiteral("S20-title"));
  title->setFont(textFont(m::kTextMd, QFont::DemiBold));
  row->addWidget(title);
  QLabel* badge = camera_settings::chipLabel(QStringLiteral("S20-badge"), head);
  camera_settings::setChip(badge, QStringLiteral("조회 전용"), Tone::Normal);
  badge->setAccessibleName(QStringLiteral("조회 전용 화면"));
  row->addWidget(badge);
  who_ = muted(QString(), head);
  who_->setObjectName(QStringLiteral("S20-who"));
  row->addWidget(who_);
  auto* help = new ui::HelpButton(
      QStringLiteral("S20 감사 · 조회 전용"),
      QStringLiteral("감사자만 여는 조회 화면입니다. 여기서는 기록을 보고 검증 · 내려받기만 하며 고치거나 처리하지 않습니다."),
      QStringLiteral("필요 권한 audit.view. 시스템관리자도 볼 수 없고(직무 분리), 감사자에게는 영상 권한이 없습니다. 반출 · 열람 "
                     "요구의 접수 · 결재 · 종결은 운영 화면에서 합니다: 내보내기(S5) · 녹화 다운로드(S23) · 증거 보존(S21). "
                     "audit.view 가 없으면 메뉴에 나오지 않고, 주소로 열면 권한 없음 카드만 보입니다."),
      head);
  help->setProperty("nvrId", QStringLiteral("S20-help"));  // objectName 은 helpButton(앱 QSS) 그대로
  row->addWidget(help);
  row->addStretch(1);

  auto* seg = new QFrame(head);
  seg->setObjectName(QStringLiteral("S20-tabs"));
  seg->setAttribute(Qt::WA_StyledBackground);
  seg->setAccessibleName(QStringLiteral("기록 종류"));
  auto* srow = new QHBoxLayout(seg);
  srow->setContentsMargins(2, 2, 2, 2);
  srow->setSpacing(2);
  for (Tab t : {Tab::Log, Tab::View, Tab::Export, Tab::Destroy}) {
    auto* b = new QPushButton(tabLabel(t), seg);
    b->setObjectName(QStringLiteral("S20-tab-") + tabId(t));
    b->setCheckable(true);
    b->setFont(textFont(m::kTextSm + 1));
    b->setAccessibleName(tabLabel(t) + QStringLiteral(" 탭"));
    connect(b, &QPushButton::clicked, this, [this, t] { setTab(t); });
    srow->addWidget(b);
    tabs_ << b;
  }
  row->addWidget(seg);
  return head;
}

QFrame* AuditPage::buildFailoverBand() {
  failover_ = new QFrame(this);
  failover_->setObjectName(QStringLiteral("S20-failover"));
  failover_->setProperty("strip", QStringLiteral("warn"));
  failover_->setProperty("screenState", QStringLiteral("failover"));
  failover_->setAttribute(Qt::WA_StyledBackground);
  auto* row = new QHBoxLayout(failover_);
  row->setContentsMargins(kGutter, m::kSpaceSm, kGutter, m::kSpaceSm);
  row->setSpacing(m::kSpaceMd);
  auto* l = new QLabel(QStringLiteral("⟳ 서버 전환 중 · 조회 · 검증 · 내려받기 보류 — 전환되면 다시 불러옵니다"), failover_);
  l->setObjectName(QStringLiteral("S20-failover-text"));
  l->setFont(textFont(m::kTextSm, QFont::DemiBold));
  health::setTone(l, Tone::Warn);
  row->addWidget(l);
  row->addStretch(1);
  failover_->hide();
  return failover_;
}

QWidget* AuditPage::buildFilters() {
  auto* bar = new QFrame;
  bar->setObjectName(QStringLiteral("S20-filters"));
  auto* row = new QHBoxLayout(bar);
  row->setContentsMargins(kGutter, m::kSpaceMd + 2, kGutter, m::kSpaceMd + 2);
  row->setSpacing(m::kSpaceMd + 2);

  auto labeled = [bar, row](const QString& text, QWidget* field) {
    auto* box = new QHBoxLayout;
    box->setSpacing(m::kSpaceSm);
    QLabel* l = camera_settings::fieldLabel(text, bar);
    l->setFont(textFont(m::kTextSm));
    l->setBuddy(field);
    box->addWidget(l);
    box->addWidget(field);
    row->addLayout(box);
  };

  period_ = new QLineEdit(bar);
  period_->setObjectName(QStringLiteral("S20-01-period"));
  period_->setFont(monoFont(m::kTextBody));
  period_->setFixedWidth(210);
  period_->setAccessibleName(QStringLiteral("기간"));
  period_->setToolTip(QStringLiteral("기간 — 시작 ~ 끝(YYYY-MM-DD ~ YYYY-MM-DD)"));
  connect(period_, &QLineEdit::editingFinished, this, [this] { setPeriod(period_->text()); });
  labeled(QStringLiteral("기간"), period_);

  user_ = new QComboBox(bar);
  user_->setObjectName(QStringLiteral("S20-01-user"));
  user_->setMinimumWidth(112);
  user_->addItem(QStringLiteral("전체"), QString());
  connect(user_, &QComboBox::activated, this, [this] { reload(); });
  labeled(QStringLiteral("사용자"), user_);

  category_ = new QComboBox(bar);
  category_->setObjectName(QStringLiteral("S20-01-category"));
  for (const QString& c : categoryLabels()) category_->addItem(c, categoryCode(c));
  connect(category_, &QComboBox::activated, this, [this] { reload(); });
  labeled(QStringLiteral("분류"), category_);

  // V4 · R8.12: 필터 사이 결합 — 모두(AND, 기본) · 하나라도(OR). 감사 로그 탭에서만(대장 탭은 분류가 정해져 있다)
  match_ = new QComboBox(bar);
  match_->setObjectName(QStringLiteral("S20-01-match"));
  match_->addItem(QStringLiteral("모두 맞음"), QStringLiteral("all"));
  match_->addItem(QStringLiteral("하나라도 맞음"), QStringLiteral("any"));
  match_->setToolTip(QStringLiteral("사용자 · 분류 · 실패 조건을 모두(AND) 또는 하나라도(OR) 맞는 기록으로 — 기간은 늘 건다"));
  connect(match_, &QComboBox::activated, this, [this] { reload(); });
  labeled(QStringLiteral("조건"), match_);

  fail_btn_ = ui::kit::secondaryButton(QStringLiteral("실패 · 반려만"), bar);
  fail_btn_->setObjectName(QStringLiteral("S20-01-fail"));
  fail_btn_->setCheckable(true);
  connect(fail_btn_, &QPushButton::clicked, this, [this] { toggleFail(); });
  row->addWidget(fail_btn_);
  row->addStretch(1);

  csv_state_ = new QLabel(bar);
  csv_state_->setObjectName(QStringLiteral("S20-02-csv-state"));
  csv_state_->setFont(textFont(m::kTextSm, QFont::DemiBold));
  csv_state_->hide();
  row->addWidget(csv_state_);
  verify_text_ = new QLabel(bar);
  verify_text_->setObjectName(QStringLiteral("S20-02-status"));
  verify_text_->setFont(textFont(m::kTextBody, QFont::DemiBold));
  row->addWidget(verify_text_);
  verify_sub_ = muted(QString(), bar);
  verify_sub_->setObjectName(QStringLiteral("S20-02-sub"));
  verify_sub_->setFont(monoFont(m::kTextSm));
  row->addWidget(verify_sub_);
  auto* vhelp = new ui::HelpButton(
      QStringLiteral("S20-02 HMAC 체인 검증"),
      QStringLiteral("모든 감사 행은 앞 행의 해시를 이어 받는 HMAC-SHA256 사슬입니다. 한 행이라도 바뀌거나 빠지면 검증이 "
                     "실패합니다."),
      QStringLiteral("실패하면 ✕ 체인 끊김과 처음 어긋난 행 번호를 빨갛게 보여 주고, 그 결과도 감사 로그에 남습니다. 서버는 매시 "
                     "정각에 자동 검증합니다. 내려받은 CSV 에는 서명 파일(.sig)이 함께 들어 있어 외부에서 다시 검증할 수 "
                     "있습니다."),
      bar);
  vhelp->setProperty("nvrId", QStringLiteral("S20-02-help"));
  row->addWidget(vhelp);
  verify_btn_ = ui::kit::secondaryButton(QStringLiteral("지금 검증"), bar);
  verify_btn_->setObjectName(QStringLiteral("S20-02-verify"));
  connect(verify_btn_, &QPushButton::clicked, this, &AuditPage::verify);
  row->addWidget(verify_btn_);
  csv_btn_ = ui::kit::secondaryButton(QStringLiteral("CSV 내려받기"), bar);
  csv_btn_->setObjectName(QStringLiteral("S20-02-csv"));
  csv_btn_->setToolTip(QStringLiteral("지금 조건의 기록을 CSV 로 — 해시 · 체크포인트 파일(.sig) 함께"));
  connect(csv_btn_, &QPushButton::clicked, this, [this] { downloadCsv(); });
  row->addWidget(csv_btn_);
  return bar;
}

QWidget* AuditPage::buildTable(QWidget* parent) {
  auto* left = new QWidget(parent);
  left->setObjectName(QStringLiteral("S20-01"));
  auto* col = new QVBoxLayout(left);
  col->setContentsMargins(kGutter, m::kSpaceLg, kGutter, m::kSpaceLg);
  col->setSpacing(m::kSpaceMd);

  auto* head = new QHBoxLayout;
  head->setSpacing(m::kSpaceMd);
  tab_title_ = new QLabel(left);
  tab_title_->setObjectName(QStringLiteral("S20-01-title"));
  tab_title_->setFont(textFont(m::kTextBody, QFont::DemiBold));
  head->addWidget(tab_title_);
  count_ = muted(QString(), left);
  count_->setObjectName(QStringLiteral("S20-01-count"));
  head->addWidget(count_);
  tab_help_slot_ = new QWidget(left);
  auto* slot = new QHBoxLayout(tab_help_slot_);
  slot->setContentsMargins(0, 0, 0, 0);
  head->addWidget(tab_help_slot_);
  head->addStretch(1);
  col->addLayout(head);

  auto* card = card_ = new QFrame(left);
  card->setObjectName(QStringLiteral("S20-01-card"));
  card->setAttribute(Qt::WA_StyledBackground);
  auto* ccol = new QVBoxLayout(card);
  ccol->setContentsMargins(1, 1, 1, 1);
  ccol->setSpacing(0);
  table_stack_ = new QStackedWidget(card);
  model_ = new QStandardItemModel(0, 7, this);
  table_ = new ui::kit::DataTable(table_stack_);
  table_->setObjectName(QStringLiteral("S20-01-table"));
  table_->setModel(model_);
  table_->setItemDelegate(new CellDelegate(table_));
  table_->setSortingEnabled(false);  // 정렬은 서버가 한다(V4) — 머리글을 누르면 sort · order 로 다시 받는다
  connect(table_->horizontalHeader(), &QHeaderView::sectionClicked, this, [this](int column) {
    const QString key = sortKeyOf(tab_, column);
    if (key.isEmpty()) return;
    order_ = key == sort_ && order_ == QLatin1String("desc") ? QStringLiteral("asc") : QStringLiteral("desc");
    sort_ = key;
    table_->horizontalHeader()->setSortIndicatorShown(true);
    table_->horizontalHeader()->setSortIndicator(column, order_ == QLatin1String("asc") ? Qt::AscendingOrder : Qt::DescendingOrder);
    reload();
  });
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->setAccessibleName(QStringLiteral("기록 표"));
  connect(table_->selectionModel(), &QItemSelectionModel::currentChanged, this, [this](const QModelIndex& cur) {
    if (filling_ || !cur.isValid()) return;
    const QVariant i = model_->index(cur.row(), 0).data(Qt::UserRole);
    if (i.isValid()) selectRow(i.toInt());
  });
  table_stack_->addWidget(table_);

  empty_ = new QWidget(table_stack_);
  empty_->setObjectName(QStringLiteral("S20-01-empty"));
  empty_->setProperty("screenState", QStringLiteral("empty"));
  auto* ecol = new QVBoxLayout(empty_);
  ecol->setContentsMargins(m::kSpaceXl, 40, m::kSpaceXl, 40);
  ecol->setSpacing(m::kSpaceMd);
  auto* etitle = new QLabel(QStringLiteral("조건에 맞는 기록이 없습니다"), empty_);
  etitle->setObjectName(QStringLiteral("S20-01-empty-title"));
  etitle->setFont(textFont(m::kTextBody, QFont::DemiBold));
  etitle->setAlignment(Qt::AlignHCenter);
  ecol->addWidget(etitle);
  QLabel* enext = muted(QStringLiteral("기간 · 사용자 · 분류를 넓혀 보세요"), empty_);
  enext->setAlignment(Qt::AlignHCenter);
  ecol->addWidget(enext);
  auto* clear = ui::kit::secondaryButton(QStringLiteral("필터 풀기"), empty_);
  clear->setObjectName(QStringLiteral("S20-01-clear"));
  connect(clear, &QPushButton::clicked, this, &AuditPage::clearFilters);
  ecol->addWidget(clear, 0, Qt::AlignHCenter);
  ecol->addStretch(1);
  table_stack_->addWidget(empty_);
  ccol->addWidget(table_stack_);
  col->addWidget(card, 1);
  col->addStretch(0);  // 캔버스: 표 판은 행만큼만 — 남는 자리는 아래로(refreshTable 의 최대 높이)
  return left;
}

QWidget* AuditPage::buildDetail(QWidget* parent) {
  auto* panel = new QFrame(parent);
  panel->setObjectName(QStringLiteral("S20-03"));
  panel->setAttribute(Qt::WA_StyledBackground);
  panel->setFixedWidth(kDetailWidth);
  auto* col = new QVBoxLayout(panel);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);

  auto* head = new QFrame(panel);
  head->setObjectName(QStringLiteral("S20-03-head"));
  auto* hrow = new QHBoxLayout(head);
  hrow->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
  hrow->setSpacing(m::kSpaceMd);
  auto* title = new QLabel(QStringLiteral("기록 상세"), head);
  title->setFont(textFont(m::kTextBody, QFont::DemiBold));
  hrow->addWidget(title);
  hrow->addStretch(1);
  hrow->addWidget(new ui::HelpButton(
      QStringLiteral("S20-03 기록 상세"), QStringLiteral("고른 행의 전체 내용과 사슬 해시입니다."),
      QStringLiteral("이 행 HMAC = HMAC(키, 이전 해시 + 행 내용). 이전 해시가 앞 행의 값과 같으면 ✓ 일치. 대장 행에도 처리 "
                     "이력(누가 언제 결재 · 제공 · 종결)이 그대로 남지만, 이 화면에서는 바꿀 수 없습니다."),
      head));
  col->addWidget(head);

  detail_ = new QWidget(panel);
  detail_->setObjectName(QStringLiteral("S20-03-detail"));
  auto* dcol = new QVBoxLayout(detail_);
  dcol->setContentsMargins(0, 0, 0, 0);
  dcol->setSpacing(0);
  auto* fields = new QWidget(detail_);
  detail_grid_ = new QGridLayout(fields);
  detail_grid_->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  detail_grid_->setHorizontalSpacing(m::kSpaceMd);
  detail_grid_->setVerticalSpacing(m::kSpaceSm + 1);
  detail_grid_->setColumnMinimumWidth(0, kKeyWidth);
  detail_grid_->setColumnStretch(1, 1);
  dcol->addWidget(fields);

  auto* chain = new QFrame(detail_);
  chain->setObjectName(QStringLiteral("S20-03-chain"));
  auto* chain_outer = new QVBoxLayout;
  chain_outer->setContentsMargins(m::kSpaceLg, 0, m::kSpaceLg, 0);
  chain_outer->addWidget(chain);
  auto* ccol = new QVBoxLayout(chain);
  ccol->setContentsMargins(0, m::kSpaceMd + 2, 0, m::kSpaceMd + 2);
  ccol->setSpacing(m::kSpaceSm);
  auto* ctitle = new QLabel(QStringLiteral("사슬"), chain);
  ctitle->setFont(textFont(m::kTextSm, QFont::DemiBold));
  ccol->addWidget(ctitle);
  auto* cgrid = new QGridLayout;
  cgrid->setHorizontalSpacing(m::kSpaceMd);
  cgrid->setVerticalSpacing(m::kSpaceSm);
  cgrid->setColumnMinimumWidth(0, kKeyWidth);
  cgrid->setColumnStretch(1, 1);
  auto value = [chain, cgrid](int r, const QString& key, const QString& name, bool mono) {
    cgrid->addWidget(muted(key, chain), r, 0);
    auto* v = new QLabel(chain);
    v->setObjectName(name);
    v->setFont(mono ? monoFont(m::kTextSm) : textFont(m::kTextSm, QFont::DemiBold));
    v->setTextInteractionFlags(Qt::TextSelectableByMouse);
    cgrid->addWidget(v, r, 1);
    return v;
  };
  chain_seq_ = value(0, QStringLiteral("행 번호"), QStringLiteral("S20-03-seq"), true);
  chain_prev_ = value(1, QStringLiteral("이전 해시"), QStringLiteral("S20-03-prev"), true);
  chain_self_ = value(2, QStringLiteral("이 행 HMAC"), QStringLiteral("S20-03-self"), true);
  chain_mark_ = value(3, QStringLiteral("검증"), QStringLiteral("S20-03-verify"), false);
  ccol->addLayout(cgrid);
  dcol->addLayout(chain_outer);
  col->addWidget(detail_);

  none_ = new QLabel(QStringLiteral("행을 고르면 상세가 보입니다"), panel);
  none_->setObjectName(QStringLiteral("S20-03-none"));
  none_->setProperty("muted", true);
  none_->setFont(textFont(m::kTextSm));
  none_->setAlignment(Qt::AlignHCenter);
  none_->setContentsMargins(m::kSpaceXl, 32, m::kSpaceXl, 32);
  col->addWidget(none_);
  col->addStretch(1);

  // S20-04 처리 안내 — 이 화면에는 고치거나 처리하는 버튼이 없다
  auto* foot = new QFrame(panel);
  foot->setObjectName(QStringLiteral("S20-04"));
  auto* fcol = new QVBoxLayout(foot);
  fcol->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  fcol->setSpacing(m::kSpaceSm);
  auto* ftitle = new QLabel(QStringLiteral("처리는 운영 화면에서"), foot);
  ftitle->setFont(textFont(m::kTextSm, QFont::DemiBold));
  fcol->addWidget(ftitle);
  QLabel* fbody = muted(QStringLiteral("반출 결재 · 열람 요구 종결 · 증거 보존은 담당자가 처리합니다"), foot);
  fbody->setWordWrap(true);
  fcol->addWidget(fbody);
  QLabel* fwhere = muted(QStringLiteral("S5 내보내기 · S23 녹화 다운로드 · S21 증거 보존"), foot);
  fwhere->setObjectName(QStringLiteral("S20-04-where"));
  fwhere->setFont(monoFont(m::kTextXs));
  fwhere->setWordWrap(true);
  fcol->addWidget(fwhere);
  col->addWidget(foot);
  return panel;
}

void AuditPage::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  if (!requested_) {
    requested_ = true;
    reload();
    fetchLastVerify();
  }
}

// ---------------------------------------------------------------- 상태 · 조회

// 기간 기본값: 오늘까지 7일(캔버스 "2026-10-17 ~ 2026-10-23")
QString AuditPage::defaultPeriod() const {
  const qint64 now = deps_.now_us > 0 ? deps_.now_us : QDateTime::currentMSecsSinceEpoch() * 1000;
  const QDate today = QDateTime::fromMSecsSinceEpoch(now / 1000, deps_.zone).date();
  return formatPeriod(today.addDays(-6), today);
}

bool AuditPage::permitted() const { return !deps_.session || deps_.session->hasGlobalPermission(kPerm); }

void AuditPage::refreshPermission() {
  const bool ok = permitted();
  for (QPushButton* b : tabs_) b->setEnabled(ok);
  if (deps_.session) {
    // 캔버스 "jung.audit · 감사자" — audit.view 를 가진 사람이 감사자다(직무 분리: 시스템관리자는 갖지 않는다).
    // 권한이 없으면 권한 없음 카드만 보이므로 이름도 숨긴다.
    const QString name = qs(deps_.session->loginInfo().user.username);
    who_->setText(ok && !name.isEmpty() ? name + QStringLiteral(" · 감사자") : QString());
    who_->setVisible(ok && !name.isEmpty());
  } else {
    who_->hide();
  }
  if (!ok) state_->showNoPermission(kPerm);
}

Query AuditPage::query() const {
  Query q;
  q.tab = tab_;
  q.from_us = from_us_;
  q.to_us = to_us_;
  q.user = user_->currentData().toString();
  q.category = tab_ == Tab::Log ? category_->currentData().toString() : QString();
  if (tab_ == Tab::Log) {
    // 감사 로그 탭은 서버가 거르고 정렬한다 — 받은 1000행 안에서만 거르면 그 밖의 실패 기록이 숨는다
    if (fail_) q.results = {QStringLiteral("failed"), QStringLiteral("denied")};
    if (match_->currentData().toString() == QLatin1String("any")) q.match = QStringLiteral("any");
    q.sort = sort_;
    q.order = order_;
  }
  return q;
}

void AuditPage::reload() {
  if (!deps_.rest) return;
  if (!permitted()) {
    state_->showNoPermission(kPerm);
    return;
  }
  const int gen = ++generation_;
  loading_ = true;
  if (!loaded_) state_->showLoading();
  count_->setText(QStringLiteral("불러오는 중…"));
  QPointer<AuditPage> self(this);
  deps_.rest->get(queryPath(query()), [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    self->loading_ = false;
    if (!ui::kit::applyProbe(self->state_, ui::kit::classifyProbe(r), r, kEndpoints, kPerm)) {
      self->count_->clear();
      return;
    }
    self->audit_ = parseRows(r.body);
    self->loaded_ = true;
    self->state_->showReady();
    self->applyRows();
  });
}

void AuditPage::fetchLastVerify() {
  if (!deps_.rest || !permitted()) return;
  QPointer<AuditPage> self(this);
  // 나눠 한 검증(구간마다 한 행)을 합쳐 보려고 최근 몇 행을 받는다
  deps_.rest->get(QStringLiteral("/api/v1/audit?action=audit.verify&limit=20"), [self](net::ApiResult r) {
    if (!self || !r.ok || self->verify_.kind != Verify::Kind::None) return;
    const QList<AuditRow> rows = parseRows(r.body);
    if (rows.isEmpty()) return;
    self->verify_ = verifyFromRows(rows, self->deps_.zone);
    self->refreshVerify();
  });
}

bool AuditPage::setPeriod(const QString& text) {
  qint64 from = 0, to = 0;
  const bool ok = parsePeriod(text, deps_.zone, &from, &to);
  period_->setProperty("state", ok ? QString() : QStringLiteral("error"));
  ui::kit::repolish(period_);
  period_->setToolTip(ok ? QStringLiteral("기간 — 시작 ~ 끝(YYYY-MM-DD ~ YYYY-MM-DD)")
                         : QStringLiteral("✕ 기간 형식: 2026-10-17 ~ 2026-10-23(시작 ≤ 끝)"));
  if (!ok) return false;
  if (period_->text() != text) period_->setText(text);
  if (from == from_us_ && to == to_us_) return true;
  from_us_ = from;
  to_us_ = to;
  reload();
  return true;
}

void AuditPage::applyRows() {
  // 서버가 거르고 정렬해 다시 받으면(V4) 행 번호가 다른 기록을 가리킨다 — 고른 기록(seq)을 따라가고, 없으면 고름을 푼다
  const qint64 keep = sel_seq_;
  rows_ = buildRows(tab_, audit_, deps_.zone, deps_.now_us);
  if (keep) {
    sel_ = -1;
    for (int i = 0; i < rows_.size(); ++i)
      if (rows_[i].seq == keep) sel_ = i;
  }
  refreshUsers();
  refreshTable();
  refreshDetail();
}

void AuditPage::refreshUsers() {
  bool grew = false;
  for (const AuditRow& r : audit_) {
    if (r.username.isEmpty() || users_.contains(r.username)) continue;
    users_ << r.username;
    grew = true;
  }
  if (!grew) return;
  users_.sort();
  const QString cur = user_->currentData().toString();
  const QSignalBlocker block(user_);
  user_->clear();
  user_->addItem(QStringLiteral("전체"), QString());
  for (const QString& u : users_) user_->addItem(u, u);
  user_->setCurrentIndex(std::max(0, user_->findData(cur)));
}

// ---------------------------------------------------------------- 핸들러

void AuditPage::setTab(Tab tab) {
  if (!permitted()) return;
  tab_ = tab;
  sel_ = 0;
  sel_seq_ = 0;
  rows_.clear();
  refreshTabs();
  reload();  // 대장마다 서버 조건(분류)이 달라 다시 받는다
  refreshTable();
  refreshDetail();
}

void AuditPage::toggleFail() {
  fail_ = !fail_;
  fail_btn_->setChecked(fail_);
  if (tab_ == Tab::Log) reload();  // 감사 로그 탭은 서버에 result 로 다시 묻는다(V4)
  refreshTable();
  refreshDetail();
}

void AuditPage::selectRow(int index) {
  if (index < 0 || index >= rows_.size()) return;
  sel_ = index;
  sel_seq_ = rows_[index].seq;
  syncSelection();
  refreshDetail();
}

void AuditPage::syncSelection() {
  filling_ = true;
  int row = -1;
  for (int r = 0; r < model_->rowCount(); ++r)
    if (model_->index(r, 0).data(Qt::UserRole).toInt() == sel_) row = r;
  if (row >= 0) {
    if (table_->currentIndex().row() != row)
      table_->selectionModel()->setCurrentIndex(model_->index(row, 0),
                                                QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  } else {
    table_->selectionModel()->clearSelection();
  }
  filling_ = false;
}

void AuditPage::clearFilters() {
  // 안내 글 "기간 · 사용자 · 분류를 넓혀 보세요" 그대로 — 기간도 기본(오늘까지 7일)으로 되돌린다
  fail_ = false;
  fail_btn_->setChecked(false);
  match_->setCurrentIndex(0);
  user_->setCurrentIndex(0);
  category_->setCurrentIndex(0);
  period_->setText(defaultPeriod());
  period_->setProperty("state", QString());
  ui::kit::repolish(period_);
  parsePeriod(period_->text(), deps_.zone, &from_us_, &to_us_);
  reload();
  refreshTable();
  refreshDetail();
}

void AuditPage::verify() {
  if (verify_.kind == Verify::Kind::Running || !deps_.rest || !permitted() || !online_) return;
  // 진행 "31,200 / 48,213" — 아는 마지막 행 번호까지를 구간으로 나눠 차례로 검증한다(POST {from_seq, to_seq} 계약).
  // 마지막 구간은 끝까지(to 0)라 그사이 생긴 행도 들어간다.
  qint64 head = verify_.last_seq;
  for (const AuditRow& a : audit_) head = std::max(head, a.seq);
  Verify run;
  run.kind = Verify::Kind::Running;
  run.total = head;
  verify_ = run;
  verify_acc_ = Verify{};
  verify_chunks_ = verifyChunks(head, deps_.verify_chunk);
  ++verify_gen_;
  refreshVerify();
  verifyNext(0);
}

void AuditPage::verifyNext(int index) {
  if (index >= verify_chunks_.size()) return;
  const auto [from, to] = verify_chunks_[index];
  json body = json::object();
  if (from > 0) body["from_seq"] = from;
  if (to > 0) body["to_seq"] = to;
  QPointer<AuditPage> self(this);
  const int gen = verify_gen_;
  deps_.rest->post(kVerifyPath, body, [self, gen, index](net::ApiResult r) {
    if (!self || gen != self->verify_gen_) return;
    if (!r.ok) {
      Verify v;
      v.kind = Verify::Kind::Failed;
      v.error = failText(r);
      if (v.error == QStringLiteral("서버 준비 중")) v.error += QStringLiteral(" — POST /api/v1/audit/verify");
      self->verify_ = v;
      self->refreshVerify();
      return;
    }
    self->verify_acc_ = mergeVerify(self->verify_acc_, parseVerify(r.body));
    const bool last = index + 1 >= self->verify_chunks_.size();
    if (last || self->verify_acc_.kind == Verify::Kind::Broken) {
      self->verify_ = self->verify_acc_;
      self->verify_.at = QStringLiteral("방금 검증");
      self->refreshVerify();
      return;
    }
    self->verify_.done = self->verify_acc_.rows;
    self->refreshVerify();
    self->verifyNext(index + 1);
  });
}

void AuditPage::downloadCsv(const QString& path) {
  if (!deps_.rest || !permitted() || !online_) return;
  QString target = path;
  if (target.isEmpty()) {
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    const QString name = QStringLiteral("audit-%1-%2.csv")
                             .arg(QDateTime::fromMSecsSinceEpoch(from_us_ / 1000, deps_.zone).toString(QStringLiteral("yyyyMMdd")),
                                  QDateTime::fromMSecsSinceEpoch(to_us_ / 1000 - 1, deps_.zone).toString(QStringLiteral("yyyyMMdd")));
    const QString suggested = QDir(dir).filePath(name);
    target = deps_.pick_save_path ? deps_.pick_save_path(suggested)
                                  : QFileDialog::getSaveFileName(this, QStringLiteral("CSV 내려받기"), suggested,
                                                                 QStringLiteral("CSV (*.csv)"));
    if (target.isEmpty()) return;
  }
  QUrl url = deps_.rest->baseUrl();
  const QString p = exportPath(query());
  const int q = p.indexOf(QLatin1Char('?'));
  url.setPath(url.path() + (q < 0 ? p : p.left(q)));
  if (q >= 0) url.setQuery(p.mid(q + 1));
  QNetworkRequest req(url);
  if (!deps_.rest->token().isEmpty()) req.setRawHeader("Authorization", "Bearer " + deps_.rest->token().toUtf8());
  req.setTransferTimeout(std::max(deps_.rest->timeoutMs(), 1000) * 6);
  if (url.scheme() == QLatin1String("https")) req.setSslConfiguration(net::TlsTrust::instance().configuration());
  QNetworkReply* reply = nam_->get(req);
  if (url.scheme() == QLatin1String("https")) net::TlsTrust::instance().attach(reply);
  csv_btn_->setEnabled(false);
  setCsvState(QStringLiteral("○ 내려받는 중…"), Mark::Plain);

  const Query snapshot = query();
  connect(reply, &QNetworkReply::finished, this, [this, reply, target, snapshot] {
    reply->deleteLater();
    csv_btn_->setEnabled(permitted() && online_);
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray bytes = reply->readAll();
    if (reply->error() != QNetworkReply::NoError || status != 200) {
      net::ApiResult r;
      r.error.http_status = status;
      if (auto j = parseJson(bytes); j && j->is_object() && j->contains("error"))
        r.error.message = qs(j->at("error").value("message", std::string()));
      setCsvState(QStringLiteral("✕ 내려받기 실패 · ") + failText(r), Mark::Bad);
      return;
    }
    const QString sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    const QString server_sha = QString::fromLatin1(reply->rawHeader("X-Content-SHA256")).trimmed().toLower();
    if (!server_sha.isEmpty() && server_sha != sha) {
      setCsvState(QStringLiteral("✕ 해시 불일치 · 저장하지 않음 · 다시 받으세요"), Mark::Bad);
      return;
    }
    QSaveFile file(target);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
      setCsvState(QStringLiteral("✕ 저장 실패 · ") + QFileInfo(target).fileName(), Mark::Bad);
      return;
    }
    const qint64 rows = std::max<qint64>(bytes.count('\n') - 1, 0);
    json sig = {{"file", ss(QFileInfo(target).fileName())},
                {"sha256", ss(sha)},
                {"server_sha256", ss(server_sha)},
                {"rows", rows},
                {"query", ss(exportPath(snapshot))},
                {"downloaded_us", QDateTime::currentMSecsSinceEpoch() * 1000}};
    if (auto cp = parseJson(reply->rawHeader("X-NVR-Audit-Checkpoint")); cp && !cp->is_null()) sig["checkpoint"] = *cp;
    if (deps_.session) sig["by"] = deps_.session->loginInfo().user.username;
    QSaveFile sig_file(target + QStringLiteral(".sig"));
    if (!sig_file.open(QIODevice::WriteOnly) || sig_file.write(toBytes(sig)) < 0 || !sig_file.commit()) {
      setCsvState(QStringLiteral("✕ .sig 저장 실패"), Mark::Bad);
      return;
    }
    setCsvState(QStringLiteral("✓ 내려받음 · %1행 · %2").arg(groupNumber(rows),
                                                          server_sha.isEmpty() ? QStringLiteral(".sig") : QStringLiteral("SHA-256 일치 · .sig")),
                Mark::Ok);
    csv_state_->setToolTip(QDir::toNativeSeparators(target));
    emit notice(QStringLiteral("감사 CSV 내려받음 · %1 · .sig 함께").arg(QFileInfo(target).fileName()));
  });
}

void AuditPage::setCsvState(const QString& text, Mark mark) {
  csv_state_->setText(text);
  csv_state_->setToolTip(QString());
  health::setTone(csv_state_, toneOf(mark));
  csv_state_->setVisible(!text.isEmpty());
}

void AuditPage::setOnline(bool online) {
  if (online_ == online) return;
  online_ = online;
  failover_->setVisible(!online);
  for (QPushButton* b : {verify_btn_, csv_btn_}) {
    b->setEnabled(online && permitted() && !(b == verify_btn_ && verify_.kind == Verify::Kind::Running));
    b->setToolTip(online ? (b == csv_btn_ ? QStringLiteral("지금 조건의 기록을 CSV 로 — 해시 · 체크포인트 파일(.sig) 함께") : QString())
                         : QStringLiteral("서버 전환 중 — 전환되면 다시 누르세요"));
  }
}

// ---------------------------------------------------------------- 그리기

void AuditPage::refreshTabs() {
  for (int i = 0; i < tabs_.size(); ++i) {
    const bool on = static_cast<int>(tab_) == i;
    tabs_[i]->setChecked(on);
    tabs_[i]->setProperty("selected", on);
  }
  tab_title_->setText(tabLabel(tab_));
  delete tab_help_;
  const TabHelp h = tabHelp(tab_);
  tab_help_ = new ui::HelpButton(h.head, h.body, h.detail, tab_help_slot_);
  tab_help_->setProperty("nvrId", QStringLiteral("S20-01-help"));
  tab_help_slot_->layout()->addWidget(tab_help_);
  category_->setEnabled(tab_ == Tab::Log);
  match_->setEnabled(tab_ == Tab::Log);
  match_->setToolTip(tab_ == Tab::Log ? QStringLiteral("사용자 · 분류 · 실패 조건을 모두(AND) 또는 하나라도(OR) 맞는 기록으로 — 기간은 늘 건다")
                                      : QStringLiteral("%1은 분류가 정해져 있어 조건 결합을 쓰지 않습니다").arg(tabLabel(tab_)));
  table_->horizontalHeader()->setSortIndicatorShown(tab_ == Tab::Log && !sort_.isEmpty());
  category_->setToolTip(tab_ == Tab::Log ? QString() : QStringLiteral("%1은 분류가 정해져 있습니다").arg(tabLabel(tab_)));
}

QList<int> AuditPage::visibleRows() const {
  QList<int> out;
  for (int i = 0; i < rows_.size(); ++i)
    if (!fail_ || tab_ == Tab::Log || rows_[i].fail) out << i;  // 감사 로그 탭은 서버가 이미 걸렀다 — 대장 탭만 여기서
  return out;
}

void AuditPage::refreshTable() {
  filling_ = true;
  const QStringList cols = tabColumns(tab_);
  const QList<ColStyle> styles = colStyles(tab_);
  const QList<int> visible = visibleRows();
  auto& theme = ui::ThemeManager::instance();
  model_->clear();
  model_->setColumnCount(cols.size());
  model_->setHorizontalHeaderLabels(cols);
  for (int i : visible) {
    const LedgerRow& r = rows_[i];
    QList<QStandardItem*> items;
    for (int c = 0; c < cols.size(); ++c) {
      auto* it = new QStandardItem(c < r.cells.size() ? r.cells[c] : QString());
      it->setToolTip(it->text());
      const ColStyle st = styles.value(c, ColStyle::Plain);
      if (st == ColStyle::Mono) {
        it->setFont(monoFont(m::kTextSm));
        it->setForeground(theme.color(c == 0 ? u"tx" : u"tx2"));
      } else if (st == ColStyle::Dim) {
        it->setFont(textFont(m::kTextSm + 1));
        it->setForeground(theme.color(u"tx3"));
      } else if (st == ColStyle::Result) {
        it->setFont(textFont(m::kTextSm + 1, QFont::DemiBold));
        const Mark mk = markOf(it->text());
        it->setForeground(theme.color(mk == Mark::Ok ? u"okt" : mk == Mark::Bad ? u"rect" : mk == Mark::Warn ? u"evt" : u"tx"));
        it->setData(static_cast<int>(mk), Qt::UserRole + 1);
      } else {
        it->setFont(textFont(m::kTextSm + 1));
        it->setForeground(theme.color(u"tx"));
      }
      if (c == 0) {
        it->setData(i, Qt::UserRole);
        it->setAccessibleText(r.cells.value(0) + QStringLiteral(" 행 상세 보기"));
      }
      items << it;
    }
    model_->appendRow(items);
  }
  const QList<int> widths = colWidths(tab_);
  for (int c = 0; c < widths.size(); ++c) table_->horizontalHeader()->resizeSection(c, widths[c]);
  filling_ = false;
  syncSelection();
  filling_ = true;
  const bool empty = visible.isEmpty() && !loading_ && loaded_;
  table_stack_->setCurrentWidget(empty ? empty_ : static_cast<QWidget*>(table_));
  // 판 높이 = 머리 + 행(행이 많으면 남는 자리까지 늘고 표가 스크롤한다)
  card_->setMaximumHeight(empty ? empty_->sizeHint().height() + 2
                                 : table_->horizontalHeader()->height() +
                                       table_->verticalHeader()->defaultSectionSize() * std::max<int>(visible.size(), 1) +
                                       table_->frameWidth() * 2 + 4);
  if (!loading_) {
    count_->setText(loaded_ ? QStringLiteral("%1건").arg(visible.size()) + (fail_ ? QStringLiteral(" · 실패 · 반려만") : QString())
                            : QString());
  }
  filling_ = false;
}

void AuditPage::refreshDetail() {
  const bool show = sel_ >= 0 && sel_ < rows_.size() && (!fail_ || tab_ == Tab::Log || rows_[sel_].fail);
  detail_->setVisible(show);
  none_->setVisible(!show);
  while (QLayoutItem* item = detail_grid_->takeAt(0)) {
    delete item->widget();
    delete item;
  }
  if (!show) return;
  const LedgerRow& r = rows_[sel_];
  QWidget* host = detail_grid_->parentWidget();
  for (int i = 0; i < r.detail.size(); ++i) {
    QLabel* k = muted(r.detail[i].first, host, m::kTextSm + 1);
    k->setObjectName(QStringLiteral("S20-03-k-%1").arg(i));
    k->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    auto* v = new QLabel(r.detail[i].second, host);
    v->setObjectName(QStringLiteral("S20-03-v-%1").arg(i));
    v->setFont(textFont(m::kTextSm + 1));
    v->setWordWrap(true);
    v->setTextInteractionFlags(Qt::TextSelectableByMouse);
    v->setMinimumWidth(1);
    v->setToolTip(r.detail_tips.value(i));
    detail_grid_->addWidget(k, i, 0);
    detail_grid_->addWidget(v, i, 1);
    k->show();  // 보이는 부모에 나중에 넣은 자식은 다음 이벤트 때 보인다 — 바로 그리게(grab · 높이 계산)
    v->show();
  }
  chain_seq_->setText(r.seq > 0 ? QStringLiteral("#") + groupNumber(r.seq) : QStringLiteral("—"));
  QString prev;
  for (const AuditRow& a : audit_)
    if (a.seq == r.seq - 1) prev = a.chain;
  chain_prev_->setText(shortHash(prev));
  chain_prev_->setToolTip(prev.isEmpty() ? QStringLiteral("앞 행이 지금 조회 범위 밖입니다") : prev);
  chain_self_->setText(shortHash(r.chain));
  chain_self_->setToolTip(r.chain);
  const auto [text, mk] = chainMark(r.seq, verify_);
  chain_mark_->setText(text);
  health::setTone(chain_mark_, toneOf(mk));
}

void AuditPage::refreshVerify() {
  const auto [text, sub] = verifyTexts(verify_);
  verify_text_->setText(text);
  verify_sub_->setText(sub);
  Tone tone = Tone::Normal;
  switch (verify_.kind) {
    case Verify::Kind::Ok: tone = Tone::Ok; break;
    case Verify::Kind::Broken:
    case Verify::Kind::AnchorBad:
    case Verify::Kind::Failed: tone = Tone::Bad; break;
    case Verify::Kind::None: tone = Tone::Muted; break;
    case Verify::Kind::Running: break;
  }
  health::setTone(verify_text_, tone);
  // 캔버스 role="status" — 바뀐 상태를 화면 읽기 프로그램에 알린다(이름 바뀜 알림)
  const QString spoken = sub.isEmpty() ? text : text + QStringLiteral(" ") + sub;
  if (verify_text_->accessibleName() != spoken) {
    verify_text_->setAccessibleName(spoken);
    verify_text_->setAccessibleDescription(QStringLiteral("체인 검증 상태"));
    QAccessibleEvent ev(verify_text_, QAccessible::NameChanged);
    QAccessible::updateAccessibility(&ev);
  }
  verify_btn_->setEnabled(verify_.kind != Verify::Kind::Running && permitted() && online_);
  refreshDetail();
}

}  // namespace nvr::client::screens::audit
