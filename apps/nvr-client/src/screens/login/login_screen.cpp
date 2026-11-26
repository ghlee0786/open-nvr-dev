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

constexpr int kContent = kCardWidth - 2 * kCardPadding;  // 카드 안 글 너비
constexpr int kBandText = kContent - 2 * (m::kSpaceMd + 2);  // 띠(지문 경고) 안 글 너비

// 줄바꿈 글 줄. 카드 너비가 고정이라 줄은 여기서 직접 나눈다 — QLabel wordWrap(heightForWidth)을 쓰면 QStackedWidget
// 안 상자 레이아웃이 높이를 6px 모자라게 더해 [로그인] 이 카드 아래 여백으로 밀려났다.
QLabel* wrapped(QLabel* l) {
  l->setWordWrap(false);
  return l;
}

QString wrapLines(const QFontMetrics& fm, const QString& text, int width) {
  QStringList out;
  for (const QString& para : text.split(QLatin1Char('\n'))) {
    QString line;
    const auto push = [&](const QString& word) {
      const QString next = line.isEmpty() ? word : line + QLatin1Char(' ') + word;
      if (line.isEmpty() || fm.horizontalAdvance(next) <= width) return void(line = next);
      out << line;
      line = word;
    };
    for (const QString& word : para.split(QLatin1Char(' '))) {
      if (fm.horizontalAdvance(word) <= width) {
        push(word);
        continue;
      }
      // 한 낱말이 한 줄보다 길면(주소 · 지문) 글자로 자른다
      QString piece;
      for (const QChar c : word) {
        if (!piece.isEmpty() && fm.horizontalAdvance(piece + c) > width) {
          push(piece);
          out << line;
          line.clear();
          piece.clear();
        }
        piece += c;
      }
      push(piece);
    }
    out << line;
  }
  return out.join(QLatin1Char('\n'));
}

