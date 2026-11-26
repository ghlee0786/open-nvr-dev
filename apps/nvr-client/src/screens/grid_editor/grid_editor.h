#pragma once
// 그리드 편집 화면(S2) — grid.edit {tab} 이 주 창 위(AppBar 아래 전체)에 덮어 연다.
//   머리: 요약 · 숨김 n대 · 바꾼 내용 n건 · 되돌리기 · [취소] [적용]   왼쪽: 프리셋 9종
//   가운데: 행 · 열 · 병합 · 병합 해제 · 선택 해제 + 칸 그리드          오른쪽: 탭 설정 · 순환 규칙 · 순환 순서 · 서버 버전
// 편집은 작업본(GridDraft)에만 하고 [적용] 때 LayoutModel 에 한 번에 넣은 뒤 LayoutSync 로 바로 올린다.
// 저장이 확인되면(saved) 닫고, 정해진 시간 안에 올라가지 않으면 편집 내용을 그대로 둔 채 [다시 시도] 를 보인다.
// 키: 되돌리기 Ctrl+Z · 병합 Ctrl+M · 병합 해제 Ctrl+Shift+M · 적용 Ctrl+Enter · 취소 Esc(열린 팝업이 먼저 닫힌다).
// 되돌리기 알림은 캔버스처럼 그리드 바로 아래 가운데(S2-toast)에 둔다 — 오른쪽 패널 바닥(서버 버전)을 가리지 않게.
// 서버 버전 줄의 "시각 저장" 은 설치 때부터 LayoutSync::saved 를 듣는 SyncStamp 가 기억한다(편집 화면을 새로 열어도 보이게).
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <QElapsedTimer>
#include <QFrame>
#include <QKeySequence>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QWidget>

#include "actions/action_registry.h"
#include "screens/grid_editor/grid_draft.h"
#include "screens/screen_context.h"

class QCheckBox;
class QComboBox;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QToolButton;

namespace nvr::client::screens::grid_editor {

class GridCanvas;

// 마지막으로 서버와 맞춘 판 · 시각("HH:MM") — saved = 이 PC 가 올려 저장됨, 아니면 서버에서 받음.
struct SyncStamp {
  qint64 version = -1;
  QString time;
  bool saved = false;
};

// 되돌리기 알림(캔버스 role=status 줄) — 글 · [되돌리기](작은 보조 버튼) · ✕(알림 닫기). 10초 뒤 닫히고 마우스가 올라가
// 있으면 시간이 멈춘다. 포커스를 빼앗지 않는다(Ctrl+Z 가 같은 일을 한다).
class UndoNote : public QFrame {
  Q_OBJECT
 public:
  static constexpr int kUndoMs = 10000;
  explicit UndoNote(QWidget* parent);

  // 글을 바꾸고 다시 10초(캔버스 commit 의 toast = text)
  void post(const QString& text, std::function<void()> undo);
  // ✕ — 캔버스 closeToast(toast = '')
  void close();
  // [되돌리기]
  void undo();
  QString text() const;
  bool shown() const { return !isHidden(); }
  void setDuration(int ms) { duration_ms_ = ms; }
  int duration() const { return duration_ms_; }
  // 닫힐 때까지 시간을 재는 중인가(마우스가 올라가 있으면 멈춘다) · 남은 시간
  bool counting() const { return timer_.isActive(); }
  int remainingMs() const { return timer_.isActive() ? timer_.remainingTime() : remaining_ms_; }

 protected:
  void enterEvent(QEnterEvent* event) override;
  void leaveEvent(QEvent* event) override;

 private:
  QLabel* text_;
  std::function<void()> undo_;
  QTimer timer_;
  QElapsedTimer running_;
  int duration_ms_ = kUndoMs, remaining_ms_ = 0;
};

class GridEditor : public QWidget {
  Q_OBJECT
 public:
  enum class SaveState { Idle, Saving, Failed };
  static constexpr int kSaveTimeoutMs = 8000;

  // parent = 덮을 위젯(보통 ScreenHost::overlayParent()). tab 이 없으면 valid() 가 거짓.
  GridEditor(const ScreenContext& ctx, const QString& tab, QWidget* parent);

  bool valid() const { return draft_.valid(); }
  QString tabId() const;
  const GridDraft& draft() const { return draft_; }
  GridCanvas* canvas() const { return canvas_; }
  SaveState saveState() const { return save_state_; }
  void setSaveTimeoutMs(int ms) { save_timer_.setInterval(ms); }
  // 저장 제한 시간을 재는 중인가(서버 전환 중에는 재지 않는다)
  bool saveTimerRunning() const { return save_timer_.isActive(); }
  // 마지막 작업 알림(닫혔으면 nullptr)
  UndoNote* lastToast() const;
  // 설치가 들고 있는 마지막 저장 시각(서버 버전 줄)
  void setSyncStamp(std::shared_ptr<const SyncStamp> stamp);
  // 카메라 이름 받기 — 받는 동안 칸에 회색 자리 표시, 실패하면 원인 + [다시 시도] 줄(S2-03-names-error)
  void fetchCameras();

