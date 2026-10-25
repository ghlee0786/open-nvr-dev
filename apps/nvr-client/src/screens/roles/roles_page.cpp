#include "screens/roles/roles_page.h"

#include <algorithm>
#include <utility>

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScrollArea>
#include <QShortcut>
#include <QSpinBox>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "nvrcore/dto.h"
#include "screens/camera_settings/settings_widgets.h"
#include "ui/help_button.h"
#include "ui/kit/buttons.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/format_time.h"
#include "ui/kit/require_permission.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/kit/toolbar.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::roles {

namespace m = ui::metrics;
using camera_settings::chipLabel;
using camera_settings::fieldLabel;
using camera_settings::setChip;
using health::Tone;
using nlohmann::json;

namespace {

const QString kRoles = QStringLiteral("/api/v1/roles");
const QString kUsers = QStringLiteral("/api/v1/users");
const QString kRoleManage = QStringLiteral("role.manage");
const QString kUserManage = QStringLiteral("user.manage");
const QString kAudit = QStringLiteral("audit.view");
constexpr int kLeftWidth = 280;
constexpr int kRightWidth = 320;
constexpr int kCellW = 32, kCellH = 24;
constexpr int kIndent = 16;

QString jstr(const json& j, const char* key) {
  return j.is_object() && j.contains(key) && j.at(key).is_string() ? qs(j.at(key).get<std::string>()) : QString();
}
bool jbool(const json& j, const char* key, bool def) {
  return j.is_object() && j.contains(key) && j.at(key).is_boolean() ? j.at(key).get<bool>() : def;
}
qint64 lockedUntil(const json& u) {
  return u.is_object() && u.contains("locked_until_us") && u.at("locked_until_us").is_number() ? u.at("locked_until_us").get<qint64>() : 0;
}
bool isLocked(const json& u) { return lockedUntil(u) > QDateTime::currentMSecsSinceEpoch() * 1000; }

QString failReason(const net::ApiResult& r) {
  if (r.error.http_status == 0) return QStringLiteral("서버 응답 없음");
  if (r.error.http_status == 403) return QStringLiteral("권한 없음 · role.manage 필요");
  if (r.error.http_status == 409) return QStringLiteral("다른 관리자와 충돌 · 다시 불러온 뒤 저장");
  return r.error.message.isEmpty() ? QStringLiteral("HTTP %1").arg(r.error.http_status) : r.error.message;
}

// 사용자 상태 한 줄과 색조 — 색만으로 가르지 않게 ✕ ! 를 함께 쓴다
std::pair<QString, Tone> userStatus(const json& u) {
  if (isLocked(u))
    return {QStringLiteral("✕ 잠김 · %1 까지").arg(ui::kit::formatTime(lockedUntil(u), ui::kit::TimeFormat::Time)), Tone::Bad};
  if (!jbool(u, "enabled", true)) return {QStringLiteral("비활성"), Tone::Muted};
  if (jbool(u, "must_change_password", false)) return {QStringLiteral("! 다음 로그인 때 비밀번호 변경"), Tone::Warn};
  return {QStringLiteral("활성"), Tone::Muted};
}

QLabel* sectionTitle(const QString& text, QWidget* parent) {
  auto* t = new QLabel(text, parent);
  t->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  return t;
}

// 서버 준비 중 표시(▲ + ? 에 필요한 서버 항목) — 구역 머리줄에 붙인다
QWidget* pendingMark(const QString& name, const QString& body, const QString& detail, QWidget* parent) {
  auto* w = new QWidget(parent);
  w->setObjectName(name);
  w->setProperty("screenState", QStringLiteral("server_pending"));
  auto* row = new QHBoxLayout(w);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(m::kSpaceXs);
  auto* l = new QLabel(QStringLiteral("▲ 서버 준비 중"), w);
  l->setFont(ui::uiFont(m::kTextSm, QFont::Medium));
  health::setTone(l, Tone::Warn);
  row->addWidget(l);
  row->addWidget(new ui::HelpButton(QStringLiteral("서버 준비 중"), body, detail, w));
  return w;
}

// 임시 비밀번호 — 서버 비밀번호 규칙(9자 이상 · 영문 · 숫자 · 특수 문자)을 늘 만족하게 자리마다 종류를 정해 둔다
QString makeTempPassword() {
  static const QString lower = QStringLiteral("abcdefghijkmnpqrstuvwxyz");
  static const QString upper = QStringLiteral("ABCDEFGHJKLMNPQRSTUVWXYZ");
  static const QString digit = QStringLiteral("23456789");
  static const QString special = QStringLiteral("#%+=@");
  auto* rng = QRandomGenerator::system();
  auto pick = [rng](const QString& set) { return set.at(rng->bounded(set.size())); };
  QString out;
  const QString* pattern[] = {&upper, &lower, &digit, &special, &lower, &upper, &digit, &special, &lower, &upper, &digit, &lower};
  for (int i = 0; i < 12; ++i) {
    if (i == 3 || i == 8) out += QLatin1Char('-');
    out += pick(*pattern[i]);
  }
  return out;
}

QString cellState(const Cell& c) {
  if (c.own == Mark::Allow) return QStringLiteral("allow");
  if (c.own == Mark::Deny) return QStringLiteral("deny");
  return c.inherited == Mark::None ? QStringLiteral("none") : QStringLiteral("inherit");
}

QString cellText(const Cell& c) {
  const Mark v = c.own != Mark::None ? c.own : c.inherited;
  return v == Mark::Allow ? QStringLiteral("✓") : v == Mark::Deny ? QStringLiteral("✕") : QStringLiteral("·");
}

}  // namespace

// ---------------------------------------------------------------- 화면

RolesPage::RolesPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S12"));
  ui::kit::setThemedStyle(
      this, camera_settings::settingsStyle() +
                QStringLiteral(" #S12-left, #S12-right { background: {{pn}}; }"
                               " #S12-left { border-right: 1px solid {{ln}}; } #S12-right { border-left: 1px solid {{ln}}; }"
                               " QFrame[section=\"true\"] { border: none; border-bottom: 1px solid {{ln}}; }"
                               " #S12-06-foot { border: none; border-top: 1px solid {{ln}}; }"
                               " QFrame[foot=\"true\"] { background: {{tb}}; border: none; border-top: 1px solid {{ln}}; border-bottom: 1px solid {{ln}}; }"
                               " #S12-01-list, #S12-02-list { background: transparent; border: none; }"
                               " #S12-01-list::item, #S12-02-list::item { border-bottom: 1px solid {{ln}}; }"
                               " #S12-01-list::item:selected, #S12-02-list::item:selected { background: {{sel}}; border-left: 3px solid {{ac}}; }"
                               " #S12-04-box { background: {{pn}}; border: 1px solid {{ln}}; border-radius: %1px; }"
                               " #S12-04-matrix { background: {{pn}}; }"
                               " QLabel[head=\"true\"] { color: {{tx3}}; }"
                               " QLabel[rowKind=\"group\"] { color: {{tx2}}; font-style: italic; }"
                               " QPushButton[cell] { min-width: %2px; max-width: %2px; min-height: %3px; max-height: %3px; padding: 0;"
                               "   border-radius: %4px; font-weight: 600; }"
                               " QPushButton[cell=\"allow\"] { background: {{ac}}; color: {{inv}}; border: 1px solid {{ac}}; }"
                               " QPushButton[cell=\"deny\"] { background: {{rec}}; color: {{inv}}; border: 1px solid {{rec}}; }"
                               " QPushButton[cell=\"inherit\"] { background: transparent; color: {{tx3}}; border: 1px dashed {{ln3}}; }"
                               " QPushButton[cell=\"none\"] { background: transparent; color: {{tx4}}; border: 1px solid {{ln2}}; }"
                               " QPushButton[cell][changed=\"true\"] { border: 2px dashed {{evt}}; }"
                               " QPushButton[cell]:focus { border: 2px solid {{ac}}; }"
                               " QPushButton[cell]:disabled { color: {{tx4}}; }")
                    .arg(m::kRadiusLg)
                    .arg(kCellW)
                    .arg(kCellH)
                    .arg(m::kRadiusSm));
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildToolbar());
  col->addWidget(buildFailBand());
  auto* body = new QWidget;
  auto* split = new QHBoxLayout(body);
  split->setContentsMargins(0, 0, 0, 0);
  split->setSpacing(0);
  split->addWidget(buildLeft(body));
  split->addWidget(buildCenter(body), 1);
  split->addWidget(buildRight(body));
  state_ = new ui::kit::ScreenState(body, this);
  state_->setObjectName(QStringLiteral("S12-state"));
  connect(state_, &ui::kit::ScreenState::retryRequested, this, &RolesPage::reload);
  col->addWidget(state_, 1);

  auto* save_key = new QShortcut(QKeySequence::Save, this);
  save_key->setContext(Qt::WidgetWithChildrenShortcut);
  connect(save_key, &QShortcut::activated, this, [this] { askSave(); });
  auto* undo_key = new QShortcut(QKeySequence::Undo, this);
  undo_key->setContext(Qt::WidgetWithChildrenShortcut);
  connect(undo_key, &QShortcut::activated, this, &RolesPage::revert);
  refreshState();
}

