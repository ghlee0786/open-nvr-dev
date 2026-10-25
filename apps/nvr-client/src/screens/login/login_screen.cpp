#include "screens/login/login_screen.h"

#include <QComboBox>
#include <QDateTime>
#include <QEvent>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include "common/product.h"
#include "ui/help_button.h"
#include "ui/icons.h"
#include "ui/kit/buttons.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::login {

namespace m = ui::metrics;

namespace {

constexpr int kCardWidth = 400;
constexpr int kCardPadding = 32;
constexpr int kBigButton = m::kControl + m::kSpaceLg;  // 카드의 주 버튼(로그인 · 잠금 해제)
constexpr int kInput = m::kControl + m::kSpaceMd;      // 카드 안 입력 칸

// tone: label(tx2 입력 라벨) · muted(tx3) · err(rect) · warn(evt)
QLabel* label(const QString& text, const char* tone, QWidget* parent, int px = m::kTextSm,
              QFont::Weight weight = QFont::Normal) {
  auto* l = new QLabel(text, parent);
  l->setProperty("tone", QString::fromLatin1(tone));
  l->setFont(ui::uiFont(px, weight));
  return l;
}

QLineEdit* input(const QString& object_name, QWidget* parent, bool secret) {
  auto* e = new QLineEdit(parent);
  e->setObjectName(object_name);
  if (secret) e->setEchoMode(QLineEdit::Password);
  return e;
}

// 라벨 위 · 칸 아래 한 묶음. 라벨 줄에 extra(도움말 · Caps Lock)를 잇는다 — nullptr 은 빈칸(뒤는 오른쪽 끝).
QVBoxLayout* fieldColumn(QLabel* title, QWidget* field, std::initializer_list<QWidget*> extra = {}) {
  auto* col = new QVBoxLayout;
  col->setSpacing(m::kSpaceSm);
  auto* head = new QHBoxLayout;
  head->setSpacing(m::kSpaceSm);
  head->addWidget(title);
  bool stretched = false;
  for (QWidget* w : extra) {
    if (w)
      head->addWidget(w);
    else
      head->addStretch(1);
    stretched = stretched || !w;
  }
  if (!stretched) head->addStretch(1);
  col->addLayout(head);
  col->addWidget(field);
  title->setBuddy(field);
  field->setAccessibleName(title->text());
  return col;
}

QPushButton* bigPrimary(const QString& text, const QString& object_name, QWidget* parent) {
  QPushButton* b = ui::kit::primaryButton(text, parent);
  b->setObjectName(object_name);
  b->setProperty("big", true);
  b->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  return b;
}

// 경고 띠(계정 잠김 · 지문 경고 · 세션 끝내기 확인) — 모양은 objectName 으로 QSS 가 준다
QWidget* band(const QString& object_name, const QString& accessible, QWidget* parent) {
  auto* w = new QWidget(parent);
  w->setObjectName(object_name);
  w->setAttribute(Qt::WA_StyledBackground);
  w->setAccessibleName(accessible);
  return w;
}

QString hhmm(qint64 utc_us) {
  return QDateTime::fromMSecsSinceEpoch(utc_us / 1000).toLocalTime().toString(QStringLiteral("HH:mm"));
}

QString hostKey(const QString& url) {
  const QUrl u = QUrl::fromUserInput(url.trimmed());
  return u.host().toLower() + QLatin1Char(':') + QString::number(u.port(-1));
}

}  // namespace

