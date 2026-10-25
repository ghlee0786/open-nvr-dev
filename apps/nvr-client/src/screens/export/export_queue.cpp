#include "screens/export/export_queue.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>

#include "net/rest_client.h"
#include "net/tls_trust.h"
#include "ui/kit/feature_probe.h"

namespace nvr::client::screens::exporting {

using nlohmann::json;
using ui::kit::Probe;

namespace {

QString sha256Of(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return {};
  QCryptographicHash h(QCryptographicHash::Sha256);
  h.addData(&f);
  return QString::fromLatin1(h.result().toHex());
}

QString apiError(const net::ApiResult& r, const QString& what) {
  switch (ui::kit::classifyProbe(r)) {
    case Probe::ServerPending: return QStringLiteral("서버 준비 중 — %1").arg(what);
    case Probe::NoPermission: return QStringLiteral("권한: EXPORT 필요");
    default: break;
  }
  if (r.status == 429) return QStringLiteral("동시 작업은 사용자당 %1개까지입니다 — 앞 작업이 끝나면 다시 시도").arg(kMaxActivePerUser);
  return r.error.message.isEmpty() ? QStringLiteral("서버 오류 %1").arg(r.status) : r.error.message;
}

qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

}  // namespace

ExportTask::ExportTask(net::RestClient* rest, QNetworkAccessManager* nam, ExportRequest request, QString folder, int poll_ms,
                       QObject* parent)
    : QObject(parent), rest_(rest), nam_(nam), request_(std::move(request)), folder_(std::move(folder)), poll_ms_(poll_ms) {
  poll_timer_ = new QTimer(this);
  poll_timer_->setSingleShot(true);
  connect(poll_timer_, &QTimer::timeout, this, &ExportTask::poll);
  resume_timer_ = new QTimer(this);
  resume_timer_->setSingleShot(true);
  connect(resume_timer_, &QTimer::timeout, this, &ExportTask::resumeNow);
}

void ExportTask::setPhase(Phase p) {
  phase_ = p;
  emit changed();
}

void ExportTask::start() {
  if (!rest_) return fail(QStringLiteral("서버에 연결되어 있지 않습니다"));
  const quint64 gen = ++gen_;
  job_ = {};
  error_.clear();
  verified_.clear();
  setPhase(Phase::Submitting);
  QPointer<ExportTask> self(this);
  rest_->post(kExports, requestBody(request_), [self, gen](net::ApiResult r) {
    if (!self || gen != self->gen_) return;
    if (self->phase_ == Phase::Cancelled) {
      // 보내는 중에 취소했다 — 서버가 만든 작업도 지운다
      const QString id = r.ok ? jobFromJson(r.body).id : QString();
      if (!id.isEmpty() && self->rest_) self->rest_->del(QStringLiteral("%1/%2").arg(kExports, id), [](net::ApiResult) {});
      return;
    }
    if (!r.ok) return self->fail(apiError(r, QStringLiteral("POST %1").arg(kExports)));
    self->job_ = jobFromJson(r.body);
    if (self->job_.id.isEmpty()) return self->fail(QStringLiteral("서버가 작업 id 를 주지 않았습니다"));
    self->apply(self->job_);
    self->poll();
  });
}

void ExportTask::schedulePoll() {
  if (!finished() && !poll_timer_->isActive()) poll_timer_->start(poll_ms_);
}

void ExportTask::poll() {
  if (!rest_ || job_.id.isEmpty() || finished()) return;
  const quint64 gen = gen_;
  QPointer<ExportTask> self(this);
  rest_->get(QStringLiteral("%1/%2").arg(kExports, job_.id), [self, gen](net::ApiResult r) {
    if (!self || gen != self->gen_ || self->finished()) return;
    if (r.ok) {
      self->apply(jobFromJson(r.body));
    } else if (r.status == 404) {
      return self->fail(QStringLiteral("서버에 작업이 없습니다(만료 · 삭제)"));
    }
    // 연결 실패 · 일시 오류는 다음 주기에 다시 묻는다(노드 전환 중이면 세션이 다시 붙은 뒤 이어진다)
    self->schedulePoll();
  });
}

void ExportTask::apply(const ExportJob& j) {
  const QString id = job_.id;
  job_ = j;
  if (job_.id.isEmpty()) job_.id = id;
  if (j.state == QLatin1String("awaiting_approval")) approval_ = true;
  if (j.state == QLatin1String("failed") || j.state == QLatin1String("rejected") || j.state == QLatin1String("expired") ||
      j.state == QLatin1String("cancelled")) {
    dropReply();
    const QString why = j.state == QLatin1String("rejected") ? QStringLiteral("반려됨")
                        : j.state == QLatin1String("expired") ? QStringLiteral("서버 보관 24시간이 지났습니다")
                        : j.state == QLatin1String("cancelled") ? QStringLiteral("다른 곳에서 취소됨")
                                                                 : QStringLiteral("서버가 만들지 못했습니다");
    return fail(j.error.isEmpty() ? why : QStringLiteral("%1 — %2").arg(why, j.error));
  }
  if (phase_ == Phase::Submitting) phase_ = Phase::Waiting;
  emit changed();
  downloadNext();
  schedulePoll();
}

void ExportTask::downloadNext() {
  if (phase_ == Phase::Paused || phase_ == Phase::NodeSwitch || phase_ == Phase::Interrupted || finished() || reply_) return;
  const bool server_done = job_.state == QLatin1String("ready") || job_.state == QLatin1String("partial");
  if (folder_.isEmpty()) {
    // 저장 위치 없이 맡긴 작업(서버에서 만들기만) — 서버가 끝내면 끝
    if (server_done) setPhase(Phase::Done);
    return;
  }
  for (const ExportFile& f : job_.files)
    if (f.ready && !verified_.contains(f.n)) return startFile(f);
  if (server_done) {
    poll_timer_->stop();
    setPhase(Phase::Done);
  } else if (phase_ == Phase::Downloading) {
    setPhase(Phase::Waiting);
  }
}

QString ExportTask::partPath(const ExportFile& f) const { return finalPath(f) + QStringLiteral(".part"); }

QString ExportTask::finalPath(const ExportFile& f) const {
  const QString name = f.name.isEmpty() ? QStringLiteral("%1_%2.bin").arg(job_.id).arg(f.n) : QFileInfo(f.name).fileName();
  return QDir(folder_).filePath(name);
}

void ExportTask::startFile(const ExportFile& f) {
  if (!QDir().mkpath(folder_)) return fail(QStringLiteral("저장 위치를 만들 수 없습니다 — %1").arg(folder_));
  out_.setFileName(partPath(f));
  if (!out_.open(QIODevice::ReadWrite)) return fail(QStringLiteral("파일을 쓸 수 없습니다 — %1").arg(out_.fileName()));
  current_ = f.n;
  current_bytes_ = out_.size();
  out_.seek(current_bytes_);
  resumed_ = current_bytes_ > 0;

  const QUrl base = rest_->baseUrl();
  QNetworkRequest req(QUrl(base.toString() + QStringLiteral("%1/%2/files/%3").arg(kExports, job_.id).arg(f.n)));
  if (base.scheme() == QLatin1String("https")) req.setSslConfiguration(net::TlsTrust::instance().configuration());
  if (!rest_->token().isEmpty()) req.setRawHeader("Authorization", "Bearer " + rest_->token().toUtf8());
  if (current_bytes_ > 0) {
    req.setRawHeader("Range", "bytes=" + QByteArray::number(current_bytes_) + "-");
    // 파일이 바뀌었으면(ETag 다름) 서버는 200 으로 처음부터 준다 — 그때는 .part 를 비우고 다시 쓴다
    if (!f.sha256.isEmpty()) req.setRawHeader("If-Range", "\"" + f.sha256.toLatin1() + "\"");
  }
  QNetworkReply* reply = nam_->get(req);
  net::TlsTrust::instance().attach(reply);
  reply_ = reply;
  speed_mark_ms_ = nowMs();
  speed_mark_bytes_ = receivedBytes();
  setPhase(Phase::Downloading);

  // readyRead 와 finished(짧은 응답은 readyRead 없이 끝날 수 있다) 모두 이것으로 쓴다
  auto first = std::make_shared<bool>(true);
  auto consume = [this, reply, first] {
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status < 200 || status >= 300) return;  // 오류 본문은 쓰지 않는다
    if (*first) {
      *first = false;
      if (status == 200 && current_bytes_ > 0) {
        out_.resize(0);
        out_.seek(0);
        current_bytes_ = 0;
        resumed_ = false;
      }
    }
    const QByteArray chunk = reply->readAll();
    if (chunk.isEmpty()) return;
    out_.write(chunk);
    current_bytes_ += chunk.size();
    const qint64 t = nowMs();
    if (t - speed_mark_ms_ >= 500) {
      const double inst = (receivedBytes() - speed_mark_bytes_) * 1000.0 / (t - speed_mark_ms_);
      speed_ = speed_ <= 0 ? inst : speed_ * 0.6 + inst * 0.4;
      speed_mark_ms_ = t;
      speed_mark_bytes_ = receivedBytes();
    }
    emit changed();
  };
  connect(reply, &QNetworkReply::readyRead, this, [this, reply, consume] {
    if (reply == reply_) consume();
  });
  const ExportFile file = f;
  connect(reply, &QNetworkReply::finished, this, [this, reply, file, consume] {
    reply->deleteLater();
    if (reply != reply_) return;
    if (phase_ == Phase::Downloading) consume();
    reply_ = nullptr;
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    out_.close();
    if (phase_ == Phase::Paused || phase_ == Phase::NodeSwitch || phase_ == Phase::Cancelled) return emit changed();
    if (reply->error() != QNetworkReply::NoError || status < 200 || status >= 300) {
      if (status == 404 || status == 410) return fail(QStringLiteral("서버에 파일이 없습니다(만료 · 삭제)"));
      if (status == 403) return fail(QStringLiteral("권한: EXPORT 필요"));
      // 연결이 끊김(HTTP 응답 없음) — 받은 만큼은 .part 에 두고 잠시 뒤 Range 로 이어받는다
      if (!status && reply->error() != QNetworkReply::OperationCanceledError) return interrupt();
      return fail(QStringLiteral("받기 실패 — %1").arg(status ? QStringLiteral("HTTP %1").arg(status) : reply->errorString()));
    }
    finishFile(file);
  });
}

