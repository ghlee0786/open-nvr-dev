#pragma once
// 왼쪽 카메라 트리(S1-08, 루트 objectName "cameraTree") — 모드 지역/그룹/전체 · 검색(이름 · 주소 · 경로) ·
// 상태 필터 칩(캔버스 Main.dc.html 그대로: 전체 · ✕ 끊김 n · ○ 녹화 안 됨 n · ⚑ 이벤트 n — 줄이 모자라면 다음 줄로) ·
// 폴더 행 = 펼침 삼각형 + 이름 + 개수, 카메라 행 = 상태 점 + 이름 + 상태 글자(⚑ 이벤트는 아이콘).
//   데이터: GET /api/v1/cameras · /regions · /groups(S11 과 같은 계약, 없으면 그 모드만 서버 준비 중).
//   상태: SSE(camera_state · recording_state · event, handleSse) + kRefreshMs 마다 주기 갱신(목록 다시 받기 ·
//         /cameras/{id}/diagnostics(camera.manage 가 있을 때) · 확인 안 된 이벤트 /events?acked=false — 등급 상관없이,
//         캔버스의 '모션'(정보 이벤트)도 ⚑).
//   선택: 클릭 = 하나, Ctrl = 더하기 · 빼기, Shift = 범위(키보드 Shift+위/아래 · Ctrl+A 도).
//   끌기: 고른 행 모두(폴더 = 그 아래 보이는 카메라) — layout/mime.h 의 카메라 MIME(볼 권한 LIVE 없는 카메라는 뺀다).
//   더블클릭 · Enter = 'live.focusCamera {camera}', 오른쪽 클릭 = 재생 · 녹화 다운로드 · 설정 · 진단 · 지도에서 보기
//   (권한이 없으면 숨기지 않고 비활성 + 툴팁). locate() = 'camera.locate' 의도(펼치고 고른다).
//   화면 상태: 불러오는 중 · 빈 상태 · 오류 · 권한 없음 · 서버 준비 중(S1-08-body 의 screenState). 서버 전환 중은
//   캔버스처럼 트리를 그대로 둔다(전역 S1-17 배너). 한 번 받은 뒤의 일시 오류(목록 · 이벤트 상태)는 직전 값(행 · 머리
//   개수 · 칩 수, 이벤트만이면 ⚑ · 이벤트 칩)을 흐리게 남기고 띠에 원인 + [다시 시도] — 조작은 막지 않는다.
//   루트 속성 treeState = loading|ready|empty|error|no_permission|server_pending|switching(E2E 용).
// 행은 위젯 하나씩(objectName "S1-08-row-<표시 순서>", 속성 kind · key · label · tag · status · count · selected) —
// E2E 드라이버가 objectName 으로 찾은 위젯만 누르고 끌 수 있어 항목 뷰 대신 행 위젯을 쓴다(수백 대까지).
#include <functional>
#include <map>
#include <set>
#include <utility>
#include <vector>

#include <QPointer>
#include <QString>
#include <QVariantMap>
#include <QWidget>

#include "net/rest_client.h"
#include "net/sse_client.h"
#include "screens/camera_tree/tree_model.h"
#include "ui/kit/feature_probe.h"

class QButtonGroup;
class QLabel;
class QLineEdit;
class QMenu;
class QMimeData;
class QScrollArea;
class QTimer;
class QToolButton;
class QVBoxLayout;

namespace nvr::client::net {
class SessionManager;
}

namespace nvr::client::ui::kit {
class ScreenState;
}

namespace nvr::client::screens::camera_tree {

class TreeRow;

class CameraTree : public QWidget {
  Q_OBJECT
 public:
  using IntentHandler = std::function<void(const QString& id, const QVariantMap& args)>;
  // 주기 갱신 간격 — 서버가 상태 SSE 를 아직 보내지 않아 이것이 상태를 맞추는 주된 길이다
  static constexpr int kRefreshMs = 10 * 1000;
  // 이 시간 안의 확인 안 된 심각 이벤트를 알람으로 본다
  static constexpr qint64 kAlarmWindowUs = 24LL * 3600 * 1000 * 1000;

  struct Deps {
    net::RestClient* rest = nullptr;
    net::SessionManager* session = nullptr;  // 전역 권한(camera.manage) 판정. 없으면 보지 않는다(허용).
  };

  // 만든 뒤 reload() 를 불러야 불러온다. 주기 갱신은 첫 reload 에서 시작한다.
  explicit CameraTree(Deps deps, QWidget* parent = nullptr);

