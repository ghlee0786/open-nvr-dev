#pragma once
// 녹화 다운로드(S23 · PRD R16) — 별도 창. 위 노드 전환 배너(⇄ NODE-B 로 전환됨 · [닫기]) · 도구줄(제목 · ? · [반출 요청]),
// 왼쪽 카메라 트리(S23-01, 지역별 · 검색 · "일부" · 권한 없는 카메라는 권한 없음 비활성 + 툴팁), 가운데 날짜 · 시각
// (S23-02, 빠른 선택 · 자정 넘김 · 최대 7일) · 녹화 구간 카드(S23-03 눈금 · 레인 · ▲ 경고) · 형식 카드(S23-04) · 파일 나누기 ·
// 옵션 카드(S23-05 · S23-06, 워터마크 · 가림 = 재인코딩 안내) · 사유 · 저장 위치 · 예상 · 결재 · [다운로드 시작 | 결재 요청](S23-07,
// 형식으로 정함 — MP4 = 결재),
// 오른쪽 다운로드 대기열(S23-08 — 작업 카드: 2겹 막대 · 일시정지/계속 · 취소 확인 줄 · 지금 이어받기 · 노드 전환 다시 계산 ·
// 실패 다시 시도 · 지우기 · 폴더 열기 · 반출 기록). 대기열은 S5 와 함께 쓰는 ExportQueue 다(같은 서버 작업, origin = download).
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
class QHBoxLayout;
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
class ScreenState;
}  // namespace nvr::client::ui::kit

namespace nvr::client::screens::exporting {

class CheckChip;
class EstimateView;
class ExportQueue;
class ExportTask;
class NoticeBox;
class StatusLabel;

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
  void markPartial();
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
  StatusLabel* banner_text_ = nullptr;
  QLabel* banner_time_ = nullptr;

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
  QWidget* password_box_ = nullptr;
  QLineEdit* password_ = nullptr;
  QComboBox* stream_ = nullptr;
  QComboBox* unit_ = nullptr;
  QComboBox* max_ = nullptr;
  QCheckBox* gap_ = nullptr;
  QLabel* name_preview_ = nullptr;
  CheckChip* subs_ = nullptr;
  CheckChip* wm_ = nullptr;
  CheckChip* mask_ = nullptr;
  NoticeBox* processing_ = nullptr;
  QLineEdit* reason_ = nullptr;
  QLineEdit* folder_ = nullptr;
  QLabel* estimate_label_ = nullptr;
  StatusLabel* approval_ = nullptr;
  QLabel* problem_ = nullptr;
  QPushButton* start_ = nullptr;

  QLabel* queue_count_ = nullptr;
  QWidget* queue_list_ = nullptr;
  QVBoxLayout* queue_box_ = nullptr;
  QLabel* queue_empty_ = nullptr;
};

}  // namespace nvr::client::screens::exporting
