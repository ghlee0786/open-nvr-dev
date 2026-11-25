#pragma once
// 모니터 배치도 — 가상 데스크톱 좌표 그대로 모니터 상자를 줄여 그린다. 점선 = 기억하지만 지금 없는 모니터.
// 상자 안에는 그 모니터에 지금 떠 있는 창 상자(메인 · 분리 창). 분리 창 상자를 다른 모니터 상자로 끌면 windowDropped.
// 끌기는 QDrag 없이 누르기 ~ 놓기로 본다 — 실제 마우스(놓는 이벤트가 잡은 창 상자로 옴)와
// 시험 드라이버의 합성 끌기(놓는 이벤트가 놓을 모니터 상자로 옴)를 둘 다 받는다.
#include <vector>

#include <QPointer>
#include <QString>
#include <QWidget>

#include "screens/multimonitor/arrange_logic.h"

class QLabel;

namespace nvr::client::screens::multimonitor {

class MonitorBox;
class WindowChip;

struct ChipInfo {
  QString window_id;  // 분리 창 id, 메인 창은 빈 문자열(끌 수 없다)
  QString tab;
  QString label;      // "w2 · 주차장"
  bool moved = false;  // 기억한 모니터가 없어 옮겨 왔다(점선)
};

struct BoxInfo {
  MonitorItem item;
  QString name;  // 모니터 이름(비면 "모니터 N")
  std::vector<ChipInfo> chips;
  bool alarm = false;  // 알람 모니터(S3-05) — 머리 오른쪽 "⚑ 알람"(주 모니터 표시 대신)
};

class MonitorMap : public QWidget {
  Q_OBJECT
 public:
  explicit MonitorMap(QWidget* parent = nullptr);

  void setBoxes(const std::vector<BoxInfo>& boxes);
  const std::vector<BoxInfo>& boxes() const { return boxes_; }
  void setSelected(int number);
  int selected() const { return selected_; }
  // 연결된 모니터 상자 가운데에 큰 번호
  void setIdentify(bool on);
  bool identify() const { return identify_; }
  // 상자(objectName "S3-01-<번호>")
  MonitorBox* box(int number) const;

 signals:
  void monitorPicked(int number);
  void windowDropped(const QString& tab, int number);

 protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 private:
  friend class MonitorBox;
  friend class WindowChip;
  void relayout();
  void startDrag(WindowChip* chip);
  // 놓기 — target 이 없으면 global 아래 상자
  void finishDrag(const QPoint& global, MonitorBox* target);
  MonitorBox* boxAt(const QPoint& global) const;

  std::vector<BoxInfo> boxes_;
  std::vector<MonitorBox*> widgets_;
  int selected_ = 0;
  bool identify_ = false;
  QPointer<WindowChip> dragging_;
};

class MonitorBox : public QWidget {
  Q_OBJECT
 public:
  MonitorBox(MonitorMap* map, const BoxInfo& info);
  const BoxInfo& info() const { return info_; }
  // 창 상자가 들어갈 화면 영역(상자 좌표)
  QRect screenArea() const;
  void setDropHighlight(bool on);

 protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;

 private:
  friend class MonitorMap;
  void layoutChips();

  MonitorMap* map_;
  BoxInfo info_;
  std::vector<WindowChip*> chips_;
  QLabel* number_;
  bool drop_ = false;
};

class WindowChip : public QWidget {
  Q_OBJECT
 public:
  WindowChip(MonitorMap* map, const ChipInfo& info, QWidget* parent);
  const ChipInfo& info() const { return info_; }

 protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;

 private:
  MonitorMap* map_;
  ChipInfo info_;
};

}  // namespace nvr::client::screens::multimonitor
