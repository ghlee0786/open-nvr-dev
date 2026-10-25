#include "ui/kit/toast.h"

#include <algorithm>
#include <utility>

#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMainWindow>
#include <QPushButton>
#include <QStatusBar>
#include <QTimer>

#include "ui/kit/buttons.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"

namespace nvr::client::ui::kit {

namespace {
constexpr int kWidth = 360;
}

Toast* Toast::post(QWidget* host, const QString& text, std::function<void()> undo) {
  auto* t = new Toast(host, text, std::move(undo));
  // 넘치면 오래된 것(앞쪽 자식)부터 닫는다
  QList<Toast*> shown;
  for (Toast* o : host->findChildren<Toast*>(Qt::FindDirectChildrenOnly))
    if (!o->dismissed_) shown << o;
  for (int i = 0; i + kMaxShown < shown.size(); ++i) shown[i]->dismiss();
  t->show();
  t->raise();
  restack(host);
  return t;
}

Toast::Toast(QWidget* host, const QString& text, std::function<void()> undo)
    : QFrame(host), host_(host), undo_(std::move(undo)), timer_(new QTimer(this)) {
  setObjectName(QStringLiteral("toast"));
  setFocusPolicy(Qt::NoFocus);
  setThemedStyle(this, QStringLiteral("#toast { background: {{pn}}; border: 1px solid {{ln3}}; border-radius: %1px; }"
                                      " #toastText { color: {{tx}}; }")
                           .arg(metrics::kRadiusLg));
  setFixedWidth(kWidth);
  auto* box = new QHBoxLayout(this);
  box->setContentsMargins(metrics::kSpaceLg, metrics::kSpaceMd, metrics::kSpaceMd, metrics::kSpaceMd);
  box->setSpacing(metrics::kSpaceMd);
  auto* label = new QLabel(text, this);
  label->setObjectName(QStringLiteral("toastText"));
  label->setWordWrap(true);
  box->addWidget(label, 1);
  if (undo_) {
    QPushButton* b = ghostButton(QStringLiteral("되돌리기"), this);
    b->setObjectName(QStringLiteral("toastUndo"));
    b->setFocusPolicy(Qt::NoFocus);  // 포커스를 빼앗지 않는다 — Ctrl+Z 가 같은 일을 한다
    connect(b, &QPushButton::clicked, this, &Toast::undo);
    box->addWidget(b);
    remaining_ms_ = kUndoMs;
  }
  adjustSize();

  timer_->setSingleShot(true);
  connect(timer_, &QTimer::timeout, this, &Toast::dismiss);
  timer_->start(remaining_ms_);
  running_.start();
  host_->installEventFilter(this);
}

void Toast::setDuration(int ms) {
  remaining_ms_ = ms;
  if (timer_->isActive()) {
    timer_->start(ms);
    running_.restart();
  }
}

void Toast::undo() {
  if (dismissed_) return;
  if (undo_) undo_();
  emit undone();
  dismiss();
}

void Toast::dismiss() {
  if (dismissed_) return;
  dismissed_ = true;
  timer_->stop();
  hide();
  restack(host_);
  emit dismissed();
  deleteLater();
}

void Toast::enterEvent(QEnterEvent* event) {
  // 마우스가 올라가 있는 동안 시간이 멈춘다
  if (timer_->isActive()) {
    remaining_ms_ = std::max(0, remaining_ms_ - static_cast<int>(running_.elapsed()));
    timer_->stop();
  }
  QFrame::enterEvent(event);
}

void Toast::leaveEvent(QEvent* event) {
  if (!dismissed_ && !timer_->isActive()) {
    timer_->start(remaining_ms_);
    running_.restart();
  }
  QFrame::leaveEvent(event);
}

bool Toast::eventFilter(QObject* watched, QEvent* event) {
  if (watched == host_ && event->type() == QEvent::Resize) restack(host_);
  return QFrame::eventFilter(watched, event);
}

void Toast::restack(QWidget* host) {
  int bottom = host->height() - metrics::kSpaceXl;
  if (auto* mw = qobject_cast<QMainWindow*>(host); mw && mw->statusBar()->isVisible())
    bottom -= mw->statusBar()->height();
  const QList<Toast*> all = host->findChildren<Toast*>(Qt::FindDirectChildrenOnly);
  // 새 것이 맨 아래, 오래된 것이 위로
  for (auto it = all.rbegin(); it != all.rend(); ++it) {
    Toast* t = *it;
    if (t->dismissed_) continue;
    bottom -= t->height();
    t->move(host->width() - t->width() - metrics::kSpaceXl, bottom);
    bottom -= metrics::kSpaceMd;
  }
}

}  // namespace nvr::client::ui::kit
