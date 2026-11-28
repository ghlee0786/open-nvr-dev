#include "screens/login/lock_manager.h"

#include <QAction>
#include <QApplication>
#include <QDateTime>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSysInfo>
#include <QTimer>
#include <QVBoxLayout>

#include "actions/action_registry.h"
#include "app/login_dialog.h"
#include "common/json_util.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/login/login_rules.h"
#include "screens/login/login_screen.h"
#include "screens/screen_host.h"
#include "ui/app_bar.h"
#include "ui/help_button.h"
#include "ui/icons.h"
#include "ui/kit/buttons.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/style.h"
#include "ui/main_window.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::login {

namespace m = ui::metrics;
using State = net::SessionManager::State;

namespace {

constexpr int kDefaultIdleMs = 30 * 60 * 1000;

qint64 nowUs() { return QDateTime::currentMSecsSinceEpoch() * 1000; }

bool isBlockedInput(QEvent::Type t) {
  switch (t) {
    case QEvent::KeyPress:
    case QEvent::KeyRelease:
    case QEvent::ShortcutOverride:
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::MouseButtonDblClick:
    case QEvent::Wheel:
    case QEvent::ContextMenu:
    case QEvent::DragEnter:
    case QEvent::DragMove:
    case QEvent::Drop:
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TouchEnd:
      return true;
    default:
      return false;
  }
}

bool isActivity(QEvent::Type t) {
  return t == QEvent::KeyPress || t == QEvent::MouseButtonPress || t == QEvent::MouseMove || t == QEvent::Wheel ||
         t == QEvent::TouchBegin;
}

}  // namespace

LockManager::LockManager(const ScreenContext& ctx, QObject* parent)
    : QObject(parent), ctx_(ctx), idle_(new QTimer(this)), auth_(new net::RestClient(this)), activity_later_(new QTimer(this)) {
  setObjectName(QStringLiteral("lockManager"));
  idle_->setSingleShot(true);
  connect(idle_, &QTimer::timeout, this, &LockManager::lockOnIdle);
  activity_later_->setSingleShot(true);
  connect(activity_later_, &QTimer::timeout, this, &LockManager::reportActivity);
  qApp->installEventFilter(this);

  if (ScreenHost* host = ctx_.host) {
    host->registerIntent(QStringLiteral("session.lock"), [this](const QVariantMap&) { lockScreen(); });
    host->registerIntent(QStringLiteral("session.controlLock"), [this](const QVariantMap& args) {
      setControlLock(args.value(QStringLiteral("on"), true).toBool());
    });
  }
  // app.lock(Ctrl+Alt+L)은 기본 동작이다 — 새로 만들지 않고 그 QAction 에 붙인다
  if (ctx_.actions)
    if (QAction* a = ctx_.actions->action(QStringLiteral("app.lock"))) {
      connect(a, &QAction::triggered, this, &LockManager::lockScreen);
      if (ctx_.host) ctx_.host->addMenuAction(QStringLiteral("파일"), QStringLiteral("app.lock"));
    }
  if (ctx_.session) {
    connect(ctx_.session, &net::SessionManager::loggedIn, this, &LockManager::applyIdlePolicy);
    connect(ctx_.session, &net::SessionManager::loggedIn, this, &LockManager::checkPasswordChange);
    connect(ctx_.session, &net::SessionManager::loginFailed, this, [this] {
      known_password_.fill(QChar(0));
      known_password_.clear();
    });
    connect(ctx_.session, &net::SessionManager::stateChanged, this, &LockManager::refreshSwitching);
    connect(ctx_.session, &net::SessionManager::sessionEndedChanged, this, &LockManager::refreshSwitching);
    // 재개가 거절되면(PRD R7.7) 로그인 화면으로 보내지 않고 지금 화면 위 재인증 덮개 — 레이아웃은 그대로(U-046 카드 2a)
    connect(ctx_.session, &net::SessionManager::sessionEndedChanged, this, [this] {
      if (ctx_.session->sessionEnded() && !isLocked()) showScreenCover();
    });
    connect(ctx_.session, &net::SessionManager::lockHinted, this, &LockManager::verifyServerLock);
  }
  applyIdlePolicy();
  // 첫 로그인의 loggedIn 안에서 만들어지면(installScreens) 그 신호는 이미 지나갔다 — 이벤트 루프로 한 번 미뤄 본다
  QTimer::singleShot(0, this, &LockManager::checkPasswordChange);
}

LockManager::~LockManager() {
  qApp->removeEventFilter(this);
  delete overlay_;
}

void LockManager::setIdleIntervalMs(int ms) {
  injected_idle_ms_ = qMax(0, ms);
  applyIdlePolicy();
}

int LockManager::idleIntervalMs() const { return idle_->interval(); }

void LockManager::applyIdlePolicy() {
  int ms = kDefaultIdleMs;
  if (injected_idle_ms_)
    ms = *injected_idle_ms_;
  else if (const std::optional<int> minutes = idleLockMinutesOverride())
    ms = *minutes * 60 * 1000;
  else if (ctx_.session && ctx_.session->loginInfo().session.idle_s > 0)
    ms = ctx_.session->loginInfo().session.idle_s * 1000;
  idle_->setInterval(ms);
  if (ms > 0 && !isLocked())
    idle_->start();
  else
    idle_->stop();
}

void LockManager::lockOnIdle() {
  if (isLocked()) return;
  // 로그인 전 · 장애 조치 중에는 잠그지 않고 다시 센다
  if (!ctx_.session || ctx_.session->state() != State::Online) return idle_->start();
  if (ctx_.session->loginInfo().session.lock_mode == "operation")
    setControlLock(true);
  else
    lockScreen();
}

