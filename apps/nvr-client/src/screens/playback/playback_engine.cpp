#include "screens/playback/playback_engine.h"

#include <algorithm>
#include <utility>

#include "common/media_types.h"
#include "media/media_connection.h"
#include "video/live_pipeline.h"

namespace nvr::client::screens::playback {

using State = TileStatus::State;

namespace {

// 서버가 카메라마다 붙이는 하위 stream_id — 0x80000000 + 부모 × 16 + 순번(클라이언트 번호와 겹치지 않는다)
uint32_t subStreamId(uint32_t parent, size_t index) {
  return 0x80000000u + parent * 16 + static_cast<uint32_t>(index);
}

QString codecLabel(const StreamInfo& info) {
  const QString codec = info.codec == nvr::Codec::H265   ? QStringLiteral("H.265")
                        : info.codec == nvr::Codec::H264 ? QStringLiteral("H.264")
                                                         : QStringLiteral("—");
  if (info.width <= 0 || info.height <= 0) return codec;
  return QStringLiteral("%1 · %2×%3").arg(codec).arg(info.width).arg(info.height);
}

bool sameDirection(double a, double b) { return (a < 0) == (b < 0); }

}  // namespace

QString tileStateId(State s) {
  switch (s) {
    case State::Empty: return QStringLiteral("empty");
    case State::Loading: return QStringLiteral("loading");
    case State::Playing: return QStringLiteral("playing");
    case State::Paused: return QStringLiteral("paused");
    case State::Gap: return QStringLiteral("gap");
    case State::Ended: return QStringLiteral("ended");
    case State::Error: return QStringLiteral("error");
    case State::NoPermission: return QStringLiteral("no_permission");
    case State::ServerPending: return QStringLiteral("server_pending");
  }
  return {};
}

PlaybackEngine::PlaybackEngine(EndpointFn endpoint, QObject* parent) : QObject(parent), endpoint_(std::move(endpoint)) {}

PlaybackEngine::~PlaybackEngine() { dropConnection(); }

video::LivePipeline* PlaybackEngine::pipeline(int index) const {
  return index >= 0 && index < tileCount() ? tiles_[static_cast<size_t>(index)].pipeline.get() : nullptr;
}

void PlaybackEngine::setCameras(const QStringList& cameras) {
  QStringList unique;
  for (const QString& c : cameras)
    if (!c.isEmpty() && !unique.contains(c)) unique << c;
  if (unique == cameras_) return;
  const bool was_open = isOpen();
  const bool was_playing = playing_;
  close();
  cameras_ = unique;
  rebuildTiles();
  if (was_open && !cameras_.isEmpty()) {
    open(position_);
    if (!was_playing) pause();
  }
}

void PlaybackEngine::setSync(bool sync) {
  if (sync_ == sync) return;
  sync_ = sync;
  if (!isOpen()) return;
  const bool was_playing = playing_;
  open(position_);
  if (!was_playing) pause();
}

void PlaybackEngine::setTarget(int index) {
  if (index < 0 || index >= tileCount() || index == target_) return;
  target_ = index;
  const TileStatus& s = tiles_[static_cast<size_t>(index)].status;
  if (!sync_) {
    // 동기 끔 — 배속 · 재생 표시를 고른 타일 것으로 맞춘다
    speed_ = s.speed;
    emit speedChanged(speed_);
    playing_ = tiles_[static_cast<size_t>(index)].playing;
    emit playingChanged(playing_);
  }
  if (s.position_us > 0) {
    position_ = s.position_us;
    emit positionChanged(position_);
  }
}

void PlaybackEngine::rebuildTiles() {
  tiles_.clear();
  tiles_.reserve(static_cast<size_t>(cameras_.size()));
  for (const QString& c : cameras_) {
    Tile t;
    t.camera = c;
    t.status.camera = c;
    t.status.speed = speed_;
    t.pipeline = std::make_unique<video::LivePipeline>(video::LivePipeline::Mode::Playback);
    tiles_.push_back(std::move(t));
  }
  // 디코더 스레드에서 오므로 큐 연결로 받는다. 파이프라인이 사라지면 연결도 끊긴다.
  for (int i = 0; i < tileCount(); ++i)
    connect(tiles_[static_cast<size_t>(i)].pipeline.get(), &video::LivePipeline::frameReady, this,
            [this, i] { onDecoded(i); }, Qt::QueuedConnection);
  if (target_ >= tileCount()) target_ = 0;
  emit tilesReset();
}

void PlaybackEngine::open(qint64 at_us) {
  close();
  if (tiles_.empty()) return;
  position_ = at_us;
  emit positionChanged(position_);
  playing_ = true;
  emit playingChanged(true);
  for (int i = 0; i < tileCount(); ++i) {
    tiles_[static_cast<size_t>(i)].playing = true;
    tiles_[static_cast<size_t>(i)].status.speed = speed_;
    tiles_[static_cast<size_t>(i)].status.next_us = -1;
    // seek 와 같다 — 요청 시각 전 프레임(앞 IDR 부터 오는 것)은 디코딩만 한다
    tiles_[static_cast<size_t>(i)].display_from_us = speed_ > 0 ? at_us : -1;
    setState(i, State::Loading);
  }
  if (conn_) return openStreams(at_us);
  pending_open_ = at_us;
  connectMedia();
}

void PlaybackEngine::close() {
  if (conn_)
    for (const Stream& s : streams_) conn_->close(s.id);
  streams_.clear();
  sub_tile_.clear();
  pending_open_.reset();
  for (int i = 0; i < tileCount(); ++i) {
    tiles_[static_cast<size_t>(i)].pipeline->reset();
    setState(i, State::Empty);
  }
}

void PlaybackEngine::connectMedia() {
  if (connecting_) return;
  connecting_ = true;
  const quint64 gen = ++gen_;
  QPointer<PlaybackEngine> self(this);
  endpoint_(tiles_.front().camera, [self, gen](std::optional<net::MediaEndpoint> ep, net::ApiError err) {
    if (!self || gen != self->gen_) return;
    self->connecting_ = false;
    std::vector<int> all;
    for (int i = 0; i < self->tileCount(); ++i) all.push_back(i);
    if (!ep) {
      self->pending_open_.reset();
      self->playing_ = false;
      emit self->playingChanged(false);
      if (err.http_status == 403) return self->setStateAll(all, State::NoPermission, err.message);
      if (err.http_status == 404 || err.http_status == 405 || err.http_status == 501)
        return self->setStateAll(all, State::ServerPending, err.message);
      return self->setStateAll(all, State::Error, err.message.isEmpty() ? QStringLiteral("서버에 연결하지 못했다") : err.message);
    }
    auto* c = new media::MediaConnection(self);
    self->conn_ = c;
    PlaybackEngine* e = self;
    connect(c, &media::MediaConnection::streamInfo, e, &PlaybackEngine::onStreamInfo);
    connect(c, &media::MediaConnection::playbackInfo, e, &PlaybackEngine::onPlaybackInfo);
    connect(c, &media::MediaConnection::frame, e, &PlaybackEngine::onFrame);
    connect(c, &media::MediaConnection::gap, e, &PlaybackEngine::onGap);
    connect(c, &media::MediaConnection::eos, e, &PlaybackEngine::onEos);
    connect(c, &media::MediaConnection::serverError, e, &PlaybackEngine::onError);
    connect(c, &media::MediaConnection::disconnected, e, &PlaybackEngine::onDisconnected);
    c->connectTo(ep->host, ep->port, media::MediaAuth{QString(), ep->token});
    // HELLO_OK 전에 보낸 OPEN 은 MediaConnection 이 대기열에 두었다 보낸다
    if (const auto at = std::exchange(self->pending_open_, std::nullopt)) {
      self->openStreams(*at);
      if (!self->playing_) self->control(QStringLiteral("pause"));
    }
  });
}

void PlaybackEngine::openStreams(qint64 at_us) {
  streams_.clear();
  sub_tile_.clear();
  auto add = [&](const std::vector<int>& tiles) {
    QStringList cams;
    for (int i : tiles) cams << tiles_[static_cast<size_t>(i)].camera;
    Stream s{conn_->openPlayback(cams, at_us, speed_), tiles};
    for (size_t k = 0; k < tiles.size(); ++k) sub_tile_[subStreamId(s.id, k)] = tiles[k];
    if (tiles.size() == 1) sub_tile_[s.id] = tiles[0];
    streams_.push_back(std::move(s));
  };
  if (sync_) {
    std::vector<int> all;
    for (int i = 0; i < tileCount(); ++i) all.push_back(i);
    add(all);
  } else {
    for (int i = 0; i < tileCount(); ++i) add({i});
  }
}

std::vector<const PlaybackEngine::Stream*> PlaybackEngine::controlled() const {
  std::vector<const Stream*> out;
  for (const Stream& s : streams_)
    if (sync_ || std::find(s.tiles.begin(), s.tiles.end(), target_) != s.tiles.end()) out.push_back(&s);
  return out;
}

std::vector<int> PlaybackEngine::controlledTiles() const {
  std::vector<int> out;
  for (const Stream* s : controlled()) out.insert(out.end(), s->tiles.begin(), s->tiles.end());
  return out;
}

const PlaybackEngine::Stream* PlaybackEngine::streamOf(uint32_t id) const {
  for (const Stream& s : streams_)
    if (s.id == id) return &s;
  return nullptr;
}

int PlaybackEngine::tileOfCamera(const QString& camera) const { return static_cast<int>(cameras_.indexOf(camera)); }

int PlaybackEngine::tileOfStream(uint32_t id) const {
  auto it = sub_tile_.find(id);
  return it != sub_tile_.end() ? it->second : -1;
}

void PlaybackEngine::setState(int index, State s, const QString& message) {
  TileStatus& st = tiles_[static_cast<size_t>(index)].status;
  if (st.state == s && st.message == message) return;
  st.state = s;
  st.message = message;
  emit tileChanged(index);
}

void PlaybackEngine::setStateAll(const std::vector<int>& tiles, State s, const QString& message) {
  for (int i : tiles) setState(i, s, message);
}

void PlaybackEngine::control(const QString& op) {
  last_op_ = op;
  if (!conn_) return;
  for (const Stream* s : controlled()) {
    if (op == QLatin1String("play")) conn_->play(s->id);
    else if (op == QLatin1String("pause")) conn_->pause(s->id);
  }
}

void PlaybackEngine::play() {
  if (tiles_.empty()) return;
  if (!isOpen()) return open(position_);
  if (streams_.empty()) for (Tile& t : tiles_) t.playing = true;
  control(QStringLiteral("play"));
  playing_ = true;
  emit playingChanged(true);
  for (int i : controlledTiles()) {
    tiles_[static_cast<size_t>(i)].playing = true;
    if (status(i).state == State::Paused) setState(i, State::Playing);
  }
}

void PlaybackEngine::pause() {
  if (!isOpen()) return;
  if (streams_.empty()) for (Tile& t : tiles_) t.playing = false;
  control(QStringLiteral("pause"));
  playing_ = false;
  emit playingChanged(false);
  for (int i : controlledTiles()) {
    tiles_[static_cast<size_t>(i)].playing = false;
    if (status(i).state == State::Playing) setState(i, State::Paused);
  }
}

void PlaybackEngine::togglePlay() { playing_ ? pause() : play(); }

void PlaybackEngine::seek(qint64 at_us) {
  if (tiles_.empty()) return;
  if (!isOpen()) return open(at_us);
  last_op_ = QStringLiteral("seek");
  if (pending_open_) pending_open_ = at_us;
  for (const Stream* s : controlled()) conn_->seek(s->id, at_us);
  position_ = at_us;
  emit positionChanged(at_us);
  for (int i : controlledTiles()) {
    Tile& t = tiles_[static_cast<size_t>(i)];
    t.pipeline->reset();
    t.display_from_us = t.status.speed > 0 ? at_us : -1;
    t.status.next_us = -1;
    setState(i, State::Loading);
  }
}

void PlaybackEngine::setSpeed(double speed) {
  if (speed == 0 || speed == speed_) return;
  speed_ = speed;
  emit speedChanged(speed);
  if (streams_.empty()) {
    // 아직 열지 않았거나 연결 중 — 열 때 이 배속으로 연다
    for (Tile& t : tiles_) t.status.speed = speed;
    return;
  }
  last_op_ = QStringLiteral("speed");
  for (const Stream* s : controlled()) conn_->setSpeed(s->id, speed);
  for (int i : controlledTiles()) {
    Tile& t = tiles_[static_cast<size_t>(i)];
    // 방향이 바뀌면 거꾸로 쌓인 프레임을 버리고 표시 하한도 푼다
    if (!sameDirection(t.status.speed, speed)) {
      t.pipeline->reset();
      t.display_from_us = -1;
    }
    t.status.speed = speed;
    emit tileChanged(i);
  }
}

void PlaybackEngine::step(int dir) {
  if (streams_.empty()) return;
  if (playing_) pause();
  last_op_ = QStringLiteral("step");
  for (const Stream* s : controlled()) conn_->step(s->id, dir);
  if (dir < 0)
    for (int i : controlledTiles()) tiles_[static_cast<size_t>(i)].display_from_us = -1;
}

void PlaybackEngine::onStreamInfo(const StreamInfo& info) {
  const int i = tileOfStream(info.stream_id);
  if (i < 0) return;
  Tile& t = tiles_[static_cast<size_t>(i)];
  t.pipeline->setStreamInfo(info);
  t.status.codec = codecLabel(info);
  emit tileChanged(i);
}

void PlaybackEngine::onPlaybackInfo(uint32_t id, uint32_t /*parent*/, qint64 display_from_us) {
  const int i = tileOfStream(id);
  if (i >= 0 && display_from_us >= 0) tiles_[static_cast<size_t>(i)].display_from_us = display_from_us;
}

void PlaybackEngine::onFrame(EncodedFrame f) {
  const int i = tileOfStream(f.stream_id);
  if (i < 0) return;
  Tile& t = tiles_[static_cast<size_t>(i)];
  // 역재생: GOP 안은 정방향 순서로 오므로 I-frame 만 넣어 거꾸로 가는 화면을 만든다
  if (t.status.speed < 0 && !f.key) return;
  if (t.display_from_us >= 0 && f.ts_us < t.display_from_us) f.catch_up = true;
  t.pipeline->pushFrame(f);
  const State s = t.status.state;
  if (s == State::Loading || s == State::Gap || s == State::Ended) setState(i, t.playing ? State::Playing : State::Paused);
}

void PlaybackEngine::onGap(uint32_t id, qint64 /*from_us*/, qint64 next_us) {
  std::vector<int> tiles;
  if (const Stream* s = streamOf(id)) tiles = s->tiles;
  else if (const int i = tileOfStream(id); i >= 0) tiles = {i};
  for (int i : tiles) {
    TileStatus& st = tiles_[static_cast<size_t>(i)].status;
    st.next_us = next_us;
    if (st.state == State::Gap) emit tileChanged(i);
    setState(i, State::Gap);
  }
}

void PlaybackEngine::onEos(uint32_t id) {
  if (const Stream* s = streamOf(id)) return setStateAll(s->tiles, State::Ended);
  if (const int i = tileOfStream(id); i >= 0) setState(i, State::Ended);
}

void PlaybackEngine::onError(const QString& code, const QString& message, uint32_t id) {
  if (media::MediaConnection::isUnsupportedOp(code, message)) return emit commandUnsupported(last_op_);
  // 세션 잠금 알림(R8.6) — 연결은 그대로고 서버가 재생을 멈췄다. 풀려 프레임이 다시 오면 Playing 으로 돌아간다(onFrame).
  if (code == QLatin1String("session_locked") && id == 0 && conn_ && conn_->isReady()) {
    for (int i = 0; i < tileCount(); ++i)
      if (tiles_[static_cast<size_t>(i)].status.state == State::Playing) setState(i, State::Loading, message);
    return;
  }
  std::vector<int> tiles;
  if (const Stream* s = streamOf(id)) tiles = s->tiles;
  else if (const int i = tileOfStream(id); i >= 0) tiles = {i};
  else if (id == 0)
    for (int i = 0; i < tileCount(); ++i) tiles.push_back(i);
  if (tiles.empty()) return;  // 닫은 스트림의 늦은 오류
  if (code == QLatin1String("forbidden") || code == QLatin1String("revoked") || code == QLatin1String("unauthorized"))
    return setStateAll(tiles, State::NoPermission, message);
  setStateAll(tiles, State::Error, message.isEmpty() ? code : message);
}

void PlaybackEngine::onDisconnected(const QString& reason) {
  dropConnection();
  streams_.clear();
  sub_tile_.clear();
  playing_ = false;
  emit playingChanged(false);
  for (int i = 0; i < tileCount(); ++i) setState(i, State::Error, QStringLiteral("연결 끊김 · %1").arg(reason));
}

void PlaybackEngine::onDecoded(int index) {
  if (index >= tileCount()) return;
  auto frame = tiles_[static_cast<size_t>(index)].pipeline->slot()->latest();
  if (!frame) return;
  TileStatus& st = tiles_[static_cast<size_t>(index)].status;
  if (st.position_us == frame->ts_us) return;
  st.position_us = frame->ts_us;
  emit tileChanged(index);
  if (index == target_) {
    position_ = frame->ts_us;
    emit positionChanged(position_);
  }
}

void PlaybackEngine::dropConnection() {
  ++gen_;
  connecting_ = false;
  if (!conn_) return;
  conn_->disconnect(this);
  conn_->disconnectFromServer();
  conn_->deleteLater();
  conn_ = nullptr;
}

}  // namespace nvr::client::screens::playback
