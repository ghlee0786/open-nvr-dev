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

// 노드 경계 몇 초 전에 다음 노드에 미리 연결하나(PRD R19.7)
constexpr qint64 kPreconnectUs = 5'000'000;

// 그 구간을 받을 수 있는 노드들 — 고른 endpoint 다음 alternates 순
std::vector<net::MediaEndpoint> triesOf(const net::MediaEndpoint& ep) {
  std::vector<net::MediaEndpoint> out{ep};
  out.insert(out.end(), ep.alternates.begin(), ep.alternates.end());
  return out;
}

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
  if (conn_) return startOpen(at_us);
  pending_open_ = at_us;
  connectMedia();
}

bool PlaybackEngine::hasStreams() const {
  if (!streams_.empty()) return true;
  return std::any_of(tiles_.begin(), tiles_.end(), [](const Tile& t) { return t.remote.conn != nullptr; });
}

void PlaybackEngine::startOpen(qint64 at_us) {
  if (!plan_) return openStreams(at_us);
  pending_open_ = at_us;  // 계획을 받는 동안도 열린 것으로 본다
  const quint64 gen = plan_gen_;
  auto left = std::make_shared<int>(tileCount());
  QPointer<PlaybackEngine> self(this);
  for (int i = 0; i < tileCount(); ++i)
    plan_(tiles_[static_cast<size_t>(i)].camera, at_us, [self, gen, i, left](std::vector<net::MediaEndpoint> eps, net::ApiError) {
      if (!self || gen != self->plan_gen_ || i >= self->tileCount()) return;
      self->tiles_[static_cast<size_t>(i)].plan = std::move(eps);  // 못 받으면 빈 계획 — 주 연결로 연다
      if (--*left > 0) return;
      const auto at = std::exchange(self->pending_open_, std::nullopt);
      if (!at) return;
      self->openStreams(*at);
      if (!self->playing_) self->control(QStringLiteral("pause"));
    });
}

void PlaybackEngine::close() {
  if (conn_)
    for (const Stream& s : streams_) conn_->close(s.id);
  ++plan_gen_;
  dropRemotes();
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
    self->primary_node_ = ep->node_id;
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
      self->startOpen(*at);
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
  // 지금 구간이 다른 노드인 타일은 그 노드에서 따로 연다
  std::vector<int> local;
  for (int i = 0; i < tileCount(); ++i) {
    if (onPrimary(tiles_[static_cast<size_t>(i)])) local.push_back(i);
    else openSegment(i, at_us);
  }
  if (local.empty()) return;
  if (sync_) {
    add(local);
  } else {
    for (int i : local) add({i});
  }
}

bool PlaybackEngine::onPrimary(const Tile& t) const {
  return t.plan.empty() || t.plan.front().node_id.isEmpty() || t.plan.front().node_id == primary_node_;
}

void PlaybackEngine::openSegment(int index, qint64 at_us) {
  Tile& t = tiles_[static_cast<size_t>(index)];
  t.display_from_us = t.status.speed > 0 ? at_us : -1;
  if (onPrimary(t)) {
    if (!conn_) return;
    Stream s{conn_->openPlayback({t.camera}, at_us, t.status.speed), {index}};
    sub_tile_[subStreamId(s.id, 0)] = index;
    sub_tile_[s.id] = index;
    if (!t.playing) conn_->pause(s.id);
    streams_.push_back(std::move(s));
    return;
  }
  if (t.next.conn) {
    t.remote = std::exchange(t.next, Remote{});  // 경계 5초 전에 미리 연결한 것
  } else {
    dropRemote(t.remote);
    t.remote.tries = triesOf(t.plan.front());
    connectRemote(index, t.remote);
  }
  t.remote.at = at_us;
  t.remote.stream = t.remote.conn->openPlayback({t.camera}, at_us, t.status.speed);
  if (!t.playing) t.remote.conn->pause(t.remote.stream);
}

