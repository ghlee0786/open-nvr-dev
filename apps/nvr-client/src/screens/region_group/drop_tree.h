#pragma once
// 지역 · 그룹 · 미배치 목록이 함께 쓰는 끌어 놓기 트리. 항목은 종류(kind: 'r' 지역 · 'c' 카메라 · 'g' 그룹)와 id 를 갖고,
// 끄는 것은 그 둘만 실어 보낸다. 놓을 때 트리가 직접 항목을 옮기지 않는다 — 화면이 서버에 반영한 뒤 다시 그린다.
// 놓을 자리는 항목 위 ¼ = 앞, 아래 ¼ = 뒤, 가운데 = 안(빈 곳 = 최상위 안). 놓을 수 있는지는 화면의 판정 함수가 정한다.
// 끄는 동안(캔버스 "끄는 중" · "여기 놓기"): 끄는 행은 흐리게 + "끄는 중" 태그(카드는 고른 모양 + 아랫줄 "· 끄는 중"),
// 안에 놓을 행은 --acb 바탕 + 점선 + "여기 놓기" 태그, 앞 · 뒤는 2px 줄.
#include <functional>

#include <QPersistentModelIndex>
#include <QString>
#include <QStyledItemDelegate>
#include <QTreeWidget>

namespace nvr::client::screens::region_group {

constexpr int kKindRole = Qt::UserRole + 1;
constexpr int kIdRole = Qt::UserRole + 2;
// 행 그리기(RowDelegate) — 캔버스처럼 [유형 배지] 이름 · 덧붙임
constexpr int kBadgeRole = Qt::UserRole + 3;      // 배지 글자(사이트 · 건물 · … · 카메라). 비면 배지 없음
constexpr int kBadgeToneRole = Qt::UserRole + 4;  // 배지 글자색 토큰(pu · ac · okt · evt · tx2 · tx3)
constexpr int kMetaRole = Qt::UserRole + 5;       // 이름 뒤 흐린 덧붙임("· 정문 감시" · "· 정문 › 101호")
constexpr int kMetaToneRole = Qt::UserRole + 6;   // 덧붙임 글자색 토큰(기본 tx3)
// 카드 모양(미배치 목록): 이름 + 아랫줄 + (제안 칩 + [제안대로])
constexpr int kCardRole = Qt::UserRole + 7;
constexpr int kSubRole = Qt::UserRole + 8;       // 아랫줄 글자(IP · "✕ 조사 실패 · 배치만")
constexpr int kSubToneRole = Qt::UserRole + 9;   // 아랫줄 글자색 토큰(기본 tx3)
constexpr int kSubMonoRole = Qt::UserRole + 10;  // 아랫줄을 고정폭으로(IP)
constexpr int kSuggestRole = Qt::UserRole + 11;  // 제안 칩 글자("제안 · 외곽 › 후문"). 있으면 [제안대로] 를 그린다

// 행 · 카드를 그리고 카드 안 [제안대로] 누름을 알린다
class RowDelegate : public QStyledItemDelegate {
  Q_OBJECT
 public:
  using QStyledItemDelegate::QStyledItemDelegate;
  void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
  QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;
  // 카드 안 [제안대로] 자리(뷰포트 좌표). 제안이 없으면 빈 사각형.
  static QRect suggestButtonRect(const QRect& item_rect, const QModelIndex& index);

 signals:
  void suggestClicked(const QModelIndex& index);

 protected:
  bool editorEvent(QEvent* event, QAbstractItemModel* model, const QStyleOptionViewItem& option,
                   const QModelIndex& index) override;
};

class DropTree : public QTreeWidget {
  Q_OBJECT
 public:
  enum class Where { On, Before, After };
  struct Drag {
    QChar kind;
    QString id;
  };
  // drop=false 면 놓을 수 있는지만 묻고, true 면 실행한다. target 이 null 이면 빈 곳.
  using Handler = std::function<bool(const Drag&, QTreeWidgetItem* target, Where where, bool drop)>;

  explicit DropTree(QWidget* parent = nullptr);

  void setHandler(Handler handler) { handler_ = std::move(handler); }
  static QTreeWidgetItem* makeItem(QChar kind, const QString& id, const QString& text);
  QTreeWidgetItem* findItem(QChar kind, const QString& id) const;
  // pos(viewport 좌표)에 놓으면 어디인가
  Where whereAt(const QPoint& pos, QTreeWidgetItem** item) const;
  // pos 에 d 를 놓는다(dropEvent 가 부른다). 놓을 수 없으면 false.
  // 시험은 이것을 직접 부른다 — QApplication 이 Drop 이벤트를 진행 중인 끌기의 대상에게만 보내서.
  bool dropAt(const Drag& d, const QPoint& pos);

  static const char* mimeType();
  // 카드 모양 목록(한 열 · 들여쓰기 없음 · 행 대신 카드)
  void setCardMode(bool on);
  // 고른 행 왼쪽에 2px 강조 막대(캔버스의 inset 2px --ac)
  void setSelectionBar(bool on) { selection_bar_ = on; }

  // 끄는 중인 항목(이 트리에서 끌기를 시작하면 startDrag 가 두고 끝나면 지운다). null = 없음
  void setDragSource(QTreeWidgetItem* item);
  bool isDragSource(const QModelIndex& index) const;
  // 놓을 자리 표시(dragMoveEvent 가 둔다). item 이 null 이면 빈 곳(트리 전체 테두리)
  void setDropHint(QTreeWidgetItem* item, Where where);
  void clearDropHint();
  // 이 행이 "안에 놓기" 자리인가
  bool isDropTarget(const QModelIndex& index) const;
  static QString dragTag() { return QStringLiteral("끄는 중"); }
  static QString dropTag() { return QStringLiteral("여기 놓기"); }

 signals:
  void suggestClicked(QTreeWidgetItem* item);

 protected:
  void drawRow(QPainter* painter, const QStyleOptionViewItem& options, const QModelIndex& index) const override;
  QStringList mimeTypes() const override;
  QMimeData* mimeData(const QList<QTreeWidgetItem*>& items) const override;
  Qt::DropActions supportedDropActions() const override;
  void dragEnterEvent(QDragEnterEvent* event) override;
  void dragMoveEvent(QDragMoveEvent* event) override;
  void dragLeaveEvent(QDragLeaveEvent* event) override;
  void dropEvent(QDropEvent* event) override;
  void paintEvent(QPaintEvent* event) override;
  void startDrag(Qt::DropActions actions) override;
  void resizeEvent(QResizeEvent* event) override;

 private:
  bool decode(const QMimeData* mime, Drag* out) const;

  Handler handler_;
  // 놓을 자리 표시(앞 · 뒤 = 줄, 안 = 바탕 + 테두리 + 태그). 다시 그려도 엉뚱한 행을 가리키지 않게 모델 색인으로
  QPersistentModelIndex hint_index_;
  QPersistentModelIndex drag_index_;
  Where hint_where_ = Where::On;
  bool hint_ = false;
  bool selection_bar_ = false;
};

}  // namespace nvr::client::screens::region_group
