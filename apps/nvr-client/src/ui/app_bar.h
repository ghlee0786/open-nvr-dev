#pragma once
// 앱 상단 바(계약 5 · C-AppBar · 캔버스 AppBar 보드) — 두 줄, 높이 40 + 32.
//   윗줄(ch): 로고 · 제목 · 위치(crumb) | 리소스 범위 "이 PC ⇄" · 리소스 배지 5개 · 테마(다크 | 라이트) · 사용자 ▾
//   아랫줄(tb): 메뉴(파일 · 보기 · 카메라 · 재생 · 이벤트 · 도구 · 관리 · 창 · 도움말) | 작업 공간(라이브 · 재생 · 이벤트 검색 · 설정)
// MainWindow 가 setMenuWidget 으로 올린다. 메뉴 항목은 조립(c11)이 mainMenu() 에 메뉴 이름의 하위 메뉴로 채운다
// (app/menu_catalog) — 아랫줄 메뉴(버튼 "파일(&F)" · Alt 니모닉)는 열 때마다 같은 이름 하위 메뉴를 대리 항목
// ([아이콘] 이름 …… 지금 키)으로 옮겨 보인다. 하위 메뉴 밖의 항목은 보이지 않는다.
// 이전 한 줄 판의 버튼(mainMenuButton · paletteButton · themeToggle · ws_diagnostics)은 캔버스에 없어 숨기지만,
// 부르는 쪽 · 시험이 쓰므로 객체와 동작은 그대로 둔다.
#include <map>

#include <QWidget>

#include "common/resource_types.h"
#include "common/workspace.h"
#include "ui/popup_frame.h"

class QButtonGroup;
class QFrame;
class QLabel;
class QMenu;
class QToolButton;

namespace nvr::client::ui {

class AppBar : public QWidget {
  Q_OBJECT
 public:
  explicit AppBar(QWidget* parent = nullptr);

  void setTitle(const QString& title);
  // 제목 옆 위치(관제센터 · 서버 이름 등, t-sm tx3). 비우면 숨는다.
  void setCrumb(const QString& crumb);
  // 사용자 메뉴 버튼 "이름 ▾"(objectName "userMenuButton"). 비우면 숨는다. 항목은 userMenu() 에 채운다.
  void setUser(const QString& user);
  // 리소스 팝업 범위 세그먼트의 서버 쪽 이름 — "서버 NODE-A"(캔버스). 비우면 "서버". 조립이 Active 노드 이름을 넣는다.
  void setServerName(const QString& name);
  // 작업 공간 세그먼트(아랫줄 오른쪽)를 보일지 — 캔버스 active="none" 인 보드(공용 부품)는 숨긴다
  void setWorkspaceSegmentVisible(bool visible);
  QMenu* userMenu() const { return user_menu_; }
  // 버튼 표시만 바꾼다(workspaceRequested 는 내지 않는다).
  void setWorkspace(Workspace w);
  // scope 가 지금 범위와 같을 때만 배지를 바꾼다. 다른 범위는 기억했다가 그 범위로 바꿀 때 보여 준다.
  void setResources(const ResourceSnapshot& snapshot);
  ResourceScope resourceScope() const { return scope_; }
  QMenu* mainMenu() const { return menu_; }
  // 배지를 눌러 연 상세 팝업(objectName "resourcePopup", 그림자 e2). 연 적이 없으면 nullptr. 판의 자리는 panelRect().
  PopupFrame* resourcePopup() const { return popup_shown_ ? popup_ : nullptr; }

 signals:
  void workspaceRequested(nvr::client::Workspace w);
  void resourceScopeChanged(nvr::client::ResourceScope scope);
  void paletteRequested();

 private:
  void setScope(ResourceScope scope);
  void refreshBadges();
  void refreshThemeButton();
  void showDetail(ResourceKind kind);
  void buildPopup();
  void fillPopup();
  void fillMenu(QMenu* menu, const QString& name);
  ResourceMetric metric(ResourceKind kind) const;

  QLabel* title_ = nullptr;
  QLabel* crumb_ = nullptr;
  QMenu* menu_ = nullptr;
  QMenu* user_menu_ = nullptr;
  QToolButton* user_button_ = nullptr;
  QButtonGroup* workspaces_ = nullptr;
  QButtonGroup* scopes_ = nullptr;
  QToolButton* scope_toggle_ = nullptr;
  QToolButton* theme_button_ = nullptr;
  QToolButton* theme_dark_ = nullptr;
  QToolButton* theme_light_ = nullptr;
  std::map<ResourceKind, QToolButton*> badges_;
  std::map<ResourceScope, ResourceSnapshot> last_;  // 범위별 마지막 스냅샷
  ResourceScope scope_ = ResourceScope::ThisPc;
  QWidget* ws_segment_ = nullptr;
  PopupFrame* popup_ = nullptr;
  bool popup_shown_ = false;
  ResourceKind popup_kind_ = ResourceKind::Cpu;
};

// 배지 글자 — "CPU 45%" · 측정 불가 "CPU —". 수준은 글자 대신 아이콘(badgeIconName)으로 보인다.
QString badgeText(const ResourceMetric& metric);
// 배지 아이콘 — 위험(90% 이상) "diamond-fill" · 주의(70% 이상) "triangle-fill" · 그 밖 · 측정 불가 ""
QString badgeIconName(double percent);
// 배지 색 토큰 — 위험 "rec" · 주의 "ev" · 측정 불가 "tx4" · 그 밖 "tx2"
QString badgeColorToken(double percent);
// 배지 앞 점 색 토큰(캔버스) — 위험 "rec" · 주의 "ev" · 정상 "ok" · 측정 불가 "tx4"
QString badgeDotToken(double percent);

}  // namespace nvr::client::ui
