#include "screens/emap/emap_state_view.h"

#include <algorithm>

#include <QEvent>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSvgRenderer>
#include <QVBoxLayout>

#include "ui/help_button.h"
#include "ui/icons.h"
#include "ui/kit/buttons.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::emap {

namespace m = ui::metrics;

namespace {

constexpr int kCardMax = 360;   // 와이어프레임 카드 최대 너비
constexpr int kMapIcon = 36;    // 빈 상태 지도 아이콘
constexpr int kHatch = 10;      // 빗금 한 줄 폭(캔버스 repeating-linear-gradient 10px)

QColor tok(const char* name) { return ui::ThemeManager::instance().color(QString::fromLatin1(name)); }

}  // namespace

QPixmap lineIcon(const char* path, int px, const QColor& color, qreal dpr, double stroke) {
  const QByteArray svg = QStringLiteral(
                             "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"%1\" "
                             "stroke-width=\"%2\" stroke-linecap=\"round\" stroke-linejoin=\"round\"><path d=\"%3\"/></svg>")
                             .arg(color.name())
                             .arg(stroke)
                             .arg(QString::fromLatin1(path))
                             .toUtf8();
  QSvgRenderer r(svg);
  QPixmap pm(QSize(px, px) * dpr);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  r.render(&p);
  p.end();
  pm.setDevicePixelRatio(dpr);
  return pm;
}

MapStateView::MapStateView(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("S17-01-state"));
  ui::kit::setThemedStyle(
      this, QStringLiteral("QFrame#S17-01-card { background: {{pn}}; border: 1px solid {{ln2}}; border-radius: {{r-xl}}; }"
                           " QFrame#S17-01-card[tone=\"error\"] { background: {{bb}}; border-color: {{bl}}; }"
                           " QFrame#S17-01-card[tone=\"loading\"] { background: transparent; border: none; }"
                           " QFrame#S17-01-card QLabel { background: transparent; border: none; }"
                           " QLabel#S17-01-state-title { color: {{tx}}; }"
                           " QLabel#S17-01-state-title[tone=\"error\"] { color: {{rect}}; }"
                           " QLabel#S17-01-state-title[tone=\"loading\"] { color: {{tx3}}; }"
                           " QLabel#S17-01-state-sub { color: {{tx3}}; }"
                           " QWidget#S17-01-skeleton { background: {{rs}}; border-radius: {{r-lg}}; }"));
  card_ = new QFrame(this);
  card_->setObjectName(QStringLiteral("S17-01-card"));
  card_->setAttribute(Qt::WA_StyledBackground);
  auto* col = new QVBoxLayout(card_);
  col->setContentsMargins(m::kSpace2xl - 2, m::kSpace2xl - 2, m::kSpace2xl - 2, m::kSpace2xl - 2);
  col->setSpacing(m::kSpaceMd + 2);
  col->setAlignment(Qt::AlignHCenter);
  skeleton_ = new QWidget(card_);
  skeleton_->setObjectName(QStringLiteral("S17-01-skeleton"));
  skeleton_->setAttribute(Qt::WA_StyledBackground);
  col->addWidget(skeleton_, 0, Qt::AlignHCenter);
  icon_ = new QLabel(card_);
  icon_->setAlignment(Qt::AlignCenter);
  col->addWidget(icon_, 0, Qt::AlignHCenter);
  auto* head = new QHBoxLayout;
  head->setSpacing(m::kSpaceSm);
  head->addStretch(1);
  // 오류 · 불러오는 중은 기호를 제목 앞에 한 줄로(캔버스 "✕ 평면도를 …" · "○ 평면도 불러오는 중…")
  inline_icon_ = new QLabel(card_);
  head->addWidget(inline_icon_);
  title_ = new QLabel(card_);
  title_->setObjectName(QStringLiteral("S17-01-state-title"));
  title_->setAlignment(Qt::AlignCenter);
  head->addWidget(title_);
  help_ = new ui::HelpButton(
      QStringLiteral("평면도가 없을 때"),
      QStringLiteral("이 지역에는 아직 평면도가 없습니다. 카메라는 오른쪽 목록에서 그대로 쓸 수 있습니다."),
      QStringLiteral("평면도는 지역 노드마다 PNG 또는 SVG 로 올립니다(최대 20 MB). 올리기는 camera.manage 권한이 필요하고, "
                     "권한이 없으면 버튼이 꺼져 있으니 관리자에게 요청합니다."),
      card_);
  head->addWidget(help_);
  head->addStretch(1);
  col->addLayout(head);
  sub_ = new QLabel(card_);
  sub_->setObjectName(QStringLiteral("S17-01-state-sub"));
  sub_->setWordWrap(true);
  sub_->setAlignment(Qt::AlignCenter);
  sub_->setFont(ui::uiFont(m::kTextSm));
  col->addWidget(sub_);
  action_ = ui::kit::primaryButton(QString(), card_);
  action_->setObjectName(QStringLiteral("S17-01-state-action"));
  connect(action_, &QPushButton::clicked, this, [this] {
    if (on_action) on_action();
  });
  col->addWidget(action_, 0, Qt::AlignHCenter);
  retry_ = ui::kit::secondaryButton(QStringLiteral("다시 시도"), card_);
  retry_->setObjectName(QStringLiteral("S17-01-state-retry"));
  connect(retry_, &QPushButton::clicked, this, [this] {
    if (on_retry) on_retry();
  });
  col->addWidget(retry_, 0, Qt::AlignHCenter);

  if (parent) parent->installEventFilter(this);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] { setState(state_); });
  showReady();
}