LoginScreen::LoginScreen(QWidget* parent)
    : QWidget(parent), now_us_([] { return QDateTime::currentMSecsSinceEpoch() * 1000; }),
      pages_(new QStackedWidget(this)), countdown_(new QTimer(this)) {
  setObjectName(QStringLiteral("S0"));
  setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(
      this, QStringLiteral("#S0 { background: {{bg}}; }"
                           " #loginCard { background: {{pn}}; border: 1px solid {{ln}}; border-radius: %1px; }"
                           " #loginCard QLineEdit, #loginCard QComboBox { min-height: %2px; }"
                           " #loginCard QComboBox { background: {{bg}}; color: {{tx}}; border: 1px solid {{ln3}};"
                           " border-radius: {{r-md}}; padding: 0 8px; }"
                           " #loginCard QComboBox QLineEdit { border: 0; background: transparent; padding: 0; }"
                           " #loginCard QPushButton[big=\"true\"] { min-height: %3px; }"
                           " #loginLogo { background: {{ac}}; border-radius: {{r-md}}; }"
                           " QLabel[tone=\"label\"] { color: {{tx2}}; } QLabel[tone=\"muted\"] { color: {{tx3}}; }"
                           " QLabel[tone=\"err\"] { color: {{rect}}; } QLabel[tone=\"warn\"] { color: {{evt}}; }"
                           " #S0-03-locked { background: {{bb}}; border: 1px solid {{bl}}; border-radius: {{r-md}}; }"
                           " #S0-01-fingerprint, #S0-06-confirm { background: {{wb}}; border: 1px solid {{wl}};"
                           " border-radius: {{r-md}}; }"
                           " #loginTheme { border: 1px solid {{ln2}}; border-radius: {{r-md}}; }"
                           " #loginTheme QToolButton { border: 0; border-radius: {{r-sm}}; background: transparent; }"
                           " #loginTheme QToolButton:checked { background: {{acb}}; }")
          .arg(m::kRadiusXl + 2)
          .arg(kInput - 2)
          .arg(kBigButton - 2));

  // 오른쪽 위 테마 전환(다크 · 라이트)
  auto* theme = band(QStringLiteral("loginTheme"), QStringLiteral("테마"), this);
  auto* tbox = new QHBoxLayout(theme);
  tbox->setContentsMargins(m::kSpace2xs, m::kSpace2xs, m::kSpace2xs, m::kSpace2xs);
  tbox->setSpacing(m::kSpace2xs);
  for (const auto& [icon, name, t] : {std::tuple{"moon", "다크 테마", ui::Theme::Dark},
                                      std::tuple{"sun", "라이트 테마", ui::Theme::Light}}) {
    QToolButton* b = ui::kit::iconButton(QString::fromLatin1(icon), QString::fromUtf8(name), theme,
                                         ui::kit::IconSize::Small);
    b->setCheckable(true);
    b->setChecked(ui::ThemeManager::instance().theme() == t);
    connect(b, &QToolButton::clicked, this, [b, t] {
      ui::ThemeManager::instance().setTheme(t);
      b->setChecked(true);
    });
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, b,
            [b, t](ui::Theme now) { b->setChecked(now == t); });
    tbox->addWidget(b);
  }

  auto* card = new QWidget(this);
  card->setObjectName(QStringLiteral("loginCard"));
  card->setAttribute(Qt::WA_StyledBackground);
  card->setFixedWidth(kCardWidth);
  auto* shadow = new QGraphicsDropShadowEffect(card);
  shadow->setBlurRadius(48);
  shadow->setOffset(0, 20);
  shadow->setColor(ui::ThemeManager::instance().color(u"sh"));
  card->setGraphicsEffect(shadow);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, shadow,
          [shadow] { shadow->setColor(ui::ThemeManager::instance().color(u"sh")); });
  auto* cbox = new QVBoxLayout(card);
  cbox->setContentsMargins(kCardPadding, kCardPadding, kCardPadding, kCardPadding);
  cbox->setSpacing(m::kSpaceXl);
  auto* brand = new QHBoxLayout;
  brand->setSpacing(m::kSpaceMd + 2);
  auto* logo = new QWidget(card);
  logo->setObjectName(QStringLiteral("loginLogo"));
  logo->setAttribute(Qt::WA_StyledBackground);
  logo->setFixedSize(m::kControl, m::kControl);
  brand->addWidget(logo);
  auto* name = new QLabel(QString::fromUtf8(kProductName), card);
  name->setFont(ui::uiFont(m::kTextLg, QFont::DemiBold));
  brand->addWidget(name);
  brand->addStretch(1);
  cbox->addLayout(brand);
  signin_ = buildSignIn();
  lock_ = buildLock();
  pages_->addWidget(signin_);
  pages_->addWidget(lock_);
  cbox->addWidget(pages_);
  status_label_ = label({}, "muted", card);
  status_label_->setObjectName(QStringLiteral("S0-status"));
  status_label_->setAlignment(Qt::AlignCenter);
  status_label_->hide();
  cbox->addWidget(status_label_);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(m::kSpaceXl, m::kSpaceLg + 2, m::kSpaceXl, m::kSpaceXl);
  auto* top = new QHBoxLayout;
  top->addStretch(1);
  top->addWidget(theme);
  root->addLayout(top);
  root->addStretch(1);
  root->addWidget(card, 0, Qt::AlignHCenter);
  root->addStretch(2);

  countdown_->setInterval(1000);
  connect(countdown_, &QTimer::timeout, this, &LoginScreen::refreshFailure);
  setMode(Mode::SignIn);
}