void ExportTask::finishFile(const ExportFile& f) {
  const QString part = partPath(f), dest = finalPath(f);
  const QString got = sha256Of(part);
  if (!f.sha256.isEmpty() && got != f.sha256) {
    QFile::remove(part);
    return fail(QStringLiteral("무결성 불일치 — %1 의 SHA-256 이 목록과 다릅니다(파일을 지웠습니다)").arg(QFileInfo(dest).fileName()));
  }
  QFile::remove(dest);
  if (!QFile::rename(part, dest)) return fail(QStringLiteral("파일 이름을 바꿀 수 없습니다 — %1").arg(dest));
  verified_.insert(f.n);
  current_ = -1;
  current_bytes_ = 0;
  resumed_ = false;
  emit changed();
  downloadNext();
}

void ExportTask::dropReply() {
  // abort 의 finished 가 늦게 올 수 있어 먼저 떼어 낸다 — 그래야 곧바로 이어 받는 새 요청이 막히지 않는다.
  // 받은 만큼은 .part 에 남겨 Range 로 이어받는다.
  if (QNetworkReply* r = reply_.data()) {
    reply_ = nullptr;
    r->disconnect(this);
    r->abort();
    r->deleteLater();
  }
  out_.close();
}

void ExportTask::fail(const QString& why) {
  poll_timer_->stop();
  // 실패 전에 보낸 상태 조회가 다시 시도 뒤에 도착하면 옛 목록(옛 sha256)으로 받게 된다 — 그 답은 버린다
  ++gen_;
  error_ = why;
  setPhase(Phase::Failed);
}

