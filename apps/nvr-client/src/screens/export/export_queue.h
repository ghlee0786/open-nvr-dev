#pragma once
// 내보내기 작업 대기열 — S5(내보내기)와 S23(녹화 다운로드)이 함께 쓴다(같은 서버 작업 exports, PRD R16).
// 작업 하나 = ExportTask: POST /exports → GET /exports/{id} 를 poll_ms 마다 보며 상태 · 진행률을 따르고, 파일이 ready 가
// 되는 대로 GET /exports/{id}/files/{n} 을 저장 위치의 "<이름>.part" 로 받는다. 일시정지 · 끊김 뒤에는 Range(+If-Range =
// ETag "<sha256>")로 이어받고, 다 받으면 SHA-256 을 목록 값과 맞춰 본 뒤 이름을 바꾼다(맞지 않으면 실패 — 파일을 남기지 않음).
// 서버 작업은 창을 닫아도 계속된다 — 대기열은 install 이 소유해 창보다 오래 산다.
#include <functional>

#include <QFile>
#include <QList>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>

#include "screens/export/export_logic.h"

class QNetworkAccessManager;
class QTimer;

namespace nvr::client::net {
class RestClient;
}

namespace nvr::client::screens::exporting {

class ExportTask : public QObject {
  Q_OBJECT
 public:
  // 서버 쪽 상태(job.state)와 따로 둔 이 PC 쪽 단계
  enum class Phase {
    Submitting,  // POST 보내는 중
    Waiting,     // 서버가 결재 · 준비 중(받을 파일 없음)
    Downloading,
    Paused,
    NodeSwitch,  // 노드가 바뀜 — 확인하면 남은 것을 이어받는다(받은 파일 유지)
    Interrupted,  // 받다가 연결이 끊김 — kResumeDelayMs 뒤(또는 [지금 이어받기]) Range 로 이어받는다
    Done,        // 받을 것을 모두 받고 검증함(또는 저장 위치 없이 서버 준비 끝)
    Failed,
    Cancelled,
  };
  Q_ENUM(Phase)

  ExportTask(net::RestClient* rest, QNetworkAccessManager* nam, ExportRequest request, QString folder, int poll_ms,
             QObject* parent = nullptr);

  void start();
  void pause();
  void resume();
  // 서버 작업을 지우고(DELETE) 받다 만 .part 를 지운다. 이미 검증한 파일은 남긴다.
  void cancel();
  // 실패한 곳부터 다시: 서버 작업이 실패 · 거절이면 같은 요청을 새로 보내고, 받기 실패면 이어받는다
  void retry();
  void nodeSwitched(const QString& node);
  // 노드 전환 확인(S23-08 ⇄ 의 주 단추, 캔버스 node = 'requeued'). 남은 구간이 모두 새 노드에 있으면 같은 작업을 이어받고,
  // 일부가 다른 노드에만 있으면 옛 작업을 지우고(DELETE) 새 노드에 있는 구간만 새로 요청한다(POST — 구간이 줄어듦).
  // 다른 노드에만 있는 구간은 leftOut() 으로 남겨 "… 이후는 이전 노드 복구 뒤 따로" 로 알린다. 이미 검증한 파일은 남긴다.
  void confirmNodeSwitch();
  bool requeued() const { return requeued_; }
  const QList<Range>& leftOut() const { return left_out_; }
  // 끊긴 받기를 기다리지 않고 지금 이어받는다(S23-08 [지금 이어받기])
  void resumeNow();
  // 끊긴 뒤 자동으로 이어받기까지 기다리는 시간(시험은 짧게)
  void setResumeDelayMs(int ms) { resume_delay_ms_ = ms; }
  int resumeDelayMs() const { return resume_delay_ms_; }

  // 노드 전환 뒤 남은 구간 다시 계산(S23-08 ⇄) — 새 노드에 있는 구간(on_node = true)과 다른 노드에만 있는 구간
  struct Recalc {
    Range range;
    bool on_node = true;
  };
  const QList<Recalc>& recalc() const { return recalc_; }
  bool recalcBusy() const { return recalc_busy_; }

