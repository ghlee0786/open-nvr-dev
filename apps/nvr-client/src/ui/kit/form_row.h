#pragma once
// 입력 한 줄 — 라벨은 늘 위에 보인다(자리표시로 라벨을 대신하지 않음). 필수는 "*" + 접근 이름에 "필수".
// 아래에 도움말 문장(t-sm tx3), 오류면 칸 테두리 rec + x-circle 12 + rect 글자(원인 · 고칠 방법).
#include <QString>
#include <QWidget>

class QLabel;

namespace nvr::client::ui::kit {

class FormRow : public QWidget {
  Q_OBJECT
 public:
  // field 는 이 줄이 소유한다
  FormRow(const QString& label, QWidget* field, QWidget* parent = nullptr, bool required = false);

  QWidget* field() const { return field_; }
  void setHelpText(const QString& text);
  // 빈 글자 = 오류 없음
  void setError(const QString& text);
  QString error() const;
  bool hasError() const { return !error().isEmpty(); }

 private:
  QWidget* field_;
  QLabel* help_;
  QWidget* error_row_;
  QLabel* error_icon_;
  QLabel* error_;
};

}  // namespace nvr::client::ui::kit
