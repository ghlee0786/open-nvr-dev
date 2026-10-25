#pragma once
// 이벤트 검색(S6) · 북마크(S21) 화면 안에서만 쓰는 작은 위젯 — 시각대별 분포 막대(S6-07) · 결과 카드 그림(S6-09)
// · 스냅샷 보기(S6-10) · 탭 세그먼트 · 북마크 아이콘. 색은 모두 테마 토큰(ThemeManager)과 영상 고정색(videoColor)으로.
#include <functional>

#include <QIcon>
#include <QLayout>
#include <QList>
#include <QPixmap>
#include <QStyledItemDelegate>
#include <QWidget>

class QAbstractButton;
class QButtonGroup;
class QToolButton;

namespace nvr::client::screens::event_search {

// 24시간 막대. 시각대 밖은 흐리게(ln3), 고른 막대는 tx 테두리 + 위에 "HH:00–HH:00 · n건" 말풍선.
// 막대를 누르면 hourClicked(h). 키보드: ←/→ 로 막대 이동, Enter/Space 로 고르기.
class HourBars : public QWidget {
  Q_OBJECT
 public:
  explicit HourBars(QWidget* parent = nullptr);

  void setCounts(const QList<int>& counts);  // 24칸
  const QList<int>& counts() const { return counts_; }
  // 시각대(하루 중 초) — 없으면 모두 포함. 끝 < 시작이면 자정을 넘긴다.
  void setRange(int from_s, int to_s);
  void clearRange();
  void setSelected(int hour);  // -1 = 없음
  int selected() const { return selected_; }
  bool inRange(int hour) const;
  // 막대 h 의 사각형(시험 · 접근성)
  QRect barRect(int hour) const;

  QSize sizeHint() const override { return {480, 130}; }

 signals:
  void hourClicked(int hour);

 protected:
  void paintEvent(QPaintEvent* e) override;
  void mouseReleaseEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void keyPressEvent(QKeyEvent* e) override;
  bool event(QEvent* e) override;

 private:
  int hourAt(const QPoint& p) const;
  QRect plotRect() const;

  QList<int> counts_;
  int from_s_ = -1, to_s_ = -1;
  int selected_ = -1;
  int focus_ = 0;
};

// 결과 카드(썸네일 보기) — 스냅샷(없으면 영상 바탕 + 안내) · 시각 · 심각도 기호 + 유형 · 확인 상태 · 카메라.
// 행의 값은 모델 열(시각 · 유형 · 카메라 · 확인)의 표시 글과 전경색을 그대로 쓰고, 스냅샷 · 시각 글은 콜백으로 받는다.
class EventCardDelegate : public QStyledItemDelegate {
  Q_OBJECT
 public:
  struct Source {
    std::function<QPixmap(int row)> snapshot;   // 비면 자리표시
    std::function<QString(int row)> shortTime;  // "10-23 02:41:18"
    std::function<QString()> placeholder;       // 스냅샷이 없을 때 글("스냅샷 서버 준비 중" …)
  };
  static constexpr int kGap = 10;
  static constexpr int kThumb = 100;

  explicit EventCardDelegate(Source src, QObject* parent = nullptr);
  void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& index) const override;
  QSize sizeHint(const QStyleOptionViewItem& opt, const QModelIndex& index) const override;
  void setCardWidth(int w) { width_ = w; }
  static int cardHeight();

 private:
  Source src_;
  int width_ = 180;
};

// 스냅샷 한 장 — 가운데를 채워 자르고 왼쪽 위에 "스냅샷" 칩(영상 고정색)
class SnapshotView : public QWidget {
  Q_OBJECT
 public:
  explicit SnapshotView(QWidget* parent = nullptr);
  void setPixmap(const QPixmap& pm);
  const QPixmap& pixmap() const { return pm_; }

 protected:
  void paintEvent(QPaintEvent* e) override;

 private:
  QPixmap pm_;
};

// 16px 돌아가는 원호(검색 중 진행 카드) — 보일 때만 돈다. 색 ac.
class Spinner : public QWidget {
  Q_OBJECT
 public:
  explicit Spinner(QWidget* parent = nullptr);
  QSize sizeHint() const override { return {16, 16}; }

