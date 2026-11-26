#pragma once
// E-map(S17) — "창" 의 별도 창(도구 창 id "emap")에 뜨는 화면. objectName S17. 와이어프레임 EMap.dc.html.
//   도구줄: E-map · ? · 위치 경로(S17-01-path) · [상위 지역] · 층(형제 지도) 단추 · [시야각] [이벤트 깜박임](켬 = 강조) ·
//           [편집](켬 = "편집 중") · 별도 창으로 분리(S17-detach → 창 배치 monitors.arrange) · 저장 상태 칩.
//   저장 실패 띠(S17-failed): 원인 · 시각 + [다시 시도] [변경 버리기] — 편집 내용은 그대로 남는다.
//   지도 틀(S17-01 판, emap_canvas.h) + 범례 · 확대 단추 · 미리보기(S17-04: 영상 위 이름 · 시각, 상태, [라이브] [재생] ✕) ·
//   판 안 상태 카드(S17-01-state: 평면도 없음 · 불러오는 중 · 오류, emap_state_view.h).
//   오른쪽: 하위 지역(S17-03-list — 평면도가 없거나 핫스팟이 덮지 않은 하위가 있을 때) · 이 지역 카메라(S17-02-list,
//   누르면 미리보기 · 끌면 그리드 칸) · 편집(S17-05: 평면도 바꾸기 · 하위 지역 그리기 · 방향 · 시야각 · 거리 · [취소] [저장]).
//   편집 끝내기([편집 중] · [취소] · [변경 버리기])는 바꾼 것이 있으면 버리고 10초 되돌리기 토스트를 띄운다.
// 서버: 지도 = GET /api/v1/regions, 카메라 = GET /api/v1/cameras(map_id · map_x · map_y), 위치 저장 = PUT /api/v1/cameras/{id},
//   상태 = GET /api/v1/events(최근 10분) · GET /api/v1/alarms · SSE(event · camera_state · alarm).
//   평면도 · 방향 · 시야각 · 핫스팟은 지도 API(mapsEndpoints) — 없으면 그 부분만 "서버 준비 중"(칩 S17-01-plan · 편집 칸 비활성 + 툴팁).
// 편집은 camera.manage — 없으면 [편집] 비활성 + 툴팁("권한: camera.manage 필요"). 서버 전환 중에는 저장을 잠근다.
#include <functional>
#include <optional>

#include <QDateTime>
#include <QImage>
#include <QMap>
#include <QPointer>
#include <QString>
#include <QVariantMap>
#include <QWidget>

#include "net/rest_client.h"
#include "screens/emap/emap_logic.h"

class QComboBox;
class QFrame;
class QLabel;
class QListWidget;
class QPushButton;
class QSpinBox;
class QTimer;
class QToolButton;
class QHBoxLayout;

namespace nvr::client::net {
class SessionManager;
struct SseEvent;
}  // namespace nvr::client::net
namespace nvr::client::gridview {
class ILiveSource;
class LiveHandle;
}  // namespace nvr::client::gridview
namespace nvr::client::video {
class VideoWidget;
}
namespace nvr::client::ui::kit {
class ScreenState;
}

