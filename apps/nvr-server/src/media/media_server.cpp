#include "media/media_server.h"

#include <asio.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <set>
#include <thread>

#include "nvrcore/encoding.h"
#include "nvrcore/log.h"
#include "nvrcore/media_protocol.h"
#include "nvrcore/nal.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "playback/playback_session.h"

namespace nvr::server::media {

namespace proto = nvr::media;
using asio::ip::tcp;
using nlohmann::json;

namespace {

constexpr size_t kMaxQueueBytes = 2u << 20;  // 송신 큐 상한(PRD R13)
constexpr auto kPingInterval = std::chrono::seconds(5);
constexpr auto kIdleTimeout = std::chrono::seconds(15);

// 수집이 StreamParams 를 주지 않았으면 key 프레임의 파라미터셋으로 STREAM_INFO 를 채운다.
json liveInfo(uint32_t sid, const std::string& camera, const nvr::StreamParams* params, const nvr::Frame& f) {
  nvr::StreamParams p;
  if (params) {
    p = *params;
  } else {
    p.codec = f.codec;
    nvr::nal::ParamSets ps;
    nvr::nal::collectParamSets(f.codec, f.data, ps);
    if (ps.complete(f.codec)) p.extradata = nvr::nal::toAnnexB(ps, f.codec);
    if (auto wh = nvr::nal::spsResolution(f.codec, ps.sps)) std::tie(p.width, p.height) = *wh;
  }
  return {{"stream_id", sid},       {"camera", camera},      {"codec", nvr::codecName(p.codec)},
          {"width", p.width},       {"height", p.height},    {"extradata", nvr::base64Encode(p.extradata)}};
}

}  // namespace

class Connection : public std::enable_shared_from_this<Connection> {
 public:
  Connection(tcp::socket sock, MediaDeps& deps, std::function<void(Connection*)> on_closed)
      : sock_(std::move(sock)), timer_(sock_.get_executor()), deps_(deps), on_closed_(std::move(on_closed)) {}

  void start() {
    last_rx_ = Clock::now();
    asio::error_code ec;
    sock_.set_option(tcp::no_delay(true), ec);
    read();
    tick();
  }

  // 아무 스레드에서나 부른다(LiveHub 구독 스레드 · 재생 세션 스레드).
  void send(std::vector<uint8_t> msg) {
    queued_ += msg.size();
    auto buf = std::make_shared<std::vector<uint8_t>>(std::move(msg));
    asio::post(sock_.get_executor(), [self = shared_from_this(), buf] {
      if (self->closed_) {
        self->queued_ -= buf->size();
        return;
      }
      self->wq_.push_back(buf);
      if (!self->writing_) self->write();
    });
  }
  bool writable() const { return queued_ < kMaxQueueBytes; }

  // io 스레드에서만
  void close() {
    if (closed_) return;
    closed_ = true;
    asio::error_code ec;
    timer_.cancel();
    sock_.shutdown(tcp::socket::shutdown_both, ec);
    sock_.close(ec);
    // 구독 · 세션을 멈춘다 — 그쪽 스레드는 send 로 post 만 하므로 여기서 기다려도 막히지 않는다.
    for (auto& [sid, sub] : live_) deps_.live.unsubscribe(sub);
    live_.clear();
    for (auto& [sid, pb] : playback_) pb.session->stop();
    playback_.clear();
    if (on_closed_) on_closed_(this);
  }

 private:
  using Clock = std::chrono::steady_clock;
  struct Playback {
    std::unique_ptr<playback::PlaybackSession> session;
    std::vector<std::string> cameras;
  };

  void read() {
    sock_.async_read_some(asio::buffer(rbuf_), [self = shared_from_this()](asio::error_code ec, size_t n) {
      if (ec || self->closed_) return self->close();
      self->last_rx_ = Clock::now();
      self->dec_.feed(self->rbuf_.data(), n);
      while (!self->closed_ && !self->close_after_write_) {
        auto m = self->dec_.next();
        if (!m) break;
        self->handle(*m);
      }
      if (self->dec_.failed()) return self->close();
      if (!self->closed_ && !self->close_after_write_) self->read();
    });
  }

  void write() {
    writing_ = true;
    auto buf = wq_.front();
    asio::async_write(sock_, asio::buffer(*buf), [self = shared_from_this(), buf](asio::error_code ec, size_t) {
      self->queued_ -= buf->size();
      self->wq_.pop_front();
      self->writing_ = false;
      if (ec) return self->close();
      if (!self->wq_.empty()) return self->write();
      if (self->close_after_write_) self->close();
    });
  }

  void tick() {
    timer_.expires_after(kPingInterval);
    timer_.async_wait([self = shared_from_this()](asio::error_code ec) {
      if (ec || self->closed_) return;
      if (Clock::now() - self->last_rx_ > kIdleTimeout) return self->close();
      self->send(proto::encode(proto::MsgType::Ping, 0, {}));
      self->tick();
    });
  }

