#include "media/media_server.h"

#include <asio.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <thread>

#include "nvrcore/encoding.h"
#include "nvrcore/log.h"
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
constexpr int64_t kMaxLiveBacklogUs = 300'000;  // 라이브 송신 큐 상한(PRD R18 3): 300 ms 분량
constexpr size_t kTxOffset = proto::kHeaderSize + proto::kFrameMetaSize + 8;  // FRAME 메시지 안 tx_us 위치

int64_t steadyUs() {
  return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void putI64(uint8_t* p, int64_t v) {
  for (int i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>(static_cast<uint64_t>(v) >> (8 * i));
}

int64_t getI64(const uint8_t* p) {
  uint64_t v = 0;
  for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];
  return static_cast<int64_t>(v);
}

// 라이브 FRAME: 16B 메타 · i64 rx_us · i64 tx_us(보낼 때 채움) · Annex-B
std::vector<uint8_t> encodeLiveFrame(uint32_t sid, const proto::FrameMeta& meta, int64_t rx_us,
                                     std::span<const uint8_t> annexb) {
  std::vector<uint8_t> payload(proto::kFrameMetaSize + 16 + annexb.size(), 0);
  putI64(payload.data(), meta.ts_us);
  for (int i = 0; i < 4; ++i) payload[8 + i] = static_cast<uint8_t>(meta.frame_flags >> (8 * i));
  payload[12] = static_cast<uint8_t>(meta.codec);
  putI64(payload.data() + 16, rx_us);
  if (!annexb.empty()) std::memcpy(payload.data() + 32, annexb.data(), annexb.size());
  return proto::encode(proto::MsgType::Frame, sid, payload, kMsgFlagFrameTimes);
}

// 최근 표본(링)으로 지연 분포를 낸다.
class LatencyRecorder {
 public:
  void add(int64_t us) {
    std::lock_guard lk(mu_);
    if (samples_.size() < kMax) {
      samples_.push_back(us);
    } else {
      samples_[pos_] = us;
      pos_ = (pos_ + 1) % kMax;
    }
  }
  LatencyStats stats() const {
    std::vector<int64_t> v;
    {
      std::lock_guard lk(mu_);
      v = samples_;
    }
    LatencyStats out;
    out.count = v.size();
    if (v.empty()) return out;
    std::sort(v.begin(), v.end());
    auto at = [&](double q) {
      return v[std::min(v.size() - 1, static_cast<size_t>(q * static_cast<double>(v.size())))];
    };
    out.p50_us = at(0.50);
    out.p99_us = at(0.99);
    out.max_us = v.back();
    return out;
  }

 private:
  static constexpr size_t kMax = 8192;
  mutable std::mutex mu_;
  std::vector<int64_t> samples_;
  size_t pos_ = 0;
};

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

std::optional<DecodedFrame> decodeFrameMessage(const proto::Message& m) {
  auto f = proto::decodeFrame(m.payload);
  if (!f) return std::nullopt;
  DecodedFrame out{f->first, std::nullopt, f->second};
  if (m.header.flags & kMsgFlagFrameTimes) {
    if (out.data.size() < 16) return std::nullopt;
    out.times = std::make_pair(getI64(out.data.data()), getI64(out.data.data() + 8));
    out.data = out.data.subspan(16);
  }
  return out;
}

class Connection : public std::enable_shared_from_this<Connection> {
 public:
  Connection(tcp::socket sock, MediaDeps& deps, LatencyRecorder& latency, std::function<void(Connection*)> on_closed)
      : sock_(std::move(sock)),
        timer_(sock_.get_executor()),
        deps_(deps),
        latency_(latency),
        on_closed_(std::move(on_closed)) {}

  void start() {
    last_rx_ = Clock::now();
    asio::error_code ec;
    sock_.set_option(tcp::no_delay(true), ec);
    read();
    tick();
  }

  // 아무 스레드에서나 부른다(LiveHub 구독 스레드 · 재생 세션 스레드).
  // live 는 rx_us · tx_us 확장을 단 라이브 FRAME 이고, rx_us 가 0 이면(catch_up) 지연 표본에서 뺀다.
  void send(std::vector<uint8_t> msg, bool live = false, int64_t rx_us = 0) {
    queued_ += msg.size();
    Out out{std::make_shared<std::vector<uint8_t>>(std::move(msg)), live, rx_us, steadyUs()};
    asio::post(sock_.get_executor(), [self = shared_from_this(), out] {
      if (self->closed_) {
        self->queued_ -= out.buf->size();
        return;
      }
      if (out.live && self->backlog_since_ == 0) self->backlog_since_ = out.enq_us;
      self->wq_.push_back(out);
      if (!self->writing_) self->write();
    });
  }
  bool writable() const { return queued_ < kMaxQueueBytes; }
  // 보내지 못한 라이브 프레임이 300 ms 넘게 쌓였는가 — 그러면 다음 IDR 까지 건너뛰어 지연이 쌓이지 않게 한다.
  bool liveBacklogged() const {
    const int64_t since = backlog_since_;
    return since != 0 && steadyUs() - since > kMaxLiveBacklogUs;
  }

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
  struct Out {
    std::shared_ptr<std::vector<uint8_t>> buf;
    bool live = false;
    int64_t rx_us = 0;
    int64_t enq_us = 0;  // steady
  };
  struct Range {
    int64_t from, to;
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
    const Out& out = wq_.front();
    if (out.live && out.buf->size() >= kTxOffset + 8) {
      const int64_t tx = nvr::nowUs();
      putI64(out.buf->data() + kTxOffset, tx);
      if (out.rx_us) latency_.add(tx - out.rx_us);
    }
    auto buf = out.buf;
    asio::async_write(sock_, asio::buffer(*buf), [self = shared_from_this(), buf](asio::error_code ec, size_t) {
      self->queued_ -= buf->size();
      self->wq_.pop_front();
      self->writing_ = false;
      auto next_live = std::find_if(self->wq_.begin(), self->wq_.end(), [](const Out& o) { return o.live; });
      self->backlog_since_ = next_live == self->wq_.end() ? 0 : next_live->enq_us;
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
    if (!principal_ && !ticket_) {
      std::optional<auth::Principal> p;
      std::optional<MediaTicket> t;
      const bool hello = m.header.type == proto::MsgType::Hello && obj;
      if (hello && j.contains("ticket") && j["ticket"].is_string()) {
        // 티켓은 서명 · 만료만 본다(관리 서버에 묻지 않는다, PRD R19.5).
        std::string why = "no_ticket_keys";
        try {
          if (deps_.tickets)
            t = verifyTicket(j["ticket"].get<std::string>(), deps_.tickets->current(), nvr::nowUs(), &why);
        } catch (const std::exception& e) {
          why = e.what();
        }
        if (!t) nvr::log::json({{"level", "warn"}, {"msg", "Media: 미디어 티켓 거절"}, {"reason", why}});
      } else if (hello && j.contains("token") && j["token"].is_string()) {
        p = deps_.auth.validate(j["token"].get<std::string>());
      }
      if (!p && !t) {
        // ERROR 를 다 보낸 뒤 끊는다. 그사이 받은 것은 읽지 않는다.
        error(0, "unauthorized", "토큰 · 티켓이 틀렸거나 만료되었다");
        close_after_write_ = true;
        return;
      }
      principal_ = std::move(p);
      ticket_ = std::move(t);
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

  bool allowLive(const std::string& camera) {
    if (ticket_) return ticket_->camera == camera && (ticket_->ops & nvr::perm::LIVE);
    return deps_.perms.cameraPerms(*principal_, camera) & nvr::perm::LIVE;
  }

  // 재생할 수 있는 구간. 권한이 없으면 nullopt. 티켓이면 티켓의 from/to, 아니면 [재생 하한, 끝 없음).
  std::optional<Range> playbackRange(const std::string& camera, int64_t now) {
    if (ticket_) {
      if (ticket_->camera != camera || !(ticket_->ops & nvr::perm::PLAYBACK)) return std::nullopt;
      return Range{ticket_->from_us, ticket_->to_us};
    }
    if (!(deps_.perms.cameraPerms(*principal_, camera) & nvr::perm::PLAYBACK)) return std::nullopt;
    return Range{deps_.perms.playbackFloorUs(*principal_, camera, now), std::numeric_limits<int64_t>::max()};
  }

  bool streamIdFree(uint32_t sid) { return sid != 0 && !live_.count(sid) && !playback_.count(sid); }

  void openLive(uint32_t sid, const json& j) {
    const std::string camera = j.value("camera", ""), stream = j.value("stream", "auto");
    if (!streamIdFree(sid) || camera.empty() || (stream != "auto" && stream != "sub" && stream != "main"))
      return error(sid, "bad_request", "stream_id · camera · stream(auto|main|sub) 가 틀렸다");
    if (!allowLive(camera)) return error(sid, "forbidden", "이 카메라의 라이브 권한이 없다");
    // auto 는 sub(라이브 채널)로 처리한다(계약 2). tile_px 가 있으면 스트림 사다리로 단계를 고른다(PRD R20).
    int ch = stream == "main" ? 0 : 1;
    std::optional<live::LadderStep> step;
    if (stream == "auto" && deps_.ladder && j.contains("tile_px") && j["tile_px"].is_object()) {
      if (auto ladder = deps_.ladder->ladder(camera))
        step = live::pickStep(*ladder, j["tile_px"].value("h", 0), deps_.live.activeStreams(camera));
      if (step && step->stream >= 0) ch = step->stream;
    }
    auto info_sent = std::make_shared<bool>(false);  // 구독 스레드 하나에서만 쓴다
    std::weak_ptr<Connection> weak = shared_from_this();
    live_[sid] = deps_.live.subscribeDelivery(
        camera, ch, [weak, sid, camera, info_sent, step](const live::LiveHub::Delivery& d) {
          auto self = weak.lock();
          if (!self) return true;
          // 송신 큐가 2MB 또는 300 ms 분량을 넘으면 이 프레임을 버리고 LiveHub 가 다음 IDR 까지 건너뛰게 한다.
          if (!self->writable() || self->liveBacklogged()) return false;
          const nvr::Frame& f = *d.frame;
          if (d.params || !*info_sent) {
            json info = liveInfo(sid, camera, d.params, f);
            if (step) {
              info["profile"] = step->profile;
              info["width"] = step->width;
              info["height"] = step->height;
            }
            self->send(proto::encodeJson(proto::MsgType::StreamInfo, sid, info));
            *info_sent = true;
          }
          uint32_t flags = 0;
          if (f.key) flags |= proto::kFrameKey;
          if (f.discontinuity) flags |= proto::kFrameDiscontinuity;
          if (d.catch_up) flags |= kFrameCatchUp;
          self->send(encodeLiveFrame(sid, {f.ts_us, flags, f.codec}, d.rx_us, f.data), true,
                     d.catch_up ? 0 : d.rx_us);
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
    std::vector<int64_t> floors, ceils;
    for (const auto& cam : cameras) {
      auto range = playbackRange(cam, now);
      if (!range) return error(sid, "forbidden", "재생 권한이 없는 카메라가 있다: " + cam);
      if (start < range->from || start > range->to)
        return error(sid, "playback_limit", "재생할 수 있는 구간 밖이다: " + cam);
      floors.push_back(range->from);
      ceils.push_back(range->to);
    }
    std::weak_ptr<Connection> weak = shared_from_this();
    auto session = std::make_unique<playback::PlaybackSession>(
        deps_.index, deps_.keys, playback::PlaybackSession::Options{sid, cameras, floors, start, speed, 0, ceils},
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
      for (const auto& cam : pb.cameras) {
        auto range = playbackRange(cam, now);
        if (!range || ts < range->from || ts > range->to)
          return error(sid, "playback_limit", "재생할 수 있는 구간 밖이다: " + cam);
      }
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
  LatencyRecorder& latency_;
  std::function<void(Connection*)> on_closed_;
  std::array<uint8_t, 64 * 1024> rbuf_{};
  proto::Decoder dec_;
  std::deque<Out> wq_;
  std::atomic<int64_t> backlog_since_{0};  // 보내지 못한 가장 오래된 라이브 프레임을 넣은 때(steady, 0 = 없음)
  bool writing_ = false;
  bool close_after_write_ = false;
  bool closed_ = false;
  std::atomic<size_t> queued_{0};
  Clock::time_point last_rx_;
  std::optional<auth::Principal> principal_;
  std::optional<MediaTicket> ticket_;
  std::map<uint32_t, uint64_t> live_;  // stream_id → LiveHub 구독
  std::map<uint32_t, Playback> playback_;
};

struct MediaServer::Impl {
  explicit Impl(MediaDeps d) : deps(d) {}

  void accept() {
    acceptor->async_accept([this](asio::error_code ec, tcp::socket sock) {
      if (ec) return;  // 닫혔다
      auto c = std::make_shared<Connection>(std::move(sock), deps, latency, [this](Connection* gone) {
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
  LatencyRecorder latency;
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

LatencyStats MediaServer::liveLatency() const { return impl_->latency.stats(); }

}  // namespace nvr::server::media
