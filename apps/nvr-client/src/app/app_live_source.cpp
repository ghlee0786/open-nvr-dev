#include "app/app_live_source.h"

#include <algorithm>
#include <iterator>
#include <mutex>
#include <optional>
#include <utility>

#include <QThread>
#include <QTimer>
#include <QUrl>

#include "common/clock.h"
#include "gridview/grid_view.h"
#include "media/media_connection.h"
#include "net/session_manager.h"

namespace nvr::client::app {

using gridview::LiveHandle;
using gridview::LiveStatus;
using Conn = LiveStatus::Conn;
using media::MediaConnection;
using State = net::SessionManager::State;

namespace {

constexpr int kBackoffMs[] = {1000, 2000, 5000};

template <class F>
void editStatus(LiveHandle* h, F&& f) {
  if (!h) return;
  LiveStatus s = h->status();
  f(s);
  h->setStatus(std::move(s));
}

bool fatal(Conn c) { return c == Conn::AuthFailed || c == Conn::Forbidden; }

}  // namespace

// 미디어 스레드가 프레임을 넣는 곳. GUI 스레드가 스트림을 바꾸거나 닫을 때도 이 잠금을 잡는다.
struct AppLiveSource::Sink {
  std::mutex mu;
  video::LivePipeline* pipeline = nullptr;  // 닫았거나 핸들이 지워지면 nullptr
  uint32_t stream_id = 0;                   // 이 스트림 것만 받는다(0 = 받지 않음)
  bool restep = false;                      // 다음 STREAM_INFO 에서 파이프라인을 비운다(새 단계)
};

struct AppLiveSource::Live {
  quint64 id = 0;
  quint64 gen = 0;  // 연결을 버릴 때마다 올린다 — 늦게 온 응답 · 신호를 버린다
  QPointer<LiveHandle> handle;
  QString camera;
  QSize tile_px;
  std::shared_ptr<Sink> sink = std::make_shared<Sink>();
  MediaConnection* conn = nullptr;  // 미디어 스레드의 객체 — 지우기는 deleteLater 로만
  uint32_t stream_id = 0;
  bool prefetch = false;   // 미리 연결만 — open 이 이어받으면 거짓
  bool ready = false;      // HELLO_OK 를 받았다
  bool locked = false;     // 세션이 잠겨 기다리는 중(waitUnlock)
  bool streaming = false;  // 지금 스트림의 STREAM_INFO 를 받았다
  int attempt = 0;         // 연달아 실패한 횟수(STREAM_INFO 를 받으면 0)
  std::unique_ptr<QTimer> retry;
};

AppLiveSource::AppLiveSource(net::SessionManager* session, QObject* parent)
    : QObject(parent), session_(session), thread_(new QThread(this)) {
  thread_->setObjectName(QStringLiteral("nvr-media"));
  thread_->start();
  connect(session_, &net::SessionManager::loggedIn, this, &AppLiveSource::resumeAll);
  connect(session_, &net::SessionManager::sessionRestored, this, &AppLiveSource::resumeAll);
  connect(session_, &net::SessionManager::unlocked, this, [this] {
    for (auto& [id, l] : lives_)
      if (std::exchange(l->locked, false)) {
        l->attempt = 0;
        attempt(*l);
      }
  });
}

AppLiveSource::~AppLiveSource() {
  cancelPrefetch();
  for (auto& [id, l] : lives_) {
    {
      std::lock_guard lk(l->sink->mu);
      l->sink->pipeline = nullptr;
    }
    dropConnection(*l);
  }
  lives_.clear();
  // deleteLater 해 둔 연결은 스레드가 끝날 때 그 스레드에서 지워진다.
  thread_->quit();
  thread_->wait();
}

LiveHandle* AppLiveSource::open(const QString& camera, QSize tile_px, QObject* owner) {
  for (auto& [id, l] : lives_) {
    if (!l->prefetch || !l->handle || l->camera != camera) continue;
    l->prefetch = false;
    l->handle->setParent(owner);
    if (gridview::needsRestep(l->tile_px, tile_px))
      resize(l->handle, tile_px);
    else if (l->conn)
      l->conn->play(l->stream_id);  // 아직 연결 중이면 OPEN_LIVE 뒤에 나간다
    return l->handle;
  }
  return start(camera, tile_px, owner, false);
}

void AppLiveSource::prefetch(const std::vector<PrefetchTile>& tiles) {
  cancelPrefetch();
  for (const PrefetchTile& t : tiles) start(t.camera, t.tile_px, this, true);
}

void AppLiveSource::cancelPrefetch() {
  std::vector<LiveHandle*> unused;
  for (const auto& [id, l] : lives_)
    if (l->prefetch && l->handle) unused.push_back(l->handle);
  for (LiveHandle* h : unused) delete h;  // destroyed → remove
}

LiveHandle* AppLiveSource::start(const QString& camera, QSize tile_px, QObject* owner, bool prefetch) {
  auto* h = new LiveHandle(owner);
  auto l = std::make_unique<Live>();
  const quint64 id = next_id_++;
  l->id = id;
  l->handle = h;
  l->camera = camera;
  l->tile_px = tile_px;
  l->prefetch = prefetch;
  l->sink->pipeline = h->pipeline();
  l->retry = std::make_unique<QTimer>();
  l->retry->setSingleShot(true);
  connect(l->retry.get(), &QTimer::timeout, this, [this, id] {
    if (auto it = lives_.find(id); it != lives_.end()) attempt(*it->second);
  });
  // close 없이 지워져도 미디어 스레드가 지워진 파이프라인에 넣지 않게 한다(destroyed 는 자식을 지우기 전에 온다).
  connect(h, &QObject::destroyed, this, [this, id] { remove(id); });
  // 디코더 스레드에서 온다 — 새 단계(reset 뒤)의 첫 화면이면 전환 표시를 끝낸다.
  connect(h->pipeline(), &video::LivePipeline::firstFrame, this, [this, id] {
    if (auto it = lives_.find(id); it != lives_.end())
      editStatus(it->second->handle, [](LiveStatus& s) { s.switching = false; });
  });
  Live& ref = *l;
  lives_[id] = std::move(l);
  attempt(ref);
  return h;
}

void AppLiveSource::resize(LiveHandle* handle, QSize tile_px) {
  Live* l = find(handle);
  if (!l) return;
  l->tile_px = tile_px;
  if (!l->conn) return;  // 다음 시도가 새 크기로 연다
  bool switching = false;
  {
    // 잠근 채 바꾼다 — 새 스트림의 STREAM_INFO · FRAME 이 stream_id 를 바꾸기 전에 와도 버려지지 않게.
    std::lock_guard lk(l->sink->mu);
    l->conn->close(l->stream_id);
    l->stream_id = l->conn->openLive(l->camera, QStringLiteral("auto"), tile_px);
    l->sink->stream_id = l->stream_id;
    l->sink->restep = l->sink->restep || l->streaming;
    switching = l->sink->restep;
  }
  l->streaming = false;
  if (switching) editStatus(l->handle, [](LiveStatus& s) { s.switching = true; });
}

void AppLiveSource::close(LiveHandle* handle) {
  if (Live* l = find(handle)) remove(l->id);
}

AppLiveSource::Live* AppLiveSource::find(LiveHandle* handle) const {
  for (const auto& [id, l] : lives_)
    if (l->handle == handle) return l.get();
  return nullptr;
}

AppLiveSource::Live* AppLiveSource::find(quint64 id, quint64 gen) const {
  auto it = lives_.find(id);
  return it != lives_.end() && it->second->gen == gen ? it->second.get() : nullptr;
}

// STREAM_INFO profile 은 사다리가 고른 프로파일 토큰(PRD 1847) — 그 카메라의 record_profile 과 같으면 MAIN. 아직 모르면 "main"
// 글자와 비교한다(예전 판정).
bool AppLiveSource::isMain(const QString& camera, const QString& profile) const {
  if (profile.isEmpty()) return false;
  const auto it = record_profile_.find(camera);
  return it != record_profile_.end() ? profile == it->second : profile == QLatin1String("main");
}

void AppLiveSource::askRecordProfile(const QString& camera) {
  if (camera.isEmpty() || !record_asked_.insert(camera).second) return;
  QPointer<AppLiveSource> self(this);
  const QString path = QStringLiteral("/api/v1/cameras/") + QString::fromLatin1(QUrl::toPercentEncoding(camera));
  session_->rest()->get(path, [self, camera](net::ApiResult r) {
    if (!self) return;
    const auto it = r.ok && r.body.is_object() ? r.body.find("record_profile") : r.body.end();
    if (!r.ok || !r.body.is_object() || it == r.body.end() || !it->is_string() || it->get<std::string>().empty()) {
      self->record_asked_.erase(camera);  // 못 받았다 — 다음 연결 때 다시 묻는다
      return;
    }
    self->record_profile_[camera] = QString::fromStdString(it->get<std::string>());
    for (auto& [id, l] : self->lives_)
      if (l->camera == camera && l->streaming)
        editStatus(l->handle, [&](LiveStatus& s) { s.main_stream = self->isMain(camera, s.profile); });
  });
}

void AppLiveSource::attempt(Live& l) {
  l.retry->stop();
  l.locked = false;
  dropConnection(l);
  editStatus(l.handle, [&](LiveStatus& s) {
    s.conn = l.attempt == 0 ? Conn::Connecting : Conn::Reconnecting;
    s.attempt = l.attempt;
    s.next_retry_us = 0;
    s.switching = false;
  });
  if (session_->state() != State::Online) return;  // loggedIn · sessionRestored 때 다시 연다
  askRecordProfile(l.camera);
  const quint64 id = l.id, gen = l.gen;
  QPointer<AppLiveSource> self(this);
  session_->fetchMediaEndpoint(
      l.camera, QStringLiteral("live"), 0, 0,
      [self, id, gen](std::optional<net::MediaEndpoint> ep, net::ApiError err) {
        if (!self) return;
        Live* l = self->find(id, gen);
        if (!l) return;
        if (ep) return self->connectMedia(*l, ep->host, ep->port, ep->ticket, ep->token);
        if (err.http_status == 401) return self->fail(*l, Conn::AuthFailed, err.message);
        if (err.http_status == 403) return self->fail(*l, Conn::Forbidden, err.message);
        if (err.code == QLatin1String("session_locked")) return self->waitUnlock(*l, err.message);
        if (err.code == QLatin1String("media_plain")) return self->fail(*l, Conn::Error, err.message);
        // 연결 실패로 장애 조치가 시작됐으면 sessionRestored 를 기다린다.
        if (err.http_status == 0 && self->session_->state() != State::Online) return self->waitSession(*l, err.message);
        self->retryLater(*l, err.http_status == 0 ? Conn::Reconnecting : Conn::Error, err.message);
      });
}

void AppLiveSource::connectMedia(Live& l, const QString& host, quint16 port, const QString& ticket,
                                 const QString& token) {
  auto* c = new MediaConnection;
  c->moveToThread(thread_);
  l.conn = c;
  const quint64 id = l.id, gen = l.gen;
  const std::shared_ptr<Sink> sink = l.sink;
  // STREAM_INFO · FRAME 은 미디어 스레드에서 바로 파이프라인으로 넣는다(두 함수는 스레드 안전).
  connect(
      c, &MediaConnection::streamInfo, c,
      [sink](const StreamInfo& info) {
        std::lock_guard lk(sink->mu);
        if (!sink->pipeline || info.stream_id != sink->stream_id) return;
        // 새 단계 — 비워 두면 VideoWidget 이 새 첫 화면까지 이전 화면을 유지한다(T7).
        if (std::exchange(sink->restep, false)) sink->pipeline->reset();
        sink->pipeline->setStreamInfo(info);
      },
      Qt::DirectConnection);
  connect(
      c, &MediaConnection::frame, c,
      [sink](const EncodedFrame& f) {
        std::lock_guard lk(sink->mu);
        if (sink->pipeline && f.stream_id == sink->stream_id) sink->pipeline->pushFrame(f);
      },
      Qt::DirectConnection);
  // 상태는 GUI 스레드에서
  connect(c, &MediaConnection::ready, this, [this, id, gen] {
    if (Live* l = find(id, gen)) l->ready = true;
  });
  connect(c, &MediaConnection::streamInfo, this, [this, id, gen](const StreamInfo& info) {
    Live* l = find(id, gen);
    if (!l || info.stream_id != l->stream_id) return;
    l->streaming = true;
    l->attempt = 0;
    editStatus(l->handle, [&](LiveStatus& s) {
      s.conn = Conn::Live;
      s.attempt = 0;
      s.next_retry_us = 0;
      s.reason.clear();
      s.profile = info.profile;
      s.main_stream = isMain(l->camera, info.profile);
      s.video_size = QSize(info.width, info.height);
    });
  });
  connect(c, &MediaConnection::serverError, this,
          [this, id, gen](const QString& code, const QString& message, uint32_t stream_id) {
            Live* l = find(id, gen);
            if (!l || (stream_id != 0 && stream_id != l->stream_id)) return;  // 앞 단계 스트림의 늦은 오류
            if (code == QLatin1String("session_locked")) {
              // 열린 연결의 알림(stream_id 0) — 연결은 그대로다. 서버가 잠금 방식대로 멈추고 풀리면 이어 보낸다.
              // 클라이언트가 모르는 잠금이면 덮개를 띄우게 알린다.
              session_->notifyLockHint();
              l = find(id, gen);  // 신호를 받은 쪽이 라이브를 닫았을 수 있다
              if (!l || (stream_id == 0 && l->ready)) return;
              return waitUnlock(*l, message);
            }
            if (code == QLatin1String("unauthorized")) return fail(*l, Conn::AuthFailed, message);
            if (code == QLatin1String("forbidden")) return fail(*l, Conn::Forbidden, message);
            retryLater(*l, Conn::Error, message);
          });
  // 인증서를 믿지 못하는 것은 다시 로그인해도 풀리지 않는다 — 장애 조치 · 재시도 없이 멈추고 타일에 알린다(PRD R17.4).
  connect(c, &MediaConnection::trustFailed, this, [this, id, gen](const QString& reason) {
    if (Live* l = find(id, gen)) fail(*l, Conn::Error, reason);
  });
  // HELLO_OK 전에 끊긴 것은 로그인 세션 문제가 아니다 — 다시 로그인하면 쉼 없이 되풀이된다. 백오프로만 다시 붙는다.
  connect(c, &MediaConnection::connectFailed, this, [this, id, gen](const QString& reason) {
    if (Live* l = find(id, gen)) retryLater(*l, Conn::Reconnecting, reason);
  });
  connect(c, &MediaConnection::disconnected, this, [this, id, gen](const QString& reason) {
    Live* l = find(id, gen);
    if (!l) return;
    dropConnection(*l);
    // 노드가 죽었을 수 있다 — 장애 조치를 맡기고 sessionRestored 에 다시 연다.
    session_->reportConnectionLost(reason);
    if (session_->state() == State::Online) return retryLater(*l, Conn::Reconnecting, reason);
    waitSession(*l, reason);
  });
  c->connectTo(host, port, media::MediaAuth{ticket, token});
  std::lock_guard lk(sink->mu);
  l.stream_id = c->openLive(l.camera, QStringLiteral("auto"), l.tile_px, l.prefetch);  // HELLO_OK 뒤에 나간다
  sink->stream_id = l.stream_id;
  sink->restep = false;
}

void AppLiveSource::dropConnection(Live& l) {
  ++l.gen;
  if (!l.conn) return;
  {
    std::lock_guard lk(l.sink->mu);
    l.sink->stream_id = 0;
    l.sink->restep = false;
  }
  l.conn->disconnect(this);  // 이 객체로 오는 상태 신호만 끊는다(이미 큐에 들어간 것은 gen 으로 버린다)
  l.conn->deleteLater();     // 미디어 스레드에서 지운다 — 소멸자가 소켓을 닫는다
  l.conn = nullptr;
  l.ready = false;
  l.stream_id = 0;
  l.streaming = false;
}

void AppLiveSource::retryLater(Live& l, Conn conn, const QString& reason) {
  dropConnection(l);
  const int n = ++l.attempt;
  const int ms = kBackoffMs[std::min<int>(n, static_cast<int>(std::size(kBackoffMs))) - 1];
  l.retry->start(ms);
  editStatus(l.handle, [&](LiveStatus& s) {
    s.conn = conn;
    s.attempt = n;
    s.next_retry_us = monoUs() + int64_t{ms} * 1000;
    s.reason = reason;
    s.switching = false;
  });
}

void AppLiveSource::waitSession(Live& l, const QString& reason) {
  dropConnection(l);
  l.retry->stop();
  ++l.attempt;
  editStatus(l.handle, [&](LiveStatus& s) {
    s.conn = Conn::Reconnecting;
    s.attempt = l.attempt;
    s.next_retry_us = 0;
    s.reason = reason;
    s.switching = false;
  });
}

void AppLiveSource::waitUnlock(Live& l, const QString& reason) {
  retryLater(l, Conn::Reconnecting, reason);
  l.locked = true;
}

void AppLiveSource::fail(Live& l, Conn conn, const QString& reason) {
  dropConnection(l);
  l.retry->stop();
  editStatus(l.handle, [&](LiveStatus& s) {
    s.conn = conn;
    s.attempt = 0;
    s.next_retry_us = 0;
    s.reason = reason;
    s.switching = false;
  });
}

void AppLiveSource::resumeAll() {
  // 장애 조치 뒤 노드가 바뀌었을 수 있으므로 살아 있는 연결도 새 엔드포인트로 다시 연다.
  for (auto& [id, l] : lives_)
    if (!l->handle || !fatal(l->handle->status().conn)) attempt(*l);
}

void AppLiveSource::remove(quint64 id) {
  auto it = lives_.find(id);
  if (it == lives_.end()) return;
  Live& l = *it->second;
  {
    std::lock_guard lk(l.sink->mu);
    l.sink->pipeline = nullptr;
  }
  dropConnection(l);
  lives_.erase(it);
}

}  // namespace nvr::client::app
