#pragma once
// 이벤트 검색(S6) — 위 저장한 필터 줄(맨 앞에 [이벤트 검색 | 북마크 · 증거 보존] 세그먼트 · 칩 · ?), 왼쪽 필터(기간 · 매일
// 시각대 · 요일 · 카메라 지역 트리 · 유형별 건수 · 확인 상태), 가운데 시각대별 분포(막대 = 그 시각만) · 결과 머리(건수 · 권한 밖
// 제외 · 썸네일/목록 · CSV) · 결과(카드 또는 표, 무한 스크롤 · 검색 중 = 진행 카드 + 자리표시 카드 8장), 오른쪽 선택한 이벤트
// 상세 · 조치(재생 · 확인 · 내보내기 · 북마크).
// 처음 조건(와이어프레임 처음 상태 · [필터 초기화]): 최근 7일 · 매일 22:00~06:00 · 월~금 · 유형 침입 · 라인 · 모션.
// 서버: 검색 = GET /api/v1/events(cursor · dow · facets=hour,type), 스냅샷 = GET /api/v1/events/{id}/snapshot(JPEG),
// 확인 = POST /api/v1/events/{id}/ack, 알람 연결 이벤트의 확인 = POST /api/v1/alarms/{id}/resolve(조치 메모 필수),
// 카메라 = GET /api/v1/cameras · 지역 = GET /api/v1/regions, 저장한 필터 = GET /api/v1/me/layout 의 saved_filters,
// CSV = GET /api/v1/events(JSON · limit 1000 · cursor)를 끝까지 받아 클라이언트가 CSV 로 쓴다(서버에 format=csv 는 없다).
// 서버가 주지 않는 것(facets · 스냅샷 · 저장한 필터 · CSV · 지역)은 그 구역만 '서버 준비 중' 또는 평면 목록(판정은 실제 응답).
// objectName 은 와이어프레임 요소 ID(S6-01 …) — E2E 드라이버가 이것으로 찾는다.
//   결과 머리 S6-08 의 property("searchPhase") = idle|searching|done|error, 결과 S6-09 의 property("view") = thumb|list.
#include <functional>

#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QMap>
#include <QPixmap>
#include <QSet>
#include <QStringList>
#include <QTimeZone>
#include <QVariantMap>
#include <QWidget>

#include "screens/event_search/event_search_logic.h"

namespace nvr::client::layout {
class LayoutModel;
}

class QAbstractButton;
class QButtonGroup;
class QCheckBox;
class QComboBox;
class QDateTimeEdit;
class QLabel;
class QListView;
class QNetworkAccessManager;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QStandardItemModel;
class QTimeEdit;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;
class QHBoxLayout;

namespace nvr::client::net {
class RestClient;
class SessionManager;
}  // namespace nvr::client::net
namespace nvr::client::ui::kit {
class DataTable;
class ScreenState;
class Toolbar;
}  // namespace nvr::client::ui::kit

