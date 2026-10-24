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
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::login {

namespace m = ui::metrics;

namespace {

constexpr int kCardWidth = 400;
constexpr int kCardPadding = 32;
constexpr int kBigButton = m::kControl + m::kSpaceLg;  // 카드의 주 버튼(로그인 · 변경 · 해제)
constexpr int kInput = m::kControl + m::kSpaceMd;      // 카드 안 입력 칸

// tone: label(tx2 입력 라벨) · muted(tx3) · err(rect) · ok(okt) · warn(evt)
QLabel* label(const QString& text, const char* tone, QWidget* parent, int px = m::kTextSm,
              QFont::Weight weight = QFont::Normal) {
  auto* l = new QLabel(text, parent);
  l->setProperty("tone", QString::fromLatin1(tone));
  l->setFont(ui::uiFont(px, weight));
  return l;
}

void setTone(QLabel* l, const char* tone) {
  l->setProperty("tone", QString::fromLatin1(tone));
  ui::kit::repolish(l);
}

QLineEdit* input(const QString& object_name, QWidget* parent, bool secret) {
  auto* e = new QLineEdit(parent);
  e->setObjectName(object_name);
  if (secret) e->setEchoMode(QLineEdit::Password);
  return e;
}

// 라벨 위 · 칸 아래 한 묶음(라벨은 늘 보인다). 라벨 줄에 extra(도움말 · Caps Lock)를 잇는다 — nullptr 은 빈칸(뒤는 오른쪽 끝).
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
  b->setFixedHeight(kBigButton);
  b->setProperty("big", true);
  b->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  return b;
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
                           " #loginCard QPushButton[big=\"true\"] { min-height: %3px; max-height: %3px; }"
                           " #loginLogo { background: {{ac}}; border-radius: {{r-md}}; }"
                           " QLabel[tone=\"label\"] { color: {{tx2}}; } QLabel[tone=\"muted\"] { color: {{tx3}}; }"
                           " QLabel[tone=\"err\"] { color: {{rect}}; } QLabel[tone=\"ok\"] { color: {{okt}}; }"
                           " QLabel[tone=\"warn\"] { color: {{evt}}; } QLabel[tone=\"active\"] { color: {{okt}}; }"
                           " QLabel[tone=\"standby\"] { color: {{ac}}; }"
                           " #S0-03-locked { background: {{bb}}; border: 1px solid {{bl}}; border-radius: {{r-md}}; }"
                           " #S0-06-confirm { background: {{wb}}; border: 1px solid {{wl}}; border-radius: {{r-md}}; }"
                           " #loginTheme { border: 1px solid {{ln2}}; border-radius: {{r-md}}; }"
                           " #loginTheme QToolButton { border: 0; border-radius: {{r-sm}}; background: transparent; }"
                           " #loginTheme QToolButton:checked { background: {{acb}}; }")
                .arg(m::kRadiusXl)
                .arg(kInput - 2)
                .arg(kBigButton - 2));

  // 오른쪽 위 테마 전환(다크 · 라이트)
  auto* theme = new QWidget(this);
  theme->setObjectName(QStringLiteral("loginTheme"));
  theme->setAttribute(Qt::WA_StyledBackground);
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
  pages_->addWidget(buildSignIn());
  pages_->addWidget(buildChange());
  pages_->addWidget(buildLock());
  cbox->addWidget(pages_);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(m::kSpaceXl, m::kSpaceLg + 2, m::kSpaceXl, m::kSpaceXl);
  auto* top = new QHBoxLayout;
  top->addStretch(1);
  top->addWidget(theme);
  root->addLayout(top);
  root->addStretch(1);
  root->addWidget(card, 0, Qt::AlignHCenter);
  root->addStretch(1);

  countdown_->setInterval(1000);
  connect(countdown_, &QTimer::timeout, this, &LoginScreen::refreshFailure);
  setMode(Mode::SignIn);
}