QWidget* RolesPage::buildToolbar() {
  auto* bar = new ui::kit::Toolbar(this);
  bar->setObjectName(QStringLiteral("S12-head"));
  auto* title = new QLabel(QStringLiteral("사용자 · 권한"), bar);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  bar->addWidget(title);
  bar->addWidget(new ui::HelpButton(
      QStringLiteral("사용자 · 권한"), QStringLiteral("계정과 권한 프로파일을 관리합니다. 바꾼 권한은 저장할 때 한꺼번에 적용됩니다."),
      QStringLiteral("필요 권한 user.manage · role.manage. 감사 기록은 감사자만 보며 시스템관리자도 볼 수 없습니다. 권한이 없으면 이 "
                     "화면은 읽기 전용으로 열리고 저장이 숨겨집니다. 저장이 실패하면(서버 전환 중 · 다른 관리자와 충돌) 변경은 화면에 "
                     "남고 다시 저장할 수 있습니다. 저장 Ctrl+S · 되돌리기 Ctrl+Z."),
      bar));
  notice_ = chipLabel(QStringLiteral("S12-notice"), bar);
  notice_->hide();
  bar->addWidget(notice_);
  bar->addStretch();
  status_ = chipLabel(QStringLiteral("S12-status"), bar);
  bar->addWidget(status_);
  revert_ = ui::kit::ghostButton(QStringLiteral("되돌리기"), bar);
  revert_->setObjectName(QStringLiteral("S12-revert"));
  revert_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("되돌리기"), QKeySequence::Undo));
  connect(revert_, &QPushButton::clicked, this, &RolesPage::revert);
  bar->addWidget(revert_);
  save_ = ui::kit::primaryButton(QStringLiteral("저장"), bar);
  save_->setObjectName(QStringLiteral("S12-save"));
  save_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("저장"), QKeySequence::Save));
  connect(save_, &QPushButton::clicked, this, [this] { askSave(); });
  bar->addWidget(save_);
  return bar;
}

QWidget* RolesPage::buildFailBand() {
  fail_band_ = new QFrame(this);
  fail_band_->setObjectName(QStringLiteral("S12-failed"));
  fail_band_->setProperty("strip", QStringLiteral("bad"));
  fail_band_->setAttribute(Qt::WA_StyledBackground);
  auto* row = new QHBoxLayout(fail_band_);
  row->setContentsMargins(m::kSpaceLg + 2, m::kSpaceMd, m::kSpaceLg + 2, m::kSpaceMd);
  row->setSpacing(m::kSpaceMd + 2);
  auto* head = new QLabel(QStringLiteral("✕ 저장 실패"), fail_band_);
  head->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  health::setTone(head, Tone::Bad);
  row->addWidget(head);
  fail_text_ = new QLabel(fail_band_);
  fail_text_->setObjectName(QStringLiteral("S12-failed-text"));
  row->addWidget(fail_text_);
  row->addStretch(1);
  auto* retry = ui::kit::primaryButton(QStringLiteral("다시 저장"), fail_band_);
  retry->setObjectName(QStringLiteral("S12-retry"));
  connect(retry, &QPushButton::clicked, this, [this] { askSave(); });
  row->addWidget(retry);
  auto* discard = ui::kit::ghostButton(QStringLiteral("버리기"), fail_band_);
  discard->setObjectName(QStringLiteral("S12-discard"));
  connect(discard, &QPushButton::clicked, this, &RolesPage::revert);
  row->addWidget(discard);
  fail_band_->hide();
  return fail_band_;
}

QWidget* RolesPage::buildLeft(QWidget* parent) {
  auto* left = new QWidget(parent);
  left->setObjectName(QStringLiteral("S12-left"));
  left->setAttribute(Qt::WA_StyledBackground);
  left->setFixedWidth(kLeftWidth);
  auto* col = new QVBoxLayout(left);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);

  auto headRow = [left](const QString& name, const QString& title) {
    auto* f = new QFrame(left);
    f->setObjectName(name);
    f->setProperty("section", true);
    auto* row = new QHBoxLayout(f);
    row->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
    row->setSpacing(m::kSpaceMd);
    row->addWidget(sectionTitle(title, f));
    return std::pair{f, row};
  };

  auto [users_head, urow] = headRow(QStringLiteral("S12-01"), QStringLiteral("사용자"));
  user_count_ = health::mutedLabel(QString(), users_head);
  user_count_->setObjectName(QStringLiteral("S12-01-count"));
  urow->addWidget(user_count_);
  urow->addWidget(new ui::HelpButton(
      QStringLiteral("사용자"), QStringLiteral("계정 상태를 봅니다. 잠긴 계정은 본인 확인 뒤 풀 수 있습니다."),
      QStringLiteral("비밀번호 5회 실패 = 10분 잠금(관리자가 바로 풀 수 있음). 비밀번호 초기화는 임시 비밀번호를 한 번만 보여 주고 다음 "
                     "로그인 때 바꾸게 합니다. 두 동작 모두 감사 로그에 남습니다. 유일한 시스템관리자가 잠기면 서버 콘솔 도구로 복구합니다."),
      users_head));
  urow->addStretch(1);
  col->addWidget(users_head);

  users_list_ = new QListWidget(left);
  users_list_->setObjectName(QStringLiteral("S12-01-list"));
  users_list_->setAccessibleName(QStringLiteral("사용자 목록"));
  connect(users_list_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* it) {
    if (it && !filling_) selectUser(it->data(Qt::UserRole).toString());
  });
  users_state_ = new ui::kit::ScreenState(users_list_, left);
  users_state_->setObjectName(QStringLiteral("S12-01-state"));
  connect(users_state_, &ui::kit::ScreenState::retryRequested, this, &RolesPage::reload);
  col->addWidget(users_state_, 1);

  auto* foot = new QFrame(left);
  foot->setObjectName(QStringLiteral("S12-01-account"));
  foot->setProperty("foot", true);
  foot->setAttribute(Qt::WA_StyledBackground);
  auto* fcol = new QVBoxLayout(foot);
  fcol->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
  fcol->setSpacing(m::kSpaceMd);
  acct_name_ = new QLabel(foot);
  acct_name_->setObjectName(QStringLiteral("S12-01-name"));
  fcol->addWidget(acct_name_);
  acct_status_ = new QLabel(foot);
  acct_status_->setObjectName(QStringLiteral("S12-01-status"));
  acct_status_->setFont(ui::uiFont(m::kTextSm));
  fcol->addWidget(acct_status_);
  auto* brow = new QHBoxLayout;
  brow->setSpacing(m::kSpaceSm);
  unlock_ = ui::kit::secondaryButton(QStringLiteral("잠금 해제"), foot);
  unlock_->setObjectName(QStringLiteral("S12-01-unlock"));
  connect(unlock_, &QPushButton::clicked, this, [this] { askUnlock(); });
  brow->addWidget(unlock_);
  reset_ = ui::kit::secondaryButton(QStringLiteral("비밀번호 초기화"), foot);
  reset_->setObjectName(QStringLiteral("S12-01-reset"));
  connect(reset_, &QPushButton::clicked, this, [this] { askReset(); });
  brow->addWidget(reset_);
  brow->addStretch(1);
  fcol->addLayout(brow);
  if (deps_.session) {
    ui::kit::requirePermission(unlock_, deps_.session, kUserManage);
    ui::kit::requirePermission(reset_, deps_.session, kUserManage);
  }
  acct_pending_ = pendingMark(
      QStringLiteral("S12-01-pending"), QStringLiteral("이 서버는 계정 잠금 상태를 알려 주지 않아 잠금 해제를 할 수 없습니다."),
      QStringLiteral("필요한 서버 항목: GET /api/v1/users 의 locked_until_us · failed_count(잠금 상태), POST /api/v1/users/{id}/unlock "
                     "(사유 · 감사 기록 · 실패 횟수 초기화). 잠긴 계정은 잠금 시간이 지나면 저절로 풀립니다."),
      foot);
  fcol->addWidget(acct_pending_);
  col->addWidget(foot);

  auto [prof_head, prow] = headRow(QStringLiteral("S12-02"), QStringLiteral("권한 프로파일"));
  prow->addWidget(new ui::HelpButton(
      QStringLiteral("권한 프로파일"),
      QStringLiteral("기본 프로파일과 사용자 정의 프로파일입니다. 사용자는 여러 프로파일을 가질 수 있고 결과는 합쳐집니다."),
      QStringLiteral("감사자 프로파일은 audit.view 만 가지며 이 화면에서 영상 권한을 줄 수 없습니다(관리자와 감사자 직무 분리). 바꾼 것이 "
                     "있으면 저장하거나 되돌린 뒤 다른 프로파일을 고릅니다."),
      prof_head));
  prow->addStretch(1);
  col->addWidget(prof_head);
  profiles_list_ = new QListWidget(left);
  profiles_list_->setObjectName(QStringLiteral("S12-02-list"));
  profiles_list_->setAccessibleName(QStringLiteral("권한 프로파일 목록"));
  profiles_list_->setMaximumHeight(m::kRow * 7);
  connect(profiles_list_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* it) {
    if (it && !filling_) selectRole(it->data(Qt::UserRole).toString());
  });
  col->addWidget(profiles_list_);
  return left;
}

