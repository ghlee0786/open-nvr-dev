#include "ui/kit/screen_state.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStackedWidget>
#include <QVBoxLayout>

#include "ui/help_button.h"
#include "ui/kit/buttons.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::ui::kit {

ScreenState::ScreenState(QWidget* content, QWidget* parent)
    : QWidget(parent), stack_(new QStackedWidget(this)), banner_(new QWidget(this)),
      banner_text_(new QLabel(banner_)), card_(new QWidget(stack_)), head_(new QHBoxLayout), title_(new QLabel(card_)),
      body_(new QLabel(card_)), action_(secondaryButton({}, card_)) {
  setObjectName(QStringLiteral("screenState"));
  auto* box = new QVBoxLayout(this);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(0);

  // 오류 띠 — 직전 내용을 흐리게 둔 채 위에 원인과 [다시 시도]
  banner_->setObjectName(QStringLiteral("stateBanner"));
  banner_->setAttribute(Qt::WA_StyledBackground);
  setThemedStyle(banner_, QStringLiteral("#stateBanner { background: {{bb}}; border-bottom: 1px solid {{bl}}; }"
                                         " #stateBanner QLabel { color: {{rect}}; }"));
  auto* bbox = new QHBoxLayout(banner_);
  bbox->setContentsMargins(metrics::kSpaceLg, metrics::kSpaceSm, metrics::kSpaceLg, metrics::kSpaceSm);
  bbox->setSpacing(metrics::kSpaceMd);
  banner_text_->setObjectName(QStringLiteral("stateBannerText"));
  banner_text_->setWordWrap(true);
  auto* banner_retry = secondaryButton(QStringLiteral("다시 시도"), banner_);
  banner_retry->setObjectName(QStringLiteral("stateBannerRetry"));
  connect(banner_retry, &QPushButton::clicked, this, &ScreenState::retryRequested);
  bbox->addWidget(banner_text_, 1);
  bbox->addWidget(banner_retry);
  banner_->hide();
  box->addWidget(banner_);
  box->addWidget(stack_, 1);

  // 상태 카드 — 가운데 제목(t-xl) · 설명(tx3) · 다음 행동 버튼
  card_->setObjectName(QStringLiteral("stateCard"));
  setThemedStyle(card_, QStringLiteral("#stateTitle { color: {{tx}}; } #stateBody { color: {{tx3}}; }"));
  auto* cbox = new QVBoxLayout(card_);
  cbox->setSpacing(metrics::kSpaceMd);
  cbox->addStretch(1);
  head_->setSpacing(metrics::kSpaceSm);
  title_->setObjectName(QStringLiteral("stateTitle"));
  title_->setFont(uiFont(metrics::kTextXl, QFont::DemiBold));
  title_->setAlignment(Qt::AlignCenter);
  title_->setWordWrap(true);  // 좁은 도크(PTZ 260)에서 제목이 잘리지 않게 — 본문(body_)과 같이 줄을 바꾼다
  // 제목이 줄의 폭을 다 받는다(가운데 맞춤은 글자 정렬로) — 양옆 stretch 사이에 두면 줄바꿈 QLabel 의 sizeHint(글자 수 휴리스틱)만
  // 받아 넓은 화면에서도 접힌다(t183 5535 MAJOR). 넓으면 한 줄, 좁을 때만 줄바꿈
  head_->addWidget(title_, 1);
  cbox->addLayout(head_);
  body_->setObjectName(QStringLiteral("stateBody"));
  body_->setAlignment(Qt::AlignCenter);
  body_->setWordWrap(true);
  cbox->addWidget(body_);
  action_->setObjectName(QStringLiteral("stateAction"));
  cbox->addWidget(action_, 0, Qt::AlignHCenter);
  cbox->addStretch(2);
  connect(action_, &QPushButton::clicked, this, [this] {
    if (state_ == State::Error)
      emit retryRequested();
    else
      emit actionRequested();
  });
  stack_->addWidget(card_);

  setContent(content);
  showLoading();
}

void ScreenState::setContent(QWidget* content) {
  if (content == content_) return;
  if (content_) {
    stack_->removeWidget(content_);
    content_->deleteLater();
  }
  content_ = content;
  if (content_) stack_->insertWidget(0, content_);
  if (state_ == State::Ready) showReady();
}

QString ScreenState::stateId(State s) {
  switch (s) {
    case State::Loading: return QStringLiteral("loading");
    case State::Ready: return QStringLiteral("ready");
    case State::Empty: return QStringLiteral("empty");
    case State::Error: return QStringLiteral("error");
    case State::NoPermission: return QStringLiteral("no_permission");
    case State::ServerPending: return QStringLiteral("server_pending");
  }
  return {};
}

void ScreenState::setState(State s) {
  const bool changed = s != state_;
  state_ = s;
  setProperty("screenState", stateId(s));
  if (changed) emit stateChanged(s);
}

void ScreenState::showCard(State s, const QString& title, const QString& body, const QString& action) {
  banner_->hide();
  if (content_) content_->setEnabled(true);
  delete help_;
  help_ = nullptr;
  title_->setText(title);
  body_->setText(body);
  body_->setVisible(!body.isEmpty());
  action_->setText(action);
  action_->setVisible(!action.isEmpty());
  stack_->setCurrentWidget(card_);
  setState(s);
}

void ScreenState::showLoading(const QString& text) { showCard(State::Loading, text, {}, {}); }

void ScreenState::showReady() {
  banner_->hide();
  if (content_) {
    content_->setEnabled(true);
    stack_->setCurrentWidget(content_);
  }
  setState(State::Ready);
}

void ScreenState::showEmpty(const QString& reason, const QString& next, const QString& action) {
  showCard(State::Empty, reason, next, action);
}

void ScreenState::showError(const QString& reason) {
  const QString text = reason.isEmpty() ? QStringLiteral("불러오지 못했습니다") : reason;
  if (content_ && stack_->currentWidget() == content_ && (state_ == State::Ready || state_ == State::Error)) {
    banner_text_->setText(text);
    banner_->show();
    content_->setEnabled(false);  // 직전 값은 흐리게 남긴다
    setState(State::Error);
    return;
  }
  showCard(State::Error, text, {}, QStringLiteral("다시 시도"));
}

void ScreenState::showNoPermission(const QString& permission) {
  showCard(State::NoPermission, QStringLiteral("권한 없음"),
           permission.isEmpty() ? QStringLiteral("이 화면을 볼 권한이 없습니다. 관리자에게 요청하세요.")
                                : QStringLiteral("권한: %1 필요 — 관리자에게 요청하세요.").arg(permission),
           {});
}

void ScreenState::showServerPending(const QStringList& endpoints) {
  showCard(State::ServerPending, QStringLiteral("서버 준비 중"),
           QStringLiteral("연결한 서버에 이 기능이 아직 없습니다. 서버를 올리면 이 화면을 쓸 수 있습니다."), {});
  // 필요한 엔드포인트는 제목 옆 ? 도움말에(제목 줄 오른쪽 끝 규칙)
  help_ = new HelpButton(QStringLiteral("서버 준비 중"),
                         QStringLiteral("이 화면이 기다리는 서버 기능:\n") + endpoints.join(QLatin1Char('\n')), {}, card_);
  help_->setProperty("endpoints", endpoints);
  head_->addWidget(help_);  // 제목(폭을 다 받음) 뒤 — 제목 줄 오른쪽 끝
}

}  // namespace nvr::client::ui::kit