void ExportTask::interrupt() {
  setPhase(Phase::Interrupted);
  resume_timer_->start(resume_delay_ms_);
}

void ExportTask::resumeNow() {
  if (phase_ != Phase::Interrupted) return;
  resume_timer_->stop();
  setPhase(Phase::Waiting);
  downloadNext();
  poll();
}

void ExportTask::pause() {
  if (finished() || phase_ == Phase::Paused) return;
  resume_timer_->stop();
  setPhase(Phase::Paused);
  dropReply();
}

void ExportTask::resume() {
  if (phase_ != Phase::Paused && phase_ != Phase::NodeSwitch) return;
  setPhase(Phase::Waiting);
  downloadNext();
  poll();
}

void ExportTask::cancel() {
  if (phase_ == Phase::Cancelled) return;
  poll_timer_->stop();
  resume_timer_->stop();
  const bool server_running = !job_.id.isEmpty() && !isFinal(job_.state);
  setPhase(Phase::Cancelled);
  dropReply();  // .part 를 닫는다 — Windows 는 열린 파일을 지우지 못한다
  if (current_ >= 0)
    for (const ExportFile& f : job_.files)
      if (f.n == current_) QFile::remove(partPath(f));
  if (server_running && rest_) rest_->del(QStringLiteral("%1/%2").arg(kExports, job_.id), [](net::ApiResult) {});
}

