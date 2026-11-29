#include "media/media_server.h"

#include <asio.hpp>
#include <asio/ssl.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <future>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <thread>

#include "auth/auth_service.h"
#include "nvrcore/encoding.h"
#include "nvrcore/log.h"
#include "nvrcore/nal.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "media/media_request.h"
#include "media/revocation.h"
#include "playback/playback_session.h"

namespace nvr::server::media {

namespace proto = nvr::media;
using asio::ip::tcp;
using nlohmann::json;

namespace {

constexpr size_t kMaxQueueBytes = 2u << 20;  // 송신 큐 상한(PRD R13)
constexpr auto kPingInterval = std::chrono::seconds(2);
constexpr auto kIdleTimeout = std::chrono::seconds(6);
constexpr int64_t kMaxLiveBacklogUs = 300'000;  // 라이브 송신 큐 상한(PRD R18 3): 300 ms 분량

// 신뢰할 수 없는 입력(인증 전 연결 · 클라이언트 메시지) 상한
constexpr auto kHelloDeadline = std::chrono::seconds(5);  // 수락 → TLS 핸드셰이크 → HELLO
constexpr int kMaxUnauthPerIp = 8;
constexpr int kMaxUnauthTotal = 256;
constexpr size_t kHelloFailLimit = 10;  // kHelloFailWindow 안의 실패 수
constexpr auto kHelloFailWindow = std::chrono::minutes(1);
constexpr auto kHelloBlock = std::chrono::seconds(60);
constexpr size_t kMaxStreams = 256;  // 라이브 + 재생 부모
constexpr size_t kMaxPrefetch = 64;
constexpr uint32_t kMaxClientStreamId = 0x00FFFFFF;  // 그 위는 재생 하위 스트림 번호(0x80000000~)
constexpr double kC2SRate = 100, kC2SBurst = 200;    // 인증 뒤 C→S 메시지 토큰 버킷(초당 · 순간)
constexpr size_t kMaxTicketLen = 2048, kMaxTokenLen = 128;
constexpr uint32_t kProtoVersion = 1;

int64_t steadyUs() {
  return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void putI64(uint8_t* p, int64_t v) {
  for (int i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>(static_cast<uint64_t>(v) >> (8 * i));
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
    out.p95_us = at(0.95);
    out.p99_us = at(0.99);
    out.max_us = v.back();
    return out;
  }
  // 카메라별 표본(진단 화면 server_latency · server_live_start). 구독 때 한 번 받아 송신 항목에 싣는다.
  // kind: "latency"(서버 내부 지연) · "start_warm" · "start_cold"(라이브 시작)
  std::shared_ptr<LatencyRecorder> camera(const std::string& id, const std::string& kind = "latency") {
    std::lock_guard lk(cams_mu_);
    auto& p = cams_[kind + "|" + id];
    if (!p) p = std::make_shared<LatencyRecorder>();
    return p;
  }
  LatencyStats cameraStats(const std::string& id, const std::string& kind = "latency") const {
    std::shared_ptr<LatencyRecorder> p;
    {
      std::lock_guard lk(cams_mu_);
      auto it = cams_.find(kind + "|" + id);
      if (it == cams_.end()) return {};
      p = it->second;
    }
    return p->stats();
  }

 private:
  static constexpr size_t kMax = 8192;
  mutable std::mutex mu_;
  std::vector<int64_t> samples_;
  size_t pos_ = 0;
  mutable std::mutex cams_mu_;
  std::map<std::string, std::shared_ptr<LatencyRecorder>> cams_;
};

// 수집이 StreamParams 를 주지 않았으면 key 프레임의 파라미터셋으로 STREAM_INFO 를 채운다.
// reorder(SPS 의 최대 재정렬 수)는 SPS 에 적혀 있을 때만 싣는다 — 클라이언트 디코더가 그만큼만 재정렬을 허용한다.
json liveInfo(uint32_t sid, const std::string& camera, const nvr::StreamParams* params, const nvr::Frame& f) {
  nvr::StreamParams p;
  nvr::nal::ParamSets ps;
  if (params) {
    p = *params;
    nvr::nal::collectParamSets(p.codec, p.extradata, ps);
  } else {
    p.codec = f.codec;
    nvr::nal::collectParamSets(f.codec, f.data, ps);
    if (ps.complete(f.codec)) p.extradata = nvr::nal::toAnnexB(ps, f.codec);
    if (auto wh = nvr::nal::spsResolution(f.codec, ps.sps)) std::tie(p.width, p.height) = *wh;
  }
  json j{{"stream_id", sid},       {"camera", camera},      {"codec", nvr::codecName(p.codec)},
         {"width", p.width},       {"height", p.height},    {"extradata", nvr::base64Encode(p.extradata)}};
  if (auto r = nvr::nal::spsMaxReorder(p.codec, ps.sps)) j["reorder"] = *r;
  return j;
}

// 미인증(HELLO_OK 전) 연결 수와 HELLO 실패 차단. io 스레드에서만 쓴다.
class Admission {
 public:
  using Clock = std::chrono::steady_clock;

  // 새 연결을 미인증으로 셀 수 있으면 센다. false 면 수락 즉시 닫는다.
  bool admit(const asio::ip::address& ip) {
    const auto now = Clock::now();
    if (auto it = fails_.find(ip); it != fails_.end()) {
      if (now < it->second.blocked_until) return false;
      prune(it->second, now);
      if (it->second.at.empty()) fails_.erase(it);
    }
    auto it = unauth_.try_emplace(ip, 0).first;
    if (it->second >= kMaxUnauthPerIp || total_ >= kMaxUnauthTotal) {
      if (it->second == 0) unauth_.erase(it);
      return false;
    }
    ++it->second;
    ++total_;
    return true;
  }
  // 인증을 마쳤거나 닫혔다.
  void release(const asio::ip::address& ip) {
    if (auto it = unauth_.find(ip); it != unauth_.end() && --it->second == 0) unauth_.erase(it);
    --total_;
  }
  void helloFailed(const asio::ip::address& ip) {
    const auto now = Clock::now();
    auto& f = fails_[ip];
    prune(f, now);
    f.at.push_back(now);
    if (f.at.size() >= kHelloFailLimit) {
      f.blocked_until = now + kHelloBlock;
      f.at.clear();
    }
  }

 private:
  struct Fails {
    std::deque<Clock::time_point> at;
    Clock::time_point blocked_until{};
  };
  static void prune(Fails& f, Clock::time_point now) {
    while (!f.at.empty() && now - f.at.front() > kHelloFailWindow) f.at.pop_front();
  }

  std::map<asio::ip::address, int> unauth_;
  int total_ = 0;
  std::map<asio::ip::address, Fails> fails_;
};

}  // namespace

// 노드가 임대를 잃었다(fenced) — 새 HELLO · OPEN 거절 기준. 켜고 끄는 쪽은 MediaServer::setFenced(어느 스레드든).
struct FenceGate {
  std::atomic<bool> on{false};
  mutable std::mutex mu;
  std::string active_url;
  json details() const {
    std::lock_guard lk(mu);
    return {{"active_url", active_url}};
  }
};

class Connection : public std::enable_shared_from_this<Connection>, public RevocableConnection {
 public:
  // tls 가 있으면 TLS 핸드셰이크부터 한다. 연결은 admission 에 미인증으로 세어진 채로 넘어온다.
  Connection(tcp::socket sock, asio::ssl::context* tls, asio::ip::address peer, MediaDeps& deps,
             LatencyRecorder& latency, Admission& admission, Revocation& revocation, const FenceGate& fence,
             std::function<void(Connection*)> on_closed)
      : fence_(fence),
        ex_(sock.get_executor()),
        timer_(ex_),
        peer_(std::move(peer)),
        deps_(deps),
        latency_(latency),
        admission_(admission),
        revocation_(revocation),
        on_closed_(std::move(on_closed)) {
    if (tls)
      tls_.emplace(std::move(sock), *tls);
    else
      plain_.emplace(std::move(sock));
    dec_.setMaxPayload(proto::kMaxPreAuthPayload);
  }

