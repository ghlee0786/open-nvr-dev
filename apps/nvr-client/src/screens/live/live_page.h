#pragma once
// 라이브 작업 공간 화면 — 탭 바 + 활성 탭의 GridView(분리된 창에 있거나 탭이 없으면 안내).
// 그리드는 makeGrid 로 받는다: 분리 창과 같은 방법(오버레이 · 카메라 이름 · 녹화 상태)으로 만들어야 하므로 조립이 만든다.
#include <functional>

#include <QPointer>
#include <QString>
#include <QWidget>

class QTabBar;
class QVBoxLayout;

namespace nvr::client::layout {
class LayoutModel;
}
namespace nvr::client::gridview {
class GridView;
}

namespace nvr::client::screens::live {

class LivePage : public QWidget {
  Q_OBJECT
 public:
  using GridFactory = std::function<gridview::GridView*(const QString& tab)>;
  // 이 탭이 분리된 창에 보이는가
  using DetachedProbe = std::function<bool(const QString& tab)>;

  LivePage(layout::LayoutModel* model, GridFactory make_grid, DetachedProbe detached, QWidget* parent = nullptr);

  QTabBar* tabBar() const { return tab_bar_; }
  // 활성 탭 그리드. 탭이 없거나 분리된 창에 있으면 nullptr.
  gridview::GridView* activeGrid() const { return grid_; }

  // 레이아웃의 탭 목록 · 활성 탭을 탭 바에 다시 쓴다
  void refreshTabs();
  // 활성 탭이 바뀌었거나 분리 · 되붙임이 있으면 그리드를 다시 만든다(같으면 그대로)
  void showActiveTab();

 private:
  QString activeTab() const;

  layout::LayoutModel* model_;
  GridFactory make_grid_;
  DetachedProbe detached_;
  QTabBar* tab_bar_;
  QVBoxLayout* layout_;
  QWidget* content_ = nullptr;  // 그리드 또는 안내
  QPointer<gridview::GridView> grid_;
};

}  // namespace nvr::client::screens::live