void LockManager::lockScreen() {
  // 비밀번호 · 이름을 바꾸기 전에는 바꾸는 덮개가 이미 모든 것을 막는다
  if (kind_ == Kind::Screen || kind_ == Kind::Password || kind_ == Kind::Rename) return;
  // 서버 세션도 잠근다(PRD R8.6 — Ctrl+Alt+L = POST /auth/lock). 답은 기다리지 않는다 — 덮개는 바로 덮는다.
  if (ctx_.session && ctx_.session->state() == State::Online) {
    auth_->setBaseUrl(ctx_.session->activeUrl());
    auth_->setToken(ctx_.session->rest()->token());
    auth_->post(QStringLiteral("/api/v1/auth/lock"), nlohmann::json::object(), {});
  }
  showScreenCover();
}

void LockManager::verifyServerLock() {
  if (isLocked() || verifying_ || !ctx_.session || ctx_.session->state() != State::Online) return;
  verifying_ = true;
  auth_->setBaseUrl(ctx_.session->activeUrl());
  auth_->setToken(ctx_.session->rest()->token());
  auth_->get(QStringLiteral("/api/v1/me"), [self = QPointer<LockManager>(this)](net::ApiResult r) {
    if (!self) return;
    self->verifying_ = false;
    if (self->isLocked()) return;
    // 화면 잠금은 REST 를 423 으로 막고, 조작 잠금은 GET 이 되어 session.locked 로 안다(R8.6)
    if (r.status == 423 && r.error.code == QLatin1String("session_locked")) return self->showScreenCover();
    if (!r.ok || !r.body.is_object()) return;
    const auto s = r.body.find("session");
    if (s == r.body.end() || !s->is_object() || s->value("locked", nlohmann::json()) != nlohmann::json(true)) return;
    if (s->value("lock_mode", nlohmann::json()) == nlohmann::json("operation"))
      self->setControlLock(true);
    else
      self->showScreenCover();
  });
}

void LockManager::showScreenCover() {
  if (kind_ == Kind::Screen || kind_ == Kind::Password || kind_ == Kind::Rename) return;
  clear();  // 조작 잠금 중이면 더 강한 화면 잠금으로 바꾼다
  locked_since_us_ = nowUs();
  // 덮개 = 불투명 바탕 "S0-lock" 안에 S0 화면(잠금 단계). 덮개 이름과 S0 화면 이름을 따로 두려고 한 겹 감싼다.
  auto* cover = new QWidget(ctx_.host ? ctx_.host->overlayParent() : nullptr);
  cover->setObjectName(QStringLiteral("S0-lock"));
  cover->setAttribute(Qt::WA_StyledBackground);
  auto* lay = new QVBoxLayout(cover);
  lay->setContentsMargins(0, 0, 0, 0);
  auto* s = new LoginScreen(cover);
  lay->addWidget(s);
  s->setMode(LoginScreen::Mode::Lock);
  s->setLockInfo(ctx_.session ? qs(ctx_.session->loginInfo().user.username) : QString(), locked_since_us_);
  connect(s, &LoginScreen::unlockRequested, this, [this, s] {
    s->setStatus(LoginScreen::Status::Busy);
    requestUnlock(s->unlockPassword(), [this, s = QPointer<LoginScreen>(s)](const QString& error) {
      if (!s) return;
      s->setStatus(LoginScreen::Status::Idle);
      if (!error.isEmpty()) {
        s->setUnlockError(error);
        return s->focusFirst();
      }
      clear();
    });
  });
  connect(s, &LoginScreen::logoutRequested, this, &LockManager::signInAgain);
  screen_ = s;
  setOverlay(Kind::Screen, cover);
}

void LockManager::setControlLock(bool on) {
  if (!on) {
    // 해제는 재인증으로만 — 해제 칸을 열고(openUnlock) 비밀번호 칸으로 데려간다
    if (kind_ == Kind::Control && control_open_) control_open_();
    return;
  }
  if (isLocked()) return;  // 화면 잠금이 이미 더 많이 막는다
  locked_since_us_ = nowUs();
  setOverlay(Kind::Control, buildControlCover());
}