void setWrappedText(QLabel* l, const QString& text, int width) { l->setText(wrapLines(l->fontMetrics(), text, width)); }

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
  // 키트 버튼은 높이 28 고정(최대 28)이다 — QSS min-height 만 올리면 최소 40 > 최대 28 이 되어 레이아웃이 칸을
  // 28 로 잡고 버튼은 40 으로 그려져, 카드 아래 여백(32)을 6px 먹었다. 위젯 높이도 고정한다(그리는 높이는 QSS big).
  b->setFixedHeight(kBigButton);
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
                           " #S0 QLineEdit { lineedit-password-character: 8226; }"
                           " #S0 QPushButton[big=\"true\"] { min-height: %3px; max-height: %3px; }"
                           " QLabel[tone=\"ok\"] { color: {{okt}}; }"
                           " #loginCard QComboBox { background: {{bg}}; color: {{tx}}; border: 1px solid {{ln3}};"
                           " border-radius: {{r-md}}; padding: 0 8px; }"
                           " #loginCard QComboBox QLineEdit { border: 0; background: transparent; padding: 0; }"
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

  // 오른쪽 위 테마 전환(다크 · 라이트) — 캔버스처럼 위 14 · 오른쪽 16 에 떠 있고 카드 위치에 끼어들지 않는다(resizeEvent)
  auto* theme = band(QStringLiteral("loginTheme"), QStringLiteral("테마"), this);
  theme_ = theme;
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
  change_ = buildChange();
  pages_->addWidget(signin_);
  pages_->addWidget(lock_);
  pages_->addWidget(change_);
  cbox->addWidget(pages_);
  status_label_ = label({}, "muted", card);
  status_label_->setObjectName(QStringLiteral("S0-status"));
  status_label_->setAlignment(Qt::AlignCenter);
  status_label_->hide();
  cbox->addWidget(status_label_);

  // 캔버스: 위 48 · 아래 88 여백 안에서 카드를 가운데에
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(m::kSpaceXl, m::kSpace3xl + m::kSpaceXl, m::kSpaceXl,
                           m::kSpace3xl * 2 + m::kSpace2xl);
  root->addStretch(1);
  root->addWidget(card, 0, Qt::AlignHCenter);
  root->addStretch(1);
  theme->adjustSize();
  theme->raise();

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
                          QStringLiteral("노드 정보는 로그인 응답의 cluster.nodes 에서 받습니다. 로그인하면 세션 재개 자격을 "
                                         "메모리에만 받아 두고(디스크에 저장 안 함), 장애 조치 때 이것으로 새 Active 노드에 자동 "
                                         "재로그인합니다. 그래서 서버가 바뀌어도 이 화면으로 돌아오지 않고 상단에 'NODE-B 로 전환 "
                                         "중… → 전환됨' 배너만 뜹니다. 재개가 거부되면 지금 화면 위에 재인증 카드만 "
                                         "뜹니다(레이아웃 유지). 모든 노드에 접속할 수 없으면 재시도 타이머를 보여 주며, "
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
  wrapped(fingerprint_text_);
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
                          QStringLiteral("첫 로그인과 90일이 지난 비밀번호는 이 카드에서 바로 바꾸게 합니다(9자 이상 · 대문자 · "
                                         "소문자 · 숫자 · 특수문자 각 1개 이상). 유휴 잠금은 관제석별로 정합니다. 관제석 = 조작 "
                                         "잠금(영상 · 알람은 계속 보임), 사무실 PC = 화면 잠금(이 화면). 어느 쪽이든 녹화는 "
                                         "계속됩니다."),
                          cred),
       nullptr, caps_});
  credBox->addLayout(pwCol);
  password_->installEventFilter(this);
  user_->installEventFilter(this);

  // S0-03 실패 · 계정 잠김 안내(비밀번호 칸 바로 아래)
  bad_ = label({}, "err", cred);
  bad_->setObjectName(QStringLiteral("S0-03"));
  wrapped(bad_);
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
      QStringLiteral("S0-03 계정 잠김"), QStringLiteral("비밀번호를 5회 틀려 10분 동안 잠겼습니다. 시간이 지나면 자동으로 풀립니다."),
      QStringLiteral("급하면 보안관리자가 사용자 관리(S12)에서 해제합니다. 유일한 시스템관리자가 잠기면 서버 콘솔에서 복구합니다. "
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
    if (failure_.kind == LoginFailure::Kind::BadCredentials || failure_.kind == LoginFailure::Kind::LoginFailed) setFailure({});
  });
  // 연결 불가 재시도는 그때의 입력 그대로일 때만 — 사람이 서버 · 사용자 · 비밀번호를 고치기 시작하면 재시도(와 안내)를 거둔다.
  // 덜 친 비밀번호 · 다른 사용자 · 다른 서버로 저절로 로그인하지 않게(리뷰 83e1 B1).
  const auto cancelRetry = [this] {
    if (failure_.kind == LoginFailure::Kind::Unreachable) setFailure({});
  };
  for (QLineEdit* e : {servers_->lineEdit(), user_, password_}) connect(e, &QLineEdit::textEdited, this, cancelRetry);
  connect(servers_, &QComboBox::activated, this, cancelRetry);  // 최근 서버 목록에서 고른 것도 사람의 조작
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
    icon->setPixmap(ui::iconPixmap(QStringLiteral("lock-simple"), m::kIcon, ui::ThemeManager::instance().color(u"tx"),
                                   icon->devicePixelRatioF()));
    icon->setVisible(!icon->pixmap().isNull());  // 아이콘이 없으면 빈칸을 두지 않는다
  };
  paintIcon();
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, icon, paintIcon);
  head->addWidget(icon);
  head->addWidget(label(QStringLiteral("화면 잠김"), "", page, m::kTextMd, QFont::DemiBold));
  head->addWidget(new ui::HelpButton(
      QStringLiteral("S0-06 화면 잠금"),
      QStringLiteral("사무실 PC 는 유휴 시간이 지나거나 Ctrl+Alt+L 을 누르면 이 화면으로 잠깁니다. 녹화는 계속됩니다."),
      QStringLiteral("관제석은 화면 대신 조작만 잠그며(영상 · 알람 유지), 어느 방식을 쓸지는 관제석별 설정입니다. 다른 계정으로 "
                     "로그인하면 지금 세션이 끝나고 열려 있던 재생 · 내보내기도 닫힙니다. 잠금 · 해제는 감사 로그에 남습니다."),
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
  wrapped(unlock_error_);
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
  QPushButton* cancel = confirm_cancel_ = ui::kit::ghostButton(QStringLiteral("취소"), confirm_box_);
  cancel->setObjectName(QStringLiteral("S0-06-cancel"));
  QPushButton* logout = confirm_logout_ = ui::kit::secondaryButton(QStringLiteral("로그아웃"), confirm_box_);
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
      QStringLiteral("S0-05 비밀번호 변경"),
      QStringLiteral("첫 로그인이거나 90일이 지난 비밀번호는 여기서 바꿔야 들어갈 수 있습니다."),
      QStringLiteral("9자 이상, 대문자 · 소문자 · 숫자 · 특수문자 각 1개 이상. 사용자 ID · 같은 글자 3번 연속 · 연속 글자 3자"
                     "(abc · 321 · qwe) · 최근 3개 비밀번호는 쓸 수 없습니다. 바꾼 뒤 레이아웃을 받아 라이브 화면(S1)으로 "
                     "갑니다. 변경은 감사 로그에 남습니다."),
      page));
  head->addStretch(1);
  box->addLayout(head);
  change_user_ = label({}, "muted", page);
  change_user_->setObjectName(QStringLiteral("S0-05-user"));
  box->addWidget(change_user_);

  // 현재 비밀번호 — 로그인한 비밀번호를 이 화면이 모를 때만(서버가 old_password 를 요구한다)
  old_box_ = new QWidget(page);
  old_ = input(QStringLiteral("S0-05-old"), old_box_, true);
  auto* oldCol = fieldColumn(label(QStringLiteral("현재 비밀번호"), "label", old_box_), old_);
  oldCol->setContentsMargins(0, 0, 0, 0);
  old_box_->setLayout(oldCol);
  old_box_->hide();
  box->addWidget(old_box_);
  new_ = input(QStringLiteral("S0-05-new"), page, true);
  box->addLayout(fieldColumn(label(QStringLiteral("새 비밀번호"), "label", page), new_));
  confirm_ = input(QStringLiteral("S0-05-confirm"), page, true);
  box->addLayout(fieldColumn(label(QStringLiteral("새 비밀번호 확인"), "label", page), confirm_));

  // 규칙 줄 — 입력하는 대로 ✓(okt) · ✕(rect). 아직 비었으면 · (tx3)
  rules_ = new QWidget(page);
  rules_->setObjectName(QStringLiteral("S0-05-rules"));
  auto* rbox = new QVBoxLayout(rules_);
  rbox->setContentsMargins(0, 0, 0, 0);
  rbox->setSpacing(m::kSpaceXs);
  for (const char* id : {"length", "kinds", "match", "user_id", "repeat", "sequence", "reuse"}) {
    QLabel* l = label({}, "muted", rules_);
    l->setObjectName(QStringLiteral("S0-05-rule-") + QString::fromLatin1(id));
    rbox->addWidget(l);
  }
  box->addWidget(rules_);
  change_error_ = label({}, "err", page);
  change_error_->setObjectName(QStringLiteral("S0-05-error"));
  wrapped(change_error_);
  change_error_->hide();
  box->addWidget(change_error_);

  auto* buttons = new QHBoxLayout;
  buttons->setSpacing(m::kSpaceMd);
  change_cancel_ = ui::kit::ghostButton(QStringLiteral("취소"), page);
  change_cancel_->setObjectName(QStringLiteral("S0-05-cancel"));
  change_submit_ = bigPrimary(QStringLiteral("변경하고 계속"), QStringLiteral("S0-05-submit"), page);
  buttons->addWidget(change_cancel_, 1);
  buttons->addWidget(change_submit_, 2);
  box->addLayout(buttons);

  for (QLineEdit* e : {old_, new_, confirm_}) {
    connect(e, &QLineEdit::textChanged, this, &LoginScreen::refreshRules);
    connect(e, &QLineEdit::returnPressed, this, [this] {
      if (change_submit_->isEnabled()) emit changeRequested();
    });
  }
  // 새 비밀번호를 고치면 서버가 거절했던 규칙 · 저장 실패 안내를 거둔다
  connect(new_, &QLineEdit::textEdited, this, [this] {
    server_violations_.clear();
    if (change_failed_) setChangeError({});
  });
  connect(old_, &QLineEdit::textEdited, this, [this] {
    if (change_failed_) setChangeError({});
  });
  connect(change_submit_, &QPushButton::clicked, this, [this] {
    if (changeReady() && status_ == Status::Idle) emit changeRequested();
  });
  connect(change_cancel_, &QPushButton::clicked, this, &LoginScreen::changeCancelled);
  change_cancel_->setToolTip(QStringLiteral("로그인 화면으로 돌아갑니다(이 세션은 끝납니다)"));  // setChangeInfo 가 바꾼다
  refreshRules();
  return page;
}