  void start() {
    last_rx_ = Clock::now();
    asio::error_code ec;
    socket().set_option(tcp::no_delay(true), ec);
    // 핸드셰이크와 HELLO 를 합쳐 5초 — 넘으면 ERROR 없이 닫는다. HELLO_OK 뒤의 tick() 이 이 대기를 취소한다.
    timer_.expires_after(kHelloDeadline);
    timer_.async_wait([self = shared_from_this()](asio::error_code ec) {
      if (ec || self->closed_ || self->authed()) return;
      self->close();
    });
    if (!tls_) return read();
    tls_->async_handshake(asio::ssl::stream_base::server, [self = shared_from_this()](asio::error_code ec) {
      if (ec || self->closed_) return self->close();
      self->read();
    });
  }

  // 아무 스레드에서나 부른다(LiveHub 구독 스레드 · 재생 세션 스레드).
  // live 는 rx_us · tx_us 확장을 단 라이브 FRAME 이고, rx_us 가 0 이면(catch_up) 지연 표본에서 빼고 라이브 송신
  // 대기 시계(backlog_since_)도 시작시키지 않는다 — 조인 때 GOP 캐시를 한꺼번에 넣어도 그 뒤의 실시간 프레임이
  // 300 ms 판정에 걸려 버려지지 않게. 송신 큐 2 MiB 에는 센다(GOP 캐시 길이는 LiveHub 의 상한이 묶는다).
  void send(std::vector<uint8_t> msg, bool live = false, int64_t rx_us = 0,
            std::shared_ptr<LatencyRecorder> cam_latency = nullptr, std::shared_ptr<LatencyRecorder> start_rec = nullptr,
            int64_t open_us = 0) {
    queued_ += msg.size();
    Out out{std::make_shared<std::vector<uint8_t>>(std::move(msg)), live, rx_us, steadyUs(), std::move(cam_latency),
            std::move(start_rec), open_us};
    asio::post(ex_, [self = shared_from_this(), out] { self->enqueue(out); });
  }
  bool writable() const { return queued_ < kMaxQueueBytes; }
  // 보내지 못한 실시간 라이브 프레임이 300 ms 넘게 쌓였는가 — 그러면 다음 IDR 까지 건너뛰어 지연이 쌓이지 않게 한다.
  bool liveBacklogged() const {
    const int64_t since = backlog_since_;
    return since != 0 && steadyUs() - since > kMaxLiveBacklogUs;
  }

  // io 스레드에서만. reason 은 client.disconnect 의 사유(먼저 정해진 것이 이긴다).
  void close(const char* reason = nullptr) {
    if (closed_) return;
    if (reason && end_reason_.empty()) end_reason_ = reason;
    closed_ = true;
    asio::error_code ec;
    timer_.cancel();
    leaveUnauth();
    // TLS close_notify 는 보내지 않는다 — 닫는 까닭이 대개 상대의 오류 · 무응답이라 기다릴 것이 없다.
    socket().shutdown(tcp::socket::shutdown_both, ec);
    socket().close(ec);
    stopStreams();
    revocation_.removeConnection(this);
    if (!session_id_.empty()) auditClient("client.disconnect", end_reason_.empty() ? "closed" : end_reason_);
    if (on_closed_) on_closed_(this);
  }

  // 권한 회수(media/revocation.h) — io 스레드에서만 불린다.
  void refreshPrincipal(auth::Principal p) override {
    principal_ = std::move(p);
    // 세션 잠금(R8.6 · R13.6): 화면 잠금은 FRAME 을 모두 멈추고, 조작 잠금은 열린 라이브만 이어 보낸다. 풀리면 다시 보낸다
    // (라이브는 다음 IDR 부터, 재생은 멈춘 자리부터).
    const int lock = !principal_->locked                   ? kUnlocked
                     : principal_->lock_mode == "operation" ? kOperationLock
                                                            : kScreenLock;
    if (lock_.exchange(lock) != lock && lock != kUnlocked)
      error(0, "session_locked", "세션이 잠겼다. 잠금을 풀어야 한다", false, {{"lock_mode", principal_->lock_mode}});
  }
  void revokeStream(uint32_t sid, const std::string& reason, json details) override {
    if (closed_) return;
    closeStream(sid);
    details["reason"] = reason;
    error(sid, "revoked", "스트림 권한이 회수되었다", false, std::move(details));
  }
  // fenced 유예가 끝났다 — 열린 스트림을 멈추고 ERROR{node_fenced} 로 닫는다(io 스레드).
  void fenceClose() {
    if (closed_ || close_after_write_) return;
    stopStreams();
    error(0, "node_fenced", "이 노드가 임대를 잃었다 — Active 노드에 다시 연결한다", true, fence_.details());
  }

  void revokeConnection(const std::string& reason) override {
    if (closed_ || close_after_write_) return;
    // ERROR 를 다 보낼 때까지 기다리는 동안에도 프레임이 더 나가지 않게 먼저 멈춘다.
    stopStreams();
    error(0, "revoked", "연결 권한이 회수되었다", true, {{"reason", reason}});
  }