QWidget* LoginScreen::buildSignIn() {
  auto* page = new QWidget(pages_);
  auto* box = new QVBoxLayout(page);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(m::kSpaceXl);

  // S0-01 서버 + 이중화 노드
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
                          QStringLiteral("노드 정보는 로그인 응답의 cluster.nodes 에서 받습니다. 세션 재개 자격은 메모리에만 "
                                         "두고(디스크에 저장 안 함), 장애 조치 때 이것으로 새 Active 노드에 자동으로 다시 "
                                         "로그인합니다. 그래서 서버가 바뀌어도 이 화면으로 돌아오지 않습니다. 모든 노드에 접속할 "
                                         "수 없으면 다시 시도하며, 보안상 오프라인 모드는 없습니다."),
                          server)});
  nodes_ = new QWidget(server);
  nodes_->setObjectName(QStringLiteral("S0-01-nodes"));
  auto* nbox = new QHBoxLayout(nodes_);
  nbox->setContentsMargins(0, 0, 0, 0);
  nodes_text_ = label({}, "muted", nodes_);
  nodes_text_->setTextFormat(Qt::RichText);
  nbox->addWidget(nodes_text_);
  sbox->addWidget(nodes_);
  sbox->setContentsMargins(0, 0, 0, 0);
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
                          QStringLiteral("첫 로그인과 90일이 지난 비밀번호는 이 카드에서 바로 바꾸게 합니다(9자 이상 · 영문 · "
                                         "숫자 · 특수 문자). 유휴 잠금은 관제석별로 정합니다. 관제석 = 조작 잠금(영상 · 알람은 "
                                         "계속 보임), 사무실 PC = 화면 잠금(이 화면). 어느 쪽이든 녹화는 계속됩니다."),
                          cred),
       nullptr, caps_});
  credBox->addLayout(pwCol);
  password_->installEventFilter(this);
  user_->installEventFilter(this);

  // S0-03 실패 · 잠김 안내
  failure_box_ = new QWidget(cred);
  failure_box_->setObjectName(QStringLiteral("S0-03"));
  auto* fbox = new QVBoxLayout(failure_box_);
  fbox->setContentsMargins(0, 0, 0, 0);
  fbox->setSpacing(m::kSpaceSm);
  bad_ = label({}, "err", failure_box_);
  bad_->setObjectName(QStringLiteral("S0-03-message"));
  bad_->setWordWrap(true);
  fbox->addWidget(bad_);
  locked_ = new QWidget(failure_box_);
  locked_->setObjectName(QStringLiteral("S0-03-locked"));
  locked_->setAttribute(Qt::WA_StyledBackground);
  locked_->setAccessibleName(QStringLiteral("계정 잠김"));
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
  fbox->addWidget(locked_);
  failure_box_->hide();
  // 실패 안내는 비밀번호 칸 바로 아래
  pwCol->addWidget(failure_box_);
  box->addWidget(cred);

  submit_ = bigPrimary(QStringLiteral("로그인"), QStringLiteral("loginSubmit"), page);
  box->addWidget(submit_);
  connect(submit_, &QPushButton::clicked, this, &LoginScreen::submitSignIn);
  connect(user_, &QLineEdit::returnPressed, this, &LoginScreen::submitSignIn);
  connect(password_, &QLineEdit::returnPressed, this, &LoginScreen::submitSignIn);
  connect(servers_->lineEdit(), &QLineEdit::returnPressed, this, &LoginScreen::submitSignIn);
  // 비밀번호를 다시 치기 시작하면 틀렸다는 표시를 거둔다(잠김 안내는 시각이 지나야 거둔다)
  connect(password_, &QLineEdit::textEdited, this, [this] {
    if (failure_.kind != LoginFailure::Kind::Locked) setFailure({});
  });
  return page;
}

