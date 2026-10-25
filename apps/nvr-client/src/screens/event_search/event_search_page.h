#pragma once
// 이벤트 검색(S6) — 위 저장한 필터 줄(맨 앞에 [이벤트 검색 | 북마크 · 증거 보존] 세그먼트), 왼쪽 필터(기간 · 매일 시각대 ·
// 요일 · 카메라 · 유형별 건수 · 확인 상태), 가운데 시각대별 분포(막대 = 그 시각만) · 결과 머리(건수 · 권한 밖 제외 ·
// 썸네일/목록 · CSV) · 결과(카드 또는 표, 무한 스크롤), 오른쪽 선택한 이벤트 상세 · 조치(재생 · 확인 · 내보내기 · 북마크).
// 서버: 검색 = GET /api/v1/events(cursor · dow · facets=hour,type), 스냅샷 = GET /api/v1/events/{id}/snapshot(JPEG),
// 확인 = POST /api/v1/events/{id}/ack, 알람 연결 이벤트의 확인 = POST /api/v1/alarms/{id}/resolve(조치 메모 필수).
// 서버가 주지 않는 것(facets · 스냅샷 · 저장한 필터 · CSV)은 그 구역만 '서버 준비 중'(판정은 실제 응답).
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

class QAbstractButton;
class QButtonGroup;
class QCheckBox;
class QComboBox;
class QDateTimeEdit;
class QLabel;
class QListView;
class QListWidget;
class QNetworkAccessManager;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QStandardItemModel;
class QTimeEdit;
class QToolButton;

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
class SnapshotView;

class EventSearchPage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    net::SessionManager* session = nullptr;  // 있으면 서버 전환이 끝났을 때(sessionRestored) 실패한 검색을 다시 보낸다
    QTimeZone zone = QTimeZone::systemTimeZone();
    std::function<qint64()> now;  // 비면 시스템 시각(시험이 고정한다)
  };
  enum class View { Thumb, List };

  explicit EventSearchPage(Deps deps, QWidget* parent = nullptr);

  // 카메라 목록을 서버(GET /api/v1/cameras)로 다시 채운다(고른 것은 유지)
  void refreshCameras();
  // events.search — 조건을 그대로 채우고 검색한다(from/to ≤ 0 이면 오늘, cameras 가 비면 전부)
  void openSearch(const QStringList& cameras, qint64 from_us, qint64 to_us, const QString& type = {});

  void setPeriod(Period period);
  // 지금 필터의 조건(분포 막대로 고른 시각이 있으면 그 한 시간이 시각대가 된다)
  EventQuery query() const;
  void search();
  void cancelSearch();
  void loadMore();
  // 필터를 처음 값으로(오늘 · 전체 카메라 · 전체 유형 · 시각대 끔)
  void resetFilter();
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

 signals:
  void notice(QString text);
  // 다른 화면 의도(playback.open · export.open · download.open · bookmark.add)
  void intentRequested(QString id, QVariantMap args);
  // 카메라 목록을 새로 받았다(id → 이름)
  void cameraNamesChanged(QMap<QString, QString> names);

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
  void hideMemo();
  void ack(const EventItem& ev, const QString& memo);
  void markAcked(const QString& id);
  void periodToEdits(Period period);
  void layoutCards();
  void requestSnapshot(const QString& id);
  void loadSnapshots();
  void refreshSnapshot();
  const EventItem* currentEvent() const;
  int currentRow() const;
  qint64 now() const;
  QString cameraName(const QString& id) const;
  QString periodName() const;

  Deps deps_;
  Period period_ = Period::Today;
  QList<EventItem> events_;
  QString cursor_;
  EventFacets facets_;
  int hour_ = -1;
  QMap<QString, QString> names_;
  QStringList pending_cameras_;  // 카메라 목록이 오기 전에 events.search 로 받은 카메라
  QString pending_type_;         // 거름 칸에 없는 유형(events.search 의 type)
  quint64 gen_ = 0;  // 늦게 온 · 취소한 응답을 버린다
  bool loading_ = false;
  bool retry_on_restore_ = false;  // 서버 전환 중 실패 — 전환되면 다시 찾는다
  QElapsedTimer took_;
  qint64 took_ms_ = 0;
  QString shown_event_;  // 상세에 보이는 이벤트(바뀌면 메모 창을 닫는다)

  // 스냅샷 — "unknown" → (첫 응답) "available" | "server_pending" | "no_permission"
  QNetworkAccessManager* nam_ = nullptr;
  QString snapshot_state_ = QStringLiteral("unknown");
  QHash<QString, QPixmap> snapshots_;
  QSet<QString> snapshot_asked_;
  QSet<QString> snapshot_missing_;  // 물었는데 그 이벤트의 스냅샷이 없었다

  ui::kit::Toolbar* top_bar_ = nullptr;
  QButtonGroup* period_group_ = nullptr;
  QDateTimeEdit* from_edit_ = nullptr;
  QDateTimeEdit* to_edit_ = nullptr;
  QToolButton* tod_btn_ = nullptr;
  QWidget* tod_row_ = nullptr;
  QTimeEdit* tod_from_ = nullptr;
  QTimeEdit* tod_to_ = nullptr;
  QLabel* tod_next_day_ = nullptr;
  QList<QToolButton*> dow_btns_;
  QListWidget* camera_list_ = nullptr;
  QLabel* camera_count_ = nullptr;
  QMap<QString, QCheckBox*> type_boxes_;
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
  QPushButton* cancel_btn_ = nullptr;
  QPushButton* download_btn_ = nullptr;
  QPushButton* export_btn_ = nullptr;
  QButtonGroup* view_group_ = nullptr;
  ui::kit::ScreenState* result_state_ = nullptr;
  QPushButton* empty_reset_ = nullptr;
  QStackedWidget* views_ = nullptr;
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
