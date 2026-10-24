#pragma once
// ? 도움말 버튼(계약 5) — 누르면 제목 · 안내 · [자세히](detail 펼침) 팝업. Esc · 바깥 클릭으로 닫힌다(Qt::Popup).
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

 private:
  void showPopup();

  QString title_, body_, detail_;
  QFrame* popup_ = nullptr;
};

}  // namespace nvr::client::ui
