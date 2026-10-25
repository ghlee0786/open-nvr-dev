#pragma once
// 사용자 · 권한 화면의 작은 부품 — 줄바꿈 배치(FlowLayout) · 권한 맵 칸(PermCell, 직접 그림) · 상태 표시(StatusMark, SVG 아이콘 + 글).
// 상태 기호는 글꼴 글리프로 그리지 않는다(디자인 시스템 3절 — Windows 에서 컬러 이모지로 대체될 수 있다).
#include <QAbstractButton>
#include <QFrame>
#include <QLayout>
#include <QList>
#include <QString>

#include "screens/health/health_widgets.h"
#include "screens/roles/roles_logic.h"

class QLabel;

namespace nvr::client::screens::roles {

using health::Tone;

// 왼쪽에서 오른쪽으로 놓고 넘치면 다음 줄로(캔버스의 flex-wrap). 높이는 너비에 따라 정해진다.
class FlowLayout : public QLayout {
 public:
  explicit FlowLayout(QWidget* parent = nullptr, int hspace = 0, int vspace = 0);
  ~FlowLayout() override;

  void addItem(QLayoutItem* item) override;
  int count() const override { return static_cast<int>(items_.size()); }
  QLayoutItem* itemAt(int index) const override;
  QLayoutItem* takeAt(int index) override;
  Qt::Orientations expandingDirections() const override { return {}; }
  bool hasHeightForWidth() const override { return true; }
  int heightForWidth(int width) const override;
  QSize minimumSize() const override;
  QSize sizeHint() const override;
  void setGeometry(const QRect& rect) override;

 private:
  int place(const QRect& rect, bool apply) const;

  QList<QLayoutItem*> items_;
  int hspace_, vspace_;
};

// 권한 맵 칸 — 없음(· 실선) · 허용(✓ 채움 ac) · 거부(✕ 채움 rec) · 상속(흐린 ✓ · ✕ 점선). 저장 전 변경 = evt 점선 바깥 테두리.
// 누르면 clicked(Space 포함). E2E · 시험용 속성: cell = none|allow|deny|inherit, changed = bool.
class PermCell : public QAbstractButton {
  Q_OBJECT
 public:
  enum class Size { Cell, Legend };  // 32×24 · 18×16
  explicit PermCell(Size size = Size::Cell, QWidget* parent = nullptr);

  // state = none|allow|deny|inherit, shown = 그려 보일 기호(상속이면 물려받은 값)
  void setCell(const QString& state, Mark shown, bool changed);
  QString cellState() const { return state_; }
  Mark shown() const { return shown_; }
  bool changed() const { return changed_; }

  QSize sizeHint() const override;

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  Size size_;
  QString state_ = QStringLiteral("none");
  Mark shown_ = Mark::None;
  bool changed_ = false;
};

// 상태 기호(SVG 아이콘) + 글. 색조는 글(QLabel[tone])과 아이콘 색에 함께 건다.
// E2E · 시험용 속성: text · tone. chip=true 면 둥근 테두리 칩(화면 QSS QFrame[chip]).
class StatusMark : public QFrame {
  Q_OBJECT
  Q_PROPERTY(QString text READ text)
 public:
  enum class Sym { None, Ok, Bad, Warn, Switching, Empty };
  explicit StatusMark(const QString& object_name, QWidget* parent = nullptr, bool chip = false);

  void set(Sym sym, const QString& text, Tone tone);
  QString text() const;
  Sym sym() const { return sym_; }
  Tone tone() const { return tone_; }
  void setTextFont(const QFont& font);
  QLabel* textLabel() const { return text_; }

 private:
  void repaintIcon();

  QLabel* icon_;
  QLabel* text_;
  Sym sym_ = Sym::None;
  Tone tone_ = Tone::Normal;
  int icon_px_;
};

}  // namespace nvr::client::screens::roles