 private:
  const FenceGate& fence_;
  using Clock = std::chrono::steady_clock;
  // OPEN 의 판정 기준: OPEN 이 실은 티켓(rv 가 지금 perm_epoch 와 같으면 티켓으로만 본다), HELLO 티켓 · rv 가 다른 OPEN
  // 티켓(hello — 티켓의 범위와 지금 권한을 함께 본다), 둘 다 없음(지금 권한).
  struct Grant {
    std::optional<MediaTicket> ticket;
    bool hello = false;
  };
  struct Playback {
    std::unique_ptr<playback::PlaybackSession> session;
    std::vector<std::string> cameras;
    std::vector<Grant> grants;  // cameras 와 같은 순서. seek 때 같은 기준으로 다시 본다
    std::shared_ptr<std::atomic<int64_t>> position;   // 마지막으로 보낸 FRAME 시각 — play · 주기 재평가가 하한과 견준다
  };
  struct Out {
    std::shared_ptr<std::vector<uint8_t>> buf;
    bool live = false;
    int64_t rx_us = 0;
    int64_t enq_us = 0;  // steady
    std::shared_ptr<LatencyRecorder> cam_latency;  // 그 카메라의 지연 표본(라이브 FRAME)
    std::shared_ptr<LatencyRecorder> start_rec;    // 라이브 시작의 첫 표시 FRAME 이면 그 표본(warm · cold)
    int64_t open_us = 0;                           // 그 OPEN_LIVE 를 받은 시각(monotonicUs)
    bool realtime() const { return live && rx_us != 0; }  // catch_up 이 아닌 라이브 FRAME
  };
  struct Range {
    int64_t from, to;
  };
  // 세션 잠금 상태(lock_)
  static constexpr int kUnlocked = 0, kOperationLock = 1, kScreenLock = 2;
  struct Live {
    uint64_t sub;  // LiveHub 구독
    std::string camera;
    int channel;
    std::optional<live::LadderStep> step;
    std::string profile;  // 사다리 단계 없이 연 채널의 프로파일 토큰(STREAM_INFO profile — U-054 K7), 모르면 ""
  };

  tcp::socket& socket() { return tls_ ? tls_->next_layer() : *plain_; }
  template <class F>
  void withStream(F&& f) {
    if (tls_)
      f(*tls_);
    else
      f(*plain_);
  }

  bool authed() const { return principal_.has_value(); }
  const std::string& user() const { return principal_->user_id; }  // 연결 사용자

  // 구독 · 세션을 멈춘다 — 그쪽 스레드는 send 로 post 만 하므로 여기서 기다려도 막히지 않는다.
  void stopStreams() {
    for (auto& [sid, lv] : live_) deps_.live.unsubscribe(lv.sub);
    live_.clear();
    prefetch_.clear();
    for (auto& [sid, pb] : playback_) pb.session->stop();
    playback_.clear();
  }

  int64_t now() const { return deps_.now_us ? deps_.now_us() : nvr::nowUs(); }

  void leaveUnauth() {
    if (!unauth_counted_) return;
    unauth_counted_ = false;
    admission_.release(peer_);
  }

  // io 스레드에서만
  void enqueue(const Out& out) {
    if (closed_ || finishing_) {
      queued_ -= out.buf->size();
      return;
    }
    if (out.realtime() && backlog_since_ == 0) backlog_since_ = out.enq_us;
    wq_.push_back(out);
    if (!writing_) write();
  }

  void read() {
    withStream([this](auto& s) {
      s.async_read_some(asio::buffer(rbuf_),
                        [self = shared_from_this()](asio::error_code ec, size_t n) { self->onRead(ec, n); });
    });
  }

  void onRead(asio::error_code ec, size_t n) {
    if (ec || closed_) return close(ec == asio::error::eof || ec == asio::ssl::error::stream_truncated ? "peer_closed"
                                                                                                         : "io_error");
    last_rx_ = Clock::now();
    dec_.feed(rbuf_.data(), n);
    while (!closed_ && !close_after_write_) {
      auto m = dec_.next();
      if (!m) break;
      handle(*m);
    }
    if (closed_ || close_after_write_) return;
    if (dec_.failed()) {
      // 인증 전에는 알리지 않고 닫는다. 인증 뒤에는 상한을 알리고 닫는다(magic 이 틀린 프레이밍 오류도 같은 길이다 —
      // Decoder 는 둘을 가르지 않는다).
      if (!authed()) return close();
      return error(0, "payload_too_large", "메시지가 크기 상한을 넘었다", true, {{"limit", proto::kMaxC2SPayload}});
    }
    read();
  }

  void write() {
    writing_ = true;
    const Out& out = wq_.front();
    if (out.live && out.buf->size() >= proto::kFrameTxOffset + 8) {
      // rx_us 와 같은 단조 시계 — 벽시계가 바뀌어도 tx − rx 가 튀지 않는다.
      const int64_t tx = nvr::monotonicUs();
      putI64(out.buf->data() + proto::kFrameTxOffset, tx);
      if (out.rx_us) {
        latency_.add(tx - out.rx_us);
        if (out.cam_latency) out.cam_latency->add(tx - out.rx_us);
      }
      if (out.start_rec) out.start_rec->add(tx - out.open_us);
    }
    auto buf = out.buf;
    withStream([&](auto& s) {
      asio::async_write(s, asio::buffer(*buf), [self = shared_from_this(), buf](asio::error_code ec, size_t) {
        self->queued_ -= buf->size();
        self->wq_.pop_front();
        self->writing_ = false;
        auto next_live =
            std::find_if(self->wq_.begin(), self->wq_.end(), [](const Out& o) { return o.realtime(); });
        self->backlog_since_ = next_live == self->wq_.end() ? 0 : next_live->enq_us;
        if (ec) return self->close();
        if (!self->wq_.empty()) return self->write();
        if (self->close_after_write_) self->finish();
      });
    });
  }

  // 마지막 ERROR 를 다 보낸 뒤: 송신 쪽만 닫고, 남은 수신은 읽어 버리다가 상대가 닫거나 1초가 지나면 닫는다.
  // 읽지 않은 수신이 남은 채 바로 닫으면 TCP 가 RST 를 보내 상대가 그 ERROR 를 읽기 전에 버릴 수 있다(Windows).
  void finish() {
    finishing_ = true;
    asio::error_code ec;
    socket().shutdown(tcp::socket::shutdown_send, ec);
    timer_.expires_after(std::chrono::seconds(1));
    timer_.async_wait([self = shared_from_this()](asio::error_code ec) {
      if (!ec && !self->closed_) self->close();
    });
    drain();
  }
  void drain() {
    // TLS 레코드도 복호하지 않고 버린다 — 더는 처리하지 않는다.
    socket().async_read_some(asio::buffer(rbuf_), [self = shared_from_this()](asio::error_code ec, size_t) {
      if (ec || self->closed_) return self->close();
      self->drain();
    });
  }

  // 2초마다 PING. 6초 동안 아무것도 받지 못하면(PONG 포함) 끊는다 — 클라이언트가 장애 조치를 빨리 알아채게.
  void tick() {
    timer_.expires_after(kPingInterval);
    timer_.async_wait([self = shared_from_this()](asio::error_code ec) {
      if (ec || self->closed_) return;
      if (Clock::now() - self->last_rx_ > kIdleTimeout) return self->close("idle_timeout");
      self->send(proto::encode(proto::MsgType::Ping, 0, {}));
      self->tick();
    });
  }

