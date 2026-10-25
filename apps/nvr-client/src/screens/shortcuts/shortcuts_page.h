#pragma once
// S15 단축키 · 명령 팔레트 — 설정 작업 공간의 페이지 "shortcuts"(objectName S15).
//   왼쪽: S15-01 명령 팔레트(검색 미리보기 · 예시) · S15-04 입력 장치
//   오른쪽: S15-02 머리(단축키 · 동작 n · 바꾼 키 n · ? · 저장 상태 · 인쇄용 요약 · [기본값으로] [저장])
//           → 기본값 복원 확인 띠 → 저장 실패 띠 → S15-03 충돌 띠(⚠ 충돌 n건 · 저장할 수 없음 · [바꾸기]) / ✓ 충돌 없음
//           → 키 바꾸기 띠(키를 누르세요 · 기본 · 키 없음 · [닫기]) → 범위 필터 → 키맵 표(범위 · 동작 · 키 · id)
// 키맵은 초안(draft)에서 고치고 [저장] 때 ActionRegistry 와 사용자 화면 구성(layout.shortcuts)에 한꺼번에 넣는다
// → LayoutSync 가 서버에 올린다. 서버 저장이 시간 안에 끝나지 않으면 "이 PC 에만 적용" + 다시 시도 · 버리기.
// 충돌은 범위 위계로 본다(shortcuts_logic.h) — 충돌이 하나라도 있으면 저장이 꺼진다.
#include <functional>
#include <map>
#include <string>

#include <QHash>
#include <QKeySequence>
#include <QList>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>
#include <QWidget>

#include "screens/shortcuts/shortcuts_logic.h"

class QDialog;
class QFrame;
class QHBoxLayout;
class QLabel;
class QPushButton;
class QTableWidget;
class QToolButton;
class QVBoxLayout;

namespace nvr::client::actions {
class ActionRegistry;
}
namespace nvr::client::layout {
class LayoutModel;
class LayoutSync;
}  // namespace nvr::client::layout
namespace nvr::client::net {
class RestClient;
class SessionManager;
}  // namespace nvr::client::net
namespace nvr::client::ui::kit {
class ScreenState;
}

namespace nvr::client::screens::shortcuts {

class PalettePreview;

class ShortcutsPage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    actions::ActionRegistry* actions = nullptr;
    layout::LayoutModel* model = nullptr;
    layout::LayoutSync* sync = nullptr;        // 없으면 저장 = 이 PC 에 적용으로 끝
    net::RestClient* rest = nullptr;           // 카메라 · 그룹 · 지역(팔레트 미리보기)
    net::SessionManager* session = nullptr;    // 서버 전환 중 표시
  };
  enum class SaveState { Clean, Dirty, Saving, Saved, Failed, Switching };
  struct EditOption {
    QString label;
    QKeySequence key;
    bool conflict = false;
    bool on = false;
  };

  explicit ShortcutsPage(Deps deps, QWidget* parent = nullptr);

  PalettePreview* preview() const { return preview_; }

  // 초안
  QKeySequence draftKey(const QString& id) const { return draft_.value(id); }
  void setDraftKey(const QString& id, const QKeySequence& key);
  int changedCount() const;
  QList<KeyConflict> conflicts() const { return conflicts_; }
  bool dirty() const;
  SaveState saveState() const { return save_state_; }
  static QString saveStateId(SaveState s);

  // 키 바꾸기 띠
  void startEdit(const QString& id);
  void stopEdit();
  QString editing() const { return edit_; }
  QList<EditOption> editOptions() const;
  void pickOption(int index);

  // 범위 필터(scopeFilterNames 의 이름)
  void setScopeFilter(const QString& name);
  QString scopeFilter() const { return filter_; }
  // 표에 보이는 동작 id(표 순서)
  QStringList rowIds() const { return row_ids_; }

  // 기본값 복원(확인 띠 → 되돌리기). 바꾼 키가 없으면 askReset 은 아무것도 하지 않는다.
  void askReset();
  void cancelReset();
  void doReset();
  bool resetAsked() const { return reset_asked_; }

  // 저장 — 충돌이 있으면 아무것도 하지 않는다
  void save();
  void retrySave();
  void discard();
  void setSaveTimeoutMs(int ms) { save_timer_.setInterval(ms); }

  // 인쇄용 요약(닫으면 스스로 지워진다)
  QDialog* showSummary();
  // 카메라 · 그룹 · 지역을 다시 받는다(팔레트 미리보기)
  void reloadSources();
  // 시각 표현의 기준(시험용). 비우면 지금.
  void setNow(const QDateTime& now);

 signals:
  void intentRequested(const QString& id, const QVariantMap& args);
  void tabChosen(const QString& tab);

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;
  // 화면 모듈이 나중에 등록한 동작이 있으면 표를 다시 만든다
  void showEvent(QShowEvent* event) override;

 private:
  QWidget* buildLeft();
  QWidget* buildRight();
  QWidget* buildToolbar(QWidget* parent);
  QWidget* buildBands(QWidget* parent);
  QWidget* buildDevices(QWidget* parent);

  void loadFromRegistry();
  void rebuildTable();
  void refresh();
  void refreshTable();
  void refreshConflicts();
  void refreshEdit();
  void refreshStatus();
  void refreshPreview();
  void setSaveState(SaveState s);
  void onSynced();
  void activateEntry(const PaletteEntry& e);
  QString actionName(const QString& id) const;
  QString scopeLabel(const QString& id) const;

  Deps deps_;
  QList<actions::ActionDef> defs_;
  QHash<QString, QKeySequence> draft_, applied_;
  std::map<std::string, std::string> server_base_;  // 마지막으로 서버에 저장된 덮어쓰기(버리기 대상)
  QList<KeyConflict> conflicts_;
  QString edit_;
  QString filter_ = QStringLiteral("전체");
  QStringList row_ids_;
  bool reset_asked_ = false;
  SaveState save_state_ = SaveState::Clean;
  QString saved_at_;
  QTimer save_timer_;
  bool applying_ = false;
  QDateTime now_;
  int fetch_generation_ = 0;
  PaletteSources sources_;  // 카메라 · 그룹(받은 것)

  ui::kit::ScreenState* state_ = nullptr;
  PalettePreview* preview_ = nullptr;
  QLabel* count_ = nullptr;
  QLabel* status_ = nullptr;
  QToolButton* print_ = nullptr;
  QPushButton* reset_ = nullptr;
  QPushButton* save_ = nullptr;
  QFrame* reset_band_ = nullptr;
  QLabel* reset_text_ = nullptr;
  QFrame* fail_band_ = nullptr;
  QFrame* conflict_band_ = nullptr;
  QLabel* conflict_head_ = nullptr;
  QVBoxLayout* conflict_rows_ = nullptr;
  QLabel* ok_ = nullptr;
  QFrame* edit_band_ = nullptr;
  QLabel* edit_name_ = nullptr;
  QHBoxLayout* edit_opts_ = nullptr;
  QList<QPushButton*> edit_buttons_;
  QList<QPushButton*> scope_buttons_;
  QTableWidget* table_ = nullptr;
  QHash<QString, QPushButton*> key_buttons_;
};

}  // namespace nvr::client::screens::shortcuts
