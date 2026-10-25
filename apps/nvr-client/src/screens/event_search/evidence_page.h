#pragma once
// 북마크 · 증거 보존 · 열람 요구(S21) — 위 줄(맨 앞에 탭 세그먼트 · ? · 잠긴 구간 합계 · [열람 요구 접수]), 목록(거름 칩 ·
// 검색 · 표(제목 + NODE 칩 · 카메라 · 구간 두 줄) · 기호 범례 + 저장됨 시각), 오른쪽 상세(구간 · 카메라 전부 · 잠금 기한 ·
// 사건 · 담당 · 연결 · 열람 요구 단계 · 메모(고치면 저장) · 재생 · 내보내기 · 기한 연장 / 증거 잠금 · 잠금 해제).
// 서버: GET /api/v1/bookmarks · PUT /api/v1/bookmarks/{id} {memo} · POST /api/v1/bookmarks/{id}/lock · …/unlock ·
// POST /api/v1/subject-requests · POST /api/v1/exports/{id}/close(열람 요구 제공 · 종결).
// 서버에 없으면 목록 전체가 '서버 준비 중'(판정은 실제 호출 결과).
// 권한: 잠금 해제 = storage.manage, 열람 요구 = request.manage(전역), 증거 잠금 · 기한 연장 = BOOKMARK · 재생 = PLAYBACK ·
// 내보내기 = EXPORT(카메라 권한 비트 effective_perms) — 없으면 버튼을 숨기지 않고 비활성 + 툴팁.
// 서버 전환 중(연결 끊김 · 503 not_active · 세션 Reconnecting): 변경 버튼 · 메모 · 접수를 잠그고, 실패한 요청은 모아 두었다가
// 전환이 끝나면(sessionRestored 또는 다음 목록 받기 성공) 다시 보낸다. 저장 실패(오류)면 입력을 남기고 "… · 다시 시도".
// 잠금 해제는 DangerConfirm(영향 · 사유 · 대상 이름 · 비밀번호 재확인). objectName 은 와이어프레임 요소 ID(S21-01 …).
#include <functional>

#include <QList>
#include <QMap>
#include <QStringList>
#include <QTimeZone>
#include <QVariantMap>
#include <QWidget>

#include "screens/event_search/event_search_logic.h"

class QButtonGroup;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QStandardItemModel;
class QTimer;

namespace nvr::client::net {
class RestClient;
class SessionManager;
}  // namespace nvr::client::net
namespace nvr::client::ui::kit {
class DangerConfirm;
class DataTable;
class ScreenState;
class Toolbar;
}  // namespace nvr::client::ui::kit

