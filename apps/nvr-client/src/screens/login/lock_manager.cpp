#include "screens/login/lock_manager.h"

#include <QAction>
#include <QApplication>
#include <QDateTime>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSysInfo>
#include <QTimer>

#include "actions/action_registry.h"
#include "app/login_dialog.h"
#include "common/json_util.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/login/login_screen.h"
#include "screens/screen_host.h"
#include "ui/app_bar.h"
#include "ui/help_button.h"
#include "ui/icons.h"
#include "ui/kit/buttons.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/main_window.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::login {

namespace m = ui::metrics;

namespace {

const QString kUnlockEndpoint = QStringLiteral("POST /api/v1/auth/unlock");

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
    : QObject(parent), ctx_(ctx), idle_(new QTimer(this)) {
  idle_->setSingleShot(true);
  connect(idle_, &QTimer::timeout, this, [this] {
    if (!isLocked() && ctx_.session && ctx_.session->state() == net::SessionManager::State::Online) lockByPolicy();
  });
  setIdleInterval(idleLockMinutes() * 60 * 1000);
  qApp->installEventFilter(this);

  if (ScreenHost* host = ctx_.host) {
    host->registerIntent(QStringLiteral("lock.screen"), [this](const QVariantMap&) { lockScreen(); });
    host->registerIntent(QStringLiteral("lock.console"), [this](const QVariantMap&) { lockConsole(); });
  }
  if (actions::ActionRegistry* reg = ctx_.actions) {
    QAction* a = reg->add({QStringLiteral("app.lock"), QStringLiteral("세션 잠금"), QKeySequence(QStringLiteral("Ctrl+Alt+L")),
                           actions::Scope::Global});
    connect(a, &QAction::triggered, this, &LockManager::lockByPolicy);
    if (ctx_.host) ctx_.host->addMenuAction(QStringLiteral("파일"), QStringLiteral("app.lock"));
  }
  if (ctx_.session) {
    connect(ctx_.session, &net::SessionManager::loggedIn, this, &LockManager::onLoggedIn);
    // 이 모듈은 첫 로그인 신호 안에서 설치된다 — 그 로그인의 변경 단계는 여기서 본다
    if (ctx_.session->state() == net::SessionManager::State::Online) onLoggedIn();
  }
}

LockManager::~LockManager() {
  qApp->removeEventFilter(this);
  delete overlay_;
}

void LockManager::onLoggedIn() {
  const QString password = takeLoginPassword();
  if (ctx_.session->loginInfo().must_change_password) showPasswordChange(password);
}

void LockManager::setIdleInterval(int ms) {
  idle_->setInterval(qMax(0, ms));
  if (ms > 0 && !isLocked())
    idle_->start();
  else
    idle_->stop();
}

int LockManager::idleInterval() const { return idle_->interval(); }

void LockManager::lockByPolicy() { lockMode() == LockMode::Console ? lockConsole() : lockScreen(); }

LoginScreen* LockManager::coverWithLoginScreen() {
  clear();
  auto* s = new LoginScreen(ctx_.host ? ctx_.host->overlayParent() : nullptr);
  return s;
}

void LockManager::lockScreen() {
  if (kind_ == Kind::Screen || kind_ == Kind::ChangePassword) return;
  locked_since_us_ = nowUs();
  LoginScreen* s = coverWithLoginScreen();
  s->setMode(LoginScreen::Mode::ScreenLock);
  s->setLockInfo(ctx_.session ? qs(ctx_.session->loginInfo().user.username) : QString(), locked_since_us_);
  connect(s, &LoginScreen::unlockRequested, this, [this, s] {
    s->setUnlockBusy(true);
    requestUnlock(s->unlockPassword(), [this, s = QPointer<LoginScreen>(s)](const QString& error, bool pending) {
      if (!s) return;
      s->setUnlockBusy(false);
      if (pending) return s->unlockState()->showServerPending({kUnlockEndpoint});
      if (!error.isEmpty()) {
        s->clearUnlockPassword();
        return s->setUnlockError(error);
      }
      clear();
    });
  });
  connect(s, &LoginScreen::logoutRequested, this, &LockManager::signInAgain);
  setKind(Kind::Screen, s);
}

void LockManager::lockConsole() {
  if (isLocked()) return;
  locked_since_us_ = nowUs();
  clear();
  setKind(Kind::Console, buildConsoleBar());
}

void LockManager::showPasswordChange(const QString& current_password) {
  change_old_ = current_password;
  LoginScreen* s = coverWithLoginScreen();
  s->setMode(LoginScreen::Mode::ChangePassword);
  s->setChangeUser(ctx_.session ? qs(ctx_.session->loginInfo().user.username) : QString());
  connect(s, &LoginScreen::changeRequested, this, &LockManager::submitChange);
  connect(s, &LoginScreen::changeCancelled, this, &LockManager::signInAgain);
  setKind(Kind::ChangePassword, s);
}

void LockManager::submitChange() {
  auto* s = qobject_cast<LoginScreen*>(overlay_.data());
  if (!s || !ctx_.rest) return;
  const QString fresh = s->newPassword();
  s->setChangeBusy(true);
  s->setChangeError({});
  const nlohmann::json body{{"old_password", ss(change_old_)}, {"new_password", ss(fresh)}};
  ctx_.rest->post(QStringLiteral("/api/v1/auth/password"), body, [this, s = QPointer<LoginScreen>(s), fresh](net::ApiResult r) {
    if (!s) return;
    s->setChangeBusy(false);
    if (!r.ok) {
      const ui::kit::Probe p = ui::kit::classifyProbe(r);
      if (p == ui::kit::Probe::ServerPending)
        return s->setChangeError(QStringLiteral("서버 준비 중 — POST /api/v1/auth/password 가 아직 없습니다"));
      // 400 = 규칙 위반 · 403 = 현재 비밀번호 틀림(서버 문장 그대로) · 연결 실패
      return s->setChangeError(r.error.http_status == 0 ? QStringLiteral("서버에 연결할 수 없습니다. 다시 시도하세요")
                                                        : r.error.message);
    }
    // 세션이 기억한 자격 증명(장애 조치 재로그인용)을 새 비밀번호로 바꾸려고 같은 노드에 다시 로그인한다
    const QString user = qs(ctx_.session->loginInfo().user.username);
    const QString url = ctx_.session->activeUrl().toString();
    change_old_.fill(QChar(0));
    change_old_.clear();
    clear();
    ctx_.session->login({url}, user, fresh);
  });
}

QWidget* LockManager::buildConsoleBar() {
  QWidget* parent = ctx_.host ? ctx_.host->overlayParent() : nullptr;
  auto* bar = new QWidget(parent);
  bar->setObjectName(QStringLiteral("S1-18"));
  bar->setAttribute(Qt::WA_StyledBackground);
  bar->setAccessibleName(QStringLiteral("조작 잠김"));
  ui::kit::setThemedStyle(bar, QStringLiteral("#S1-18 { background: {{acb}}; border-bottom: 1px solid {{ac}}; }"
                                              " #S1-18 QLabel { color: {{act}}; }"
                                              " #S1-18 QLabel[tone=\"err\"] { color: {{rect}}; }"));
  auto* box = new QHBoxLayout(bar);
  box->setContentsMargins(m::kSpaceLg, m::kSpaceSm, m::kSpaceLg, m::kSpaceSm);
  box->setSpacing(m::kSpaceMd + 2);
  auto* icon = new QLabel(bar);
  icon->setFixedSize(m::kIcon, m::kIcon);
  auto paintIcon = [icon] {
    icon->setPixmap(ui::iconPixmap(QStringLiteral("lock"), m::kIcon, ui::ThemeManager::instance().color(u"act"),
                                   icon->devicePixelRatioF()));
    icon->setVisible(!icon->pixmap().isNull());  // res/icons/lock.svg 가 없으면 빈칸을 두지 않는다
  };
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
      QStringLiteral("조작 잠금"),
      QStringLiteral("관제석은 영상 · 알람을 그대로 보여 주고 조작만 막습니다. 해제하려면 비밀번호를 다시 입력합니다."),
      QStringLiteral("유휴 시간(관제석별 설정, 기본 30분)이나 Ctrl+Alt+L 로 잠깁니다. 사무실 PC 는 화면 잠금으로 동작합니다. "
                     "잠긴 동안에도 심각 알람의 소리 · 요약은 그대로 나옵니다. 잠금 · 해제는 감사 로그에 남습니다."),
      bar));
  box->addStretch(1);

  auto* error = new QLabel(bar);
  error->setObjectName(QStringLiteral("S1-18-error"));
  error->setProperty("tone", QStringLiteral("err"));
  error->setFont(ui::uiFont(m::kTextSm));
  error->hide();
  box->addWidget(error);
  // 서버에 해제 기능이 없을 때: 상태 + 필요한 엔드포인트(? 도움말) + 다시 로그인으로 빠져나갈 길
  auto* pending = new QWidget(bar);
  pending->setObjectName(QStringLiteral("S1-18-pending"));
  auto* pbox = new QHBoxLayout(pending);
  pbox->setContentsMargins(0, 0, 0, 0);
  pbox->setSpacing(m::kSpaceSm);
  pbox->addWidget(new QLabel(QStringLiteral("서버 준비 중"), pending));
  pbox->addWidget(new ui::HelpButton(QStringLiteral("서버 준비 중"),
                                     QStringLiteral("이 화면이 기다리는 서버 기능:\n") + kUnlockEndpoint, {}, pending));
  QPushButton* relogin = ui::kit::secondaryButton(QStringLiteral("다시 로그인"), pending);
  relogin->setObjectName(QStringLiteral("S1-18-relogin"));
  pbox->addWidget(relogin);
  pending->hide();
  box->addWidget(pending);

  QPushButton* open = ui::kit::primaryButton(QStringLiteral("잠금 해제"), bar);
  open->setObjectName(QStringLiteral("S1-18-open"));
  auto* password = new QLineEdit(bar);
  password->setObjectName(QStringLiteral("S1-18-password"));
  password->setEchoMode(QLineEdit::Password);
  password->setPlaceholderText(QStringLiteral("비밀번호"));
  password->setAccessibleName(QStringLiteral("비밀번호"));
  password->setFixedWidth(180);
  QPushButton* cancel = ui::kit::ghostButton(QStringLiteral("취소"), bar);
  cancel->setObjectName(QStringLiteral("S1-18-cancel"));
  QPushButton* unlock = ui::kit::primaryButton(QStringLiteral("해제"), bar);
  unlock->setObjectName(QStringLiteral("S1-18-unlock"));
  for (QWidget* w : {static_cast<QWidget*>(open), static_cast<QWidget*>(password), static_cast<QWidget*>(cancel),
                     static_cast<QWidget*>(unlock)})
    box->addWidget(w);
  auto showForm = [=](bool on) {
    open->setVisible(!on);
    password->setVisible(on);
    cancel->setVisible(on);
    unlock->setVisible(on);
    error->hide();
    password->clear();
    if (on) password->setFocus();
  };
  showForm(false);
  connect(open, &QPushButton::clicked, bar, [=] { showForm(true); });
  connect(cancel, &QPushButton::clicked, bar, [=] { showForm(false); });
  auto submit = [this, bar, password, unlock, error, pending, open, cancel] {
    if (password->text().isEmpty() || !unlock->isEnabled()) return;
    unlock->setEnabled(false);
    requestUnlock(password->text(), [=, this, alive = QPointer<QWidget>(bar)](const QString& message, bool server_pending) {
      if (!alive) return;
      unlock->setEnabled(true);
      password->clear();
      if (server_pending) {
        for (QWidget* w : {static_cast<QWidget*>(open), static_cast<QWidget*>(password), static_cast<QWidget*>(cancel),
                           static_cast<QWidget*>(unlock), static_cast<QWidget*>(error)})
          w->hide();
        pending->show();
        bar->setProperty("screenState", ui::kit::ScreenState::stateId(ui::kit::ScreenState::State::ServerPending));
        return;
      }
      if (!message.isEmpty()) {
        error->setText(QStringLiteral("✕ ") + message);
        return error->show();
      }
      clear();
    });
  };
  connect(unlock, &QPushButton::clicked, bar, submit);
  connect(password, &QLineEdit::returnPressed, bar, submit);
  connect(relogin, &QPushButton::clicked, this, &LockManager::signInAgain);
  return bar;
}

