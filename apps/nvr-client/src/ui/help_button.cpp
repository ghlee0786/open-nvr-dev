#include "ui/help_button.h"

#include <utility>

#include <QEvent>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QScreen>
#include <QAbstractTextDocumentLayout>
#include <QPainter>
#include <QTextDocument>
#include <QVBoxLayout>
#include <QtMath>

#include "ui/icons.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::ui {

namespace {

// t-help(12.5 · 줄 높이 1.6) 본문. QLabel 은 줄 높이를 줄 수 없어 그릴 때만 서식 있는 글(line-height)로 배치한다 —
// text() 는 원문 그대로 둔다(시험 · 접근 이름이 원문을 본다).
class HelpText : public QLabel {
 public:
  HelpText(const QString& text, QWidget* parent) : QLabel(text, parent) {
    setWordWrap(true);
    setFont(uiFontF(metrics::kTextHelp));
  }
  bool hasHeightForWidth() const override { return true; }
  int heightForWidth(int w) const override {
    QTextDocument doc;
    layOut(doc, w);
    return qCeil(doc.size().height());
  }
  QSize sizeHint() const override {
    const int w = metrics::kHelpPopupWidth - 2 * metrics::kSpaceLg;
    return {w, heightForWidth(w)};
  }
  QSize minimumSizeHint() const override { return {0, sizeHint().height()}; }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    QTextDocument doc;
    layOut(doc, width());
    QAbstractTextDocumentLayout::PaintContext ctx;
    ctx.palette.setColor(QPalette::Text, palette().color(foregroundRole()));
    doc.documentLayout()->draw(&p, ctx);
  }

