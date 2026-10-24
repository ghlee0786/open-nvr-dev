#pragma once
// 명령 팔레트(계약 11, Ctrl+K). 동작 · 카메라 · 탭을 한 목록으로 검색해 실행한다.
// 동작은 QAction::trigger 로 직접 실행하고, 카메라 · 탭은 신호로 알린다(조립 c11 이 잇는다).
#include <functional>

#include <QList>
#include <QString>
#include <QStringList>
#include <QWidget>

class QLineEdit;
class QTreeWidget;

namespace nvr::client::actions {

class ActionRegistry;

struct PaletteItem {
  enum class Kind { Action, Camera, Tab } kind = Kind::Action;
  QString id, title, subtitle, key_hint;
  // 계약 밖 확장 — 범위 밖(비활성) 동작은 뒤로, boost 는 같은 단계 안에서 순위를 올린다(최근 실행, 0~90).
  bool enabled = true;
  int boost = 0;
};

// 대소문자 무시 · 제목 기준 점수: 부분 문자열 > 단어 시작(예: "전화" → "전체 화면") > 순서 유지 부분열(퍼지),
// 그 밖에 부제에만 부분 문자열로 맞으면 맨 아래 단계. 한글 초성은 그 음절과 같다고 본다('ㅈㅁ' → '정문').
// 순서: enabled 먼저 → 점수 + boost → 원래 순서. 맞지 않는 항목은 뺀다. 빈 검색어면 전부(같은 순서 규칙).
QList<PaletteItem> search(const QString& query, const QList<PaletteItem>& items, int limit);

class CommandPalette : public QWidget {
  Q_OBJECT
 public:
  // 테두리 없는 떠 있는 창(Qt::Popup). 만들 때 registry 에 app.palette 동작이 있으면 그 triggered 에 popup 을
  // 잇는다(registerDefaults 뒤에 만든다).
  CommandPalette(ActionRegistry* registry, QWidget* parent);

  void setCameraSource(std::function<QList<PaletteItem>()> source);
  void setTabSource(std::function<QList<PaletteItem>()> source);
  // 후보를 새로 모으고 입력을 비운 채 부모 창 위 가운데 위쪽에 띄운다.
  void popup();

 signals:
  void cameraChosen(const QString& camera);
  void tabChosen(const QString& tab);

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  void refresh();
  void activate(int row);

  ActionRegistry* registry_;
  std::function<QList<PaletteItem>()> cameras_, tabs_;
  QLineEdit* input_;
  QTreeWidget* list_;
  QList<PaletteItem> items_;  // popup 때 모은 후보
  QList<PaletteItem> shown_;  // 지금 목록(행 순서)
  QStringList recent_;        // "kind:id", 최근 실행이 앞
};

}  // namespace nvr::client::actions