void LockManager::requestUnlock(const QString& password, std::function<void(const QString&, bool)> done) {
  if (!ctx_.rest) return done(QStringLiteral("서버에 연결할 수 없습니다. 다시 시도하세요"), false);
  ctx_.rest->post(QStringLiteral("/api/v1/auth/unlock"), {{"password", ss(password)}},
                  [self = QPointer<LockManager>(this), done](net::ApiResult r) {
                    if (!self) return;
                    if (r.ok) return done({}, false);
                    switch (ui::kit::classifyProbe(r)) {
                      case ui::kit::Probe::ServerPending:
                        return done({}, true);
                      case ui::kit::Probe::Error:
                        if (r.error.http_status == 0)
                          return done(QStringLiteral("서버에 연결할 수 없습니다. 다시 시도하세요"), false);
                        break;
                      default:
                        break;
                    }
                    // 401 · 403 = 비밀번호가 틀림, 423 = 계정 잠김
                    const LoginFailure f = classifyLoginFailure(r.error.http_status, r.body, r.error.message);
                    if (f.kind == LoginFailure::Kind::Locked) return done(QStringLiteral("계정 잠김 — 잠시 뒤 다시 시도하세요"), false);
                    if (r.error.http_status == 401 || r.error.http_status == 403)
                      return done(badCredentialsText(f.remaining).mid(2), false);
                    done(r.error.message, false);
                  });
}