QWidget* LoginScreen::buildChange() {
  auto* page = new QWidget(pages_);
  page->setObjectName(QStringLiteral("S0-05"));
  auto* box = new QVBoxLayout(page);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(m::kSpaceXl);
  auto* head = new QHBoxLayout;
  head->setSpacing(m::kSpaceMd);
  head->addWidget(label(QStringLiteral("비밀번호 변경"), "", page, m::kTextMd, QFont::DemiBold));
  head->addWidget(new ui::HelpButton(
      QStringLiteral("비밀번호 변경"), QStringLiteral("첫 로그인이거나 90일이 지났거나 임시 비밀번호면 여기서 바꿔야 들어갈 수 있습니다."),
      QStringLiteral("9자 이상, 영문 · 숫자 · 특수 문자를 모두 담습니다. 바꾼 뒤 화면 구성을 받아 라이브 화면으로 갑니다. "
                     "변경은 감사 로그에 남습니다."),
      page));
  head->addStretch(1);
  box->addLayout(head);
  change_user_ = label({}, "muted", page);
  change_user_->setObjectName(QStringLiteral("S0-05-user"));
  box->addWidget(change_user_);
  new_ = input(QStringLiteral("S0-05-new"), page, true);
  box->addLayout(fieldColumn(label(QStringLiteral("새 비밀번호"), "label", page), new_));
  confirm_ = input(QStringLiteral("S0-05-confirm"), page, true);
  box->addLayout(fieldColumn(label(QStringLiteral("새 비밀번호 확인"), "label", page), confirm_));
  auto* rules = new QVBoxLayout;
  rules->setSpacing(3);
  rule_length_ = label({}, "err", page);
  rule_length_->setObjectName(QStringLiteral("S0-05-rule-length"));
  rule_kinds_ = label({}, "err", page);
  rule_kinds_->setObjectName(QStringLiteral("S0-05-rule-kinds"));
  rule_match_ = label({}, "err", page);
  rule_match_->setObjectName(QStringLiteral("S0-05-rule-match"));
  for (QLabel* l : {rule_length_, rule_kinds_, rule_match_}) rules->addWidget(l);
  box->addLayout(rules);
  change_error_ = label({}, "err", page);
  change_error_->setObjectName(QStringLiteral("S0-05-error"));
  change_error_->setWordWrap(true);
  change_error_->hide();
  box->addWidget(change_error_);
  auto* buttons = new QHBoxLayout;
  buttons->setSpacing(m::kSpaceMd);
  QPushButton* cancel = ui::kit::ghostButton(QStringLiteral("취소"), page);
  cancel->setObjectName(QStringLiteral("S0-05-cancel"));
  cancel->setFixedHeight(kBigButton);
  cancel->setProperty("big", true);
  change_submit_ = bigPrimary(QStringLiteral("변경하고 계속"), QStringLiteral("S0-05-submit"), page);
  buttons->addWidget(cancel, 1);
  buttons->addWidget(change_submit_, 2);
  box->addLayout(buttons);
  connect(new_, &QLineEdit::textChanged, this, &LoginScreen::refreshRules);
  connect(confirm_, &QLineEdit::textChanged, this, &LoginScreen::refreshRules);
  connect(cancel, &QPushButton::clicked, this, &LoginScreen::changeCancelled);
  auto submit = [this] {
    if (checkPasswordRules(new_->text(), confirm_->text()).all() && !change_busy_) emit changeRequested();
  };
  connect(change_submit_, &QPushButton::clicked, this, submit);
  connect(confirm_, &QLineEdit::returnPressed, this, submit);
  refreshRules();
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
    icon->setVisible(!icon->pixmap().isNull());  // res/icons/lock.svg 가 없으면 빈칸을 두지 않는다
  };
  paintIcon();
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, icon, paintIcon);
  head->addWidget(icon);
  head->addWidget(label(QStringLiteral("화면 잠김"), "", page, m::kTextMd, QFont::DemiBold));
  head->addWidget(new ui::HelpButton(
      QStringLiteral("화면 잠금"),
      QStringLiteral("사무실 PC 는 유휴 시간이 지나거나 Ctrl+Alt+L 을 누르면 이 화면으로 잠깁니다. 녹화는 계속됩니다."),
      QStringLiteral("관제석은 화면 대신 조작만 잠그며(영상 · 알람 유지), 어느 방식을 쓸지는 관제석별 설정입니다. 다른 계정으로 "
                     "로그인하면 지금 세션이 끝납니다. 잠금 · 해제는 감사 로그에 남습니다."),
      page));
  head->addStretch(1);
  box->addLayout(head);
  lock_user_ = label({}, "muted", page);
  lock_user_->setObjectName(QStringLiteral("S0-06-user"));
  box->addWidget(lock_user_);

  // 해제 칸 — 서버에 해제 기능이 없으면 이 틀이 "서버 준비 중" 으로 바뀐다
  auto* form = new QWidget;
  auto* fbox = new QVBoxLayout(form);
  fbox->setContentsMargins(0, 0, 0, 0);
  fbox->setSpacing(m::kSpaceXl);
  unlock_ = input(QStringLiteral("S0-06-password"), form, true);
  auto* col = fieldColumn(label(QStringLiteral("비밀번호"), "label", form), unlock_);
  unlock_error_ = label({}, "err", form);
  unlock_error_->setObjectName(QStringLiteral("S0-06-error"));
  unlock_error_->setWordWrap(true);
  unlock_error_->hide();
  col->addWidget(unlock_error_);
  fbox->addLayout(col);
  unlock_button_ = bigPrimary(QStringLiteral("잠금 해제"), QStringLiteral("S0-06-unlock"), form);
  fbox->addWidget(unlock_button_);
  unlock_state_ = new ui::kit::ScreenState(form, page);
  unlock_state_->setObjectName(QStringLiteral("S0-06-state"));
  unlock_state_->showReady();
  box->addWidget(unlock_state_);
  auto unlock = [this] {
    if (!unlock_->text().isEmpty() && unlock_button_->isEnabled()) emit unlockRequested();
  };
  connect(unlock_button_, &QPushButton::clicked, this, unlock);
  connect(unlock_, &QLineEdit::returnPressed, this, unlock);
  connect(unlock_, &QLineEdit::textEdited, this, [this] { setUnlockError({}); });

  // [다른 계정으로 로그인] → "지금 세션을 끝낼까요?" [취소] [로그아웃]
  confirm_box_ = new QWidget(page);
  confirm_box_->setObjectName(QStringLiteral("S0-06-confirm"));
  confirm_box_->setAttribute(Qt::WA_StyledBackground);
  confirm_box_->setAccessibleName(QStringLiteral("지금 세션을 끝낼까요?"));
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
  pages_->setCurrentIndex(static_cast<int>(mode));
  // 단계마다 카드 높이가 다르다 — 보이는 쪽 크기만 따르게 한다
  for (int i = 0; i < pages_->count(); ++i)
    pages_->widget(i)->setSizePolicy(QSizePolicy::Preferred, i == pages_->currentIndex() ? QSizePolicy::Preferred
                                                                                        : QSizePolicy::Ignored);
  pages_->adjustSize();
  if (mode == Mode::ScreenLock) {
    confirm_box_->hide();
    switch_->show();
  }
  setProperty("mode", mode == Mode::SignIn ? QStringLiteral("signin")
                      : mode == Mode::ChangePassword ? QStringLiteral("change")
                                                     : QStringLiteral("screen_lock"));
}

