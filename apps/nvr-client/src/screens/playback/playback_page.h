#pragma once
// 재생 작업 공간(S4) — 와이어프레임 Playback.dc.html 의 배치 그대로:
//   위 도구줄: 분할(S4-01) · 날짜 달력(S4-02) · 지금 시각/직접 입력(S4-03) · 재생 모드 배지(S4-04)
//              │ 동기 · 디지털 줌 · 스냅샷 · 북마크 · 내보내기(S4-05)
//   왼쪽: 카메라 트리(S4-06 — 지역/그룹/전체 · 재생 중 파란 점 · 권한 제한 회색 · 끌어 놓기)
//   가운데: 재생 타일 그리드(S4-07) · 전송 단추 · 배속 · ?(S4-08 · S4-09) · 축척(S4-10)
//           · 타임라인(S4-11 · S4-12, 공용) · 범례 · ? · 세그먼트 정보 · [길이 설정](S4-13)
//   오른쪽: 이벤트 스냅샷 패널(S4-14 — 필터 칩 · 범위만 · 카드, N 으로 접기/펴기 → 38px 레일)
// 서버: 영상 = Media OPEN_PLAYBACK · CONTROL(PlaybackEngine), 레인 · 깃발 = GET /recordings/timeline,
// 달력 = GET /recordings/calendar, 북마크 = GET · POST /bookmarks, 스냅샷 = POST /snapshots/save(서버에 없으면 '서버 준비 중').
// 권한(카메라별 effective_perms): PLAYBACK 없는 카메라 = 트리에서 회색 · 끌 수 없음, EXPORT 없으면 스냅샷 · 내보내기,
// BOOKMARK 없으면 북마크가 비활성 + 툴팁 "권한: … 필요". 레이아웃 바꾸기(채운 칸에 다른 카메라 놓기)는 10초 되돌리기 토스트.
// objectName 은 와이어프레임 요소 ID(S4-01 …) — E2E 드라이버가 이것으로 찾는다.
#include <functional>
#include <set>
#include <vector>

#include <QDate>
#include <QList>
#include <QMap>
#include <QPixmap>
#include <QPointer>
#include <QStringList>
#include <QTimeZone>
#include <QVariantMap>
#include <QWidget>
#include <nlohmann/json.hpp>

#include "screens/camera_tree/tree_model.h"
#include "screens/playback/playback_engine.h"
#include "screens/playback/playback_lanes.h"
#include "screens/playback/playback_logic.h"
#include "timeline/timeline_model.h"
#include "ui/kit/feature_probe.h"

class QAbstractButton;
class QButtonGroup;
class QGraphicsOpacityEffect;
class QGridLayout;
class QImage;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QNetworkAccessManager;
class QPushButton;
class QShortcut;
class QToolButton;

namespace nvr::client::net {
class RestClient;
}
namespace nvr::client::ui::kit {
class Toast;
}

