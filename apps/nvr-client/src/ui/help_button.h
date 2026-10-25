#pragma once
// ? 도움말 버튼(계약 5 · 디자인 시스템 11절 C-Help) — 18px 원. 누르면 너비 300 팝업: 제목(13 600) + 닫기(✕) ·
// 안내(t-help) · [자세히](detail 펼침). Esc · 바깥 클릭 · ✕ 로 닫힌다(Qt::Popup). 열린 동안 동적 속성 open=true
// (acb 바탕 · ac 테두리), 열면 포커스가 제목으로, 닫으면 ? 로 돌아온다. 화면 가장자리에서는 왼쪽 · 위로 연다.
#include <QString>
#include <QToolButton>

class QFrame;

namespace nvr::client::ui {

class HelpButton : public QToolButton {
  Q_OBJECT
 public:
  HelpButton(QString title, QString body, QString detail = {}, QWidget* parent = nullptr);

  // 팝업(objectName "helpPopup"). 한 번도 열지 않았으면 nullptr.
  QFrame* popup() const { return popup_; }

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  void showPopup();

  QString title_, body_, detail_;
  QFrame* popup_ = nullptr;
};

}  // namespace nvr::client::ui
