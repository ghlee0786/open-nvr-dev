#pragma once
// 권한이 없는 메뉴 · 버튼은 숨기지 않고 비활성 + 툴팁 "권한: EXPORT 필요". 로그인(다시 로그인 포함)마다 다시 판정한다.
#include <QString>

class QAction;
class QWidget;

namespace nvr::client::net {
class SessionManager;
}

namespace nvr::client::ui::kit {

// perm = 서버 권한 id(예: "export"), label = 툴팁에 보일 이름(비면 perm)
void requirePermission(QWidget* widget, net::SessionManager* session, const QString& perm, const QString& label = {});
void requirePermission(QAction* action, net::SessionManager* session, const QString& perm, const QString& label = {});

// "권한: EXPORT 필요"
QString permissionTooltip(const QString& label);

}  // namespace nvr::client::ui::kit
