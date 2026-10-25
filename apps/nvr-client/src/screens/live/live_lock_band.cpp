#include "screens/live/live_lock_band.h"

#include <QBoxLayout>
#include <QEvent>
#include <QLineEdit>
#include <QMainWindow>
#include <QPushButton>
#include <QToolBar>

#include "ui/kit/buttons.h"
#include "ui/kit/style.h"

namespace nvr::client::screens::live {

ControlLockBand::ControlLockBand(QWidget* cover, QMainWindow* window, QToolBar* first, QObject* parent)
    : QObject(parent), window_(window), first_(first) {
  if (!cover) return;
  bar_ = cover->findChild<QWidget*>(QStringLiteral("S1-18-bar"));
  password_ = cover->findChild<QLineEdit*>(QStringLiteral("S1-18-password"));
  unlock_ = cover->findChild<QPushButton*>(QStringLiteral("S1-18-unlock"));
  switch_ = cover->findChild<QPushButton*>(QStringLiteral("S1-18-switch"));
  form_ = cover->findChild<QWidget*>(QStringLiteral("S1-18-form"));
  open_button_ = cover->findChild<QPushButton*>(QStringLiteral("S1-18-open"));
  close_ = cover->findChild<QPushButton*>(QStringLiteral("S1-18-close"));
  // 자물쇠 아이콘은 LockManager 의 것(S1-18-icon)을 그대로 쓴다
  if (bar_) bar_->installEventFilter(this);
  if (form_) {
    open_ = !form_->isHidden();
    form_->installEventFilter(this);
  }
  if (password_ && unlock_) {
    // [취소] — 비밀번호 칸과 [해제] 사이(캔버스 순서)
    if (auto* form = qobject_cast<QBoxLayout*>(password_->parentWidget()->layout())) {
      cancel_ = ui::kit::ghostButton(QStringLiteral("취소"), password_->parentWidget());
      cancel_->setObjectName(QStringLiteral("S1-18-close-unlock"));
      form->insertWidget(form->indexOf(unlock_), cancel_);
      connect(cancel_, &QPushButton::clicked, this, &ControlLockBand::closeUnlock);
    }
    // 닫힘에서 [잠금 해제] = openUnlock. 열림에서는 LockManager 의 해제(비밀번호가 비면 그쪽이 아무것도 하지 않는다)
    connect(unlock_, &QPushButton::clicked, this, [this] {
      if (!open_) openUnlock();
    });
    // 해제가 실패하면 LockManager 가 칸을 비우고 오류를 보인다 — 열린 단계를 그대로 둔다
  }
  if (window_ && first) {
    spacer_ = new QToolBar(window_);
    spacer_->setObjectName(QStringLiteral("S1-18-space"));
    spacer_->setMovable(false);
    spacer_->setFloatable(false);
    spacer_->toggleViewAction()->setVisible(false);
    spacer_->setContextMenuPolicy(Qt::PreventContextMenu);
    ui::kit::setThemedStyle(spacer_, QStringLiteral("QToolBar { border: none; padding: 0; spacing: 0; background: {{acb}}; }"));
    window_->insertToolBar(first, spacer_);
    window_->insertToolBarBreak(first);
    fitSpacer();
    cover->raise();  // 빈 줄(나중에 만든 형제)이 덮개 위로 올라오지 않게 — 띠는 그 줄 위에 그려진다
  }
  apply();
}

ControlLockBand::~ControlLockBand() {
  if (spacer_ && window_) {
    window_->removeToolBar(spacer_);
    if (first_) window_->removeToolBarBreak(first_);
    delete spacer_;
  }
}

// 여닫기는 LockManager 의 [잠금 해제](openForm — 비밀번호 칸에 포커스) · [취소](closeForm — 칸 · 오류를 비운다)를 누른다.
// 폼이 보이고 숨는 것을 eventFilter 가 받아 open_ 과 겉모양을 맞춘다.
void ControlLockBand::openUnlock() {
  if (!open_ && open_button_) open_button_->click();
}

void ControlLockBand::closeUnlock() {
  if (open_ && close_) close_->click();
}

void ControlLockBand::apply() {
  if (password_) password_->setVisible(open_);
  if (cancel_) cancel_->setVisible(open_);
  if (close_) close_->hide();  // [취소] 는 띠의 S1-18-close-unlock 하나(같은 단추가 둘 보이지 않게)
  if (switch_) switch_->hide();
  if (unlock_) unlock_->setText(open_ ? QStringLiteral("해제") : QStringLiteral("잠금 해제"));
  fitSpacer();
}

void ControlLockBand::fitSpacer() {
  if (!spacer_ || !bar_) return;
  const int h = qMax(bar_->height(), bar_->sizeHint().height());
  spacer_->setFixedHeight(h);
}

bool ControlLockBand::eventFilter(QObject* watched, QEvent* event) {
  if (watched == bar_ && (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest)) fitSpacer();
  if (watched == form_ && (event->type() == QEvent::ShowToParent || event->type() == QEvent::HideToParent)) {
    open_ = event->type() == QEvent::ShowToParent;
    apply();
  }
  return QObject::eventFilter(watched, event);
}

}  // namespace nvr::client::screens::live
