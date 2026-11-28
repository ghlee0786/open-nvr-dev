#include "screens/roles/roles_page.h"

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <tuple>
#include <utility>

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QFrame>
#include <QGridLayout>
#include <QHash>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSpinBox>
#include <QStyle>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "nvrcore/dto.h"
#include "screens/camera_settings/settings_widgets.h"
#include "screens/roles/roles_widgets.h"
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
using camera_settings::fieldLabel;
using nlohmann::json;
using Sym = StatusMark::Sym;

namespace {

const QString kRoles = QStringLiteral("/api/v1/roles");
const QString kUsers = QStringLiteral("/api/v1/users");
const QString kRoleManage = QStringLiteral("role.manage");
const QString kUserManage = QStringLiteral("user.manage");
const QString kAudit = QStringLiteral("audit.view");
constexpr int kLeftWidth = 260;     // 캔버스 flex 1 1 260 · 최대 300
constexpr int kRightWidth = 300;    // 캔버스 flex 1 1 300 · 최대 340
constexpr int kScopeWidth = 200;    // 권한 맵 범위 열 최소 폭
constexpr int kIndent = 16;         // 깊이마다 들여쓰기
constexpr int kMatrixRow = 31;      // 칸 24 + 위아래 3 + 선 1
constexpr int kSaveDialog = 520;    // 캔버스 max-width
constexpr int kAccountDialog = 460;
constexpr int kTempDialog = 420;
constexpr int kLabelColumn = 72;    // 확인 창 이름 열 · 미리보기 권한 열
constexpr int kMarkColumn = 58;     // 미리보기 결과 열
constexpr int kPtzWidth = 56;       // 정책 칸 폭(캔버스)
constexpr int kSessionsWidth = 44;
constexpr int kIpWidth = 130;
constexpr qint64 kExpirySoonUs = 14LL * 86'400'000'000LL;

QString jstr(const json& j, const char* key) {
  return j.is_object() && j.contains(key) && j.at(key).is_string() ? qs(j.at(key).get<std::string>()) : QString();
}
bool jbool(const json& j, const char* key, bool def) {
  return j.is_object() && j.contains(key) && j.at(key).is_boolean() ? j.at(key).get<bool>() : def;
}
qint64 jint64(const json& j, const char* key) {
  return j.is_object() && j.contains(key) && j.at(key).is_number() ? j.at(key).get<qint64>() : 0;
}
qint64 nowUs() { return QDateTime::currentMSecsSinceEpoch() * 1000; }
qint64 lockedUntil(const json& u) { return jint64(u, "locked_until_us"); }
bool isLocked(const json& u) { return lockedUntil(u) > nowUs(); }
// 잠긴 시각 — 서버가 주는 locked_at_us(PRD R12 GET /users). 없는 서버면 계약(PRD R8 · 오류 account_locked "5회 실패 10분")대로
// 풀리는 시각에서 10분을 뺀다
constexpr qint64 kLockUs = 10LL * 60'000'000LL;
qint64 lockedAt(const json& u) {
  if (const qint64 at = jint64(u, "locked_at_us"); at > 0) return at;
  return lockedUntil(u) > 0 ? lockedUntil(u) - kLockUs : 0;
}
QStringList rolesOf(const json& u) {
  QStringList out;
  if (u.is_object() && u.contains("roles") && u.at("roles").is_array())
    for (const json& r : u.at("roles"))
      if (r.is_string()) out << qs(r.get<std::string>());
  return out;
}

QString failReason(const net::ApiResult& r) {
  const QString code = r.error.code;
  if (r.error.http_status == 0) return QStringLiteral("서버 응답 없음");
  if (code == QLatin1String("sod_conflict")) return QStringLiteral("직무 분리 — 감사 조회 권한은 다른 권한과 함께 가질 수 없음");
  if (code == QLatin1String("grant_exceeds_actor")) return QStringLiteral("내가 가진 권한을 넘는 부여");
  if (code == QLatin1String("self_change")) return QStringLiteral("자기 계정은 바꿀 수 없음");
  if (code == QLatin1String("last_holder")) return QStringLiteral("마지막 시스템관리자 · 감사자는 해제할 수 없음");
  if (code == QLatin1String("builtin")) return QStringLiteral("기본 프로파일은 고칠 수 없음(복제해서 씀)");
  if (code == QLatin1String("weak_password")) return QStringLiteral("비밀번호 조합 규칙 위반");
  if (r.error.http_status == 403) return QStringLiteral("권한 없음 · role.manage 필요");
  if (r.error.http_status == 409) return QStringLiteral("다른 관리자와 충돌 · 다시 불러온 뒤 저장");
  return r.error.message.isEmpty() ? QStringLiteral("HTTP %1").arg(r.error.http_status) : r.error.message;
}

struct UserState {
  Sym sym = Sym::None;
  QString text;
  Tone tone = Tone::Muted;
};

// 사용자 상태 한 줄 — 색만으로 가르지 않게 아이콘과 글을 함께 쓴다
UserState userStatus(const json& u, bool just_unlocked) {
  if (isLocked(u)) {
    const qint64 fails = jint64(u, "failed_count");
    // 캔버스 "잠김 · 5회 실패 14:02" — 잠긴 시각(풀리는 시각이 아니다)
    const QString at = ui::kit::formatTime(lockedAt(u), ui::kit::TimeFormat::Time).left(5);
    return {Sym::Bad, fails > 0 ? QStringLiteral("잠김 · %1회 실패 %2").arg(fails).arg(at) : QStringLiteral("잠김 · %1").arg(at), Tone::Bad};
  }
  if (just_unlocked) return {Sym::None, QStringLiteral("잠금 해제됨 · 방금"), Tone::Muted};
  if (!jbool(u, "enabled", true)) return {Sym::None, QStringLiteral("비활성"), Tone::Muted};
  if (const qint64 exp = jint64(u, "expires_us"); exp > 0) {
    if (exp <= nowUs()) return {Sym::Bad, QStringLiteral("계정 만료됨"), Tone::Bad};
    if (exp - nowUs() <= kExpirySoonUs)
      return {Sym::Warn, QStringLiteral("계정 만료 %1").arg(ui::kit::formatTime(exp, ui::kit::TimeFormat::Date).mid(5)), Tone::Warn};
  }
  if (jbool(u, "must_change_password", false)) return {Sym::Warn, QStringLiteral("다음 로그인 때 비밀번호 변경"), Tone::Warn};
  // 설계 S12-01 상태 「로그인 중」 — 서버의 open_sessions(폐기 · 만료 안 된 세션 수) · last_login_us(PRD R12 GET /users)
  if (const qint64 n = jint64(u, "open_sessions"); n > 0) return {Sym::None, QStringLiteral("로그인 중 · %1").arg(n), Tone::Muted};
  if (const qint64 at = jint64(u, "last_login_us"); at > 0)
    return {Sym::None, QStringLiteral("활성 · 마지막 로그인 %1").arg(ui::kit::formatTime(at).mid(5, 11)), Tone::Muted};
  return {Sym::None, QStringLiteral("활성"), Tone::Muted};
}

QLabel* sectionTitle(const QString& text, QWidget* parent) {
  auto* t = new QLabel(text, parent);
  t->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  return t;
}

// 흐린 글(tx3 — 캔버스 .mut)
QLabel* mutLabel(const QString& text, QWidget* parent, int px = m::kTextSm) {
  auto* l = new QLabel(text, parent);
  l->setProperty("mut", true);
  l->setFont(ui::uiFont(px));
  return l;
}

// 서버 준비 중 표시(주의 아이콘 + ? 에 필요한 서버 항목) — 구역 머리줄에 붙인다
QWidget* pendingMark(const QString& name, const QString& body, const QString& detail, QWidget* parent,
                     const QString& label = QStringLiteral("서버 준비 중")) {
  auto* w = new QWidget(parent);
  w->setObjectName(name);
  w->setProperty("screenState", QStringLiteral("server_pending"));
  auto* row = new QHBoxLayout(w);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(m::kSpaceXs);
  auto* l = new StatusMark(name + QStringLiteral("-mark"), w);
  l->set(Sym::Warn, label, Tone::Warn);
  row->addWidget(l);
  row->addWidget(new ui::HelpButton(QStringLiteral("서버 준비 중"), body, detail, w));
  return w;
}

// 임시 비밀번호 — 서버 비밀번호 규칙(9자 이상 · 대 · 소 · 숫자 · 특수 각 1 · 반복 · 순차 없음)을 늘 만족하게 자리마다 종류를 정해 둔다
QString makeTempPassword() {
  static const QString lower = QStringLiteral("abcdefghijkmnpqrstuvwxyz");
  static const QString upper = QStringLiteral("ABCDEFGHJKLMNPQRSTUVWXYZ");
  static const QString digit = QStringLiteral("23456789");
  static const QString special = QStringLiteral("#%+=@");
  auto* rng = QRandomGenerator::system();
  const QString* pattern[] = {&upper, &lower, &digit, &special, &lower, &upper, &digit, &special, &lower, &upper, &digit, &lower};
  QString out;
  QChar prev;
  for (int i = 0; i < 12; ++i) {
    if (i == 3 || i == 8) out += QLatin1Char('-');
    QChar c;
    do {
      c = pattern[i]->at(rng->bounded(pattern[i]->size()));
    } while (prev.isLetterOrNumber() && c.isLetterOrNumber() && std::abs(c.toLower().unicode() - prev.toLower().unicode()) <= 1);
    out += c;
    prev = c;
  }
  return out;
}

QString cellState(const Cell& c) {
  if (c.own == Mark::Allow) return QStringLiteral("allow");
  if (c.own == Mark::Deny) return QStringLiteral("deny");
  return c.inherited == Mark::None ? QStringLiteral("none") : QStringLiteral("inherit");
}
Mark shownMark(const Cell& c) { return c.own != Mark::None ? c.own : c.inherited; }

// 권한 맵 판 — 머리줄 tb 바탕 · 행마다 아래 선(ln). 표 모양은 격자 배치의 칸 위치를 따라 그린다.
class MatrixSheet : public QWidget {
 public:
  using QWidget::QWidget;
  QGridLayout* grid = nullptr;

