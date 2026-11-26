#include "screens/alarm/alarm_replay.h"

#include <QUrl>

#include "media/media_connection.h"
#include "screens/alarm/alarm_logic.h"
#include "video/live_pipeline.h"

namespace nvr::client::screens::alarm {

AlarmReplay::AlarmReplay(EndpointFn endpoint, QObject* parent)
    : QObject(parent), endpoint_(std::move(endpoint)),
      pipeline_(std::make_unique<video::LivePipeline>(video::LivePipeline::Mode::Playback)) {}

AlarmReplay::~AlarmReplay() {
  blockSignals(true);  // 부모(콘솔)가 지워지는 중일 수 있다 — 상태 신호를 내지 않는다
  stop();
}

AlarmReplay::EndpointFn AlarmReplay::sessionEndpoint(net::SessionManager* session) {
  if (!session) return {};
  QPointer<net::SessionManager> s(session);
  return [s](const QString& camera, const QString& event_id, qint64 from_us, qint64 to_us, EndpointDone done) {
    if (!s) return done(std::nullopt, {0, QStringLiteral("offline"), QStringLiteral("세션 없음")});
    auto playback = [s, camera, from_us, to_us, done] {
      if (!s) return done(std::nullopt, {0, QStringLiteral("offline"), QStringLiteral("세션 없음")});
      s->fetchMediaEndpoint(camera, QStringLiteral("playback"), from_us, to_us, done);
    };
    if (event_id.isEmpty()) return playback();
    // mode=alarm_replay&event=<id> — 서버가 그 알람 구간만 담은 티켓을 준다(PLAYBACK 없는 EVENT 사용자도)
    const QString mode = QStringLiteral("alarm_replay&event=%1").arg(QString::fromLatin1(QUrl::toPercentEncoding(event_id)));
    s->fetchMediaEndpoint(camera, mode, from_us, to_us, [playback, done](std::optional<net::MediaEndpoint> ep, net::ApiError err) {
      // 서버가 alarm_replay 를 모르면(400 · 422) 일반 재생으로
      if (!ep && (err.http_status == 400 || err.http_status == 422)) return playback();
      done(ep, err);
    });
  };
}

QString AlarmReplay::message() const {
  switch (state_) {
    case State::Idle: return QStringLiteral("영상 없음");
    case State::Connecting: return QStringLiteral("재생 준비 중…");
    case State::Playing: return {};
    case State::NoRecording: return QStringLiteral("이 구간 녹화 없음");
    case State::NoPermission: return QStringLiteral("권한 없음 — 이 알람 구간을 볼 수 없습니다");
    case State::ServerPending: return QStringLiteral("서버 준비 중 — 알람 반복 재생(media-endpoint mode=alarm_replay)");
    case State::Error: return message_.isEmpty() ? QStringLiteral("재생하지 못했습니다") : message_;
  }
  return {};
}

void AlarmReplay::setState(State s, const QString& message) {
  if (state_ == s && message_ == message) return;
  state_ = s;
  message_ = message;
  emit stateChanged();
}

void AlarmReplay::start(const QString& camera, const QString& event_id, qint64 opened_us) {
  if (camera == camera_ && event_id == event_ && opened_us == opened_us_ && state_ != State::Idle) return;
  stop();
  camera_ = camera;
  event_ = event_id;
  opened_us_ = opened_us;
  std::tie(from_us_, to_us_) = replayWindow(opened_us);
  if (camera.isEmpty()) return;
  if (!endpoint_) return setState(State::Error, QStringLiteral("재생 연결 없음"));
  setState(State::Connecting);
  const quint64 gen = ++gen_;
  QPointer<AlarmReplay> self(this);
  endpoint_(camera, event_id, from_us_, to_us_, [self, gen](std::optional<net::MediaEndpoint> ep, net::ApiError err) {
    if (!self || gen != self->gen_) return;
    if (!ep) {
      if (err.http_status == 403) return self->setState(State::NoPermission);
      if (err.http_status == 404 || err.http_status == 405 || err.http_status == 501) return self->setState(State::ServerPending);
      return self->setState(State::Error, err.message);
    }
    // 서버가 구간을 주면 그 끝까지(최대 60초)
    if (ep->to_us > 0) self->to_us_ = replayWindow(self->opened_us_, ep->to_us).second;
    auto* c = new media::MediaConnection(self);
    self->conn_ = c;
    AlarmReplay* r = self;
    connect(c, &media::MediaConnection::streamInfo, r, [r](const StreamInfo& info) { r->pipeline_->setStreamInfo(info); });
    connect(c, &media::MediaConnection::frame, r, [r](EncodedFrame f) {
      if (f.ts_us >= r->to_us_) {
        if (!r->seeking_) r->loop(false);  // 구간 끝 — 처음으로
        return;
      }
      r->seeking_ = false;
      if (f.ts_us < r->from_us_) f.catch_up = true;  // seek 앞쪽 GOP 는 디코딩만
      r->pipeline_->pushFrame(f);
      ++r->frames_;
      r->setState(State::Playing);
    });
    connect(c, &media::MediaConnection::gap, r, [r](uint32_t, qint64, qint64 next_us) {
      if (next_us < 0 || next_us >= r->to_us_) r->frames_ > 0 ? r->loop(true) : r->setState(State::NoRecording);
    });
    connect(c, &media::MediaConnection::eos, r, [r](uint32_t) { r->frames_ > 0 ? r->loop(true) : r->setState(State::NoRecording); });
    connect(c, &media::MediaConnection::serverError, r, [r, c](const QString& code, const QString& message, uint32_t id) {
      // 세션 잠금 알림(R8.6) — 연결은 그대로고 풀리면 서버가 이어 보낸다
      if (code == QLatin1String("session_locked") && id == 0 && c->isReady()) return;
      if (code == QLatin1String("forbidden") || code == QLatin1String("unauthorized") || code == QLatin1String("playback_limit"))
        return r->setState(State::NoPermission);
      if (code == QLatin1String("not_found")) return r->setState(State::NoRecording);
      r->setState(State::Error, message.isEmpty() ? code : message);
    });
    connect(c, &media::MediaConnection::disconnected, r,
            [r](const QString&) { r->setState(State::Error, QStringLiteral("재생 연결이 끊겼습니다")); });
    c->connectTo(ep->host, ep->port, media::MediaAuth{ep->ticket, ep->token});
    self->open();
  });
}

void AlarmReplay::open() {
  if (!conn_) return;
  frames_ = 0;
  seeking_ = false;
  stream_ = conn_->openPlayback({camera_}, from_us_, 1.0);
}

void AlarmReplay::loop(bool reopen) {
  if (!conn_) return;
  ++loops_;
  pipeline_->reset();
  if (reopen) {
    // 스트림이 끝났다(EOS · 끝 GAP) — 같은 연결에서 다시 연다
    conn_->close(stream_);
    open();
    return;
  }
  seeking_ = true;
  conn_->seek(stream_, from_us_);
}

void AlarmReplay::stop() {
  ++gen_;
  if (conn_) {
    conn_->disconnect(this);
    conn_->disconnectFromServer();
    conn_->deleteLater();
    conn_ = nullptr;
  }
  stream_ = 0;
  frames_ = 0;
  seeking_ = false;
  if (pipeline_) pipeline_->reset();
  camera_.clear();
  event_.clear();
  opened_us_ = 0;
  setState(State::Idle);
}

}  // namespace nvr::client::screens::alarm