  const ExportRequest& request() const { return request_; }
  const ExportJob& job() const { return job_; }
  Phase phase() const { return phase_; }
  QString folder() const { return folder_; }
  QString error() const { return error_; }
  QString node() const { return node_; }
  bool approval() const { return approval_; }  // 결재 단계를 거친 작업
  bool finished() const { return phase_ == Phase::Done || phase_ == Phase::Failed || phase_ == Phase::Cancelled; }
  qint64 receivedBytes() const;
  qint64 totalBytes() const;
  int verifiedFiles() const { return verified_.size(); }
  bool isVerified(int n) const { return verified_.contains(n); }
  double bytesPerSecond() const { return speed_; }
  // 남은 초(모르면 -1)
  int etaSeconds() const;
  // "◔ 준비 62%" · "▼ 받는 중" · "↻ 이어받기" · "⇄ 노드 전환" · "✓ 검증 완료(SHA-256)" · "✕ 실패" …
  QString label() const;
  QString title() const;
  // 받은(검증한) 파일의 전체 경로
  QStringList savedPaths() const;

 signals:
  void changed();

 private:
  void setPhase(Phase p);
  void poll();
  void schedulePoll();
  void apply(const ExportJob& j);
  void downloadNext();
  void startFile(const ExportFile& f);
  void finishFile(const ExportFile& f);
  void fail(const QString& why);
  void dropReply();
  QString partPath(const ExportFile& f) const;
  QString finalPath(const ExportFile& f) const;
  void interrupt();
  void recalculate();
  qint64 remainingFromUs() const;

  net::RestClient* rest_;
  QNetworkAccessManager* nam_;
  ExportRequest request_;
  QString folder_;
  int poll_ms_;
  ExportJob job_;
  Phase phase_ = Phase::Submitting;
  bool approval_ = false;
  bool resumed_ = false;  // 이어받는 중(Range) — 표시용
  QString error_, node_;
  QTimer* poll_timer_;
  QTimer* resume_timer_;
  int resume_delay_ms_ = 5000;
  QList<Recalc> recalc_;
  bool recalc_busy_ = false;
  bool requeued_ = false;
  QList<Range> left_out_;
  QStringList prior_paths_;  // 다시 요청하기 전에 검증해 둔 파일
  QPointer<QNetworkReply> reply_;
  QFile out_;
  int current_ = -1;  // 받는 중인 파일 n
  qint64 current_bytes_ = 0;  // 받는 중인 파일의 .part 크기
  QSet<int> verified_;
  quint64 gen_ = 0;  // 다시 보낸 뒤 늦게 온 응답을 버리려고
  // 속도: 최근 구간의 바이트/초(지수 평균)
  qint64 speed_mark_ms_ = 0, speed_mark_bytes_ = 0;
  double speed_ = 0;
};

class ExportQueue : public QObject {
  Q_OBJECT
 public:
  explicit ExportQueue(net::RestClient* rest, QObject* parent = nullptr);

  // 시험은 짧게 준다(기본 1초)
  void setPollMs(int ms) { poll_ms_ = ms; }
  void setResumeDelayMs(int ms) { resume_delay_ms_ = ms; }
  ExportTask* add(const ExportRequest& request, const QString& folder);
  void remove(ExportTask* task);
  const QList<ExportTask*>& tasks() const { return tasks_; }
  // 끝나지 않은 작업 수(사용자당 동시 2개 — PRD R16)
  int activeCount() const;
  // 세션이 다른 노드로 옮겼다 — 받는 중인 작업은 멈추고 확인을 기다린다
  void nodeSwitched(const QString& node);
  QString switchedNode() const { return switched_; }
  void clearSwitchNotice();

 signals:
  void tasksChanged();
  void taskChanged(nvr::client::screens::exporting::ExportTask* task);
  void switchNoticeChanged();

 private:
  net::RestClient* rest_;
  QNetworkAccessManager* nam_;
  int poll_ms_ = 1000;
  int resume_delay_ms_ = 5000;
  QList<ExportTask*> tasks_;
  QString switched_;
};

}  // namespace nvr::client::screens::exporting