QWidget* LockManager::buildControlCover() {
  // 덮개는 주 창 전체(투명 — 영상 · 알람은 그대로 보이고 누름 · 휠 · 끌어 놓기는 여기서 멈춘다), 띠는 AppBar 아래
  auto* cover = new QWidget(ctx_.host ? ctx_.host->overlayParent() : nullptr);
  cover->setObjectName(QStringLiteral("S1-18"));
  cover->setAccessibleName(QStringLiteral("조작 잠김"));
  auto* bar = new QWidget(cover);
  bar->setObjectName(QStringLiteral("S1-18-bar"));
  bar->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(bar, QStringLiteral("#S1-18-bar { background: {{acb}}; border-bottom: 1px solid {{ac}}; }"
                                              " #S1-18-bar QLabel { color: {{act}}; }"
                                              " #S1-18-bar QLabel[tone=\"err\"] { color: {{rect}}; }"
                                              " #S1-18-bar QLabel[tone=\"warn\"] { color: {{evt}}; }"));
  auto* box = new QHBoxLayout(bar);
  box->setContentsMargins(m::kSpaceLg, m::kSpaceSm, m::kSpaceLg, m::kSpaceSm);
  box->setSpacing(m::kSpaceMd + 2);
  auto* icon = new QLabel(bar);
  icon->setObjectName(QStringLiteral("S1-18-icon"));
  icon->setFixedSize(m::kIcon, m::kIcon);
  auto paintIcon = [icon] {
    icon->setPixmap(ui::iconPixmap(QStringLiteral("lock-simple"), m::kIcon, ui::ThemeManager::instance().color(u"act"),
                                   icon->devicePixelRatioF()));
    icon->setVisible(!icon->pixmap().isNull());  // 아이콘이 없으면 빈칸을 두지 않는다
  };
  bar->setMinimumHeight(m::kMenuBar);
  paintIcon();
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, icon, paintIcon);
  box->addWidget(icon);
  auto* title = new QLabel(QStringLiteral("조작 잠김"), bar);
  title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  box->addWidget(title);
  auto* since = new QLabel(QStringLiteral("관제석 %1 · %2 부터")
                               .arg(QSysInfo::machineHostName(),
                                    QDateTime::fromMSecsSinceEpoch(locked_since_us_ / 1000).toString(QStringLiteral("HH:mm"))),
                           bar);
  since->setObjectName(QStringLiteral("S1-18-since"));
  since->setFont(ui::uiFont(m::kTextSm));
  box->addWidget(since);
  box->addWidget(new ui::HelpButton(
      QStringLiteral("S1-18 조작 잠금"),
      QStringLiteral("관제석은 영상 · 알람을 그대로 보여 주고 조작만 막습니다. 해제하려면 비밀번호를 다시 입력합니다."),
      QStringLiteral("유휴 시간(관제석별 설정, 기본 30분)이나 Ctrl+Alt+L 로 잠깁니다. 사무실 PC 는 화면 잠금(S0)으로 동작합니다. "
                     "잠긴 동안에도 심각 알람의 소리 · 요약은 그대로 나옵니다. 업무처리로 보는 입력 = 알람 확인 · PTZ · 탭 전환 · "
                     "재생. 잠금 · 해제는 감사 로그에 남습니다."),
      bar));
  box->addStretch(1);

  auto* status = new QLabel(bar);
  status->setObjectName(QStringLiteral("S1-18-status"));
  status->setProperty("tone", QStringLiteral("warn"));
  status->setFont(ui::uiFont(m::kTextSm));
  status->hide();
  box->addWidget(status);
  auto* error = new QLabel(bar);
  error->setObjectName(QStringLiteral("S1-18-error"));
  error->setProperty("tone", QStringLiteral("err"));
  error->setFont(ui::uiFont(m::kTextSm));
  error->hide();
  box->addWidget(error);

  // 닫힌 상태: [잠금 해제](주) 하나 — 캔버스 unlockClosed
  QPushButton* open = ui::kit::primaryButton(QStringLiteral("잠금 해제"), bar);
  open->setObjectName(QStringLiteral("S1-18-open"));
  box->addWidget(open);
  // 열린 상태: 비밀번호(180) · [취소](고스트) · [해제](주) — 캔버스 unlockOpen. 그 뒤에 [다른 계정으로 로그인]
  auto* form = new QWidget(bar);
  form->setObjectName(QStringLiteral("S1-18-form"));
  auto* fbox = new QHBoxLayout(form);
  fbox->setContentsMargins(0, 0, 0, 0);
  fbox->setSpacing(m::kSpaceMd + 2);
  auto* password = new QLineEdit(form);
  password->setObjectName(QStringLiteral("S1-18-password"));
  password->setEchoMode(QLineEdit::Password);
  password->setPlaceholderText(QStringLiteral("비밀번호"));
  password->setAccessibleName(QStringLiteral("비밀번호"));
  password->setFixedWidth(180);
  QPushButton* close = ui::kit::ghostButton(QStringLiteral("취소"), form);
  close->setObjectName(QStringLiteral("S1-18-close"));
  QPushButton* unlock = ui::kit::primaryButton(QStringLiteral("해제"), form);
  unlock->setObjectName(QStringLiteral("S1-18-unlock"));
  QPushButton* other = ui::kit::ghostButton(QStringLiteral("다른 계정으로 로그인"), form);
  other->setObjectName(QStringLiteral("S1-18-switch"));
  other->setToolTip(QStringLiteral("지금 세션을 끝내고 다른 계정으로 로그인합니다"));
  fbox->addWidget(password);
  fbox->addWidget(close);
  fbox->addWidget(unlock);
  fbox->addSpacing(m::kSpaceXl);
  fbox->addWidget(other);
  form->hide();
  box->addWidget(form);
  // 세션 끝내기 확인 줄(위험 동작 2차 확인 — 덮개 안이라 띠 안에 둔다)
  auto* confirm = new QWidget(bar);
  confirm->setObjectName(QStringLiteral("S1-18-confirm"));
  auto* cbox = new QHBoxLayout(confirm);
  cbox->setContentsMargins(0, 0, 0, 0);
  cbox->setSpacing(m::kSpaceSm);
  auto* ask = new QLabel(QStringLiteral("▲ 지금 세션을 끝낼까요?"), confirm);
  ask->setProperty("tone", QStringLiteral("warn"));
  cbox->addWidget(ask);
  QPushButton* cancel = ui::kit::ghostButton(QStringLiteral("취소"), confirm);
  cancel->setObjectName(QStringLiteral("S1-18-cancel"));
  QPushButton* logout = ui::kit::secondaryButton(QStringLiteral("로그아웃"), confirm);
  logout->setObjectName(QStringLiteral("S1-18-logout"));
  cbox->addWidget(cancel);
  cbox->addWidget(logout);
  confirm->hide();
  box->addWidget(confirm);

  // openUnlock · closeUnlock
  auto openForm = [this, open, form, confirm, password] {
    confirm->hide();
    open->hide();
    form->show();
    password->setFocus();
    placeOverlay();
  };
  auto closeForm = [this, open, form, password, error, status] {
    password->clear();
    error->hide();
    status->hide();
    form->hide();
    open->show();
    open->setFocus();
    placeOverlay();
  };
  connect(open, &QPushButton::clicked, bar, openForm);
  connect(close, &QPushButton::clicked, bar, closeForm);
  control_open_ = openForm;
  // switchStart · switchCancel · toSignin
  connect(other, &QPushButton::clicked, bar, [form, confirm, error] {
    form->hide();
    error->hide();
    confirm->show();
  });
  connect(cancel, &QPushButton::clicked, bar, openForm);
  connect(logout, &QPushButton::clicked, this, &LockManager::signInAgain);
  // doUnlock — 서버가 비밀번호를 확인해야 풀린다
  auto submit = [this, password, unlock, error, status] {
    if (password->text().isEmpty() || !unlock->isEnabled()) return;
    unlock->setEnabled(false);
    status->setText(QStringLiteral("비밀번호 확인 중…"));
    status->show();
    requestUnlock(password->text(), [this, alive = QPointer<QWidget>(password), password, unlock, error, status](
                                        const QString& message) {
      if (!alive) return;
      unlock->setEnabled(true);
      status->hide();
      password->clear();
      if (message.isEmpty()) return clear();
      error->setText(QStringLiteral("✕ ") + message);
      error->show();
      password->setFocus();
    });
  };
  connect(unlock, &QPushButton::clicked, bar, submit);
  connect(password, &QLineEdit::returnPressed, bar, submit);
  connect(password, &QLineEdit::textEdited, error, &QWidget::hide);
  control_password_ = password;
  control_unlock_ = unlock;
  control_status_ = status;
  return cover;
}