  void setIntentHandler(IntentHandler handler) { intent_ = std::move(handler); }
  // 주기 갱신 간격(ms, 0 = 끔). 기본 kRefreshMs.
  void setRefreshInterval(int ms);
  // 카메라 · 지역 · 그룹을 다시 읽고 이어서 상태를 받는다. 처음이 아니면 내용을 그대로 둔 채 바꾼다.
  void reload();
  // 목록(카메라 · 지역 · 그룹) · 상태 응답을 기다리는 중
  bool busy() const { return pending_ > 0 || state_pending_ > 0; }
  // camera_state · recording_state · event 를 반영하고 reset · config_changed · perm_changed 면 다시 읽는다.
  void handleSse(const net::SseEvent& ev);
  // 서버 전환 중(캔버스 fo:'switching' = 트리는 그대로, 알림은 전역 S1-17 배너): 행 · 상태 · 개수 · 칩을 그대로 두고
  // 주기 갱신과 늦게 온 응답만 멈춘다(전환이 끝나면 호출자가 reload). 루트 속성 treeState = switching.
  void setSwitching(bool on);
  bool switching() const { return switching_; }
  // 조작 잠금(S1-18) 동안 캔버스처럼 흐리게(불투명도 0.45) 두고 트리로 가는 입력(누름 · 끌기 · 휠 · 키 · 메뉴 ·
  // 툴팁)을 트리 스스로도 버린다(캔버스 pointer-events:none — 떼어 낸 도크 창에서도). 루트 속성 controlLocked.
  // bar = 잠금 띠(S1-18-bar). 띠가 트리 위를 겹쳐 덮으면 그만큼 트리 안 맨 위에 빈 줄(S1-08-lockgap)을 넣어
  // 머리 · 목록을 아래로 민다(캔버스: 띠가 레이아웃 안에 있어 트리 전체가 내려간다).
  void setControlLocked(bool on, QWidget* bar = nullptr);
  bool controlLocked() const { return control_locked_; }
  // 잠금 띠가 트리 위를 덮는 높이만큼 맨 위 빈 줄을 맞춘다(띠 · 도크가 움직이면 — 떼어 낸 창이면 0)
  void updateLockGap();
  // 화면 잠금(S0-lock) 동안 트리를 불투명 덮개(S1-08-screenlock)로 가리고 입력을 버린다 — 주 창 덮개는 떼어 낸
  // 도크 창을 덮지 못한다. 루트 속성 screenLocked.
  void setScreenLocked(bool on);
  bool screenLocked() const { return screen_locked_; }
  // 한 번 받은 뒤 새로 받지 못한 직전 값 — 목록(카메라 · 이 모드의 지역/그룹) · 이벤트 상태. 흐리게(0.45) 그리되
  // 고르기 · 끌기 · 메뉴는 그대로 된다(공통 규칙 '오류 = 직전 값 흐리게 유지').
  bool listsStale() const;
  bool eventsStale() const { return !events_err_.isEmpty(); }
  void focusSearch();
  // 캔버스 왼쪽 패널 = flex 1 1 260px(최소 240 · 최대 290) — 도크가 처음 잡는 폭을 260 으로
  QSize sizeHint() const override;
  // 그 카메라가 보이도록 검색 · 필터를 풀고(가렸으면) 폴더를 펼쳐 고른다. 그 모드에 없으면 전체 모드로. 모르면 false.
  bool locate(const QString& camera);

  Mode mode() const { return mode_; }
  void setMode(Mode mode);
  QString query() const { return query_; }
  void setQuery(const QString& query);
  Filter filter() const { return filter_; }
  void setFilter(Filter filter);
  void setExpanded(const QString& folder_key, bool expanded);

  const std::vector<Row>& rows() const { return rows_; }
  QWidget* rowWidget(int index) const;
  int rowOf(const QString& key) const;
  // 키보드 초점이 있는 행(없으면 -1)
  int currentRow() const;
  // mods: 없음 = 그 행 하나, Ctrl = 더하기 · 빼기, Shift = 앞서 고른 행부터 범위
  void selectRow(int index, Qt::KeyboardModifiers mods = Qt::NoModifier);
  void selectAll();
  QStringList selectedKeys() const;
  // 고른 행들의 카메라(표시 순서 · 중복 없음)
  QStringList selectedCameras() const;
  ui::kit::ScreenState* body() const { return body_; }
  Counts counts() const;
  const std::map<QString, LiveState>& states() const { return states_; }

  // 그 행을 끌 때 실을 MIME — 그 행이 골라져 있으면 고른 행 전부, 아니면 그 행. 볼 권한 없는 카메라는 빼고
  // 남는 게 없으면 nullptr. 새 객체 — 호출자가 소유.
  QMimeData* dragMime(int index) const;
  // 그 행(골라져 있으면 고른 행 전부)의 오른쪽 클릭 메뉴(parent 소유)
  QMenu* contextMenu(int index, QWidget* parent);
  // 더블클릭 · Enter: 카메라면 live.focusCamera, 폴더면 접기 · 펴기
  void activateRow(int index);