void ExportTask::retry() {
  if (phase_ != Phase::Failed) return;
  // 서버 작업이 살아 있고(만들었거나 만드는 중) 받기만 실패했으면 이어받는다
  // 목록(sha256 · ready)을 새로 받은 뒤에 받는다 — 서버가 파일을 다시 만들었을 수 있다
  if (!job_.id.isEmpty() && (isActive(job_.state) || job_.state == QLatin1String("ready") || job_.state == QLatin1String("partial"))) {
    error_.clear();
    setPhase(Phase::Waiting);
    return poll();
  }
  start();
}

void ExportTask::nodeSwitched(const QString& node) {
  node_ = node;
  if (finished()) return;
  if (phase_ == Phase::Downloading || phase_ == Phase::Interrupted) {
    resume_timer_->stop();
    setPhase(Phase::NodeSwitch);
    dropReply();
    recalculate();
  } else {
    emit changed();
  }
}

void ExportTask::confirmNodeSwitch() {
  if (phase_ != Phase::NodeSwitch) return;
  QList<Range> on, off;
  for (const Recalc& r : recalc_) (r.on_node ? on : off) << r.range;
  // 남은 것이 다 새 노드에 있거나, 다시 계산 전 · 실패면(단추 글이 "확인 · 이어받기") 같은 작업을 이어받는다
  if (recalc_busy_ || off.isEmpty()) return resume();
  if (on.isEmpty()) {
    error_ = QStringLiteral("%1 에 남은 구간이 없습니다 — 이전 노드가 돌아온 뒤 [다시 시도]").arg(node_.isEmpty() ? QStringLiteral("새 노드") : node_);
    left_out_ = off;
    poll_timer_->stop();
    ++gen_;
    return setPhase(Phase::Failed);
  }
  // 받다 만 .part 는 새 작업의 같은 이름 파일과 섞이지 않게 지우고, 검증한 파일은 남긴다(폴더 열기 · 경로 목록에 그대로)
  if (current_ >= 0)
    for (const ExportFile& f : job_.files)
      if (f.n == current_) QFile::remove(partPath(f));
  prior_paths_ += savedPaths();
  prior_paths_.removeDuplicates();
  current_ = -1;
  current_bytes_ = 0;
  resumed_ = false;
  if (!job_.id.isEmpty() && !isFinal(job_.state) && rest_)
    rest_->del(QStringLiteral("%1/%2").arg(kExports, job_.id), [](net::ApiResult) {});
  request_.from_us = on.first().first;
  request_.to_us = on.last().second;
  // 새 구간 안에 낀 다른 노드 구간은 서버가 빼고 excluded(other_node)로 알린다 — 알림에는 모두 적는다
  left_out_ = off;
  requeued_ = true;
  recalc_.clear();
  start();
}

qint64 ExportTask::remainingFromUs() const {
  qint64 from = request_.from_us;
  for (const ExportFile& f : job_.files)
    if (verified_.contains(f.n) && f.to_us > from) from = f.to_us;
  return std::min(from, request_.to_us);
}