void LockManager::requestUnlock(const QString& password, std::function<void(const QString&)> done) {
  if (ctx_.session && ctx_.session->state() == State::LoggedOut)
    return done(QStringLiteral("세션이 끝났습니다. 다른 계정으로 로그인하세요"));
  if (ctx_.session && ctx_.session->sessionEnded()) {
    // 잠긴 동안 세션이 끝났다 — 입력한 비밀번호로 새로 로그인한다
    ctx_.session->unlockWithLogin(password, [self = QPointer<LockManager>(this), done](net::ApiError e) {
      if (!self) return;
      if (e.code.isEmpty()) return done({});
      if (e.http_status == 0) return done(QStringLiteral("서버에 연결할 수 없습니다. 다시 시도하세요"));
      if (e.code == QLatin1String("session_exists"))
        return done(self->ctx_.session && self->ctx_.session->sessionEnded()
                        ? QStringLiteral("다른 곳에서 같은 계정으로 로그인했습니다. [다른 계정으로 로그인] 에서 그 세션을 끊고 들어가세요")
                        : QStringLiteral("이전 세션이 아직 살아 있어 다시 잇는 중입니다. 잠시 뒤 다시 푸세요"));
      const LoginFailure f = classifyFailure(e.http_status, e.code, e.message, nlohmann::json::object());
      done(f.kind == LoginFailure::Kind::BadCredentials ? badCredentialsText(f.remaining).mid(2) : e.message);
    });
    return;
  }
  if (!ctx_.session || ctx_.session->state() != State::Online)
    return done(QStringLiteral("서버에 연결되어 있지 않습니다. 연결되면 다시 시도하세요"));
  auth_->setBaseUrl(ctx_.session->activeUrl());
  auth_->setToken(ctx_.session->rest()->token());
  auth_->post(QStringLiteral("/api/v1/auth/unlock"), {{"password", ss(password)}},
              [self = QPointer<LockManager>(this), done](net::ApiResult r) {
                if (!self) return;
                if (r.ok) {
                  if (self->ctx_.session) self->ctx_.session->notifyUnlocked();
                  return done({});
                }
                if (ui::kit::classifyProbe(r) == ui::kit::Probe::ServerPending)
                  return done(QStringLiteral("서버 준비 중 — POST /api/v1/auth/unlock 이 없습니다. 다른 계정으로 로그인하세요"));
                if (r.error.http_status == 0) return done(QStringLiteral("서버에 연결할 수 없습니다. 다시 시도하세요"));
                // 401 unauthorized = 세션 자체가 끝났다(계정 잠김 · 강제 종료) — 비밀번호 문제가 아니다
                if (r.error.code == QLatin1String("unauthorized"))
                  return done(QStringLiteral("세션이 끝났습니다. 다른 계정으로 로그인하세요"));
                const LoginFailure f = classifyFailure(r.error.http_status, r.error.code, r.error.message, r.body);
                if (f.kind == LoginFailure::Kind::BadCredentials) return done(badCredentialsText(f.remaining).mid(2));
                if (f.kind == LoginFailure::Kind::Locked)
                  return done(f.locked_until_us > 0
                                  ? QStringLiteral("계정 잠김 · %1 에 풀림")
                                        .arg(QDateTime::fromMSecsSinceEpoch(f.locked_until_us / 1000).toString(QStringLiteral("HH:mm")))
                                  : QStringLiteral("계정 잠김 · 잠시 뒤 다시 시도하세요"));
                done(r.error.message);
              });
}

