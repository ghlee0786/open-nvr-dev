#pragma once
// 단축키(S15) 설정 페이지 "shortcuts" — 키맵 표(S15-02) · 충돌 · 기본값(S15-03).
//   동작 목록은 범위(Scope)별로 묶고 검색 · 범위 칩으로 거른다. 키 칸(S15-02-key-<id>)을 누르면 키 바꾸기 줄(S15-02-edit)이
//   열리고 새 키를 누르면 setUserKey 로 바로 적용한다. 충돌이면 상대 동작을 보이고 [덮어쓰기](상대 키를 비움)로 확인받는다.
//   [기본값으로](행 · 편집 줄)는 resetUserKey, 전체 되돌리기는 확인 띠(S15-03-resetAsk)를 한 번 더 거친다.
// 저장은 레지스트리 keysChanged → 조립(AppController)이 사용자 화면 구성(layout.shortcuts)에 넣어 서버로 올린다 —
//   이 화면은 LayoutSync 의 저장 대기(dirty)만 보인다(서버에 못 올리면 이 PC 에 임시 적용 상태).
#include <QKeySequence>
#include <QPointer>
#include <QString>
#include <QWidget>

#include "actions/action_registry.h"

class QButtonGroup;
class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class QVBoxLayout;

namespace nvr::client::layout {
class LayoutSync;
}

namespace nvr::client::screens::shortcuts {

class KeyCapture;

class ShortcutsPage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    actions::ActionRegistry* registry = nullptr;
    layout::LayoutSync* sync = nullptr;  // 없으면 저장 상태를 보이지 않는다
  };
  explicit ShortcutsPage(Deps deps, QWidget* parent = nullptr);

  // 키 바꾸기 줄을 그 동작으로 연다(키 칸을 누른 것과 같다). 모르는 id 면 닫는다.
  void editAction(const QString& id);
  QString editing() const { return editing_; }

 signals:
  void helpRequested();  // [단축키 도움말] — 설치가 도움말 덮개를 띄운다
  void notice(const QString& text);

 private:
  QWidget* buildToolbar();
  QWidget* buildFilter();
  QWidget* buildEdit();
  void rebuild();
  void refreshHeader();
  void refreshSave();
  void captured(const QKeySequence& key);
  void overwrite();
  void closeEdit();
  QString label(const QString& id) const;  // "범위 · 이름"

  Deps deps_;
  QString editing_;
  QKeySequence pending_;  // 충돌로 덮어쓰기 확인을 기다리는 키
  QString filter_scope_;  // "" = 전체, 아니면 scopeName
  QLabel* count_;
  QLabel* save_;
  QPushButton* reset_;
  QFrame* reset_ask_;
  QLabel* reset_text_;
  QFrame* conflicts_;
  QVBoxLayout* conflict_rows_;
  QLineEdit* search_;
  QButtonGroup* scopes_;
  QFrame* edit_;
  QLabel* edit_title_;
  KeyCapture* capture_;
  QLabel* conflict_;
  QPushButton* overwrite_;
  QPushButton* default_;
  QTreeWidget* table_;
  QLabel* empty_;
};

}  // namespace nvr::client::screens::shortcuts
