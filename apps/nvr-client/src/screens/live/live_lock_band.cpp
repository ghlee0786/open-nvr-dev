#include "screens/live/live_lock_band.h"

#include <QBoxLayout>
#include <QEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QPushButton>
#include <QToolBar>

#include "ui/icons.h"
#include "ui/kit/buttons.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::live {

namespace m = ui::metrics;

ControlLockBand::ControlLockBand(QWidget* cover, QMainWindow* window, QToolBar* first, QObject* parent)
    : QObject(parent), window_(window), first_(first) {
  if (!cover) return;
  bar_ = cover->findChild<QWidget*>(QStringLiteral("S1-18-bar"));
  password_ = cover->findChild<QLineEdit*>(QStringLiteral("S1-18-password"));
  unlock_ = cover->findChild<QPushButton*>(QStringLiteral("S1-18-unlock"));
  switch_ = cover->findChild<QPushButton*>(QStringLiteral("S1-18-switch"));
  if (bar_) {
    // 자물쇠 아이콘 — 띠 맨 앞(LockManager 의 아이콘 이름 'lock' 은 리소스에 없어 숨어 있다)
    if (auto* box = qobject_cast<QBoxLayout*>(bar_->layout())) {
      icon_ = new QLabel(bar_);
      icon_->setObjectName(QStringLiteral("S1-18-icon"));
      icon_->setFixedSize(m::kIcon, m::kIcon);
      box->insertWidget(0, icon_);
      paintIcon();
      connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, &ControlLockBand::paintIcon);
    }
    bar_->installEventFilter(this);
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

void ControlLockBand::openUnlock() {
  if (open_) return;
  open_ = true;
  apply();
  if (password_) password_->setFocus();
}

void ControlLockBand::closeUnlock() {
  if (!open_) return;
  open_ = false;
  if (password_) password_->clear();
  if (bar_)
    if (auto* error = bar_->findChild<QLabel*>(QStringLiteral("S1-18-error"))) error->hide();
  apply();
}

void ControlLockBand::apply() {
  if (password_) password_->setVisible(open_);
  if (cancel_) cancel_->setVisible(open_);
  if (switch_) switch_->hide();
  if (unlock_) unlock_->setText(open_ ? QStringLiteral("해제") : QStringLiteral("잠금 해제"));
  fitSpacer();
}

void ControlLockBand::paintIcon() {
  if (!icon_) return;
  icon_->setPixmap(ui::iconPixmap(QStringLiteral("lock-simple"), m::kIcon, ui::ThemeManager::instance().color(u"act"),
                                  icon_->devicePixelRatioF()));
}

void ControlLockBand::fitSpacer() {
  if (!spacer_ || !bar_) return;
  const int h = qMax(bar_->height(), bar_->sizeHint().height());
  spacer_->setFixedHeight(h);
}

bool ControlLockBand::eventFilter(QObject* watched, QEvent* event) {
  if (watched == bar_ && (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest)) fitSpacer();
  return QObject::eventFilter(watched, event);
}

}  // namespace nvr::client::screens::live
