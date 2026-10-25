#pragma once
// S15 단축키 · 명령 팔레트 — 설정 작업 공간의 페이지 "shortcuts"(objectName S15).
//   왼쪽: S15-01 명령 팔레트(검색 미리보기 · 예시) · S15-04 입력 장치
//   오른쪽: S15-02 머리(단축키 · 동작 n · 바꾼 키 n · ? · 저장 상태 · 인쇄용 요약 · [기본값으로] [저장])
//           → 기본값 복원 확인 띠 → 저장 실패 띠 → S15-03 충돌 띠(⚠ 충돌 n건 · 저장할 수 없음 · 충돌마다 [바꾸기])
//           / ✓ 충돌 없음 → 키 바꾸기 띠(키를 누르세요 · 기본 · 설계한 대안 키 · 키 없음 · [닫기]) → 범위 필터
//           → 키맵 표(범위 · 동작 · 키 · id). 표의 한 줄 = 와이어프레임 defs 한 줄(묶음 — shortcuts_logic.h KeymapEntry).
// 키맵은 초안(draft)에서 고치고 [저장] 때 ActionRegistry 와 사용자 화면 구성(layout.shortcuts)에 한꺼번에 넣는다
// → LayoutSync 가 서버에 올린다. 서버 저장이 시간 안에 끝나지 않으면 "이 PC 에만 적용" + 다시 시도 · 버리기.
// 서버 전환 중(세션 Reconnecting)에는 변경을 잠그고, 전환이 끝나면 못 올린 저장을 다시 보낸다.
// 충돌은 범위 위계로 본다(shortcuts_logic.h) — 충돌이 하나라도 있으면 저장이 꺼진다.
#include <functional>
#include <map>
#include <memory>
#include <string>

#include <QHash>
#include <QKeySequence>
#include <QList>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>
#include <QWidget>

#include "screens/shortcuts/input_devices.h"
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
    InputProbe* devices = nullptr;             // S15-04 장치 상태(없으면 이 PC 의 장치)
  };
  enum class SaveState { Clean, Dirty, Saving, Saved, Failed, Switching };
  struct EditOption {
    QString label;
    QList<QKeySequence> keys;  // 줄의 멤버 순서
    bool conflict = false;
    bool on = false;
  };

  explicit ShortcutsPage(Deps deps, QWidget* parent = nullptr);

  PalettePreview* preview() const { return preview_; }

  // 초안(동작 id 단위). 서버 전환 중에는 바뀌지 않는다.
  QKeySequence draftKey(const QString& id) const { return draft_.value(id); }
  void setDraftKey(const QString& id, const QKeySequence& key);
  // 바꾼 줄 수(와이어프레임 "바꾼 키 n")
  int changedCount() const;
  // 줄 단위 충돌(표 순서)
  QList<EntryConflict> conflicts() const { return conflicts_; }
  bool dirty() const;
  SaveState saveState() const { return save_state_; }
  static QString saveStateId(SaveState s);
  // 서버 전환 중 — 키 바꾸기 · [기본값으로] · [저장] 이 잠긴다
  bool locked() const { return switching_; }

  // 표의 줄
  const QList<KeymapEntry>& entries() const { return entries_; }
  QString entryOf(const QString& action_id) const { return entryIdOf(entries_, action_id); }

  // 키 바꾸기 띠 — id 는 줄 id 또는 그 줄의 동작 id
  void startEdit(const QString& id);
  void stopEdit();
  QString editing() const { return edit_; }  // 줄 id
  QList<EditOption> editOptions() const;
  void pickOption(int index);

  // 범위 필터(scopeFilterNames 의 이름)
  void setScopeFilter(const QString& name);
  QString scopeFilter() const { return filter_; }
  // 표에 보이는 줄 id(표 순서)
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
  // S15-04 장치 상태를 다시 읽는다(보이는 동안 2초마다 저절로)
  void refreshDevices();
  // 장치 상태를 알려 줄 곳을 바꾼다(시험 · 대조 그림). nullptr = 이 PC 의 장치.
  void setInputProbe(InputProbe* probe);

 signals:
  void intentRequested(const QString& id, const QVariantMap& args);
  void tabChosen(const QString& tab);

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;
  // 화면 모듈이 나중에 등록한 동작이 있으면 표를 다시 만든다
  void showEvent(QShowEvent* event) override;
  void hideEvent(QHideEvent* event) override;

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
  void schedulePreview();  // 다음 이벤트 고리에서 한 번(동작 활성 변화가 몰려 올 때)
  void setSaveState(SaveState s);
  void onSynced();
  void onSessionState(int state);
  void setEntryKeys(const QString& entry_id, const QList<QKeySequence>& keys);
  void activateEntry(const PaletteEntry& e);
  QString entryName(const QString& entry_id) const;
  QString scopeLabel(const QString& entry_id) const;

  Deps deps_;
  QList<actions::ActionDef> defs_;
  QList<KeymapEntry> entries_;
  QHash<QString, QKeySequence> draft_, applied_;
  std::map<std::string, std::string> server_base_;  // 마지막으로 서버에 저장된 덮어쓰기(버리기 대상)
  QList<EntryConflict> conflicts_;
  QString edit_;
  bool switching_ = false;
  bool resend_after_switch_ = false;      // 전환 뒤 다시 보낼 저장이 있다
  SaveState before_switch_ = SaveState::Clean;
  QString filter_ = QStringLiteral("전체");
  QStringList row_ids_;
  bool reset_asked_ = false;
  SaveState save_state_ = SaveState::Clean;
  QString saved_at_;
  QTimer save_timer_;
  bool applying_ = false;
  bool preview_pending_ = false;
  QDateTime now_;
  int fetch_generation_ = 0;
  PaletteSources sources_;  // 카메라 · 그룹(받은 것)

  ui::kit::ScreenState* state_ = nullptr;
  PalettePreview* preview_ = nullptr;
  QLabel* count_ = nullptr;
  QLabel* status_icon_ = nullptr;
  QLabel* status_ = nullptr;
  QLabel* edit_hint_ = nullptr;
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
  QLabel* table_empty_ = nullptr;
  QHash<QString, QPushButton*> key_buttons_;
  std::unique_ptr<InputProbe> own_probe_;
  InputProbe* probe_ = nullptr;
  QTimer device_timer_;
  QList<QLabel*> device_status_;
};

}  // namespace nvr::client::screens::shortcuts