QWidget* RolesPage::buildCenter(QWidget* parent) {
  auto* scroll = new QScrollArea(parent);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  auto* center = new QWidget(scroll);
  auto* col = new QVBoxLayout(center);
  col->setContentsMargins(m::kSpaceXl + 2, m::kSpaceLg + 2, m::kSpaceXl + 2, m::kSpaceLg + 2);
  col->setSpacing(m::kSpaceLg + 2);

  auto* head = new QHBoxLayout;
  head->setSpacing(m::kSpaceMd + 2);
  role_name_ = new QLabel(center);
  role_name_->setObjectName(QStringLiteral("S12-name"));
  role_name_->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  head->addWidget(role_name_);
  role_meta_ = health::mutedLabel(QString(), center);
  role_meta_->setObjectName(QStringLiteral("S12-meta"));
  head->addWidget(role_meta_);
  head->addStretch(1);
  col->addLayout(head);
  auditor_note_ = new QLabel(QStringLiteral("! 감사자 프로파일 — audit.view 만 가지며 전역 권한 · 영상 권한을 줄 수 없습니다(직무 분리)"), center);
  auditor_note_->setObjectName(QStringLiteral("S12-auditor"));
  health::setTone(auditor_note_, Tone::Warn);
  auditor_note_->hide();
  col->addWidget(auditor_note_);

  // 전역 권한
  auto* g = new QVBoxLayout;
  g->setSpacing(m::kSpaceMd);
  auto* ghead = new QHBoxLayout;
  ghead->setSpacing(m::kSpaceSm);
  auto* gt = sectionTitle(QStringLiteral("전역 권한"), center);
  gt->setObjectName(QStringLiteral("S12-03"));
  ghead->addWidget(gt);
  ghead->addWidget(new ui::HelpButton(
      QStringLiteral("전역 권한"), QStringLiteral("카메라와 관계없는 기능 권한입니다."),
      QStringLiteral("audit.view(감사 조회)는 감사자 프로파일 전용이라 여기 없습니다. 관리자가 자기 흔적을 볼 수 없게 하는 직무 분리 "
                     "규칙입니다. 흐린 항목은 서버가 아직 모르는 권한입니다."),
      center));
  ghead->addStretch(1);
  g->addLayout(ghead);
  auto* ggrid = new QGridLayout;
  ggrid->setHorizontalSpacing(m::kSpaceLg + 2);
  ggrid->setVerticalSpacing(m::kSpaceSm);
  QStringList perms;
  for (const std::string& p : nvr::perm::kGlobalAll)
    if (qs(p) != kAudit) perms << qs(p);
  // 열람 요구 처리 권한은 화면 설계에 있다 — 서버 전역 권한 목록에 없는 판(옛 nvrcore)이면 흐린 칸으로 더한다
  const QString request = QStringLiteral("request.manage");
  if (!perms.contains(request)) perms << request;
  for (int i = 0; i < perms.size(); ++i) {
    auto* c = new QCheckBox(perms[i], center);
    c->setObjectName(QStringLiteral("S12-03-%1").arg(perms[i]));
    QFont f = ui::uiFont(m::kTextSm);
    f.setFamilies({QStringLiteral("IBM Plex Mono"), QStringLiteral("Consolas")});
    c->setFont(f);
    const bool known = std::find(nvr::perm::kGlobalAll.begin(), nvr::perm::kGlobalAll.end(), ss(perms[i])) != nvr::perm::kGlobalAll.end();
    c->setProperty("known", known);
    if (!known) c->setToolTip(QStringLiteral("서버 준비 중 — 서버 전역 권한 목록에 %1 이 없습니다").arg(perms[i]));
    connect(c, &QCheckBox::toggled, this, [this, c](bool on) {
      if (filling_) return;
      const QString p = c->text();
      if (on && !draft_.global.contains(p)) draft_.global << p;
      if (!on) draft_.global.removeAll(p);
      draft_.global.sort();
      refreshState();
    });
    globals_ << c;
    ggrid->addWidget(c, i / 3, i % 3);
  }
  g->addLayout(ggrid);
  col->addLayout(g);

  // 카메라 권한 맵
  auto* mhead = new QHBoxLayout;
  mhead->setSpacing(m::kSpaceSm);
  auto* mt = sectionTitle(QStringLiteral("카메라 권한 맵"), center);
  mt->setObjectName(QStringLiteral("S12-04"));
  mhead->addWidget(mt);
  mhead->addWidget(new ui::HelpButton(
      QStringLiteral("카메라 권한 맵"), QStringLiteral("칸을 누를 때마다 없음 → 허용 → 거부로 바뀝니다. 거부는 언제나 허용을 이깁니다."),
      QStringLiteral("흐린 ✓ · ✕ 는 상위 지역이나 그룹에서 물려받은 값입니다. 점선 테두리 = 저장 전 변경. 저장하면 확인 창에서 바뀐 것과 "
                     "영향받는 사용자를 보여 준 뒤 적용합니다. 키보드: Tab 으로 칸 이동, Space 로 바꾸기."),
      center));
  mhead->addStretch(1);
  col->addLayout(mhead);
  // 범례는 제목 아래 줄에 — 가운데 폭이 좁아 제목 줄에 두면 잘린다
  auto* lrow = new QHBoxLayout;
  lrow->setSpacing(m::kSpaceSm);
  const std::pair<const char*, const char*> legend[] = {{"allow", "✓ 허용"}, {"deny", "✕ 거부"}, {"inherit", "✓ 상속"}, {"none", "· 없음"}};
  for (const auto& [state, text] : legend) {
    const QString t = QString::fromUtf8(text);
    // 칸과 같은 모양을 보이려고 단추를 쓰되 누를 수 없게(꺼 두면 :disabled 색이 덮는다)
    auto* chip = new QPushButton(t.left(1), center);
    chip->setProperty("cell", QString::fromLatin1(state));
    chip->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
    chip->setFocusPolicy(Qt::NoFocus);
    chip->setAttribute(Qt::WA_TransparentForMouseEvents);
    lrow->addWidget(chip);
    auto* l = health::mutedLabel(t.mid(2), center);
    l->setFont(ui::uiFont(m::kTextSm));
    l->setMinimumWidth(l->sizeHint().width());
    lrow->addWidget(l);
  }
  lrow->addStretch(1);
  col->addLayout(lrow);
  auto* box = new QFrame(center);
  box->setObjectName(QStringLiteral("S12-04-box"));
  auto* bcol = new QVBoxLayout(box);
  bcol->setContentsMargins(1, 1, 1, 1);
  auto* mscroll = new QScrollArea(box);
  mscroll->setFrameShape(QFrame::NoFrame);
  mscroll->setWidgetResizable(true);
  mscroll->setMinimumHeight(m::kRow * 8);
  matrix_ = new QWidget(mscroll);
  matrix_->setObjectName(QStringLiteral("S12-04-matrix"));
  matrix_->setAttribute(Qt::WA_StyledBackground);
  matrix_grid_ = new QGridLayout(matrix_);
  matrix_grid_->setContentsMargins(m::kSpaceMd, m::kSpaceSm, m::kSpaceMd, m::kSpaceSm);
  matrix_grid_->setHorizontalSpacing(m::kSpaceSm);
  matrix_grid_->setVerticalSpacing(m::kSpaceXs);
  mscroll->setWidget(matrix_);
  bcol->addWidget(mscroll);
  col->addWidget(box, 1);

  // 정책
  auto* phead = new QHBoxLayout;
  phead->setSpacing(m::kSpaceSm);
  auto* pt = sectionTitle(QStringLiteral("정책"), center);
  pt->setObjectName(QStringLiteral("S12-05"));
  phead->addWidget(pt);
  phead->addWidget(new ui::HelpButton(
      QStringLiteral("정책"), QStringLiteral("이 프로파일 사용자에게 걸리는 제한입니다."),
      QStringLiteral("재생 가능 범위 밖 구간은 재생 타임라인에서 회색으로 보입니다. 동시 로그인 1 이면 다른 PC 에 로그인할 때 앞 세션이 "
                     "끝납니다. 잠금 방식: 조작 잠금은 영상 · 알람을 계속 보여 주고 조작만 재인증, 화면 잠금은 로그인 화면으로 덮습니다. "
                     "기본은 화면 잠금이며 관제석마다 관제석 설정에서 덮어쓸 수 있습니다. 어느 쪽이든 녹화는 계속됩니다."),
      center));
  lock_pending_ = pendingMark(
      QStringLiteral("S12-05-pending"), QStringLiteral("잠금 방식 · 유휴 잠금 · 근무 시간은 아직 서버에 저장할 수 없습니다."),
      QStringLiteral("필요한 서버 항목: GET · PUT /api/v1/roles/{id} 의 lock_mode(operation | screen) · idle_lock_minutes(0 = 안 함) · "
                     "work_hours(shift | always), 관제석별 덮어쓰기. 서버가 이 항목을 돌려주기 시작하면 칸이 풀립니다."),
      center);
  phead->addWidget(lock_pending_);
  phead->addStretch(1);
  col->addLayout(phead);
  auto* pgrid = new QGridLayout;
  pgrid->setHorizontalSpacing(m::kSpaceMd);
  pgrid->setVerticalSpacing(m::kSpaceMd);
  auto place = [pgrid, center](int r, int c, const QString& label, QWidget* w) {
    pgrid->addWidget(fieldLabel(label, center), r, c * 2);
    pgrid->addWidget(w, r, c * 2 + 1);
    w->setAccessibleName(label);
  };
  range_ = new QComboBox(center);
  range_->setObjectName(QStringLiteral("S12-05-range"));
  range_->addItem(QStringLiteral("최근 72시간"), 72);
  range_->addItem(QStringLiteral("제한 없음"), 0);
  place(0, 0, QStringLiteral("재생 범위"), range_);
  ptz_ = new QSpinBox(center);
  ptz_->setObjectName(QStringLiteral("S12-05-ptz"));
  ptz_->setRange(1, 100);
  place(0, 1, QStringLiteral("PTZ 우선순위"), ptz_);
  sessions_ = new QSpinBox(center);
  sessions_->setObjectName(QStringLiteral("S12-05-sessions"));
  sessions_->setRange(0, 99);
  sessions_->setSpecialValueText(QStringLiteral("제한 없음"));
  place(1, 0, QStringLiteral("동시 로그인"), sessions_);
  ips_ = new QLineEdit(center);
  ips_->setObjectName(QStringLiteral("S12-05-ip"));
  ips_->setPlaceholderText(QStringLiteral("제한 없음 · 예: 10.0.1.0/24"));
  ips_->setMinimumWidth(160);
  place(1, 1, QStringLiteral("허용 IP"), ips_);
  hours_ = new QComboBox(center);
  hours_->setObjectName(QStringLiteral("S12-05-hours"));
  hours_->addItem(QStringLiteral("교대 근무표 연동"), QStringLiteral("shift"));
  hours_->addItem(QStringLiteral("항상"), QStringLiteral("always"));
  place(2, 0, QStringLiteral("근무 시간"), hours_);
  lock_ = new QComboBox(center);
  lock_->setObjectName(QStringLiteral("S12-05-lock"));
  lock_->addItem(QStringLiteral("조작 잠금 · 관제석"), QStringLiteral("operation"));
  lock_->addItem(QStringLiteral("화면 잠금 · 사무실 PC"), QStringLiteral("screen"));
  place(2, 1, QStringLiteral("잠금 방식"), lock_);
  idle_ = new QComboBox(center);
  idle_->setObjectName(QStringLiteral("S12-05-idle"));
  idle_->addItem(QStringLiteral("30분"), 30);
  idle_->addItem(QStringLiteral("10분"), 10);
  idle_->addItem(QStringLiteral("안 함"), 0);
  place(3, 0, QStringLiteral("유휴 잠금"), idle_);
  pgrid->setColumnStretch(4, 1);  // 가운데 폭이 좁아 두 쌍씩 놓는다
  col->addLayout(pgrid);

  connect(range_, &QComboBox::activated, this, [this] { draft_.playback_limit_hours = range_->currentData().toInt(), refreshState(); });
  connect(ptz_, &QSpinBox::valueChanged, this, [this](int v) {
    if (!filling_) draft_.ptz_priority = v, refreshState();
  });
  connect(sessions_, &QSpinBox::valueChanged, this, [this](int v) {
    if (!filling_) draft_.session_limit = v, refreshState();
  });
  connect(ips_, &QLineEdit::textEdited, this, [this](const QString& t) { draft_.allowed_ips = splitIps(t), refreshState(); });
  connect(hours_, &QComboBox::activated, this, [this] { draft_.lock.work_hours = hours_->currentData().toString(), refreshState(); });
  connect(lock_, &QComboBox::activated, this, [this] { draft_.lock.lock_mode = lock_->currentData().toString(), refreshState(); });
  connect(idle_, &QComboBox::activated, this, [this] { draft_.lock.idle_lock_minutes = idle_->currentData().toInt(), refreshState(); });

  scroll->setWidget(center);
  return scroll;
}

