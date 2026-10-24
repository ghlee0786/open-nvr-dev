#pragma once
// 화면 도구줄(높이 36, 안의 버튼 28) · 구역 머리(제목 + 오른쪽 끝 ? 도움말).
// ? 도움말은 모든 화면에서 같은 자리(제목 줄 오른쪽 끝)에 둔다.
#include <QString>
#include <QWidget>

class QHBoxLayout;
class QLabel;

namespace nvr::client::ui {
class HelpButton;
}

namespace nvr::client::ui::kit {

class Toolbar : public QWidget {
  Q_OBJECT
 public:
  explicit Toolbar(QWidget* parent = nullptr);

  void addWidget(QWidget* w);
  void addSeparator();
  // 이후 addWidget 은 오른쪽 묶음에 들어간다
  void addStretch();
  // 오른쪽 끝 ? (한 번만)
  HelpButton* setHelp(const QString& title, const QString& body, const QString& detail = {});

 private:
  QHBoxLayout* box_;
  HelpButton* help_ = nullptr;
};

class SectionHeader : public QWidget {
  Q_OBJECT
 public:
  enum class Level { Screen, Panel, Group };  // t-lg 화면 · 창 제목 · t-md 패널 · 대화 상자 제목 · t-sm 600 묶음 머리
  explicit SectionHeader(const QString& title, Level level = Level::Panel, QWidget* parent = nullptr);

  void setTitle(const QString& title);
  QString title() const;
  // 제목 오른쪽(? 앞)에 버튼 등을 더한다
  void addWidget(QWidget* w);
  HelpButton* setHelp(const QString& title, const QString& body, const QString& detail = {});

 private:
  QHBoxLayout* box_;
  QLabel* title_;
  HelpButton* help_ = nullptr;
};

}  // namespace nvr::client::ui::kit
