#pragma once
// 재생 작업 공간(S4) — 위 도구줄(분할 · 날짜 달력 · 지금 시각/직접 입력 · 재생 모드 배지 · 동기 · 북마크 · 내보내기),
// 왼쪽 카메라 목록, 가운데 재생 타일 그리드 + 전송 단추 · 배속 · 타임라인(레인 · 깃발 · 북마크 · 재생 헤드),
// 오른쪽 이벤트 패널(접기/펴기).
// 서버: 영상 = Media OPEN_PLAYBACK · CONTROL(PlaybackEngine), 레인 · 깃발 = GET /recordings/timeline,
// 달력 = GET /recordings/calendar, 북마크 = GET · POST /bookmarks(서버에 없으면 '서버 준비 중').
// objectName 은 와이어프레임 요소 ID(S4-01 …) — E2E 드라이버가 이것으로 찾는다.
#include <functional>

#include <QDate>
#include <QList>
#include <QMap>
#include <QPointer>
#include <QStringList>
#include <QTimeZone>
#include <QVariantMap>
#include <QWidget>

#include "screens/playback/playback_engine.h"
#include "screens/playback/playback_logic.h"
#include "timeline/timeline_model.h"
#include "ui/kit/feature_probe.h"

class QAbstractButton;
class QButtonGroup;
class QGridLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QToolButton;

namespace nvr::client::net {
class RestClient;
}
namespace nvr::client::timeline {
class TimelineWidget;
class RecordingIndexClient;
}  // namespace nvr::client::timeline

namespace nvr::client::screens::playback {

class CalendarPopup;
class PlaybackTile;

class PlaybackPage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    PlaybackEngine::EndpointFn endpoint;
    QTimeZone zone = QTimeZone::systemTimeZone();
    std::function<qint64()> now;  // 비면 시스템 시각(시험이 고정한다)
  };

  explicit PlaybackPage(Deps deps, QWidget* parent = nullptr);

  // playback.open — 카메라를 놓고 그 시각부터 재생한다(at_us ≤ 0 이면 고른 날 지금 위치 · 없으면 0시).
  void openAt(const QStringList& cameras, qint64 at_us);
  // 왼쪽 목록을 서버 카메라 목록(GET /api/v1/cameras)으로 채운다.
  void refreshCameras();
  void setDay(QDate day);
  QDate day() const { return day_; }
  // 1 · 2 · 3 · 4 → 1 · 2×2 · 3×3 · 4×4
  void setSplit(int n);
  int split() const { return split_; }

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
  void showGoto();
  bool gotoText(const QString& text);
  void zoomTimeline(bool in);
  void showCalendar();
  void toggleEventPanel();
  // bookmark.add — 서버에 북마크를 더한다(없으면 '서버 준비 중' 을 알린다)
  void addBookmark(const QString& camera, qint64 at_us, qint64 end_us = 0);
  // B — 고른 타일 카메라의 지금 위치
  void bookmarkHere();
  // X — 고른 구간(없으면 보이는 타임라인 구간)을 내보내기로
  void exportSelection();

  PlaybackEngine* engine() const { return engine_; }
  timeline::TimelineWidget* timeline() const { return timeline_; }
  CalendarPopup* calendar() const { return calendar_; }
  PlaybackTile* tile(int index) const;
  QList<timeline::Flag> flags() const { return flags_; }
  // 북마크 엔드포인트 판정(시험 · 상태 표시)
  ui::kit::Probe bookmarkProbe() const { return bookmark_probe_; }

 signals:
  // 상태 표시줄 알림
  void notice(QString text);
  // 다른 화면 의도(export.open · download.open · camera 1분할 …)
  void intentRequested(QString id, QVariantMap args);

 private:
  QWidget* buildToolbar();
  QWidget* buildCameraPanel();
  QWidget* buildTransport();
  QWidget* buildEventPanel();
  void layoutTiles();
  void refreshTile(int index);
  void refreshTiles();
  void refreshTransport();
  void refreshTime();
  void refreshDateLabel();
  void setCameras(const QStringList& cameras);
  void dropOnTile(int index, const QStringList& cameras);
  void selectTile(int index);
  void toggleMaximize(int index);
  void loadDay();
  void loadCalendar();
  void loadBookmarks();
  void showNoRecording(bool show);
  void refreshEventPanel();
  void seekTo(qint64 at_us);
  void markCommandPending(const QString& op);
  void showRangeMenu(qint64 s, qint64 e);
  qint64 now() const;
  QString cameraName(const QString& id) const;

  Deps deps_;
  PlaybackEngine* engine_;
  timeline::RecordingIndexClient* index_;
  QDate day_;
  int split_ = 2;
  int maximized_ = -1;
  QStringList camera_ids_;
  QMap<QString, QString> names_;
  QList<timeline::Flag> flags_;
  ui::kit::Probe bookmark_probe_ = ui::kit::Probe::Error;
  quint64 day_gen_ = 0, cal_gen_ = 0;  // 늦게 온 응답을 버린다

  QList<PlaybackTile*> tiles_;
  QGridLayout* grid_ = nullptr;
  QWidget* grid_host_ = nullptr;
  QPushButton* date_btn_ = nullptr;
  QPushButton* time_btn_ = nullptr;
  QLineEdit* goto_edit_ = nullptr;
  QPushButton* goto_btn_ = nullptr;
  QLabel* mode_badge_ = nullptr;
  QPushButton* sync_btn_ = nullptr;
  QPushButton* bookmark_btn_ = nullptr;
  QButtonGroup* split_group_ = nullptr;
  QButtonGroup* speed_group_ = nullptr;
  QPushButton* toggle_btn_ = nullptr;
  QMap<QString, QAbstractButton*> transport_;
  CalendarPopup* calendar_ = nullptr;
  timeline::TimelineWidget* timeline_ = nullptr;
  QLabel* timeline_note_ = nullptr;
  QWidget* norec_ = nullptr;
  QLabel* norec_title_ = nullptr;
  QPushButton* norec_prev_ = nullptr;
  QPushButton* norec_next_ = nullptr;
  QLineEdit* camera_search_ = nullptr;
  QListWidget* camera_list_ = nullptr;
  QWidget* event_panel_ = nullptr;
  QWidget* event_rail_ = nullptr;
  QListWidget* event_list_ = nullptr;
  QLabel* event_count_ = nullptr;
  QLabel* event_empty_ = nullptr;
  QPushButton* event_range_ = nullptr;
};

}  // namespace nvr::client::screens::playback