QWidget* LoginScreen::buildSignIn() {
  auto* page = new QWidget(pages_);
  auto* box = new QVBoxLayout(page);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(m::kSpaceXl);

  // S0-01 서버(최근 목록 + 직접 입력) · 이중화 노드 · 인증서 지문 경고
  auto* server = new QWidget(page);
  server->setObjectName(QStringLiteral("S0-01"));
  servers_ = new QComboBox(server);
  servers_->setObjectName(QStringLiteral("loginServers"));
  servers_->setEditable(true);
  servers_->setInsertPolicy(QComboBox::NoInsert);
  servers_->addItems(recentServers());
  servers_->setCurrentIndex(-1);
  servers_->lineEdit()->setPlaceholderText(QStringLiteral("https://nvr-a:7443, https://nvr-b:7443"));
  auto* sbox = fieldColumn(
      label(QStringLiteral("서버"), "label", server), servers_,
      {new ui::HelpButton(QStringLiteral("서버와 이중화"),
                          QStringLiteral("한 번 로그인하면 이중화 노드 목록을 기억합니다. 다음부터 Active 노드에 먼저 붙고, "
                                         "실패하면 다른 노드로 자동으로 넘어갑니다."),
                          QStringLiteral("노드 정보는 로그인 응답의 cluster.nodes 에서 받습니다. 자격 증명은 메모리에만 두고"
                                         "(디스크에 저장 안 함) 장애 조치 때 이것으로 새 Active 노드에 다시 로그인하므로, 서버가 "
                                         "바뀌어도 이 화면으로 돌아오지 않습니다. 모든 노드에 접속할 수 없으면 다시 시도하며, "
                                         "보안상 오프라인 모드는 없습니다."),
                          server)});
  sbox->setContentsMargins(0, 0, 0, 0);
  nodes_ = label({}, "muted", server);
  nodes_->setObjectName(QStringLiteral("S0-01-nodes"));
  nodes_->setTextFormat(Qt::RichText);
  sbox->addWidget(nodes_);
  fingerprint_ = band(QStringLiteral("S0-01-fingerprint"), QStringLiteral("서버 인증서 경고"), server);
  auto* fpbox = new QVBoxLayout(fingerprint_);
  fpbox->setContentsMargins(m::kSpaceMd + 2, m::kSpaceMd, m::kSpaceMd + 2, m::kSpaceMd);
  fpbox->setSpacing(m::kSpaceXs);
  fpbox->addWidget(label(QStringLiteral("▲ 서버 인증서를 믿을 수 없습니다"), "warn", fingerprint_, m::kTextSm, QFont::DemiBold));
  fingerprint_text_ = label({}, "", fingerprint_);
  fingerprint_text_->setObjectName(QStringLiteral("S0-01-fingerprint-text"));
  fingerprint_text_->setWordWrap(true);
  fpbox->addWidget(fingerprint_text_);
  fingerprint_->hide();
  sbox->addWidget(fingerprint_);
  server->setLayout(sbox);
  box->addWidget(server);
  connect(servers_, &QComboBox::currentTextChanged, this, &LoginScreen::refreshNodes);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, &LoginScreen::refreshNodes);

  // S0-02 사용자 ID · 비밀번호(저장하지 않는다) · Caps Lock
  auto* cred = new QWidget(page);
  cred->setObjectName(QStringLiteral("S0-02"));
  auto* credBox = new QVBoxLayout(cred);
  credBox->setContentsMargins(0, 0, 0, 0);
  credBox->setSpacing(m::kSpaceXl);
  user_ = input(QStringLiteral("loginUser"), cred, false);
  credBox->addLayout(fieldColumn(label(QStringLiteral("사용자 ID"), "label", cred), user_));
  password_ = input(QStringLiteral("loginPassword"), cred, true);
  caps_ = label(QStringLiteral("⇪ Caps Lock"), "muted", cred, m::kTextXs);
  caps_->setObjectName(QStringLiteral("S0-02-caps"));
  caps_->setAccessibleName(QStringLiteral("Caps Lock 켜짐"));
  caps_->hide();
  auto* pwCol = fieldColumn(
      label(QStringLiteral("비밀번호"), "label", cred), password_,
      {new ui::HelpButton(QStringLiteral("계정 보안"),
                          QStringLiteral("5회 틀리면 10분 동안 잠깁니다. 비밀번호는 이 PC 에 저장하지 않습니다."),
                          QStringLiteral("유휴 잠금은 관제석별로 정합니다. 관제석 = 조작 잠금(영상 · 알람은 계속 보임), "
                                         "사무실 PC = 화면 잠금. 어느 쪽이든 녹화는 계속됩니다."),
                          cred),
       nullptr, caps_});
  credBox->addLayout(pwCol);
  password_->installEventFilter(this);
  user_->installEventFilter(this);

  // S0-03 실패 · 계정 잠김 안내(비밀번호 칸 바로 아래)
  bad_ = label({}, "err", cred);
  bad_->setObjectName(QStringLiteral("S0-03"));
  bad_->setWordWrap(true);
  bad_->hide();
  pwCol->addWidget(bad_);
  locked_ = band(QStringLiteral("S0-03-locked"), QStringLiteral("계정 잠김"), cred);
  auto* lbox = new QHBoxLayout(locked_);
  lbox->setContentsMargins(m::kSpaceMd + 2, m::kSpaceMd, m::kSpaceMd + 2, m::kSpaceMd);
  lbox->setSpacing(m::kSpaceMd);
  lbox->addWidget(label(QStringLiteral("✕ 계정 잠김"), "err", locked_, m::kTextBody, QFont::DemiBold));
  locked_text_ = label({}, "", locked_);
  locked_text_->setObjectName(QStringLiteral("S0-03-until"));
  lbox->addWidget(locked_text_);
  lbox->addStretch(1);
  lbox->addWidget(new ui::HelpButton(
      QStringLiteral("계정 잠김"), QStringLiteral("비밀번호를 5회 틀려 10분 동안 잠겼습니다. 시간이 지나면 자동으로 풀립니다."),
      QStringLiteral("급하면 보안관리자가 사용자 관리에서 해제합니다. 유일한 시스템관리자가 잠기면 서버 콘솔에서 복구합니다. "
                     "잠김 · 해제는 감사 로그에 남습니다."),
      locked_));
  locked_->hide();
  pwCol->addWidget(locked_);
  box->addWidget(cred);

  submit_ = bigPrimary(QStringLiteral("로그인"), QStringLiteral("loginSubmit"), page);
  box->addWidget(submit_);
  connect(submit_, &QPushButton::clicked, this, &LoginScreen::submitSignIn);
  connect(user_, &QLineEdit::returnPressed, this, &LoginScreen::submitSignIn);
  connect(password_, &QLineEdit::returnPressed, this, &LoginScreen::submitSignIn);
  connect(servers_->lineEdit(), &QLineEdit::returnPressed, this, &LoginScreen::submitSignIn);
  // 비밀번호를 다시 치기 시작하면 틀렸다는 표시를 거둔다(잠김 안내는 시각이 지나야 거둔다)
  connect(password_, &QLineEdit::textEdited, this, [this] {
    if (failure_.kind == LoginFailure::Kind::BadCredentials) setFailure({});
  });
  return page;
}