 signals:
  // 머리(S1-08-head)를 두 번 눌렀다 — 도크를 떼거나 붙인다(도크 제목 줄은 캔버스처럼 없다)
  void detachRequested();

 protected:
  void resizeEvent(QResizeEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  // 초점 행의 1px 강조 테두리(선택과 따로)는 트리에 초점이 있을 때만
  void focusInEvent(QFocusEvent* event) override;
  void focusOutEvent(QFocusEvent* event) override;
  // 조작 잠금 동안만 앱에 걸어 트리(자손 포함)로 가는 입력을 버린다
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  friend class TreeRow;
  void onLoaded();
  void refreshStates();
  // 데이터 · 모드 · 검색 · 필터 → 행 위젯 · 상태 틀 · 개수
  void rebuild();
  void scheduleRebuild();
  void updateCounts();
  void updateTreeState();
  void startDrag(int index);
  void popupMenu(int index, const QPoint& global_pos);
  void release();
  void invoke(const QString& id, const QVariantMap& args);
  QStringList camerasOf(const std::vector<int>& indexes) const;
  QStringList withPerm(const QStringList& cameras, uint32_t bit) const;
  uint32_t permsOf(const QString& camera) const;
  bool hasGlobal(const QString& perm) const;
  void paintSelection();
  // 한 번 받은 뒤 새로 받지 못한 것(이 모드가 쓰는 목록 · 이벤트 상태)의 원인 — 비었으면 모두 새것
  QString staleReason() const;
  // 빈 상태의 [카메라 추가]는 camera.manage 가 있어야 — 없으면 끄고 툴팁에 이유
  void gateEmptyAction();
  // 잠금(조작 · 화면) 동안만 앱 이벤트 필터를 건다
  void applyInputBlock();

  Deps deps_;
  IntentHandler intent_;
  Mode mode_ = Mode::Region;
  Filter filter_ = Filter::All;
  QString query_;
  std::set<QString> collapsed_;
  std::set<QString> selected_;  // 고른 행의 key
  QString current_, anchor_;    // 키보드 초점 행 · Shift 범위의 시작

  std::vector<Camera> cameras_;
  std::vector<Region> regions_;
  std::vector<Group> groups_;
  std::map<QString, LiveState> states_;
  ui::kit::Probe cameras_probe_ = ui::kit::Probe::Error, regions_probe_ = ui::kit::Probe::Error,
                 groups_probe_ = ui::kit::Probe::Error;
  net::ApiResult cameras_result_, regions_result_, groups_result_;
  std::pair<ui::kit::Probe, net::ApiResult> fetched_[3];  // 불러오는 중인 응답(카메라 · 지역 · 그룹)
  int pending_ = 0;
  quint64 gen_ = 0;        // reload 마다 올려 늦게 온 응답을 버린다
  quint64 state_gen_ = 0;  // 상태 갱신마다
  int state_pending_ = 0;  // 아직 답이 오지 않은 상태 요청 수
  bool loaded_ = false;
  bool cameras_seen_ = false, regions_seen_ = false, groups_seen_ = false;  // 한 번이라도 받았다
  // 한 번 받은 뒤의 일시 오류(연결 실패 · 5xx) 원인 — 비어 있지 않으면 직전 값을 흐리게 두고 띠에 원인 + [다시 시도]
  QString cameras_err_, regions_err_, groups_err_, events_err_;
  bool switching_ = false;
  bool control_locked_ = false;
  bool screen_locked_ = false;
  bool input_blocked_ = false;  // 앱 이벤트 필터를 걸어 두었다
  QPointer<QWidget> lock_bar_;
  int refresh_ms_ = kRefreshMs;

  std::vector<Row> rows_;
  std::vector<Row> shown_;  // 지금 행 위젯으로 그려 둔 행
  std::vector<TreeRow*> row_widgets_;
  int hold_ = 0;  // 끌기가 도는 중(중첩 이벤트 루프)
  bool rebuild_queued_ = false, rebuild_after_drag_ = false;

  QLabel* count_;
  QWidget* head_;
  QWidget* lock_gap_;
  QWidget* screen_cover_;
  QButtonGroup* modes_;
  QLineEdit* search_;
  std::map<Filter, QToolButton*> chips_;
  ui::kit::ScreenState* body_;
  QScrollArea* scroll_;
  QWidget* list_;
  QVBoxLayout* list_box_;
  QTimer* refresh_timer_;
};

}  // namespace nvr::client::screens::camera_tree