 protected:
  void paintEvent(QPaintEvent*) override {
    if (!grid) return;
    QPainter p(this);
    auto& tm = ui::ThemeManager::instance();
    p.fillRect(rect(), tm.color(u"pn"));
    const int rows = grid->rowCount();
    for (int r = 0; r < rows; ++r) {
      const QRect cell = grid->cellRect(r, 0);
      if (!cell.isValid()) continue;
      const QRect line(0, cell.top(), width(), cell.height());
      if (r == 0) p.fillRect(line, tm.color(u"tb"));
      else p.fillRect(QRect(0, line.bottom(), width(), 1), tm.color(u"ln"));
    }
  }
};

QString pageStyle() {
  return camera_settings::settingsStyle() +
         QStringLiteral(" #S12-left, #S12-right { background: {{pn}}; }"
                        " #S12-left { border-right: 1px solid {{ln}}; } #S12-right { border-left: 1px solid {{ln}}; }"
                        " QFrame[section=\"true\"] { border: none; border-bottom: 1px solid {{ln}}; }"
                        " QFrame[sectionTop=\"true\"] { border: none; border-top: 1px solid {{ln}}; border-bottom: 1px solid {{ln}}; }"
                        " #S12-06-foot { border: none; border-top: 1px solid {{ln}}; }"
                        " QFrame[foot=\"true\"] { background: {{tb}}; border: none; border-top: 1px solid {{ln}}; }"
                        " #S12-01-list, #S12-02-list { background: transparent; border: none; outline: none; }"
                        " #S12-01-list::item { border-bottom: 1px solid {{ln}}; }"
                        " #S12-01-list::item:selected, #S12-02-list::item:selected { background: {{sel}}; border-left: 3px solid {{ac}}; }"
                        " #S12-04-box { background: {{pn}}; border: 1px solid {{ln}}; border-radius: %1px; }"
                        " QLabel[mut=\"true\"] { color: {{tx3}}; }"
                        " QLabel[head=\"true\"] { color: {{tx3}}; }"
                        " QLabel[accent=\"true\"] { color: {{ac}}; }"
                        " QLabel[rowKind=\"group\"] { color: {{tx2}}; font-style: italic; }"
                        " QCheckBox[mono=\"true\"] { color: {{tx2}}; }"
                        " QFrame[chip=\"true\"] { border: 1px solid {{ln2}}; border-radius: %2px; background: transparent; }"
                        " QFrame[chip=\"true\"][tone=\"ok\"] { border-color: {{ok}}; }"
                        " QFrame[chip=\"true\"][tone=\"warn\"] { border-color: {{wl}}; }"
                        " QFrame[chip=\"true\"][tone=\"bad\"] { border-color: {{bl}}; background: {{bb}}; }"
                        " QFrame[chip] QLabel { background: transparent; }"
                        " #S12-06-seg { background: {{bg}}; border: 1px solid {{ln2}}; border-radius: %7px; }"
                        " #S12-06-seg QToolButton { border: none; border-radius: %8px; padding: 0 %3px; color: {{tx3}}; background: transparent; }"
                        " #S12-06-seg QToolButton:checked { background: {{acb}}; color: {{act}}; font-weight: 600; }"
                        " QFrame[sep=\"true\"] { border: none; border-top: 1px solid {{ln}}; }"
                        " QFrame[dlgHead=\"true\"] { border: none; border-bottom: 1px solid {{ln}}; }"
                        " QFrame[dlgFoot=\"true\"] { border: none; border-top: 1px solid {{ln}}; }"
                        " QFrame[cutRow=\"true\"] { background: {{bb}}; border: 1px solid {{bl}}; border-radius: %4px; }"
                        " #S12-01-temp-password { background: {{bg}}; border: 1px solid {{ln3}}; border-radius: %4px; padding: %5px %6px; }")
             .arg(m::kRadiusLg)
             .arg(m::kBadge / 2)
             .arg(m::kButtonPadX)
             .arg(m::kRadiusMd)
             .arg(m::kSpaceMd)
             .arg(m::kSpaceMd + 2)
             .arg(m::kRadiusMd)
             .arg(m::kRadiusSm);
}

}  // namespace

// ---------------------------------------------------------------- 화면

RolesPage::RolesPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S12"));
  ui::kit::setThemedStyle(this, pageStyle());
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
  if (deps_.session) {
    connect(deps_.session, &net::SessionManager::stateChanged, this, &RolesPage::onSessionState);
    connect(deps_.session, &net::SessionManager::loggedIn, this, [this] {
      refreshAccount();
      refreshState();
    });
    switching_ = deps_.session->state() == net::SessionManager::State::Reconnecting;
  }
  refreshState();
}