void LockManager::checkPasswordChange() {
  if (!ctx_.session || ctx_.session->state() != State::Online) return;
  const auto& info = ctx_.session->loginInfo();
  if (info.must_change_password || info.password_expired) return showPasswordChange();
  if (ctx_.session->mustRename()) return showRename();  // 알고 있는 비밀번호는 다시 로그인에 쓴다 — 지우지 않는다
  known_password_.fill(QChar(0));
  known_password_.clear();
}

void LockManager::showPasswordChange() {
  if (kind_ == Kind::Password) return;
  clear();  // 화면 · 조작 잠금보다 앞선다(바꾸기 전에는 아무것도 못 한다)
  const bool forced = !ctx_.session || ctx_.session->loginInfo().must_change_password;
  const bool expired = ctx_.session && ctx_.session->loginInfo().password_expired;
  auto* cover = new QWidget(ctx_.host ? ctx_.host->overlayParent() : nullptr);
  cover->setObjectName(QStringLiteral("S0-change"));
  cover->setAttribute(Qt::WA_StyledBackground);
  auto* lay = new QVBoxLayout(cover);
  lay->setContentsMargins(0, 0, 0, 0);
  auto* s = new LoginScreen(cover);
  lay->addWidget(s);
  s->setMode(LoginScreen::Mode::Change);
  const QString user = ctx_.session ? qs(ctx_.session->loginInfo().user.username) : QString();
  // 사용자 줄(캔버스 "kim.operator · 마지막 변경 94일 전") — 마지막 변경 시각은 GET /me 의 password_changed_us 로 받는다.
  // 로그인 응답에는 없고(PRD R12.2) /me 는 변경 전에도 열려 있다(R8.5). 못 받으면 "마지막 변경 90일 넘음".
  const bool temporary = forced && !expired;
  s->setChangeInfo(user, changeNote(temporary, 0, nowUs()), known_password_.isEmpty(), forced);
  if (!temporary && ctx_.session && ctx_.session->state() == State::Online) {
    auth_->setBaseUrl(ctx_.session->activeUrl());
    auth_->setToken(ctx_.session->rest()->token());
    auth_->get(QStringLiteral("/api/v1/me"), [s = QPointer<LoginScreen>(s)](net::ApiResult r) {
      if (!s || !r.ok || !r.body.is_object()) return;
      const nlohmann::json* at = nullptr;
      if (auto it = r.body.find("password_changed_us"); it != r.body.end()) at = &*it;
      if (auto u = r.body.find("user"); !at && u != r.body.end() && u->is_object())
        if (auto it = u->find("password_changed_us"); it != u->end()) at = &*it;
      if (at && at->is_number_integer()) s->setChangeNote(changeNote(false, at->get<qint64>(), nowUs()));
    });
  }
  connect(s, &LoginScreen::changeRequested, this, &LockManager::submitPasswordChange);
  // toSignin — 강제 변경이면 이 세션으로는 아무것도 못 하므로 로그인으로, 만료 알림이면 이번에는 넘어간다
  connect(s, &LoginScreen::changeCancelled, this, [this, forced] {
    known_password_.fill(QChar(0));
    known_password_.clear();
    if (forced) return signInAgain();
    clear();
  });
  screen_ = s;
  setOverlay(Kind::Password, cover);
}

void LockManager::submitPasswordChange() {
  QPointer<LoginScreen> s = screen_;
  if (!s || kind_ != Kind::Password || !ctx_.session) return;
  if (ctx_.session->state() != State::Online)
    return s->setChangeError(QStringLiteral("서버에 연결되어 있지 않습니다. 연결되면 다시 시도하세요"));
  const QString old_pw = known_password_.isEmpty() ? s->oldPassword() : known_password_;
  const QString new_pw = s->newPassword();
  s->setStatus(LoginScreen::Status::Busy);
  auth_->setBaseUrl(ctx_.session->activeUrl());
  auth_->setToken(ctx_.session->rest()->token());
  auth_->post(
      QStringLiteral("/api/v1/auth/password"), {{"old_password", ss(old_pw)}, {"new_password", ss(new_pw)}},
      [self = QPointer<LockManager>(this), s, new_pw](net::ApiResult r) {
        if (!self || !s) return;
        s->setStatus(LoginScreen::Status::Idle);
        if (!r.ok) {
          if (ui::kit::classifyProbe(r) == ui::kit::Probe::ServerPending)
            return s->setChangeError(QStringLiteral("서버 준비 중 — POST /api/v1/auth/password 가 없습니다"));
          if (r.error.http_status == 0) return s->setChangeError(QStringLiteral("서버에 연결할 수 없습니다. 다시 시도하세요"));
          if (r.error.code == QLatin1String("weak_password"))
            return s->setChangeError(QStringLiteral("비밀번호 규칙에 맞지 않습니다"), violationsOf(r.body));
          const LoginFailure f = classifyFailure(r.error.http_status, r.error.code, r.error.message, r.body);
          if (f.kind == LoginFailure::Kind::BadCredentials) {
            // 기억한 비밀번호가 틀렸으면 더는 믿지 않고 사람에게 묻는다
            self->known_password_.fill(QChar(0));
            self->known_password_.clear();
            return s->setChangeError(QStringLiteral("현재 비밀번호가 맞지 않습니다") +
                                         badCredentialsText(f.remaining).mid(QStringLiteral("✕ 비밀번호가 맞지 않습니다").size()),
                                     {}, true);
          }
          if (f.kind == LoginFailure::Kind::Locked)
            return s->setChangeError(f.locked_until_us > 0
                                         ? QStringLiteral("계정 잠김 · %1 에 풀림")
                                               .arg(QDateTime::fromMSecsSinceEpoch(f.locked_until_us / 1000)
                                                        .toString(QStringLiteral("HH:mm")))
                                         : QStringLiteral("계정 잠김 · 잠시 뒤 다시 시도하세요"));
          return s->setChangeError(r.error.message);
        }
        // 바뀌었다 — 이 세션을 끝내고(서버는 계정당 세션 하나) 새 비밀번호로 다시 로그인해 자격 증명 · 데이터를 새로 받는다
        self->known_password_.fill(QChar(0));
        self->known_password_.clear();
        net::SessionManager* session = self->ctx_.session;
        const QStringList servers{session->activeUrl().toString()};
        const QString user = qs(session->loginInfo().user.username);
        if (self->ctx_.window) self->ctx_.window->showNotice(QStringLiteral("✓ 비밀번호를 바꿨습니다"));
        self->clear();
        self->auth_->post(QStringLiteral("/api/v1/auth/logout"), nlohmann::json::object(),
                          [self, session = QPointer<net::SessionManager>(session), servers, user, new_pw](net::ApiResult) {
                            if (self && session) session->login(servers, user, new_pw);
                          });
      });
}

