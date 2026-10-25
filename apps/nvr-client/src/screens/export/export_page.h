#pragma once
// 내보내기 · 반출 요청(S5) — 별도 창. 탭 두 개: [새 내보내기] · [반출 요청 n](S5-08 RequestsPanel).
// 새 내보내기: 구간(S5-01 · 미리보기 레인) · 카메라(S5-02) · 형식(S5-03 원본 + 재생기 / MP4) · 비밀번호 · 가림 · 워터마크
// (S5-04, 재인코딩 전환 표시) · 반출 종류 · 사유(S5-05, 필수) · 요약(S5-06) · 진행 · 최근 작업(S5-07, 단계 · 취소 · 다시 시도
// · 결과 SHA-256). 고른 카메라 중 EXPORT 권한이 없는 것이 있으면 [내보내기] 가 [반출 요청](결재 흐름)으로 바뀐다.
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
class QCheckBox;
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
class FormRow;
class ScreenState;
}  // namespace nvr::client::ui::kit

namespace nvr::client::screens::exporting {

class EstimateView;
class ExportQueue;
class ExportTask;
class RequestsPanel;
class TaskRow;

class ExportPage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    ExportQueue* queue = nullptr;
    std::function<bool(const QString&)> can;  // 전역 권한(export.approve)
    std::function<QStringList()> me;          // 로그인 사용자 id · username
    QTimeZone zone = QTimeZone::systemTimeZone();
    std::function<qint64()> now;
    QString folder;  // 받은 파일을 둘 곳(비면 내려받기 폴더/NVRExport)
    int estimate_debounce_ms = 300;
  };
  enum class Tab { New, Requests };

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
  void submit();
  ExportTask* currentTask() const { return task_; }
  ui::kit::ScreenState* state() const { return state_; }
  RequestsPanel* requests() const { return requests_; }
  EstimateView* estimateView() const { return estimate_; }

 signals:
  void notice(QString text);

 private:
  QWidget* buildNew();
  QWidget* buildForm();
  QWidget* buildSide();
  void loadCameras();
  void rebuildCameras();
  void refresh();
  void refreshTask();
  QStringList shownIds() const;
  QString taskFolder(const ExportRequest& r) const;
  QString cameraName(const QString& id) const;
  qint64 now() const;

  Deps deps_;
  QList<CameraInfo> cameras_;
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
  QWidget* cams_ = nullptr;
  QLabel* cams_empty_ = nullptr;
  QToolButton* fmt_nvb_ = nullptr;
  QToolButton* fmt_mp4_ = nullptr;
  ui::kit::FormRow* password_row_ = nullptr;
  QLineEdit* password_ = nullptr;
  QWidget* pixel_box_ = nullptr;
  QComboBox* mask_ = nullptr;
  QCheckBox* watermark_ = nullptr;
  QLabel* processing_ = nullptr;
  QComboBox* kind_ = nullptr;
  QLineEdit* reason_ = nullptr;

  QLabel* sum_cams_ = nullptr;
  QLabel* sum_segs_ = nullptr;
  QLabel* sum_size_ = nullptr;
  QLabel* sum_path_ = nullptr;
  QLabel* sum_integrity_ = nullptr;
  QLabel* sum_folder_ = nullptr;
  QLabel* sum_approval_ = nullptr;
  QLabel* steps_ = nullptr;
  QWidget* task_box_ = nullptr;
  TaskRow* task_row_ = nullptr;
  QLabel* recent_ = nullptr;
  QLabel* problem_ = nullptr;
  QPushButton* submit_ = nullptr;
};

}  // namespace nvr::client::screens::exporting