QWidget* RolesPage::buildRight(QWidget* parent) {
  auto* right = new QWidget(parent);
  right->setObjectName(QStringLiteral("S12-right"));
  right->setAttribute(Qt::WA_StyledBackground);
  right->setFixedWidth(kRightWidth);
  auto* col = new QVBoxLayout(right);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  auto* head = new QFrame(right);
  head->setObjectName(QStringLiteral("S12-06"));
  head->setProperty("section", true);
  auto* hrow = new QHBoxLayout(head);
  hrow->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
  hrow->addWidget(sectionTitle(QStringLiteral("실효 권한"), head));
  hrow->addStretch(1);
  hrow->addWidget(new ui::HelpButton(
      QStringLiteral("실효 권한 미리보기"),
      QStringLiteral("사용자 × 카메라의 최종 결과와 그 결과를 정한 규칙입니다. 저장 전 변경도 반영해 보여 줍니다."),
      QStringLiteral("서버도 같은 계산으로 모든 API · 영상 요청을 검사합니다. 여러 프로파일이 겹치면 허용은 합치고, 어느 한 곳의 거부가 "
                     "이깁니다."),
      head));
  col->addWidget(head);

  auto* box = new QWidget(right);
  auto* bcol = new QVBoxLayout(box);
  bcol->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  bcol->setSpacing(m::kSpaceMd + 2);
  bcol->addWidget(fieldLabel(QStringLiteral("사용자"), box));
  pv_user_ = new QComboBox(box);
  pv_user_->setObjectName(QStringLiteral("S12-06-user"));
  pv_user_->setAccessibleName(QStringLiteral("미리 볼 사용자"));
  connect(pv_user_, &QComboBox::activated, this, &RolesPage::refreshPreview);
  bcol->addWidget(pv_user_);
  bcol->addWidget(fieldLabel(QStringLiteral("카메라"), box));
  pv_camera_ = new QComboBox(box);
  pv_camera_->setObjectName(QStringLiteral("S12-06-camera"));
  pv_camera_->setAccessibleName(QStringLiteral("미리 볼 카메라"));
  connect(pv_camera_, &QComboBox::activated, this, &RolesPage::refreshPreview);
  bcol->addWidget(pv_camera_);
  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(m::kSpaceMd);
  grid->setVerticalSpacing(m::kSpaceSm);
  for (int bit = 0; bit < kPermCount; ++bit) {
    grid->addWidget(new QLabel(permName(bit), box), bit, 0);
    auto* mark = new QLabel(box);
    mark->setObjectName(QStringLiteral("S12-06-mark-%1").arg(bit));
    mark->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
    grid->addWidget(mark, bit, 1);
    auto* src = health::mutedLabel(QString(), box);
    src->setObjectName(QStringLiteral("S12-06-src-%1").arg(bit));
    src->setFont(ui::uiFont(m::kTextSm));
    src->setWordWrap(true);
    grid->addWidget(src, bit, 2);
    pv_marks_ << mark;
    pv_srcs_ << src;
  }
  grid->setColumnStretch(2, 1);
  bcol->addLayout(grid);
  col->addWidget(box);
  col->addStretch(1);

  auto* foot = new QFrame(right);
  foot->setObjectName(QStringLiteral("S12-06-foot"));
  auto* fcol = new QVBoxLayout(foot);
  fcol->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  fcol->setSpacing(m::kSpaceSm);
  fcol->addWidget(sectionTitle(QStringLiteral("저장하면"), foot));
  impact_ = new QLabel(foot);
  impact_->setObjectName(QStringLiteral("S12-06-impact"));
  fcol->addWidget(impact_);
  cut_ = new QLabel(foot);
  cut_->setObjectName(QStringLiteral("S12-06-cut"));
  cut_->setWordWrap(true);
  cut_->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  fcol->addWidget(cut_);
  col->addWidget(foot);
  return right;
}

