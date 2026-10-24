#pragma once
// 앱 상단 줄(계약 5) — 메뉴 · 제목 · 작업 공간 전환 · 명령 검색 · 리소스 배지(이 PC/서버) · 테마 전환.
// MainWindow 가 setMenuWidget 으로 올린다. 메뉴 항목은 조립(c11)이 mainMenu() 에 채운다.
#include <map>

#include <QWidget>

#include "common/resource_types.h"
#include "common/workspace.h"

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
  // 버튼 표시만 바꾼다(workspaceRequested 는 내지 않는다).
  void setWorkspace(Workspace w);
  // scope 가 지금 범위와 같을 때만 배지를 바꾼다. 다른 범위는 기억했다가 그 범위로 바꿀 때 보여 준다.
  void setResources(const ResourceSnapshot& snapshot);
  ResourceScope resourceScope() const { return scope_; }
  QMenu* mainMenu() const { return menu_; }
  // 배지를 눌러 연 상세 팝업(objectName "resourcePopup"). 연 적이 없으면 nullptr.
  QFrame* resourcePopup() const { return popup_; }

 signals:
  void workspaceRequested(nvr::client::Workspace w);
  void resourceScopeChanged(nvr::client::ResourceScope scope);
  void paletteRequested();

 private:
  void setScope(ResourceScope scope);
  void refreshBadges();
  void refreshThemeButton();
  void showDetail(ResourceKind kind);
  void fillPopup();
  ResourceMetric metric(ResourceKind kind) const;

  QLabel* title_ = nullptr;
  QMenu* menu_ = nullptr;
  QButtonGroup* workspaces_ = nullptr;
  QButtonGroup* scopes_ = nullptr;
  QToolButton* theme_button_ = nullptr;
  std::map<ResourceKind, QToolButton*> badges_;
  std::map<ResourceScope, ResourceSnapshot> last_;  // 범위별 마지막 스냅샷
  ResourceScope scope_ = ResourceScope::ThisPc;
  QFrame* popup_ = nullptr;
  ResourceKind popup_kind_ = ResourceKind::Cpu;
};

// 배지 글자 — "CPU 45%" · 측정 불가 "CPU —". 수준은 글자 대신 아이콘(badgeIconName)으로 보인다.
QString badgeText(const ResourceMetric& metric);
// 배지 아이콘 — 위험(90% 이상) "diamond-fill" · 주의(70% 이상) "triangle-fill" · 그 밖 · 측정 불가 ""
QString badgeIconName(double percent);
// 배지 색 토큰 — 위험 "rec" · 주의 "ev" · 측정 불가 "tx4" · 그 밖 "tx2"
QString badgeColorToken(double percent);

}  // namespace nvr::client::ui