void LoginScreen::focusFirst() {
  if (mode_ == Mode::ChangePassword) return new_->setFocus();
  if (mode_ == Mode::ScreenLock) return unlock_->setFocus();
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
  nodes_text_->setText(parts.join(QStringLiteral(" · ")));
  nodes_->setVisible(!parts.isEmpty());
}

void LoginScreen::refreshFailure() {
  const qint64 now = now_us_();
  // 잠김 시각이 지나면 안내를 거두고 로그인 버튼을 다시 켠다
  if (failure_.kind == LoginFailure::Kind::Locked && failure_.locked_until_us > 0 && failure_.locked_until_us <= now)
    failure_ = {};
  const bool locked = failure_.kind == LoginFailure::Kind::Locked;
  failure_box_->setVisible(failure_.kind != LoginFailure::Kind::None);
  failure_box_->setProperty("failure", failure_.kind == LoginFailure::Kind::BadCredentials ? QStringLiteral("bad_credentials")
                                       : locked                                            ? QStringLiteral("locked")
                                       : failure_.kind == LoginFailure::Kind::Other        ? QStringLiteral("other")
                                                                                           : QString());
  bad_->setVisible(failure_.kind == LoginFailure::Kind::BadCredentials || failure_.kind == LoginFailure::Kind::Other);
  bad_->setText(failure_.kind == LoginFailure::Kind::BadCredentials ? badCredentialsText(failure_.remaining)
                                                                     : QStringLiteral("✕ ") + failure_.message);
  locked_->setVisible(locked);
  if (locked)
    locked_text_->setText(failure_.locked_until_us > 0
                              ? QStringLiteral("%1 에 풀림 · 남은 %2")
                                    .arg(hhmm(failure_.locked_until_us), remainingText(failure_.locked_until_us, now))
                              : QStringLiteral("잠시 뒤 다시 시도하세요"));
  locked ? countdown_->start() : countdown_->stop();
  // 잠긴 동안에는 서버가 비밀번호를 맞춰 보지도 않으므로 로그인 버튼을 끈다(시각을 모르면 막지 않는다)
  submit_->setEnabled(!(locked && failure_.locked_until_us > 0));
  password_->setProperty("state", failure_.kind == LoginFailure::Kind::BadCredentials ? QVariant(QStringLiteral("error"))
                                                                                      : QVariant());
  ui::kit::repolish(password_);
}

