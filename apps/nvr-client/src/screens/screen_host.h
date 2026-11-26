#pragma once
// 화면을 끼우는 자리 — 화면 모듈(screens/<모듈>/install.cpp)은 이것으로만 주 창 · 메뉴 · 의도에 붙는다.
//   작업 공간 화면 · 왼쪽/오른쪽 도크 · 작업 공간 하단 패널 · 설정 페이지(처음 열 때 만듦) · "창" 메뉴의 별도 창
//   · 메뉴 항목(동작은 ActionRegistry 에 미리 등록. 자리는 app/menu_catalog 의 구성표) · 의도(intent: 화면끼리 서로를 모른 채 여는 길).
// 의도 인자는 QVariantMap — 시각은 UTC μs(qint64), 카메라는 서버 camera id.
#include <functional>
#include <map>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include "common/workspace.h"

class QDockWidget;
class QWidget;

namespace nvr::client::actions {
class ActionRegistry;
}
namespace nvr::client::ui {
class MainWindow;
}

namespace nvr::client::screens {

class ScreenHost : public QObject {
  Q_OBJECT
 public:
  using Factory = std::function<QWidget*()>;
  using Intent = std::function<void(const QVariantMap&)>;

  // 'settings.open {page}' 의도는 여기서 등록한다(설정 작업 공간으로 가서 그 페이지를 연다).
  ScreenHost(ui::MainWindow* window, actions::ActionRegistry* actions, QObject* parent = nullptr);

  void setWorkspacePage(Workspace w, QWidget* page);
  QDockWidget* addLeftDock(const QString& id, const QString& title, QWidget* widget);
  QDockWidget* addRightDock(const QString& id, const QString& title, QWidget* widget);
  void addBottomPanel(Workspace w, QWidget* panel);
  // 설정 목록에 넣고, 동작 "settings.page.<page_id>"(이름 = "title…")를 등록해 "관리" 메뉴의 group 묶음에 넣는다.
  void addSettingsPage(const QString& page_id, const QString& title, const QString& group, Factory factory);
  static QString settingsPageActionId(const QString& page_id);
  // 동작 "window.tool.<id>"(이름 = title)을 등록하고 "창" 메뉴에 넣는다. 누르면 별도 창을 띄운다(처음에 factory).
  void addToolWindow(const QString& id, const QString& title, Factory factory);
  static QString toolWindowActionId(const QString& id);

  // menu 는 menuNames() 중 하나. 같은 메뉴 · 동작을 두 번 넣지 않는다. group 이 같은 항목끼리 메뉴에서 한 묶음(구분선 사이)이
  // 된다 — 메뉴의 자리 · 차례는 app/menu_catalog 의 구성표가 정하고, 표에 없는 항목만 이 차례로 표 뒤(kScreenItems 자리)에 붙는다.
  void addMenuAction(const QString& menu, const QString& action_id, const QString& group = {});
  // addSettingsPage 의 반대 — 설정 목록 · "관리" 메뉴 항목 · 그 동작을 뺀다(권한이 사라진 페이지)
  void removeSettingsPage(const QString& page_id);
  // 파일 · 보기 · 카메라 · 재생 · 이벤트 · 도구 · 관리 · 창 · 도움말(메뉴 순서)
  static QStringList menuNames();
  QStringList menuActions(const QString& menu) const;
  // addMenuAction 의 group(없으면 "")
  QString menuGroup(const QString& action_id) const;

  // 같은 id 를 다시 등록하면 바꾼다
  void registerIntent(const QString& id, Intent handler);
  bool hasIntent(const QString& id) const;
  // 모르는 id 면 상태 표시줄에 "준비 중"
  void invoke(const QString& id, const QVariantMap& args = {});

  // 주 창 위 덮개(토스트 · 재인증 카드 …)를 올릴 위젯
  QWidget* overlayParent() const;

 signals:
  void menuChanged();

 private:
  ui::MainWindow* window_;
  actions::ActionRegistry* actions_;
  std::map<QString, QStringList> menus_;
  std::map<QString, QString> groups_;  // 동작 id → 메뉴 묶음
  std::map<QString, Intent> intents_;
};

}  // namespace nvr::client::screens