// ---------------------------------------------------------------- 불러오기

void RolesPage::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  if (!loaded_) reload();
}

void RolesPage::reload() {
  if (!deps_.rest || saving_) return;
  loaded_ = true;
  const int gen = ++generation_;
  state_->showLoading();
  users_state_->showLoading();
  outstanding_ = 5;
  QPointer<RolesPage> self(this);
  auto done = [self, gen] {
    if (self && gen == self->generation_ && --self->outstanding_ == 0) self->applyLoaded();
  };
  deps_.rest->get(kRoles, [self, gen, done](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    const auto probe = ui::kit::classifyProbe(r);
    if (ui::kit::applyProbe(self->state_, probe, r, {QStringLiteral("GET /api/v1/roles"), QStringLiteral("PUT /api/v1/roles/{id}")}, kRoleManage))
      self->roles_ = r.body.is_array() ? r.body : json::array();
    else
      self->roles_ = json();  // 이 응답으로 화면 상태가 이미 정해졌다
    done();
  });
  deps_.rest->get(kUsers, [self, gen, done](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    const auto probe = ui::kit::classifyProbe(r);
    if (ui::kit::applyProbe(self->users_state_, probe, r, {QStringLiteral("GET /api/v1/users")}, kUserManage))
      self->users_ = r.body.is_array() ? r.body : json::array();
    else
      self->users_ = json::array();
    done();
  });
  // 권한 맵의 행 — 못 받으면 그 부분만 빠진다(전체 카메라 행은 늘 있다)
  const std::pair<const char*, json RolesPage::*> parts[] = {
      {"/api/v1/regions", &RolesPage::regions_}, {"/api/v1/groups", &RolesPage::groups_}, {"/api/v1/cameras", &RolesPage::cameras_}};
  for (const auto& [path, member] : parts) {
    deps_.rest->get(QString::fromLatin1(path), [self, gen, done, member](net::ApiResult r) {
      if (!self || gen != self->generation_) return;
      (*self).*member = r.ok && r.body.is_array() ? r.body : json::array();
      done();
    });
  }
}

void RolesPage::applyLoaded() {
  rows_ = buildRows(regions_, groups_, cameras_);
  fillUsers();
  buildMatrix();
  if (!roles_.is_array()) return refreshState();
  fillProfiles();
  if (roles_.empty()) {
    state_->showEmpty(QStringLiteral("권한 프로파일이 없습니다"), QStringLiteral("서버의 기본 프로파일이 만들어지지 않았습니다"));
    return refreshState();
  }
  state_->showReady();
  QString want = draft_.id;
  if (roleJson(want).is_null()) {
    // 처음 열 때 = 고칠 일이 가장 많은 사용자 정의 프로파일, 없으면 감사자(고칠 수 없음)가 아닌 첫 프로파일
    want = jstr(roles_.front(), "id");
    for (bool custom : {true, false}) {
      const auto it = std::find_if(roles_.begin(), roles_.end(), [custom](const json& r) {
        const RoleDraft d = roleFromJson(r);
        return !d.isAuditor() && (!custom || !d.builtin);
      });
      if (it != roles_.end()) {
        want = jstr(*it, "id");
        break;
      }
    }
  }
  base_ = draft_ = RoleDraft();
  selectRole(want);
}

void RolesPage::fillUsers() {
  filling_ = true;
  users_list_->clear();
  pv_user_->clear();
  for (const json& u : users_) {
    const QString id = jstr(u, "id");
    QStringList names;
    for (const json& r : u.is_object() && u.contains("roles") && u.at("roles").is_array() ? u.at("roles") : json::array())
      if (r.is_string()) names << roleName(qs(r.get<std::string>()));
    const auto [st, tone] = userStatus(u);
    auto* it = new QListWidgetItem(users_list_);
    it->setData(Qt::UserRole, id);
    auto* w = new QWidget;
    auto* col = new QVBoxLayout(w);
    col->setContentsMargins(m::kSpaceLg, m::kSpaceSm, m::kSpaceLg, m::kSpaceSm);
    col->setSpacing(1);
    auto* name = new QLabel(QStringLiteral("<b>%1</b>  <span style=\"font-size:11px\">%2</span>")
                                .arg(jstr(u, "display_name").toHtmlEscaped(), jstr(u, "username").toHtmlEscaped()),
                            w);
    col->addWidget(name);
    auto* roles = health::mutedLabel(names.isEmpty() ? QStringLiteral("프로파일 없음") : names.join(QStringLiteral(" + ")), w);
    roles->setFont(ui::uiFont(m::kTextSm));
    col->addWidget(roles);
    auto* status = new QLabel(st, w);
    status->setObjectName(QStringLiteral("S12-01-status-%1").arg(id));
    status->setFont(ui::uiFont(m::kTextSm));
    health::setTone(status, tone);
    col->addWidget(status);
    w->setAttribute(Qt::WA_TransparentForMouseEvents);
    it->setSizeHint(w->sizeHint());
    users_list_->setItemWidget(it, w);
    pv_user_->addItem(QStringLiteral("%1 (%2)").arg(jstr(u, "display_name"), jstr(u, "username")), id);
  }
  user_count_->setText(QString::number(users_.size()));
  filling_ = false;
  if (users_state_->state() == ui::kit::ScreenState::State::Loading) {
    if (users_.empty()) users_state_->showEmpty(QStringLiteral("사용자가 없습니다"));
    else users_state_->showReady();
  }
  if (userJson(user_).is_null()) user_ = users_.empty() ? QString() : jstr(users_.front(), "id");
  selectUser(user_);
}

void RolesPage::fillProfiles() {
  filling_ = true;
  profiles_list_->clear();
  for (const json& r : roles_) {
    const RoleDraft d = roleFromJson(r);
    QString meta = d.builtin ? QStringLiteral("기본") : QStringLiteral("사용자 정의");
    if (d.isAuditor()) meta += QStringLiteral(" · audit.view");
    meta += QStringLiteral(" · %1명").arg(usersWithRole(d.id));
    auto* it = new QListWidgetItem(QStringLiteral("%1   %2").arg(d.name, meta), profiles_list_);
    it->setData(Qt::UserRole, d.id);
    it->setSizeHint(QSize(0, m::kRow));
    if (d.id == draft_.id) profiles_list_->setCurrentItem(it);
  }
  filling_ = false;
}

void RolesPage::buildMatrix() {
  while (QLayoutItem* item = matrix_grid_->takeAt(0)) {
    delete item->widget();
    delete item;
  }
  cells_.clear();
  auto* scope = new QLabel(QStringLiteral("범위"), matrix_);
  scope->setProperty("head", true);
  scope->setMinimumWidth(200);
  matrix_grid_->addWidget(scope, 0, 0);
  for (int bit = 0; bit < kPermCount; ++bit) {
    auto* h = new QLabel(permName(bit), matrix_);
    h->setProperty("head", true);
    h->setAlignment(Qt::AlignCenter);
    matrix_grid_->addWidget(h, 0, bit + 1, Qt::AlignCenter);
  }
  for (int r = 0; r < rows_.size(); ++r) {
    const MatrixRow& row = rows_[r];
    auto* label = new QLabel(row.label, matrix_);
    label->setObjectName(QStringLiteral("S12-04-row-%1").arg(r));
    label->setIndent(row.depth * kIndent);
    label->setProperty("rowKind", row.scope);
    if (row.scope == QLatin1String("all") || row.scope == QLatin1String("region")) label->setFont(ui::uiFont(m::kTextBody, QFont::Medium));
    matrix_grid_->addWidget(label, r + 1, 0);
    QList<QPushButton*> line;
    for (int bit = 0; bit < kPermCount; ++bit) {
      auto* b = new QPushButton(matrix_);
      b->setObjectName(QStringLiteral("S12-04-cell-%1-%2").arg(r).arg(bit));
      b->setProperty("cell", QStringLiteral("none"));
      b->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
      connect(b, &QPushButton::clicked, this, [this, r, bit] { cycle(r, bit); });
      matrix_grid_->addWidget(b, r + 1, bit + 1, Qt::AlignCenter);
      line << b;
    }
    cells_ << line;
  }
  matrix_grid_->setRowStretch(rows_.size() + 1, 1);
  matrix_grid_->setColumnStretch(kPermCount + 1, 1);

  const QString keep = pv_camera_->currentData().toString();
  pv_camera_->clear();
  for (int r = 0; r < rows_.size(); ++r)
    if (rows_[r].scope == QLatin1String("camera")) pv_camera_->addItem(rows_[r].label, r);
  for (int i = 0; i < pv_camera_->count(); ++i)
    if (rows_[pv_camera_->itemData(i).toInt()].target == keep) pv_camera_->setCurrentIndex(i);
}