void LoginScreen::refreshRules() {
  const PasswordRules r = checkPasswordRules(new_->text(), confirm_->text());
  auto show = [](QLabel* l, bool ok, const QString& yes, const QString& no) {
    l->setText((ok ? QStringLiteral("✓ ") : QStringLiteral("✕ ")) + (ok ? yes : no));
    l->setProperty("ok", ok);
    setTone(l, ok ? "ok" : "err");
  };
  show(rule_length_, r.length, QStringLiteral("9자 이상"), QStringLiteral("9자 이상"));
  show(rule_kinds_, r.kinds, QStringLiteral("영문 · 숫자 · 특수 문자 3종"), QStringLiteral("영문 · 숫자 · 특수 문자 3종"));
  show(rule_match_, r.match, QStringLiteral("두 칸이 같음"), QStringLiteral("두 칸이 같지 않음"));
  change_submit_->setEnabled(r.all() && !change_busy_);
}

void LoginScreen::refreshCaps(std::optional<bool> guess) {
  const std::optional<bool> state = capsLockState();
  if (state)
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

void LoginScreen::setChangeUser(const QString& user) {
  change_user_->setText(QStringLiteral("%1 · 새 비밀번호로 바꿔야 계속할 수 있습니다").arg(user));
  new_->clear();
  confirm_->clear();
  setChangeError({});
}

QString LoginScreen::newPassword() const { return new_->text(); }

void LoginScreen::setChangeError(const QString& message) {
  change_error_->setText(message.isEmpty() ? QString() : QStringLiteral("✕ ") + message);
  change_error_->setVisible(!message.isEmpty());
}

void LoginScreen::setChangeBusy(bool busy) {
  change_busy_ = busy;
  refreshRules();
}

void LoginScreen::setLockInfo(const QString& user, qint64 since_us) {
  lock_user_->setText(QStringLiteral("%1 · %2 부터").arg(user, hhmm(since_us)));
  clearUnlockPassword();
  setUnlockError({});
  unlock_state_->showReady();
}

QString LoginScreen::unlockPassword() const { return unlock_->text(); }

void LoginScreen::clearUnlockPassword() { unlock_->clear(); }

void LoginScreen::setUnlockError(const QString& message) {
  unlock_error_->setText(message.isEmpty() ? QString() : QStringLiteral("✕ ") + message);
  unlock_error_->setVisible(!message.isEmpty());
  unlock_->setProperty("state", message.isEmpty() ? QVariant() : QVariant(QStringLiteral("error")));
  ui::kit::repolish(unlock_);
}

void LoginScreen::setUnlockBusy(bool busy) { unlock_button_->setEnabled(!busy); }

}  // namespace nvr::client::screens::login
