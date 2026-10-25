#pragma once
// 이벤트 검색(S6) · 북마크(S21) 화면 안에서만 쓰는 작은 위젯 — 시각대별 분포 막대(S6-07) · 결과 카드 그림(S6-09)
// · 스냅샷 보기(S6-10) · 탭 세그먼트 · 북마크 아이콘. 색은 모두 테마 토큰(ThemeManager)과 영상 고정색(videoColor)으로.
#include <functional>

#include <QIcon>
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

// 칩 모양 토글(기간 · 요일 · 시각대 · 거름) — 테두리 ln2 · 켜짐 acb/ac/act. 모양은 화면 QSS 의 QToolButton[chip="true"].
QToolButton* chipButton(const QString& id, const QString& text, QWidget* parent);
// 화면 QSS 조각: 칩 · 세그먼트 · 흐린 글
QString chipStyleTemplate();

// 북마크 아이콘(Phosphor bookmark-simple 모양을 16 격자로 그린다 — 공용 아이콘 묶음에 아직 없다). 테마 글자색(tx2).
QIcon bookmarkIcon();

// 세그먼트(이벤트 검색 | 북마크 · 증거 보존 · 썸네일 | 목록) — name 은 objectName(스타일 선택자도 이것)
QWidget* segmentWidget(const QString& name, QButtonGroup* group, const QList<std::pair<QAbstractButton*, int>>& buttons,
                       QWidget* parent);

}  // namespace nvr::client::screens::event_search