QWidget* LoginScreen::buildLock() {
  auto* page = new QWidget(pages_);
  page->setObjectName(QStringLiteral("S0-06"));
  auto* box = new QVBoxLayout(page);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(m::kSpaceXl);
  auto* head = new QHBoxLayout;
  head->setSpacing(m::kSpaceMd);
  auto* icon = new QLabel(page);
  icon->setFixedSize(m::kIcon, m::kIcon);
  auto paintIcon = [icon] {
    icon->setPixmap(ui::iconPixmap(QStringLiteral("lock"), m::kIcon, ui::ThemeManager::instance().color(u"tx"),
                                   icon->devicePixelRatioF()));
    icon->setVisible(!icon->pixmap().isNull());  // res/icons/lock.svg 가 아직 없으면 빈칸을 두지 않는다
  };
  paintIcon();
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, icon, paintIcon);
  head->addWidget(icon);
  head->addWidget(label(QStringLiteral("화면 잠김"), "", page, m::kTextMd, QFont::DemiBold));
  head->addWidget(new ui::HelpButton(
      QStringLiteral("화면 잠금"),
      QStringLiteral("유휴 시간이 지나거나 Ctrl+Alt+L 을 누르면 이 화면으로 잠깁니다. 녹화는 계속됩니다."),
      QStringLiteral("관제석은 화면 대신 조작만 잠그며(영상 · 알람 유지), 어느 방식을 쓸지는 관제석별 설정입니다. 다른 계정으로 "
                     "로그인하면 지금 세션이 끝납니다. 잠금 해제는 서버가 비밀번호를 확인하고 감사 로그에 남깁니다."),
      page));
  head->addStretch(1);
  box->addLayout(head);
  lock_user_ = label({}, "muted", page);
  lock_user_->setObjectName(QStringLiteral("S0-06-user"));
  box->addWidget(lock_user_);

  unlock_ = input(QStringLiteral("S0-06-password"), page, true);
  auto* col = fieldColumn(label(QStringLiteral("비밀번호"), "label", page), unlock_);
  unlock_error_ = label({}, "err", page);
  unlock_error_->setObjectName(QStringLiteral("S0-06-error"));
  unlock_error_->setWordWrap(true);
  unlock_error_->hide();
  col->addWidget(unlock_error_);
  box->addLayout(col);
  unlock_button_ = bigPrimary(QStringLiteral("잠금 해제"), QStringLiteral("S0-06-unlock"), page);
  box->addWidget(unlock_button_);
  auto unlock = [this] {
    if (!unlock_->text().isEmpty() && status_ == Status::Idle) emit unlockRequested();
  };
  connect(unlock_button_, &QPushButton::clicked, this, unlock);
  connect(unlock_, &QLineEdit::returnPressed, this, unlock);

  // [다른 계정으로 로그인] → "지금 세션을 끝낼까요?" [취소] [로그아웃]
  confirm_box_ = band(QStringLiteral("S0-06-confirm"), QStringLiteral("지금 세션을 끝낼까요?"), page);
  auto* cbox = new QVBoxLayout(confirm_box_);
  cbox->setContentsMargins(m::kSpaceMd + 2, m::kSpaceMd + 2, m::kSpaceMd + 2, m::kSpaceMd + 2);
  cbox->setSpacing(m::kSpaceMd);
  cbox->addWidget(label(QStringLiteral("▲ 지금 세션을 끝낼까요?"), "warn", confirm_box_, m::kTextSm, QFont::DemiBold));
  auto* cbuttons = new QHBoxLayout;
  cbuttons->setSpacing(m::kSpaceSm);
  cbuttons->addStretch(1);
  QPushButton* cancel = ui::kit::ghostButton(QStringLiteral("취소"), confirm_box_);
  cancel->setObjectName(QStringLiteral("S0-06-cancel"));
  QPushButton* logout = ui::kit::secondaryButton(QStringLiteral("로그아웃"), confirm_box_);
  logout->setObjectName(QStringLiteral("S0-06-logout"));
  cbuttons->addWidget(cancel);
  cbuttons->addWidget(logout);
  cbox->addLayout(cbuttons);
  confirm_box_->hide();
  box->addWidget(confirm_box_);
  switch_ = ui::kit::ghostButton(QStringLiteral("다른 계정으로 로그인"), page);
  switch_->setObjectName(QStringLiteral("S0-06-switch"));
  box->addWidget(switch_);
  connect(switch_, &QPushButton::clicked, this, [this] {
    switch_->hide();
    confirm_box_->show();
  });
  connect(cancel, &QPushButton::clicked, this, [this] {
    confirm_box_->hide();
    switch_->show();
  });
  connect(logout, &QPushButton::clicked, this, &LoginScreen::logoutRequested);
  return page;
}