void LockManager::signInAgain() {
  QWidget* parent = overlay_ ? overlay_.data() : (ctx_.host ? ctx_.host->overlayParent() : nullptr);
  QStringList servers;
  if (ctx_.session && !ctx_.session->activeUrl().isEmpty()) servers << ctx_.session->activeUrl().toString();
  if (servers.isEmpty() && !recentServers().isEmpty()) servers = app::splitServers(recentServers().first());
  if (ctx_.session) ctx_.session->logout();
  change_old_.fill(QChar(0));
  change_old_.clear();
  // 대화 상자를 덮개의 자식으로 두어야 덮개 밖 입력을 버리는 동안에도 입력을 받는다
  auto* dialog = new app::LoginDialog(parent);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setServers(servers);
  connect(dialog, &QDialog::accepted, this, [this, dialog] {
    const QStringList s = dialog->servers();
    const QString user = dialog->user(), password = dialog->password();
    clear();
    if (ctx_.session) ctx_.session->login(s, user, password);
  });
  connect(dialog, &QDialog::rejected, qApp, &QApplication::quit);
  dialog->open();
}

void LockManager::setKind(Kind kind, QWidget* overlay) {
  kind_ = kind;
  overlay_ = overlay;
  if (overlay_) {
    placeOverlay();
    overlay_->show();
    overlay_->raise();
    if (auto* s = qobject_cast<LoginScreen*>(overlay_.data())) s->focusFirst();
  }
  if (kind == Kind::None)
    setIdleInterval(idle_->interval());
  else
    idle_->stop();
  emit lockChanged(kind);
}

