#pragma once
// 상태 기호 + 글자(S19 화면 안에서만 쓴다). 디자인 시스템 3절 — 문서의 기호(◆ ▲ ● ○ ✓ ✕)는 앱에서 SVG 아이콘으로 그린다
// (글꼴 글리프는 Windows 에서 컬러 이모지로 대체될 수 있다). 아이콘 · 글자 색은 토큰 이름으로 주고, 테마가 바뀌면 다시 칠한다.
// 속성: text(글자만) · icon(아이콘 이름, 없으면 빈 글자) · tone(토큰) — 시험 · E2E 가 본다.
#include <QString>
#include <QWidget>

class QLabel;

namespace nvr::client::screens::rules {

class SymbolLabel : public QWidget {
  Q_OBJECT
  Q_PROPERTY(QString text READ text)
  Q_PROPERTY(QString icon READ icon)
  Q_PROPERTY(QString tone READ tone)
 public:
  explicit SymbolLabel(QWidget* parent = nullptr);

  // icon 이 비면 글자만. tone = 아이콘 · 글자 색 토큰(비면 글자는 기본색, 아이콘은 tx2)
  void set(const QString& icon, const QString& text, const QString& tone = {});
  void setText(const QString& text);
  void setTextFont(const QFont& font);
  // 아이콘 크기(논리 px, 기본 12)
  void setIconSize(int px);
  // 글자 색을 아이콘과 다르게(비면 tone 과 같다)
  void setTextTone(const QString& tone);

  QString text() const;
  QString icon() const { return icon_; }
  QString tone() const { return tone_; }
  QLabel* textLabel() const { return text_; }

 private:
  void paint();
  void relayout();

  QLabel* sym_;
  QLabel* text_;
  QString icon_, tone_, text_tone_;
  bool text_tone_set_ = false;
  int px_ = 12;
};

}  // namespace nvr::client::screens::rules
