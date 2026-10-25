#pragma once
// 카메라 추가 마법사(S8 · S9)만 쓰는 작은 그림 부품 — 단계 점 · 스위치 · 진행 막대 · 표 칸 그리기.
// 상태 기호(✓ ⚠ ✕)는 글리프가 아니라 아이콘(ui/icons.h)으로 그리고, 색은 토큰 이름으로 들고 있다가 그릴 때 읽는다
// (테마가 바뀌어도 다시 채울 필요가 없다).
#include <QAbstractButton>
#include <QCheckBox>
#include <QStyledItemDelegate>
#include <QWidget>

namespace nvr::client::screens::discovery {

// 표 칸 역할(QStandardItem::setData) — CellDelegate 가 읽는다
enum CellRole {
  kTokenRole = Qt::UserRole + 20,  // 글자 색 토큰(없으면 tx)
  kIconRole,                       // 글자 앞 아이콘 이름(res/icons)
  kIconTokenRole,                  // 아이콘 색 토큰(없으면 글자 색)
  kMonoRole,                       // 고정폭 글꼴(IP · MAC · 토큰)
  kBoldRole,                       // 600
  kChipsRole,                      // QStringList — 테두리 칩(ONVIF 프로파일)
  kSubRole,                        // 둘째 줄(고정폭 · tx3) — 카메라 칸 주소 · 단계 칸 ms
  kRowSelRole,                     // 0열에 true 면 그 행 바탕 sel(고른 카메라 · 쓰는 프로파일)
  kRadioRole,                      // true 면 CheckStateRole 을 라디오로 그린다
  kAutoRole,                       // true 면 라디오 옆 "자동" 칩
};

// 단계 점(22) — todo: ln3 테두리 · 번호 / on: ac 채움 · 번호 / done: okb 채움 · ok 테두리 · 체크(그린 선)
class StepDot : public QWidget {
  Q_OBJECT
 public:
  StepDot(int number, QWidget* parent = nullptr);
  void setState(const QString& state);  // todo | on | done
  QString state() const { return state_; }

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  int number_;
  QString state_ = QStringLiteral("todo");
};

// 켜기/끄기 스위치(role=switch) — 끔: rs 바탕 · ln3 테두리 · tx3 손잡이 / 켬: ac 바탕 · inv 손잡이
class Switch : public QAbstractButton {
  Q_OBJECT
 public:
  explicit Switch(QWidget* parent = nullptr);
  QSize sizeHint() const override;

 protected:
  void paintEvent(QPaintEvent* event) override;
};

// 체크 상자 — 표 행 체크(CellDelegate)와 같은 모양: 끔 ln3 테두리 · bg 바탕 / 켬 ac 채움 · inv 체크(캔버스 input checkbox)
class CheckBox : public QCheckBox {
  Q_OBJECT
 public:
  explicit CheckBox(const QString& text = {}, QWidget* parent = nullptr);
  QSize sizeHint() const override;
  QSize minimumSizeHint() const override { return sizeHint(); }

 protected:
  void paintEvent(QPaintEvent* event) override;
  bool hitButton(const QPoint& pos) const override { return rect().contains(pos); }
};

// 빈 결과 아이콘(32) — 돋보기 안 '−'(캔버스 magnifying-glass-minus), tx4 선 1.6
class EmptySearchIcon : public QWidget {
  Q_OBJECT
 public:
  explicit EmptySearchIcon(QWidget* parent = nullptr);

 protected:
  void paintEvent(QPaintEvent* event) override;
};

// 얇은 진행 막대(rs 바탕 · ac 채움)
class ProgressStrip : public QWidget {
  Q_OBJECT
 public:
  explicit ProgressStrip(QWidget* parent = nullptr);
  void setValue(double fraction);  // 0 … 1
  double value() const { return value_; }

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  double value_ = 0;
};

// 표 칸을 직접 그린다 — 바탕(고른 행 sel · 현재 행 sel + 왼쪽 ac 막대) · 아래 ln 선 · 체크 상자 · 라디오 + 자동 칩 ·
// ONVIF 칩 · 아이콘 + 글자 · 두 줄(굵은 이름 + 고정폭 둘째 줄). 체크 칸은 칸 어디를 눌러도 바뀐다.
class CellDelegate : public QStyledItemDelegate {
  Q_OBJECT
 public:
  explicit CellDelegate(QObject* parent = nullptr);
  void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
  QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;

 protected:
  bool editorEvent(QEvent* event, QAbstractItemModel* model, const QStyleOptionViewItem& option,
                   const QModelIndex& index) override;
};

}  // namespace nvr::client::screens::discovery
