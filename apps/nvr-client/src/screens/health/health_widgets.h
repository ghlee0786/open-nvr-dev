#pragma once
// 스트림 진단 · 시스템 상태가 함께 쓰는 작은 부품 — 상태 카드 · 의미 색조(tone) · 상태 기호(SVG 아이콘) · 구획 단추 · 카드 틀 QSS.
// 색조는 property("tone") 으로 두고 화면 QSS(healthStyle)의 선택자가 칠한다. 색만으로 뜻을 가르지 않게 상태에는
// 아이콘 모양(디자인 시스템 3절 — check-circle · triangle · x-circle · warning · diamond · info · circle)과 글자를 함께 둔다.
// 글꼴 글리프(✓ ▲ ✕ …)는 Windows 에서 컬러 이모지로 대체될 수 있어 상태 표시에 쓰지 않는다.
#include <QFrame>
#include <QList>
#include <QString>

class QHBoxLayout;
class QLabel;
class QToolButton;
class QVBoxLayout;

namespace nvr::client::screens::health {

enum class Tone { Normal, Ok, Warn, Bad, Muted };

// 상태 기호 — 아이콘 모양으로 뜻을 가른다
enum class Mark { None, Ok, Warn, Bad, Gap, Critical, Info, Idle };

QString toneId(Tone t);
// property("tone") 을 바꾸고 다시 칠한다
void setTone(QWidget* w, Tone t);
QLabel* mutedLabel(const QString& text, QWidget* parent);
// 체크되는 구획 단추(녹화 · 메인 / 라이브 · 서브 처럼 하나만 고르는 묶음에 넣는다)
QToolButton* segButton(const QString& text, const QString& object_name, QWidget* parent);
// 구획 단추 묶음 틀(캔버스 .seg — bg 바탕 · ln2 테두리 · 안쪽 2, 켜진 단추 acb · act · 600)
QFrame* segGroup(const QList<QToolButton*>& buttons, const QString& object_name, QWidget* parent);
// 화면 최상위에 setThemedStyle 로 거는 QSS — 카드(QFrame[card]) · 색조 · 흐린 글 · 띠 · 구획 묶음 · 칩 · 확인 줄
QString healthStyle();

// 기호의 아이콘 이름 · 색 토큰(빈 문자열 = 기호 없음)
QString markIcon(Mark m);
QString markToken(Mark m);
// 색조에서 기호(정상 ✓ · 주의 ▲ · 오류 ✕, 그 밖은 없음)
Mark markFor(Tone t);

// 상태 한 줄 — 기호 아이콘 + 글자. 테마 · 배율이 바뀌면 아이콘을 다시 그린다. property("mark") = 기호 아이콘 이름(E2E · 시험).
class StatusText : public QWidget {
  Q_OBJECT
  Q_PROPERTY(QString text READ text)
 public:
  explicit StatusText(QWidget* parent = nullptr);
  // tone 이 Normal 이면 기호의 색조를 쓴다
  void set(Mark mark, const QString& text, Tone tone = Tone::Normal);
  QString text() const;
  Mark mark() const { return mark_; }
  QLabel* label() const { return text_; }
  void setIconSize(int px);

 protected:
  bool event(QEvent* e) override;

 private:
  void repaintIcon();
  QLabel* icon_;
  QLabel* text_;
  Mark mark_ = Mark::None;
  int px_;
};

// 테두리 있는 판(QFrame[card="true"]) — 안쪽 여백 12, 세로 배치
class Card : public QFrame {
  Q_OBJECT
 public:
  explicit Card(QWidget* parent = nullptr);
  QVBoxLayout* box() const { return box_; }

 private:
  QVBoxLayout* box_;
};

// 지표 카드: 이름(작게) · 기호 + 값(크게, 색조) · 설명. 자식 objectName 은 <이름>-value · <이름>-detail · <이름>-mark.
class StatCard : public QFrame {
  Q_OBJECT
 public:
  StatCard(const QString& key, const QString& object_name, QWidget* parent = nullptr);
  // 기호는 색조에서(정상 ✓ · 주의 ▲ · 오류 ✕)
  void set(const QString& value, const QString& detail, Tone tone = Tone::Normal);
  void set(Mark mark, const QString& value, const QString& detail, Tone tone = Tone::Normal);
  QString value() const;
  QString detail() const;
  Tone tone() const { return tone_; }
  Mark mark() const { return mark_; }
  // 이름 줄 오른쪽 끝에 링크 단추 등
  void addHeadWidget(QWidget* w);
  // 값 오른쪽에 붙는 작은 글(예: "p99")
  void addValueSuffix(QWidget* w);
  void setValueFont(const QFont& f);

 protected:
  bool event(QEvent* e) override;

 private:
  void repaintMark();
  QLabel* key_;
  QLabel* mark_icon_;
  QLabel* value_;
  QLabel* detail_;
  QHBoxLayout* head_;
  QHBoxLayout* value_row_;
  Tone tone_ = Tone::Normal;
  Mark mark_ = Mark::None;
};

}  // namespace nvr::client::screens::health