namespace nvr::client::screens::emap {

class EmapCanvas;
class MapStateView;

// 시스템 "동작 줄이기"(Windows: 클라이언트 영역 애니메이션 끔). 다른 OS 는 false.
bool systemReducedMotion();

class EmapPage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    net::SessionManager* session = nullptr;  // 권한 · SSE · 서버 전환. 없으면 모두 허용 · SSE 없음
    gridview::ILiveSource* live = nullptr;    // 미리보기 영상. 없으면 영상 자리에 글만
    std::function<qint64()> now;              // UTC μs, 비면 지금
    std::function<bool()> reduced_motion = systemReducedMotion;
    // [평면도 바꾸기]의 파일 고르기(시험은 바꾼다). 빈 값 = 취소
    std::function<QString(QWidget*)> pick_file;
  };

  explicit EmapPage(Deps deps, QWidget* parent = nullptr);
  ~EmapPage() override;

  // 지역 · 카메라 · 지도 · 상태를 다시 받는다(보던 지도 · 고른 카메라는 그대로)
  void reload();
  // 그 지도로(빈 값 = 지금 지도, 처음이면 첫 최상위 지역). 불러오기 전이면 끝난 뒤 연다.
  void openMap(QString map);
  // 그 카메라가 놓인(없으면 속한) 지도로 가서 고르고 미리보기를 연다
  void focusCamera(QString camera);
  QString currentMap() const { return map_; }
  bool loaded() const { return loaded_; }
  bool mapsAvailable() const { return maps_ok_; }

  void selectCamera(QString camera);  // 미리보기 열기
  void closePreview();
  QString previewCamera() const { return preview_camera_; }

  bool canEdit() const;  // camera.manage
  bool editing() const { return editing_; }
  void setEditing(bool on);
  // 편집 초안 — 저장 전까지 화면에만
  void placeCamera(const QString& camera, QPointF pos);
  void setCone(const QString& camera, const Cone& cone);
  // 평면도 파일을 초안에 넣는다. 20 MB 초과 · PNG/SVG 아님 · 못 읽음이면 false(이유는 S17-05-image-error).
  bool loadPlanFile(const QString& path);
  // 하위 지역 그리기(S17-05): 켜면 판에서 끈 영역이 고른 하위 지역(S17-05-region)의 핫스팟 초안이 된다
  void setDrawing(bool on);
  void setHotspot(const QString& region, const QRectF& rect);
  const Draft& draft() const { return draft_; }
  void save();
  void retry();
  void discard();  // 초안 · 실패한 요청을 버리고 다시 불러온다(10초 되돌리기)
  bool busy() const { return busy_; }
  bool saveFailed() const { return !pending_.isEmpty() && !busy_; }

  EmapCanvas* canvas() const { return canvas_; }
  MapStateView* mapState() const { return map_state_; }

 signals:
  void intentRequested(const QString& id, const QVariantMap& args);
  void notice(const QString& text);

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;
  void showEvent(QShowEvent* event) override;

 private:
  QWidget* buildToolbar();
  QWidget* buildFailBand();
  QWidget* buildMap();
  QWidget* buildPreview(QWidget* parent);
  QWidget* buildSide();
  QWidget* buildEditPanel(QWidget* parent);

  void finishLoad();
  void loadImage();
  void onSse(const net::SseEvent& ev);
  void refreshAll();      // 도구줄 · 판 · 목록 · 편집 칸 · 상태
  void refreshToolbar();
  void refreshCanvas();
  void refreshLists();
  void refreshEditPanel();
  void refreshPreview();
  void refreshMapState();
  void refreshSaveState();
  void placePreview();
  void refreshClock();
  // 편집 초안을 버린다 — 바꾼 것이 있으면 10초 되돌리기 토스트(되돌리면 같은 지도에서 편집을 다시 연다)
  void dropDraft(bool and_reload);
  void paintStatusIcons();  // property("statusIcon") 을 단 QLabel 에 상태 아이콘(테마 색)
  void openLive();
  void closeLive();
  void step();
  const MapCamera* camera(const QString& id) const;
  QString mapName(const QString& id) const;
  // 판 안 빈 카드 제목의 지도 이름 — 부모가 평면도 없는 묶음(건물)이면 "본관동 2층" 처럼 부모 이름을 앞에
  QString mapTitle(const QString& id) const;
  // 상태 글(기호 없이): brief = 이름표 · 목록용 짧은 이벤트 이름("모션 14:32:07"), 아니면 라이브 이름("모션 감지 …")
  QString noteOf(const QString& camera, bool brief) const;
  std::optional<Cone> coneOf(const QString& camera) const;
  QList<MapCamera> visibleCameras() const;
  bool switching() const;
  qint64 now() const;

  Deps deps_;
  // 서버에서 받은 것
  QList<Region> region_list_;
  RegionIndex index_;
  QList<MapCamera> cameras_;
  QMap<QString, Plan> plans_;
  StatusBook book_;
  bool loaded_ = false, maps_ok_ = false;
  bool load_failed_ = false;  // 마지막 불러오기가 실패 — 오류 · 권한 없음 · 서버 준비 중 카드를 덮지 않는다
  int generation_ = 0, waiting_ = 0, tries_ = 0;
  net::ApiResult load_regions_, load_cameras_, load_maps_;
  // 평면도 이미지(지도 id → 이미지). 실패한 지도는 image_failed_ 에.
  QMap<QString, QImage> images_;
  QString image_loading_, image_failed_, fail_reason_image_;
  int image_tries_ = 0;
  // 보는 상태
  QString map_, pending_map_, pending_camera_;
  QString preview_camera_;
  bool cones_ = true, blink_ = true;
  // 편집 · 저장
  bool editing_ = false, busy_ = false;
  Draft draft_;
  QImage draft_image_;
  QString edit_camera_;  // 방향 칸이 가리키는 카메라
  QList<Op> pending_;
  QString fail_reason_;
  bool plan_skipped_ = false;   // 평면도만 바꾼 저장에서 평면도가 빠짐 — 저장된 것이 없다
  bool image_pending_ = false;  // 평면도 경로가 서버에 없다(404 · 405 · 501) — 올리기를 서버 준비 중으로
  bool gone_ = false;           // 목록 뒤 PUT /maps/{id} 404 — 지역이 없어짐: 다시 시도 없이 버리기만
  QPushButton* retry_btn_ = nullptr;
  QDateTime fail_at_, saved_at_;
  bool filling_ = false;

  QLabel* path_ = nullptr;
  QPushButton* up_ = nullptr;
  QWidget* floors_ = nullptr;
  QHBoxLayout* floors_box_ = nullptr;
  QLabel* plan_chip_ = nullptr;
  QPushButton* cones_btn_ = nullptr;
  QPushButton* blink_btn_ = nullptr;
  QPushButton* edit_btn_ = nullptr;
  QPushButton* detach_ = nullptr;
  QLabel* status_ = nullptr;
  QFrame* fail_band_ = nullptr;
  QLabel* fail_text_ = nullptr;
  ui::kit::ScreenState* state_ = nullptr;
  EmapCanvas* canvas_ = nullptr;
  MapStateView* map_state_ = nullptr;
  QWidget* legend_ = nullptr;
  QWidget* zoom_box_ = nullptr;
  QPushButton* zoom_in_ = nullptr;
  QPushButton* zoom_out_ = nullptr;
  QPushButton* zoom_fit_ = nullptr;
  QFrame* preview_ = nullptr;
  QLabel* preview_name_ = nullptr;
  QLabel* preview_clock_ = nullptr;
  QTimer* clock_tick_ = nullptr;
  QLabel* preview_status_ = nullptr;
  QLabel* preview_status_icon_ = nullptr;
  QWidget* preview_placeholder_ = nullptr;
  QLabel* preview_placeholder_icon_ = nullptr;
  QLabel* preview_placeholder_text_ = nullptr;
  video::VideoWidget* preview_video_ = nullptr;
  QPushButton* preview_live_ = nullptr;
  QPushButton* preview_playback_ = nullptr;
  QPointer<gridview::LiveHandle> live_;
  QLabel* list_title_ = nullptr;
  QLabel* list_count_ = nullptr;
  QWidget* cam_head_ = nullptr;
  QWidget* sub_box_ = nullptr;
  QLabel* sub_count_ = nullptr;
  QListWidget* sub_list_ = nullptr;
  QListWidget* cam_list_ = nullptr;
  QWidget* edit_panel_ = nullptr;
  QPushButton* image_btn_ = nullptr;
  QPushButton* draw_btn_ = nullptr;
  QComboBox* region_box_ = nullptr;
  QLabel* image_error_ = nullptr;
  QLabel* edit_target_ = nullptr;
  QSpinBox* dir_ = nullptr;
  QSpinBox* fov_ = nullptr;
  QSpinBox* range_ = nullptr;
  QPushButton* cancel_ = nullptr;
  QPushButton* save_ = nullptr;
  QTimer* tick_ = nullptr;
};

}  // namespace nvr::client::screens::emap
