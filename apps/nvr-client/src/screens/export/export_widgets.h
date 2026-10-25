#pragma once
// S5 · S23 이 함께 쓰는 부품 — 카메라 레인(녹화 · 공백 ✕ · 권한 밖 · 다른 노드), 2겹 진행 막대(옅은 = 서버 준비,
// 진한 = 받은 양), 작업 한 줄(TaskRow: 제목 · 상태 · 막대 · 속도 · 남은 시간 · 일시정지/재개 · 취소 · 다시 시도 · 폴더 열기).
#include <QMap>
#include <QPointer>
#include <QWidget>

#include "screens/export/export_logic.h"

class QDateTimeEdit;
class QLabel;
class QPushButton;
class QTimer;
class QToolButton;

namespace nvr::client::net {
class RestClient;
}

namespace nvr::client::screens::exporting {

class ExportTask;

// 레인 하나 — 구간 [from, to] 위에 녹화(lane) · 공백(rec 빗금) · 권한 밖(ln3) · 다른 노드(rs + 점선)를 칠한다.
class LaneView : public QWidget {
  Q_OBJECT
 public:
  explicit LaneView(QWidget* parent = nullptr);
  void setData(const CameraEstimate& e, qint64 from_us, qint64 to_us);
  QSize sizeHint() const override;

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  CameraEstimate e_;
  qint64 from_ = 0, to_ = 0;
};

// 시각 입력 — 칸은 날짜 · 시각만 들고, UTC μs 와는 zone(서버 표준시 · 시험은 고정)으로 바꾼다
QDateTimeEdit* timeEdit(const QString& id, QWidget* parent);
void setEditUs(QDateTimeEdit* edit, qint64 utc_us, const QTimeZone& zone);
qint64 editUs(const QDateTimeEdit* edit, const QTimeZone& zone);
// 받은 파일의 기본 자리(내려받기 폴더/NVRExport)
QString defaultFolder();
// 형식 고르기 단추(두 줄: 이름 · 설명) — 체크 가능
QToolButton* choiceButton(const QString& id, const QString& title, const QString& sub, QWidget* parent);

// 레인 범례 한 줄(녹화 · 공백 ✕ · 권한 밖 · 다른 노드)
QWidget* laneLegend(QWidget* parent);

// 녹화 구간 미리보기(S5-01 · S23-03) — 조건이 바뀌면 debounce 뒤 POST /exports/estimate, 카메라별 레인 + 요약 + ▲ 경고.
// 계산 중… / 예상 불가 · [다시 계산]. objectName: id(전체) · id-lanes · id-status · id-recalc · id-warn.
class EstimateView : public QWidget {
  Q_OBJECT
 public:
  enum class Status { Idle, Busy, Ready, Failed };

  EstimateView(net::RestClient* rest, const QString& id, int debounce_ms, QWidget* parent = nullptr);

  // names = 카메라 id → 보일 이름
  void setQuery(const QStringList& cameras, const QMap<QString, QString>& names, qint64 from_us, qint64 to_us,
                const QString& stream);
  void recalc();
  Status status() const { return status_; }
  const Estimate& estimate() const { return estimate_; }

 signals:
  void changed();

 private:
  void send();
  void rebuildLanes();
  void setStatus(Status s, const QString& text);

  net::RestClient* rest_;
  QString id_;
  QTimer* debounce_;
  QStringList cameras_;
  QMap<QString, QString> names_;
  qint64 from_ = 0, to_ = 0;
  QString stream_;
  Estimate estimate_;
  Status status_ = Status::Idle;
  quint64 gen_ = 0;
  QWidget* lanes_;
  QLabel* status_label_;
  QPushButton* recalc_;
  QLabel* warn_;
};

class DualProgress : public QWidget {
  Q_OBJECT
 public:
  explicit DualProgress(QWidget* parent = nullptr);
  // 0~1. failed 면 진한 막대를 위험 색으로
  void setValues(double server, double received, bool failed = false);
  double server() const { return server_; }
  double received() const { return received_; }
  QSize sizeHint() const override;

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  double server_ = 0, received_ = 0;
  bool failed_ = false;
};

class TaskRow : public QWidget {
  Q_OBJECT
 public:
  // id = 행 objectName(예: "S23-08-job-0") — 단추 · 글자는 그 뒤에 "-pause" · "-retry" · "-state" …
  TaskRow(ExportTask* task, const QString& id, const QTimeZone& zone, QWidget* parent = nullptr);
  ExportTask* task() const { return task_; }
  void refresh();

 signals:
  // 반출 기록(export.requests)
  void ledgerRequested();

 private:
  QPointer<ExportTask> task_;
  QTimeZone zone_;
  QLabel* title_;
  QLabel* state_;
  QLabel* range_;
  DualProgress* bar_;
  QLabel* detail_;
  QPushButton* pause_;
  QPushButton* cancel_;
  QPushButton* retry_;
  QPushButton* folder_;
  QPushButton* confirm_;
  QPushButton* ledger_;
};

}  // namespace nvr::client::screens::exporting