 private:
  void layOut(QTextDocument& doc, int w) const {
    doc.setDefaultFont(font());
    doc.setDocumentMargin(0);
    doc.setTextWidth(w);
    doc.setHtml(QStringLiteral("<div style=\"line-height:%1%;\">%2</div>")
                    .arg(metrics::kLineHeightHelpPercent)
                    .arg(text().toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>"))));
  }
};

}  // namespace

HelpButton::HelpButton(QString title, QString body, QString detail, QWidget* parent)
    : QToolButton(parent), title_(std::move(title)), body_(std::move(body)), detail_(std::move(detail)) {
  setObjectName(QStringLiteral("helpButton"));
  setText(QStringLiteral("?"));
  setToolTip(title_);
  setAccessibleName(title_ + QStringLiteral(" 도움말"));
  setCursor(Qt::WhatsThisCursor);
  setProperty("open", false);
  connect(this, &QToolButton::clicked, this, &HelpButton::showPopup);
}

bool HelpButton::eventFilter(QObject* watched, QEvent* event) {
  // 팝업이 닫히면(Esc · 바깥 클릭 · ✕) 열림 표시를 끄고 포커스를 ? 로 돌려준다(디자인 시스템 11절)
  if (watched == popup_ && event->type() == QEvent::Hide) {
    setProperty("open", false);
    kit::repolish(this);
    if (isVisible()) setFocus(Qt::PopupFocusReason);
  }
  return QToolButton::eventFilter(watched, event);
}

void HelpButton::showPopup() {
  // 열 때마다 새로 만들어 [자세히] 를 접힌 상태로 시작한다.
  delete popup_;
  popup_ = new QFrame(this, Qt::Popup | Qt::FramelessWindowHint);
  popup_->setObjectName(QStringLiteral("helpPopup"));
  // 모서리 r-lg 를 QSS 로 그리려면 창 바탕이 투명해야 한다(둥근 모서리 밖이 검게 남지 않게)
  popup_->setAttribute(Qt::WA_TranslucentBackground);
  popup_->setAttribute(Qt::WA_StyledBackground);
  popup_->setFixedWidth(metrics::kHelpPopupWidth);
  auto* box = new QVBoxLayout(popup_);
  box->setContentsMargins(metrics::kSpaceLg, metrics::kSpaceLg, metrics::kSpaceLg, metrics::kSpaceLg);
  box->setSpacing(metrics::kSpaceMd);

  // 제목 줄: 제목(13 600) + 닫기(고스트 20 · x 16)
  auto* head = new QHBoxLayout;
  head->setSpacing(metrics::kSpaceMd);
  auto* title = new QLabel(title_, popup_);
  title->setObjectName(QStringLiteral("helpTitle"));
  title->setFont(uiFont(metrics::kTextBody, QFont::DemiBold));
  title->setWordWrap(true);
  // 열면 포커스가 제목으로 간다 — 화면 낭독기가 제목부터 읽게
  title->setFocusPolicy(Qt::StrongFocus);
  title->setAccessibleName(title_);
  auto* close = new QToolButton(popup_);
  close->setObjectName(QStringLiteral("helpClose"));
  close->setIcon(themedIcon(QStringLiteral("x")));
  close->setIconSize(QSize(metrics::kIcon, metrics::kIcon));
  close->setToolTip(QStringLiteral("닫기"));
  close->setAccessibleName(QStringLiteral("닫기"));
  close->setAutoRaise(true);
  connect(close, &QToolButton::clicked, popup_, &QWidget::close);
  head->addWidget(title, 1, Qt::AlignTop);
  head->addWidget(close, 0, Qt::AlignTop);
  box->addLayout(head);

  auto* body = new HelpText(body_, popup_);
  body->setObjectName(QStringLiteral("helpBody"));
  box->addWidget(body);

  if (!detail_.isEmpty()) {
    // 자세히: 구분선 아래 [자세히] 를 누르면 펼친다(12 · tx3)
    auto* section = new QWidget(popup_);
    section->setObjectName(QStringLiteral("helpDetailBox"));
    section->setAttribute(Qt::WA_StyledBackground);
    auto* sbox = new QVBoxLayout(section);
    sbox->setContentsMargins(0, metrics::kSpaceMd, 0, 0);
    sbox->setSpacing(metrics::kSpaceXs);
    auto* detail = new QLabel(detail_, section);
    detail->setObjectName(QStringLiteral("helpDetail"));
    detail->setFont(uiFont(metrics::kTextSm));
    detail->setWordWrap(true);
    detail->hide();
    auto* more = new QToolButton(section);
    more->setObjectName(QStringLiteral("helpMore"));
    more->setText(QStringLiteral("[자세히]"));
    more->setCheckable(true);
    more->setAutoRaise(true);
    connect(more, &QToolButton::toggled, popup_, [this, more, detail](bool open) {
      detail->setVisible(open);
      more->setText(open ? QStringLiteral("[접기]") : QStringLiteral("[자세히]"));
      popup_->adjustSize();
    });
    sbox->addWidget(more, 0, Qt::AlignLeft);
    sbox->addWidget(detail);
    box->addWidget(section);
  }

  popup_->installEventFilter(this);
  popup_->adjustSize();
  // 아래 · 오른쪽으로 연다. 화면 가장자리에서는 위 · 왼쪽으로(넘치지 않게).
  const QPoint below = mapToGlobal(QPoint(-metrics::kSpaceSm, height() + metrics::kSpaceSm));
  QPoint at = below;
  const QScreen* screen = this->screen() ? this->screen() : QGuiApplication::primaryScreen();
  if (screen) {
    const QRect avail = screen->availableGeometry();
    if (at.x() + popup_->width() > avail.right())
      at.setX(mapToGlobal(QPoint(width() + metrics::kSpaceSm, 0)).x() - popup_->width());
    if (at.y() + popup_->height() > avail.bottom())
      at.setY(mapToGlobal(QPoint(0, -metrics::kSpaceSm)).y() - popup_->height());
  }
  popup_->move(at);
  setProperty("open", true);
  kit::repolish(this);
  popup_->show();
  title->setFocus(Qt::PopupFocusReason);
}

}  // namespace nvr::client::ui
