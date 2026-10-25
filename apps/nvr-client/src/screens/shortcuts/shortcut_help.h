#pragma once
// 단축키 도움말 덮개(help.shortcuts · F1) — 주 창 위에 범위별 동작과 지금 키를 한눈에 보인다.
//   지금 켜진 범위(전역 + activeScopes)는 본문 색, 꺼진 범위는 흐리게 "지금 쓸 수 없음" 을 붙인다.
//   Esc · ✕ · 바깥(카드 밖) 클릭으로 닫는다. [단축키 바꾸기…] → editRequested(설치가 settings.open {page:'shortcuts'}).
// 영상 · 알람이 계속 보이도록 막(scrim)은 옅게만 깐다.
#include <QWidget>

class QGridLayout;
class QLabel;

namespace nvr::client::actions {
class ActionRegistry;
}

namespace nvr::client::screens::shortcuts {

class ShortcutHelp : public QWidget {
  Q_OBJECT
 public:
  // parent 를 덮는다(objectName "shortcutHelp"). 처음에는 숨어 있다.
  ShortcutHelp(actions::ActionRegistry* registry, QWidget* parent);

  // 지금 키로 다시 채우고 보인다. 이미 보이면 닫는다(F1 을 다시 누르면 닫히게).
  void toggle();
  void open();

 signals:
  void editRequested();

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void paintEvent(QPaintEvent* event) override;

 private:
  void fill();

  actions::ActionRegistry* registry_;
  QWidget* card_;
  QGridLayout* grid_;
};

}  // namespace nvr::client::screens::shortcuts