void LoginScreen::setMode(Mode mode) {
  mode_ = mode;
  pages_->setCurrentWidget(mode == Mode::SignIn ? signin_ : lock_);
  // 단계마다 카드 높이가 다르다 — 보이는 쪽 크기만 따르게 한다
  for (QWidget* p : {signin_, lock_})
    p->setSizePolicy(QSizePolicy::Preferred, p == pages_->currentWidget() ? QSizePolicy::Preferred : QSizePolicy::Ignored);
  pages_->adjustSize();
  confirm_box_->hide();
  switch_->show();
  setProperty("mode", mode == Mode::SignIn ? QStringLiteral("signin") : QStringLiteral("lock"));
  refreshState();
}

void LoginScreen::setStatus(Status status) {
  status_ = status;
  refreshState();
}

void LoginScreen::refreshState() {
  const bool idle = status_ == Status::Idle;
  status_label_->setText(status_ == Status::Busy
                             ? (mode_ == Mode::SignIn ? QStringLiteral("로그인 중…") : QStringLiteral("비밀번호 확인 중…"))
                             : QStringLiteral("서버 전환 중… 다른 노드에 연결하고 있습니다"));
  status_label_->setVisible(!idle);
  for (QWidget* w : {static_cast<QWidget*>(servers_), static_cast<QWidget*>(user_), static_cast<QWidget*>(password_),
                     static_cast<QWidget*>(unlock_), static_cast<QWidget*>(switch_)})
    w->setEnabled(idle);
  // 잠긴 동안에는 서버가 비밀번호를 맞춰 보지도 않으므로 로그인 버튼을 끈다(풀리는 시각을 모르면 막지 않는다)
  submit_->setEnabled(idle && !(failure_.kind == LoginFailure::Kind::Locked && failure_.locked_until_us > 0));
  unlock_button_->setEnabled(idle);
  const char* state = status_ == Status::Busy        ? "busy"
                      : status_ == Status::Switching ? "switching"
                                                     : nullptr;
  if (!state) {
    switch (failure_.kind) {
      case LoginFailure::Kind::None: state = "idle"; break;
      case LoginFailure::Kind::BadCredentials: state = "bad_credentials"; break;
      case LoginFailure::Kind::Locked: state = "locked"; break;
      case LoginFailure::Kind::Fingerprint: state = "fingerprint"; break;
      case LoginFailure::Kind::Other: state = "other"; break;
    }
  }
  setProperty("loginState", QString::fromLatin1(state));
}

