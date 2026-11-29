#pragma once
// 조립(c11, 계약 14) — 모든 영역을 잇는다. 영역끼리는 서로의 클래스를 만들지 않고 여기서만 연결된다.
//   세션(SessionManager) · 레이아웃(LayoutModel + LayoutSync ↔ RestLayoutRemote, appDataDir()/layout-cache-<사용자 id>.json)
//   · 동작(ActionRegistry · layout.shortcuts 덮어쓰기 · CommandPalette) · 메인 창(라이브 = screens::live::LivePage,
//   다른 작업 공간은 화면 모듈이 넣기 전까지 '준비 중') · AppBar 리소스(이 PC = LocalResourceSampler, 서버 = system/health 폴링)
//   · 분리 창(WindowManager) · 상태 표시줄 · SSE(recording_state · event → 타일)
//   · 화면 모듈(로그인 뒤 ScreenContext 를 만들어 screens::installAll — 화면은 ScreenHost 로만 붙는다).
//
// SSE 가정(서버에 아직 없음, PRD R12.4 표의 이름 · 필드):
//   recording_state {camera, state: "recording"|…} → GridView::setRecording(camera, state == "recording")
//   event {camera_id, type, start_us}              → GridView::flashEvent(camera_id, type, start_us)
//   camera_state 는 타일에 보이지 않는다(카메라 끊김은 타일의 Media 연결 상태가 보인다).
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QStringList>

#include "actions/action_registry.h"
#include "common/workspace.h"
#include "gridview/grid_view.h"
#include "net/rest_client.h"
#include "screens/screen_context.h"

class QAction;
class QLabel;
class QTabBar;
class QTimer;

namespace nvr::client::net {
class SessionManager;
class RestLayoutRemote;
struct SseEvent;
}  // namespace nvr::client::net
namespace nvr::client::layout {
class LayoutModel;
class LayoutSync;
}  // namespace nvr::client::layout
namespace nvr::client::actions {
class CommandPalette;
}
namespace nvr::client::ui {
class MainWindow;
}
namespace nvr::client::monitors {
class WindowManager;
}
namespace nvr::client::sysmon {
class LocalResourceSampler;
}
namespace nvr::client::screens {
class ScreenHost;
namespace live {
class LivePage;
}
}  // namespace nvr::client::screens

namespace nvr::client::app {

class AppLiveSource;
class LoginDialog;

class AppController : public QObject {
  Q_OBJECT
 public:
  struct Options {
    bool latency_overlay = false;  // --overlay: 지연 오버레이(요약)를 켠 채 시작
    int health_interval_ms = 2000;
  };

  // 기본 인자 `= {}` 는 두지 않는다 — GCC 는 바깥 클래스가 끝나기 전에 중첩 구조체의 기본 멤버 초기화를 쓰지 못한다
  explicit AppController(Options options, QObject* parent = nullptr);
  ~AppController() override;

  // 메인 창을 띄우고 로그인한다. 실패하면 loginFailed — 다시 부르면 된다.
  void start(const QStringList& servers, const QString& user, const QString& password);

  net::SessionManager* session() const { return session_; }
  layout::LayoutModel* model() const { return model_; }
  layout::LayoutSync* layoutSync() const { return sync_; }
  // 그 사용자의 레이아웃 캐시 파일(SHA-256 앞 16자 이름). 빈 id · 해시 실패면 빈 문자열 = 캐시 안 씀
  static QString layoutCachePath(const std::string& user_id);
  actions::ActionRegistry* actions() const { return actions_; }
  actions::CommandPalette* palette() const { return palette_; }
  ui::MainWindow* window() const { return window_; }
  monitors::WindowManager* windows() const { return windows_; }
  AppLiveSource* liveSource() const { return live_; }
  QTabBar* tabBar() const;
  // 라이브 작업 공간의 활성 탭 그리드. 탭이 없거나 분리된 창에 있으면 nullptr.
  gridview::GridView* activeGrid() const;
  screens::ScreenHost* screenHost() const { return screens_; }
  // 잠금 덮개(화면 · 조작 · 비밀번호 변경)가 있는가
  bool locked() const;
  // 화면 모듈을 설치했는가(처음 로그인 뒤 한 번)
  bool screensInstalled() const { return screens_installed_; }
  // 지연 오버레이 단계(live.latency_overlay 를 누를 때마다 다음 단계)
  video::OverlayMode overlayMode() const { return overlay_; }