  void error(uint32_t sid, const std::string& code, const std::string& message) {
    send(proto::encodeJson(proto::MsgType::Error, 0, {{"code", code}, {"message", message}, {"stream_id", sid}}));
  }

  void handle(const proto::Message& m) {
    const json j = m.json();
    const bool obj = j.is_object();
    const uint32_t sid =
        obj && j.contains("stream_id") && j["stream_id"].is_number_unsigned() ? j["stream_id"].get<uint32_t>() : 0;
    if (!principal_) {
      std::optional<auth::Principal> p;
      if (m.header.type == proto::MsgType::Hello && obj && j.contains("token") && j["token"].is_string())
        p = deps_.auth.validate(j["token"].get<std::string>());
      if (!p) {
        // ERROR 를 다 보낸 뒤 끊는다. 그사이 받은 것은 읽지 않는다.
        error(0, "unauthorized", "토큰이 틀렸거나 만료되었다");
        close_after_write_ = true;
        return;
      }
      principal_ = std::move(p);
      send(proto::encodeJson(proto::MsgType::HelloOk, 0, {{"session", nvr::Uuid::generate().str()}}));
      return;
    }
    try {
      switch (m.header.type) {
        case proto::MsgType::OpenLive: return openLive(sid, j);
        case proto::MsgType::OpenPlayback: return openPlayback(sid, j);
        case proto::MsgType::Control: return control(sid, j);
        case proto::MsgType::Close: return closeStream(sid);
        case proto::MsgType::Ping: return send(proto::encode(proto::MsgType::Pong, 0, {}));
        case proto::MsgType::Pong: return;
        default: return error(sid, "bad_request", "모르는 메시지이다");
      }
    } catch (const nlohmann::json::exception&) {
      error(sid, "bad_request", "JSON 필드가 틀렸다");
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"msg", "Media 요청 처리 실패"}, {"error", e.what()}});
      error(sid, "internal", "서버 오류");
    }
  }

  bool streamIdFree(uint32_t sid) { return sid != 0 && !live_.count(sid) && !playback_.count(sid); }

  void openLive(uint32_t sid, const json& j) {
    const std::string camera = j.value("camera", ""), stream = j.value("stream", "auto");
    if (!streamIdFree(sid) || camera.empty() || (stream != "auto" && stream != "sub" && stream != "main"))
      return error(sid, "bad_request", "stream_id · camera · stream(auto|main|sub) 가 틀렸다");
    if (!(deps_.perms.cameraPerms(*principal_, camera) & nvr::perm::LIVE))
      return error(sid, "forbidden", "이 카메라의 라이브 권한이 없다");
    // auto 는 sub(라이브 채널)로 처리한다(계약 2).
    const int ch = stream == "main" ? 0 : 1;
    auto info_sent = std::make_shared<bool>(false);  // 구독 스레드 하나에서만 쓴다
    std::weak_ptr<Connection> weak = shared_from_this();
    live_[sid] = deps_.live.subscribe(
        camera, ch, [weak, sid, camera, info_sent](const nvr::StreamParams* params, std::shared_ptr<const nvr::Frame> f) {
          auto self = weak.lock();
          if (!self) return true;
          // 송신 큐가 가득 차면 이 프레임을 버리고 LiveHub 가 다음 IDR 까지 건너뛰게 한다.
          if (!self->writable()) return false;
          if (params || !*info_sent) {
            self->send(proto::encodeJson(proto::MsgType::StreamInfo, sid, liveInfo(sid, camera, params, *f)));
            *info_sent = true;
          }
          uint32_t flags = 0;
          if (f->key) flags |= proto::kFrameKey;
          if (f->discontinuity) flags |= proto::kFrameDiscontinuity;
          self->send(proto::encodeFrame(sid, {f->ts_us, flags, f->codec}, f->data));
          return true;
        });
  }

  void openPlayback(uint32_t sid, const json& j) {
    const auto cameras = j.value("cameras", std::vector<std::string>{});
    const int64_t start = j.at("start_us").get<int64_t>();
    const double speed = j.value("speed", 1.0);
    if (!streamIdFree(sid) || cameras.empty() || cameras.size() > playback::PlaybackSession::kMaxCameras ||
        !playback::validSpeed(speed))
      return error(sid, "bad_request", "stream_id · cameras(1~16) · speed 가 틀렸다");
    const int64_t now = nvr::nowUs();
    std::vector<int64_t> floors;
    for (const auto& cam : cameras) {
      if (!(deps_.perms.cameraPerms(*principal_, cam) & nvr::perm::PLAYBACK))
        return error(sid, "forbidden", "재생 권한이 없는 카메라가 있다: " + cam);
      floors.push_back(deps_.perms.playbackFloorUs(*principal_, cam, now));
      if (start < floors.back()) return error(sid, "playback_limit", "재생 시간 제한보다 이른 시각이다: " + cam);
    }
    std::weak_ptr<Connection> weak = shared_from_this();
    auto session = std::make_unique<playback::PlaybackSession>(
        deps_.index, deps_.keys, playback::PlaybackSession::Options{sid, cameras, floors, start, speed, 0},
        [weak](std::vector<uint8_t> msg) {
          if (auto self = weak.lock()) self->send(std::move(msg));
        },
        [weak] {
          auto self = weak.lock();
          return !self || self->writable();
        });
    session->start();
    playback_[sid] = Playback{std::move(session), cameras};
  }

  void control(uint32_t sid, const json& j) {
    auto it = playback_.find(sid);
    if (it == playback_.end())
      return error(sid, live_.count(sid) ? "bad_request" : "not_found", "재생 스트림이 아니다");
    auto& pb = it->second;
    const std::string op = j.value("op", "");
    if (op == "play") return pb.session->play();
    if (op == "pause") return pb.session->pause();
    if (op == "seek") {
      const int64_t ts = j.at("value").get<int64_t>();
      const int64_t now = nvr::nowUs();
      for (const auto& cam : pb.cameras)
        if (ts < deps_.perms.playbackFloorUs(*principal_, cam, now))
          return error(sid, "playback_limit", "재생 시간 제한보다 이른 시각이다: " + cam);
      return pb.session->seek(ts);
    }
    if (op == "speed") {
      const double speed = j.at("value").get<double>();
      if (!playback::validSpeed(speed)) return error(sid, "bad_request", "배속이 틀렸다");
      return pb.session->setSpeed(speed);
    }
    if (op == "step") {
      const int dir = j.at("value").get<int>();
      if (dir != 1 && dir != -1) return error(sid, "bad_request", "step 의 value 는 +1|-1 이다");
      return pb.session->step(dir);
    }
    error(sid, "bad_request", "모르는 op 이다: " + op);
  }

  void closeStream(uint32_t sid) {
    if (auto it = live_.find(sid); it != live_.end()) {
      deps_.live.unsubscribe(it->second);
      live_.erase(it);
    }
    if (auto it = playback_.find(sid); it != playback_.end()) {
      it->second.session->stop();
      playback_.erase(it);
    }
  }

  tcp::socket sock_;
  asio::steady_timer timer_;
  MediaDeps& deps_;
  std::function<void(Connection*)> on_closed_;
  std::array<uint8_t, 64 * 1024> rbuf_{};
  proto::Decoder dec_;
  std::deque<std::shared_ptr<std::vector<uint8_t>>> wq_;
  bool writing_ = false;
  bool close_after_write_ = false;
  bool closed_ = false;
  std::atomic<size_t> queued_{0};
  Clock::time_point last_rx_;
  std::optional<auth::Principal> principal_;
  std::map<uint32_t, uint64_t> live_;  // stream_id → LiveHub 구독
  std::map<uint32_t, Playback> playback_;
};