// ---------------------------------------------------------------- 고르기

void RolesPage::selectRole(const QString& id) {
  const json j = roleJson(id);
  if (j.is_null() || (id != draft_.id && (dirtyCount() > 0 || saving_))) {
    fillProfiles();  // 목록 선택을 지금 프로파일로 되돌린다
    return;
  }
  base_ = draft_ = roleFromJson(j);
  fail_reason_.clear();
  fillProfiles();
  fillRole();
  refreshState();
}

void RolesPage::selectUser(const QString& id) {
  user_ = id;
  {
    const QSignalBlocker block(users_list_);
    for (int i = 0; i < users_list_->count(); ++i)
      if (users_list_->item(i)->data(Qt::UserRole).toString() == id) users_list_->setCurrentRow(i);
  }
  if (pv_user_->findData(id) >= 0) pv_user_->setCurrentIndex(pv_user_->findData(id));
  refreshAccount();
  refreshPreview();
}

void RolesPage::fillRole() {
  filling_ = true;
  role_name_->setText(draft_.name);
  role_meta_->setText(QStringLiteral("%1 · 사용자 %2")
                          .arg(draft_.builtin ? QStringLiteral("기본 프로파일") : QStringLiteral("사용자 정의"))
                          .arg(usersWithRole(draft_.id)));
  for (QCheckBox* c : globals_) c->setChecked(draft_.global.contains(c->text()));
  if (range_->findData(draft_.playback_limit_hours) < 0)
    range_->addItem(QStringLiteral("최근 %1시간").arg(draft_.playback_limit_hours), draft_.playback_limit_hours);
  range_->setCurrentIndex(range_->findData(draft_.playback_limit_hours));
  ptz_->setValue(draft_.ptz_priority);
  sessions_->setValue(draft_.session_limit);
  ips_->setText(draft_.allowed_ips.join(QStringLiteral(", ")));
  hours_->setCurrentIndex(std::max(0, hours_->findData(draft_.lock.work_hours)));
  lock_->setCurrentIndex(std::max(0, lock_->findData(draft_.lock.lock_mode)));
  if (idle_->findData(draft_.lock.idle_lock_minutes) < 0)
    idle_->addItem(QStringLiteral("%1분").arg(draft_.lock.idle_lock_minutes), draft_.lock.idle_lock_minutes);
  idle_->setCurrentIndex(idle_->findData(draft_.lock.idle_lock_minutes));
  filling_ = false;
  // 미리보기 사용자 = 지금 사용자가 이 프로파일을 갖고 있지 않으면 갖고 있는 첫 사용자
  const json u = userJson(user_);
  const bool has = u.is_object() && u.contains("roles") && u.at("roles").is_array() &&
                   std::any_of(u.at("roles").begin(), u.at("roles").end(), [&](const json& r) { return r == ss(draft_.id); });
  if (!has)
    for (const json& x : users_)
      if (x.contains("roles") && x.at("roles").is_array() &&
          std::any_of(x.at("roles").begin(), x.at("roles").end(), [&](const json& r) { return r == ss(draft_.id); })) {
        selectUser(jstr(x, "id"));
        break;
      }
}

// ---------------------------------------------------------------- 상태

QList<Change> RolesPage::changes() const { return diff(base_, draft_, rows_); }

bool RolesPage::readOnly() const { return deps_.session && !deps_.session->hasGlobalPermission(kRoleManage); }

bool RolesPage::lockPolicyPending() const { return !hasLockPolicy(roleJson(draft_.id)); }

bool RolesPage::lockStatePending() const {
  if (unlock_missing_) return true;
  return std::none_of(users_.begin(), users_.end(), [](const json& u) { return u.is_object() && u.contains("locked_until_us"); });
}

void RolesPage::cycle(int row, int bit) {
  if (row < 0 || row >= rows_.size() || bit < 0 || bit >= kPermCount || readOnly() || saving_ || draft_.id.isEmpty() ||
      base_.isAuditor())
    return;
  cycleCell(draft_, rows_[row], bit);
  refreshState();
}

void RolesPage::refreshMatrix() {
  const bool editable = !draft_.id.isEmpty() && !readOnly() && !saving_ && !base_.isAuditor();
  for (int r = 0; r < cells_.size() && r < rows_.size(); ++r) {
    for (int bit = 0; bit < kPermCount; ++bit) {
      QPushButton* b = cells_[r][bit];
      const Cell c = cellOf(draft_, rows_, r, bit);
      const Cell was = cellOf(base_, rows_, r, bit);
      const bool changed = c.own != was.own;
      b->setText(cellText(c));
      b->setProperty("cell", cellState(c));
      b->setProperty("changed", changed);
      const QString what = c.own != Mark::None ? markName(c.own)
                           : c.inherited != Mark::None ? QStringLiteral("상속 %1").arg(markName(c.inherited))
                                                       : QStringLiteral("없음");
      const QString aria = QStringLiteral("%1 %2 · %3%4").arg(rows_[r].label, permName(bit), what,
                                                              changed ? QStringLiteral(" · 저장 전 변경") : QString());
      b->setAccessibleName(aria);
      b->setToolTip(aria);
      b->setEnabled(editable);
      ui::kit::repolish(b);
    }
  }
}

QList<RoleDraft> RolesPage::profilesOf(const QString& user) const {
  QList<RoleDraft> out;
  const json u = userJson(user);
  if (!u.is_object() || !u.contains("roles") || !u.at("roles").is_array()) return out;
  for (const json& r : u.at("roles")) {
    if (!r.is_string()) continue;
    const QString id = qs(r.get<std::string>());
    if (id == draft_.id) out << draft_;
    else if (const json j = roleJson(id); !j.is_null()) out << roleFromJson(j);
  }
  return out;
}

void RolesPage::refreshPreview() {
  const QString user = pv_user_->currentData().toString();
  const int row = pv_camera_->currentData().isValid() ? pv_camera_->currentData().toInt() : -1;
  QList<RoleDraft> now = profilesOf(user);
  QList<RoleDraft> before = now;
  for (RoleDraft& d : before)
    if (d.id == draft_.id) d = base_;
  for (int bit = 0; bit < kPermCount; ++bit) {
    if (row < 0 || user.isEmpty()) {
      pv_marks_[bit]->setText(QStringLiteral("—"));
      health::setTone(pv_marks_[bit], Tone::Muted);
      pv_srcs_[bit]->setText(row < 0 ? QStringLiteral("카메라 없음") : QStringLiteral("사용자 없음"));
      continue;
    }
    const Effective e = effective(now, rows_, row, bit);
    const Effective was = effective(before, rows_, row, bit);
    pv_marks_[bit]->setText(e.mark == Mark::Allow ? QStringLiteral("✓ 허용") : e.mark == Mark::Deny ? QStringLiteral("✕ 거부") : QStringLiteral("· 없음"));
    health::setTone(pv_marks_[bit], e.mark == Mark::Allow ? Tone::Ok : e.mark == Mark::Deny ? Tone::Bad : Tone::Muted);
    QString src;
    if (e.source < 0) {
      src = now.isEmpty() ? QStringLiteral("프로파일 없음") : QStringLiteral("허용 규칙 없음");
    } else {
      src = rows_[e.source].label + (e.source == row ? QString() : QStringLiteral(" 상속"));
      if (e.mark == Mark::Deny) src += QStringLiteral(" · 거부 우선");
      if (now.size() > 1) src += QStringLiteral(" · %1").arg(now[e.profile].name);
    }
    if (was.mark != e.mark) src += QStringLiteral(" · 변경됨");
    pv_srcs_[bit]->setText(src);
  }
}