void ExportTask::recalculate() {
  recalc_.clear();
  const qint64 from = remainingFromUs(), to = request_.to_us;
  if (!rest_ || to <= from) return;
  recalc_busy_ = true;
  emit changed();
  QPointer<ExportTask> self(this);
  rest_->post(kExports + QStringLiteral("/estimate"), estimateBody(request_.cameras, from, to, request_.stream),
              [self, from, to](net::ApiResult r) {
                if (!self) return;
                self->recalc_busy_ = false;
                QList<Range> away;
                if (r.ok)
                  for (const CameraEstimate& c : estimateFromJson(r.body).cameras)
                    for (const Range& g : c.other_node) away << Range{std::max(g.first, from), std::min(g.second, to)};
                std::sort(away.begin(), away.end());
                qint64 cursor = from;
                for (const Range& g : away) {
                  if (g.second <= cursor) continue;
                  if (g.first > cursor) self->recalc_ << Recalc{{cursor, g.first}, true};
                  self->recalc_ << Recalc{{std::max(cursor, g.first), g.second}, false};
                  cursor = g.second;
                }
                if (r.ok && cursor < to) self->recalc_ << Recalc{{cursor, to}, true};
                emit self->changed();
              });
}

qint64 ExportTask::receivedBytes() const {
  qint64 b = 0;
  for (const ExportFile& f : job_.files)
    if (verified_.contains(f.n)) b += f.bytes;
  return b + (current_ >= 0 ? current_bytes_ : 0);
}

qint64 ExportTask::totalBytes() const {
  qint64 b = 0;
  for (const ExportFile& f : job_.files) b += f.bytes;
  return b;
}

int ExportTask::etaSeconds() const {
  const qint64 left = totalBytes() - receivedBytes();
  if (speed_ <= 0 || left <= 0 || phase_ != Phase::Downloading) return -1;
  return static_cast<int>(std::ceil(left / speed_));
}

QString ExportTask::label() const {
  switch (phase_) {
    case Phase::Submitting: return QStringLiteral("… 요청 중");
    case Phase::Waiting: return stateLabel(job_.state, job_.progress);
    case Phase::Downloading: return resumed_ ? QStringLiteral("↻ 이어받기") : QStringLiteral("▼ 받는 중");
    case Phase::Paused: return QStringLiteral("‖ 일시정지");
    case Phase::NodeSwitch: return QStringLiteral("⇄ 노드 전환");
    case Phase::Interrupted: return QStringLiteral("↻ 이어받기");
    case Phase::Done:
      if (folder_.isEmpty()) return stateLabel(job_.state);
      return job_.state == QLatin1String("partial") ? QStringLiteral("▲ 일부 검증 완료(SHA-256)") : QStringLiteral("✓ 검증 완료(SHA-256)");
    case Phase::Failed: return QStringLiteral("✕ 실패");
    case Phase::Cancelled: return QStringLiteral("✕ 취소됨");
  }
  return {};
}

QString ExportTask::title() const {
  const QString cams = request_.cameras.size() == 1 ? request_.cameras.first()
                                                    : QStringLiteral("카메라 %1대").arg(request_.cameras.size());
  return QStringLiteral("%1 · %2").arg(cams, request_.format == Format::NvbPlayer ? QStringLiteral("원본") : QStringLiteral("MP4"));
}

QStringList ExportTask::savedPaths() const {
  QStringList out = prior_paths_;
  for (const ExportFile& f : job_.files)
    if (verified_.contains(f.n)) out << finalPath(f);
  return out;
}

ExportQueue::ExportQueue(net::RestClient* rest, QObject* parent)
    : QObject(parent), rest_(rest), nam_(new QNetworkAccessManager(this)) {}

ExportTask* ExportQueue::add(const ExportRequest& request, const QString& folder) {
  auto* t = new ExportTask(rest_, nam_, request, folder, poll_ms_, this);
  t->setResumeDelayMs(resume_delay_ms_);
  connect(t, &ExportTask::changed, this, [this, t] { emit taskChanged(t); });
  tasks_.prepend(t);
  emit tasksChanged();
  t->start();
  return t;
}

void ExportQueue::remove(ExportTask* task) {
  if (!tasks_.removeOne(task)) return;
  if (!task->finished()) task->cancel();
  task->deleteLater();
  emit tasksChanged();
}

int ExportQueue::activeCount() const {
  return static_cast<int>(std::count_if(tasks_.begin(), tasks_.end(), [](const ExportTask* t) { return !t->finished(); }));
}

void ExportQueue::nodeSwitched(const QString& node) {
  switched_ = node;
  for (ExportTask* t : tasks_) t->nodeSwitched(node);
  emit switchNoticeChanged();
}

void ExportQueue::clearSwitchNotice() {
  switched_.clear();
  emit switchNoticeChanged();
}

}  // namespace nvr::client::screens::exporting