void PlaybackEngine::detachTile(int index) {
  Tile& t = tiles_[static_cast<size_t>(index)];
  if (t.remote.conn) return dropRemote(t.remote);
  for (auto it = sub_tile_.begin(); it != sub_tile_.end();) it = it->second == index ? sub_tile_.erase(it) : std::next(it);
  for (auto s = streams_.begin(); s != streams_.end(); ++s) {
    auto at = std::find(s->tiles.begin(), s->tiles.end(), index);
    if (at == s->tiles.end()) continue;
    s->tiles.erase(at);
    if (s->tiles.empty()) {
      if (conn_) conn_->close(s->id);
      streams_.erase(s);
    }
    return;
  }
}

bool PlaybackEngine::crossEdge(int index) {
  Tile& t = tiles_[static_cast<size_t>(index)];
  if (t.status.speed <= 0 || t.plan.size() < 2) return false;
  const qint64 edge = t.plan.front().to_us;
  detachTile(index);
  t.plan.erase(t.plan.begin());
  t.next_asked = false;
  const QString& node = t.plan.front().node_id;
  if (t.next.conn || node.isEmpty() || node == primary_node_) {
    openSegment(index, edge);
    return true;
  }
  // 미리 연결하지 못했다(경계 5초 전 프레임 없이 GAP · EOS 로 끝남 — 장애 조치 틈). 열 때 받은 티켓은 60초가 지났을 수 있으므로
  // 계획을 경계부터 다시 받아 새 티켓으로 붙는다(리뷰 M1)
  setState(index, State::Loading);
  const quint64 gen = plan_gen_;
  QPointer<PlaybackEngine> self(this);
  plan_(t.camera, edge, [self, gen, index, edge](std::vector<net::MediaEndpoint> eps, net::ApiError) {
    if (!self || gen != self->plan_gen_ || index >= self->tileCount()) return;
    Tile& tile = self->tiles_[static_cast<size_t>(index)];
    if (tile.remote.conn || tile.plan.empty()) return;  // 그사이 다시 열었다
    if (!eps.empty()) tile.plan = std::move(eps);       // 못 받으면 가진 계획(옛 티켓)으로라도 붙어 본다
    self->openSegment(index, edge);
  });
  return true;
}

void PlaybackEngine::preconnect(int index) {
  Tile& t = tiles_[static_cast<size_t>(index)];
  t.next_asked = true;
  const qint64 edge = t.plan.front().to_us;
  const quint64 gen = plan_gen_;
  QPointer<PlaybackEngine> self(this);
  // 티켓은 60초만 유효하다 — 경계부터 계획을 다시 받아 새 티켓으로 붙는다
  plan_(t.camera, edge, [self, gen, index, edge](std::vector<net::MediaEndpoint> eps, net::ApiError) {
    if (!self || gen != self->plan_gen_ || index >= self->tileCount() || eps.empty()) return;
    Tile& tile = self->tiles_[static_cast<size_t>(index)];
    if (tile.plan.empty() || tile.plan.front().to_us != edge || tile.next.conn) return;  // 이미 넘었거나 다시 열었다
    tile.plan.resize(1);
    for (net::MediaEndpoint& e : eps) tile.plan.push_back(std::move(e));
    if (tile.plan.size() < 2) return;
    const QString& node = tile.plan[1].node_id;
    if (node.isEmpty() || node == self->primary_node_) return;  // 다음도 주 연결 노드 — 그 연결로 잇는다
    tile.next.tries = triesOf(tile.plan[1]);
    self->connectRemote(index, tile.next);
  });
}