void LoginScreen::focusFirst() {
  if (mode_ == Mode::Lock) return unlock_->setFocus();
  if (servers().isEmpty()) return servers_->setFocus();
  if (user_->text().isEmpty()) return user_->setFocus();
  password_->setFocus();
}

void LoginScreen::setServers(const QStringList& servers) {
  servers_->setCurrentText(servers.join(QStringLiteral(", ")));
  refreshNodes();
}

QStringList LoginScreen::servers() const {
  QStringList out;
  for (const QString& s : servers_->currentText().split(QLatin1Char(','), Qt::SkipEmptyParts))
    if (!s.trimmed().isEmpty()) out << s.trimmed();
  return out;
}

void LoginScreen::setUser(const QString& user) { user_->setText(user); }

QString LoginScreen::user() const { return user_->text().trimmed(); }

QString LoginScreen::password() const { return password_->text(); }

void LoginScreen::setClock(std::function<qint64()> now_us) {
  now_us_ = std::move(now_us);
  refreshFailure();
}

void LoginScreen::setFailure(const LoginFailure& failure) {
  failure_ = failure;
  refreshFailure();
}

void LoginScreen::submitSignIn() {
  if (!submit_->isEnabled()) return;
  if (servers().isEmpty() || user().isEmpty()) {
    LoginFailure f;
    f.kind = LoginFailure::Kind::Other;
    f.message = QStringLiteral("서버 주소와 사용자 ID 를 넣어 주세요.");
    return setFailure(f);
  }
  emit signInRequested();
}