namespace nvr::client::screens::event_search {

class EventCardDelegate;
class HourBars;
class SkeletonGrid;
class SnapshotView;

class EventSearchPage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    net::SessionManager* session = nullptr;  // 있으면 서버 전환이 끝났을 때(sessionRestored) 실패한 검색을 다시 보낸다
    QTimeZone zone = QTimeZone::systemTimeZone();
    std::function<qint64()> now;  // 비면 시스템 시각(시험이 고정한다)
    std::function<QString()> csv_path;  // CSV 저장 경로(비면 저장 대화 상자 — 시험이 고정한다)
    QStringList me;  // 지금 사용자 id · 이름(알람 "처리 중(나)") — 비면 session 의 로그인 정보
    // 계정 레이아웃(공용 모델) — 있으면 저장한 필터를 이 모델에서 읽고 [필터 저장] 도 이 모델로(LayoutSync 가 If-Match 로 올린다)
    layout::LayoutModel* model = nullptr;
    std::function<QString()> ask_name;  // 저장할 이름(비면 입력 대화 상자 — 시험이 고정한다). 빈 값이면 취소.
  };
  enum class View { Thumb, List };
  // 결과 영역의 진행 카드 아래 자리표시 카드 수(와이어프레임)
  static constexpr int kSkeletons = 8;

  explicit EventSearchPage(Deps deps, QWidget* parent = nullptr);

  // 카메라 · 지역 · 저장한 필터를 서버로 다시 채운다(고른 것은 유지)
  void refreshCameras();
  // events.search — 조건을 그대로 채우고 검색한다(from/to ≤ 0 이면 오늘, cameras 가 비면 전부). 시각대 · 요일은 끈다.
  void openSearch(const QStringList& cameras, qint64 from_us, qint64 to_us, const QString& type = {});

  void setPeriod(Period period);
  // 지금 필터의 조건(분포 막대로 고른 시각이 있으면 그 한 시간이 시각대가 된다)
  EventQuery query() const;
  // 와이어프레임 search() — 분포 막대로 고른 시각을 풀고(hour -1) 조치 메모 창을 닫은 뒤 지금 조건으로 찾는다
  void search();
  void cancelSearch();
  void loadMore();
  // 로그아웃 — 앞 사용자의 결과 · 선택 · 상세 · 스냅샷 · 저장한 필터 · 카메라 캐시를 비우고 처음 상태로
  void signedOut();
  // 필터를 처음 값으로(와이어프레임 resetFilter — saved: 첫 저장한 필터 · 최근 7일 · 시각대 켬). 처음 조건(최근 7일 ·
  // 시각대 켬 · 월~금 · 전체 카메라 · 기본 유형) 위에 첫 저장한 필터가 있으면 그것을 채우고 칩을 고른다.
  void resetFilter();
  // 저장한 필터 칩(sv.pick) — 그 조건으로 채우고 바로 찾는다
  void pickSaved(const QString& id);
  QString pickedSaved() const { return saved_id_; }
  const QList<SavedFilter>& savedFilters() const { return saved_; }
  // 분포 막대 — 같은 시각을 다시 고르면 풀린다(-1 = 풀기). 바로 다시 찾는다.
  void pickHour(int hour);
  int pickedHour() const { return hour_; }
  void setView(View view);
  View view() const;

  // 표에서 고른 이벤트들(표 순서)
  QList<EventItem> selectedEvents() const;
  const QList<EventItem>& events() const { return events_; }
  const EventFacets& facets() const { return facets_; }
  QString nextCursor() const { return cursor_; }
  ui::kit::DataTable* table() const { return table_; }
  QListView* cards() const { return cards_; }
  QTreeWidget* cameraTree() const { return camera_tree_; }
  ui::kit::ScreenState* resultState() const { return result_state_; }
  HourBars* hourBars() const { return bars_; }
  // 스냅샷을 받았는가(시험 · 대조용)
  bool hasSnapshot(const QString& event_id) const { return snapshots_.contains(event_id); }
  // 위 줄(저장한 필터) — 작업 공간이 맨 앞에 탭 세그먼트를 단다
  ui::kit::Toolbar* topBar() const { return top_bar_; }

  // 고른 이벤트 조치
  void playSelected();
  void acknowledgeCurrent();
  void downloadSelected();
  void exportSelected();
  void bookmarkCurrent();
  void openAlarm();
  // CSV(S6-08) — 지금 조건 전체를 내려받아 파일로
  void exportCsv();

 signals:
  void notice(QString text);
  // 다른 화면 의도(playback.open · export.open · download.open · bookmark.add · alarm.open)
  void intentRequested(QString id, QVariantMap args);
  // 카메라 목록을 새로 받았다(id → 이름)
  void cameraNamesChanged(QMap<QString, QString> names);
  // 카메라 권한 비트(effective_perms)를 새로 받았다 — 북마크 화면의 잠금 · 기한 연장 · 재생 · 내보내기 판정
  void cameraPermsChanged(QMap<QString, quint32> perms);

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  QWidget* buildSavedBar();
  QWidget* buildFilterPanel();
  QWidget* buildCenter();
  QWidget* buildDetail();
  void markDirty();
  void setPhase(const QString& phase);
  void fetch(bool more);
  void appendRows(const QList<EventItem>& items);
  void applyFacets();
  void refreshHeader();
  void refreshDetail();
  void refreshTodRow();
  void refreshBars();
  void showEmptyResult();
  void showResults();
  void hideMemo();
  void ack(const EventItem& ev, const QString& memo);
  void markAcked(const QString& id);
  void periodToEdits(Period period);
  void layoutCards();
  void requestSnapshot(const QString& id);
  void loadSnapshots();
  void refreshSnapshot();
  // CSV 한 묶음(limit 1000) — next_cursor 가 비거나 최대 건수가 될 때까지 이어 받고, 끝나면 rows 를 path 에 쓴다
  void exportCsvPage(const EventQuery& q, const QString& path, const QString& cursor, QList<EventItem> rows);
  void loadSavedFilters();
  void showSavedFilters(const std::optional<QList<SavedFilter>>& list);
  // [필터 저장] — 지금 조건을 이름으로 저장(공용 모델 → LayoutSync)
  void saveFilter();
  void rebuildSavedChips();
  void rebuildCameraTree(const QStringList& checked);
  void refreshTreeMarks();
  void expandCameraTree();
  void fitCameraTree();
  // 카메라 권한 비트(GET /cameras 의 effective_perms) — 서버가 주지 않은 카메라는 막지 않는다
  bool cameraAllows(const QString& camera, quint32 bit) const;
  bool selectionAllows(quint32 bit) const;
  // 권한 비트가 없으면 비활성 + "권한: … 필요"(숨기지 않는다), 있으면 활성 + 평소 툴팁
  void gate(QWidget* w, bool allowed, const QString& perm_label, const QString& tip);
  // [검색] · Enter · 넓히기 · 초기화(와이어프레임 search: hour -1 · memo 닫기) 와 달리 같은 조건으로 다시 보낸다
  void retrySearch();
  void applySaved(const SavedFilter& f);
  void setCheckedCameras(const QStringList& ids);
  void setCheckedTypes(const QStringList& server_types);
  void showResultMenu(const QPoint& global);
  void applyDefaults();
  void restoreView();
  QString cameraShort(const QString& id) const;
  const EventItem* currentEvent() const;
  int currentRow() const;
  qint64 now() const;
  QString cameraName(const QString& id) const;
  QString cameraWithRegion(const QString& id) const;
  QString periodName() const;
  QStringList me() const;
  int cameraTotal() const;

  Deps deps_;
  Period period_ = Period::Last7Days;
  View view_ = View::Thumb;
  QList<EventItem> events_;
  QString cursor_;
  EventFacets facets_;
  int hour_ = -1;
  QMap<QString, QString> names_;
  QMap<QString, QString> camera_region_;  // 카메라 id → 지역 id
  QMap<QString, quint32> camera_perms_;   // 카메라 id → effective_perms(서버가 준 것만)
  bool ack_forbidden_ = false;            // 확인이 403 이었다(이 세션 동안 [확인] 비활성)
  QMap<QString, QString> region_paths_;   // 지역 id → "주차장 › 지상 A구역"
  nlohmann::json regions_json_;           // 지난번 GET /regions(트리 다시 그리기)
  nlohmann::json cameras_json_;
  QStringList pending_cameras_;  // 카메라 목록이 오기 전에 events.search 로 받은 카메라
  QString pending_type_;         // 거름 칸에 없는 유형(events.search 의 type)
  quint64 gen_ = 0;  // 늦게 온 · 취소한 응답을 버린다
  bool loading_ = false;
  bool retry_on_restore_ = false;  // 서버 전환 중 실패 — 전환되면 다시 찾는다
  bool applying_ = false;          // 저장한 필터 · 초기화를 채우는 중(칩 선택을 풀지 않는다)
  QElapsedTimer took_;
  qint64 took_ms_ = 0;
  QString shown_event_;  // 상세에 보이는 이벤트(바뀌면 메모 창을 닫는다)
  QList<SavedFilter> saved_;
  QString saved_id_;
  bool csv_pending_ = false;  // CSV 를 서버가 주지 않았다

  // 스냅샷 — "unknown" → (첫 응답) "available" | "server_pending" | "no_permission"
  QNetworkAccessManager* nam_ = nullptr;
  QString snapshot_state_ = QStringLiteral("unknown");
  QHash<QString, QPixmap> snapshots_;
  QSet<QString> snapshot_asked_;
  QSet<QString> snapshot_missing_;  // 물었는데 그 이벤트의 스냅샷이 없었다

  ui::kit::Toolbar* top_bar_ = nullptr;
  QWidget* saved_chips_ = nullptr;
  QHBoxLayout* saved_box_ = nullptr;
  QButtonGroup* saved_group_ = nullptr;
  QLabel* saved_state_ = nullptr;
  QPushButton* save_btn_ = nullptr;
  QWidget* filter_inner_ = nullptr;
  QButtonGroup* period_group_ = nullptr;
  QDateTimeEdit* from_edit_ = nullptr;
  QDateTimeEdit* to_edit_ = nullptr;
  QToolButton* tod_btn_ = nullptr;
  QWidget* tod_row_ = nullptr;
  QTimeEdit* tod_from_ = nullptr;
  QTimeEdit* tod_to_ = nullptr;
  QLabel* tod_next_day_ = nullptr;
  QList<QToolButton*> dow_btns_;
  QTreeWidget* camera_tree_ = nullptr;
  QLabel* camera_count_ = nullptr;
  QMap<QString, QCheckBox*> type_boxes_;  // 줄 id(typeRows) → 체크
  QMap<QString, QLabel*> type_names_;
  QMap<QString, QLabel*> type_counts_;
  QComboBox* acked_ = nullptr;
  QPushButton* search_btn_ = nullptr;

  ui::kit::ScreenState* dist_state_ = nullptr;
  HourBars* bars_ = nullptr;
  QLabel* dist_period_ = nullptr;

  QWidget* result_head_ = nullptr;
  QLabel* count_ = nullptr;
  QLabel* meta_ = nullptr;
  QToolButton* hour_chip_ = nullptr;
  QLabel* excluded_ = nullptr;
  QPushButton* csv_btn_ = nullptr;
  QButtonGroup* view_group_ = nullptr;
  ui::kit::ScreenState* result_state_ = nullptr;
  QPushButton* empty_reset_ = nullptr;
  QStackedWidget* views_ = nullptr;
  QWidget* progress_ = nullptr;       // 검색 중 — 진행 카드 + 자리표시 카드
  QLabel* progress_meta_ = nullptr;   // "18대 · 최근 7일 합계"
  QPushButton* cancel_btn_ = nullptr; // 진행 카드 안 [취소]
  SkeletonGrid* skeletons_ = nullptr;
  QListView* cards_ = nullptr;
  EventCardDelegate* card_delegate_ = nullptr;
  ui::kit::DataTable* table_ = nullptr;
  QStandardItemModel* model_ = nullptr;

  ui::kit::ScreenState* snap_state_ = nullptr;
  SnapshotView* snap_view_ = nullptr;
  QLabel* d_type_ = nullptr;
  QLabel* d_range_ = nullptr;
  QLabel* d_camera_ = nullptr;
  QLabel* d_source_ = nullptr;
  QLabel* d_ack_ = nullptr;
  QLabel* d_alarm_ = nullptr;
  QWidget* detail_body_ = nullptr;
  QLabel* detail_empty_ = nullptr;
  QWidget* memo_box_ = nullptr;
  QPlainTextEdit* memo_ = nullptr;
  QPushButton* memo_ok_ = nullptr;
  QPushButton* play_btn_ = nullptr;
  QPushButton* ack_btn_ = nullptr;
  QPushButton* detail_export_ = nullptr;
  QToolButton* bookmark_btn_ = nullptr;
};

}  // namespace nvr::client::screens::event_search
