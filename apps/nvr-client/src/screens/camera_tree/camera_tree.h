#pragma once
// 왼쪽 카메라 트리(objectName "S1-08") — 모드 지역/그룹/전체 · 검색(이름 · IP · 모델) · 상태 필터 · 카메라 행.
//   데이터: GET /api/v1/cameras · /regions · /groups(없으면 그 모드만 서버 준비 중) + SSE 상태(handleSse).
//   끌기: 카메라 행 = 그 카메라, 폴더 = 그 아래 보이는 카메라(표시 순서) — layout/mime.h 의 카메라 MIME.
//   더블클릭 = 'live.focusCamera {camera}', 오른쪽 클릭 = 재생 · 녹화 다운로드 · 진단 의도.
// 행은 위젯 하나씩(objectName "S1-08-row-<표시 순서>", 속성 kind · key · status · label) — E2E 드라이버가
// objectName 으로 행을 찾아 누르고 끌 수 있게 하려고 항목 뷰 대신 행 위젯을 쓴다.
#include <functional>
#include <map>
#include <set>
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

namespace nvr::client::ui::kit {
class ScreenState;
}

namespace nvr::client::screens::camera_tree {

class TreeRow;

class CameraTree : public QWidget {
  Q_OBJECT
 public:
  using IntentHandler = std::function<void(const QString& id, const QVariantMap& args)>;
  // 이벤트가 온 카메라를 "⚑ 이벤트" 로 두는 시간
  static constexpr int kEventHoldMs = 5 * 60 * 1000;

  // rest 는 소유하지 않는다. 만든 뒤 reload() 를 불러야 불러온다.
  explicit CameraTree(net::RestClient* rest, QWidget* parent = nullptr);

  void setIntentHandler(IntentHandler handler) { intent_ = std::move(handler); }
  // 카메라 · 지역 · 그룹을 다시 읽는다(실시간 상태는 그대로 둔다)
  void reload();
  // camera_state · recording_state · event 를 반영하고 reset · config_changed · perm_changed 면 다시 읽는다.
  void handleSse(const net::SseEvent& ev);
  void focusSearch();

  Mode mode() const { return mode_; }
  void setMode(Mode mode);
  void setQuery(const QString& query);
  Filter filter() const { return filter_; }
  void setFilter(Filter filter);
  void setExpanded(const QString& folder_key, bool expanded);

  const std::vector<Row>& rows() const { return rows_; }
  QWidget* rowWidget(int index) const;
  // 선택한 행(없으면 -1)
  int currentRow() const;
  void selectRow(int index);
  ui::kit::ScreenState* body() const { return body_; }
  Counts counts() const;

  // 그 행을 끌 때 실을 MIME(볼 권한이 없는 카메라는 뺀다, 남는 게 없으면 nullptr). 새 객체 — 호출자가 소유.
  QMimeData* dragMime(int index) const;
  // 그 행의 오른쪽 클릭 메뉴(parent 소유)
  QMenu* contextMenu(int index, QWidget* parent);
  // 더블클릭 · Enter: 카메라면 live.focusCamera, 폴더면 접기 · 펴기
  void activateRow(int index);

 protected:
  void keyPressEvent(QKeyEvent* event) override;

 private:
  friend class TreeRow;
  void fetch(const QString& path, ui::kit::Probe* probe, net::ApiResult* result);
  void onLoaded();
  // 데이터 · 모드 · 검색 · 필터 → 행 위젯 · 상태 틀 · 개수
  void rebuild();
  void scheduleRebuild();
  void updateCounts();
  void startDrag(int index);
  void runMenu(int index, const QPoint& global_pos);
  void release();
  void invoke(const QString& id, const QVariantMap& args);
  void pruneEvents();
  QStringList liveCameras(const QStringList& cameras) const;
  uint32_t permsOf(const QString& camera) const;

  net::RestClient* rest_;
  IntentHandler intent_;
  Mode mode_ = Mode::Region;
  Filter filter_ = Filter::All;
  QString query_;
  std::set<QString> collapsed_;
  QString selected_;  // 선택한 행의 key

  std::vector<Camera> cameras_;
  std::vector<Region> regions_;
  std::vector<Group> groups_;
  std::map<QString, LiveState> states_;
  std::map<QString, qint64> event_at_ms_;
  ui::kit::Probe cameras_probe_ = ui::kit::Probe::Error, regions_probe_ = ui::kit::Probe::Error,
                 groups_probe_ = ui::kit::Probe::Error;
  net::ApiResult cameras_result_, regions_result_, groups_result_;
  int pending_ = 0;
  quint64 gen_ = 0;  // reload 마다 올려 늦게 온 응답을 버린다
  bool loaded_ = false;

  std::vector<Row> rows_;
  std::vector<TreeRow*> row_widgets_;
  int hold_ = 0;  // 끌기 · 메뉴가 도는 중
  bool rebuild_queued_ = false, rebuild_after_drag_ = false;

  QLabel* count_;
  QButtonGroup* modes_;
  QLineEdit* search_;
  std::map<Filter, QToolButton*> chips_;
  ui::kit::ScreenState* body_;
  QScrollArea* scroll_;
  QWidget* list_;
  QVBoxLayout* list_box_;
  QTimer* event_timer_;
};

}  // namespace nvr::client::screens::camera_tree
