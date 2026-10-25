#pragma once
// 지역 · 그룹 · 미배치 목록이 함께 쓰는 끌어 놓기 트리. 항목은 종류(kind: 'r' 지역 · 'c' 카메라 · 'g' 그룹)와 id 를 갖고,
// 끄는 것은 그 둘만 실어 보낸다. 놓을 때 트리가 직접 항목을 옮기지 않는다 — 화면이 서버에 반영한 뒤 다시 그린다.
// 놓을 자리는 항목 위 ¼ = 앞, 아래 ¼ = 뒤, 가운데 = 안(빈 곳 = 최상위 안). 놓을 수 있는지는 화면의 판정 함수가 정한다.
#include <functional>

#include <QString>
#include <QTreeWidget>

namespace nvr::client::screens::region_group {

constexpr int kKindRole = Qt::UserRole + 1;
constexpr int kIdRole = Qt::UserRole + 2;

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

 protected:
  QStringList mimeTypes() const override;
  QMimeData* mimeData(const QList<QTreeWidgetItem*>& items) const override;
  Qt::DropActions supportedDropActions() const override;
  void dragEnterEvent(QDragEnterEvent* event) override;
  void dragMoveEvent(QDragMoveEvent* event) override;
  void dragLeaveEvent(QDragLeaveEvent* event) override;
  void dropEvent(QDropEvent* event) override;
  void paintEvent(QPaintEvent* event) override;

 private:
  bool decode(const QMimeData* mime, Drag* out) const;
  void clearHint();

  Handler handler_;
  // 놓을 자리 표시(앞 · 뒤 = 줄, 안 = 테두리)
  QTreeWidgetItem* hint_item_ = nullptr;
  Where hint_where_ = Where::On;
  bool hint_ = false;
};

}  // namespace nvr::client::screens::region_group
