#pragma once
// 내보내기 · 반출 요청(S5) — 별도 창(캔버스의 1000px 대화 상자). 머리: 제목 · ? · [새 내보내기 | 반출 요청 n] · 닫기.
// 새 내보내기: 구간(S5-01 · 미리보기 레인 상자) · 카메라(S5-02 체크 단추) · 형식(S5-03 카드 두 장) · 비밀번호 · 가림 세그먼트
// · 워터마크(S5-04, 처리 안내 상자 — 재인코딩 전환) · 반출 종류 · 사유(S5-05, 필수) | 오른쪽 요약(S5-06) · 단계 알약 · 최근 작업
// (S5-07) · 아래 단추. 와이어프레임 DCLogic 의 단계(step) 전환을 따른다:
//   draft  — [취소](창 닫기) · [결재 요청 | 내보내기 시작] → submit
//   pending — "◔ 결재 대기" · [요청 취소] → 서버 작업 취소 → draft
//   running — "▶ 서버에서 만드는 중" · [닫기]
// 결재는 형식으로 정한다(캔버스 needApprove = isMp4): MP4 = "필요" · [결재 요청] · 4단계, 원본 = "불필요" · [내보내기 시작]
// · 2단계(만들기 · 받기 · 종결). 서버가 다르게 답하면(awaiting_approval 유무) 그 답을 따른다. EXPORT 없는 카메라는 비활성 + 툴팁.
// 서버에 exports 가 없으면 화면 전체가 '서버 준비 중'(판정은 GET /api/v1/exports 실제 호출 결과).
#include <functional>

#include <QList>
#include <QMap>
#include <QPointer>
#include <QTimeZone>
#include <QVariantMap>
#include <QWidget>

#include "screens/export/export_logic.h"

class QButtonGroup;
class QComboBox;
class QDateTimeEdit;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QToolButton;
class QVBoxLayout;

namespace nvr::client::net {
class RestClient;
}
namespace nvr::client::ui::kit {
class ScreenState;
}  // namespace nvr::client::ui::kit

namespace nvr::client::screens::exporting {

class CheckChip;
class EstimateView;
class ExportQueue;
class ExportTask;
class NoticeBox;
class RequestsPanel;
class StatusLabel;
class StepRow;
class TaskRow;

class ExportPage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    ExportQueue* queue = nullptr;
    std::function<bool(const QString&)> can;  // 전역 권한(export.approve · request.manage)
    std::function<QStringList()> me;          // 로그인 사용자 id · username
    QTimeZone zone = QTimeZone::systemTimeZone();
    std::function<qint64()> now;
    QString folder;  // 받은 파일을 둘 곳(비면 내려받기 폴더/NVRExport)
    int estimate_debounce_ms = 300;
  };
  enum class Tab { New, Requests };
  enum class Step { Draft, Pending, Running };

  explicit ExportPage(Deps deps, QWidget* parent = nullptr);

  // export.open — 카메라 · 구간 · 사유를 채우고 새 내보내기 탭으로
  void open(const OpenArgs& args);
  void showTab(Tab tab);
  Tab tab() const;
  // 서버 확인 · 카메라 · 최근 작업 · 반출 요청을 다시 받는다
  void reload();

  ExportRequest draft() const;
  // 지금 막는 이유(빈 문자열 = 보낼 수 있음)
  QString problem() const;
  bool needsApproval() const;
  Step step() const;
  void submit();
  // pending 의 [요청 취소] — 서버 작업을 지우고 draft 로
  void cancelRequest();
  ExportTask* currentTask() const { return task_; }
  ui::kit::ScreenState* state() const { return state_; }
  RequestsPanel* requests() const { return requests_; }
  EstimateView* estimateView() const { return estimate_; }

 signals:
  void notice(QString text);
  void intentRequested(QString id, QVariantMap args);

 private:
  QWidget* buildHead();
  QWidget* buildNew();
  QWidget* buildForm();
  QWidget* buildSide();
  void loadCameras();
  void rebuildCameras();
  void rebuildRecent();
  void refresh();
  void refreshTask();
  QStringList shownIds() const;
  QString taskFolder(const ExportRequest& r) const;
  QString cameraName(const QString& id) const;
  qint64 now() const;

  Deps deps_;
  QList<CameraInfo> cameras_;
  QList<ExportJob> recent_jobs_;
  QStringList offered_;   // 고를 수 있게 보일 카메라(의도로 받은 것, 없으면 전체)
  QStringList picked_;
  QString request_no_;
  quint64 gen_ = 0;
  QPointer<ExportTask> task_;
  bool task_approval_ = false;

  QToolButton* tab_new_ = nullptr;
  QToolButton* tab_req_ = nullptr;
  ui::kit::ScreenState* state_ = nullptr;
  QStackedWidget* stack_ = nullptr;
  RequestsPanel* requests_ = nullptr;

  QDateTimeEdit* from_ = nullptr;
  QDateTimeEdit* to_ = nullptr;
  QLabel* duration_ = nullptr;
  EstimateView* estimate_ = nullptr;
  QLabel* cams_count_ = nullptr;
  QWidget* cams_ = nullptr;
  QToolButton* fmt_nvb_ = nullptr;
  QToolButton* fmt_mp4_ = nullptr;
  QWidget* password_box_ = nullptr;
  QLineEdit* password_ = nullptr;
  QWidget* pixel_box_ = nullptr;
  QToolButton* mask_[3] = {};
  CheckChip* watermark_ = nullptr;
  NoticeBox* processing_ = nullptr;
  QLabel* nvb_note_ = nullptr;
  QComboBox* kind_ = nullptr;
  QLineEdit* reason_ = nullptr;

  QLabel* sum_cams_ = nullptr;
  QLabel* sum_segs_ = nullptr;
  QLabel* sum_size_ = nullptr;
  QLabel* sum_path_ = nullptr;
  QLabel* sum_integrity_ = nullptr;
  QLabel* sum_folder_ = nullptr;
  QLabel* sum_approval_ = nullptr;
  StepRow* steps_ = nullptr;
  QWidget* task_box_ = nullptr;
  TaskRow* task_row_ = nullptr;
  QWidget* recent_ = nullptr;
  QLabel* recent_empty_ = nullptr;
  QLabel* problem_ = nullptr;
  QWidget* draft_row_ = nullptr;
  QWidget* pending_row_ = nullptr;
  QWidget* running_row_ = nullptr;
  StatusLabel* pending_text_ = nullptr;
  QPushButton* submit_ = nullptr;
};

}  // namespace nvr::client::screens::exporting