void LoginScreen::setChangeInfo(const QString& user, const QString& note, bool need_old, bool cancel_signs_out) {
  change_username_ = user;
  setChangeNote(note);
  change_cancel_->setToolTip(cancel_signs_out ? QStringLiteral("로그인 화면으로 돌아갑니다(이 세션은 끝납니다)")
                                              : QStringLiteral("이번에는 바꾸지 않고 계속합니다(다음 로그인 때 다시 묻습니다)"));
  old_box_->setVisible(need_old);
  old_->clear();
  new_->clear();
  confirm_->clear();
  server_violations_.clear();
  setChangeError({});
}

void LoginScreen::setChangeNote(const QString& note) {
  change_user_->setText(note.isEmpty() ? change_username_ : QStringLiteral("%1 · %2").arg(change_username_, note));
}

QString LoginScreen::oldPassword() const { return old_->text(); }

QString LoginScreen::newPassword() const { return new_->text(); }

bool LoginScreen::changeReady() const {
  return passwordViolations(new_->text(), change_username_).isEmpty() && server_violations_.isEmpty() &&
         !new_->text().isEmpty() && new_->text() == confirm_->text() && (old_box_->isHidden() || !old_->text().isEmpty());
}

void LoginScreen::setChangeError(const QString& message, const QStringList& violations, bool old_wrong) {
  change_failed_ = !message.isEmpty() || !violations.isEmpty();
  server_violations_.clear();
  for (const QString& v : violations)
    if (v == QLatin1String("reuse")) server_violations_ << v;  // 나머지는 여기서도 같은 판정으로 보인다
  setWrappedText(change_error_, message.isEmpty() ? QString() : QStringLiteral("✕ ") + message, kContent);
  change_error_->setVisible(!message.isEmpty());
  if (old_wrong) {
    old_box_->show();
    old_->clear();
    old_->setFocus();
  }
  old_->setProperty("state", old_wrong ? QVariant(QStringLiteral("error")) : QVariant());
  ui::kit::repolish(old_);
  refreshRules();
  refreshState();
}

