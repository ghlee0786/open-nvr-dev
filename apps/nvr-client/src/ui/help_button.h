#pragma once
// ? 도움말 버튼(계약 5 · 디자인 시스템 11절 C-Help · 캔버스 Help) — 18px 원. 누르면 판 너비 300 팝업(e1 그림자):
// 제목(13 600) + 닫기(✕) · 안내(t-help) · detail 이 있으면 구분선 아래 "자세히" 머리(11 600 tx3) + 글(12 · 1.6 tx3).
// 캔버스 DCLogic 그대로 — toggle: 열린 채로 ? 를 다시 누르면 닫힌다, close: ✕ · Esc · 바깥 클릭(Qt::Popup).
// 열린 동안 동적 속성 open=true(acb 바탕 · ac 테두리), 열면 포커스가 제목으로, 닫으면 ? 로 돌아온다.
// 아래 · 오른쪽으로 열고(setOpensUp 이면 위로), 화면 가장자리에서는 왼쪽 · 위로 연다.
#include <QString>
#include <QToolButton>

#include "ui/popup_frame.h"

namespace nvr::client::ui {

class HelpButton : public QToolButton {
  Q_OBJECT
 public:
  HelpButton(QString title, QString body, QString detail = {}, QWidget* parent = nullptr);

  // 팝업(objectName "helpPopup"). 한 번도 열지 않았으면 nullptr. 판의 자리 · 크기는 panelRect() · panelPos().
  PopupFrame* popup() const { return popup_; }
  // 캔버스 Help 의 up — 아래쪽에 자리가 없는 곳(상태 표시줄)은 위로 연다
  void setOpensUp(bool up) { opens_up_ = up; }

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  void toggle();
  void showPopup();

  QString title_, body_, detail_;
  PopupFrame* popup_ = nullptr;
  bool opens_up_ = false;
};

}  // namespace nvr::client::ui