namespace nvr::client::screens::event_search {

class EvidencePage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    net::SessionManager* session = nullptr;  // 전역 권한(storage.manage · request.manage) 판정 — 없으면 막지 않는다
    QTimeZone zone = QTimeZone::systemTimeZone();
    std::function<qint64()> now;
  };
  // 증거 잠금 · 기한 연장의 기본 길이(6개월)
  static constexpr qint64 kLockUs = 180LL * 86400 * 1'000'000;
  // 열람 요구 처리 기한(접수일 + 10일)
  static constexpr int kRequestDays = 10;

  explicit EvidencePage(Deps deps, QWidget* parent = nullptr);

  // bookmark.list — 목록을 다시 받는다
  void reload();
  void setCameraNames(const QMap<QString, QString>& names);
  // 카메라 권한 비트(GET /cameras 의 effective_perms) — 받지 못한 카메라는 막지 않는다
  void setCameraPerms(const QMap<QString, quint32>& perms);
  // 서버 전환 중(변경 잠김 · 실패한 요청은 전환 뒤 다시 보냄)
  bool switching() const { return switching_; }
  int queuedRequests() const { return static_cast<int>(queued_.size()); }
  void setFilter(BookmarkFilter filter);

  const QList<BookmarkItem>& bookmarks() const { return items_; }
  // 지금 거름 · 검색으로 보이는 항목(표 순서)
  const QList<BookmarkItem>& visible() const { return shown_; }
  ui::kit::ScreenState* state() const { return state_; }
  ui::kit::DataTable* table() const { return table_; }
  ui::kit::Toolbar* topBar() const { return top_bar_; }
  void selectRow(int row);

  void lockCurrent();
  void extendCurrent();
  // 잠금 해제 확인 창을 만든다(시험이 채워 누를 수 있게 돌려준다 — 닫히면 스스로 지워진다)
  ui::kit::DangerConfirm* askUnlock();
  void showIntake();
  void closeIntake();
  // 열람 요구 제공 · 종결(결재 뒤 단계에서만)
  void closeRequest();
  // 메모(S21-02) — 고친 뒤 잠깐 쉬면(kMemoSaveMs) 또는 다른 항목으로 옮기면 PUT /api/v1/bookmarks/{id} {memo}
  void saveMemo();
  static constexpr int kMemoSaveMs = 800;
  // 표 줄 높이 — 두 줄 칸(제목 · 카메라 위, 구간 아래)
  static constexpr int kRowHeight = 44;

 signals:
  void notice(QString text);
  // playback.open · export.open
  void intentRequested(QString id, QVariantMap args);

 private:
  QWidget* buildHead();
  QWidget* buildList();
  QWidget* buildDetail();
  void refreshList();
  void refreshDetail();
  void refreshPermissions();
  void refreshIntakeOk();
  const BookmarkItem* current() const;
  // after(ok) = 끝난 결과(성공 · 실패). 서버 전환 중이면 모아 두었다가 전환 뒤 다시 보내고 그때 부른다.
  void post(const QString& path, const nlohmann::json& body, const QString& done_text, std::function<void(bool)> after = {});
  void send(const QString& method, const QString& path, const nlohmann::json& body, const QString& done_text,
            std::function<void(bool)> after);
  void enterSwitching();
  void leaveSwitching(bool reload_after = true);
  bool cameraAllows(const BookmarkItem& b, quint32 bit) const;
  void submitIntake();
  bool can(const QString& perm) const;
  qint64 now() const;
  QString cameraName(const QString& id) const;
  QStringList cameraNames(const BookmarkItem& b) const;
  QString dueText(const BookmarkItem& b, qint64 t) const;
  void refreshLegend();
  void fitTable();

  Deps deps_;
  QList<BookmarkItem> items_, shown_;
  QMap<QString, QString> names_;
  BookmarkFilter filter_ = BookmarkFilter::All;
  quint64 gen_ = 0;
  bool server_ok_ = false;    // GET /bookmarks 가 됐다(열람 요구 접수를 열 수 있다)
  QMap<QString, quint32> camera_perms_;
  bool switching_ = false;    // 서버 전환 중 — 변경 잠김
  struct Queued {
    QString method;  // POST | PUT
    QString path;
    nlohmann::json body;
    QString done_text;
    std::function<void(bool)> after;
  };
  QList<Queued> queued_;      // 전환 중 실패한 요청(전환 뒤 다시 보낸다)
  bool intake_busy_ = false;  // 접수를 보내는 중
  qint64 locked_bytes_ = -1;  // 서버가 준 잠긴 구간 합계
  double volume_percent_ = -1;

  ui::kit::Toolbar* top_bar_ = nullptr;
  QPushButton* intake_btn_ = nullptr;
  QLabel* total_ = nullptr;
  ui::kit::ScreenState* state_ = nullptr;
  QButtonGroup* filter_group_ = nullptr;
  QLineEdit* search_ = nullptr;
  ui::kit::DataTable* table_ = nullptr;
  QStandardItemModel* model_ = nullptr;
  QLabel* list_empty_ = nullptr;
  QLabel* legend_ = nullptr;
  QTimer* memo_timer_ = nullptr;
  QString memo_id_;            // 메모를 고치고 있는 항목(저장 전)
  QString shown_id_;           // 상세에 보이는 항목
  bool memo_pending_ = false;  // 서버가 메모 저장을 주지 않는다
  bool memo_loading_ = false;  // 상세를 채우는 중(메모 칸 글이 바뀌어도 저장하지 않는다)
  qint64 saved_us_ = 0;        // 마지막으로 저장된 시각(범례 "저장됨 HH:mm") — 서버 updated_us 또는 메모 저장

  QWidget* intake_ = nullptr;
  QLineEdit* intake_who_ = nullptr;
  QLineEdit* intake_date_ = nullptr;
  QLabel* intake_due_ = nullptr;
  QLineEdit* intake_what_ = nullptr;
  QPushButton* intake_ok_ = nullptr;

  QWidget* detail_ = nullptr;
  QLabel* detail_empty_ = nullptr;
  QLabel* d_title_ = nullptr;
  QLabel* d_lock_ = nullptr;
  QLabel* d_range_ = nullptr;
  QLabel* d_camera_ = nullptr;
  QLabel* d_due_ = nullptr;
  QLabel* d_case_ = nullptr;
  QLabel* d_owner_ = nullptr;
  QLabel* d_link_ = nullptr;
  QLabel* d_node_ = nullptr;
  QLabel* d_node_label_ = nullptr;
  QWidget* request_box_ = nullptr;
  QLabel* request_title_ = nullptr;
  QLabel* request_due_ = nullptr;
  QList<QLabel*> request_steps_;
  QLabel* request_note_ = nullptr;
  QPushButton* request_close_ = nullptr;
  QPushButton* request_export_ = nullptr;
  QPushButton* play_btn_ = nullptr;
  QPushButton* export_btn_ = nullptr;
  QPlainTextEdit* memo_ = nullptr;
  QPushButton* extend_btn_ = nullptr;
  QPushButton* lock_btn_ = nullptr;
  QWidget* unlock_row_ = nullptr;
  QPushButton* unlock_btn_ = nullptr;
  QLabel* unlock_blocked_ = nullptr;
};

}  // namespace nvr::client::screens::event_search