void RolesPage::refreshAccount() {
  const json u = userJson(user_);
  const bool have = u.is_object();
  const bool can = !deps_.session || deps_.session->hasGlobalPermission(kUserManage);
  acct_name_->setText(have ? QStringLiteral("<b>%1</b>  %2").arg(jstr(u, "display_name").toHtmlEscaped(), jstr(u, "username").toHtmlEscaped())
                           : QString());
  const auto [st, tone] = have ? userStatus(u) : std::pair{QString(), Tone::Muted};
  acct_status_->setText(st);
  health::setTone(acct_status_, tone);
  const bool pending = lockStatePending();
  acct_pending_->setVisible(have && pending);
  unlock_->setVisible(have && !pending && isLocked(u));
  unlock_->setEnabled(can);
  reset_->setVisible(have);
  reset_->setEnabled(can);
}

void RolesPage::refreshState() {
  const bool have = !draft_.id.isEmpty();
  const QList<Change> list = have ? changes() : QList<Change>();
  const int dirty = list.size();
  const bool ro = readOnly();
  const bool auditor = base_.isAuditor();
  QString state;
  if (!have) {
    status_->hide();
  } else {
    status_->show();
    if (ro) setChip(status_, QStringLiteral("읽기 전용 · role.manage 필요"), Tone::Muted), state = QStringLiteral("readonly");
    else if (saving_) setChip(status_, QStringLiteral("저장 중…"), Tone::Normal), state = QStringLiteral("saving");
    else if (!fail_reason_.isEmpty()) setChip(status_, QStringLiteral("✕ 저장 실패"), Tone::Bad), state = QStringLiteral("failed");
    else if (dirty > 0) setChip(status_, QStringLiteral("저장 안 됨 · %1건").arg(dirty), Tone::Warn), state = QStringLiteral("dirty");
    else setChip(status_, QStringLiteral("✓ 저장됨"), Tone::Ok), state = QStringLiteral("saved");
  }
  status_->setProperty("saveState", state);
  if (dirty > 0) notice_->hide();
  fail_band_->setVisible(!fail_reason_.isEmpty());
  fail_text_->setText(QStringLiteral("%1 · 변경 %2건 유지").arg(fail_reason_).arg(dirty));
  // 권한이 없으면 저장 · 되돌리기를 숨긴다(읽기 전용으로 연다)
  save_->setVisible(!ro);
  revert_->setVisible(!ro);
  save_->setEnabled(have && dirty > 0 && !saving_);
  revert_->setEnabled(have && dirty > 0 && !saving_);
  profiles_list_->setEnabled(dirty == 0 && !saving_);

  const bool edit = have && !ro && !saving_;
  for (QCheckBox* c : globals_) c->setEnabled(edit && !auditor && c->property("known").toBool());
  const bool pending = have && lockPolicyPending();
  for (QWidget* w : {static_cast<QWidget*>(range_), static_cast<QWidget*>(ptz_), static_cast<QWidget*>(sessions_), static_cast<QWidget*>(ips_)})
    w->setEnabled(edit);
  for (QWidget* w : {hours_, lock_, idle_}) w->setEnabled(edit && !pending);
  lock_pending_->setVisible(pending);
  auditor_note_->setVisible(have && auditor);

  const int affected = have ? usersWithRole(draft_.id) : 0;
  impact_->setText(QStringLiteral("영향 사용자 %1").arg(affected));
  const bool cutting = reduces(list);
  cut_->setText(dirty == 0 ? QStringLiteral("변경 없음")
                : cutting  ? QStringLiteral("권한 축소 포함 · 사유와 프로파일 이름 확인 뒤 적용")
                           : QStringLiteral("권한 축소 없음"));
  health::setTone(cut_, cutting ? Tone::Bad : Tone::Muted);
  refreshMatrix();
  refreshPreview();
}

void RolesPage::revert() {
  if (saving_ || draft_.id.isEmpty()) return;
  draft_ = base_;
  fail_reason_.clear();
  fillRole();
  refreshState();
}

// ---------------------------------------------------------------- 저장

QDialog* RolesPage::askSave() {
  const QList<Change> list = changes();
  if (draft_.id.isEmpty() || list.isEmpty() || readOnly() || saving_) return nullptr;
  const int affected = usersWithRole(draft_.id);
  QStringList lines;
  for (const Change& c : list) lines << QStringLiteral("%1%2 : %3 → %4").arg(c.reduces ? QStringLiteral("✕ ") : QStringLiteral("· "), c.where, c.from, c.to);
  QPointer<RolesPage> self(this);
  if (reduces(list)) {
    // 권한 축소 — 되돌리기 전까지 그 사용자들은 바로 영상 · 기능을 잃는다
    auto* dlg = new ui::kit::DangerConfirm(
        QStringLiteral("권한 축소 적용 · %1").arg(draft_.name),
        QStringLiteral("✕ 권한이 줄어듭니다 — 변경 %1건 · 영향 사용자 %2. 적용하면 이 프로파일 사용자의 해당 영상 · 기능 요청이 바로 "
                       "거부되고 감사 로그에 남습니다.\n%3")
            .arg(list.size())
            .arg(affected)
            .arg(lines.join(QLatin1Char('\n'))),
        draft_.name, QStringLiteral("적용"), this);
    dlg->setObjectName(QStringLiteral("S12-07-danger"));
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    connect(dlg, &QDialog::accepted, this, [self, dlg] {
      if (self) self->save(dlg->reason());
    });
    dlg->open();
    return dlg;
  }
  auto* dlg = new QDialog(this);
  dlg->setObjectName(QStringLiteral("S12-07"));
  dlg->setWindowTitle(QStringLiteral("권한 변경 적용 · %1").arg(draft_.name));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  auto* col = new QVBoxLayout(dlg);
  col->setContentsMargins(m::kSpaceLg + 2, m::kSpaceLg + 2, m::kSpaceLg + 2, m::kSpaceLg);
  col->setSpacing(m::kSpaceMd);
  auto* head = new QHBoxLayout;
  head->addWidget(sectionTitle(QStringLiteral("권한 변경 적용 · %1").arg(draft_.name), dlg));
  head->addStretch(1);
  head->addWidget(new ui::HelpButton(QStringLiteral("저장 확인"), QStringLiteral("저장하기 전에 무엇이 바뀌고 누가 영향을 받는지 보여 줍니다."),
                                     QStringLiteral("변경마다 어디 · 이전 → 이후와 영향 사용자 수를 봅니다. 적용하면 감사 로그에 남습니다."), dlg));
  col->addLayout(head);
  col->addWidget(health::mutedLabel(QStringLiteral("변경 %1건").arg(list.size()), dlg));
  auto* body = new QLabel(lines.join(QLatin1Char('\n')), dlg);
  body->setObjectName(QStringLiteral("S12-07-diff"));
  col->addWidget(body);
  col->addWidget(health::mutedLabel(QStringLiteral("영향 사용자 %1 · 권한 축소 없음 · 감사 로그에 기록").arg(affected), dlg));
  auto* buttons = new QHBoxLayout;
  buttons->addStretch(1);
  auto* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), dlg);
  cancel->setObjectName(QStringLiteral("S12-07-cancel"));
  connect(cancel, &QPushButton::clicked, dlg, &QDialog::reject);
  buttons->addWidget(cancel);
  auto* apply = ui::kit::primaryButton(QStringLiteral("적용"), dlg);
  apply->setObjectName(QStringLiteral("S12-07-apply"));
  connect(apply, &QPushButton::clicked, dlg, &QDialog::accept);
  buttons->addWidget(apply);
  col->addLayout(buttons);
  connect(dlg, &QDialog::accepted, this, [self] {
    if (self) self->save({});
  });
  dlg->open();
  return dlg;
}

void RolesPage::save(const QString& reason) {
  if (!deps_.rest || saving_ || readOnly() || dirtyCount() == 0) return;
  json body = roleToJson(draft_, !lockPolicyPending());
  if (!reason.isEmpty()) body["reason"] = ss(reason);
  saving_ = true;
  fail_reason_.clear();
  refreshState();
  const int gen = generation_;
  const QString id = draft_.id;
  const int count = dirtyCount();
  QPointer<RolesPage> self(this);
  deps_.rest->put(kRoles + QLatin1Char('/') + id, body, [self, gen, id, count](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    self->saving_ = false;
    if (!r.ok || !r.body.is_object()) {
      self->fail_reason_ = failReason(r);
      return self->refreshState();
    }
    for (json& x : self->roles_)
      if (jstr(x, "id") == id) x = r.body;
    self->base_ = self->draft_ = roleFromJson(r.body);
    self->fillProfiles();
    self->fillUsers();
    self->fillRole();
    const QString text = QStringLiteral("적용됨 · 변경 %1건 · 감사 기록").arg(count);
    setChip(self->notice_, QStringLiteral("✓ %1").arg(text), Tone::Ok);
    self->notice_->show();
    self->refreshState();
    emit self->notice(text);
  });
}

// ---------------------------------------------------------------- 계정 동작