void LoginScreen::refreshNodes() {
  // 지금 고른 서버가 지난번 로그인 응답의 노드 중 하나일 때만 그 클러스터의 노드를 보인다
  const QList<KnownNode> nodes = knownNodes();
  QStringList keys;
  for (const QString& s : servers()) keys << hostKey(s);
  bool match = false;
  for (const KnownNode& n : nodes) match = match || keys.contains(hostKey(n.url));
  QStringList parts;
  if (match) {
    const QString dot = QStringLiteral("<span style=\"color:%1\">●</span> %2");
    for (const KnownNode& n : nodes) {
      const bool active = n.role.compare(QLatin1String("active"), Qt::CaseInsensitive) == 0;
      const QColor c = ui::ThemeManager::instance().color(active ? u"okt" : u"ac");
      parts << dot.arg(c.name(), (active ? QStringLiteral("Active ") : QStringLiteral("Standby ")) + n.id.toHtmlEscaped());
    }
  }
  nodes_->setText(parts.join(QStringLiteral(" · ")));
  nodes_->setVisible(!parts.isEmpty());
}

void LoginScreen::refreshFailure() {
  const qint64 now = now_us_();
  // 잠김 시각이 지나면 안내를 거두고 로그인 버튼을 다시 켠다
  if (failure_.kind == LoginFailure::Kind::Locked && failure_.locked_until_us > 0 && failure_.locked_until_us <= now)
    failure_ = {};
  const auto kind = failure_.kind;
  bad_->setVisible(kind == LoginFailure::Kind::BadCredentials || kind == LoginFailure::Kind::Other);
  bad_->setText(kind == LoginFailure::Kind::BadCredentials ? badCredentialsText(failure_.remaining)
                                                           : QStringLiteral("✕ ") + failure_.message);
  locked_->setVisible(kind == LoginFailure::Kind::Locked);
  locked_text_->setText(failure_.locked_until_us > 0
                            ? QStringLiteral("%1 에 풀림 · 남은 %2")
                                  .arg(hhmm(failure_.locked_until_us), remainingText(failure_.locked_until_us, now))
                            : QStringLiteral("잠시 뒤 다시 시도하세요"));
  fingerprint_->setVisible(kind == LoginFailure::Kind::Fingerprint);
  fingerprint_text_->setText(failure_.message +
                             QStringLiteral("\n서버 관리자에게 받은 지문과 같은지 확인하기 전에는 연결하지 않습니다."));
  kind == LoginFailure::Kind::Locked && failure_.locked_until_us > 0 ? countdown_->start() : countdown_->stop();
  password_->setProperty("state", kind == LoginFailure::Kind::BadCredentials ? QVariant(QStringLiteral("error")) : QVariant());
  ui::kit::repolish(password_);
  refreshState();
}

void LoginScreen::refreshCaps(std::optional<bool> guess) {
  if (const std::optional<bool> state = capsLockState())
    caps_->setVisible(*state);
  else if (guess)
    caps_->setVisible(*guess);
}

bool LoginScreen::eventFilter(QObject* watched, QEvent* event) {
  if (watched == password_ || watched == user_) {
    if (event->type() == QEvent::KeyPress) {
      // 물어볼 수 없는 플랫폼: 영문자가 Shift 와 반대로 대소문자가 바뀌어 나오면 Caps Lock 이 켜진 것이다
      const auto* k = static_cast<QKeyEvent*>(event);
      std::optional<bool> guess;
      const QString t = k->text();
      if (t.size() == 1 && t[0].isLetter() && t[0].toUpper() != t[0].toLower())
        guess = t[0].isUpper() != k->modifiers().testFlag(Qt::ShiftModifier);
      refreshCaps(guess);
    } else if (event->type() == QEvent::FocusIn || event->type() == QEvent::KeyRelease) {
      refreshCaps();
    }
  }
  return QWidget::eventFilter(watched, event);
}

void LoginScreen::setLockInfo(const QString& user, qint64 since_us) {
  lock_user_->setText(QStringLiteral("%1 · %2 부터").arg(user, hhmm(since_us)));
  setUnlockError({});
}

QString LoginScreen::unlockPassword() const { return unlock_->text(); }

void LoginScreen::setUnlockError(const QString& message) {
  unlock_->clear();
  unlock_error_->setText(message.isEmpty() ? QString() : QStringLiteral("✕ ") + message);
  unlock_error_->setVisible(!message.isEmpty());
  unlock_->setProperty("state", message.isEmpty() ? QVariant() : QVariant(QStringLiteral("error")));
  ui::kit::repolish(unlock_);
}

}  // namespace nvr::client::screens::login