  // 작업 공간마다 켜는 동작 범위(Global 은 늘 켜짐)
  static QSet<actions::Scope> scopesFor(Workspace w);

 protected:
  // 주 창까지 올라온(안쪽에서 받지 않은) 키 — 처리 안 된 키 동작(app.back · settings.save)을 실행한다
  bool eventFilter(QObject* watched, QEvent* event) override;

 signals:
  void loginFailed(const nvr::client::net::ApiError& error);

 private:
  void connectActions();
  // Esc 한 단계(S15-03): 라이브의 타일 최대화 복원 → 전체 화면 해제. 다른 작업 공간은 보이지 않는 라이브를 건드리지 않는다
  void stepBack();
  // Ctrl+S(설정 범위): 지금 설정 페이지의 보이고 켜진 저장 단추(objectName 이 -save 로 끝남)를 누른다
  void saveSettingsPage();
  // app/menu_catalog 의 구성표 + 화면 모듈 항목으로 mainMenu() 의 하위 메뉴 9개를 채운다(menuChanged 마다 다시)
  void buildMenu();
  void installScreens();
  void buildStatusBar();
  void refreshStatus();
  // 장애 조치에서 건너뛴 노드(인증서를 믿지 못함) 경고 — 다시 연결돼도 남는다
  void refreshTrustWarning();
  // 탭 바 · 활성 탭 그리드를 레이아웃에 맞춘다
  void refreshLive();
  gridview::GridView* makeGrid(const QString& tab);
  // 이름은 GET /api/v1/cameras 의 name(모르면 id)
  void applyCameraInfo(gridview::GridView* g);
  QList<gridview::GridView*> grids() const;
  void fetchCameras();
  void pollHealth();
  // 로그인 뒤 서버 제품 버전(GET /system/version)이 이 클라이언트와 다르면 알린다(R21.3 · E2E-S0-06, 막지 않는다)
  void checkServerVersion();
  void onSse(const net::SseEvent& ev);
  void onLayoutReplaced();
  void applyShortcutsFromLayout();
  void placeCamera(const QString& camera);
  void stepTab(int delta);
  void setOverlay(video::OverlayMode mode);
  QString activeTab() const;
  bool detachedFocused() const;

  Options options_;
  net::SessionManager* session_;
  net::RestLayoutRemote* remote_;
  layout::LayoutModel* model_;
  layout::LayoutSync* sync_;
  actions::ActionRegistry* actions_;
  AppLiveSource* live_;
  sysmon::LocalResourceSampler* sampler_;
  QTimer* health_timer_;
  ui::MainWindow* window_;
  actions::CommandPalette* palette_ = nullptr;
  monitors::WindowManager* windows_ = nullptr;
  screens::live::LivePage* live_page_ = nullptr;
  screens::ScreenHost* screens_ = nullptr;
  screens::ScreenContext screen_ctx_;
  QPointer<LoginDialog> login_progress_;  // start() 의 로그인이 끝날 때까지 '로그인 중' 으로 띄운 S0
  bool screens_installed_ = false;
  std::vector<QPointer<gridview::GridView>> grids_;  // 메인 · 분리 창의 그리드
  QAction* quit_ = nullptr;   // 파일 › 종료(app.quit)
  QAction* about_ = nullptr;  // 도움말 › 정보(help.about)
  QLabel* conn_label_ = nullptr;
  QLabel* node_label_ = nullptr;
  QLabel* trust_label_ = nullptr;
  // V2 · R12.4: SSE security_alert(계정 잠김) — 상태 표시줄에 건수 · 마지막 계정, 툴팁에 전부(모달 없음). 로그아웃하면 비운다
  QLabel* security_label_ = nullptr;
  QStringList security_lines_;
  bool security_critical_ = false;
  QLabel* pending_label_ = nullptr;
  struct CameraInfo {
    QString name;
  };
  std::map<QString, CameraInfo> cameras_;  // GET /api/v1/cameras(목록 순서는 camera_order_)
  QStringList camera_order_;
  std::map<QString, bool> recording_;      // SSE recording_state — 새로 만드는 그리드에도 넣는다
  video::OverlayMode overlay_ = video::OverlayMode::Off;
  bool sync_started_ = false;
  bool applying_keys_ = false;  // layout.shortcuts → 레지스트리 반영 중(되돌려 쓰지 않는다)
};

}  // namespace nvr::client::app