namespace nvr::client::screens::playback {

class CalendarPopup;
class PlaybackTile;
class PlaybackTimeline;

class PlaybackPage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    PlaybackEngine::EndpointFn endpoint;
    PlaybackEngine::PlanFn plan;  // 노드를 넘는 재생 계획(비면 주 연결 하나)
    QTimeZone zone = QTimeZone::systemTimeZone();
    std::function<qint64()> now;  // 비면 시스템 시각(시험이 고정한다)
    QString snapshot_dir;         // 스냅샷 저장 폴더(비면 그림 폴더/NVR)
    QWidget* overlay = nullptr;   // 되돌리기 토스트를 올릴 위젯(비면 이 화면)
  };

  explicit PlaybackPage(Deps deps, QWidget* parent = nullptr);

  // playback.open — 카메라를 놓고 그 시각부터 재생한다(at_us ≤ 0 이면 고른 날 지금 위치 · 없으면 0시).
  void openAt(const QStringList& cameras, qint64 at_us);
  // 왼쪽 트리를 서버 카메라 · 지역 · 그룹(GET /api/v1/cameras · /regions · /groups)으로 채운다.
  void refreshCameras();
  void setDay(QDate day);
  QDate day() const { return day_; }
  // 1 · 2 · 3 · 4 → 1 · 2×2 · 3×3 · 4×4
  void setSplit(int n);
  int split() const { return split_; }
  // S4-06 지역 · 그룹 · 전체(서버에 지역 · 그룹이 없으면 그 단추는 비활성 + 서버 준비 중)
  void setTreeMode(camera_tree::Mode mode);
  camera_tree::Mode treeMode() const { return tree_mode_; }

  // 동작(단축키 · 메뉴 · 단추가 같은 것을 부른다)
  void togglePlay();
  void playForward();  // L — 정방향, 반복하면 빨라짐
  void playReverse();  // J — 역방향, 반복하면 빨라짐
  void stop();         // K
  void stepFrame(int dir);
  void speedUp();
  void speedDown();
  void setSpeed(double speed);
  void gotoEvent(bool next);
  void gotoDayEdge(bool end);
  // Ctrl+G · S4-03 — 직접 입력 칸 열기 · 닫기(캔버스 toggleGoto)
  void showGoto();
  bool gotoText(const QString& text);
  void zoomTimeline(bool in);
  // Ctrl+D · S4-02 — 달력 열기 · 닫기(캔버스 toggleCal)
  void showCalendar();
  // N · » · « — 패널 ↔ 레일(캔버스 togglePanel)
  void toggleEventPanel();
  bool eventPanelOpen() const;
  void setEventFilter(EventFilter filter);
  EventFilter eventFilter() const { return event_filter_; }
  // bookmark.add — 서버에 북마크를 더한다(없으면 '서버 준비 중' 을 알린다)
  void addBookmark(const QString& camera, qint64 at_us, qint64 end_us = 0);
  // B — 고른 타일 카메라의 지금 위치
  void bookmarkHere();
  // S — 고른 타일의 지금 화면을 서버 허가(POST /snapshots/save) 뒤 워터마크를 넣어 저장
  void takeSnapshot();
  // Z — 고른 타일 디지털 줌 1 → 2 → 4 → 1
  void cycleZoom();
  // X — 고른 구간(없으면 보이는 타임라인 구간)을 내보내기로
  void exportSelection();
  // Ctrl+Z — 10초 안의 레이아웃 바꾸기(채운 칸 바꾸기)를 되돌린다(토스트 [되돌리기] 와 같다). 되돌릴 것이 없으면 false.
  bool undoLayout();
  // 서버 전환 중(SessionManager Reconnecting) — 타일 아이콘 + "서버 전환 중 · 정지 화면", 저장 동작(북마크 · 스냅샷 · 내보내기) 잠금,
  // 타임라인 알림. 끝나면(false) 타임라인 · 북마크를 다시 부르고 재생을 그 위치에서 다시 연다(공통 규칙 '서버 전환').
  void setServerSwitching(bool on);
  bool serverSwitching() const { return switching_; }
  // 로그아웃 — 앞 사용자의 카메라 · 타임라인 · 이벤트 · 북마크 · 목록 · 되돌리기를 모두 비우고 처음 화면으로(직무 분리)
  void signedOut();
  // S4-14 카드 썸네일(GET /events/{id}/snapshot JPEG)을 받았나
  bool hasThumb(const QString& event_id) const { return thumbs_.contains(event_id); }
  // 고른 날 타임라인 · 이벤트를 다시 부른다(S4-11 [다시 시도] 와 같다 — 서버 전환 중이면 부르지 않는다)
  void loadDay();
  // 타임라인 오류 뒤 직전 값(레인 · 깃발 · 카드)을 흐리게 보이는 중인가
  bool stale() const;
  // 저장 실패(북마크 · 스냅샷) — 변경(보낼 값)은 남기고 [다시 시도] · [버리기](공통 규칙 '저장 실패')
  bool saveFailed() const { return static_cast<bool>(save_retry_); }
  void retrySave();
  void discardSave();

  PlaybackEngine* engine() const { return engine_; }
  PlaybackTimeline* timeline() const { return timeline_; }
  CalendarPopup* calendar() const { return calendar_; }
  PlaybackTile* tile(int index) const;
  QList<timeline::Flag> flags() const { return flags_; }
  // S4-03 에 보이는 시각("14:32:07.240", 없으면 "--:--:--.---")
  QString timeText() const { return time_text_; }
  // 북마크 · 스냅샷 엔드포인트 판정(시험 · 상태 표시)
  ui::kit::Probe bookmarkProbe() const { return bookmark_probe_; }
  ui::kit::Probe snapshotProbe() const { return snapshot_probe_; }
  QString lastSnapshotPath() const { return last_snapshot_; }

 signals:
  // 상태 표시줄 알림
  void notice(QString text);
  // 다른 화면 의도(export.open · download.open · settings.open …)
  void intentRequested(QString id, QVariantMap args);

 private:
  QWidget* buildToolbar();
  QWidget* buildCameraPanel();
  QWidget* buildTransport();
  QWidget* buildLegend();
  QWidget* buildEventPanel();
  void layoutTiles();
  void refreshTile(int index);
  void refreshTiles();
  void refreshTransport();
  void refreshTime();
  void refreshDateLabel();
  void refreshIcons();
  void refreshPermissions();
  void refreshSegmentInfo();
  void rebuildTree();
  void setCameras(const QStringList& cameras);
  void dropOnTile(int index, const QStringList& cameras);
  void selectTile(int index);
  void toggleMaximize(int index);
  void loadCalendar();
  void loadBookmarks();
  void showNoRecording(bool show);
  void setTimelineNote(const QString& state, const QString& text, bool retry = false);
  void refreshEventPanel();
  void seekTo(qint64 at_us);
  void markCommandPending(const QString& op);
  void showRangeMenu(qint64 s, qint64 e);
  void syncScaleButtons();
  void loadThumb(const QString& event_id);
  void setStale(bool stale);
  void saveSnapshot(const QString& camera, qint64 at, const QImage& image);
  void showSaveFailed(QToolButton* source, const QString& what, const QString& reason, std::function<void()> retry);
  void clearSaveFailed();
  void placeCamera(const QString& id);
  qint64 now() const;
  QString cameraName(const QString& id) const;
  // 카메라의 effective_perms 에 bit 가 있나(목록에 없거나 키가 없으면 서버가 판정 — 참)
  bool cameraAllows(const QString& id, uint32_t bit) const;
  QString targetCamera() const;

  Deps deps_;
  PlaybackEngine* engine_;
  QDate day_;
  int split_ = 2;
  int maximized_ = -1;
  QMap<QString, QString> names_;
  QMap<QString, uint32_t> perms_;          // effective_perms 가 온 카메라만
  QMap<QString, nlohmann::json> camera_json_;  // S4-13 세그먼트 정보
  std::vector<camera_tree::Camera> cams_;
  std::vector<camera_tree::Region> regions_;
  std::vector<camera_tree::Group> groups_;
  ui::kit::Probe regions_probe_ = ui::kit::Probe::Error, groups_probe_ = ui::kit::Probe::Error;
  camera_tree::Mode tree_mode_ = camera_tree::Mode::All;
  bool tree_mode_chosen_ = false;  // 사용자가 고른 뒤에는 서버 응답이 모드를 바꾸지 않는다
  std::set<QString> collapsed_;  // 사용자가 접은 폴더
  std::set<QString> expanded_;   // 사용자가 편 폴더(재생 중 카메라가 없어도 펼쳐 둔다)
  QList<timeline::Flag> flags_;
  // 마지막으로 받은 그날 값 — 오류가 나면 흐리게 되살린다
  QDate shown_day_;
  QStringList shown_cams_;
  QList<Lane> shown_lanes_;
  QList<timeline::Flag> shown_flags_;
  QString selected_event_;  // 고른 카드(이벤트 id) — 목록을 다시 그려도 남긴다
  std::function<void()> save_retry_;  // 저장 실패한 동작(같은 값으로 다시 보낸다)
  QString save_what_;
  bool day_loading_ = false;
  bool no_recording_ = false;  // 고른 날 녹화가 하나도 없다(타일 가운데 "이 날 녹화 없음")
  EventFilter event_filter_ = EventFilter::All;
  ui::kit::Probe bookmark_probe_ = ui::kit::Probe::Error;
  ui::kit::Probe snapshot_probe_ = ui::kit::Probe::Error;
  QString last_snapshot_;
  QString time_text_;
  quint64 day_gen_ = 0, cal_gen_ = 0, cam_gen_ = 0;  // 늦게 온 응답을 버린다
  bool switching_ = false;
  QNetworkAccessManager* nam_ = nullptr;           // 썸네일 JPEG(RestClient 는 JSON 만 받는다)
  QMap<QString, QPixmap> thumbs_;                  // 이벤트 id → 썸네일
  std::set<QString> thumb_asked_;
  ui::kit::Probe thumb_probe_ = ui::kit::Probe::Available;
  QPointer<ui::kit::Toast> undo_toast_;            // Ctrl+Z 가 누를 [되돌리기]
  QButtonGroup* scale_group_ = nullptr;

  QList<PlaybackTile*> tiles_;
  QGridLayout* grid_ = nullptr;
  QWidget* grid_host_ = nullptr;
  QPushButton* date_btn_ = nullptr;
  QPushButton* time_btn_ = nullptr;
  QLabel* time_label_ = nullptr;
  QLineEdit* goto_edit_ = nullptr;
  QPushButton* goto_btn_ = nullptr;
  QLabel* mode_badge_ = nullptr;
  QPushButton* sync_btn_ = nullptr;
  QToolButton* zoom_btn_ = nullptr;
  QToolButton* snapshot_btn_ = nullptr;
  QToolButton* bookmark_btn_ = nullptr;
  QPushButton* export_btn_ = nullptr;
  QButtonGroup* split_group_ = nullptr;
  QButtonGroup* speed_group_ = nullptr;
  QButtonGroup* mode_group_ = nullptr;
  QButtonGroup* filter_group_ = nullptr;
  QPushButton* toggle_btn_ = nullptr;
  QMap<QString, QAbstractButton*> transport_;
  CalendarPopup* calendar_ = nullptr;
  PlaybackTimeline* timeline_ = nullptr;
  QWidget* timeline_note_ = nullptr;
  QLabel* timeline_note_text_ = nullptr;
  QPushButton* timeline_retry_ = nullptr;
  QWidget* norec_ = nullptr;
  QLabel* norec_title_ = nullptr;
  QPushButton* norec_prev_ = nullptr;
  QPushButton* norec_next_ = nullptr;
  QLabel* segment_info_ = nullptr;
  QLineEdit* camera_search_ = nullptr;
  QListWidget* camera_list_ = nullptr;
  QWidget* event_panel_ = nullptr;
  QWidget* event_rail_ = nullptr;
  QListWidget* event_list_ = nullptr;
  QLabel* event_count_ = nullptr;
  QLabel* event_empty_ = nullptr;
  QPushButton* event_range_ = nullptr;
  QGraphicsOpacityEffect* stale_effect_ = nullptr;
  QWidget* save_fail_ = nullptr;
  QLabel* save_fail_text_ = nullptr;
  QToolButton* save_fail_source_ = nullptr;
  QToolButton* event_close_ = nullptr;
  QToolButton* event_open_ = nullptr;
};

}  // namespace nvr::client::screens::playback