  // 부모 위(AppBar 아래)를 덮고 보인다. AppBar 위치에 "› 그리드 편집" 을 붙이고 닫으면 되돌린다.
  void open();
  void undo();
  void mergeSelection();
  void unmergeSelection();
  // 레지스트리의 지금 키(없으면 기본 키)
  QKeySequence keyOf(const char* id, const char* fallback) const;
  void applyPreset(const QString& id);
  void resizeGrid(int rows, int cols);
  // [적용] — 바꾼 게 없으면 그냥 닫는다
  void apply();
  // [취소] — 바꾼 게 있으면 확인 줄을 보이고, 없으면 닫는다. 저장 실패 줄의 [버리기] 도 이것이다.
  void requestCancel();
  // 서버 전환 중(SessionManager Reconnecting) — 띠를 보이고 편집을 잠근다(공통 규칙 '변경 잠김').
  // [적용] 은 받아 두었다가 전환이 끝난 뒤 보낸다(저장 제한 시간도 그때부터).
  void setServerSwitching(bool on);
  bool serverSwitching() const { return switching_; }

 signals:
  void closed(bool applied);

 protected:
  bool event(QEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  QWidget* buildHeader();
  QWidget* buildPresets();
  QWidget* buildCenter();
  QWidget* buildSide();
  // 작업본이 바뀐 뒤(text 가 있으면 되돌리기 토스트)
  void changed(const QString& text = {});
  void refresh();
  void refreshSelection();
  void refreshOrder();
  void refreshVersion();
  void restyleIcons();
  // 상태 기호(아이콘 + 글자의 아이콘 쪽) — token 색으로 그리고 테마가 바뀌면 다시 그린다
  // icon 은 아이콘 모음 이름이거나 이 화면이 그리는 "check"(✓) · "warning-fill"(속이 찬 ⚠)
  QLabel* stateIcon(QWidget* parent, const QString& icon, const QString& token, int px = 16);
  void setStateIcon(QLabel* label, const QString& icon, const QString& token);
  // 패널 머리(캔버스 .ph) — 제목 13/600 · 간격 8 · 안쪽 10 12 · 아래 선(top_line 이면 위 선도) · 오른쪽 끝 ?
  QWidget* panelHead(const QString& id, const QString& title, bool top_line, QWidget* parent, const QString& help_title,
                     const QString& body, const QString& detail, QWidget* extra = nullptr);
  // 편집이 잠겼나(저장 중 · 서버 전환 중)
  bool locked() const;
  void fit();
  void setSaveState(SaveState s);
  void startSave();
  void finish();
  void close(bool applied);
  QString cameraName(const QString& id) const;
  QString tabName(const std::string& id) const;
  int tabDwell(const std::string& id) const;
  bool tabInRotation(const std::string& id) const;

  ScreenContext ctx_;
  GridDraft draft_;
  SaveState save_state_ = SaveState::Idle;
  bool conflict_ = false, closing_ = false, switching_ = false;
  QSet<actions::Scope> scopes_before_;  // 열기 전 범위(닫을 때 그리드 편집만 끈다)
  QList<QMetaObject::Connection> action_links_;
  // 처음 [적용] 직전의 모델 판 — 저장 실패 뒤 [버리기] 로 닫으면 이것으로 되돌린다
  std::optional<layout::Layout> before_apply_;
  std::shared_ptr<const SyncStamp> stamp_;
  QTimer save_timer_;
  std::map<QString, QString> names_;
  UndoNote* toast_ = nullptr;
  // AppBar 위치 — 열기 전 글(닫을 때 되돌린다). 열지 않았으면 nullopt.
  std::optional<QString> crumb_before_;

  GridCanvas* canvas_ = nullptr;
  QLabel* tab_chip_ = nullptr;
  QLabel* summary_ = nullptr;
  QWidget* hidden_ = nullptr;
  QLabel* hidden_text_ = nullptr;
  QWidget* names_error_ = nullptr;
  QLabel* names_error_text_ = nullptr;
  QLabel* switching_text_ = nullptr;
  QWidget* presets_panel_ = nullptr;
  QWidget* dims_ = nullptr;
  QLabel* dirty_ = nullptr;
  QToolButton* undo_ = nullptr;
  QPushButton* cancel_ = nullptr;
  QPushButton* apply_ = nullptr;
  QWidget* confirm_ = nullptr;
  QLabel* confirm_text_ = nullptr;
  QWidget* error_ = nullptr;
  QLabel* error_text_ = nullptr;
  QWidget* switching_strip_ = nullptr;
  QLabel* version_icon_ = nullptr;
  std::vector<std::pair<QLabel*, QString>> strip_icons_;  // (아이콘 자리, "아이콘 이름|토큰") — 테마가 바뀌면 다시 그린다
  std::map<QString, QPushButton*> presets_;
  QLabel* rows_ = nullptr;
  QLabel* cols_ = nullptr;
  QPushButton* rows_down_ = nullptr;
  QPushButton* rows_up_ = nullptr;
  QPushButton* cols_down_ = nullptr;
  QPushButton* cols_up_ = nullptr;
  QPushButton* merge_ = nullptr;
  QPushButton* unmerge_ = nullptr;
  QPushButton* clear_ = nullptr;
  QLabel* sel_count_ = nullptr;
  QLineEdit* name_ = nullptr;
  QCheckBox* in_rotation_ = nullptr;
  QComboBox* dwell_ = nullptr;
  QCheckBox* rule_event_ = nullptr;
  QCheckBox* rule_input_ = nullptr;
  QCheckBox* rule_windows_ = nullptr;
  QListWidget* order_ = nullptr;
  QLabel* version_ = nullptr;
};

}  // namespace nvr::client::screens::grid_editor