 protected:
  void paintEvent(QPaintEvent* e) override;
  void showEvent(QShowEvent* e) override;
  void hideEvent(QHideEvent* e) override;

 private:
  int timer_ = 0;
  int angle_ = 0;
  void timerEvent(QTimerEvent* e) override;
};

// 결과 자리표시 카드(검색 중) — 썸네일 카드와 같은 격자(최소 180 · 간격 10)에 count 장. 색 pn · ln · rs.
class SkeletonGrid : public QWidget {
  Q_OBJECT
 public:
  explicit SkeletonGrid(int count, QWidget* parent = nullptr);
  int count() const { return count_; }
  int columns() const;

 protected:
  void paintEvent(QPaintEvent* e) override;

 private:
  int count_;
};

// 줄을 넘기는 흐름 배치(열람 요구 단계 알약) — 넘칠 때 다음 줄로.
class FlowLayout : public QLayout {
 public:
  explicit FlowLayout(QWidget* parent = nullptr, int hspacing = 4, int vspacing = 4);
  ~FlowLayout() override;
  void addItem(QLayoutItem* item) override;
  int count() const override { return static_cast<int>(items_.size()); }
  QLayoutItem* itemAt(int index) const override { return items_.value(index); }
  QLayoutItem* takeAt(int index) override;
  Qt::Orientations expandingDirections() const override { return {}; }
  bool hasHeightForWidth() const override { return true; }
  int heightForWidth(int width) const override { return doLayout(QRect(0, 0, width, 0), true); }
  QSize minimumSize() const override;
  QSize sizeHint() const override { return minimumSize(); }
  void setGeometry(const QRect& rect) override;

 private:
  int doLayout(const QRect& rect, bool test) const;
  QList<QLayoutItem*> items_;
  int hspace_, vspace_;
};

// 북마크 표(S21-01)의 칸 — 모든 칸이 같은 위 줄(와이어프레임 td vertical-align: top)에 글을 놓는다.
// Title = 굵게 + 다른 노드면 NODE 칩, TwoLine = 위 줄 + 아래 줄(mono 흐림), Plain = 위 줄만(TextAlignmentRole 의 가로
// 맞춤을 따른다 — 크기 칸은 오른쪽 · mono). 아래 줄 · 칩 글은 kSubRole 에 둔다.
// 0번 칸이면 고른 줄 왼쪽에 3px ac 막대(와이어프레임 box-shadow inset 3px var(--ac)).
class EvidenceCellDelegate : public QStyledItemDelegate {
  Q_OBJECT
 public:
  static constexpr int kSubRole = Qt::UserRole + 20;
  static constexpr int kSelectionBar = 3;
  enum class Kind { Title, TwoLine, Plain };
  EvidenceCellDelegate(Kind kind, QObject* parent = nullptr);
  void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& index) const override;

 private:
  Kind kind_;
};

// 칩 모양 토글(기간 · 요일 · 시각대 · 거름) — 테두리 ln2 · 켜짐 acb/ac/act. 모양은 화면 QSS 의 QToolButton[chip="true"].
QToolButton* chipButton(const QString& id, const QString& text, QWidget* parent);
// 칩 폭을 글자에 맞춘다(와이어프레임 .b.s = 글 + 좌우 8 + 테두리) — Qt 도구 버튼의 기본 여백이 CSS 보다 넓어
// 기간 칩이 한 줄에 3개만 들어가던 것. 켜짐(굵게) 폭으로 잡아 켜고 꺼도 크기가 변하지 않는다.
void fitChip(QToolButton* chip);
// 화면 QSS 조각: 칩 · 세그먼트 · 흐린 글
QString chipStyleTemplate();

// 북마크 아이콘(Phosphor bookmark-simple 모양을 16 격자로 그린다 — 공용 아이콘 묶음에 아직 없다). 테마 글자색(tx2).
QIcon bookmarkIcon();

// 세그먼트(이벤트 검색 | 북마크 · 증거 보존 · 썸네일 | 목록) — name 은 objectName(스타일 선택자도 이것)
QWidget* segmentWidget(const QString& name, QButtonGroup* group, const QList<std::pair<QAbstractButton*, int>>& buttons,
                       QWidget* parent);

}  // namespace nvr::client::screens::event_search