void LockManager::clear() {
  if (overlay_) overlay_->deleteLater();
  overlay_ = nullptr;
  if (kind_ != Kind::None) setKind(Kind::None, nullptr);
}

void LockManager::placeOverlay() {
  if (!overlay_ || !overlay_->parentWidget()) return;
  QWidget* host = overlay_->parentWidget();
  if (kind_ != Kind::Console) return overlay_->setGeometry(host->rect());
  // 조작 잠금 띠는 AppBar 바로 아래 — 영상 · 알람을 가리지 않게 한 줄만 덮는다
  int top = 0;
  if (ctx_.window && ctx_.window->appBar() && ctx_.window->appBar()->isVisible())
    top = ctx_.window->appBar()->mapTo(host, QPoint(0, ctx_.window->appBar()->height())).y();
  overlay_->setGeometry(0, top, host->width(), qMax(overlay_->sizeHint().height(), m::kControl + 2 * m::kSpaceXs));
}

bool LockManager::insideOverlay(QObject* o) const {
  // 창이 다른 위젯(도움말 팝업 · 덮개에서 띄운 대화 상자)도 부모를 따라가 덮개에 닿으면 안이다
  for (auto* w = qobject_cast<QWidget*>(o); w; w = w->parentWidget())
    if (w == overlay_) return true;
  return false;
}

bool LockManager::eventFilter(QObject* watched, QEvent* event) {
  const QEvent::Type t = event->type();
  if (!isLocked()) {
    if (isActivity(t) && idle_->interval() > 0) idle_->start();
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
  if (isBlockedInput(t) && watched->isWidgetType() && !insideOverlay(watched)) return true;
  return false;
}

}  // namespace nvr::client::screens::login