void LockManager::showRename() {
  if (kind_ == Kind::Rename || kind_ == Kind::Password || !ctx_.session) return;
  clear();  // 화면 · 조작 잠금보다 앞선다
  auto* cover = new QWidget(ctx_.host ? ctx_.host->overlayParent() : nullptr);
  cover->setObjectName(QStringLiteral("S0-rename"));
  cover->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(cover, QStringLiteral("#S0-rename { background: {{bg}}; } #S0-rename-card { background: {{pn}}; }"
                                                " #S0-rename QLabel[tone=\"err\"] { color: {{rect}}; }"));
  auto* outer = new QVBoxLayout(cover);
  outer->addStretch(1);
  auto* card = new QWidget(cover);
  card->setObjectName(QStringLiteral("S0-rename-card"));
  card->setAttribute(Qt::WA_StyledBackground);
  card->setFixedWidth(420);
  auto* v = new QVBoxLayout(card);
  v->setContentsMargins(24, 24, 24, 24);
  v->setSpacing(m::kSpaceSm);
  auto* title = new QLabel(QStringLiteral("계정 이름을 바꿔야 합니다"), card);
  title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  v->addWidget(title);
  const QString user = qs(ctx_.session->loginInfo().user.username);
  // 이름은 서버 글 — 서식으로 해석하지 않는다
  auto* note = new QLabel(QStringLiteral("'%1' 은(는) 이 구성에서 쓸 수 없는 계정 이름입니다(R8.5). 새 이름으로 바꾸면 이 세션을 "
                                         "끝내고 새 이름으로 다시 로그인합니다.")
                              .arg(user),
                          card);
  note->setObjectName(QStringLiteral("S0-rename-note"));
  note->setTextFormat(Qt::PlainText);
  note->setWordWrap(true);
  v->addWidget(note);
  auto* name = new QLineEdit(card);
  name->setObjectName(QStringLiteral("S0-rename-name"));
  name->setPlaceholderText(QStringLiteral("새 계정 이름 — 영문자로 시작하는 3~32자(영문 · 숫자 · . _ -)"));
  name->setMaxLength(32);
  v->addWidget(name);
  auto* pw = new QLineEdit(card);
  pw->setObjectName(QStringLiteral("S0-rename-password"));
  pw->setEchoMode(QLineEdit::Password);
  pw->setPlaceholderText(QStringLiteral("현재 비밀번호 — 새 이름으로 다시 로그인할 때 씁니다"));
  pw->setVisible(known_password_.isEmpty());
  v->addWidget(pw);
  auto* error = new QLabel(card);
  error->setObjectName(QStringLiteral("S0-rename-error"));
  error->setProperty("tone", QStringLiteral("err"));
  error->setTextFormat(Qt::PlainText);
  error->setWordWrap(true);
  error->hide();
  v->addWidget(error);
  auto* row = new QHBoxLayout;
  auto* sw = ui::kit::secondaryButton(QStringLiteral("다른 계정으로 로그인"), card);
  sw->setObjectName(QStringLiteral("S0-rename-switch"));
  connect(sw, &QPushButton::clicked, this, [this] {
    known_password_.fill(QChar(0));
    known_password_.clear();
    signInAgain();
  });
  row->addWidget(sw);
  row->addStretch(1);
  auto* submit = ui::kit::primaryButton(QStringLiteral("이름 바꾸기"), card);
  submit->setObjectName(QStringLiteral("S0-rename-submit"));
  connect(submit, &QPushButton::clicked, this, &LockManager::submitRename);
  connect(name, &QLineEdit::returnPressed, this, &LockManager::submitRename);
  connect(pw, &QLineEdit::returnPressed, this, &LockManager::submitRename);
  row->addWidget(submit);
  v->addLayout(row);
  outer->addWidget(card, 0, Qt::AlignHCenter);
  outer->addStretch(1);
  setOverlay(Kind::Rename, cover);
  name->setFocus();
}