void MapStateView::setState(State s) {
  state_ = s;
  static const char* ids[] = {"ready", "loading", "empty", "error"};
  setProperty("screenState", QString::fromLatin1(ids[int(s)]));
  const char* tone = s == State::Error ? "error" : s == State::Loading ? "loading" : "";
  card_->setProperty("tone", QString::fromLatin1(tone));
  title_->setProperty("tone", QString::fromLatin1(tone));
  ui::kit::repolish(card_);
  ui::kit::repolish(title_);
  const qreal dpr = devicePixelRatioF();
  icon_->setVisible(s == State::Empty);
  inline_icon_->setVisible(s == State::Error || s == State::Loading);
  switch (s) {
    case State::Empty:
      icon_->setPixmap(lineIcon(kIconMap, kMapIcon, tok("tx4"), dpr, 1.6));
      title_->setFont(ui::uiFont(m::kTextBody + 1, QFont::DemiBold));
      break;
    case State::Error:
      inline_icon_->setPixmap(ui::iconPixmap(QStringLiteral("x-circle-fill"), m::kIcon, tok("rect"), dpr));
      title_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
      break;
    case State::Loading:
      inline_icon_->setPixmap(ui::iconPixmap(QStringLiteral("circle-notch"), m::kIcon, tok("tx3"), dpr));
      title_->setFont(ui::uiFont(m::kTextBody));
      break;
    case State::Ready: break;
  }
  // 빈 상태만 그림자(캔버스 0 14px 32px --sh)
  if (s == State::Empty) {
    if (!card_->graphicsEffect()) {
      auto* shadow = new QGraphicsDropShadowEffect(card_);
      shadow->setOffset(0, m::kSpaceLg + 2);
      shadow->setBlurRadius(m::kSpace3xl);
      card_->setGraphicsEffect(shadow);
    }
    static_cast<QGraphicsDropShadowEffect*>(card_->graphicsEffect())->setColor(tok("sh"));
  } else {
    card_->setGraphicsEffect(nullptr);
  }
  setVisible(s != State::Ready);
  if (s != State::Ready) {
    raise();
    fit();
  }
  update();
}

void MapStateView::showReady() { setState(State::Ready); }

void MapStateView::showLoading(const QString& text) {
  title_->setText(text);
  sub_->hide();
  help_->hide();
  action_->hide();
  retry_->hide();
  skeleton_->show();
  setState(State::Loading);
}

void MapStateView::showEmpty(const QString& title, const QString& sub, const QString& action, bool enabled,
                             const QString& tip) {
  title_->setText(title);
  sub_->setText(sub);
  sub_->setVisible(!sub.isEmpty());
  help_->show();
  action_->setText(action);
  action_->setVisible(!action.isEmpty());
  action_->setEnabled(enabled);
  action_->setToolTip(tip);
  retry_->hide();
  skeleton_->hide();
  setState(State::Empty);
}

void MapStateView::showError(const QString& title, const QString& sub) {
  title_->setText(title);
  sub_->setText(sub);
  sub_->setVisible(!sub.isEmpty());
  help_->hide();
  action_->hide();
  retry_->show();
  skeleton_->hide();
  setState(State::Error);
}

void MapStateView::fit() {
  if (QWidget* p = parentWidget()) setGeometry(p->rect());
  const QRect area = rect().adjusted(m::kSpaceXl, m::kSpaceXl, -m::kSpaceXl, -m::kSpaceXl);
  if (state_ == State::Loading) {
    // 자리표시: 판의 60% × 50%
    skeleton_->setFixedSize(area.width() * 6 / 10, area.height() / 2);
    card_->setFixedWidth(area.width());
  } else {
    // 내용 너비만큼, 최대 360(캔버스 max-width: 360px)
    card_->setMinimumWidth(0);
    card_->setMaximumWidth(std::min(kCardMax, area.width()));
    // 줄바꿈 QLabel 은 sizeHint 를 좁게 잡아 짧은 안내("카메라 3대 · 목록에서 보기")도 두 줄로 접는다 —
    // 한 줄에 들어가면 그 너비를 최소로 준다(카드 최대 360 안에서)
    const QMargins pad = card_->layout()->contentsMargins();
    const int room = card_->maximumWidth() - pad.left() - pad.right();
    sub_->setMinimumWidth(std::min(room, sub_->fontMetrics().horizontalAdvance(sub_->text()) + 2));
  }
  card_->adjustSize();
  const QSize sz = card_->sizeHint().boundedTo(QSize(card_->maximumWidth(), area.height()));
  card_->resize(state_ == State::Loading ? card_->width() : sz.width(), sz.height());
  card_->move(area.center().x() - card_->width() / 2, area.center().y() - card_->height() / 2);
}

bool MapStateView::eventFilter(QObject* watched, QEvent* event) {
  if (watched == parentWidget() && event->type() == QEvent::Resize && state_ != State::Ready) fit();
  return QWidget::eventFilter(watched, event);
}

void MapStateView::paintEvent(QPaintEvent*) {
  if (state_ != State::Empty) return;  // 오류 · 불러오는 중은 지도 틀(판) 바탕 그대로
  // 빗금 바탕(캔버스 repeating-linear-gradient(135deg, --hatch1 0 10px, --hatch2 10px 20px)) — 틀의 둥근 모서리 안
  QPainter p(this);
  QPainterPath clip;
  clip.addRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), m::kRadiusLg, m::kRadiusLg);
  p.setClipPath(clip);
  p.fillRect(rect(), tok("hatch1"));
  p.setPen(Qt::NoPen);
  p.setBrush(tok("hatch2"));
  p.setRenderHint(QPainter::Antialiasing);
  p.translate(rect().center());
  p.rotate(45);
  const int reach = width() + height();
  for (int x = -reach; x < reach; x += kHatch * 2) p.drawRect(QRect(x + kHatch, -reach, kHatch, reach * 2));
}

}  // namespace nvr::client::screens::emap
