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
#include "ui/popup_frame.h"
#include "ui/theme.h"

namespace nvr::client::ui {

namespace {

// 줄 높이 1.6 글 — 안내(t-help 12.5) · 자세히(12). QLabel 은 줄 높이를 줄 수 없어 그릴 때만 서식 있는 글(line-height)로
// 배치한다 — text() 는 원문 그대로 둔다(시험 · 접근 이름이 원문을 본다).
class HelpText : public QLabel {
 public:
  HelpText(const QString& text, double px, QWidget* parent) : QLabel(text, parent) {
    setWordWrap(true);
    setFont(uiFontF(px));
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
  // 화면이 objectName 을 바꿔도(E2E 이름) 모양(18 원 · ln3)은 QSS 의 이 속성으로 같게 받는다
  setProperty("helpButton", true);
  connect(this, &QToolButton::clicked, this, &HelpButton::toggle);
}

void HelpButton::toggle() {
  // 캔버스 Help.toggle — open 을 뒤집는다. 마우스로 열린 팝업 밖의 ? 를 누르면 그 누름은 팝업이 받아 닫고
  // (PopupFrame::setOpener — 다시 보내지 않는다) 여기까지 오지 않는다. 키보드 · click() 은 여기서 닫는다.
  if (popup_ && popup_->isVisible()) {
    popup_->close();
    return;
  }
  showPopup();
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
  // 열 때마다 새로 만든다(글 · 테마가 바뀌었어도 처음 모양으로).
  delete popup_;
  // 모서리 r-lg · 그림자 e1 밖은 투명, 바탕 pn · 테두리 ln3 · 그림자는 PopupFrame 이 그린다
  popup_ = new PopupFrame(this, metrics::kRadiusLg, Elevation::E1);
  popup_->setObjectName(QStringLiteral("helpPopup"));
  popup_->setPanelWidth(metrics::kHelpPopupWidth);
  popup_->setOpener(this);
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

  auto* body = new HelpText(body_, metrics::kTextHelp, popup_);
  body->setObjectName(QStringLiteral("helpBody"));
  box->addWidget(body);

  if (!detail_.isEmpty()) {
    // 자세히(캔버스 hasDetail): 구분선(ln) 아래 안쪽 8 · "자세히" 머리(11 600 tx3 · 자간 0.5) · 글(12 · 1.6 tx3). 늘 펼쳐 둔다.
    auto* section = new QWidget(popup_);
    section->setObjectName(QStringLiteral("helpDetailBox"));
    section->setAttribute(Qt::WA_StyledBackground);
    auto* sbox = new QVBoxLayout(section);
    sbox->setContentsMargins(0, metrics::kSpaceMd, 0, 0);
    sbox->setSpacing(metrics::kSpaceXs);
    auto* head = new QLabel(QStringLiteral("자세히"), section);
    head->setObjectName(QStringLiteral("helpDetailHead"));
    head->setProperty("note", true);
    QFont hf = uiFont(metrics::kTextXs, QFont::DemiBold);
    hf.setLetterSpacing(QFont::AbsoluteSpacing, metrics::kHelpDetailLetterSpacing);
    head->setFont(hf);
    auto* detail = new HelpText(detail_, metrics::kTextSm, section);
    detail->setObjectName(QStringLiteral("helpDetail"));
    sbox->addWidget(head);
    sbox->addWidget(detail);
    box->addWidget(section);
  }

  popup_->installEventFilter(this);
  popup_->adjustSize();
  // 판을 ? 아래 6px · 왼쪽 -6px 에 둔다(캔버스 top 24 · left -6). 위로 열면(up) ? 위 6px 에 판 아래 끝.
  // 화면 가장자리에서는 왼쪽 · 위로(넘치지 않게).
  const QSize panel = popup_->panelRect().size();
  const int above_y = mapToGlobal(QPoint(0, -metrics::kSpaceSm)).y() - panel.height();
  QPoint at = mapToGlobal(QPoint(-metrics::kSpaceSm, height() + metrics::kSpaceSm));
  if (opens_up_) at.setY(above_y);
  const QScreen* screen = this->screen() ? this->screen() : QGuiApplication::primaryScreen();
  if (screen) {
    const QRect avail = screen->availableGeometry();
    if (at.x() + panel.width() > avail.right())
      at.setX(mapToGlobal(QPoint(width() + metrics::kSpaceSm, 0)).x() - panel.width());
    if (!opens_up_ && at.y() + panel.height() > avail.bottom()) at.setY(above_y);
  }
  popup_->movePanelTo(at);
  setProperty("open", true);
  kit::repolish(this);
  popup_->show();
  title->setFocus(Qt::PopupFocusReason);
}

}  // namespace nvr::client::ui
