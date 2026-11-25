#pragma once
// 라이브 작업 공간 화면 — 탭 바 줄(탭 · 새 탭 · 오른쪽 상태 글자) + 활성 탭의 GridView(분리된 창에 있거나 탭이 없으면 안내).
// 그리드는 makeGrid 로 받는다: 분리 창과 같은 방법(오버레이 · 카메라 이름 · 녹화 상태)으로 만들어야 하므로 조립이 만든다.
// 탭 바: 닫기 단추(활성 탭에만 x 아이콘 "S1-09-close-<탭 id>" — 캔버스는 탭 글자만 보인다) · 끌어서 순서 · 오른쪽 클릭 메뉴(분리 ·
//   이름 바꾸기 · 그리드 편집 · 순환에서 빼기 · 닫기), 툴팁 = 메타(분할 · 순환). [+] = "새 탭"(이미 있으면 "새 탭 2" …).
// 탭 바 줄은 도구줄 바탕(tb) + 아래 선(ln), 활성 탭은 앱 바탕(bg) · 테두리 ln2 · 글자 tx, 나머지는 tx3(캔버스 tabBarStyle · btnStyle).
// 조작 잠금(setLocked) 동안에는 탭 바 · [+] 를 막는다(흐림 — T13).
// 어떤 길로든(닫기 단추 · Ctrl+W · 빈 탭 [탭 닫기]) 탭이 사라지면 tabClosed 로 알린다 — 되돌리기 토스트는 화면 모듈이 띄운다.
#include <functional>

#include <QPointer>
#include <QString>
#include <QWidget>

#include "layout/layout.h"

class QLabel;
class QMenu;
class QTabBar;
class QToolButton;
class QVBoxLayout;

namespace nvr::client::layout {
class LayoutModel;
}
namespace nvr::client::gridview {
class GridView;
}

namespace nvr::client::screens::live {

// l 의 index 자리(넘치면 끝)에 tab 을 되돌려 넣는다. 같은 id 가 이미 있으면 그대로 돌려준다. active 면 활성 탭으로.
layout::Layout withTabRestored(layout::Layout l, const layout::Tab& tab, int index, bool active);
// 탭 메타 — "4×4 · 순환 15초" · "2×2 · 순환 안 함"
QString tabMeta(const layout::Tab& tab);

class LivePage : public QWidget {
  Q_OBJECT
 public:
  using GridFactory = std::function<gridview::GridView*(const QString& tab)>;
  // 이 탭이 분리된 창에 보이는가
  using DetachedProbe = std::function<bool(const QString& tab)>;

  LivePage(layout::LayoutModel* model, GridFactory make_grid, DetachedProbe detached, QWidget* parent = nullptr);

  QTabBar* tabBar() const { return tab_bar_; }
  // 활성 탭 그리드. 탭이 없거나 분리된 창에 있으면 nullptr.
  gridview::GridView* activeGrid() const;
  // 탭 바 오른쪽 글자(순환 남은 시간 · 자동 저장 상태)
  void setStatusText(const QString& text, bool warn = false);
  QString statusText() const;
  void setLocked(bool locked);
  // "새 탭" — 같은 이름이 있으면 "새 탭 2" …
  static QString newTabName(const layout::Layout& l);
  // 그 탭의 오른쪽 클릭 메뉴(띄우지 않고 만든다 — 부르는 쪽이 popup · exec 한다). 이 화면이 소유한다.
  QMenu* tabMenu(const QString& tab);
  // 활성 그리드에서 고른 칸의 카메라(없으면 빈 값)
  QString selectedCamera() const;

  // 레이아웃의 탭 목록 · 활성 탭을 탭 바에 다시 쓴다
  void refreshTabs();
  // 활성 탭이 바뀌었거나 분리 · 되붙임이 있으면 그리드를 다시 만든다(같으면 그대로)
  void showActiveTab();

 signals:
  // 탭이 사라졌다(index = 사라지기 전 자리, active = 그때 활성이었나)
  void tabClosed(const nvr::client::layout::Tab& tab, int index, bool active);
  void gridEditRequested(const QString& tab);
  void detachRequested(const QString& tab, int step);
  void renameRequested(const QString& tab);
  void gridChanged(nvr::client::gridview::GridView* grid);
  void selectedCameraChanged(const QString& camera);

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  QString activeTab() const;
  void refreshCloseButtons();
  void closeTab(const QString& tab);
  // 탭 목록을 지난번과 비교해 사라진 탭을 알린다
  void trackTabs();

  layout::LayoutModel* model_;
  GridFactory make_grid_;
  DetachedProbe detached_;
  QTabBar* tab_bar_;
  QToolButton* new_tab_;
  QLabel* status_;
  int status_warn_ = -1;  // 입힌 경고 색(-1 = 아직)
  QVBoxLayout* layout_;
  QWidget* content_ = nullptr;  // 그리드 또는 안내
  QPointer<gridview::GridView> grid_;
  QPointer<QMenu> menu_;
  std::vector<layout::Tab> last_tabs_;
  std::string last_active_;
};

}  // namespace nvr::client::screens::live