void LoginScreen::refreshRules() {
  const QString pw = new_->text();
  const QStringList v = passwordViolations(pw, change_username_) + server_violations_;
  const bool empty = pw.isEmpty();
  // id → (어겼는가, 맞을 때 글, 어겼을 때 글, 맞아도 보이는가)
  auto show = [&](const char* id, bool bad, const QString& ok_text, const QString& bad_text, bool always) {
    auto* l = rules_->findChild<QLabel*>(QStringLiteral("S0-05-rule-") + QString::fromLatin1(id));
    const char* tone = empty && always ? "muted" : bad ? "err" : "ok";
    l->setProperty("tone", QString::fromLatin1(tone));
    l->setText((empty && always ? QStringLiteral("· ") : bad ? QStringLiteral("✕ ") : QStringLiteral("✓ ")) +
               (bad && !empty ? bad_text : ok_text));
    l->setVisible(always || bad);
    ui::kit::repolish(l);
  };
  const bool kinds = v.contains(QStringLiteral("upper")) || v.contains(QStringLiteral("lower")) ||
                     v.contains(QStringLiteral("digit")) || v.contains(QStringLiteral("special"));
  // 캔버스 "9자 이상" — 64자를 넘었을 때만 "64자 이하" 로 어긴 쪽을 말한다
  show("length", v.contains(QStringLiteral("length")), violationText(QStringLiteral("length")),
       violationText(pw.toUcs4().size() > 64 ? QStringLiteral("too_long") : QStringLiteral("length")), true);
  show("kinds", kinds, violationText(QStringLiteral("kinds")), violationText(QStringLiteral("kinds")), true);
  const bool mismatch = confirm_->text() != pw || confirm_->text().isEmpty();
  show("match", mismatch, QStringLiteral("두 칸이 같음"), QStringLiteral("두 칸이 같지 않음"), true);
  for (const char* id : {"user_id", "repeat", "sequence", "reuse"}) {
    const QString code = QString::fromLatin1(id);
    show(id, !empty && v.contains(code), violationText(code), violationText(code), false);
  }
  const bool ready = changeReady();
  change_submit_->setEnabled(ready && status_ == Status::Idle);
  change_submit_->setToolTip(ready ? QString()
                                   : !old_box_->isHidden() && old_->text().isEmpty()
                                         ? QStringLiteral("현재 비밀번호를 넣어 주세요")
                                         : QStringLiteral("규칙을 모두 맞추면 바꿀 수 있습니다"));
}