void LockManager::submitRename() {
  if (kind_ != Kind::Rename || !overlay_ || !ctx_.session) return;
  auto* name_edit = overlay_->findChild<QLineEdit*>(QStringLiteral("S0-rename-name"));
  auto* pw_edit = overlay_->findChild<QLineEdit*>(QStringLiteral("S0-rename-password"));
  auto* submit = overlay_->findChild<QPushButton*>(QStringLiteral("S0-rename-submit"));
  QPointer<QLabel> error = overlay_->findChild<QLabel*>(QStringLiteral("S0-rename-error"));
  auto fail = [error](const QString& text) {
    if (!error) return;
    error->setText(QStringLiteral("✕ ") + text);
    error->show();
  };
  const QString name = name_edit->text().trimmed();
  // 서버 규칙(R8.5)의 형식만 먼저 본다 — 금지 이름은 서버가 판정한다
  static const QRegularExpression kName(QStringLiteral("^[A-Za-z][A-Za-z0-9._-]{2,31}$"));
  if (!kName.match(name).hasMatch()) return fail(QStringLiteral("영문자로 시작하는 3~32자(영문 · 숫자 · . _ -)여야 합니다"));
  QString password = pw_edit->isVisibleTo(overlay_) ? pw_edit->text() : known_password_;
  if (password.isEmpty()) return fail(QStringLiteral("현재 비밀번호를 넣으세요 — 새 이름으로 다시 로그인할 때 씁니다"));
  if (ctx_.session->state() != State::Online) return fail(QStringLiteral("서버에 연결되어 있지 않습니다. 연결되면 다시 시도하세요"));
  submit->setEnabled(false);
  ui::kit::setButtonBusy(submit, true);
  auth_->setBaseUrl(ctx_.session->activeUrl());
  auth_->setToken(ctx_.session->rest()->token());
  const QString path = QStringLiteral("/api/v1/users/") + qs(ctx_.session->loginInfo().user.id);
  // 이름만 보낸다(서버가 나머지를 지금 값과 합친다) — 자기 프로파일 · 활성 · 비밀번호는 서버가 막는다
  auth_->put(path, {{"username", ss(name)}},
             [self = QPointer<LockManager>(this), submit = QPointer<QPushButton>(submit), pw_edit = QPointer<QLineEdit>(pw_edit),
              fail, name, password](net::ApiResult r) mutable {
               if (submit) {
                 ui::kit::setButtonBusy(submit, false);
                 submit->setEnabled(true);
               }
               if (!self || self->kind_ != Kind::Rename) return;
               if (!r.ok) {
                 password.fill(QChar(0));
                 const int st = r.error.http_status;
                 if (st == 0) return fail(QStringLiteral("서버에 연결할 수 없습니다. 다시 시도하세요"));
                 if (st == 403)
                   return fail(QStringLiteral("이름을 바꿀 권한이 없습니다 — 관리자에게 이름 변경을 요청하세요"));
                 if (st == 409) return fail(QStringLiteral("이미 있는 이름입니다 — 다른 이름을 고르세요"));
                 if (r.error.code == QLatin1String("reserved_username"))
                   return fail(QStringLiteral("쓸 수 없는 이름입니다(금지 이름) — 다른 이름을 고르세요"));
                 return fail(r.error.message.isEmpty() ? QStringLiteral("이름을 바꾸지 못했습니다 · HTTP %1").arg(st) : r.error.message);
               }
               // 바뀌었다 — 이 세션을 끝내고(서버는 계정당 세션 하나) 새 이름으로 다시 로그인해 403 으로 못 받은 데이터를 새로 받는다
               if (pw_edit) pw_edit->clear();
               self->known_password_.fill(QChar(0));
               self->known_password_.clear();
               net::SessionManager* session = self->ctx_.session;
               const QStringList servers{session->activeUrl().toString()};
               if (self->ctx_.window) self->ctx_.window->showNotice(QStringLiteral("✓ 계정 이름을 바꿨습니다"));
               self->clear();
               self->auth_->post(QStringLiteral("/api/v1/auth/logout"), nlohmann::json::object(),
                                 [self, session = QPointer<net::SessionManager>(session), servers, name, password](net::ApiResult) mutable {
                                   if (self && session) session->login(servers, name, password);
                                   password.fill(QChar(0));
                                 });
             });
}

void LockManager::signInAgain() {
  QWidget* parent = overlay_ ? overlay_.data() : (ctx_.host ? ctx_.host->overlayParent() : nullptr);
  QStringList servers;
  if (ctx_.session && !ctx_.session->activeUrl().isEmpty()) servers << ctx_.session->activeUrl().toString();
  if (servers.isEmpty() && !recentServers().isEmpty()) servers = app::splitServers(recentServers().first());
  if (ctx_.session) ctx_.session->logout();
  // 대화 상자를 덮개의 자식으로 두어야 덮개 밖 입력을 버리는 동안에도 입력을 받는다
  auto* dialog = new app::LoginDialog(parent);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setServers(servers);
  connect(dialog, &QDialog::accepted, this, [this, dialog] {
    const QStringList s = dialog->servers();
    const QString user = dialog->user(), password = dialog->password();
    // 덮개를 먼저 거둔다 — 로그인이 실패하면 주 창 위에 다시 로그인 대화 상자가 뜨는데 덮개가 그 입력을 막지 않게
    clear();
    // 그 계정이 비밀번호를 바꿔야 하면(S0-05) old_password 로 쓴다 — loggedIn 뒤 checkPasswordChange 가 지운다
    known_password_ = password;
    if (ctx_.session) ctx_.session->login(s, user, password);
  });
  connect(dialog, &QDialog::rejected, qApp, &QApplication::quit);
  dialog->open();
}