QWidget* RolesPage::buildToolbar() {
  auto* bar = new ui::kit::Toolbar(this);
  bar->setObjectName(QStringLiteral("S12-head"));
  auto* title = new QLabel(QStringLiteral("사용자 · 권한"), bar);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  bar->addWidget(title);
  bar->addWidget(new ui::HelpButton(
      QStringLiteral("S12 사용자 · 권한"), QStringLiteral("계정과 권한 프로파일을 관리합니다. 바꾼 권한은 저장할 때 한꺼번에 적용됩니다."),
      QStringLiteral("필요 권한 user.manage · role.manage. 감사 기록(S20)은 감사자만 보며 시스템관리자도 볼 수 없습니다. 권한이 없으면 "
                     "이 화면은 읽기 전용으로 열리고 저장이 숨겨집니다. 저장이 실패하면(서버 전환 중 · 다른 관리자와 충돌) 변경은 화면에 "
                     "남고 다시 저장할 수 있습니다. 서버 전환 중에는 변경이 잠기고, 전환 때문에 실패한 저장은 전환 뒤 다시 보냅니다. "
                     "저장 Ctrl+S · 되돌리기 Ctrl+Z."),
      bar));
  notice_ = new StatusMark(QStringLiteral("S12-notice"), bar, true);
  notice_->setAttribute(Qt::WA_StyledBackground);
  notice_->setAccessibleName(QStringLiteral("알림"));
  notice_->hide();
  bar->addWidget(notice_);
  bar->addStretch();
  status_ = new StatusMark(QStringLiteral("S12-status"), bar, true);
  status_->setAttribute(Qt::WA_StyledBackground);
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
  auto* head = new StatusMark(QStringLiteral("S12-failed-head"), fail_band_);
  head->set(Sym::Bad, QStringLiteral("저장 실패"), Tone::Bad);
  head->setTextFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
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

  auto headRow = [left](const QString& name, const QString& title, const char* prop) {
    auto* f = new QFrame(left);
    f->setObjectName(name);
    f->setProperty(prop, true);
    auto* row = new QHBoxLayout(f);
    row->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
    row->setSpacing(m::kSpaceMd);
    row->addWidget(sectionTitle(title, f));
    return std::pair{f, row};
  };

  // S12-01 사용자
  auto [users_head, urow] = headRow(QStringLiteral("S12-01"), QStringLiteral("사용자"), "section");
  user_count_ = mutLabel(QString(), users_head);
  user_count_->setObjectName(QStringLiteral("S12-01-count"));
  urow->addWidget(user_count_);
  urow->addWidget(new ui::HelpButton(
      QStringLiteral("S12-01 사용자"), QStringLiteral("계정 상태를 봅니다. 잠긴 계정은 본인 확인 뒤 풀 수 있습니다."),
      QStringLiteral("비밀번호 5회 실패 = 10분 잠금(관리자가 바로 풀 수 있음). 비밀번호 초기화는 임시 비밀번호를 한 번만 보여 주고 다음 "
                     "로그인 때 바꾸게 합니다. 두 동작 모두 열린 세션을 끊고 감사 로그에 남습니다. 유일한 시스템관리자가 잠기면 서버 "
                     "콘솔 도구로 복구합니다. 감사자 프로파일은 다른 프로파일이 없는 계정에만 줄 수 있습니다."),
      users_head));
  urow->addStretch(1);
  add_user_ = ui::kit::secondaryButton(QStringLiteral("추가"), users_head);
  add_user_->setObjectName(QStringLiteral("S12-01-add"));
  ui::kit::setButtonSmall(add_user_);
  connect(add_user_, &QPushButton::clicked, this, [this] { askAddUser(); });
  urow->addWidget(add_user_);
  col->addWidget(users_head);

  users_list_ = new QListWidget(left);
  users_list_->setObjectName(QStringLiteral("S12-01-list"));
  users_list_->setAccessibleName(QStringLiteral("사용자 목록"));
  users_list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  connect(users_list_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* it) {
    if (it && !filling_) selectUser(it->data(Qt::UserRole).toString());
  });
  users_state_ = new ui::kit::ScreenState(users_list_, left);
  users_state_->setObjectName(QStringLiteral("S12-01-state"));
  connect(users_state_, &ui::kit::ScreenState::retryRequested, this, &RolesPage::reload);
  col->addWidget(users_state_, 1);

  // 고른 사용자 — 이름 · ID · 상태 · [잠금 해제] [비밀번호 초기화] [편집]
  auto* foot = new QFrame(left);
  foot->setObjectName(QStringLiteral("S12-01-account"));
  foot->setProperty("foot", true);
  foot->setAttribute(Qt::WA_StyledBackground);
  auto* fcol = new QVBoxLayout(foot);
  fcol->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
  fcol->setSpacing(m::kSpaceMd);
  auto* nrow = new QHBoxLayout;
  nrow->setSpacing(m::kSpaceSm);
  acct_name_ = new QLabel(foot);
  acct_name_->setObjectName(QStringLiteral("S12-01-name"));
  acct_name_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  nrow->addWidget(acct_name_);
  acct_id_ = new QLabel(foot);
  acct_id_->setObjectName(QStringLiteral("S12-01-id"));
  acct_id_->setProperty("mut", true);
  acct_id_->setFont(ui::monoFont(m::kTextXs));
  nrow->addWidget(acct_id_);
  nrow->addStretch(1);
  fcol->addLayout(nrow);
  acct_status_ = new StatusMark(QStringLiteral("S12-01-status"), foot);
  fcol->addWidget(acct_status_);
  // 좁으면 다음 줄로(캔버스 flex-wrap)
  auto* bbox = new QWidget(foot);
  auto* brow = new FlowLayout(bbox, m::kSpaceSm, m::kSpaceSm);
  unlock_ = ui::kit::secondaryButton(QStringLiteral("잠금 해제"), foot);
  unlock_->setObjectName(QStringLiteral("S12-01-unlock"));
  connect(unlock_, &QPushButton::clicked, this, [this] { askUnlock(); });
  brow->addWidget(unlock_);
  reset_ = ui::kit::secondaryButton(QStringLiteral("비밀번호 초기화"), foot);
  reset_->setObjectName(QStringLiteral("S12-01-reset"));
  connect(reset_, &QPushButton::clicked, this, [this] { askReset(); });
  brow->addWidget(reset_);
  edit_ = ui::kit::ghostButton(QStringLiteral("편집"), foot);
  edit_->setObjectName(QStringLiteral("S12-01-edit"));
  connect(edit_, &QPushButton::clicked, this, [this] { askEditUser(); });
  brow->addWidget(edit_);
  fcol->addWidget(bbox);
  acct_pending_ = pendingMark(
      QStringLiteral("S12-01-pending"), QStringLiteral("이 서버는 계정 잠금 상태를 알려 주지 않아 잠금 해제를 할 수 없습니다."),
      QStringLiteral("필요한 서버 항목: GET /api/v1/users 의 locked_until_us · failed_count(잠금 상태), POST /api/v1/users/{id}/unlock "
                     "(사유 · 감사 기록 · 실패 횟수 초기화). 잠긴 계정은 잠금 시간이 지나면 저절로 풀립니다."),
      foot);
  fcol->addWidget(acct_pending_);
  col->addWidget(foot);

  // S12-02 권한 프로파일
  auto [prof_head, prow] = headRow(QStringLiteral("S12-02"), QStringLiteral("권한 프로파일"), "sectionTop");
  prow->addWidget(new ui::HelpButton(
      QStringLiteral("S12-02 권한 프로파일"),
      QStringLiteral("기본 5종과 사용자 정의 프로파일입니다. 사용자는 여러 프로파일을 가질 수 있고 결과는 합쳐집니다."),
      QStringLiteral("감사자 프로파일은 audit.view 만 가지며 이 화면에서 영상 권한을 줄 수 없습니다(관리자와 감사자 직무 분리). 기본 "
                     "프로파일은 고칠 수 없습니다. 바꾼 것이 있으면 저장하거나 되돌린 뒤 다른 프로파일을 고릅니다."),
      prof_head));
  prow->addStretch(1);
  col->addWidget(prof_head);
  profiles_list_ = new QListWidget(left);
  profiles_list_->setObjectName(QStringLiteral("S12-02-list"));
  profiles_list_->setAccessibleName(QStringLiteral("권한 프로파일 목록"));
  profiles_list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  profiles_list_->setFixedHeight(m::kSpaceSm + 6 * (m::kRow - 3) + m::kSpaceMd + 2);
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
  head->addWidget(role_name_, 0, Qt::AlignBaseline);
  role_meta_ = mutLabel(QString(), center);
  role_meta_->setObjectName(QStringLiteral("S12-meta"));
  head->addWidget(role_meta_, 0, Qt::AlignBaseline);
  head->addStretch(1);
  col->addLayout(head);
  auditor_note_ = new QLabel(QStringLiteral("감사자 프로파일 — audit.view 만 가지며 전역 권한 · 영상 권한을 줄 수 없습니다(직무 분리)"), center);
  auditor_note_->setObjectName(QStringLiteral("S12-auditor"));
  health::setTone(auditor_note_, Tone::Warn);
  auditor_note_->hide();
  col->addWidget(auditor_note_);

  auto titleRow = [center](const QString& name, const QString& title, ui::HelpButton* help) {
    auto* row = new QHBoxLayout;
    row->setSpacing(m::kSpaceSm);
    auto* t = sectionTitle(title, center);
    t->setObjectName(name);
    row->addWidget(t);
    row->addWidget(help);
    return row;
  };

  // S12-03 전역 권한 — 한 줄에 흘려 놓는다(캔버스 flex-wrap · gap 14)
  auto* g = new QVBoxLayout;
  g->setSpacing(m::kSpaceMd);
  auto* ghead = titleRow(
      QStringLiteral("S12-03"), QStringLiteral("전역 권한"),
      new ui::HelpButton(QStringLiteral("S12-03 전역 권한"), QStringLiteral("카메라와 관계없는 기능 권한입니다."),
                         QStringLiteral("audit.view(감사 조회)는 감사자 프로파일 전용이라 여기 없습니다. 관리자가 자기 흔적을 볼 수 없게 "
                                        "하는 직무 분리 규칙입니다. request.manage 는 정보주체 열람 요구 접수 · 결정 · 종결입니다."),
                         center));
  ghead->addStretch(1);
  g->addLayout(ghead);
  auto* gbox = new QWidget(center);
  auto* gflow = new FlowLayout(gbox, m::kSpaceLg + 2, m::kSpaceMd);
  QStringList perms;
  for (const std::string& p : nvr::perm::kGlobalAll)
    if (qs(p) != kAudit) perms << qs(p);
  // 열람 요구 처리 권한은 화면 설계에 있다 — 서버 전역 권한 목록에 없는 판(옛 nvrcore)이면 흐린 칸으로 더한다
  const QString request = QStringLiteral("request.manage");
  if (!perms.contains(request)) perms << request;
  for (const QString& perm : perms) {
    auto* c = new QCheckBox(perm, gbox);
    c->setObjectName(QStringLiteral("S12-03-%1").arg(perm));
    c->setProperty("mono", true);
    c->setFont(ui::monoFont(m::kTextSm));
    const bool known = std::find(nvr::perm::kGlobalAll.begin(), nvr::perm::kGlobalAll.end(), ss(perm)) != nvr::perm::kGlobalAll.end();
    c->setProperty("known", known);
    connect(c, &QCheckBox::toggled, this, [this, c](bool on) {
      if (filling_) return;
      const QString p = c->text();
      if (on && !draft_.global.contains(p)) draft_.global << p;
      if (!on) draft_.global.removeAll(p);
      draft_.global.sort();
      clearNotice();
      refreshState();
    });
    globals_ << c;
    gflow->addWidget(c);
  }
  g->addWidget(gbox);
  col->addLayout(g);

  // S12-04 카메라 권한 맵 — 제목 줄 오른쪽 끝에 범례
  auto* m4 = new QVBoxLayout;
  m4->setSpacing(m::kSpaceMd);
  auto* mhead = titleRow(
      QStringLiteral("S12-04"), QStringLiteral("카메라 권한 맵"),
      new ui::HelpButton(QStringLiteral("S12-04 카메라 권한 맵"),
                         QStringLiteral("칸을 누를 때마다 없음 → 허용 → 거부로 바뀝니다. 거부는 언제나 허용을 이깁니다."),
                         QStringLiteral("흐린 ✓ · ✕ 는 상위 지역이나 그룹에서 물려받은 값입니다. 점선 테두리 = 저장 전 변경. 저장하면 확인 "
                                        "창에서 바뀐 것과 영향받는 사용자를 보여 준 뒤 적용합니다. 키보드: Tab 으로 칸 이동, Space 로 바꾸기."),
                         center));
  mhead->addStretch(1);
  auto* legend = new QWidget(center);
  legend->setObjectName(QStringLiteral("S12-04-legend"));
  auto* lrow = new QHBoxLayout(legend);
  lrow->setContentsMargins(0, 0, 0, 0);
  lrow->setSpacing(m::kSpaceLg);
  const std::tuple<const char*, Mark, const char*> legend_items[] = {
      {"allow", Mark::Allow, "허용"}, {"deny", Mark::Deny, "거부"}, {"inherit", Mark::Allow, "상속"}, {"none", Mark::None, "없음"}};
  for (const auto& [state, mark, text] : legend_items) {
    auto* pair = new QHBoxLayout;
    pair->setSpacing(m::kSpaceXs);
    auto* chip = new PermCell(PermCell::Size::Legend, legend);
    chip->setCell(QString::fromLatin1(state), mark, false);
    chip->setAttribute(Qt::WA_TransparentForMouseEvents);
    pair->addWidget(chip);
    auto* l = mutLabel(QString::fromUtf8(text), legend, m::kTextXs);
    pair->addWidget(l);
    lrow->addLayout(pair);
  }
  mhead->addWidget(legend);
  m4->addLayout(mhead);
  auto* box = new QFrame(center);
  box->setObjectName(QStringLiteral("S12-04-box"));
  auto* bcol = new QVBoxLayout(box);
  bcol->setContentsMargins(1, 1, 1, 1);
  matrix_scroll_ = new QScrollArea(box);
  matrix_scroll_->setFrameShape(QFrame::NoFrame);
  matrix_scroll_->setWidgetResizable(true);
  auto* sheet = new MatrixSheet(matrix_scroll_);
  matrix_ = sheet;
  matrix_->setObjectName(QStringLiteral("S12-04-matrix"));
  matrix_grid_ = new QGridLayout(matrix_);
  sheet->grid = matrix_grid_;
  matrix_grid_->setContentsMargins(0, 0, m::kSpaceSm, 0);
  matrix_grid_->setHorizontalSpacing(m::kSpaceSm);
  matrix_grid_->setVerticalSpacing(0);
  matrix_scroll_->setWidget(matrix_);
  bcol->addWidget(matrix_scroll_);
  m4->addWidget(box, 1);
  // 남는 세로 공간은 먼저 권한 맵(표 높이까지)에, 그다음 아래 빈 곳에
  col->addLayout(m4, 100);

  // S12-05 정책 — 이름 · 칸 쌍을 흘려 놓는다(캔버스 gap 10 16)
  auto* p5 = new QVBoxLayout;
  p5->setSpacing(m::kSpaceMd);
  auto* phead = titleRow(
      QStringLiteral("S12-05"), QStringLiteral("정책"),
      new ui::HelpButton(QStringLiteral("S12-05 정책"), QStringLiteral("이 프로파일 사용자에게 걸리는 제한입니다."),
                         QStringLiteral("재생 가능 범위 밖 구간은 재생 타임라인에서 회색으로 보입니다. 동시 로그인 1 이면 다른 PC 에 로그인할 "
                                        "때 앞 세션이 끝납니다. 잠금 방식 · 유휴 잠금은 프로파일이 아니라 "
                                        "전체 보안 정책(관리 세션 · 업무 세션)으로 정합니다. 어느 쪽이든 녹화는 계속됩니다."),
                         center));
  phead->addStretch(1);
  p5->addLayout(phead);
  auto* pbox = new QWidget(center);
  auto* pflow = new FlowLayout(pbox, m::kSpaceXl, m::kSpaceMd + 2);
  auto place = [pflow, pbox](const QString& label, QWidget* w) {
    auto* pair = new QWidget(pbox);
    auto* row = new QHBoxLayout(pair);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(m::kSpaceSm);
    auto* l = fieldLabel(label, pair);
    l->setFont(ui::uiFont(m::kTextSm));
    row->addWidget(l);
    w->setParent(pair);
    row->addWidget(w);
    w->setAccessibleName(label);
    pflow->addWidget(pair);
  };
  range_ = new QComboBox;
  range_->setObjectName(QStringLiteral("S12-05-range"));
  range_->addItem(QStringLiteral("최근 72시간"), 72);
  range_->addItem(QStringLiteral("제한 없음"), 0);
  place(QStringLiteral("재생 범위"), range_);
  ptz_ = new QSpinBox;
  ptz_->setObjectName(QStringLiteral("S12-05-ptz"));
  ptz_->setRange(1, 100);
  ptz_->setButtonSymbols(QAbstractSpinBox::NoButtons);
  ptz_->setFont(ui::monoFont(m::kTextBody));
  ptz_->setFixedWidth(kPtzWidth);
  place(QStringLiteral("PTZ 우선순위"), ptz_);
  sessions_ = new QSpinBox;
  sessions_->setObjectName(QStringLiteral("S12-05-sessions"));
  sessions_->setRange(0, 99);
  sessions_->setButtonSymbols(QAbstractSpinBox::NoButtons);
  sessions_->setSpecialValueText(QStringLiteral("제한 없음"));
  sessions_->setFont(ui::monoFont(m::kTextBody));
  // 캔버스 폭 44(값 "1") — "제한 없음"(0)일 때만 그 글이 들어갈 만큼 넓힌다. 폭이 캔버스와 같아야 줄바꿈 자리도 같다.
  sessions_->setFixedWidth(kSessionsWidth);
  sessions_->setToolTip(QStringLiteral("0 = 제한 없음"));
  connect(sessions_, &QSpinBox::valueChanged, this, [this](int v) { sessions_->setFixedWidth(v == 0 ? sessions_->sizeHint().width() : kSessionsWidth); });
  place(QStringLiteral("동시 로그인"), sessions_);
  ips_ = new QLineEdit;
  ips_->setObjectName(QStringLiteral("S12-05-ip"));
  ips_->setPlaceholderText(QStringLiteral("제한 없음"));
  ips_->setFont(ui::monoFont(m::kTextBody));
  ips_->setFixedWidth(kIpWidth);
  place(QStringLiteral("허용 IP"), ips_);
  p5->addWidget(pbox);
  // 잠금 방식 · 유휴 잠금은 전체 보안 정책(PRD R8.6) — 프로파일마다 정하지 않는다. 지금 값을 읽기 전용으로(spare 12)
  session_policy_ = new QLabel(QStringLiteral("잠금 · 유휴 — 전체 보안 정책"), center);
  session_policy_->setObjectName(QStringLiteral("S12-05-session-policy"));
  session_policy_->setTextFormat(Qt::PlainText);
  session_policy_->setWordWrap(true);
  p5->addWidget(session_policy_);
  col->addLayout(p5);
  col->addStretch(1);

  auto edited = [this] {
    clearNotice();
    refreshState();
  };
  connect(range_, &QComboBox::activated, this, [this, edited] { draft_.playback_limit_hours = range_->currentData().toInt(), edited(); });
  connect(ptz_, &QSpinBox::valueChanged, this, [this, edited](int v) {
    if (!filling_) draft_.ptz_priority = v, edited();
  });
  connect(sessions_, &QSpinBox::valueChanged, this, [this, edited](int v) {
    if (!filling_) draft_.session_limit = v, edited();
  });
  connect(ips_, &QLineEdit::textEdited, this, [this, edited](const QString& t) { draft_.allowed_ips = splitIps(t), edited(); });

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
      QStringLiteral("S12-06 실효 권한 미리보기"),
      QStringLiteral("사용자 × 카메라의 최종 결과와 그 결과를 정한 규칙입니다. 저장 전 변경도 반영해 보여 줍니다."),
      QStringLiteral("서버도 같은 계산으로 모든 API · 영상 요청을 검사합니다. 여러 프로파일이 겹치면 허용은 합치고, 어느 한 곳의 거부가 "
                     "이깁니다."),
      head));
  col->addWidget(head);

  auto* box = new QWidget(right);
  auto* bcol = new QVBoxLayout(box);
  bcol->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  bcol->setSpacing(m::kSpaceMd + 2);
  auto* ulabel = fieldLabel(QStringLiteral("사용자"), box);
  ulabel->setFont(ui::uiFont(m::kTextSm));
  auto* ublock = new QVBoxLayout;
  ublock->setSpacing(m::kSpaceXs);
  ublock->addWidget(ulabel);
  pv_user_ = new QComboBox(box);
  pv_user_->setObjectName(QStringLiteral("S12-06-user"));
  pv_user_->setAccessibleName(QStringLiteral("미리 볼 사용자"));
  pv_user_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  connect(pv_user_, &QComboBox::activated, this, &RolesPage::refreshPreview);
  ublock->addWidget(pv_user_);
  bcol->addLayout(ublock);
  bcol->addWidget(mutLabel(QStringLiteral("카메라"), box));
  // 카메라 구획(캔버스 .seg) — 카메라가 많으면 목록 상자로 바꾼다
  pv_seg_ = new QFrame(box);
  pv_seg_->setObjectName(QStringLiteral("S12-06-seg"));
  pv_seg_->setAttribute(Qt::WA_StyledBackground);
  auto* seg_row = new QHBoxLayout(pv_seg_);
  seg_row->setContentsMargins(2, 2, 2, 2);
  seg_row->setSpacing(2);
  pv_group_ = new QButtonGroup(this);
  pv_group_->setExclusive(true);
  connect(pv_group_, &QButtonGroup::idClicked, this, &RolesPage::pickPreviewCamera);
  bcol->addWidget(pv_seg_);
  pv_camera_ = new QComboBox(box);
  pv_camera_->setObjectName(QStringLiteral("S12-06-camera"));
  pv_camera_->setAccessibleName(QStringLiteral("미리 볼 카메라"));
  connect(pv_camera_, &QComboBox::activated, this, [this](int i) { pickPreviewCamera(pv_camera_->itemData(i).toInt()); });
  bcol->addWidget(pv_camera_);
  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(m::kSpaceMd);
  grid->setVerticalSpacing(m::kSpaceSm);
  grid->setColumnMinimumWidth(0, kLabelColumn);
  grid->setColumnMinimumWidth(1, kMarkColumn);
  for (int bit = 0; bit < kPermCount; ++bit) {
    auto* name = new QLabel(permName(bit), box);
    name->setFont(ui::uiFont(m::kTextSm));
    grid->addWidget(name, bit, 0, Qt::AlignTop);
    auto* mark = new StatusMark(QStringLiteral("S12-06-mark-%1").arg(bit), box);
    mark->setTextFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
    grid->addWidget(mark, bit, 1, Qt::AlignTop);
    auto* src = mutLabel(QString(), box);
    src->setObjectName(QStringLiteral("S12-06-src-%1").arg(bit));
    src->setWordWrap(true);
    grid->addWidget(src, bit, 2, Qt::AlignTop);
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
  impact_->setFont(ui::uiFont(m::kTextSm));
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
  // 전체 보안 정책(system.config) — 화면 상태와 따로, 읽을 수 없으면 어디서 정하는지만 알린다
  deps_.rest->get(QStringLiteral("/api/v1/system/security-policy"), [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    if (!r.ok || !r.body.is_object()) {
      self->session_policy_->setText(QStringLiteral("잠금 방식 · 유휴 잠금은 전체 보안 정책에서 정합니다(system.config)"));
      return;
    }
    const auto minutes = [&](const char* key) {
      const qint64 s = jint64(r.body, key);
      return ((s > 0 ? s : 600) + 59) / 60;  // 키가 없으면 PRD 기본 10분
    };
    self->session_policy_->setText(
        QStringLiteral("잠금 · 유휴 — 전체 보안 정책: 업무 세션 %1분 · %2 / 관리 세션 %3분 · 화면 잠금")
            .arg(minutes("work_idle_s"))
            .arg(jstr(r.body, "lock_mode") == QLatin1String("operation") ? QStringLiteral("조작 잠금") : QStringLiteral("화면 잠금"))
            .arg(minutes("mgmt_idle_s")));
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
  buildMatrix();
  fillUsers();
  if (!roles_.is_array()) return refreshState();
  fillProfiles();
  if (roles_.empty()) {
    state_->showEmpty(QStringLiteral("권한 프로파일이 없습니다"), QStringLiteral("서버의 기본 프로파일이 만들어지지 않았습니다"),
                      QStringLiteral("다시 불러오기"));
    connect(state_, &ui::kit::ScreenState::actionRequested, this, &RolesPage::reload, Qt::UniqueConnection);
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
    auto* it = new QListWidgetItem(users_list_);
    it->setData(Qt::UserRole, id);
    auto* w = new QWidget;
    auto* col = new QVBoxLayout(w);
    col->setContentsMargins(m::kSpaceLg, m::kSpaceSm + 1, m::kSpaceLg, m::kSpaceSm + 1);
    col->setSpacing(1);
    auto* top = new QHBoxLayout;
    top->setSpacing(m::kSpaceSm);
    auto* name = new QLabel(jstr(u, "display_name"), w);
    name->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
    top->addWidget(name, 0, Qt::AlignBaseline);
    auto* uid = new QLabel(jstr(u, "username"), w);
    uid->setProperty("mut", true);
    uid->setFont(ui::monoFont(m::kTextXs));
    top->addWidget(uid, 0, Qt::AlignBaseline);
    top->addStretch(1);
    col->addLayout(top);
    auto* roles = new QLabel(rolesText(u), w);
    roles->setProperty("lb", true);
    roles->setFont(ui::uiFont(m::kTextXs));
    col->addWidget(roles);
    const UserState st = userStatus(u, just_unlocked_.contains(id));
    auto* status = new StatusMark(QStringLiteral("S12-01-status-%1").arg(id), w);
    status->setTextFont(ui::uiFont(m::kTextXs));
    status->set(st.sym, st.text, st.tone);
    col->addWidget(status);
    w->setAttribute(Qt::WA_TransparentForMouseEvents);
    it->setSizeHint(w->sizeHint());
    users_list_->setItemWidget(it, w);
    pv_user_->addItem(QStringLiteral("%1 (%2) · %3").arg(jstr(u, "display_name"), jstr(u, "username"), rolesText(u)), id);
  }
  user_count_->setText(QString::number(users_.size()));
  filling_ = false;
  if (users_state_->state() == ui::kit::ScreenState::State::Loading) {
    if (users_.empty()) users_state_->showEmpty(QStringLiteral("사용자가 없습니다"), QStringLiteral("[추가] 로 계정을 만듭니다"));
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
    QString meta;
    if (d.builtin) {
      meta = QStringLiteral("기본");
      if (d.isAuditor()) meta += QStringLiteral(" · audit.view");
      else if (d.rules.isEmpty()) meta += QStringLiteral(" · 영상 없음");
    } else {
      meta = QStringLiteral("사용자 정의 · %1명").arg(usersWithRole(d.id));
    }
    const bool current = d.id == draft_.id;
    auto* it = new QListWidgetItem(profiles_list_);
    it->setData(Qt::UserRole, d.id);
    it->setData(Qt::AccessibleTextRole, QStringLiteral("%1 · %2").arg(d.name, meta));
    auto* w = new QWidget;
    auto* row = new QHBoxLayout(w);
    row->setContentsMargins(m::kSpaceLg, 0, m::kSpaceLg, 0);
    row->setSpacing(m::kSpaceMd);
    auto* name = new QLabel(d.name, w);
    name->setObjectName(QStringLiteral("S12-02-name-%1").arg(d.id));
    name->setFont(ui::uiFont(m::kTextSm, current ? QFont::DemiBold : QFont::Normal));
    row->addWidget(name, 1);
    row->addWidget(mutLabel(meta, w, m::kTextXs));
    w->setAttribute(Qt::WA_TransparentForMouseEvents);
    it->setSizeHint(QSize(0, m::kRow - 3));
    profiles_list_->setItemWidget(it, w);
    if (current) profiles_list_->setCurrentItem(it);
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
  scope->setFont(ui::uiFont(m::kTextSm, QFont::Medium));
  scope->setMinimumWidth(kScopeWidth);
  scope->setContentsMargins(m::kSpaceMd + 2, 0, m::kSpaceMd + 2, 0);
  matrix_grid_->addWidget(scope, 0, 0);
  matrix_grid_->setRowMinimumHeight(0, kMatrixRow + 2);
  for (int bit = 0; bit < kPermCount; ++bit) {
    auto* h = new QLabel(permName(bit), matrix_);
    h->setProperty("head", true);
    h->setFont(ui::uiFont(m::kTextSm, QFont::Medium));
    h->setAlignment(Qt::AlignCenter);
    matrix_grid_->addWidget(h, 0, bit + 1, Qt::AlignCenter);
  }
  for (int r = 0; r < rows_.size(); ++r) {
    const MatrixRow& row = rows_[r];
    auto* label = new QLabel(row.label, matrix_);
    label->setObjectName(QStringLiteral("S12-04-row-%1").arg(r));
    label->setContentsMargins(m::kSpaceMd + 2 + row.depth * kIndent, 0, m::kSpaceMd + 2, 0);
    label->setProperty("rowKind", row.scope);
    const bool area = row.scope == QLatin1String("all") || row.scope == QLatin1String("region");
    QFont f = ui::uiFont(m::kTextSm, area ? QFont::Medium : QFont::Normal);
    if (row.scope == QLatin1String("group")) f.setItalic(true);
    label->setFont(f);
    matrix_grid_->addWidget(label, r + 1, 0);
    matrix_grid_->setRowMinimumHeight(r + 1, kMatrixRow);
    QList<PermCell*> line;
    for (int bit = 0; bit < kPermCount; ++bit) {
      auto* b = new PermCell(PermCell::Size::Cell, matrix_);
      b->setObjectName(QStringLiteral("S12-04-cell-%1-%2").arg(r).arg(bit));
      connect(b, &PermCell::clicked, this, [this, r, bit] { cycle(r, bit); });
      matrix_grid_->addWidget(b, r + 1, bit + 1, Qt::AlignCenter);
      line << b;
    }
    cells_ << line;
  }
  matrix_grid_->setColumnStretch(kPermCount + 1, 1);
  // 표 높이만큼만 차지한다(가로 스크롤 막대 자리 포함) — 남는 세로 공간을 비워 두지 않는다
  matrix_->adjustSize();
  const int bar = matrix_scroll_->style()->pixelMetric(QStyle::PM_ScrollBarExtent);
  matrix_scroll_->setMaximumHeight(matrix_grid_->sizeHint().height() + bar + 2);
  matrix_scroll_->parentWidget()->setMaximumHeight(matrix_scroll_->maximumHeight() + 2);  // 테두리 상자도 표 높이까지
  matrix_scroll_->setMinimumHeight(std::min(matrix_grid_->sizeHint().height(), (kMatrixRow) * 6) + bar);

  // 미리보기 카메라 — 4대 이하면 구획, 많으면 목록 상자
  const QString keep = pv_row_ >= 0 && pv_row_ < rows_.size() ? rows_[pv_row_].target : QString();
  for (QAbstractButton* b : pv_group_->buttons()) {
    pv_group_->removeButton(b);
    delete b;
  }
  pv_camera_->clear();
  QList<int> cams;
  for (int r = 0; r < rows_.size(); ++r)
    if (rows_[r].scope == QLatin1String("camera")) cams << r;
  const bool seg = !cams.isEmpty() && cams.size() <= 4;
  for (int r : cams) {
    pv_camera_->addItem(rows_[r].label, r);
    if (!seg) continue;
    QString text = rows_[r].label;
    // 캔버스처럼 짧은 이름(‘·’ 뒤 · 공백 뒤 마지막 낱말)
    if (text.contains(QStringLiteral(" · "))) text = text.section(QStringLiteral(" · "), -1);
    else if (text.contains(QLatin1Char(' '))) text = text.section(QLatin1Char(' '), -1);
    auto* b = health::segButton(text, QStringLiteral("S12-06-cam-%1").arg(r), pv_seg_);
    b->setToolTip(rows_[r].label);
    b->setFont(ui::uiFont(m::kTextSm));
    b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    pv_group_->addButton(b, r);
    pv_seg_->layout()->addWidget(b);
  }
  pv_seg_->setVisible(seg);
  pv_camera_->setVisible(!seg && !cams.isEmpty());
  pv_row_ = -1;
  for (int r : cams)
    if (rows_[r].target == keep) pv_row_ = r;
  if (pv_auto_ || (pv_row_ < 0 && !cams.isEmpty())) pv_row_ = defaultPreviewCamera();
  showPreviewCamera(pv_row_);
}

int RolesPage::defaultPreviewCamera() const {
  int first = -1;
  for (int r = 0; r < rows_.size(); ++r) {
    if (rows_[r].scope != QLatin1String("camera")) continue;
    if (first < 0) first = r;
    if (draft_.allowOf(rows_[r].scope, rows_[r].target) || draft_.denyOf(rows_[r].scope, rows_[r].target)) return r;
  }
  return first;
}

// ---------------------------------------------------------------- 고르기

void RolesPage::selectRole(const QString& id) {
  const json j = roleJson(id);
  if (j.is_null() || (id != draft_.id && (dirtyCount() > 0 || saving_))) {
    fillProfiles();  // 목록 선택을 지금 프로파일로 되돌린다
    if (!j.is_null()) emit notice(QStringLiteral("바꾼 것을 저장하거나 되돌린 뒤 다른 프로파일을 고릅니다"));
    return;
  }
  base_ = draft_ = roleFromJson(j);
  fail_reason_.clear();
  fillProfiles();
  fillRole();
  if (pv_auto_) showPreviewCamera(defaultPreviewCamera());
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

void RolesPage::pickPreviewCamera(int row) {
  pv_auto_ = false;
  showPreviewCamera(row);
}

void RolesPage::showPreviewCamera(int row) {
  pv_row_ = row >= 0 && row < rows_.size() && rows_[row].scope == QLatin1String("camera") ? row : -1;
  if (QAbstractButton* b = pv_group_->button(pv_row_)) {
    const QSignalBlocker block(pv_group_);
    b->setChecked(true);
  }
  if (const int i = pv_camera_->findData(pv_row_); i >= 0) pv_camera_->setCurrentIndex(i);
  refreshPreview();
}

void RolesPage::fillRole() {
  filling_ = true;
  role_name_->setText(draft_.name);
  role_meta_->setText(QStringLiteral("사용자 %1 · %2")
                          .arg(usersWithRole(draft_.id))
                          .arg(draft_.builtin ? QStringLiteral("기본 프로파일") : QStringLiteral("사용자 정의")));
  for (QCheckBox* c : globals_) c->setChecked(draft_.global.contains(c->text()));
  if (range_->findData(draft_.playback_limit_hours) < 0)
    range_->addItem(QStringLiteral("최근 %1시간").arg(draft_.playback_limit_hours), draft_.playback_limit_hours);
  range_->setCurrentIndex(range_->findData(draft_.playback_limit_hours));
  ptz_->setValue(draft_.ptz_priority);
  sessions_->setValue(draft_.session_limit);
  sessions_->setFixedWidth(draft_.session_limit == 0 ? sessions_->sizeHint().width() : kSessionsWidth);
  ips_->setText(draft_.allowed_ips.join(QStringLiteral(", ")));
  filling_ = false;
  // 미리보기 사용자 = 지금 고른 사용자가 이 프로파일을 갖고 있지 않으면 갖고 있는 첫 사용자
  const QString pv = pv_user_->currentData().toString();
  if (!rolesOf(userJson(pv)).contains(draft_.id))
    for (const json& x : users_)
      if (rolesOf(x).contains(draft_.id)) {
        pv_user_->setCurrentIndex(pv_user_->findData(jstr(x, "id")));
        break;
      }
}

// ---------------------------------------------------------------- 상태

QList<Change> RolesPage::changes() const { return diff(base_, draft_, rows_); }

bool RolesPage::readOnly() const { return deps_.session && !deps_.session->hasGlobalPermission(kRoleManage); }

bool RolesPage::canManageUsers() const { return !deps_.session || deps_.session->hasGlobalPermission(kUserManage); }

bool RolesPage::lockStatePending() const {
  if (unlock_missing_) return true;
  return std::none_of(users_.begin(), users_.end(), [](const json& u) { return u.is_object() && u.contains("locked_until_us"); });
}

QString RolesPage::noticeText() const { return notice_->isHidden() ? QString() : notice_->text(); }

void RolesPage::setNotice(const QString& text) {
  notice_->set(Sym::Ok, text, Tone::Ok);
  notice_->show();
  emit notice(text);
}

void RolesPage::clearNotice() { notice_->hide(); }

void RolesPage::onSessionState(net::SessionManager::State state) {
  const bool was = switching_;
  switching_ = state == net::SessionManager::State::Reconnecting;
  if (was && state == net::SessionManager::State::Online && resend_) {
    // 서버 전환 때문에 실패한 저장 — 같은 사유로 다시 보낸다
    resend_ = false;
    fail_reason_.clear();
    save(resend_reason_);
    return;
  }
  refreshState();
}

void RolesPage::cycle(int row, int bit) {
  if (row < 0 || row >= rows_.size() || bit < 0 || bit >= kPermCount || readOnly() || saving_ || switching_ || draft_.id.isEmpty() ||
      base_.isAuditor() || base_.builtin)
    return;
  cycleCell(draft_, rows_[row], bit);
  clearNotice();
  refreshState();
}

void RolesPage::refreshMatrix() {
  const bool ro = readOnly();
  const bool editable = !draft_.id.isEmpty() && !ro && !saving_ && !switching_ && !base_.isAuditor() && !base_.builtin;
  QString why;
  if (ro) why = ui::kit::permissionTooltip(kRoleManage);
  else if (switching_) why = QStringLiteral("서버 전환 중 — 변경 잠김");
  else if (base_.isAuditor()) why = QStringLiteral("감사자 프로파일은 영상 권한을 가질 수 없음");
  else if (base_.builtin) why = QStringLiteral("기본 프로파일은 고칠 수 없음");
  for (int r = 0; r < cells_.size() && r < rows_.size(); ++r) {
    for (int bit = 0; bit < kPermCount; ++bit) {
      PermCell* b = cells_[r][bit];
      const Cell c = cellOf(draft_, rows_, r, bit);
      const Cell was = cellOf(base_, rows_, r, bit);
      const bool changed = c.own != was.own;
      b->setCell(cellState(c), shownMark(c), changed);
      const QString what = c.own != Mark::None ? markName(c.own)
                           : c.inherited != Mark::None ? QStringLiteral("상속 %1").arg(markName(c.inherited))
                                                       : QStringLiteral("없음");
      const QString aria = QStringLiteral("%1 %2 · %3%4").arg(rows_[r].label, permName(bit), what,
                                                              changed ? QStringLiteral(" · 저장 전 변경") : QString());
      b->setAccessibleName(aria);
      b->setToolTip(why.isEmpty() ? aria : QStringLiteral("%1\n%2").arg(aria, why));
      b->setEnabled(editable);
    }
  }
  matrix_->update();
}

QList<RoleDraft> RolesPage::profilesOf(const QString& user) const {
  QList<RoleDraft> out;
  for (const QString& id : rolesOf(userJson(user))) {
    if (id == draft_.id) out << draft_;
    else if (const json j = roleJson(id); !j.is_null()) out << roleFromJson(j);
  }
  return out;
}

void RolesPage::refreshPreview() {
  const QString user = pv_user_->currentData().toString();
  const int row = pv_row_;
  QList<RoleDraft> now = profilesOf(user);
  QList<RoleDraft> before = now;
  for (RoleDraft& d : before)
    if (d.id == draft_.id) d = base_;
  for (int bit = 0; bit < kPermCount; ++bit) {
    if (row < 0 || user.isEmpty()) {
      pv_marks_[bit]->set(Sym::None, QStringLiteral("—"), Tone::Muted);
      pv_srcs_[bit]->setText(row < 0 ? QStringLiteral("카메라 없음") : QStringLiteral("사용자 없음"));
      continue;
    }
    const Effective e = effective(now, rows_, row, bit);
    const Effective was = effective(before, rows_, row, bit);
    if (e.mark == Mark::Allow) pv_marks_[bit]->set(Sym::Ok, QStringLiteral("허용"), Tone::Ok);
    else if (e.mark == Mark::Deny) pv_marks_[bit]->set(Sym::Bad, QStringLiteral("거부"), Tone::Bad);
    else pv_marks_[bit]->set(Sym::Empty, QStringLiteral("없음"), Tone::Muted);
    QString src;
    if (e.source < 0) {
      src = now.isEmpty() ? QStringLiteral("프로파일 없음") : QStringLiteral("허용 규칙 없음");
    } else {
      src = rows_[e.source].label + (e.source == row ? QString() : QStringLiteral(" 상속"));
      if (e.mark == Mark::Deny) src += QStringLiteral(" · 거부 우선");
      // 고치는 프로파일이 아닌 다른 프로파일이 정했으면 그 이름을 붙인다(캔버스는 고치는 프로파일 근거만 보인다)
      if (e.profile >= 0 && now[e.profile].id != draft_.id) src += QStringLiteral(" · %1").arg(now[e.profile].name);
    }
    if (was.mark != e.mark) src += QStringLiteral(" · 변경됨");
    pv_srcs_[bit]->setText(src);
  }
}

void RolesPage::refreshAccount() {
  const json u = userJson(user_);
  const bool have = u.is_object();
  const bool can = canManageUsers() && !switching_;
  const QString why = !canManageUsers() ? ui::kit::permissionTooltip(kUserManage)
                      : switching_     ? QStringLiteral("서버 전환 중 — 변경 잠김")
                                       : QString();
  acct_name_->setText(have ? jstr(u, "display_name") : QString());
  acct_id_->setText(have ? jstr(u, "username") : QString());
  const UserState st = have ? userStatus(u, just_unlocked_.contains(user_)) : UserState{};
  acct_status_->set(st.sym, st.text, st.tone);
  const bool pending = lockStatePending();
  acct_pending_->setVisible(have && pending);
  unlock_->setVisible(have && !pending && isLocked(u));
  for (QPushButton* b : {unlock_, reset_, edit_, add_user_}) {
    b->setEnabled(can);
    b->setToolTip(why);
  }
  reset_->setVisible(have);
  edit_->setVisible(have);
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
    if (ro) status_->set(Sym::None, QStringLiteral("읽기 전용 · role.manage 필요"), Tone::Muted), state = QStringLiteral("readonly");
    else if (switching_) status_->set(Sym::Switching, QStringLiteral("서버 전환 중 · 변경 잠김"), Tone::Warn), state = QStringLiteral("switching");
    else if (saving_) status_->set(Sym::None, QStringLiteral("저장 중…"), Tone::Muted), state = QStringLiteral("saving");
    else if (!fail_reason_.isEmpty()) status_->set(Sym::Bad, QStringLiteral("저장 실패"), Tone::Bad), state = QStringLiteral("failed");
    else if (dirty > 0) status_->set(Sym::None, QStringLiteral("저장 안 됨 · %1건").arg(dirty), Tone::Warn), state = QStringLiteral("dirty");
    else state = QStringLiteral("saved");
    // 캔버스: 깨끗하면 칩 없이 흐린 [저장] 만
    status_->setVisible(state != QLatin1String("saved"));
  }
  status_->setProperty("saveState", state);
  if (dirty > 0) clearNotice();
  fail_band_->setVisible(!fail_reason_.isEmpty());
  fail_text_->setText(resend_ ? QStringLiteral("%1 · 서버 전환 뒤 다시 보냄 · 변경 %2건 유지").arg(fail_reason_).arg(dirty)
                              : QStringLiteral("%1 · 변경 %2건 유지").arg(fail_reason_).arg(dirty));
  // 권한이 없으면 저장 · 되돌리기를 숨긴다(읽기 전용으로 연다)
  save_->setVisible(!ro);
  revert_->setVisible(!ro && dirty > 0);
  save_->setEnabled(have && dirty > 0 && !saving_ && !switching_);
  revert_->setEnabled(have && dirty > 0 && !saving_);
  ui::kit::setButtonBusy(save_, saving_);
  // 목록은 흐리게 하지 않는다(캔버스) — 바꾼 동안 다른 프로파일을 고르면 selectRole 이 막고 알린다
  profiles_list_->setToolTip(dirty > 0 ? QStringLiteral("바꾼 것을 저장하거나 되돌린 뒤 고릅니다") : QString());

  const bool edit = have && !ro && !saving_ && !switching_ && !base_.builtin;
  const QString why = ro ? ui::kit::permissionTooltip(kRoleManage)
                      : switching_ ? QStringLiteral("서버 전환 중 — 변경 잠김")
                      : base_.builtin ? QStringLiteral("기본 프로파일은 고칠 수 없음(복제해서 씀)")
                                      : QString();
  for (QCheckBox* c : globals_) {
    const bool known = c->property("known").toBool();
    c->setEnabled(edit && !auditor && known);
    c->setToolTip(!known ? QStringLiteral("서버 준비 중 — 서버 전역 권한 목록에 %1 이 없습니다").arg(c->text())
                  : auditor ? QStringLiteral("감사자 프로파일은 audit.view 만 가짐(직무 분리)")
                            : why);
  }
  for (QWidget* w : {static_cast<QWidget*>(range_), static_cast<QWidget*>(ptz_), static_cast<QWidget*>(sessions_), static_cast<QWidget*>(ips_)}) {
    w->setEnabled(edit);
    w->setToolTip(why);
  }
  auditor_note_->setVisible(have && auditor);

  const int affected = have ? usersWithRole(draft_.id) : 0;
  impact_->setText(QStringLiteral("영향 사용자 %1").arg(affected));
  const bool cutting = reduces(list);
  cut_->setText(dirty == 0 ? QStringLiteral("변경 없음")
                : cutting  ? QStringLiteral("권한이 줄어듭니다 · 열린 영상은 서버가 즉시 끊습니다")
                           : QStringLiteral("끊기는 영상 세션 없음"));
  health::setTone(cut_, cutting ? Tone::Bad : Tone::Muted);
  refreshMatrix();
  refreshPreview();
  refreshAccount();
}

void RolesPage::revert() {
  if (saving_ || draft_.id.isEmpty()) return;
  draft_ = base_;
  fail_reason_.clear();
  resend_ = false;
  clearNotice();
  fillRole();
  refreshState();
}

// ---------------------------------------------------------------- 대화 상자 틀

// 캔버스 대화 상자 — 머리(제목 · ? · ✕, 아래 선) · 몸(여백 14) · 바닥(위 선, 오른쪽 버튼). 몸 · 바닥은 호출자가 채운다.
QDialog* RolesPage::makeDialog(const QString& object_name, const QString& title, int width, QHBoxLayout** head) {
  auto* dlg = new QDialog(this);
  dlg->setObjectName(object_name);
  dlg->setWindowTitle(title);
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  dlg->setFixedWidth(width);
  ui::kit::setThemedStyle(dlg, pageStyle());
  auto* col = new QVBoxLayout(dlg);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  auto* hf = new QFrame(dlg);
  hf->setProperty("dlgHead", true);
  auto* hrow = new QHBoxLayout(hf);
  hrow->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceMd, m::kSpaceMd + 2);
  hrow->setSpacing(m::kSpaceMd);
  auto* t = sectionTitle(title, hf);
  t->setObjectName(object_name + QStringLiteral("-title"));
  hrow->addWidget(t);
  if (head) *head = hrow;
  col->addWidget(hf);
  return dlg;
}

namespace {

QVBoxLayout* dialogBody(QDialog* dlg) {
  auto* body = new QVBoxLayout;
  body->setContentsMargins(m::kSpaceLg + 2, m::kSpaceLg + 2, m::kSpaceLg + 2, m::kSpaceLg + 2);
  body->setSpacing(m::kSpaceMd);
  static_cast<QVBoxLayout*>(dlg->layout())->addLayout(body);
  return body;
}

QHBoxLayout* dialogFoot(QDialog* dlg) {
  auto* f = new QFrame(dlg);
  f->setProperty("dlgFoot", true);
  auto* row = new QHBoxLayout(f);
  row->setContentsMargins(m::kSpaceLg + 2, m::kSpaceMd + 2, m::kSpaceLg + 2, m::kSpaceMd + 2);
  row->setSpacing(m::kSpaceMd);
  row->addStretch(1);
  static_cast<QVBoxLayout*>(dlg->layout())->addWidget(f);
  return row;
}

void addClose(QDialog* dlg, QHBoxLayout* head, const QString& name) {
  head->addStretch(1);
  auto* x = ui::kit::iconButton(QStringLiteral("x"), QStringLiteral("닫기"), dlg, ui::kit::IconSize::Small);
  x->setObjectName(name);
  QObject::connect(x, &QToolButton::clicked, dlg, &QDialog::reject);
  head->addWidget(x);
}

}  // namespace

// ---------------------------------------------------------------- 저장

QDialog* RolesPage::askSave() {
  const QList<Change> list = changes();
  if (draft_.id.isEmpty() || list.isEmpty() || readOnly() || saving_ || switching_) return nullptr;
  const int affected = usersWithRole(draft_.id);
  const bool cutting = reduces(list);
  QHBoxLayout* head = nullptr;
  QDialog* dlg = makeDialog(QStringLiteral("S12-07"), QStringLiteral("권한 변경 적용 · %1").arg(draft_.name), kSaveDialog, &head);
  head->addWidget(new ui::HelpButton(
      QStringLiteral("S12-07 저장 확인"), QStringLiteral("저장하기 전에 무엇이 바뀌고 누가 영향을 받는지 보여 줍니다."),
      QStringLiteral("변경마다 어디 · 이전 → 이후와 영향 사용자 수를 봅니다. 권한이 줄어드는 변경이면 [적용] 뒤 사유와 프로파일 이름을 "
                     "한 번 더 확인합니다. 적용하면 서버가 회수된 권한의 영상 세션을 직접 닫고(클라이언트 응답과 관계없음) 감사 로그에 "
                     "남깁니다."),
      dlg));
  addClose(dlg, head, QStringLiteral("S12-07-close"));
  QVBoxLayout* body = dialogBody(dlg);
  auto* changes_box = new QVBoxLayout;
  changes_box->setSpacing(m::kSpaceXs);
  changes_box->addWidget(mutLabel(QStringLiteral("변경 %1건").arg(list.size()), dlg));
  QStringList lines;
  auto* diff_box = new QWidget(dlg);
  diff_box->setObjectName(QStringLiteral("S12-07-diff"));
  auto* dcol = new QVBoxLayout(diff_box);
  dcol->setContentsMargins(0, 0, 0, 0);
  dcol->setSpacing(m::kSpaceXs);
  for (const Change& c : list) {
    lines << QStringLiteral("%1 : %2 → %3").arg(c.where, c.from, c.to);
    auto* row = new QHBoxLayout;
    row->setSpacing(m::kSpaceMd);
    auto* where = new QLabel(c.where, diff_box);
    where->setFont(ui::uiFont(m::kTextSm));
    row->addWidget(where, 1);
    row->addWidget(mutLabel(c.from, diff_box));
    auto* arrow = new QLabel(QStringLiteral("→"), diff_box);
    arrow->setFont(ui::uiFont(m::kTextSm));
    row->addWidget(arrow);
    auto* to = new QLabel(c.to, diff_box);
    to->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
    // 캔버스: 허용 = ac · 거부(축소) = rect · 없음 = tx3
    if (c.reduces) health::setTone(to, Tone::Bad);
    else if (c.to_mark == Mark::Allow) to->setProperty("accent", true);
    else to->setProperty("mut", true);
    row->addWidget(to);
    dcol->addLayout(row);
  }
  diff_box->setProperty("text", lines.join(QLatin1Char('\n')));
  changes_box->addWidget(diff_box);
  body->addLayout(changes_box);
  auto* sep = new QFrame(dlg);
  sep->setProperty("sep", true);
  sep->setFixedHeight(1);
  body->addWidget(sep);
  auto* cut = new QLabel(cutting ? QStringLiteral("권한이 줄어듭니다 · 열린 영상은 서버가 즉시 끊습니다") : QStringLiteral("끊기는 영상 세션 없음"), dlg);
  cut->setObjectName(QStringLiteral("S12-07-cut"));
  cut->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  health::setTone(cut, cutting ? Tone::Bad : Tone::Muted);
  body->addWidget(cut);
  if (cutting) {
    // 끊길 수 있는 영상 세션 — 영향 사용자마다 그 사용자의 열린 영상 스트림(GET /users/{id}/media-streams, PRD R12 · 이 노드의
    // Media 연결)을 받아 사용자 · 라이브/재생 · 카메라 줄로 보인다. 받지 못해도 서버는 회수된 영상을 ERROR{revoked} 로 직접 닫는다.
    auto* row = new QFrame(dlg);
    row->setObjectName(QStringLiteral("S12-07-sessions"));
    row->setProperty("cutRow", true);
    row->setProperty("screenState", QStringLiteral("loading"));
    auto* rr = new QVBoxLayout(row);
    rr->setContentsMargins(m::kSpaceMd, m::kSpaceSm, m::kSpaceMd, m::kSpaceSm);
    rr->setSpacing(m::kSpaceXs);
    auto* count = mutLabel(QStringLiteral("열린 영상 세션 확인 중…"), row);
    count->setObjectName(QStringLiteral("S12-07-sessions-count"));
    rr->addWidget(count);
    auto* list = new QLabel(row);
    list->setObjectName(QStringLiteral("S12-07-sessions-list"));
    list->setFont(ui::uiFont(m::kTextSm));
    list->setWordWrap(true);
    list->hide();
    rr->addWidget(list);
    body->addWidget(row);

    QHash<QString, QString> camera_names;
    if (cameras_.is_array())
      for (const json& c : cameras_) camera_names.insert(jstr(c, "id"), jstr(c, "name"));
    struct Pending {
      std::vector<QStringList> rows;  // users_ 순서
      int done = 0, failed = 0;
    };
    std::vector<std::pair<QString, QString>> who;  // (id, 이름)
    for (const json& u : users_)
      if (rolesOf(u).contains(draft_.id)) who.emplace_back(jstr(u, "id"), jstr(u, "display_name"));
    auto st = std::make_shared<Pending>();
    st->rows.resize(who.size());
    QPointer<QFrame> guard(row);
    auto finish = [guard, count, list, st] {
      if (!guard) return;
      QStringList lines;
      for (const QStringList& l : st->rows) lines << l;
      guard->setProperty("text", lines.join(QLatin1Char('\n')));
      list->setText(lines.join(QLatin1Char('\n')));
      list->setVisible(!lines.isEmpty());
      guard->setProperty("screenState", st->failed ? QStringLiteral("error") : QStringLiteral("ready"));
      count->setText(st->failed ? QStringLiteral("열린 영상 세션을 받지 못했습니다 · %1명").arg(st->failed)
                     : lines.isEmpty() ? QStringLiteral("열린 영상 세션 없음")
                                       : QStringLiteral("열린 영상 세션 %1").arg(lines.size()));
      if (st->failed) health::setTone(count, Tone::Warn);
    };
    if (who.empty()) finish();
    for (size_t i = 0; i < who.size(); ++i) {
      const auto& [id, name] = who[i];
      deps_.rest->get(kUsers + QStringLiteral("/%1/media-streams").arg(QString::fromLatin1(QUrl::toPercentEncoding(id))),
                      [guard, st, i, name, camera_names, finish, total = who.size()](net::ApiResult r) {
                        if (!guard) return;
                        const json streams = r.ok && r.body.is_object() ? r.body.value("streams", json()) : json();
                        if (!streams.is_array()) ++st->failed;
                        else
                          for (const json& x : streams) {
                            QStringList cams;
                            if (x.contains("cameras") && x["cameras"].is_array())
                              for (const json& c : x["cameras"])
                                if (c.is_string()) cams << camera_names.value(qs(c.get<std::string>()), qs(c.get<std::string>()));
                            st->rows[i] << QStringLiteral("%1 · %2 · %3").arg(
                                name, jstr(x, "kind") == QLatin1String("live") ? QStringLiteral("라이브") : QStringLiteral("재생"),
                                cams.join(QStringLiteral(", ")));
                          }
                        if (static_cast<size_t>(++st->done) == total) finish();
                      });
    }
  }
  body->addWidget(mutLabel(QStringLiteral("영향 사용자 %1 · 감사 로그에 기록").arg(affected), dlg));
  QHBoxLayout* foot = dialogFoot(dlg);
  auto* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), dlg);
  cancel->setObjectName(QStringLiteral("S12-07-cancel"));
  connect(cancel, &QPushButton::clicked, dlg, &QDialog::reject);
  foot->addWidget(cancel);
  auto* apply = ui::kit::primaryButton(QStringLiteral("적용"), dlg);
  apply->setObjectName(QStringLiteral("S12-07-apply"));
  foot->addWidget(apply);
  QPointer<RolesPage> self(this);
  connect(apply, &QPushButton::clicked, dlg, [self, dlg, cutting] {
    dlg->accept();
    if (!self) return;
    if (cutting) self->askDanger();  // 2단계: 권한 축소 = 위험 동작(사유 + 대상 이름)
    else self->save({});
  });
  dlg->open();
  cancel->setFocus();
  return dlg;
}

