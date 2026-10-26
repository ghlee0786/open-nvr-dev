#pragma once
// 주 창 메뉴 막대의 구성표 — 메뉴(screens::ScreenHost::menuNames() 순서) → 묶음(구분선 사이) → {동작 id, 아이콘}.
// AppController::buildMenu 가 이 표와 ScreenHost::menuActions(화면 모듈이 넣은 것)를 합쳐 mainMenu() 의 하위 메뉴 9개를 채운다.
//   - 레지스트리에 없는 id(그 화면 모듈이 없는 빌드 · 시험)는 조용히 건너뛰고, 빈 묶음 · 빈 하위 메뉴는 남기지 않는다.
//   - kScreenItems 묶음 자리에 화면 모듈 항목(표에 이미 있는 id 는 빼고)을 ScreenHost::menuGroup 별 묶음으로 넣는다.
//   - 아이콘은 res/icons 의 Phosphor Regular 이름. 빈 이름은 아이콘 없이 둔다(글자 시작은 QMenu 가 아이콘 칸으로 맞춘다).
// 단축키 글자는 표에 두지 않는다 — 레지스트리의 지금 키(사용자 키 포함)를 AppBar 가 펼칠 때 읽는다.
#include <vector>

#include <QString>

namespace nvr::client::app {

struct MenuItem {
  QString id;    // 동작 id(하위 메뉴면 비움)
  QString icon;  // res/icons 이름, 없으면 ""
  QString submenu;  // 비어 있지 않으면 이 제목의 하위 메뉴 — 항목은 groups
  std::vector<std::vector<MenuItem>> groups;
};
using MenuGroups = std::vector<std::vector<MenuItem>>;

struct MenuSpec {
  QString name;  // ScreenHost::menuNames() 의 이름
  MenuGroups groups;
};

// 화면 모듈 항목을 넣는 자리(묶음 하나를 이 id 하나로 둔다)
inline const QString kScreenItems = QStringLiteral("@screen");

// 메뉴 9개(ScreenHost::menuNames() 순서)
const std::vector<MenuSpec>& menuCatalog();
// 동작 id 의 메뉴 아이콘 — 표의 항목 + 화면 모듈이 만드는 id(settings.page.<id> · window.tool.<id>). 모르면 "".
QString menuIcon(const QString& action_id);

}  // namespace nvr::client::app
