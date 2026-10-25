#pragma once
// 스트림 진단 · 시스템 상태가 함께 쓰는 작은 부품 — 상태 카드 · 의미 색조(tone) · 구획 단추 · 카드 틀 QSS.
// 색조는 property("tone") 으로 두고 화면 QSS(healthStyle)의 선택자가 칠한다 — 색만으로 뜻을 가르지 않게 글에 ✓ ▲ ✕ ◆ 를 함께 쓴다.
#include <QFrame>
#include <QString>

class QHBoxLayout;
class QLabel;
class QToolButton;
class QVBoxLayout;

namespace nvr::client::screens::health {

enum class Tone { Normal, Ok, Warn, Bad, Muted };

QString toneId(Tone t);
// property("tone") 을 바꾸고 다시 칠한다
void setTone(QWidget* w, Tone t);
QLabel* mutedLabel(const QString& text, QWidget* parent);
// 체크되는 구획 단추(녹화 · 메인 / 라이브 · 서브 처럼 하나만 고르는 묶음에 넣는다)
QToolButton* segButton(const QString& text, const QString& object_name, QWidget* parent);
// 화면 최상위에 setThemedStyle 로 거는 QSS — 카드(QFrame[card]) · 색조 · 흐린 글 · 빈 칸 막대
QString healthStyle();

// 테두리 있는 판(QFrame[card="true"]) — 안쪽 여백 12, 세로 배치
class Card : public QFrame {
  Q_OBJECT
 public:
  explicit Card(QWidget* parent = nullptr);
  QVBoxLayout* box() const { return box_; }

 private:
  QVBoxLayout* box_;
};

// 지표 카드: 이름(작게) · 값(크게, 색조) · 설명. 자식 objectName 은 <이름>-value · <이름>-detail.
class StatCard : public QFrame {
  Q_OBJECT
 public:
  StatCard(const QString& key, const QString& object_name, QWidget* parent = nullptr);
  void set(const QString& value, const QString& detail, Tone tone = Tone::Normal);
  QString value() const;
  QString detail() const;
  Tone tone() const { return tone_; }
  // 이름 줄 오른쪽 끝에 링크 단추 등
  void addHeadWidget(QWidget* w);

 private:
  QLabel* key_;
  QLabel* value_;
  QLabel* detail_;
  QHBoxLayout* head_;
  Tone tone_ = Tone::Normal;
};

}  // namespace nvr::client::screens::health