void LoginScreen::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  theme_->adjustSize();
  theme_->move(width() - theme_->width() - m::kSpaceXl, m::kSpaceLg + 2);
}

void LoginScreen::setMode(Mode mode) {
  mode_ = mode;
  QWidget* current = mode == Mode::SignIn ? signin_ : mode == Mode::Lock ? lock_ : change_;
  pages_->setCurrentWidget(current);
  // 단계마다 카드 높이가 다르다 — 보이는 쪽 크기만 따르게 한다
  for (QWidget* p : {signin_, lock_, change_})
    p->setSizePolicy(QSizePolicy::Preferred, p == current ? QSizePolicy::Preferred : QSizePolicy::Ignored);
  pages_->adjustSize();
  confirm_box_->hide();
  switch_->show();
  setProperty("mode", mode == Mode::SignIn ? QStringLiteral("signin")
                      : mode == Mode::Lock ? QStringLiteral("lock")
                                           : QStringLiteral("change"));
  refreshState();
}

void LoginScreen::setStatus(Status status) {
  status_ = status;
  refreshState();
}

void LoginScreen::refreshState() {
  const bool idle = status_ == Status::Idle;
  status_label_->setText(status_ == Status::Busy
                             ? (mode_ == Mode::SignIn  ? QStringLiteral("로그인 중…")
                                : mode_ == Mode::Lock  ? QStringLiteral("비밀번호 확인 중…")
                                                       : QStringLiteral("비밀번호 바꾸는 중…"))
                             : QStringLiteral("서버 전환 중… 다른 노드에 연결하고 있습니다"));
  status_label_->setVisible(!idle);
  for (QWidget* w : {static_cast<QWidget*>(servers_), static_cast<QWidget*>(user_), static_cast<QWidget*>(unlock_),
                     static_cast<QWidget*>(switch_), static_cast<QWidget*>(confirm_cancel_),
                     static_cast<QWidget*>(confirm_logout_), static_cast<QWidget*>(old_), static_cast<QWidget*>(new_),
                     static_cast<QWidget*>(confirm_), static_cast<QWidget*>(change_cancel_)})
    w->setEnabled(idle);
  // 잠긴 동안에는 서버가 비밀번호를 맞춰 보지도 않으므로 비밀번호 칸 · 로그인 버튼을 끈다(풀리는 시각을 모르면 막지 않는다)
  const bool locked = (failure_.kind == LoginFailure::Kind::Locked && failure_.locked_until_us > 0) || startup_blocked_;
  password_->setEnabled(idle && !locked);
  submit_->setEnabled(idle && !locked);
  submit_->setToolTip(locked ? QStringLiteral("계정이 잠겨 있습니다 — 풀리는 시각이 지나면 켜집니다") : QString());
  unlock_button_->setEnabled(idle);
  change_submit_->setEnabled(idle && changeReady());
  const char* state = status_ == Status::Busy        ? "busy"
                      : status_ == Status::Switching ? "switching"
                      : mode_ == Mode::Change && change_failed_ ? "save_failed"
                                                     : nullptr;
  if (!state) {
    switch (failure_.kind) {
      case LoginFailure::Kind::None: state = "idle"; break;
      case LoginFailure::Kind::BadCredentials: state = "bad_credentials"; break;
      case LoginFailure::Kind::Locked: state = "locked"; break;
      case LoginFailure::Kind::Fingerprint: state = "fingerprint"; break;
      case LoginFailure::Kind::Expired: state = "cert_expired"; break;  // 지문 카드 없음 — 무시 · 새로 고정 불가(결정 M)
      case LoginFailure::Kind::Unreachable: state = "unreachable"; break;
      case LoginFailure::Kind::Other: state = "other"; break;
      case LoginFailure::Kind::LoginFailed: state = "login_failed"; break;
    }
  }
  setProperty("loginState", QString::fromLatin1(state));
}

void LoginScreen::focusFirst() {
  if (mode_ == Mode::Lock) return unlock_->setFocus();
  if (mode_ == Mode::Change) return (old_box_->isHidden() ? new_ : old_)->setFocus();
  if (servers().isEmpty()) return servers_->setFocus();
  if (user_->text().isEmpty()) return user_->setFocus();
  password_->setFocus();
}