void PlaybackEngine::connectRemote(int index, Remote& r) {
  using media::MediaConnection;
  const net::MediaEndpoint& ep = r.tries[r.index];
  auto* c = new MediaConnection(this);
  r.conn = c;
  // 이 연결이 지금 그 타일의 구간을 받는가(미리 연결한 것은 넘기 전까지 받지 않는다)
  const auto mine = [this, index, c] { return index < tileCount() && tiles_[static_cast<size_t>(index)].remote.conn == c; };
  connect(c, &MediaConnection::streamInfo, this, [this, index, mine](const StreamInfo& info) {
    if (mine()) applyStreamInfo(index, info);
  });
  connect(c, &MediaConnection::playbackInfo, this, [this, index, mine](uint32_t, uint32_t, qint64 from_us) {
    if (mine() && from_us >= 0) tiles_[static_cast<size_t>(index)].display_from_us = from_us;
  });
  connect(c, &MediaConnection::frame, this, [this, index, mine](EncodedFrame f) {
    if (mine()) deliver(index, std::move(f));
  });
  connect(c, &MediaConnection::gap, this, [this, index, mine](uint32_t, qint64, qint64 next_us) {
    if (mine()) gapTile(index, next_us);
  });
  connect(c, &MediaConnection::eos, this, [this, index, mine](uint32_t) {
    if (mine() && !crossEdge(index)) setState(index, State::Ended);
  });
  connect(c, &MediaConnection::serverError, this, [this, index, mine](const QString& code, const QString& message, uint32_t) {
    if (MediaConnection::isUnsupportedOp(code, message)) return emit commandUnsupported(last_op_);
    if (mine()) errorTile(index, code, message);
  });
  connect(c, &MediaConnection::connectFailed, this, [this, index, c] { retryRemote(index, c); });
  connect(c, &MediaConnection::disconnected, this, [this, index, mine](const QString& reason) {
    if (mine()) setState(index, State::Error, QStringLiteral("연결 끊김 · %1").arg(reason));
  });
  // 다른 노드는 그 노드 키의 티켓으로 붙는다(R19.6 — 티켓 aud 가 노드마다 다르다)
  c->connectTo(ep.host, ep.port, media::MediaAuth{ep.ticket, ep.ticket.isEmpty() ? ep.token : QString()});
}

void PlaybackEngine::retryRemote(int index, media::MediaConnection* failed) {
  if (index >= tileCount()) return;
  Tile& t = tiles_[static_cast<size_t>(index)];
  Remote* r = t.remote.conn == failed ? &t.remote : t.next.conn == failed ? &t.next : nullptr;
  if (!r) return;
  failed->disconnect(this);  // 바로 뒤의 disconnected 는 받지 않는다
  failed->deleteLater();
  r->conn = nullptr;
  if (++r->index >= r->tries.size()) {
    const bool current = r == &t.remote;
    *r = Remote{};
    if (current) setState(index, State::Error, QStringLiteral("이 구간을 가진 노드에 닿지 않는다"));
    return;
  }
  connectRemote(index, *r);  // alternates 의 다음 노드
  if (r->at < 0) return;
  r->stream = r->conn->openPlayback({t.camera}, r->at, t.status.speed);
  if (!t.playing) r->conn->pause(r->stream);
}

void PlaybackEngine::dropRemote(Remote& r) {
  if (r.conn) {
    r.conn->disconnect();
    r.conn->disconnectFromServer();
    r.conn->deleteLater();
  }
  r = Remote{};
}

