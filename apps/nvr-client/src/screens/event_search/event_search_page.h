#pragma once
// 이벤트 검색(S6) — 위 저장한 필터 줄, 왼쪽 필터(기간 · 매일 시각대 · 요일 · 카메라 · 유형 · 심각도 · 확인 상태),
// 가운데 시각대별 분포 · 결과 머리 · 결과 표(무한 스크롤), 오른쪽 선택한 이벤트 상세 · 조치.
// 서버: 검색 = GET /api/v1/events(cursor), 확인 = POST /api/v1/events/{id}/ack,
// 알람 연결 이벤트의 확인 = POST /api/v1/alarms/{id}/resolve(조치 메모 필수).
// 서버에 없는 것(스냅샷 · facets · 저장한 필터 · CSV)은 '서버 준비 중' 으로 보인다.
// objectName 은 와이어프레임 요소 ID(S6-01 …) — E2E 드라이버가 이것으로 찾는다.
//   결과 머리 S6-08 의 property("searchPhase") = idle|searching|done|error.
#include <functional>

#include <QElapsedTimer>
#include <QList>
#include <QMap>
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
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QStandardItemModel;
class QTimeEdit;
class QToolButton;

namespace nvr::client::net {
class RestClient;
}
namespace nvr::client::ui::kit {
class DataTable;
class ScreenState;
}  // namespace nvr::client::ui::kit

namespace nvr::client::screens::event_search {

class EventSearchPage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    QTimeZone zone = QTimeZone::systemTimeZone();
    std::function<qint64()> now;  // 비면 시스템 시각(시험이 고정한다)
  };

  explicit EventSearchPage(Deps deps, QWidget* parent = nullptr);

  // 카메라 목록을 서버(GET /api/v1/cameras)로 다시 채운다(고른 것은 유지)
  void refreshCameras();
  // events.search — 조건을 그대로 채우고 검색한다(from/to ≤ 0 이면 오늘, cameras 가 비면 전부)
  void openSearch(const QStringList& cameras, qint64 from_us, qint64 to_us, const QString& type = {});

  void setPeriod(Period period);
  // 지금 필터의 조건
  EventQuery query() const;
  void search();
  void cancelSearch();
  void loadMore();
  void resetFilter();

  // 표에서 고른 이벤트들(표 순서)
  QList<EventItem> selectedEvents() const;
  const QList<EventItem>& events() const { return events_; }
  QString nextCursor() const { return cursor_; }
  ui::kit::DataTable* table() const { return table_; }
  ui::kit::ScreenState* resultState() const { return result_state_; }

  // 고른 이벤트 조치
  void playSelected();
  void acknowledgeCurrent();
  void downloadSelected();
  void exportSelected();

 signals:
  void notice(QString text);
  // 다른 화면 의도(playback.open · export.open · download.open · bookmark.add)
  void intentRequested(QString id, QVariantMap args);
  // 카메라 목록을 새로 받았다(id → 이름)
  void cameraNamesChanged(QMap<QString, QString> names);

 private:
  QWidget* buildSavedBar();
  QWidget* buildFilterPanel();
  QWidget* buildCenter();
  QWidget* buildDetail();
  void markDirty();
  void setPhase(const QString& phase);
  void fetch(bool more);
  void appendRows(const QList<EventItem>& items);
  void refreshHeader();
  void refreshDetail();
  void refreshTodRow();
  void ack(const EventItem& ev, const QString& memo);
  void markAcked(const QString& id);
  void periodToEdits(Period period);
  const EventItem* currentEvent() const;
  qint64 now() const;
  QString cameraName(const QString& id) const;

  Deps deps_;
  Period period_ = Period::Today;
  QList<EventItem> events_;
  QString cursor_;
  QMap<QString, QString> names_;
  QStringList pending_cameras_;  // 카메라 목록이 오기 전에 events.search 로 받은 카메라
  QString pending_type_;         // 거름 칸에 없는 유형(events.search 의 type)
  quint64 gen_ = 0;  // 늦게 온 · 취소한 응답을 버린다
  bool loading_ = false;
  QElapsedTimer took_;
  qint64 took_ms_ = 0;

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
  QComboBox* severity_ = nullptr;
  QComboBox* acked_ = nullptr;
  QPushButton* search_btn_ = nullptr;

  QWidget* result_head_ = nullptr;
  QLabel* count_ = nullptr;
  QLabel* meta_ = nullptr;
  QPushButton* cancel_btn_ = nullptr;
  QPushButton* download_btn_ = nullptr;
  QPushButton* export_btn_ = nullptr;
  ui::kit::ScreenState* result_state_ = nullptr;
  ui::kit::DataTable* table_ = nullptr;
  QStandardItemModel* model_ = nullptr;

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
  QPushButton* bookmark_btn_ = nullptr;
};

}  // namespace nvr::client::screens::event_search