void LoginScreen::setServers(const QStringList& servers) {
  servers_->setCurrentText(servers.join(QStringLiteral(", ")));
  servers_->lineEdit()->setCursorPosition(0);  // 긴 이중화 주소는 앞(첫 노드)부터 보인다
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

void LoginScreen::setStartupNotice(const QString& text, bool blocking) {
  startup_blocked_ = blocking;
  LoginFailure f;
  f.kind = LoginFailure::Kind::Other;
  f.message = text;
  setFailure(text.isEmpty() ? LoginFailure{} : f);
  submit_->setToolTip(blocking ? QStringLiteral("시동 자체시험에 실패해 로그인할 수 없습니다") : QString());
}
void LoginScreen::setPassword(const QString& password) { password_->setText(password); }

void LoginScreen::setClock(std::function<qint64()> now_us) {
  now_us_ = std::move(now_us);
  refreshFailure();
}

void LoginScreen::setFailure(const LoginFailure& failure) {
  failure_ = failure;
  if (failure_.kind == LoginFailure::Kind::Unreachable && failure_.retry_at_us == 0)
    failure_.retry_at_us = now_us_() + qint64{kRetryS} * 1'000'000;
  refreshFailure();
}

void LoginScreen::submitSignIn() {
  if (!submit_->isEnabled() || startup_blocked_) return;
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
  // 연결 불가: 시각이 되면 같은 입력으로 다시 로그인한다(비밀번호가 비었으면 안내만 거둔다)
  if (failure_.kind == LoginFailure::Kind::Unreachable && failure_.retry_at_us <= now) {
    failure_ = {};
    // 시동 자체시험이 거부했으면 다시 로그인하지 않는다(서버로 로그인하지 않는다 — R21.7)
    if (status_ == Status::Idle && !startup_blocked_ && !password_->text().isEmpty() && !servers().isEmpty() &&
        !user().isEmpty()) {
      refreshFailure();
      return emit signInRequested();
    }
  }
  const auto kind = failure_.kind;
  bad_->setVisible(kind == LoginFailure::Kind::BadCredentials || kind == LoginFailure::Kind::LoginFailed ||
                   kind == LoginFailure::Kind::Unreachable ||
                   kind == LoginFailure::Kind::Other);
  setWrappedText(bad_,
                 kind == LoginFailure::Kind::BadCredentials ? badCredentialsText(failure_.remaining)
                 : kind == LoginFailure::Kind::LoginFailed  ? loginFailedText()
                 : kind == LoginFailure::Kind::Unreachable
                     ? QStringLiteral("✕ 모든 노드에 접속할 수 없습니다 · %1초 뒤 다시 시도")
                           .arg((failure_.retry_at_us - now + 999'999) / 1'000'000)
                     : QStringLiteral("✕ ") + failure_.message,
                 kContent);
  locked_->setVisible(kind == LoginFailure::Kind::Locked);
  locked_text_->setText(failure_.locked_until_us > 0
                            ? QStringLiteral("%1 에 풀림 · 남은 %2")
                                  .arg(hhmm(failure_.locked_until_us), remainingText(failure_.locked_until_us, now))
                            : QStringLiteral("잠시 뒤 다시 시도하세요"));
  fingerprint_->setVisible(kind == LoginFailure::Kind::Fingerprint);
  setWrappedText(fingerprint_text_,
                 failure_.message + QStringLiteral("\n서버 관리자에게 받은 지문과 같은지 확인하기 전에는 연결하지 않습니다."),
                 kBandText);
  (kind == LoginFailure::Kind::Locked && failure_.locked_until_us > 0) || kind == LoginFailure::Kind::Unreachable
      ? countdown_->start()
      : countdown_->stop();
  password_->setProperty("state", kind == LoginFailure::Kind::BadCredentials || kind == LoginFailure::Kind::LoginFailed
                                      ? QVariant(QStringLiteral("error"))
                                      : QVariant());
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
  setWrappedText(unlock_error_, message.isEmpty() ? QString() : QStringLiteral("✕ ") + message, kContent);
  unlock_error_->setVisible(!message.isEmpty());
  unlock_->setProperty("state", message.isEmpty() ? QVariant() : QVariant(QStringLiteral("error")));
  ui::kit::repolish(unlock_);
}

}  // namespace nvr::client::screens::login