void RolesPage::askDanger() {
  const QList<Change> list = changes();
  QStringList lines;
  for (const Change& c : list)
    if (c.reduces) lines << QStringLiteral("%1 : %2 → %3").arg(c.where, c.from, c.to);
  auto* dlg = new ui::kit::DangerConfirm(
      QStringLiteral("권한 축소 적용 · %1").arg(draft_.name),
      QStringLiteral("권한이 줄어듭니다 — 변경 %1건 · 영향 사용자 %2. 적용하면 서버가 회수된 권한의 영상 세션을 바로 끊고 감사 로그에 "
                     "남깁니다.\n%3")
          .arg(list.size())
          .arg(usersWithRole(draft_.id))
          .arg(lines.join(QLatin1Char('\n'))),
      draft_.name, QStringLiteral("적용"), this);
  dlg->setObjectName(QStringLiteral("S12-07-danger"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  QPointer<RolesPage> self(this);
  connect(dlg, &QDialog::accepted, this, [self, dlg] {
    if (self) self->save(dlg->reason());
  });
  dlg->open();
}

void RolesPage::save(const QString& reason) {
  if (!deps_.rest || saving_ || readOnly() || dirtyCount() == 0) return;
  const QList<Change> list = changes();
  json body = roleToJson(draft_);
  if (!reason.isEmpty()) body["reason"] = ss(reason);
  saving_ = true;
  fail_reason_.clear();
  refreshState();
  const int gen = generation_;
  const QString id = draft_.id;
  const bool cutting = reduces(list);
  QPointer<RolesPage> self(this);
  deps_.rest->put(kRoles + QLatin1Char('/') + id, body, [self, gen, id, cutting, reason](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    self->saving_ = false;
    if (!r.ok || !r.body.is_object()) {
      self->fail_reason_ = failReason(r);
      // 서버 전환 때문이면 전환이 끝난 뒤 다시 보낸다(변경은 화면에 남는다)
      const bool offline = r.error.http_status == 0 || r.error.http_status == 503 || r.error.code == QLatin1String("offline");
      if (offline && self->switching_) {
        self->resend_ = true;
        self->resend_reason_ = reason;
      }
      return self->refreshState();
    }
    for (json& x : self->roles_)
      if (jstr(x, "id") == id) x = r.body;
    self->base_ = self->draft_ = roleFromJson(r.body);
    self->fillProfiles();
    self->fillUsers();
    self->fillRole();
    self->refreshState();
    self->setNotice(QStringLiteral("적용됨 · %1 · 감사 기록")
                        .arg(cutting ? QStringLiteral("회수된 영상 세션은 서버가 끊음") : QStringLiteral("끊긴 세션 없음")));
  });
}

// ---------------------------------------------------------------- 계정 동작

QDialog* RolesPage::askUnlock() {
  const json u = userJson(user_);
  if (!u.is_object() || lockStatePending() || !isLocked(u) || !canManageUsers() || switching_) return nullptr;
  return accountDialog(true);
}

QDialog* RolesPage::askReset() {
  if (!userJson(user_).is_object() || !canManageUsers() || switching_) return nullptr;
  return accountDialog(false);
}

QDialog* RolesPage::accountDialog(bool unlock) {
  const json u = userJson(user_);
  const QString who = QStringLiteral("%1 (%2)").arg(jstr(u, "display_name"), jstr(u, "username"));
  const QString title = unlock ? QStringLiteral("잠금 해제 · %1").arg(who) : QStringLiteral("비밀번호 초기화 · %1").arg(who);
  QHBoxLayout* head = nullptr;
  QDialog* dlg = makeDialog(QStringLiteral("S12-01-dialog"), title, kAccountDialog, &head);
  addClose(dlg, head, QStringLiteral("S12-01-close"));
  QVBoxLayout* body = dialogBody(dlg);
  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(m::kSpaceMd + 2);
  grid->setVerticalSpacing(m::kSpaceMd);
  grid->setColumnMinimumWidth(0, kLabelColumn);
  // 캔버스 acct.lines — 이름 · 값. 서버가 아직 주지 않는 값(잠긴 곳의 IP · 열린 세션 수)은 값 옆에 서버 준비 중 + ?
  struct Line {
    QString key, value;
    QWidget* pending = nullptr;
  };
  QList<Line> lines;
  if (unlock) {
    const qint64 fails = jint64(u, "failed_count");
    const QString where = jstr(u, "last_failed_ip");  // 잠기게 한 마지막 실패의 IP(서버가 주면)
    const QString at = ui::kit::formatTime(lockedAt(u)).mid(5, 11);
    lines = {{QStringLiteral("잠긴 이유"), fails > 0 ? QStringLiteral("비밀번호 %1회 실패").arg(fails) : QStringLiteral("비밀번호 연속 실패")},
             {QStringLiteral("시각 · 위치"), where.isEmpty() ? at : at + QStringLiteral(" · ") + where,
              where.isEmpty()
                  ? pendingMark(QStringLiteral("S12-01-dialog-where"), QStringLiteral("잠긴 곳(IP)은 아직 서버가 알려 주지 않습니다."),
                                QStringLiteral("필요한 서버 항목: GET /api/v1/users 의 마지막 실패 로그인 IP. 시각은 풀리는 시각(locked_until_us)에서 "
                                               "잠금 10분을 빼서 보입니다."),
                                dlg, QStringLiteral("위치 서버 준비 중"))
                  : nullptr},
             {QStringLiteral("기록"), QStringLiteral("감사 로그에 남음")}};
  } else {
    lines = {{QStringLiteral("결과"), QStringLiteral("임시 비밀번호를 한 번만 보여 줌")},
             {QStringLiteral("다음 로그인"), QStringLiteral("새 비밀번호로 변경 필수")},
             u.contains("open_sessions") && u.at("open_sessions").is_number()
                 ? Line{QStringLiteral("열린 세션"), jint64(u, "open_sessions") > 0
                                                         ? QStringLiteral("%1개 — 모두 즉시 끊김").arg(jint64(u, "open_sessions"))
                                                         : QStringLiteral("없음")}
                 : Line{QStringLiteral("열린 세션"), QStringLiteral("있으면 모두 즉시 끊김"),
                        pendingMark(QStringLiteral("S12-01-dialog-sessions"), QStringLiteral("열린 세션 수는 아직 서버가 알려 주지 않습니다."),
                                    QStringLiteral("필요한 서버 항목: 사용자별 열린 세션 수(관제석 · 영상). 수를 몰라도 서버는 초기화할 때 그 사용자의 "
                                                   "세션을 모두 끊고 감사 로그에 남깁니다."),
                                    dlg, QStringLiteral("세션 수 서버 준비 중"))}};
  }
  for (int i = 0; i < lines.size(); ++i) {
    grid->addWidget(mutLabel(lines[i].key, dlg), i, 0, Qt::AlignTop);
    auto* v = new QLabel(lines[i].value, dlg);
    v->setObjectName(QStringLiteral("S12-01-dialog-line-%1").arg(i));
    v->setTextFormat(Qt::PlainText);  // IP · 세션 수 등 서버 값 — 서버 · 사용자 글은 PlainText
    v->setFont(ui::uiFont(m::kTextSm));
    v->setWordWrap(!lines[i].pending);
    if (!lines[i].pending) {
      grid->addWidget(v, i, 1);
      continue;
    }
    auto* cell = new QHBoxLayout;
    cell->setSpacing(m::kSpaceMd);
    cell->addWidget(v);
    cell->addWidget(lines[i].pending);
    cell->addStretch(1);
    grid->addLayout(cell, i, 1);
  }
  grid->setColumnStretch(1, 1);
  body->addLayout(grid);
  auto* reason = new QLineEdit(dlg);
  reason->setObjectName(QStringLiteral("S12-01-reason"));
  reason->setPlaceholderText(QStringLiteral("사유(필수)"));
  reason->setAccessibleName(QStringLiteral("사유"));
  body->addWidget(reason);
  auto* ack = new QCheckBox(QStringLiteral("본인 확인을 마쳤습니다(전화 · 대면)"), dlg);
  ack->setObjectName(QStringLiteral("S12-01-ack"));
  body->addWidget(ack);
  QHBoxLayout* foot = dialogFoot(dlg);
  auto* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), dlg);
  cancel->setObjectName(QStringLiteral("S12-01-cancel"));
  cancel->setDefault(true);
  connect(cancel, &QPushButton::clicked, dlg, &QDialog::reject);
  foot->addWidget(cancel);
  auto* go = ui::kit::primaryButton(unlock ? QStringLiteral("잠금 해제") : QStringLiteral("초기화"), dlg);
  go->setObjectName(QStringLiteral("S12-01-go"));
  go->setEnabled(false);
  go->setToolTip(QStringLiteral("본인 확인 체크와 사유가 있어야 합니다"));
  auto refresh = [go, ack, reason] {
    const bool ok = ack->isChecked() && !reason->text().trimmed().isEmpty();
    go->setEnabled(ok);
    go->setToolTip(ok ? QString() : QStringLiteral("본인 확인 체크와 사유가 있어야 합니다"));
  };
  connect(ack, &QCheckBox::toggled, dlg, refresh);
  connect(reason, &QLineEdit::textChanged, dlg, refresh);
  foot->addWidget(go);
  reason->setFocus();

  QPointer<RolesPage> self(this);
  const QString id = user_;
  const QString username = jstr(u, "username");
  connect(go, &QPushButton::clicked, dlg, [self, dlg, unlock, id, username, reason] {
    if (!self || !self->deps_.rest) return;
    const QString why = reason->text().trimmed();
    dlg->accept();
    if (unlock) {
      self->deps_.rest->post(kUsers + QStringLiteral("/%1/unlock").arg(id), {{"reason", ss(why)}}, [self, id, username](net::ApiResult r) {
        if (!self) return;
        if (ui::kit::classifyProbe(r) == ui::kit::Probe::ServerPending) {
          self->unlock_missing_ = true;
          self->refreshAccount();
          return emit self->notice(QStringLiteral("잠금 해제는 서버 준비 중입니다"));
        }
        if (!r.ok) return emit self->notice(QStringLiteral("잠금 해제 실패 — %1").arg(failReason(r)));
        // 캔버스 applyAcct(unlock): 목록 상태 "잠금 해제됨 · 방금" · 알림
        self->just_unlocked_.insert(id);
        for (json& x : self->users_)
          if (jstr(x, "id") == id) x["locked_until_us"] = 0, x["failed_count"] = 0;
        self->fillUsers();
        self->setNotice(QStringLiteral("%1 잠금 해제 · 감사 기록").arg(username));
      });
      return;
    }
    // 계약: POST /users/{id}/password-reset {password, reason} — 서버가 강제 변경 · 세션 끊기 · 감사를 한다.
    // 임시 비밀번호는 여기서 만들어 보내고 이 창에서 한 번만 보여 준다.
    const QString temp = makeTempPassword();
    self->deps_.rest->post(kUsers + QStringLiteral("/%1/password-reset").arg(id), {{"password", ss(temp)}, {"reason", ss(why)}},
                           [self, id, username, temp](net::ApiResult r) {
                             if (!self) return;
                             if (ui::kit::classifyProbe(r) == ui::kit::Probe::ServerPending)
                               return emit self->notice(QStringLiteral("비밀번호 초기화는 서버 준비 중입니다"));
                             if (!r.ok) return emit self->notice(QStringLiteral("비밀번호 초기화 실패 — %1").arg(failReason(r)));
                             for (json& x : self->users_)
                               if (jstr(x, "id") == id) x["must_change_password"] = true, x["locked_until_us"] = 0;
                             self->fillUsers();
                             self->setNotice(QStringLiteral("%1 비밀번호 초기화 · 감사 기록").arg(username));
                             self->showTempPassword(username, temp);
                           });
  });
  dlg->open();
  return dlg;
}

