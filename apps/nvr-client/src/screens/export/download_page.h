#pragma once
// 녹화 다운로드(S23 · PRD R16) — 별도 창. 왼쪽 카메라 트리(S23-01, 지역별 · 검색 · "일부" · 권한 없는 카메라는 ⊘ 비활성),
// 가운데 날짜 · 시각(S23-02, 빠른 선택 · 자정 넘김 · 최대 7일) · 녹화 구간 미리보기(S23-03) · 형식 · 화질(S23-04)
// · 파일 나누기(S23-05) · 옵션(S23-06, 워터마크 · 가림 = 재인코딩 전환) · 사유 · 저장 위치 · 예상 · 결재(S23-07),
// 오른쪽 다운로드 대기열(S23-08 — 2겹 막대 · 속도 · 남은 시간 · 일시정지/재개 · 취소 · 실패 다시 시도 · 노드 전환 확인).
// 대기열은 S5 와 함께 쓰는 ExportQueue 다(같은 서버 작업 exports, origin = download).
#include <functional>

#include <QList>
#include <QMap>
#include <QTimeZone>
#include <QVariantMap>
#include <QWidget>

#include "screens/export/export_logic.h"

class QCheckBox;
class QComboBox;
class QDateTimeEdit;
class QLabel;
class QLineEdit;
class QPushButton;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;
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

class DownloadPage : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    ExportQueue* queue = nullptr;
    QTimeZone zone = QTimeZone::systemTimeZone();
    std::function<qint64()> now;
    QString folder;  // 저장 위치 기본값(비면 내려받기 폴더/NVRExport)
    int estimate_debounce_ms = 300;
  };
  enum class Quick { LastHour, Today, Yesterday, Custom };

  explicit DownloadPage(Deps deps, QWidget* parent = nullptr);

  // download.open {cameras?, from_us?, to_us?}
  void open(const OpenArgs& args);
  void reload();
  void applyQuick(Quick q);
  void setPicked(const QStringList& cameras);

  QStringList picked() const;
  ExportRequest draft() const;
  QString problem() const;
  // 대기열에 넣고 시작한다(막는 이유가 있으면 nullptr)
  ExportTask* start();

  ui::kit::ScreenState* state() const { return state_; }
  ui::kit::ScreenState* cameraState() const { return cam_state_; }
  EstimateView* estimateView() const { return estimate_; }
  QTreeWidget* tree() const { return tree_; }

 signals:
  void notice(QString text);
  void intentRequested(QString id, QVariantMap args);

 private:
  QWidget* buildCameras();
  QWidget* buildForm();
  QWidget* buildQueue();
  void loadCameras();
  void rebuildTree();
  void filterTree();
  void refresh();
  void rebuildQueue();
  void refreshBanner();
  qint64 now() const;
  QString cameraName(const QString& id) const;

  Deps deps_;
  QList<CameraInfo> cameras_;
  QMap<QString, QString> regions_;  // id → 이름
  QStringList want_;               // 트리를 다시 만들 때 체크할 카메라
  quint64 gen_ = 0;
  bool building_ = false;

  ui::kit::ScreenState* state_ = nullptr;
  QWidget* banner_ = nullptr;
  QLabel* banner_text_ = nullptr;

  ui::kit::ScreenState* cam_state_ = nullptr;
  QLabel* cam_count_ = nullptr;
  QLineEdit* search_ = nullptr;
  QTreeWidget* tree_ = nullptr;

  QToolButton* quick_[4] = {};
  QDateTimeEdit* from_ = nullptr;
  QDateTimeEdit* to_ = nullptr;
  QLabel* duration_ = nullptr;
  EstimateView* estimate_ = nullptr;
  QToolButton* fmt_mp4_ = nullptr;
  QToolButton* fmt_nvb_ = nullptr;
  ui::kit::FormRow* password_row_ = nullptr;
  QLineEdit* password_ = nullptr;
  QComboBox* stream_ = nullptr;
  QComboBox* unit_ = nullptr;
  QComboBox* max_ = nullptr;
  QCheckBox* gap_ = nullptr;
  QLabel* name_preview_ = nullptr;
  QCheckBox* subs_ = nullptr;
  QCheckBox* wm_ = nullptr;
  QCheckBox* mask_ = nullptr;
  QLabel* processing_ = nullptr;
  QLineEdit* reason_ = nullptr;
  QLineEdit* folder_ = nullptr;
  QLabel* estimate_label_ = nullptr;
  QLabel* approval_ = nullptr;
  QLabel* problem_ = nullptr;
  QPushButton* start_ = nullptr;

  QLabel* queue_count_ = nullptr;
  QWidget* queue_list_ = nullptr;
  QVBoxLayout* queue_box_ = nullptr;
  QLabel* queue_empty_ = nullptr;
};

}  // namespace nvr::client::screens::exporting