  // fatal 이면 ERROR 를 다 보낸 뒤 연결을 닫는다. 그사이 받은 것은 읽지 않는다. io 스레드에서만 부른다.
  void error(uint32_t sid, const std::string& code, const std::string& message, bool fatal = false,
             json details = nullptr) {
    json j{{"code", code}, {"message", message}, {"stream_id", sid}, {"fatal", fatal}};
    if (!details.is_null()) j["details"] = std::move(details);
    auto msg = proto::encodeJson(proto::MsgType::Error, 0, j);
    if (!fatal) return send(std::move(msg));
    if (end_reason_.empty()) end_reason_ = code;
    // 큐에 바로 넣는다 — send() 처럼 post 하면 그 전에 다른 쓰기가 끝나 finish() 가 먼저 돌고 ERROR 가 버려진다.
    queued_ += msg.size();
    enqueue(Out{std::make_shared<std::vector<uint8_t>>(std::move(msg)), false, 0, steadyUs()});
    close_after_write_ = true;
  }

  // 인증 뒤 C→S 메시지 하나를 쓸 수 있는가(토큰 버킷).
  bool takeToken() {
    const auto now = Clock::now();
    tokens_ = std::min(kC2SBurst, tokens_ + std::chrono::duration<double>(now - bucket_at_).count() * kC2SRate);
    bucket_at_ = now;
    if (tokens_ < 1) return false;
    tokens_ -= 1;
    return true;
  }

  std::optional<MediaTicket> checkTicket(const std::string& s, std::string* why) {
    *why = "no_ticket_keys";
    if (s.size() > kMaxTicketLen) {
      *why = "too_long";
      return std::nullopt;
    }
    try {
      if (deps_.tickets) return verifyTicket(s, deps_.tickets->current(), nvr::nowUs(), why);
    } catch (const std::exception& e) {
      *why = e.what();
    }
    return std::nullopt;
  }

  auth::AuditLog* auditLog() const { return deps_.audit ? deps_.audit : deps_.auth.audit(); }