void RolesPage::showTempPassword(const QString& username, const QString& password) {
  QDialog* dlg = makeDialog(QStringLiteral("S12-01-temp"), QStringLiteral("임시 비밀번호 · %1").arg(username), kTempDialog);
  QVBoxLayout* body = dialogBody(dlg);
  body->setSpacing(m::kSpaceMd + 2);
  auto* row = new QHBoxLayout;
  row->setSpacing(m::kSpaceMd);
  auto* value = new QLineEdit(password, dlg);
  value->setObjectName(QStringLiteral("S12-01-temp-password"));
  value->setReadOnly(true);
  value->setFont(ui::monoFont(m::kTextLg));
  value->setAccessibleName(QStringLiteral("임시 비밀번호"));
  row->addWidget(value, 1);
  auto* copy = ui::kit::secondaryButton(QStringLiteral("복사"), dlg);
  copy->setObjectName(QStringLiteral("S12-01-temp-copy"));
  connect(copy, &QPushButton::clicked, dlg, [password] {
    // 비밀 값 — Windows 클립보드 기록(Win+V) · 클라우드 클립보드 · 클립보드 감시 프로그램에 남지 않게 제외 형식을 붙인다.
    // Qt 는 application/x-qt-windows-mime;value="<이름>" 을 그 이름의 Windows 클립보드 형식으로 등록한다(다른 OS 는 무시).
    auto* mime = new QMimeData;
    mime->setText(password);
    const auto win = [](const char* name) {
      return QStringLiteral("application/x-qt-windows-mime;value=\"%1\"").arg(QLatin1String(name));
    };
    const QByteArray no(4, '\0');  // DWORD 0
    mime->setData(win("ExcludeClipboardContentFromMonitorProcessing"), no);
    mime->setData(win("CanIncludeInClipboardHistory"), no);
    mime->setData(win("CanUploadToCloudClipboard"), no);
    QApplication::clipboard()->setMimeData(mime);
  });
  row->addWidget(copy);
  body->addLayout(row);
  auto* warn = new StatusMark(QStringLiteral("S12-01-temp-warn"), dlg);
  warn->set(Sym::Warn, QStringLiteral("창을 닫으면 다시 볼 수 없습니다 · 다음 로그인 때 변경 필수"), Tone::Warn);
  body->addWidget(warn);
  QHBoxLayout* foot = dialogFoot(dlg);
  auto* close = ui::kit::primaryButton(QStringLiteral("닫기"), dlg);
  close->setObjectName(QStringLiteral("S12-01-temp-close"));
  connect(close, &QPushButton::clicked, dlg, &QDialog::accept);
  foot->addWidget(close);
  dlg->open();
}

