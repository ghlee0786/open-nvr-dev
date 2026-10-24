#include "ui/kit/require_permission.h"

#include <QAction>
#include <QWidget>

#include "net/session_manager.h"

namespace nvr::client::ui::kit {

namespace {

template <class T>
void apply(T* target, net::SessionManager* session, const QString& perm, const QString& label) {
  // 원래 툴팁은 처음 한 번 기억해 두고 권한이 생기면 되돌린다
  if (!target->property("nvrTooltip").isValid()) target->setProperty("nvrTooltip", target->toolTip());
  const bool ok = session->hasGlobalPermission(perm);
  target->setEnabled(ok);
  target->setToolTip(ok ? target->property("nvrTooltip").toString()
                        : permissionTooltip(label.isEmpty() ? perm : label));
}

template <class T>
void bind(T* target, net::SessionManager* session, const QString& perm, const QString& label) {
  apply(target, session, perm, label);
  QObject::connect(session, &net::SessionManager::loggedIn, target,
                   [target, session, perm, label] { apply(target, session, perm, label); });
}

}  // namespace

QString permissionTooltip(const QString& label) { return QStringLiteral("권한: %1 필요").arg(label); }

void requirePermission(QWidget* widget, net::SessionManager* session, const QString& perm, const QString& label) {
  bind(widget, session, perm, label);
}

void requirePermission(QAction* action, net::SessionManager* session, const QString& perm, const QString& label) {
  bind(action, session, perm, label);
}

}  // namespace nvr::client::ui::kit