QDialog* RolesPage::askUnlock() {
  const json u = userJson(user_);
  if (!u.is_object() || lockStatePending() || !isLocked(u)) return nullptr;
  return accountDialog(true);
}

QDialog* RolesPage::askReset() {
  if (!userJson(user_).is_object()) return nullptr;
  return accountDialog(false);
}

QDialog* RolesPage::accountDialog(bool unlock) {
  const json u = userJson(user_);
  const QString who = QStringLiteral("%1 (%2)").arg(jstr(u, "display_name"), jstr(u, "username"));
  auto* dlg = new QDialog(this);
  dlg->setObjectName(QStringLiteral("S12-01-dialog"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  const QString title = unlock ? QStringLiteral("잠금 해제 · %1").arg(who) : QStringLiteral("비밀번호 초기화 · %1").arg(who);
  dlg->setWindowTitle(title);
  auto* col = new QVBoxLayout(dlg);
  col->setContentsMargins(m::kSpaceLg + 2, m::kSpaceLg + 2, m::kSpaceLg + 2, m::kSpaceLg);
  col->setSpacing(m::kSpaceMd);
  col->addWidget(sectionTitle(title, dlg));
  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(m::kSpaceMd + 2);
  QList<std::pair<QString, QString>> lines;
  if (unlock)
    lines = {{QStringLiteral("잠긴 이유"), QStringLiteral("비밀번호 연속 실패")},
             {QStringLiteral("풀리는 시각"), ui::kit::formatTime(lockedUntil(u))},
             {QStringLiteral("기록"), QStringLiteral("감사 로그에 남음")}};
  else
    lines = {{QStringLiteral("결과"), QStringLiteral("임시 비밀번호를 한 번만 보여 줌")},
             {QStringLiteral("다음 로그인"), QStringLiteral("새 비밀번호로 변경 필수")},
             {QStringLiteral("기록"), QStringLiteral("감사 로그에 남음")}};
  for (int i = 0; i < lines.size(); ++i) {
    grid->addWidget(health::mutedLabel(lines[i].first, dlg), i, 0);
    grid->addWidget(new QLabel(lines[i].second, dlg), i, 1);
  }
  grid->setColumnStretch(1, 1);
  col->addLayout(grid);
  auto* reason = new QLineEdit(dlg);
  reason->setObjectName(QStringLiteral("S12-01-reason"));
  reason->setPlaceholderText(QStringLiteral("사유(필수)"));
  reason->setAccessibleName(QStringLiteral("사유"));
  col->addWidget(reason);
  auto* ack = new QCheckBox(QStringLiteral("본인 확인을 마쳤습니다(전화 · 대면)"), dlg);
  ack->setObjectName(QStringLiteral("S12-01-ack"));
  col->addWidget(ack);
  auto* buttons = new QHBoxLayout;
  buttons->addStretch(1);
  auto* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), dlg);
  cancel->setObjectName(QStringLiteral("S12-01-cancel"));
  cancel->setDefault(true);
  connect(cancel, &QPushButton::clicked, dlg, &QDialog::reject);
  buttons->addWidget(cancel);
  auto* go = ui::kit::primaryButton(unlock ? QStringLiteral("잠금 해제") : QStringLiteral("초기화"), dlg);
  go->setObjectName(QStringLiteral("S12-01-go"));
  go->setEnabled(false);
  auto refresh = [go, ack, reason] { go->setEnabled(ack->isChecked() && !reason->text().trimmed().isEmpty()); };
  connect(ack, &QCheckBox::toggled, dlg, refresh);
  connect(reason, &QLineEdit::textChanged, dlg, refresh);
  buttons->addWidget(go);
  col->addLayout(buttons);

  QPointer<RolesPage> self(this);
  const QString id = user_;
  const QString username = jstr(u, "username");
  connect(go, &QPushButton::clicked, dlg, [self, dlg, unlock, id, username, reason] {
    if (!self || !self->deps_.rest) return;
    const QString why = reason->text().trimmed();
    dlg->accept();
    if (unlock) {
      self->deps_.rest->post(kUsers + QStringLiteral("/%1/unlock").arg(id), {{"reason", ss(why)}}, [self, username](net::ApiResult r) {
        if (!self) return;
        if (ui::kit::classifyProbe(r) == ui::kit::Probe::ServerPending) {
          self->unlock_missing_ = true;
          self->refreshAccount();
          return emit self->notice(QStringLiteral("잠금 해제는 서버 준비 중입니다"));
        }
        if (!r.ok) return emit self->notice(QStringLiteral("잠금 해제 실패 — %1").arg(failReason(r)));
        emit self->notice(QStringLiteral("%1 잠금 해제 · 감사 기록").arg(username));
        self->reload();
      });
      return;
    }
    // 서버는 임시 비밀번호를 만들어 주지 않는다 — 여기서 만들어 변경 필수로 넣고, 이 창에서 한 번만 보여 준다
    const QString temp = makeTempPassword();
    self->deps_.rest->put(kUsers + QLatin1Char('/') + id, {{"password", ss(temp)}, {"must_change_password", true}},
                          [self, username, temp](net::ApiResult r) {
                            if (!self) return;
                            if (!r.ok) return emit self->notice(QStringLiteral("비밀번호 초기화 실패 — %1").arg(failReason(r)));
                            for (json& x : self->users_)
                              if (r.body.is_object() && jstr(x, "id") == jstr(r.body, "id")) x = r.body;
                            self->fillUsers();
                            emit self->notice(QStringLiteral("%1 비밀번호 초기화 · 감사 기록").arg(username));
                            self->showTempPassword(temp);
                          });
  });
  dlg->open();
  return dlg;
}

void RolesPage::showTempPassword(const QString& password) {
  auto* dlg = new QDialog(this);
  dlg->setObjectName(QStringLiteral("S12-01-temp"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  dlg->setWindowTitle(QStringLiteral("임시 비밀번호"));
  auto* col = new QVBoxLayout(dlg);
  col->setContentsMargins(m::kSpaceLg + 2, m::kSpaceLg + 2, m::kSpaceLg + 2, m::kSpaceLg);
  col->setSpacing(m::kSpaceMd + 2);
  col->addWidget(sectionTitle(QStringLiteral("임시 비밀번호 · %1").arg(jstr(userJson(user_), "username")), dlg));
  auto* row = new QHBoxLayout;
  auto* value = new QLineEdit(password, dlg);
  value->setObjectName(QStringLiteral("S12-01-temp-password"));
  value->setReadOnly(true);
  QFont f = ui::uiFont(m::kTextLg);
  f.setFamilies({QStringLiteral("IBM Plex Mono"), QStringLiteral("Consolas")});
  value->setFont(f);
  row->addWidget(value, 1);
  auto* copy = ui::kit::secondaryButton(QStringLiteral("복사"), dlg);
  connect(copy, &QPushButton::clicked, dlg, [password] { QApplication::clipboard()->setText(password); });
  row->addWidget(copy);
  col->addLayout(row);
  auto* warn = new QLabel(QStringLiteral("! 창을 닫으면 다시 볼 수 없습니다 · 다음 로그인 때 변경 필수"), dlg);
  health::setTone(warn, Tone::Warn);
  col->addWidget(warn);
  auto* buttons = new QHBoxLayout;
  buttons->addStretch(1);
  auto* close = ui::kit::primaryButton(QStringLiteral("닫기"), dlg);
  close->setObjectName(QStringLiteral("S12-01-temp-close"));
  connect(close, &QPushButton::clicked, dlg, &QDialog::accept);
  buttons->addWidget(close);
  col->addLayout(buttons);
  // 테마 QSS(톤 색)가 대화 상자에도 걸리게
  ui::kit::setThemedStyle(dlg, camera_settings::settingsStyle());
  dlg->open();
}

// ---------------------------------------------------------------- 찾기

json RolesPage::userJson(const QString& id) const {
  if (id.isEmpty()) return json();
  for (const json& u : users_)
    if (jstr(u, "id") == id) return u;
  return json();
}

json RolesPage::roleJson(const QString& id) const {
  if (id.isEmpty() || !roles_.is_array()) return json();
  for (const json& r : roles_)
    if (jstr(r, "id") == id) return r;
  return json();
}

QString RolesPage::roleName(const QString& id) const {
  const json r = roleJson(id);
  return r.is_null() ? id : jstr(r, "name");
}

int RolesPage::usersWithRole(const QString& id) const {
  const std::string want = ss(id);
  return static_cast<int>(std::count_if(users_.begin(), users_.end(), [&](const json& u) {
    return u.is_object() && u.contains("roles") && u.at("roles").is_array() &&
           std::find(u.at("roles").begin(), u.at("roles").end(), want) != u.at("roles").end();
  }));
}

}  // namespace nvr::client::screens::roles