// ---------------------------------------------------------------- 사용자 추가 · 편집

QDialog* RolesPage::askAddUser() {
  if (!canManageUsers() || switching_ || !deps_.rest) return nullptr;
  return userDialog(true);
}

QDialog* RolesPage::askEditUser() {
  if (!userJson(user_).is_object() || !canManageUsers() || switching_ || !deps_.rest) return nullptr;
  return userDialog(false);
}

QDialog* RolesPage::userDialog(bool create) {
  const json u = create ? json::object() : userJson(user_);
  QHBoxLayout* head = nullptr;
  QDialog* dlg = makeDialog(QStringLiteral("S12-01-user"),
                            create ? QStringLiteral("사용자 추가")
                                   : QStringLiteral("사용자 편집 · %1 (%2)").arg(jstr(u, "display_name"), jstr(u, "username")),
                            kAccountDialog, &head);
  addClose(dlg, head, QStringLiteral("S12-01-user-close"));
  QVBoxLayout* body = dialogBody(dlg);
  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(m::kSpaceMd + 2);
  grid->setVerticalSpacing(m::kSpaceMd);
  grid->setColumnMinimumWidth(0, kLabelColumn);
  auto* name = new QLineEdit(jstr(u, "display_name"), dlg);
  name->setObjectName(QStringLiteral("S12-01-user-name"));
  name->setAccessibleName(QStringLiteral("이름"));
  grid->addWidget(mutLabel(QStringLiteral("이름"), dlg), 0, 0);
  grid->addWidget(name, 0, 1);
  auto* uid = new QLineEdit(jstr(u, "username"), dlg);
  uid->setObjectName(QStringLiteral("S12-01-user-id"));
  uid->setAccessibleName(QStringLiteral("ID"));
  uid->setFont(ui::monoFont(m::kTextBody));
  uid->setReadOnly(!create);
  grid->addWidget(mutLabel(QStringLiteral("ID"), dlg), 1, 0);
  grid->addWidget(uid, 1, 1);
  grid->addWidget(mutLabel(QStringLiteral("프로파일"), dlg), 2, 0, Qt::AlignTop);
  auto* roles_box = new QVBoxLayout;
  roles_box->setSpacing(m::kSpaceXs);
  QList<QCheckBox*> boxes;
  const QStringList have = rolesOf(u);
  QString auditor_id;
  for (const json& r : roles_.is_array() ? roles_ : json::array()) {
    const RoleDraft d = roleFromJson(r);
    auto* c = new QCheckBox(d.name, dlg);
    c->setObjectName(QStringLiteral("S12-01-user-role-%1").arg(d.id));
    c->setProperty("roleId", d.id);
    c->setChecked(have.contains(d.id));
    if (d.isAuditor()) auditor_id = d.id;
    roles_box->addWidget(c);
    boxes << c;
  }
  grid->addLayout(roles_box, 2, 1);
  QCheckBox* enabled = nullptr;
  if (!create) {
    enabled = new QCheckBox(QStringLiteral("활성"), dlg);
    enabled->setObjectName(QStringLiteral("S12-01-user-enabled"));
    enabled->setChecked(jbool(u, "enabled", true));
    grid->addWidget(enabled, 3, 1);
  }
  grid->setColumnStretch(1, 1);
  body->addLayout(grid);
  if (create)
    body->addWidget(mutLabel(QStringLiteral("임시 비밀번호를 만들어 한 번만 보여 줍니다 · 첫 로그인 때 변경"), dlg));
  auto* error = new StatusMark(QStringLiteral("S12-01-user-error"), dlg);
  error->hide();
  body->addWidget(error);
  QHBoxLayout* foot = dialogFoot(dlg);
  auto* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), dlg);
  cancel->setObjectName(QStringLiteral("S12-01-user-cancel"));
  connect(cancel, &QPushButton::clicked, dlg, &QDialog::reject);
  foot->addWidget(cancel);
  auto* go = ui::kit::primaryButton(create ? QStringLiteral("추가") : QStringLiteral("저장"), dlg);
  go->setObjectName(QStringLiteral("S12-01-user-go"));
  foot->addWidget(go);

  // 감사자 프로파일은 다른 프로파일이 없는 계정에만(직무 분리) — 함께 고를 수 없게 비활성 + 툴팁
  auto refresh = [boxes, auditor_id, name, uid, go] {
    bool auditor = false, others = false;
    for (QCheckBox* c : boxes) {
      if (!c->isChecked()) continue;
      (c->property("roleId").toString() == auditor_id ? auditor : others) = true;
    }
    for (QCheckBox* c : boxes) {
      const bool is_auditor = c->property("roleId").toString() == auditor_id;
      const bool block = !c->isChecked() && (is_auditor ? others : auditor);
      c->setEnabled(!block);
      c->setToolTip(block ? QStringLiteral("감사자 프로파일은 다른 프로파일과 함께 줄 수 없습니다(직무 분리)") : QString());
    }
    const bool ok = !name->text().trimmed().isEmpty() && !uid->text().trimmed().isEmpty() && (auditor || others);
    go->setEnabled(ok);
    go->setToolTip(ok ? QString() : QStringLiteral("이름 · ID · 프로파일이 있어야 합니다"));
  };
  for (QCheckBox* c : boxes) connect(c, &QCheckBox::toggled, dlg, refresh);
  connect(name, &QLineEdit::textChanged, dlg, refresh);
  connect(uid, &QLineEdit::textChanged, dlg, refresh);
  refresh();

  QPointer<RolesPage> self(this);
  QPointer<QDialog> guard(dlg);
  const QString id = jstr(u, "id");
  connect(go, &QPushButton::clicked, dlg, [self, guard, create, id, name, uid, boxes, enabled, error, go] {
    if (!self || !guard) return;
    json roles = json::array();
    for (QCheckBox* c : boxes)
      if (c->isChecked()) roles.push_back(ss(c->property("roleId").toString()));
    json payload = {{"display_name", ss(name->text().trimmed())}, {"roles", roles}};
    const QString username = uid->text().trimmed();
    QString temp;
    if (create) {
      temp = makeTempPassword();
      payload["username"] = ss(username);
      payload["password"] = ss(temp);
    } else if (enabled) {
      payload["enabled"] = enabled->isChecked();
    }
    go->setEnabled(false);
    auto done = [self, guard, create, username, temp, error, go](net::ApiResult r) {
      if (!self) return;
      if (!r.ok) {
        if (!guard) return emit self->notice(QStringLiteral("사용자 저장 실패 — %1").arg(failReason(r)));
        error->set(Sym::Bad, r.error.code == QLatin1String("conflict") ? QStringLiteral("이미 있는 ID 입니다") : failReason(r), Tone::Bad);
        error->show();
        go->setEnabled(true);
        return;
      }
      if (guard) guard->accept();
      if (create && r.body.is_object() && !jstr(r.body, "id").isEmpty()) self->user_ = jstr(r.body, "id");  // 만든 계정을 고른다
      self->setNotice(QStringLiteral("%1 %2 · 감사 기록").arg(username, create ? QStringLiteral("추가") : QStringLiteral("변경")));
      self->reload();
      if (create) self->showTempPassword(username, temp);
    };
    if (create) self->deps_.rest->post(kUsers, payload, done);
    else self->deps_.rest->put(kUsers + QLatin1Char('/') + id, payload, done);
  });
  dlg->open();
  return dlg;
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

QString RolesPage::rolesText(const json& user) const {
  QStringList names;
  for (const QString& r : rolesOf(user)) names << roleName(r);
  return names.isEmpty() ? QStringLiteral("프로파일 없음") : names.join(QStringLiteral(" + "));
}

int RolesPage::usersWithRole(const QString& id) const {
  return static_cast<int>(std::count_if(users_.begin(), users_.end(), [&](const json& u) { return rolesOf(u).contains(id); }));
}

}  // namespace nvr::client::screens::roles
