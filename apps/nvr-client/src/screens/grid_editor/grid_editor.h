#pragma once
// 그리드 편집 화면(S2) — grid.edit {tab} 이 주 창 위(AppBar 아래 전체)에 덮어 연다.
//   머리: 요약 · 숨김 n대 · 바꾼 내용 n건 · 되돌리기 · [취소] [적용]   왼쪽: 프리셋 9종
//   가운데: 행 · 열 · 병합 · 병합 해제 · 선택 해제 + 칸 그리드          오른쪽: 탭 설정 · 순환 규칙 · 순환 순서 · 서버 버전
// 편집은 작업본(GridDraft)에만 하고 [적용] 때 LayoutModel 에 한 번에 넣은 뒤 LayoutSync 로 바로 올린다.
// 저장이 확인되면(saved) 닫고, 정해진 시간 안에 올라가지 않으면 편집 내용을 그대로 둔 채 [다시 시도] 를 보인다.
// 키: 되돌리기 Ctrl+Z · 병합 Ctrl+M · 병합 해제 Ctrl+Shift+M · 적용 Ctrl+Enter · 취소 Esc(열린 팝업이 먼저 닫힌다).
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include <QPointer>
#include <QString>
#include <QTimer>
#include <QWidget>

#include "screens/grid_editor/grid_draft.h"
#include "screens/screen_context.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QToolButton;

namespace nvr::client::ui::kit {
class Badge;
class Toast;
}  // namespace nvr::client::ui::kit

namespace nvr::client::screens::grid_editor {

class GridCanvas;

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
  // 마지막 작업 토스트(닫혔으면 nullptr)
  ui::kit::Toast* lastToast() const;

  // 부모 위(AppBar 아래)를 덮고 보인다
  void open();
  void undo();
  void mergeSelection();
  void unmergeSelection();
  void applyPreset(const QString& id);
  void resizeGrid(int rows, int cols);
  // [적용] — 바꾼 게 없으면 그냥 닫는다
  void apply();
  // [취소] — 바꾼 게 있으면 확인 줄을 보이고, 없으면 닫는다. 저장 실패 줄의 [버리기] 도 이것이다.
  void requestCancel();
  // 서버 전환 중(SessionManager Reconnecting) — 띠를 보이고, 적용한 내용은 전환이 끝난 뒤 보낸다(저장 제한 시간도 그때부터).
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
  QLabel* stateIcon(QWidget* parent, const QString& icon, const QString& token);
  void setStateIcon(QLabel* label, const QString& icon, const QString& token);
  void fit();
  void setSaveState(SaveState s);
  void startSave();
  void finish();
  void close(bool applied);
  void fetchCameras();
  QString cameraName(const QString& id) const;
  QString tabName(const std::string& id) const;
  int tabDwell(const std::string& id) const;
  bool tabInRotation(const std::string& id) const;

  ScreenContext ctx_;
  GridDraft draft_;
  SaveState save_state_ = SaveState::Idle;
  bool conflict_ = false, closing_ = false, switching_ = false;
  // 처음 [적용] 직전의 모델 판 — 저장 실패 뒤 [버리기] 로 닫으면 이것으로 되돌린다
  std::optional<layout::Layout> before_apply_;
  QString saved_at_;
  QTimer save_timer_;
  std::map<QString, QString> names_;
  QPointer<ui::kit::Toast> toast_;

  GridCanvas* canvas_ = nullptr;
  QLabel* tab_chip_ = nullptr;
  QLabel* summary_ = nullptr;
  ui::kit::Badge* hidden_ = nullptr;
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
