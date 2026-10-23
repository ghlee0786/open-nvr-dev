#include "ui/help_button.h"

#include <utility>

#include <QFrame>
#include <QLabel>
#include <QVBoxLayout>

namespace nvr::client::ui {

HelpButton::HelpButton(QString title, QString body, QString detail, QWidget* parent)
    : QToolButton(parent), title_(std::move(title)), body_(std::move(body)), detail_(std::move(detail)) {
  setObjectName(QStringLiteral("helpButton"));
  setText(QStringLiteral("?"));
  setToolTip(title_);
  setCursor(Qt::WhatsThisCursor);
  connect(this, &QToolButton::clicked, this, &HelpButton::showPopup);
}

void HelpButton::showPopup() {
  // 열 때마다 새로 만들어 [자세히] 를 접힌 상태로 시작한다.
  delete popup_;
  popup_ = new QFrame(this, Qt::Popup);
  popup_->setObjectName(QStringLiteral("helpPopup"));
  popup_->setMaximumWidth(360);
  auto* box = new QVBoxLayout(popup_);
  box->setContentsMargins(12, 10, 12, 10);
  box->setSpacing(6);

  auto* title = new QLabel(title_, popup_);
  title->setObjectName(QStringLiteral("helpTitle"));
  auto* body = new QLabel(body_, popup_);
  body->setObjectName(QStringLiteral("helpBody"));
  body->setWordWrap(true);
  box->addWidget(title);
  box->addWidget(body);

  if (!detail_.isEmpty()) {
    auto* detail = new QLabel(detail_, popup_);
    detail->setObjectName(QStringLiteral("helpDetail"));
    detail->setWordWrap(true);
    detail->hide();
    auto* more = new QToolButton(popup_);
    more->setObjectName(QStringLiteral("helpMore"));
    more->setText(QStringLiteral("[자세히]"));
    more->setCheckable(true);
    connect(more, &QToolButton::toggled, popup_, [this, more, detail](bool open) {
      detail->setVisible(open);
      more->setText(open ? QStringLiteral("[접기]") : QStringLiteral("[자세히]"));
      popup_->adjustSize();
    });
    box->addWidget(more, 0, Qt::AlignLeft);
    box->addWidget(detail);
  }

  popup_->adjustSize();
  popup_->move(mapToGlobal(QPoint(0, height())));
  popup_->show();
}

}  // namespace nvr::client::ui
