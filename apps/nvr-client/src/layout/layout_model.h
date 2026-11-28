#pragma once
// 레이아웃 모델(계약 10). 변경 함수는 실제로 바뀐 경우에만 해당 신호를 내고 마지막에 changed() 를 한 번 낸다
// (없는 탭 · 그리드 밖 위치 · 같은 값이면 아무 신호도 내지 않는다). 탭 · 그리드 위치 인자는 탭 id 와 행 · 열.
#include <map>
#include <optional>
#include <string>

#include <QObject>
#include <QRect>
#include <QString>
#include <QStringList>
#include <nlohmann/json.hpp>

#include "layout/layout.h"

namespace nvr::client::layout {

class LayoutModel : public QObject {
  Q_OBJECT
 public:
  explicit LayoutModel(QObject* parent = nullptr);

  const Layout& layout() const { return layout_; }
  // 통째로 바꾼다(그리드 · 탭 id · active_tab 은 fromJson 과 같이 정규화). replaced() · changed().
  void replace(Layout l);
  // 서버가 정한 판 번호만 고친다 — 내용이 아니라 동기화 정보이므로 신호를 내지 않는다(LayoutSync 용).
  void setVersion(int64_t version) { layout_.version = version; }
  const Tab* tab(const QString& id) const;

  // 새 탭(1×1 빈 그리드)을 끝에 더하고 id 를 돌려준다. 활성 탭이 없으면 활성으로 둔다.
  QString addTab(const QString& name);
  // 지운 탭이 활성이면 같은 자리(없으면 앞) 탭을 활성으로 둔다.
  void removeTab(const QString& id);
  void renameTab(const QString& id, const QString& name);
  void moveTab(const QString& id, int index);
  void setActiveTab(const QString& id);
  void setTabDwell(const QString& id, int dwell_s);
  void setTabInRotation(const QString& id, bool in_rotation);
  void setRotation(bool enabled, bool pause_on_event);

  // 크기 · 프리셋은 카메라를 행 우선 순서로 다시 채우고, 넘쳐 빠진 카메라를 돌려준다.
  // setGridSize 는 넘친 카메라를 탭 hidden 에 남기고, 늘어난 빈 칸에는 hidden 을 차례로 되돌린다(디자인 S1-03).
  QStringList setGridSize(const QString& tab, int rows, int cols);
  void setHiddenCameras(const QString& tab, const QStringList& cameras);
  QStringList applyPreset(const QString& tab, const QString& name);  // "1+5"|"1+7"|"1+12"|"2+8"
  void setCellCamera(const QString& tab, int r, int c, const std::optional<QString>& camera);
  void swapCells(const QString& tab, int r1, int c1, int r2, int c2);
  // 병합할 수 없으면 -1, 아니면 남기지 못한 카메라 수(grid_engine merge).
  int mergeCells(const QString& tab, const QRect& area);
  void unmergeCell(const QString& tab, int r, int c);
  void clearCell(const QString& tab, int r, int c);
  // 드롭 규칙(grid_engine dropCameras · dropTile). dropCameras 는 칸이 모자라 넣지 못한 카메라를 돌려준다.
  QStringList dropCameras(const QString& tab, int r, int c, const QStringList& cameras);
  void dropTile(const QString& tab, int from_r, int from_c, int to_r, int to_c, bool swap);

  void setWindows(const nlohmann::json& windows);  // 배열만
  void setShortcuts(const std::map<std::string, std::string>& shortcuts);
  void setTree(const nlohmann::json& tree);          // 객체만
  void setPlayback(const nlohmann::json& playback);  // 객체만
  // 저장한 필터(S6-01 · S6-06) — 계정 레이아웃의 saved_filters 배열. 레이아웃에 그 칸이 없으면 null.
  // 화면이 따로 PUT 하지 않고 이 모델(→ LayoutSync, If-Match 하나)로 저장한다 — 판 번호가 엇갈리거나 다음 저장에서 지워지지 않게.
  nlohmann::json savedFilters() const;
  void setSavedFilters(const nlohmann::json& filters);  // 배열만

 signals:
  void changed();
  void tabsChanged();
  void gridChanged(const QString& tab);
  void activeTabChanged(const QString& tab);
  void windowsChanged();
  void shortcutsChanged();
  void replaced();

 private:
  Tab* findTab(const QString& id);
  // 탭의 그리드를 fn 으로 바꿔 보고, 달라졌으면 gridChanged · changed 를 낸다.
  template <class Fn>
  bool editGrid(const QString& tab, Fn&& fn);
  void emitTabs();

  Layout layout_;
};

}  // namespace nvr::client::layout