  // 열람 대장(PRD 1455) — 재생을 연 카메라마다 playback.view{camera, from_us, speed, via}. 대상 = 카메라.
  void auditPlaybackView(const std::string& camera, int64_t from_us, double speed, const std::string& via) {
    auto* audit = auditLog();
    if (!audit) return;
    auth::AuditEvent ev;
    ev.action = "playback.view";
    ev.user_id = user();
    ev.username = principal_->username;
    ev.ip = peer_.to_string();
    ev.target = camera;
    ev.detail = {{"camera", camera}, {"from_us", from_us}, {"speed", speed}, {"via", via}};
    try {
      audit->write(ev);
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"msg", "Media: 열람 감사 실패"}, {"error", e.what()}});
    }
  }

  // client.connect · client.disconnect(V4) — 관리프로그램 Media 연결 상태 변화. 대상 = HELLO_OK 의 세션.
  void auditClient(const char* action, const std::string& reason) {
    auto* audit = auditLog();
    if (!audit) return;
    auth::AuditEvent ev;
    ev.action = action;
    ev.user_id = user();
    ev.username = principal_->username;
    ev.ip = peer_.to_string();
    ev.target = session_id_;
    ev.reason = reason;
    ev.detail = {{"session", session_id_}, {"auth", hello_ticket_ ? "ticket" : "token"}};
    try {
      audit->write(ev);
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"msg", "Media: 연결 감사 실패"}, {"error", e.what()}});
    }
  }

  // auth.token_reuse(V2 · 34장 2.4.1 ④) — 받아들이지 않은 세션 토큰의 HELLO. REST 와 같은 action · 필드이고, 같은 IP ·
  // 토큰은 60초에 한 행으로 묶는다(access.denied 와 같은 방식).
  void tokenReuse(const std::string& token_hash) {
    auto* audit = auditLog();
    if (!audit) return;
    std::string reason = deps_.token_reject_reason ? deps_.token_reject_reason(token_hash) : std::string();
    if (reason.empty()) reason = "unknown";
    const std::string prefix = token_hash.substr(0, 8);
    const std::string ip = peer_.to_string();
    auth::AuditEvent ev;
    ev.action = "auth.token_reuse";
    ev.ip = ip;
    ev.target = prefix;
    ev.result = "denied";
    ev.reason = reason;
    ev.detail = {{"token_hash", prefix}, {"ip", ip}, {"reason", reason}, {"channel", "media"}};
    try {
      audit->writeBundled("auth.token_reuse|" + ip + "|" + prefix, ev);
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"msg", "Media: 토큰 재사용 감사 실패"}, {"error", e.what()}});
    }
  }

  void rejectHello(const std::string& code, const std::string& message, json details = nullptr) {
    admission_.helloFailed(peer_);
    error(0, code, message, true, std::move(details));
  }

  // HELLO_OK 전에는 HELLO 하나만 받는다.
  void hello(const proto::Message& m, const json& j) {
    const auto req = m.header.type == proto::MsgType::Hello ? parseHello(j, kProtoVersion) : std::nullopt;
    if (!req) return rejectHello("unauthorized", "HELLO 로 먼저 인증해야 한다");
    // 임대를 잃은 노드는 새 연결을 받지 않는다(R7.3) — 인증 실패가 아니므로 admission 에 세지 않는다
    if (fence_.on) return error(0, "node_fenced", "이 노드가 임대를 잃었다 — Active 노드에 연결한다", true, fence_.details());
    // proto 가 없으면 1 로 본다 — proto 를 싣기 전의 클라이언트도 받는다.
    if (!req->proto_ok) return rejectHello("unsupported", "지원하지 않는 proto 이다", {{"what", "proto"}});
    std::optional<auth::Principal> p;
    std::optional<MediaTicket> t;
    if (req->ticket) {
      // 티켓의 서명 · 만료를 보고, 티켓을 받은 세션(sid)으로 붙는다 — 잠금 · 종료가 토큰 연결과 같게 걸린다(PRD R13.1).
      std::string why;
      t = checkTicket(*req->ticket, &why);
      if (t) {
        p = deps_.auth.validateSession(t->session);
        if (p && p->user_id != t->user) p.reset();
        if (!p) why = "session_ended";
      }
      if (!p) nvr::log::json({{"level", "warn"}, {"msg", "Media: 미디어 티켓 거절"}, {"reason", why}});
    } else if (req->token) {
      const std::string& token = *req->token;
      if (token.size() <= kMaxTokenLen) {
        p = deps_.auth.validate(token);
        if (!p) tokenReuse(auth::AuthService::tokenHash(token));
      }
    }
    if (!p) return rejectHello("unauthorized", "토큰 · 티켓이 틀렸거나 만료되었다");
    // 살아 있지만 상태 가드에 걸린 세션(R8.5 · R8.6 — REST 라우트 가드와 같은 차례)은 거절하고 닫는다. 토큰은
    // 맞았으므로 HELLO 실패 차단에 세지 않는다 — 잠긴 클라이언트가 다시 붙어 보다가 60초 차단에 걸리지 않게.
    // 조작 잠금(관제석)은 관제 유지를 위해 새 연결의 라이브는 받는다(결정 N · R8.6) — 재생 전용 티켓의 HELLO 와 화면 잠금은 닫는다.
    // 붙은 뒤의 재생 OPEN · CONTROL 은 lockRefuses 가 막는다.
    const bool live_ok = p->lock_mode == "operation" && (!t || (t->ops & nvr::perm::LIVE));
    if (p->locked && !live_ok) return error(0, "session_locked", "세션이 잠겼다. 잠금을 풀어야 한다", true);
    if (p->must_change_password)
      return error(0, "password_change_required", "비밀번호를 먼저 바꿔야 한다", true);
    if (p->must_rename) return error(0, "rename_required", "계정 이름을 먼저 바꿔야 한다", true);
    principal_ = std::move(p);
    hello_ticket_ = std::move(t);
    lock_.store(!principal_->locked ? kUnlocked : principal_->lock_mode == "operation" ? kOperationLock : kScreenLock);
    revocation_.addConnection(this, user(), principal_->token_hash);
    leaveUnauth();
    dec_.setMaxPayload(proto::kMaxC2SPayload);
    tokens_ = kC2SBurst;
    bucket_at_ = Clock::now();
    session_id_ = nvr::Uuid::generate().str();
    auditClient("client.connect", "");
    send(proto::encodeJson(proto::MsgType::HelloOk, 0,
                           {{"session", session_id_},
                            {"proto", kProtoVersion},
                            {"node_id", deps_.node_id},
                            {"epoch", deps_.epoch ? deps_.epoch() : 0},
                            {"versions", deps_.versions},
                            {"limits", {{"max_streams", kMaxStreams}, {"max_c2s_payload", proto::kMaxC2SPayload}}}}));
    tick();
  }

  void handle(const proto::Message& m) {
    const json j = m.json();
    const bool obj = j.is_object();
    const uint32_t sid =
        obj && j.contains("stream_id") && j["stream_id"].is_number_unsigned() ? j["stream_id"].get<uint32_t>() : 0;
    if (!authed()) {
      // 암호 모듈 ERROR 에서는 토큰 해시 · 티켓 서명을 계산할 수 없어 예외가 난다 — 인증 전 메시지 하나로 프로세스가 끝나지
      // 않게 여기서 받는다. 클라이언트 잘못이 아니므로 HELLO 실패 차단에 세지 않는다.
      try {
        return hello(m, j);
      } catch (const std::exception& e) {
        const kc_state st = kc_get_state();
        nvr::log::json({{"level", "error"}, {"msg", "Media HELLO 처리 실패"}, {"error", e.what()}});
        if (st != KC_STATE_APPROVED)
          return error(0, "crypto_error", "암호 모듈이 승인 상태가 아니다", true,
                       {{"state", st == KC_STATE_ERROR ? "ERROR" : "SELF_TEST"}});
        return error(0, "internal", "서버 오류", true);
      }
    }
    if (!takeToken()) return error(0, "rate_limited", "메시지가 너무 잦다", true, {{"retry_after_s", 1}});
    if (lockRefuses(m.header.type, sid)) return error(sid, "session_locked", "세션이 잠겼다. 잠금을 풀어야 한다");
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

  // 잠긴 세션이 하지 못하는 요청인가(R8.6) — 화면 잠금은 OPEN · CONTROL 모두, 조작 잠금은 재생(OPEN_PLAYBACK · 재생
  // 스트림 CONTROL). CLOSE · PING 은 언제나 받는다.
  bool lockRefuses(proto::MsgType type, uint32_t sid) const {
    const int lock = lock_.load();
    if (lock == kUnlocked) return false;
    switch (type) {
      case proto::MsgType::OpenLive: return lock == kScreenLock;
      case proto::MsgType::OpenPlayback: return true;
      case proto::MsgType::Control: return lock == kScreenLock || playback_.count(sid) > 0;
      default: return false;
    }
  }

  // OPEN 의 티켓을 정한다. v 가 있으면 서명 · 만료 · 티켓의 사용자 = 연결 사용자를 보고, 없으면 HELLO 티켓
  // (티켓으로 붙은 연결)을 쓴다 — 둘 다 없으면 out 은 비고 연결 사용자의 지금 권한으로 판정한다.
  // HELLO 티켓은 연결 수명 동안 남으므로 권한을 주지 않고 좁히기만 한다(회수 · 만료 뒤에도 지금 권한이 있어야 열린다).
  // 거절하면 그 스트림에 ERROR 를 보내고 false. 티켓 하나가 틀렸다고 다른 스트림까지 끊지는 않는다(fatal:false).
  bool openTicket(uint32_t sid, const json* v, Grant& grant) {
    auto& out = grant.ticket;
    if (!v) {
      out = hello_ticket_;
      grant.hello = out.has_value();
      return true;
    }
    std::string why = "malformed";
    if (v->is_string()) out = checkTicket(v->get<std::string>(), &why);
    if (!out) {
      error(sid, "unauthorized", "티켓이 틀렸거나 만료되었다", false, {{"reason", why}});
      return false;
    }
    if (out->user != user()) {
      error(sid, "forbidden", "연결 사용자의 티켓이 아니다");
      return false;
    }
    // 발급 뒤 권한 판(perm_epoch)이 바뀌었으면(회수 직후 60초 안의 티켓) 티켓을 믿지 않고 HELLO 티켓처럼 좁히기만 한다 —
    // 지금 권한으로 다시 판정(결정 Q · PRD R19.5).
    grant.hello = out->rv < 0 || out->rv != deps_.auth.permEpoch();
    return true;
  }

  bool allowLive(const std::string& camera, const Grant& g) {
    if (g.ticket && !(g.ticket->camera == camera && (g.ticket->ops & nvr::perm::LIVE))) return false;
    if (g.ticket && !g.hello) return true;
    return (deps_.perms.cameraPerms(*principal_, camera) & nvr::perm::LIVE) != 0;
  }

  // 재생할 수 있는 구간. 권한이 없으면 nullopt. OPEN 티켓이면 티켓의 from/to, 없으면 [재생 하한, 끝 없음), HELLO 티켓이면 둘의
  // 겹침.
  std::optional<Range> playbackRange(const std::string& camera, int64_t now, const Grant& g) {
    const auto& t = g.ticket;
    if (t && (t->camera != camera || !(t->ops & nvr::perm::PLAYBACK))) return std::nullopt;
    if (t && !g.hello) return Range{t->from_us, t->to_us};
    if (!(deps_.perms.cameraPerms(*principal_, camera) & nvr::perm::PLAYBACK)) return std::nullopt;
    Range r{deps_.perms.playbackFloorUs(*principal_, camera, now), std::numeric_limits<int64_t>::max()};
    if (t) r = {std::max(r.from, t->from_us), std::min(r.to, t->to_us)};
    return r;
  }

  bool streamIdFree(uint32_t sid) {
    return sid != 0 && sid <= kMaxClientStreamId && !live_.count(sid) && !playback_.count(sid);
  }

  // 연결당 열린 스트림 상한. 넘으면 ERROR{stream_limit} 를 보내고 false.
  bool streamRoom(uint32_t sid, bool prefetch) {
    if (fence_.on) {  // 임대를 잃은 노드는 새 스트림을 열지 않는다(R7.3) — 그 스트림만
      error(sid, "node_fenced", "이 노드가 임대를 잃었다 — Active 노드에서 연다", false, fence_.details());
      return false;
    }
    if (live_.size() + playback_.size() >= kMaxStreams) {
      error(sid, "stream_limit", "연결당 열린 스트림 수를 넘었다", false, {{"limit", kMaxStreams}});
      return false;
    }
    if (prefetch && prefetch_.size() >= kMaxPrefetch) {
      error(sid, "stream_limit", "연결당 prefetch 스트림 수를 넘었다", false, {{"limit", kMaxPrefetch}});
      return false;
    }
    return true;
  }

  // 카메라의 그 채널(0 = 녹화 · 1 = 라이브 · 그 밖 = 사다리 단계)의 프로파일 토큰 — 사다리 출처가 없거나 모르면 ""
  std::string profileOf(const std::string& camera, int channel) {
    if (!deps_.ladder) return {};
    if (auto l = deps_.ladder->ladder(camera))
      for (const auto& s : l->steps)
        if (s.stream == channel) return s.profile;
    return {};
  }

  static const json* field(const json& j, const char* key) {
    auto it = j.find(key);
    return it == j.end() ? nullptr : &*it;
  }

  void openLive(uint32_t sid, const json& j) {
    const OpenLiveRequest req = parseOpenLive(j);
    const std::string &camera = req.camera, &stream = req.stream;
    const bool prefetch = req.prefetch;
    if (!streamIdFree(sid) || !req.shapeOk())
      return error(sid, "bad_request", "stream_id(1~0xFFFFFF) · camera · stream(auto|main|sub) 가 틀렸다");
    if (!streamRoom(sid, prefetch)) return;
    Grant grant;
    if (!openTicket(sid, req.ticket, grant)) return;
    if (!allowLive(camera, grant)) return error(sid, "forbidden", "이 카메라의 라이브 권한이 없다");
    // auto 는 sub(라이브 채널)로 처리한다(계약 2). tile_px 가 있으면 스트림 사다리로 단계를 고른다(PRD R20).
    int ch = stream == "main" ? 0 : 1;
    std::optional<live::LadderStep> step;
    if (stream == "auto" && deps_.ladder && req.tile_px) {
      if (auto ladder = deps_.ladder->ladder(camera))
        step = live::pickStep(*ladder, req.tile_px->value("h", 0), deps_.live.activeStreams(camera));
      if (step && step->stream >= 0) ch = step->stream;
    }
    Live lv{0, camera, ch, step, step ? std::string() : profileOf(camera, ch)};
    lv.sub = subscribeLive(sid, lv, prefetch, /*measure_start=*/true);
    live_.emplace(sid, std::move(lv));
    if (prefetch) prefetch_.insert(sid);
    revocation_.addStream(this, sid, {StreamKind::live, {camera}, nullptr});
  }

  // paused 면 채널 · GOP 캐시만 잡아 두고 프레임은 버린다. STREAM_INFO 는 보낸다 — play 전에 디코더를 준비하게.
  // measure_start: OPEN_LIVE 로 바로 보는 구독 — 첫 표시 FRAME 으로 라이브 시작 표본을 하나 남긴다(R18.4).
  uint64_t subscribeLive(uint32_t sid, const Live& lv, bool paused, bool measure_start = false) {
    auto info_sent = std::make_shared<bool>(false);  // 구독 스레드 하나에서만 쓴다
    auto start_pending = std::make_shared<bool>(measure_start && !paused);  // 같은 스레드에서만
    std::weak_ptr<Connection> weak = shared_from_this();
    return deps_.live.subscribeDelivery(
        lv.camera, lv.channel,
        [weak, sid, camera = lv.camera, info_sent, step = lv.step, profile = lv.profile, paused,
         cam_latency = latency_.camera(lv.camera), start_pending, open_us = nvr::monotonicUs(),
         warm = latency_.camera(lv.camera, "start_warm"),
         cold = latency_.camera(lv.camera, "start_cold")](const live::LiveHub::Delivery& d) {
          auto self = weak.lock();
          if (!self) return true;
          // 화면 잠금 동안은 보내지 않는다 — false 로 버려 풀린 뒤 다음 IDR 부터 받게 한다.
          if (self->lock_.load() == kScreenLock) return false;
          // 송신 큐가 2MB 또는 300 ms 분량을 넘으면 이 프레임을 버리고 LiveHub 가 다음 IDR 까지 건너뛰게 한다.
          if (!paused && (!self->writable() || self->liveBacklogged())) return false;
          const nvr::Frame& f = *d.frame;
          if (d.params || !*info_sent) {
            json info = liveInfo(sid, camera, d.params, f);
            if (step) {
              info["profile"] = step->profile;
              info["width"] = step->width;
              info["height"] = step->height;
            } else if (!profile.empty()) {
              info["profile"] = profile;
            }
            self->send(proto::encodeJson(proto::MsgType::StreamInfo, sid, info));
            *info_sent = true;
          }
          if (paused) return true;
          uint32_t flags = 0;
          if (f.key) flags |= proto::kFrameKey;
          if (f.discontinuity) flags |= proto::kFrameDiscontinuity;
          if (d.catch_up) flags |= proto::kFrameCatchUp;
          std::shared_ptr<LatencyRecorder> start_rec;
          if (*start_pending && !d.catch_up) {
            *start_pending = false;
            start_rec = d.rx_us && d.rx_us < open_us ? warm : cold;  // GOP 캐시에서 나온 프레임인가
          }
          // tx_us 는 write() 가 송신 직전에 채운다.
          self->send(proto::encodeFrame(sid, {f.ts_us, flags, f.codec, std::pair{d.rx_us, int64_t{0}}}, f.data), true,
                     d.catch_up ? 0 : d.rx_us, cam_latency, start_rec, open_us);
          return true;
        });
  }

  // 라이브 play · pause: 새 구독을 먼저 만들고 옛 구독을 놓는다 — 구독 수가 0 으로 떨어지지 않아 채널이 닫히지 않고,
  // play 의 새 구독은 GOP 캐시부터 곧바로 받는다.
  void controlLive(uint32_t sid, Live& lv, const std::string& op) {
    if (op != "play" && op != "pause") return error(sid, "bad_request", "라이브 스트림은 play · pause 만 받는다: " + op);
    const bool pause = op == "pause";
    if (pause == (prefetch_.count(sid) > 0)) return;  // 이미 그 상태
    if (pause && prefetch_.size() >= kMaxPrefetch)
      return error(sid, "stream_limit", "연결당 prefetch 스트림 수를 넘었다", false, {{"limit", kMaxPrefetch}});
    const uint64_t old = lv.sub;
    lv.sub = subscribeLive(sid, lv, pause);
    deps_.live.unsubscribe(old);
    if (pause)
      prefetch_.insert(sid);
    else
      prefetch_.erase(sid);
  }

  void openPlayback(uint32_t sid, const json& j) {
    const OpenPlaybackRequest req = parseOpenPlayback(j);
    const auto& cameras = req.cameras;
    const int64_t start = req.start_us;
    const double speed = req.speed;
    const json* tickets = req.tickets;
    if (!streamIdFree(sid) || cameras.empty() || cameras.size() > playback::PlaybackSession::kMaxCameras ||
        !playback::validSpeed(speed) || (tickets && !tickets->is_object()) || req.via.empty())
      return error(sid, "bad_request", "stream_id(1~0xFFFFFF) · cameras(1~16) · speed · tickets · via 가 틀렸다");
    if (!streamRoom(sid, false)) return;
    const int64_t now = this->now();
    std::vector<int64_t> floors, ceils;
    std::vector<Grant> grants;
    for (const auto& cam : cameras) {
      Grant grant;
      if (!openTicket(sid, tickets ? field(*tickets, cam.c_str()) : nullptr, grant)) return;
      auto range = playbackRange(cam, now, grant);
      if (!range) return error(sid, "forbidden", "재생 권한이 없는 카메라가 있다: " + cam);
      if (start < range->from || start > range->to)
        return error(sid, "playback_limit", "재생할 수 있는 구간 밖이다: " + cam);
      floors.push_back(range->from);
      ceils.push_back(range->to);
      grants.push_back(std::move(grant));
    }
    std::vector<std::string> profiles;  // 녹화 채널(0)의 프로파일 토큰 — STREAM_INFO profile(U-054 K7)
    for (const auto& cam : cameras) profiles.push_back(profileOf(cam, 0));
    std::weak_ptr<Connection> weak = shared_from_this();
    auto position = std::make_shared<std::atomic<int64_t>>(start);
    auto session = std::make_unique<playback::PlaybackSession>(
        deps_.index, deps_.keys, playback::PlaybackSession::Options{sid, cameras, floors, start, speed, 0, ceils, profiles},
        [weak, position](std::vector<uint8_t> msg) {
          notePlaybackPosition(msg, *position);
          if (auto self = weak.lock()) self->send(std::move(msg));
        },
        [weak] {
          // 세션이 잠긴 동안은 송신 큐가 찬 것처럼 시계를 멈춘다(풀리면 그 자리부터 이어 간다, R8.6).
          auto self = weak.lock();
          return !self || (self->writable() && self->lock_.load() == kUnlocked);
        });
    session->start();
    for (const auto& cam : cameras) auditPlaybackView(cam, start, speed, req.via);
    playback_[sid] = Playback{std::move(session), cameras, std::move(grants), position};
    revocation_.addStream(this, sid, {StreamKind::playback, cameras, position});
  }

  // 재생할 수 있는 구간 안인가 — 아니면 ERROR{playback_limit} 를 보내고 false. 하한은 부를 때마다 다시 계산한다(R8.8).
  bool playbackAllowedAt(uint32_t sid, const Playback& pb, int64_t ts) {
    const int64_t now = this->now();
    for (size_t i = 0; i < pb.cameras.size(); ++i) {
      auto range = playbackRange(pb.cameras[i], now, pb.grants[i]);
      if (!range || ts < range->from || ts > range->to) {
        error(sid, "playback_limit", "재생할 수 있는 구간 밖이다: " + pb.cameras[i]);
        return false;
      }
    }
    return true;
  }

  void control(uint32_t sid, const json& j) {
    const std::string op = j.value("op", "");
    if (auto lv = live_.find(sid); lv != live_.end()) return controlLive(sid, lv->second, op);
    auto it = playback_.find(sid);
    if (it == playback_.end()) return error(sid, "not_found", "열린 스트림이 아니다");
    auto& pb = it->second;
    if (op == "play") {
      if (!playbackAllowedAt(sid, pb, pb.position->load())) return;
      return pb.session->play();
    }
    if (op == "pause") return pb.session->pause();
    if (op == "seek") {
      const int64_t ts = j.at("value").get<int64_t>();
      if (!playbackAllowedAt(sid, pb, ts)) return;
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
    revocation_.removeStream(this, sid);
    if (auto it = live_.find(sid); it != live_.end()) {
      deps_.live.unsubscribe(it->second.sub);
      live_.erase(it);
      prefetch_.erase(sid);
    }
    if (auto it = playback_.find(sid); it != playback_.end()) {
      it->second.session->stop();
      playback_.erase(it);
    }
  }

  asio::any_io_executor ex_;
  std::optional<tcp::socket> plain_;                      // 둘 중 하나만 있다
  std::optional<asio::ssl::stream<tcp::socket>> tls_;
  asio::steady_timer timer_;
  asio::ip::address peer_;
  MediaDeps& deps_;
  LatencyRecorder& latency_;
  Admission& admission_;
  Revocation& revocation_;
  bool unauth_counted_ = true;
  std::function<void(Connection*)> on_closed_;
  std::array<uint8_t, 64 * 1024> rbuf_{};
  proto::Decoder dec_;
  std::deque<Out> wq_;
  std::atomic<int64_t> backlog_since_{0};  // 보내지 못한 가장 오래된 라이브 프레임을 넣은 때(steady, 0 = 없음)
  bool writing_ = false;
  bool close_after_write_ = false;
  bool finishing_ = false;  // finish() 뒤 — 송신 쪽을 닫았다
  bool closed_ = false;
  std::atomic<size_t> queued_{0};
  Clock::time_point last_rx_;
  double tokens_ = 0;
  Clock::time_point bucket_at_;
  std::optional<auth::Principal> principal_;
  std::atomic<int> lock_{kUnlocked};  // 세션 잠금(R8.6) — io 스레드가 쓰고 구독 · 재생 스레드가 읽는다
  std::optional<MediaTicket> hello_ticket_;
  std::string session_id_;  // HELLO_OK 의 세션(비면 인증 전)
  std::string end_reason_;  // client.disconnect 의 사유
  std::map<uint32_t, Live> live_;
  std::set<uint32_t> prefetch_;  // live_ 가운데 프레임을 보내지 않는 것(prefetch 로 열었거나 pause)
  std::map<uint32_t, Playback> playback_;
};

struct MediaServer::Impl {
  explicit Impl(MediaDeps d) : deps(d) {}

  void accept() {
    acceptor->async_accept([this](asio::error_code ec, tcp::socket sock) {
      if (ec) return;  // 닫혔다
      asio::error_code ep_ec;
      const auto peer = sock.remote_endpoint(ep_ec);
      if (ep_ec || (deps.accept_filter && !deps.accept_filter(peer.address().to_string())) ||
          !admission.admit(peer.address())) {
        sock.close(ep_ec);  // 미인증 상한 · HELLO 실패 차단 — 핸드셰이크 전에 닫는다
        return accept();
      }
      asio::ssl::context* ctx = deps.tls ? &deps.tls->asioServerContext() : nullptr;
      auto on_closed = [this](Connection* gone) {
        for (auto it = conns.begin(); it != conns.end(); ++it)
          if (it->get() == gone) {
            // 지금 그 연결의 처리기 안일 수 있으므로 놓아 주는 것은 다음 차례로 미룬다.
            asio::post(io, [keep = *it] {});
            conns.erase(it);
            conn_count = conns.size();
            break;
          }
      };
      auto c = std::make_shared<Connection>(std::move(sock), ctx, peer.address(), deps, latency, admission, revocation,
                                            fence, std::move(on_closed));
      conns.insert(c);
      conn_count = conns.size();
      c->start();
      accept();
    });
  }

  MediaDeps deps;
  LatencyRecorder latency;
  Admission admission;  // io 스레드에서만
  asio::io_context io;
  Revocation revocation{deps, io};  // io 스레드에서만(알림은 io 로 넘겨 받는다)
  std::optional<tcp::acceptor> acceptor;
  std::set<std::shared_ptr<Connection>> conns;  // io 스레드에서만
  std::atomic<size_t> conn_count{0};             // conns.size() — 자체시험이 다른 스레드에서 읽는다
  FenceGate fence;
  asio::steady_timer fence_timer{io};  // fenced 유예(io 스레드에서만)
  std::atomic<bool> listening{false};
  std::thread thread;
  std::atomic<uint16_t> port{0};
};

MediaServer::MediaServer(MediaDeps deps) : impl_(std::make_unique<Impl>(deps)) {}

MediaServer::~MediaServer() { stop(); }

bool MediaServer::start(const std::string& host, uint16_t port) {
  if (impl_->thread.joinable()) return false;
  // 7081 은 개발 빌드(NVR_INSECURE_DEV)에서도 평문으로 열지 않는다 — 개발 평문은 7080 REST 만(결정 H · PRD 140).
  // allow_plain 은 시험 fixture 전용이다.
  if (!impl_->deps.tls && !impl_->deps.allow_plain) {
    nvr::log::json({{"level", "error"}, {"msg", "Media: TLS 공급자 없이는 열지 않는다"}});
    return false;
  }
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
  impl_->revocation.start();
  impl_->listening = true;
  // 처리기 하나에서 나온 예외로 프로세스가 끝나지 않게 한다 — 남기고 나머지 연결을 이어 처리한다.
  impl_->thread = std::thread([this] {
    for (;;) {
      try {
        impl_->io.run();
        return;
      } catch (const std::exception& e) {
        nvr::log::json({{"level", "critical"}, {"event", "media.handler_failed"}, {"error", e.what()}});
      }
    }
  });
  return true;
}

void MediaServer::stop() {
  if (!impl_->thread.joinable()) return;
  asio::post(impl_->io, [this] {
    asio::error_code ec;
    impl_->acceptor->close(ec);
    impl_->revocation.stop();
    auto conns = impl_->conns;  // close 가 conns 를 고친다
    for (auto& c : conns) c->close("server_stop");
    impl_->io.stop();
  });
  impl_->thread.join();
  impl_->listening = false;
}

json MediaServer::userStreams(const std::string& user_id) {
  auto done = std::make_shared<std::promise<json>>();
  auto fut = done->get_future();
  asio::post(impl_->io, [this, user_id, done] {
    json out = json::array();
    for (const auto& s : impl_->revocation.streamsOf(user_id))
      out.push_back({{"token_hash", s.token_hash},
                     {"stream_id", s.stream_id},
                     {"kind", s.kind == StreamKind::live ? "live" : "playback"},
                     {"cameras", s.cameras}});
    done->set_value(std::move(out));
  });
  if (fut.wait_for(std::chrono::seconds(2)) != std::future_status::ready) return json::array();
  return fut.get();
}

void MediaServer::setFenced(bool fenced, std::chrono::milliseconds grace, const std::string& active_url) {
  {
    std::lock_guard lk(impl_->fence.mu);
    impl_->fence.active_url = active_url;
  }
  if (impl_->fence.on.exchange(fenced) == fenced) return;  // 바뀌지 않았다 — 유예를 다시 걸지 않는다
  nvr::log::json({{"event", "media.fenced"}, {"fenced", fenced}, {"grace_ms", grace.count()}});
  asio::post(impl_->io, [this, fenced, grace] {
    impl_->fence_timer.cancel();
    if (!fenced) return;
    impl_->fence_timer.expires_after(grace);
    impl_->fence_timer.async_wait([this](asio::error_code ec) {
      if (ec || !impl_->fence.on) return;
      auto conns = impl_->conns;  // 닫기가 conns 를 고친다
      for (auto& c : conns) c->fenceClose();
    });
  });
}

bool MediaServer::selfTest(std::string* detail) const {
  if (!impl_->listening || !impl_->thread.joinable()) {
    *detail = "Media 수신 소켓이 열려 있지 않다";
    return false;
  }
  *detail = "포트 " + std::to_string(impl_->port.load()) + " 수신 · 연결 " + std::to_string(impl_->conn_count.load()) + "개";
  return true;
}

uint16_t MediaServer::port() const { return impl_->port; }

LatencyStats MediaServer::liveLatency() const { return impl_->latency.stats(); }
LatencyStats MediaServer::liveLatency(const std::string& camera) const { return impl_->latency.cameraStats(camera); }
LiveStartStats MediaServer::liveStart(const std::string& camera) const {
  return {impl_->latency.cameraStats(camera, "start_warm"), impl_->latency.cameraStats(camera, "start_cold")};
}

json latencyJson(const LatencyStats& s) {
  return {{"count", s.count}, {"p50_us", s.p50_us}, {"p95_us", s.p95_us}, {"p99_us", s.p99_us}, {"max_us", s.max_us}};
}

json liveStartJson(const LiveStartStats& s) { return {{"warm", latencyJson(s.warm)}, {"cold", latencyJson(s.cold)}}; }

}  // namespace nvr::server::media