void LockManager::setOverlay(Kind kind, QWidget* overlay) {
  kind_ = kind;
  overlay_ = overlay;
  if (ctx_.session) ctx_.session->setLocked(kind == Kind::Screen || kind == Kind::Control);
  if (overlay_) {
    placeOverlay();
    overlay_->show();
    overlay_->raise();
    if (screen_ && (kind == Kind::Screen || kind == Kind::Password))
      screen_->focusFirst();
    else if (auto* open = overlay_->findChild<QPushButton*>(QStringLiteral("S1-18-open")))
      open->setFocus();
  }
  refreshSwitching();
  applyIdlePolicy();  // 잠긴 동안 멈추고, 풀리면 처음부터 센다
  emit lockChanged(kind);
}

void LockManager::clear() {
  if (overlay_) overlay_->deleteLater();
  overlay_ = nullptr;
  control_open_ = nullptr;
  if (kind_ != Kind::None) setOverlay(Kind::None, nullptr);
}

void LockManager::placeOverlay() {
  if (!overlay_ || !overlay_->parentWidget()) return;
  QWidget* host = overlay_->parentWidget();
  overlay_->setGeometry(host->rect());
  if (kind_ != Kind::Control) return;
  // 조작 잠금 띠는 AppBar 바로 아래 — 영상 · 알람을 가리지 않게 한 줄만
  int top = 0;
  if (ctx_.window && ctx_.window->appBar() && ctx_.window->appBar()->isVisible())
    top = ctx_.window->appBar()->mapTo(host, QPoint(0, ctx_.window->appBar()->height())).y();
  if (auto* bar = overlay_->findChild<QWidget*>(QStringLiteral("S1-18-bar")))
    bar->setGeometry(0, top, host->width(), bar->sizeHint().height());
}

void LockManager::refreshSwitching() {
  // 장애 조치 중에는 해제를 확인할 서버가 없다 — 서버 전환 중을 보이고 해제를 막는다
  // 잠긴 동안 세션이 끝났으면 풀 때 비밀번호로 로그인하므로 막지 않는다
  const bool switching = ctx_.session && ctx_.session->state() == State::Reconnecting && !ctx_.session->sessionEnded();
  if (screen_ && (kind_ == Kind::Screen || kind_ == Kind::Password) && screen_->status() != LoginScreen::Status::Busy)
    screen_->setStatus(switching ? LoginScreen::Status::Switching : LoginScreen::Status::Idle);
  if (control_status_ && kind_ == Kind::Control) {
    control_status_->setText(QStringLiteral("서버 전환 중…"));
    control_status_->setVisible(switching);
    control_unlock_->setEnabled(!switching);
    // 세션 끝내기 길도 함께 막는다(S0-06 과 같은 규칙 — 서버 전환 중에는 입력을 받지 않는다)
    if (overlay_)
      for (const char* name : {"S1-18-switch", "S1-18-cancel", "S1-18-logout"})
        if (auto* b = overlay_->findChild<QPushButton*>(QString::fromLatin1(name))) b->setEnabled(!switching);
  }
}

bool LockManager::insideOverlay(QObject* o) const {
  // 창이 다른 위젯(도움말 팝업 · 덮개에서 띄운 로그인 대화 상자)도 부모를 따라가 덮개에 닿으면 안이다
  for (auto* w = qobject_cast<QWidget*>(o); w; w = w->parentWidget())
    if (w == overlay_) return true;
  return false;
}

qint64 LockManager::activityDelayMs(std::optional<qint64> sent_ms, qint64 now_ms, qint64 every_ms) {
  return !sent_ms ? 0 : qMax<qint64>(0, *sent_ms + every_ms - now_ms);
}

void LockManager::reportActivity() {
  if (!ctx_.rest || !ctx_.session || ctx_.session->state() != State::Online) return;
  // 간격 안의 입력은 간격 끝에 한 번 보낸다 — 버리면 서버의 유휴(마지막으로 받은 신호부터)가 클라이언트보다 먼저 끝난다
  const qint64 wait = activityDelayMs(activity_sent_.isValid() ? std::optional<qint64>(0) : std::nullopt,
                                      activity_sent_.isValid() ? activity_sent_.elapsed() : 0, activity_every_ms_);
  if (wait > 0) {
    if (!activity_later_->isActive()) activity_later_->start(static_cast<int>(wait));
    return;
  }
  activity_later_->stop();
  activity_sent_.start();
  ctx_.rest->post(QStringLiteral("/api/v1/auth/activity"), nlohmann::json::object(), {});
}

bool LockManager::eventFilter(QObject* watched, QEvent* event) {
  const QEvent::Type t = event->type();
  if (!isLocked()) {
    if (isActivity(t) && watched->isWidgetType()) {
      if (idle_->interval() > 0) idle_->start();
      reportActivity();
    }
    return false;
  }
  if (overlay_ && watched == overlay_->parentWidget() && t == QEvent::Resize) placeOverlay();
  // 덮개 안 입력 칸이 키를 먼저 갖는다 — 아니면 Return 같은 키가 주 창 단축키(타일 최대화 …)로 잡혀 아래에서 버려진다
  if (t == QEvent::ShortcutOverride && watched->isWidgetType() && insideOverlay(watched)) {
    event->accept();
    return true;
  }
  // 단축키는 QAction 으로 가므로 위젯과 상관없이 모두 막는다(잠긴 동안 Ctrl+Alt+L 도 할 일이 없다)
  if (t == QEvent::Shortcut) return true;
  // QWindow 로 가는 입력은 Qt 가 위젯으로 다시 보내므로 위젯 쪽에서만 가른다
  return isBlockedInput(t) && watched->isWidgetType() && !insideOverlay(watched);
}

}  // namespace nvr::client::screens::login
