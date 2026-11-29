#pragma once
// 분리 창 관리(계약 12 · PRD R9.6 · 디자인 S3) — 탭을 최상위 창으로 떼어 다른 모니터에 띄우고, R11 windows[] 로 기억 · 복원한다.
//
// 창마다 WindowSpec 하나를 둔다. spec.screen 은 "사용자가 둔 화면" 이다:
//   - 창이 옮겨지면(이동 · 크기 · 전체 화면) 300 ms 디바운스 뒤 지금 화면으로 다시 적고 windowsChanged.
//   - 기억한 화면이 없으면(복원 때 못 찾음 · 실행 중 빠짐) 주 모니터에 창 모드로 띄우고 displaced 로 둔다 —
//     이때는 spec 을 덮지 않으므로 toJson 에 원래 화면이 남고, 그 모니터가 돌아오면 원래 자리 · 모드로 되돌린다.
//     사용자가 displaced 창을 주 모니터가 아닌 화면으로 끌어 가면 그 화면을 새로 기억한다.
// 1차 범위는 kind "tab" 만 창으로 연다. 그 밖의 kind 는 restore → toJson 으로 그대로 돌려준다.
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <QList>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QString>
#include <QTimer>
#include <QWidget>
#include <nlohmann/json.hpp>

#include "monitors/screen_ref.h"
#include "monitors/screen_source.h"

class QAction;

namespace nvr::client::monitors {

// 분리 창의 내용. widget 은 창이 소유한다(nullptr 이면 그 탭은 열지 않는다 — 지워진 탭 등).
struct TabContent {
  QWidget* widget = nullptr;
  QString name;  // 창 제목 "<name> — Open NVR"
};
using ContentFactory = std::function<TabContent(const QString& tab)>;

// 창 하나의 지금 모습(창 배치 화면이 본다)
struct WindowState {
  WindowSpec spec;          // 기억한 것(toJson 의 그 원소)
  bool open = false;        // 창이 떠 있다(kind tab)
  int screen = -1;          // 창 중심이 있는 화면의 목록 위치, 없으면 -1
  bool fullscreen = false;  // 지금 전체 화면
  bool displaced = false;   // 기억한 화면이 없어 주 모니터에 임시로 떠 있다
  // 이번 실행에 restore 로 연 창이면 그때 화면을 찾은 방법(Primary = 못 찾음), 이번 실행에 새로 분리했으면 없음
  std::optional<ScreenMatch> restored;
};

class WindowManager : public QObject {
  Q_OBJECT
 public:
  // main_window = 메인 창(새로 분리할 때 "다음/이전 화면" 의 기준).
  WindowManager(ScreenSource* screens, QWidget* main_window, ContentFactory factory, QObject* parent = nullptr);
  ~WindowManager() override;  // 창을 지운다(신호 없음)

  // 탭을 메인 창 화면의 다음(step > 0) · 이전(step < 0) 화면에 창으로 띄운다(목록 순환, 화면이 하나면 같은 화면).
  // 이미 분리된 탭이면 그 창을 그 창 화면의 다음 · 이전 화면으로 옮긴다. 창 id 를 돌려준다(못 열면 "").
  QString detachTab(const QString& tab, int step = 1);
  // 탭을 화면 screen(목록 위치)에 띄운다 — 분리돼 있지 않으면 새로 분리한다. fullscreen 이 아니면 창 모드.
  // 화면이 없으면 "", 아니면 창 id.
  QString sendTab(const QString& tab, int screen, bool fullscreen);
  // 기억한 화면 · 자리 · 모드를 모두 지운다 — 지금 창은 그대로 두고, 다음 복원부터 주 모니터에 창 모드로 연다.
  // 지운 뒤 사용자가 창을 옮기면 그 자리를 다시 기억한다.
  void forgetScreens();
  // 창 순서대로(toJson 과 같은 순서)
  std::vector<WindowState> windows() const;
  ScreenSource* screenSource() const { return screens_; }
  // 창을 닫고 tabReattached. 사용자가 창을 닫아도 같다.
  void reattach(const QString& tab);
  // 분리 창 순환(S2-06) — from 을 띄운 창이 같은 자리에서 to 를 띄운다(제목 · 내용 · windows[] 의 tab).
  // from 창이 없거나 to 가 이미 창에 떠 있거나 내용을 못 만들면 false.
  bool retarget(const QString& from, const QString& to);
  // R11 windows[] 로 창을 다시 연다. 열려 있던 창은 먼저 되붙인다(tabReattached).
  void restore(const nlohmann::json& windows);
  // 지금 R11 windows[](창 순서대로)
  nlohmann::json toJson() const;
  // 분리돼 있으면 그 창, 아니면 nullptr
  QWidget* windowForTab(const QString& tab) const;
  // 그 창이 분리 창이면 그 탭, 아니면 빈 값 — 탭 동작이 「포커스 창에만」 작용하게(E2E-KEY-07 · SB7)
  QString tabOfWindow(const QWidget* window) const;
  // 분리 창에도 붙일 동작(그리드 단축키 — WindowShortcut 은 붙은 창이 활성일 때만 눌린다, E2E-KEY-07). 열린 창에도 바로 붙인다.
  void setWindowActions(QList<QAction*> actions);
  void setDebounceMs(int ms) { debounce_.setInterval(ms); }

 signals:
  void windowsChanged();  // toJson() 이 바뀌었을 수 있다(디바운스 뒤)
  void tabReattached(const QString& tab);

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  struct Entry {
    WindowSpec spec;
    QPointer<QWidget> window;  // kind 가 tab 이 아니면 null
    bool displaced = false;    // 기억한 화면이 없어 주 모니터에 임시로 떠 있다
    bool forgotten = false;    // 기억을 지웠다 — 사용자가 창을 옮기기 전까지 지금 자리를 다시 적지 않는다
    std::optional<ScreenMatch> restored;
  };

  Entry* entryForTab(const QString& tab);
  QWidget* createWindow(const QString& tab);
  void place(QWidget* w, const ScreenRef& target, const std::optional<QRect>& rect, const QRect& from, bool fullscreen);
  void onScreensChanged();
  void refresh();
  std::string newWindowId() const;

  QPointer<ScreenSource> screens_;
  QPointer<QWidget> main_;
  ContentFactory factory_;
  std::vector<Entry> entries_;
  QList<QAction*> window_actions_;
  QTimer debounce_;
};

}  // namespace nvr::client::monitors