void PlaybackEngine::dropRemotes() {
  for (Tile& t : tiles_) {
    dropRemote(t.remote);
    dropRemote(t.next);
    t.plan.clear();
    t.next_asked = false;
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
  for (int i = 0; i < tileCount(); ++i)
    if (tiles_[static_cast<size_t>(i)].remote.conn && controls(i)) out.push_back(i);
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
  const auto send = [&op](media::MediaConnection* c, uint32_t id) {
    if (op == QLatin1String("play")) c->play(id);
    else if (op == QLatin1String("pause")) c->pause(id);
  };
  if (conn_)
    for (const Stream* s : controlled()) send(conn_, s->id);
  for (int i = 0; i < tileCount(); ++i)
    if (const Remote& r = tiles_[static_cast<size_t>(i)].remote; r.conn && controls(i)) send(r.conn, r.stream);
}

void PlaybackEngine::play() {
  if (tiles_.empty()) return;
  if (!isOpen()) return open(position_);
  if (!hasStreams()) for (Tile& t : tiles_) t.playing = true;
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
  if (!hasStreams()) for (Tile& t : tiles_) t.playing = false;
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
  if (plan_) {
    // 노드를 넘는 계획은 그 시각부터 다시 받는다(구간 노드가 바뀔 수 있다)
    const bool was_playing = playing_;
    open(at_us);
    if (!was_playing) pause();
    return;
  }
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
  if (!hasStreams()) {
    // 아직 열지 않았거나 연결 중 — 열 때 이 배속으로 연다
    for (Tile& t : tiles_) t.status.speed = speed;
    return;
  }
  last_op_ = QStringLiteral("speed");
  for (const Stream* s : controlled()) conn_->setSpeed(s->id, speed);
  for (int i = 0; i < tileCount(); ++i)
    if (const Remote& r = tiles_[static_cast<size_t>(i)].remote; r.conn && controls(i)) r.conn->setSpeed(r.stream, speed);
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
  if (!hasStreams()) return;
  if (playing_) pause();
  last_op_ = QStringLiteral("step");
  if (conn_)
    for (const Stream* s : controlled()) conn_->step(s->id, dir);
  for (int i = 0; i < tileCount(); ++i)
    if (const Remote& r = tiles_[static_cast<size_t>(i)].remote; r.conn && controls(i)) r.conn->step(r.stream, dir);
  if (dir < 0)
    for (int i : controlledTiles()) tiles_[static_cast<size_t>(i)].display_from_us = -1;
}

void PlaybackEngine::onStreamInfo(const StreamInfo& info) {
  if (const int i = tileOfStream(info.stream_id); i >= 0) applyStreamInfo(i, info);
}

void PlaybackEngine::applyStreamInfo(int i, const StreamInfo& info) {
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
  if (const int i = tileOfStream(f.stream_id); i >= 0) deliver(i, std::move(f));
}

void PlaybackEngine::deliver(int i, EncodedFrame f) {
  Tile& t = tiles_[static_cast<size_t>(i)];
  // 노드 경계: 경계 5초 전에 다음 노드에 미리 연결하고, 경계 시각 프레임부터는 다음 노드에서 받는다
  if (plan_ && t.status.speed > 0 && t.plan.size() > 1) {
    const qint64 edge = t.plan.front().to_us;
    if (f.ts_us >= edge && crossEdge(i)) return;
    if (!t.next_asked && f.ts_us >= edge - kPreconnectUs) preconnect(i);
  }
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
  for (int i : tiles) gapTile(i, next_us);
}

void PlaybackEngine::gapTile(int i, qint64 next_us) {
  // 이 노드에 경계 전 녹화가 더 없다 — 다음 노드로 넘긴다
  const Tile& t = tiles_[static_cast<size_t>(i)];
  if (t.plan.size() > 1 && (next_us < 0 || next_us >= t.plan.front().to_us) && crossEdge(i)) return;
  TileStatus& st = tiles_[static_cast<size_t>(i)].status;
  st.next_us = next_us;
  if (st.state == State::Gap) emit tileChanged(i);
  setState(i, State::Gap);
}

void PlaybackEngine::onEos(uint32_t id) {
  std::vector<int> tiles;
  if (const Stream* s = streamOf(id)) tiles = s->tiles;
  else if (const int i = tileOfStream(id); i >= 0) tiles = {i};
  for (int i : tiles)
    if (!crossEdge(i)) setState(i, State::Ended);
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
  for (int i : tiles) errorTile(i, code, message);  // 비면 닫은 스트림의 늦은 오류
}

void PlaybackEngine::errorTile(int i, const QString& code, const QString& message) {
  if (code == QLatin1String("forbidden") || code == QLatin1String("revoked") || code == QLatin1String("unauthorized"))
    return setState(i, State::NoPermission, message);
  setState(i, State::Error, message.isEmpty() ? code : message);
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
  dropRemotes();
  if (!conn_) return;
  conn_->disconnect(this);
  conn_->disconnectFromServer();
  conn_->deleteLater();
  conn_ = nullptr;
}

}  // namespace nvr::client::screens::playback