struct MediaServer::Impl {
  explicit Impl(MediaDeps d) : deps(d) {}

  void accept() {
    acceptor->async_accept([this](asio::error_code ec, tcp::socket sock) {
      if (ec) return;  // 닫혔다
      auto c = std::make_shared<Connection>(std::move(sock), deps, [this](Connection* gone) {
        for (auto it = conns.begin(); it != conns.end(); ++it)
          if (it->get() == gone) {
            // 지금 그 연결의 처리기 안일 수 있으므로 놓아 주는 것은 다음 차례로 미룬다.
            asio::post(io, [keep = *it] {});
            conns.erase(it);
            break;
          }
      });
      conns.insert(c);
      c->start();
      accept();
    });
  }

  MediaDeps deps;
  asio::io_context io;
  std::optional<tcp::acceptor> acceptor;
  std::set<std::shared_ptr<Connection>> conns;  // io 스레드에서만
  std::thread thread;
  std::atomic<uint16_t> port{0};
};

MediaServer::MediaServer(MediaDeps deps) : impl_(std::make_unique<Impl>(deps)) {}

MediaServer::~MediaServer() { stop(); }

bool MediaServer::start(const std::string& host, uint16_t port) {
  if (impl_->thread.joinable()) return false;
  try {
    tcp::endpoint ep(asio::ip::make_address(host), port);
    impl_->acceptor.emplace(impl_->io);
    impl_->acceptor->open(ep.protocol());
    impl_->acceptor->set_option(tcp::acceptor::reuse_address(true));
    impl_->acceptor->bind(ep);
    impl_->acceptor->listen();
    impl_->port = impl_->acceptor->local_endpoint().port();
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"msg", "Media 서버를 열지 못했다"}, {"error", e.what()}});
    impl_->acceptor.reset();
    return false;
  }
  impl_->accept();
  impl_->thread = std::thread([this] { impl_->io.run(); });
  return true;
}

void MediaServer::stop() {
  if (!impl_->thread.joinable()) return;
  asio::post(impl_->io, [this] {
    asio::error_code ec;
    impl_->acceptor->close(ec);
    auto conns = impl_->conns;  // close 가 conns 를 고친다
    for (auto& c : conns) c->close();
    impl_->io.stop();
  });
  impl_->thread.join();
}

uint16_t MediaServer::port() const { return impl_->port; }

}  // namespace nvr::server::media
