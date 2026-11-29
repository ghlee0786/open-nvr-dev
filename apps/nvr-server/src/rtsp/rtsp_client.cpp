#include "rtsp/rtsp_client.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <random>

#include <asio.hpp>
#include <asio/ssl.hpp>

#include "nvrcore/encoding.h"
#include "nvrcore/nal.h"
#include "nvrcore/time.h"
#include "rtsp/auth.h"
#include "rtsp/depacketizer.h"
#include "rtsp/frame_pool.h"
#include "rtsp/rtcp.h"
#include "rtsp/rtsp_message.h"
#include "rtsp/sdp.h"

namespace nvr::server::rtsp {

namespace {

using Clock = std::chrono::steady_clock;
using asio::ip::tcp;
using asio::ip::udp;

// 한 번에 크게 읽는다 — 읽기 한 번에 여러 RTP 패킷 · AU 를 처리해 시스템 호출 수를 줄인다(PRD R18).
constexpr size_t kReadChunk = 256 * 1024;
constexpr int kSocketRcvBuf = 4 * 1024 * 1024;  // PRD R3.4-6
constexpr int kResponseTimeoutMs = 10000;
constexpr int kRrIntervalMs = 5000;
constexpr int kRtpCheckMs = 250;
constexpr int64_t kSkewWarnMs = 2000;        // |camera.clock_skew_ms| 가 이보다 크면 camera.clock_skew(R2.4)
constexpr int64_t kKeyDeadlineMinMs = 2000;
// auth.reuse=false(캐시 nonce 를 거절한 서버)를 다시 시험해 보는 간격 — 펌웨어 · 설정이 바뀐 카메라가 R3.4-1 선제 인증을 되찾게.
constexpr int64_t kNonceRetryUs = 24LL * 3600 * 1'000'000;  // fast_start 첫 키프레임 마감의 하한(R3.4-1)
constexpr uint32_t kAacFrameSamples = 1024;

struct ParsedUrl {
  std::string host, port, user, password, url;  // url 은 자격 증명을 뺀 것
  bool tls = false;                             // rtsps://
};

std::string percentDecode(std::string_view s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
        std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
      out += static_cast<char>(std::stoi(std::string(s.substr(i + 1, 2)), nullptr, 16));
      i += 2;
    } else {
      out += s[i];
    }
  }
  return out;
}

std::optional<ParsedUrl> parseUrl(const std::string& url) {
  ParsedUrl u;
  auto hasScheme = [&](std::string_view sc) {
    return url.size() > sc.size() && iequals(std::string_view(url).substr(0, sc.size()), sc);
  };
  u.tls = hasScheme("rtsps://");
  if (!u.tls && !hasScheme("rtsp://")) return std::nullopt;
  const std::string scheme = u.tls ? "rtsps://" : "rtsp://";
  std::string rest = url.substr(scheme.size());
  size_t slash = rest.find('/');
  std::string authority = rest.substr(0, slash), path = slash == std::string::npos ? "" : rest.substr(slash);
  if (size_t at = authority.rfind('@'); at != std::string::npos) {
    std::string cred = authority.substr(0, at);
    authority = authority.substr(at + 1);
    size_t colon = cred.find(':');
    u.user = percentDecode(cred.substr(0, colon));
    if (colon != std::string::npos) u.password = percentDecode(cred.substr(colon + 1));
  }
  u.port = u.tls ? "322" : "554";
  if (!authority.empty() && authority.front() == '[') {  // IPv6 리터럴
    size_t close = authority.find(']');
    if (close == std::string::npos) return std::nullopt;
    u.host = authority.substr(1, close - 1);
    if (close + 1 < authority.size() && authority[close + 1] == ':') u.port = authority.substr(close + 2);
  } else {
    size_t colon = authority.rfind(':');
    u.host = authority.substr(0, colon);
    if (colon != std::string::npos) u.port = authority.substr(colon + 1);
  }
  if (u.host.empty() || u.port.empty()) return std::nullopt;
  u.url = scheme + authority + path;
  return u;
}

std::string classify(int status) {
  switch (status) {
    case 401: case 403: case 407:
      return "auth";
    case 404: case 410: case 454:
      return "not_found";
    case 400: case 405: case 406: case 415: case 451: case 455: case 457: case 458: case 459: case 461: case 501:
    case 505: case 551:
      return "unsupported";
    case 453: case 503:  // 세션 · 대역 한도(R20.2 실측 한도)
      return "session_limit";
    default:
      return "server_error";
  }
}

// 오디오 트랙의 코덱. AAC 는 RFC 3640 mpeg4-generic(AU 헤더를 벗긴다), G.711 은 페이로드 그대로(PRD R3.2).
nvr::Codec audioCodec(const SdpMedia& m) {
  if (m.encoding == "MPEG4-GENERIC") return nvr::Codec::AAC;
  if (m.encoding == "PCMU" || (m.encoding.empty() && m.payload_type == 0)) return nvr::Codec::G711U;
  if (m.encoding == "PCMA" || (m.encoding.empty() && m.payload_type == 8)) return nvr::Codec::G711A;
  return nvr::Codec::Unknown;
}

const SdpMedia* audioTrack(const SdpSession& s) {
  for (const auto& m : s.media)
    if (m.media == "audio" && audioCodec(m) != nvr::Codec::Unknown) return &m;
  return nullptr;
}

// RFC 3640 AU 헤더 구역을 풀어 AU(AAC 프레임)들을 낸다.
std::vector<std::span<const uint8_t>> splitAac(std::span<const uint8_t> pl, int size_len, int index_len, int delta_len) {
  std::vector<std::span<const uint8_t>> out;
  if (pl.size() < 2) return out;
  const size_t header_bits = static_cast<size_t>(pl[0]) << 8 | pl[1];
  size_t data = 2 + (header_bits + 7) / 8, bit = 0;
  if (data > pl.size()) return out;
  auto read = [&](int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; ++i, ++bit) v = v << 1 | ((pl[2 + bit / 8] >> (7 - bit % 8)) & 1);
    return v;
  };
  for (bool first = true; bit + size_len + (first ? index_len : delta_len) <= header_bits; first = false) {
    const size_t size = read(size_len);
    read(first ? index_len : delta_len);
    if (data + size > pl.size()) break;
    out.push_back(pl.subspan(data, size));
    data += size;
  }
  return out;
}

// 첫 RTP 페이로드의 NAL 헤더가 코덱에 맞는가(PRD R3.4-1 런타임 검사). H.264 는 카메라가 실제로 보내는 형식(슬라이스 ·
// IDR · SEI · SPS · PPS · AUD · 끝 표시 · 채움 · STAP-A · FU-A)만, H.265 는 정의된 형식(AP · FU 포함) · nuh_layer_id 0 ·
// TemporalId ≥ 1 만 받는다 — 다른 코덱의 머리 바이트는 대부분 여기서 걸린다. 못 거른 것은 첫 키프레임 마감이 잡는다.
bool nalHeaderFits(nvr::Codec codec, std::span<const uint8_t> pl) {
  if (pl.empty() || (pl[0] & 0x80)) return false;
  if (codec == nvr::Codec::H264) {
    const int t = pl[0] & 0x1F;
    return t == 1 || (t >= 5 && t <= 12) || t == 24 || t == 28;
  }
  if (codec == nvr::Codec::H265) {
    if (pl.size() < 2) return false;
    const int t = (pl[0] >> 1) & 0x3F, layer = (pl[0] & 1) << 5 | pl[1] >> 3, tid = pl[1] & 7;
    const bool known = t <= 9 || (t >= 16 && t <= 21) || (t >= 32 && t <= 40) || t == 48 || t == 49;
    return known && layer == 0 && tid >= 1;
  }
  return true;
}

// RTP 페이로드에 대역 내 파라미터셋(H.264 SPS · PPS, H.265 VPS · SPS · PPS)이 있는가 — 캐시의 inband_ps(R3.4-1)
bool hasInbandParamSet(nvr::Codec codec, std::span<const uint8_t> pl) {
  const bool h265 = codec == nvr::Codec::H265;
  const size_t hdr = h265 ? 2 : 1;
  if (pl.size() <= hdr) return false;
  auto ps = [h265](uint8_t type_byte, bool fu) {
    const int t = h265 ? (fu ? type_byte & 0x3F : (type_byte >> 1) & 0x3F) : type_byte & 0x1F;
    return h265 ? t >= 32 && t <= 34 : t == 7 || t == 8;
  };
  const int t = h265 ? (pl[0] >> 1) & 0x3F : pl[0] & 0x1F;
  if (t == (h265 ? 48 : 24)) {  // AP · STAP-A: [크기 16비트][NAL]…
    for (size_t off = hdr; off + 2 < pl.size();) {
      const size_t n = static_cast<size_t>(pl[off]) << 8 | pl[off + 1];
      if (n == 0 || off + 2 + n > pl.size()) break;
      if (ps(pl[off + 2], false)) return true;
      off += 2 + n;
    }
    return false;
  }
  if (t == (h265 ? 49 : 28)) return (pl[hdr] & 0x80) && ps(pl[hdr], true);  // FU 시작 조각의 원래 형식
  return ps(pl[0], false);
}

std::string statusText(const RtspMessage& m) { return std::to_string(m.status) + " " + m.reason; }

// "a=1;b=2" 꼴 헤더(Session · Transport)에서 이름의 값
std::string headerParam(std::string_view header, std::string_view name) {
  size_t pos = 0;
  while (pos <= header.size()) {
    size_t semi = header.find(';', pos);
    std::string_view part = header.substr(pos, semi == std::string_view::npos ? std::string_view::npos : semi - pos);
    while (!part.empty() && part.front() == ' ') part.remove_prefix(1);
    size_t eq = part.find('=');
    if (iequals(part.substr(0, eq), name)) return eq == std::string_view::npos ? "" : std::string(part.substr(eq + 1));
    if (semi == std::string_view::npos) break;
    pos = semi + 1;
  }
  return {};
}

// "0-1" → (0, 1)
bool parseRange(const std::string& s, int& a, int& b) {
  size_t dash = s.find('-');
  try {
    a = std::stoi(s.substr(0, dash));
    b = dash == std::string::npos ? a + 1 : std::stoi(s.substr(dash + 1));
    return true;
  } catch (...) {
    return false;
  }
}

}  // namespace

int64_t monotonicUs() {
  return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count();
}

const char* stageName(Stage s) {
  switch (s) {
    case Stage::Resolve: return "RESOLVE";
    case Stage::TcpConnect: return "TCP_CONNECT";
    case Stage::Tls: return "TLS";
    case Stage::Options: return "OPTIONS";
    case Stage::Describe: return "DESCRIBE";
    case Stage::Auth: return "AUTH";
    case Stage::Setup: return "SETUP";
    case Stage::Play: return "PLAY";
    case Stage::FirstRtp: return "FIRST_RTP";
    case Stage::FirstKeyframe: return "FIRST_KEYFRAME";
    case Stage::Streaming: return "STREAMING";
    case Stage::Failed: return "FAILED";
  }
  return "";
}

// stats() · cache() 는 다른 스레드에서도 읽으므로 세션과 따로 잠근다.
struct RtspClient::Shared {
  mutable std::mutex mu;
  Stats stats;
  nlohmann::json cache;
};

struct Callbacks {
  std::function<void(const StageEvent&)> on_stage;
  std::function<void(const nvr::StreamParams&)> on_stream_info;
  std::function<void(nvr::Frame&&)> on_frame;
  std::function<void(const std::string&, const std::string&)> on_closed;
  std::function<void(std::shared_ptr<const nvr::Frame>, int64_t)> on_shared_frame;
  std::function<void(const nlohmann::json&)> on_cache;
  std::function<void(int64_t)> on_clock_skew;
  std::function<void(const std::string&, const std::string&)> on_auth;
  std::function<void(const std::string&)> on_identity_mismatch;
  std::function<void(const std::vector<Challenge>&)> on_challenge;
};

// 시도 한 번. 모든 핸들러는 strand 에서 돈다.
class RtspClient::Session : public std::enable_shared_from_this<RtspClient::Session> {
 public:
  Session(asio::io_context& io, RtspOptions opts, Callbacks cb, std::shared_ptr<Shared> shared)
      : strand_(asio::make_strand(io)),
        opts_(std::move(opts)),
        cb_(std::move(cb)),
        shared_(std::move(shared)),
        resolver_(strand_),
        sock_(strand_),
        connect_timer_(strand_),
        response_timer_(strand_),
        keepalive_timer_(strand_),
        rtp_timer_(strand_),
        rr_timer_(strand_),
        key_timer_(strand_),
        rtp_sock_(strand_),
        rtcp_sock_(strand_),
        auth_(opts_.username, opts_.password, opts_.sha256_hex) {}

  void start() {
    asio::post(strand_, [self = shared_from_this()] { self->run(); });
  }

  // 콜백이 도는 중이면 끝날 때까지 기다린다 → 돌아온 뒤로는 콜백이 없다. 콜백 안에서 불러도 된다(재귀 잠금).
  void stop() {
    {
      std::lock_guard lk(cb_mu_);
      stopped_ = true;
    }
    asio::post(strand_, [self = shared_from_this()] {
      if (self->finished_) return;
      self->finished_ = true;
      self->teardown();
      self->closeAll();
    });
  }

 private:
  using Handler = std::function<void(const RtspMessage&, bool sent_auth)>;
  struct Pending {
    std::string method;
    bool sent_auth = false;
    Handler handler;
  };

  // ------------------------------------------------------------ 단계 · 실패

  int64_t elapsedUs() const {
    return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0_).count();
  }

  // stop 과 같은 잠금 아래에서 부른다 — stop 이 돌아온 뒤 콜백이 끼어들지 않게.
  template <class F>
  void emit(F&& f) {
    std::lock_guard lk(cb_mu_);
    if (!stopped_) f();
  }

  void stage(Stage s, bool ok, std::string detail = {}, bool skipped = false, std::string failure_class = {}) {
    if (!cb_.on_stage) return;
    StageEvent e;
    e.stage = s;
    e.t_us = elapsedUs();
    e.ok = ok;
    e.skipped = skipped;
    e.detail = std::move(detail);
    e.failure_class = std::move(failure_class);
    emit([&] { cb_.on_stage(e); });
  }

  // at 이 있으면 그 단계를 실패로 남기고 FAILED 를 낸 뒤 연결을 닫고 on_closed 를 부른다.
  void fail(std::optional<Stage> at, const std::string& cls, const std::string& detail) {
    if (finished_) return;
    finished_ = true;
    if (at) stage(*at, false, detail, false, cls);
    std::string full = at ? std::string(stageName(*at)) + ": " + detail : detail;
    stage(Stage::Failed, false, full, false, cls);
    closeAll();
    if (cb_.on_closed) emit([&] { cb_.on_closed(cls, full); });
  }

  void closeAll() {
    std::error_code ec;
    resolver_.cancel();
    sock_.close(ec);
    rtp_sock_.close(ec);
    rtcp_sock_.close(ec);
    connect_timer_.cancel();
    response_timer_.cancel();
    keepalive_timer_.cancel();
    rtp_timer_.cancel();
    rr_timer_.cancel();
    key_timer_.cancel();
    pending_.clear();
    wq_.clear();
  }

  // 정상 종료 때 TEARDOWN 을 한 번 보낸다. 닫기 직전이라 기다리지 않고 보낼 수 있는 만큼만 쓴다.
  // 다른 쓰기가 진행 중이면 그 프레임 한가운데에 끼어들게 되므로 보내지 않는다(서버는 연결 종료로 세션을 정리한다).
  // RTSPS 는 보내지 않는다 — 평문 바이트를 TLS 연결에 쓸 수 없다(서버는 연결 종료로 세션을 정리한다).
  void teardown() {
    if (tls_stream_ || session_id_.empty() || !sock_.is_open() || writing_) return;
    std::string r = buildRequest("TEARDOWN", aggregate_url_, {}, nullptr);
    std::error_code ec;
    sock_.non_blocking(true, ec);
    sock_.write_some(asio::buffer(r), ec);
  }

  // ------------------------------------------------------------ 연결

  void run() {
    if (stopped_) return;
    t0_ = Clock::now();
    auto u = parseUrl(opts_.url);
    if (!u) return fail(Stage::Resolve, "unsupported", "rtsp:// · rtsps:// URL 이 아니다");
    if (!u->tls && opts_.require_tls)
      return fail(Stage::Resolve, "unsupported", "인증 구성: 평문 RTSP(rtsp://)는 받지 않는다 — rtsps:// 가 필요하다");
    if (u->tls) opts_.tcp = true;  // RTSPS 의 RTP 는 interleaved(TCP)만
    tls_ = u->tls;
    url_ = u->url;
    host_ = u->host;
    port_ = u->port;
    if (opts_.username.empty() && !u->user.empty()) auth_ = Authenticator(u->user, u->password, opts_.sha256_hex);
    // 캐시는 DB 에서 온 값이다 — 모양이 틀리면(null · 숫자 등) 예외가 io 스레드를 넘어가지 않게 캐시 없이 간다.
    try {
      useCache();
    } catch (const nlohmann::json::exception&) {
      use_cache_ = fast_start_ = preemptive_ = false;
      auth_.clear();
    }
    connect();
  }

  // 캐시가 있으면 OPTIONS 를 건너뛰고, 자격 증명이 있으면 캐시의 challenge 로 Authorization 을 미리 싣는다.
  void useCache() {
    const auto& c = opts_.cache;
    if (!c.is_object() || c.empty()) return;
    use_cache_ = true;
    // 앞 연결에서 연달아 보낸 PLAY 가 거절된 서버면 차례로 보낸다(R3.4-2).
    setup_pipelining_ = c.value("setup_pipelining", true);
    if (auth_.hasCredentials() && c.contains("auth") && c["auth"].is_object()) {
      const auto& a = c["auth"];
      Challenge ch;
      ch.scheme = a.value("scheme", "");
      ch.realm = a.value("realm", "");
      ch.nonce = a.value("nonce", "");
      ch.opaque = a.value("opaque", "");
      ch.algorithm = a.value("algorithm", "");
      if (ch.scheme == "digest") ch.qop = a.value("qop", "");
      // 캐시 nonce 를 거절한 적 있는 서버(nonce 를 연결마다 새로 만든다 — mediamtx 등)는 선제 인증 · fast_start 를 건너뛰고
      // 같은 연결에서 DESCRIBE 401 한 번으로 challenge 를 받는다(R3.4-1 — 추가 연결 0, 정확성 리뷰 J1).
      // 끈 지 kNonceRetryUs 가 지나면 한 번 다시 써 본다(정확성 재리뷰 N1 — 한 번의 거절로 영구히 끄지 않는다).
      nonce_off_us_ = a.value("reuse_off_us", int64_t{0});
      nonce_reusable_ = a.value("reuse", true) || nvr::nowUs() - nonce_off_us_ >= kNonceRetryUs;
      preemptive_ = nonce_reusable_ && allowedChallenge(ch, opts_.auth_policy) && auth_.setChallenge(ch);
    }
    if (opts_.fast_start && nonce_reusable_ && c.contains("controls") && c["controls"].is_object())
      fast_start_ = applyCachedSdp();
  }

  void connect() {
    const uint64_t gen = ++gen_;
    connect_timer_.expires_after(std::chrono::milliseconds(opts_.connect_timeout_ms));
    connect_timer_.async_wait([self = shared_from_this(), gen](std::error_code ec) {
      if (ec || gen != self->gen_ || self->finished_) return;
      self->fail(self->resolved_ ? Stage::TcpConnect : Stage::Resolve, "timeout",
                 std::to_string(self->opts_.connect_timeout_ms) + " ms 안에 연결하지 못했다");
    });
    resolved_ = false;
    resolver_.async_resolve(host_, port_, [self = shared_from_this(), gen](std::error_code ec,
                                                                           tcp::resolver::results_type results) {
      if (gen != self->gen_ || self->finished_) return;
      if (ec) return self->fail(Stage::Resolve, "network", self->host_ + ": " + ec.message());
      std::error_code literal;
      asio::ip::make_address(self->host_, literal);
      if (literal && self->opts_.check_address)  // 이름 — 풀린 주소가 모두 범위 안이어야 한다
        for (const auto& r : results)
          if (auto why = self->opts_.check_address(r.endpoint().address().to_string()))
            return self->fail(Stage::Resolve, "address_rejected", self->host_ + " → " + *why);
      self->resolved_ = true;
      self->stage(Stage::Resolve, true, results.begin()->endpoint().address().to_string());
      asio::async_connect(self->sock_, results, [self, gen](std::error_code ec2, const tcp::endpoint& ep) {
        if (gen != self->gen_ || self->finished_) return;
        if (ec2) {
          if (ec2 == asio::error::connection_refused) {
            std::lock_guard lk(self->shared_->mu);
            self->shared_->stats.connection_refused = true;
          }
          return self->fail(Stage::TcpConnect, "network", ec2.message());
        }
        self->connect_timer_.cancel();
        std::error_code ignore;
        self->sock_.set_option(tcp::no_delay(true), ignore);
        self->sock_.set_option(asio::socket_base::receive_buffer_size(kSocketRcvBuf), ignore);
        self->stage(Stage::TcpConnect, true, ep.address().to_string() + ":" + std::to_string(ep.port()));
        if (self->tls_) return self->startTls(gen);
        self->onTransportReady(gen);
      });
    });
  }

  void onTransportReady(uint64_t gen) {
    startRead(gen);
    if (after_connect_) {
      auto next = std::move(after_connect_);
      after_connect_ = nullptr;
      next();
    } else {
      beginHandshake();
    }
  }

  // RTSPS: TLS 핸드셰이크 → 서버 지문 판정(V10). 판정을 통과하기 전에는 요청(자격 증명)을 보내지 않는다.
  void startTls(uint64_t gen) {
    try {
      if (!tls_provider_) tls_provider_ = cameraTlsProvider(opts_.tls);
    } catch (const std::exception& e) {
      return fail(Stage::Tls, "unsupported", std::string("TLS 문맥을 만들지 못했다: ") + e.what());
    }
    tls_stream_ = std::make_shared<TlsStream>(sock_, tls_provider_->asioClientContext());
    if (!isIpLiteral(host_)) SSL_set_tlsext_host_name(tls_stream_->native_handle(), host_.c_str());
    if (opts_.tls.trust == "ca") tls_stream_->set_verify_callback(asio::ssl::host_name_verification(host_));
    connect_timer_.expires_after(std::chrono::milliseconds(opts_.connect_timeout_ms));
    connect_timer_.async_wait([self = shared_from_this(), gen](std::error_code ec) {
      if (ec || gen != self->gen_ || self->finished_) return;
      self->fail(Stage::Tls, "timeout",
                 std::to_string(self->opts_.connect_timeout_ms) + " ms 안에 TLS 핸드셰이크를 마치지 못했다");
    });
    tls_stream_->async_handshake(
        asio::ssl::stream_base::client, [self = shared_from_this(), gen, s = tls_stream_](std::error_code ec) {
          if (gen != self->gen_ || self->finished_) return;
          self->connect_timer_.cancel();
          SSL* ssl = s->native_handle();
          if (ec) {
            // ca 의 체인 · 호스트 이름 검증 실패는 서버 신원 문제다(identity), 그 밖은 연결 문제.
            const bool unverified = self->opts_.tls.trust == "ca" && SSL_get_verify_result(ssl) != X509_V_OK;
            if (unverified && self->cb_.on_identity_mismatch) {
              const auto info = nvr::tls::TlsProvider::sessionInfo(ssl);
              self->emit([&] { self->cb_.on_identity_mismatch(nvr::hexEncode(info.peer_cert_sha256)); });
            }
            return self->fail(Stage::Tls, unverified ? "identity" : "network", "TLS 핸드셰이크 실패: " + ec.message());
          }
          const auto info = nvr::tls::TlsProvider::sessionInfo(ssl);
          const std::string fp = nvr::hexEncode(info.peer_cert_sha256);
          if (auto why = judgePeer(self->opts_.tls, fp)) {
            if (self->cb_.on_identity_mismatch) self->emit([&] { self->cb_.on_identity_mismatch(fp); });
            return self->fail(Stage::Tls, "identity", *why);
          }
          self->stage(Stage::Tls, true,
                      info.version + " " + info.suite + " " + self->opts_.tls.trust + " " + fp.substr(0, 16));
          self->onTransportReady(gen);
        });
  }

  // 같은 시도 안에서 새 연결로 이어 간다(빠른 경로가 4xx 이거나 nonce 재시도 중 서버가 연결을 닫았을 때).
  void reconnect(std::function<void()> then) {
    std::error_code ec;
    sock_.close(ec);
    response_timer_.cancel();
    pending_.clear();
    wq_.clear();
    writing_ = false;
    parser_.reset();
    resume_ = nullptr;
    after_connect_ = std::move(then);
    tls_stream_.reset();  // 진행 중인 TLS 핸들러는 자기 스트림을 쥐고 있다
    sock_ = tcp::socket(strand_);
    connect();
  }

  void startRead(uint64_t gen) {
    auto buf = parser_.prepare(kReadChunk);
    auto handler = [self = shared_from_this(), gen, s = tls_stream_](std::error_code ec, size_t n) {
      if (gen != self->gen_ || self->finished_) return;
      if (ec) return self->onSocketError(ec);
      self->parser_.commit(n);
      self->rx_us_ = monotonicUs();  // 이번 읽기로 받은 RTP 패킷들의 수신 시각
      if (!self->drain()) return;
      self->startRead(gen);
    };
    if (tls_stream_)
      tls_stream_->async_read_some(asio::buffer(buf.data(), buf.size()), std::move(handler));
    else
      sock_.async_read_some(asio::buffer(buf.data(), buf.size()), std::move(handler));
  }

  // 받은 바이트를 메시지 · 인터리브 프레임으로 나눠 처리한다. 계속 읽을지 돌려준다.
  bool drain() {
    const uint64_t gen = gen_;
    for (;;) {
      if (finished_ || gen != gen_) return false;
      switch (parser_.next()) {
        case StreamParser::Item::NeedMore:
          return true;
        case StreamParser::Item::Error:
          fail(std::nullopt, "server_error", "RTSP 응답을 읽을 수 없다(헤더 · 본문이 너무 길다)");
          return false;
        case StreamParser::Item::Interleaved:
          if (parser_.channel() == rtp_ch_) onRtp(parser_.payload());
          else if (parser_.channel() == rtcp_ch_) onRtcp(parser_.payload());
          else if (audio_ok_ && parser_.channel() == audio_rtp_ch_) onAudioRtp(parser_.payload());
          else if (audio_ok_ && parser_.channel() == audio_rtcp_ch_) onAudioRtcp(parser_.payload());
          break;
        case StreamParser::Item::Message:
          // 핸들러가 reconnect 로 파서를 비울 수 있어 복사해서 넘긴다. 서버가 보내는 요청(ANNOUNCE 등)은 무시한다.
          if (!parser_.message().request) onResponse(RtspMessage(parser_.message()));
          break;
      }
    }
  }

  void onSocketError(const std::error_code& ec) {
    if (resume_) {  // nonce 재시도 중 서버가 연결을 닫았다 → 새 연결에서 한 번 더
      auto next = std::move(resume_);
      return reconnect(std::move(next));
    }
    const bool eof = ec == asio::error::eof;
    std::string what = eof ? "서버가 연결을 닫았다" : "연결 오류: " + ec.message();
    if (playing_) return fail(std::nullopt, "network", what);
    std::optional<Stage> at = Stage::TcpConnect;
    if (!pending_.empty()) at = stageOf(pending_.begin()->second.method);
    fail(at, "network", what);
  }

  // ------------------------------------------------------------ 요청 · 응답

  static Stage stageOf(const std::string& method) {
    if (method == "OPTIONS") return Stage::Options;
    if (method == "DESCRIBE") return Stage::Describe;
    if (method == "SETUP") return Stage::Setup;
    return Stage::Play;
  }

  std::string buildRequest(const std::string& method, const std::string& uri,
                           const std::vector<std::pair<std::string, std::string>>& headers, bool* sent_auth) {
    const int cseq = ++cseq_;
    std::string r = method + " " + uri + " RTSP/1.0\r\nCSeq: " + std::to_string(cseq) + "\r\nUser-Agent: nvr-server\r\n";
    if (auth_.active()) r += "Authorization: " + auth_.header(method, uri) + "\r\n";
    if (sent_auth) *sent_auth = auth_.active();
    if (!session_id_.empty()) r += "Session: " + session_id_ + "\r\n";
    for (const auto& [k, v] : headers) r += k + ": " + v + "\r\n";
    r += "\r\n";
    return r;
  }

  void request(const std::string& method, const std::string& uri,
               const std::vector<std::pair<std::string, std::string>>& headers, Handler handler) {
    Pending p;
    p.method = method;
    p.handler = std::move(handler);
    std::string r = buildRequest(method, uri, headers, &p.sent_auth);
    pending_[cseq_] = std::move(p);
    if (!playing_) armResponseTimer();
    send(std::move(r));
  }

  void armResponseTimer() {
    const uint64_t gen = gen_;
    response_timer_.expires_after(std::chrono::milliseconds(kResponseTimeoutMs));
    response_timer_.async_wait([self = shared_from_this(), gen](std::error_code ec) {
      if (ec || gen != self->gen_ || self->finished_ || self->pending_.empty() || self->playing_) return;
      self->fail(stageOf(self->pending_.begin()->second.method), "timeout",
                 self->pending_.begin()->second.method + " 응답이 " + std::to_string(kResponseTimeoutMs) + " ms 안에 오지 않았다");
    });
  }

  void onResponse(const RtspMessage& m) {
    auto it = pending_.find(m.cseq());
    if (it == pending_.end()) return;
    Pending p = std::move(it->second);
    pending_.erase(it);
    resume_ = nullptr;
    if (pending_.empty() || playing_) response_timer_.cancel();
    else armResponseTimer();
    p.handler(m, p.sent_auth);
  }

  void send(std::string data) {
    wq_.push_back(std::make_shared<const std::string>(std::move(data)));
    if (!writing_) doWrite();
  }

  // 버퍼는 핸들러가 함께 쥔다 — 연결을 닫으며 큐를 비워도 취소된 쓰기가 끝날 때까지 살아 있어야 한다(IOCP).
  void doWrite() {
    writing_ = true;
    const uint64_t gen = gen_;
    auto buf = wq_.front();
    auto handler = [self = shared_from_this(), gen, buf, s = tls_stream_](std::error_code ec, size_t) {
      if (gen != self->gen_ || self->finished_) return;
      if (ec) return self->onSocketError(ec);
      self->wq_.pop_front();
      if (self->wq_.empty()) self->writing_ = false;
      else self->doWrite();
    };
    if (tls_stream_)
      asio::async_write(*tls_stream_, asio::buffer(*buf), std::move(handler));
    else
      asio::async_write(sock_, asio::buffer(*buf), std::move(handler));
  }

  // ------------------------------------------------------------ 핸드셰이크

  void beginHandshake() {
    if (!use_cache_) return sendOptions();
    stage(Stage::Options, true, "캐시", true);
    if (fast_start_) {
      stage(Stage::Describe, true, "fast_start", true);
      stage(Stage::Auth, true, preemptive_ ? "preemptive" : "fast_start", true);
      return sendSetup();
    }
    fast_start_ = false;
    sendDescribe();
  }

  void sendOptions() {
    request("OPTIONS", url_, {}, [this](const RtspMessage& m, bool) {
      std::string pub = m.header("Public");
      if (!pub.empty()) {
        std::string up = pub;
        for (auto& c : up) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        get_parameter_ok_ = up.find("GET_PARAMETER") != std::string::npos;
      }
      // 일부 카메라는 OPTIONS 에도 인증을 요구한다 — challenge 를 받아 DESCRIBE 에 싣는다.
      const bool challenged = m.status == 401 && takeChallenge(m);
      stage(Stage::Options, m.status / 100 == 2 || challenged, challenged ? "AUTH_CHALLENGE" : statusText(m));
      sendDescribe();
    });
  }

  bool takeChallenge(const RtspMessage& m) {
    const auto offered = parseChallenges(m.headerAll("WWW-Authenticate"));
    auto c = chooseChallenge(offered, static_cast<bool>(opts_.sha256_hex), opts_.auth_policy);
    // 서버가 준 방식이 모두 정책(인증 구성: Digest SHA-256 만)에 막혔다 — 실패 문구에 남긴다.
    policy_rejected_ = !c && std::any_of(offered.begin(), offered.end(), [&](const Challenge& x) {
      return !allowedChallenge(x, opts_.auth_policy);
    });
    basic_only_ = !c && basicOnly(offered, opts_.auth_policy);
    return c && auth_.hasCredentials() && auth_.setChallenge(*c);
  }

  void sendDescribe() {
    request("DESCRIBE", url_, {{"Accept", "application/sdp"}},
            [this](const RtspMessage& m, bool sent_auth) { onDescribe(m, sent_auth); });
  }

  void onDescribe(const RtspMessage& m, bool sent_auth) {
    const bool first = ++describe_count_ == 1;
    if (m.status == 401) {
      if (first) stage(Stage::Describe, true, "AUTH_CHALLENGE");
      if (cb_.on_challenge) {
        const auto offered = parseChallenges(m.headerAll("WWW-Authenticate"));
        emit([&] { cb_.on_challenge(offered); });
      }
      if (!auth_.hasCredentials()) return fail(Stage::Auth, "auth", "401 — 자격 증명이 설정되지 않았다");
      // 선제 Authorization(캐시 nonce)이 거절되었거나 서버가 stale=true(nonce 만료)라고 하면 새 challenge 로 한 번 더 한다.
      // 그 밖의 거절은 자격 증명 오류다.
      const bool retry_preemptive = sent_auth && preemptive_;
      bool stale = false;
      for (const auto& c : parseChallenges(m.headerAll("WWW-Authenticate"))) stale = stale || c.stale;
      const bool retry_stale = sent_auth && stale && !stale_retried_;
      if (sent_auth && !retry_preemptive && !retry_stale)
        return fail(Stage::Auth, "auth", statusText(m) + " — 자격 증명이 거절되었다");
      if (retry_stale) stale_retried_ = true;
      // stale=true 는 「nonce 만 낡았다」 — 다시 쓸 수 있는 서버라 끄지 않는다(N1).
      if (retry_preemptive && !stale) disableNonceReuse();
      preemptive_ = false;
      if (!takeChallenge(m)) {
        // mediamtx 는 거절한 401 에 새 challenge 를 싣지 않는다 — 선제 인증이었으면 인증 없이 다시 물어 challenge 부터 받는다.
        if (!retry_preemptive && basic_only_)
          return fail(Stage::Auth, "basic_only",
                      "카메라가 Basic 인증만 제시한다 — allow_basic_auth 가 꺼져 있어 자격 증명을 보내지 않았다");
        if (!retry_preemptive)
          return fail(Stage::Auth, "unsupported",
                      policy_rejected_ ? "인증 구성: Digest SHA-256 만 받는다 — 카메라가 준 방식(Basic · Digest MD5)을 거부했다"
                                       : "지원하는 인증 방식이 없다");
        auth_.clear();
      }
      sendDescribe();
      // 거절 뒤 연결을 닫는 서버(mediamtx 등)는 nonce 도 연결마다 새로 만든다 → 새 연결에서 challenge 부터 다시 받는다.
      if (retry_preemptive)
        resume_ = [this] {
          auth_.clear();
          sendDescribe();
        };
      return;
    }
    if (m.status / 100 != 2)
      return fail(!first && m.status == 403 ? Stage::Auth : Stage::Describe, classify(m.status), statusText(m));
    if (first) stage(Stage::Describe, true, sent_auth ? "preemptive" : "");
    if (sent_auth) {
      const Challenge& used = auth_.challenge();
      const std::string algorithm = used.scheme == "digest" ? used.algorithm : "";
      stage(Stage::Auth, true, used.scheme + (algorithm.empty() ? "" : " " + algorithm));
      if (cb_.on_auth) emit([&] { cb_.on_auth(used.scheme, algorithm); });
    } else {
      stage(Stage::Auth, true, "인증 없음", true);
    }

    base_ = m.header("Content-Base");
    if (base_.empty()) base_ = m.header("Content-Location");
    if (base_.empty()) base_ = url_;
    sdp_text_ = m.body;
    auto sdp = parseSdp(sdp_text_);
    if (!sdp) return fail(Stage::Describe, "unsupported", "SDP 를 읽을 수 없다");
    const SdpMedia* v = sdp->video();
    if (!v) return fail(Stage::Describe, "unsupported", "H.264 · H.265 비디오 트랙이 없다");
    media_ = *v;
    track_url_ = resolveControl(base_, media_.control);
    aggregate_url_ = resolveControl(base_, sdp->control);
    audio_url_.clear();
    if (const SdpMedia* a = wantAudio() ? audioTrack(*sdp) : nullptr) {
      audio_ = *a;
      audio_url_ = resolveControl(base_, a->control);
    }
    sendSetup();
  }

  bool applyCachedSdp() {
    const auto& c = opts_.cache;
    sdp_text_ = c.value("sdp", "");
    auto sdp = parseSdp(sdp_text_);
    if (!sdp || !sdp->video()) return false;
    media_ = *sdp->video();
    const auto& ctl = c["controls"];
    base_ = ctl.value("base", url_);
    track_url_ = ctl.value("video", "");
    aggregate_url_ = ctl.value("aggregate", base_);
    audio_url_.clear();
    if (const SdpMedia* a = wantAudio() ? audioTrack(*sdp) : nullptr) {
      audio_ = *a;
      audio_url_ = ctl.value("audio", "");
    }
    return !track_url_.empty();
  }

  // 오디오는 TCP interleaved 에서만 받는다(UDP 는 포트 쌍을 하나 더 열어야 한다 — DECISIONS).
  bool wantAudio() const { return opts_.want_audio && opts_.tcp; }

  void sendSetup() {
    std::string transport;
    if (opts_.tcp) {
      transport = "RTP/AVP/TCP;unicast;interleaved=0-1";
    } else {
      std::string err;
      if (!openUdp(err)) return fail(Stage::Setup, "network", "UDP 포트를 열지 못했다: " + err);
      transport = "RTP/AVP;unicast;client_port=" + std::to_string(rtp_sock_.local_endpoint().port()) + "-" +
                  std::to_string(rtcp_sock_.local_endpoint().port());
    }
    request("SETUP", track_url_, {{"Transport", transport}},
            [this](const RtspMessage& m, bool) { onSetup(m); });
  }

  void onSetup(const RtspMessage& m) {
    if (m.status / 100 != 2) {
      if (fast_start_ && m.status / 100 == 4) {
        // 캐시가 낡았다(control URL 변경 · nonce 만료 등) → 일반 경로(DESCRIBE)로 되돌아간다.
        stage(Stage::Setup, false, "fast_start " + statusText(m) + " → stale_cache, 일반 경로");
        fast_start_ = false;
        if (m.status == 401) {  // 캐시 challenge 가 거절되었다 — 새 연결의 DESCRIBE 에서 다시 받는다
          preemptive_ = false;
          bool stale = false;
          for (const auto& c : parseChallenges(m.headerAll("WWW-Authenticate"))) stale = stale || c.stale;
          if (!stale) disableNonceReuse();
          auth_.clear();
        }
        return reconnect([this] { sendDescribe(); });
      }
      return fail(Stage::Setup, classify(m.status), statusText(m));
    }
    std::string session = m.header("Session");
    session_id_ = session.substr(0, session.find(';'));
    while (!session_id_.empty() && session_id_.back() == ' ') session_id_.pop_back();
    if (std::string t = headerParam(session, "timeout"); !t.empty()) {
      try {
        // 터무니없는 값이 keepalive 간격 계산을 넘치게 하지 않도록 1초~1시간으로 자른다.
        session_timeout_s_ = std::clamp(std::stoi(t), 1, 3600);
      } catch (...) {
      }
    }
    if (session_id_.empty()) return fail(Stage::Setup, "server_error", "SETUP 응답에 Session 이 없다");

    std::string tr = m.header("Transport");
    if (opts_.tcp) {
      int a = 0, b = 1;
      if (parseRange(headerParam(tr, "interleaved"), a, b)) {
        rtp_ch_ = a;
        rtcp_ch_ = b;
      }
    } else {
      int a = 0, b = 0;
      if (!parseRange(headerParam(tr, "server_port"), a, b))
        return fail(Stage::Setup, "unsupported", "SETUP 응답에 server_port 가 없다: " + tr);
      std::error_code ec;
      auto addr = sock_.remote_endpoint(ec).address();
      server_rtp_ = udp::endpoint(addr, static_cast<uint16_t>(a));
      server_rtcp_ = udp::endpoint(addr, static_cast<uint16_t>(b));
    }
    stage(Stage::Setup, true, tr);
    prepareMedia();
    if (audio_url_.empty()) return sendPlay(false);
    // 비디오 SETUP 응답의 Session 을 받은 뒤에만 오디오 SETUP 을 보낸다 — Session 없는 두 번째 SETUP 은 RTSP/1.0 에서
    // 새 세션이 된다. 파이프라이닝이면 PLAY 도 응답을 기다리지 않고 잇는다(응답은 CSeq 순서로 온다, R3.4-2).
    sendAudioSetup(setup_pipelining_);
    if (setup_pipelining_) sendPlay(true);
  }

  void sendAudioSetup(bool pipelined) {
    request("SETUP", audio_url_, {{"Transport", "RTP/AVP/TCP;unicast;interleaved=2-3"}},
            [this, pipelined](const RtspMessage& m, bool) {
              const std::string mode = pipelined ? " pipelined" : "";
              if (m.status / 100 == 2) {
                const std::string tr = m.header("Transport");
                int a = 2, b = 3;
                if (parseRange(headerParam(tr, "interleaved"), a, b)) {
                  audio_rtp_ch_ = a;
                  audio_rtcp_ch_ = b;
                }
                prepareAudio();
                stage(Stage::Setup, true, "audio " + tr + mode);
              } else {
                // 오디오가 없어도 녹화 · 라이브는 된다 — 경고만 남기고 비디오로 계속한다.
                stage(Stage::Setup, false, "audio " + statusText(m) + " — 비디오만으로 계속" + mode);
              }
              if (!pipelined) sendPlay(false);
            });
  }

  void sendPlay(bool pipelined) {
    request("PLAY", aggregate_url_, {{"Range", "npt=0.000-"}}, [this, pipelined](const RtspMessage& m, bool) {
      if (m.status / 100 != 2) {
        if (!pipelined) return fail(Stage::Play, classify(m.status), statusText(m));
        // 연달아 보낸 요청을 감당하지 못하는 서버 — 새 연결에서 차례로(SETUP → SETUP(audio) → PLAY, 응답마다 기다림)
        // 다시 하고, 캐시에 setup_pipelining=false 를 남겨 다음부터 차례로 보낸다(R3.4-2).
        stage(Stage::Play, false, statusText(m) + " — 파이프라이닝을 끄고 차례로 다시");
        setup_pipelining_ = false;
        return reconnect([this] {
          session_id_.clear();
          audio_ok_ = false;
          sendSetup();
        });
      }
      playing_ = true;
      response_timer_.cancel();
      stage(Stage::Play, true, statusText(m));
      last_rtp_ = Clock::now();
      if (!opts_.tcp) startUdpReceive();
      scheduleRtpCheck();
      scheduleKeepalive();
      scheduleRr();
      if (fast_start_) armKeyframeDeadline();
    });
  }

  // fast_start 연결의 첫 키프레임이 max(2초, 2 × 캐시 GOP) 안에 오지 않으면 캐시가 낡았다(R3.4-1).
  void armKeyframeDeadline() {
    int64_t gop_ms = 0;
    try {
      gop_ms = opts_.cache.value("gop_ms", int64_t{0});
    } catch (const nlohmann::json::exception&) {
    }
    const int64_t ms = std::max(kKeyDeadlineMinMs, 2 * gop_ms);
    key_timer_.expires_after(std::chrono::milliseconds(ms));
    key_timer_.async_wait([self = shared_from_this(), ms](std::error_code ec) {
      if (ec || self->finished_ || self->got_key_) return;
      self->fail(Stage::FirstKeyframe, "stale_cache", "fast_start: 첫 키프레임이 " + std::to_string(ms) + " ms 안에 오지 않았다");
    });
  }

  // ------------------------------------------------------------ UDP

  bool openUdp(std::string& err) {
    std::error_code ec;
    auto local = sock_.local_endpoint(ec).address();
    // RTP 는 짝수, RTCP 는 그다음 홀수 포트(RFC 3550 11)
    for (int attempt = 0; attempt < 20; ++attempt) {
      rtp_sock_.close(ec);
      rtcp_sock_.close(ec);
      rtp_sock_.open(local.is_v6() ? udp::v6() : udp::v4(), ec);
      if (ec) break;
      rtp_sock_.bind(udp::endpoint(local, 0), ec);
      if (ec) break;
      const uint16_t port = rtp_sock_.local_endpoint().port();
      if (port % 2 != 0 || port == 65535) continue;
      rtcp_sock_.open(local.is_v6() ? udp::v6() : udp::v4(), ec);
      rtcp_sock_.bind(udp::endpoint(local, static_cast<uint16_t>(port + 1)), ec);
      if (ec) continue;
      rtp_sock_.set_option(asio::socket_base::receive_buffer_size(kSocketRcvBuf), ec);
      return true;
    }
    err = ec ? ec.message() : "짝수 포트 쌍을 얻지 못했다";
    return false;
  }

  void startUdpReceive() {
    udp_rtp_buf_.resize(65536);
    udp_rtcp_buf_.resize(2048);
    receiveUdp(rtp_sock_, udp_rtp_buf_, true);
    receiveUdp(rtcp_sock_, udp_rtcp_buf_, false);
  }

  void receiveUdp(udp::socket& s, std::vector<uint8_t>& buf, bool is_rtp) {
    s.async_receive_from(asio::buffer(buf), udp_from_[is_rtp ? 0 : 1],
                         [self = shared_from_this(), &s, &buf, is_rtp](std::error_code ec, size_t n) {
                           if (self->finished_) return;
                           // Windows 는 앞서 보낸 데이터그램의 ICMP 도달 불가를 다음 수신 오류로 알린다 — 세션 오류가 아니다.
                           if (ec == asio::error::connection_reset || ec == asio::error::connection_refused)
                             return self->receiveUdp(s, buf, is_rtp);
                           if (ec) return self->fail(std::nullopt, "network", "UDP 수신 오류: " + ec.message());
                           // 다른 곳에서 온 패킷은 버린다.
                           if (self->udp_from_[is_rtp ? 0 : 1].address() == self->server_rtp_.address()) {
                             self->rx_us_ = monotonicUs();
                             std::span<const uint8_t> pkt(buf.data(), n);
                             if (is_rtp) self->onRtp(pkt);
                             else self->onRtcp(pkt);
                           }
                           if (!self->finished_) self->receiveUdp(s, buf, is_rtp);
                         });
  }

  // ------------------------------------------------------------ 미디어

  void prepareMedia() {
    const uint32_t clock_rate = media_.clock_rate > 0 ? static_cast<uint32_t>(media_.clock_rate) : 90000;
    clock_.emplace(clock_rate, opts_.last_ts_us);
    rstats_.emplace(clock_rate);
    // on_shared_frame 이면 버퍼가 돌아오므로 풀을 쓴다. on_frame 은 버퍼를 넘겨 버리므로 풀이 쓸모없다.
    if (cb_.on_shared_frame) pool_ = std::make_shared<FramePool>();
    depack_.emplace(
        media_.codec(), media_.paramSets(), [this](AccessUnit&& au) { onAccessUnit(std::move(au)); }, pool_.get());
    std::random_device rd;
    own_ssrc_ = rd();
  }

  void prepareAudio() {
    audio_ok_ = true;
    audio_codec_ = audioCodec(audio_);
    audio_clock_.emplace(audio_.clock_rate > 0 ? static_cast<uint32_t>(audio_.clock_rate) : 8000);
    auto len = [&](const char* k, int def) {
      auto it = audio_.fmtp.find(k);
      try {
        return it == audio_.fmtp.end() ? def : std::clamp(std::stoi(it->second), 0, 32);
      } catch (...) {
        return def;
      }
    };
    // 없으면 AAC-hbr 의 13 · 3 · 3(RFC 3640 3.3.6)
    aac_size_len_ = std::max(len("sizelength", 13), 1);
    aac_index_len_ = len("indexlength", 3);
    aac_delta_len_ = len("indexdeltalength", 3);
  }

  void onRtp(std::span<const uint8_t> data) {
    if (!depack_) return;
    auto p = parseRtp(data);
    if (!p || (media_.payload_type >= 0 && p->payload_type != media_.payload_type)) return;
    last_rtp_ = Clock::now();
    remote_ssrc_ = p->ssrc;
    if (!got_rtp_) {
      got_rtp_ = true;
      if (fast_start_ && !nalHeaderFits(media_.codec(), p->payload))
        return fail(Stage::FirstRtp, "stale_cache",
                    std::string("fast_start: 첫 RTP 의 NAL 헤더가 캐시 코덱(") + nvr::codecName(media_.codec()) + ")과 맞지 않는다");
      stage(Stage::FirstRtp, true);
    }
    if (!got_key_ && !inband_ps_) inband_ps_ = hasInbandParamSet(media_.codec(), p->payload);
    rstats_->onRtp(p->seq, p->timestamp, nvr::nowUs());
    win_bytes_ += data.size();
    depack_->push(*p, rx_us_);
  }

  // SR 은 녹화 시각에 쓰지 않는다(R2.4) — 오디오를 비디오 앵커에 맞추고 카메라 시계 오차를 재는 데만 쓴다.
  // NTP 0 · 서버 시각과 24시간 넘게 다른 SR 은 RtpClock 이 버린다.
  void onRtcp(std::span<const uint8_t> data) {
    if (!clock_) return;
    auto sr = findSenderReport(data);
    const int64_t now = nvr::nowUs();
    if (!sr || !clock_->onSenderReport(sr->ntp, sr->rtp_ts, now)) return;
    rstats_->onSenderReport(sr->ntp, now);
    const auto skew = clock_->skewMs();
    {
      std::lock_guard lk(shared_->mu);
      shared_->stats.clock_skew_ms = skew;
    }
    if (!skew) return;
    const bool over = std::llabs(*skew) > kSkewWarnMs;
    if (over && !skew_warned_ && cb_.on_clock_skew) emit([&] { cb_.on_clock_skew(*skew); });
    skew_warned_ = over;
  }

  void onAudioRtcp(std::span<const uint8_t> data) {
    if (auto sr = findSenderReport(data)) audio_clock_->onSenderReport(sr->ntp, sr->rtp_ts, nvr::nowUs());
  }

  void onAudioRtp(std::span<const uint8_t> data) {
    auto p = parseRtp(data);
    if (!p || (audio_.payload_type >= 0 && p->payload_type != audio_.payload_type)) return;
    if (audio_codec_ != nvr::Codec::AAC) return emitAudio(p->payload, p->timestamp);
    uint32_t ts = p->timestamp;
    for (auto au : splitAac(p->payload, aac_size_len_, aac_index_len_, aac_delta_len_)) {
      emitAudio(au, ts);
      ts += kAacFrameSamples;
    }
  }

  void emitAudio(std::span<const uint8_t> au, uint32_t rtp_ts) {
    if (au.empty() || !got_key_ || finished_) return;  // 소비자는 비디오 키프레임부터 받는다
    const auto own = audio_clock_->map(rtp_ts, nvr::nowUs(), rx_us_);
    nvr::Frame f;
    f.ts_us = own.ts_us;
    // 두 트랙의 SR 이 있으면 비디오 앵커 + SR 로 얻은 두 트랙의 오프셋. 없으면 오디오 자기 앵커(R2.4).
    if (auto cam = audio_clock_->cameraUs(rtp_ts))
      if (auto v = clock_->tsAtCameraUs(*cam)) f.ts_us = *v;
    if (f.ts_us <= last_audio_ts_) f.ts_us = last_audio_ts_ + 1;
    last_audio_ts_ = f.ts_us;
    f.discontinuity = own.discontinuity;
    f.clock_unsynced = own.clock_unsynced;
    f.key = true;
    f.codec = audio_codec_;
    f.track = nvr::Track::Audio;
    f.data.assign(au.begin(), au.end());
    f.rx_us = rx_us_;
    if (cb_.on_shared_frame) {
      auto shared = std::make_shared<const nvr::Frame>(std::move(f));
      emit([&] { cb_.on_shared_frame(std::move(shared), rx_us_); });
    } else if (cb_.on_frame) {
      emit([&] { cb_.on_frame(std::move(f)); });
    }
  }

  void onAccessUnit(AccessUnit&& au) {
    if (finished_) return;
    const int64_t now = nvr::nowUs();
    auto mapped = clock_->map(au.rtp_ts, now, au.rx_us ? au.rx_us : monotonicUs());
    nvr::Frame f;
    f.ts_us = mapped.ts_us;
    f.discontinuity = mapped.discontinuity;
    f.clock_unsynced = mapped.clock_unsynced;
    f.key = au.key;
    f.codec = media_.codec();
    f.track = nvr::Track::Video;
    f.data = std::move(au.data);
    f.rx_us = au.rx_us;

    const auto& ps = depack_->paramSets();
    if (!got_key_) {
      got_key_ = true;
      first_key_us_ = f.ts_us;
      stage(Stage::FirstKeyframe, true, std::to_string(f.data.size()) + " B");
      emitStreamInfo(ps);
      stage(Stage::Streaming, true);
      saveCache();
    } else if (f.key) {
      const bool new_gop = gop_ms_ == 0;
      if (new_gop) gop_ms_ = std::max<int64_t>((f.ts_us - first_key_us_) / 1000, 1);
      // 코덱 · 해상도의 기준은 대역 내 파라미터셋이다 — SPS 가 바뀌면 STREAM_INFO 를 다시 보내고 캐시도 고친다(R3.4-1).
      const bool new_sps = ps.sps != last_sps_;
      if (new_sps) emitStreamInfo(ps);
      if (new_gop || new_sps) saveCache();
    }
    if (cb_.on_shared_frame) {
      auto shared = pool_->share(std::move(f));
      emit([&] { cb_.on_shared_frame(std::move(shared), au.rx_us); });
    } else if (cb_.on_frame) {
      emit([&] { cb_.on_frame(std::move(f)); });
    }
    updateStats(now);  // 콜백 뒤 — 프레임 전달을 늦추지 않는다
  }

  void emitStreamInfo(const nvr::nal::ParamSets& ps) {
    last_sps_ = ps.sps;
    nvr::StreamParams sp;
    sp.codec = media_.codec();
    if (auto wh = nvr::nal::spsResolution(sp.codec, ps.sps)) {
      sp.width = wh->first;
      sp.height = wh->second;
    }
    sp.fps = media_.framerate;
    sp.extradata = nvr::nal::toAnnexB(ps, sp.codec);
    if (cb_.on_stream_info) emit([&] { cb_.on_stream_info(sp); });
  }

  void updateStats(int64_t now) {
    ++win_frames_;
    if (win_start_us_ == 0) win_start_us_ = now;
    const int64_t span = now - win_start_us_;
    if (span < 1'000'000) return;
    std::lock_guard lk(shared_->mu);
    shared_->stats.fps = static_cast<double>(win_frames_) * 1e6 / static_cast<double>(span);
    shared_->stats.bitrate_kbps = static_cast<double>(win_bytes_) * 8.0 / (static_cast<double>(span) / 1e6) / 1000.0;
    shared_->stats.lost = rstats_->lost();
    shared_->stats.jitter_ms = rstats_->jitterMs();
    win_start_us_ = now;
    win_frames_ = 0;
    win_bytes_ = 0;
  }

  void saveCache() {
    nlohmann::json c;
    if (auth_.active()) {
      const auto& ch = auth_.challenge();
      c["auth"] = {{"scheme", ch.scheme}, {"realm", ch.realm}, {"nonce", ch.nonce}, {"opaque", ch.opaque},
                   {"algorithm", ch.algorithm}};
      if (!ch.qop.empty()) c["auth"]["qop"] = ch.qop;
      if (!nonce_reusable_) {
        c["auth"]["reuse"] = false;
        c["auth"]["reuse_off_us"] = nonce_off_us_;
      }
    } else {
      c["auth"] = nullptr;
    }
    c["sdp"] = sdp_text_;
    c["controls"] = {{"base", base_}, {"aggregate", aggregate_url_}, {"video", track_url_}};
    if (audio_ok_) c["controls"]["audio"] = audio_url_;
    c["session_timeout"] = session_timeout_s_;
    c["transport"] = opts_.tcp ? "tcp" : "udp";
    c["setup_pipelining"] = setup_pipelining_;
    c["inband_ps"] = inband_ps_;
    c["codec"] = nvr::codecName(media_.codec());
    if (gop_ms_ > 0)
      c["gop_ms"] = gop_ms_;
    else if (opts_.cache.is_object() && opts_.cache.contains("gop_ms"))
      c["gop_ms"] = opts_.cache["gop_ms"];
    {
      std::lock_guard lk(shared_->mu);
      shared_->cache = c;
    }
    if (cb_.on_cache) emit([&] { cb_.on_cache(c); });
  }

  // ------------------------------------------------------------ 타이머

  void scheduleRtpCheck() {
    rtp_timer_.expires_after(std::chrono::milliseconds(kRtpCheckMs));
    rtp_timer_.async_wait([self = shared_from_this()](std::error_code ec) {
      if (ec || self->finished_) return;
      const auto idle = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - self->last_rtp_).count();
      if (idle >= self->opts_.rtp_timeout_ms)
        return self->fail(std::nullopt, "timeout", "RTP 를 " + std::to_string(idle) + " ms 동안 받지 못했다");
      self->scheduleRtpCheck();
    });
  }

  // 세션 timeout 의 1/2 마다. GET_PARAMETER 를 모르는 서버에는 OPTIONS 를 보낸다.
  void scheduleKeepalive() {
    keepalive_timer_.expires_after(std::chrono::milliseconds(session_timeout_s_ * 1000 / 2));
    keepalive_timer_.async_wait([self = shared_from_this()](std::error_code ec) {
      if (ec || self->finished_) return;
      self->sendKeepalive();
      self->scheduleKeepalive();
    });
  }

  void sendKeepalive() {
    // 답하지 않는 서버도 있다 — 앞 keepalive 를 계속 쌓아 두지 않는다(끊김은 RTP 무수신으로 안다).
    std::erase_if(pending_, [](const auto& kv) { return kv.second.method != "TEARDOWN"; });
    if (!get_parameter_ok_) {
      request("OPTIONS", url_, {}, [this](const RtspMessage& m, bool) {
        if (m.status == 401) takeChallenge(m);
      });
      return;
    }
    request("GET_PARAMETER", aggregate_url_, {}, [this](const RtspMessage& m, bool) {
      if (m.status == 401) takeChallenge(m);
      if (m.status == 400 || m.status == 405 || m.status == 455 || m.status == 501 || m.status == 551) {
        get_parameter_ok_ = false;
        sendKeepalive();
      }
    });
  }

  void scheduleRr() {
    rr_timer_.expires_after(std::chrono::milliseconds(kRrIntervalMs));
    rr_timer_.async_wait([self = shared_from_this()](std::error_code ec) {
      if (ec || self->finished_) return;
      self->sendRr();
      self->scheduleRr();
    });
  }

  void sendRr() {
    if (!rstats_ || !rstats_->started()) return;
    auto rr = rstats_->buildReceiverReport(own_ssrc_, remote_ssrc_, nvr::nowUs());
    if (opts_.tcp) {
      std::string frame = {'$', static_cast<char>(rtcp_ch_), static_cast<char>(rr.size() >> 8),
                           static_cast<char>(rr.size() & 0xFF)};
      frame.append(rr.begin(), rr.end());
      send(std::move(frame));
    } else {
      auto buf = std::make_shared<std::vector<uint8_t>>(std::move(rr));
      rtcp_sock_.async_send_to(asio::buffer(*buf), server_rtcp_, [buf](std::error_code, size_t) {});
    }
  }

  // ------------------------------------------------------------ 상태

  asio::strand<asio::io_context::executor_type> strand_;
  RtspOptions opts_;
  Callbacks cb_;
  std::shared_ptr<Shared> shared_;
  std::atomic<bool> stopped_{false};
  std::recursive_mutex cb_mu_;
  bool finished_ = false;
  Clock::time_point t0_;

  std::string url_, host_, port_;
  tcp::resolver resolver_;
  tcp::socket sock_;
  // RTSPS(rtsps://): sock_ 위의 TLS. 핸들러가 자기 스트림을 함께 쥔다(reconnect 가 새 스트림으로 바꿔도 안전하게).
  using TlsStream = asio::ssl::stream<tcp::socket&>;
  bool tls_ = false;
  std::shared_ptr<nvr::tls::TlsProvider> tls_provider_;
  std::shared_ptr<TlsStream> tls_stream_;
  bool policy_rejected_ = false;  // 마지막 challenge 가 인증 방식 정책에 모두 막혔다
  bool basic_only_ = false;       // 마지막 challenge 가 Basic 뿐인데 Basic 이 막혔다(allow_basic_auth 끔)
  asio::steady_timer connect_timer_, response_timer_, keepalive_timer_, rtp_timer_, rr_timer_, key_timer_;
  udp::socket rtp_sock_, rtcp_sock_;
  udp::endpoint server_rtp_, server_rtcp_, udp_from_[2];
  std::vector<uint8_t> udp_rtp_buf_, udp_rtcp_buf_;
  uint64_t gen_ = 0;  // 연결 세대 — 앞 연결의 늦은 핸들러를 버린다
  bool resolved_ = false;
  StreamParser parser_;
  std::deque<std::shared_ptr<const std::string>> wq_;
  bool writing_ = false;
  int cseq_ = 0;
  std::map<int, Pending> pending_;
  std::function<void()> after_connect_, resume_;

  Authenticator auth_;
  bool use_cache_ = false, fast_start_ = false, preemptive_ = false, stale_retried_ = false;
  bool nonce_reusable_ = true;  // 캐시 auth.reuse — 캐시 nonce 를 선제 인증에 다시 쓸 수 있는 서버인가
  int64_t nonce_off_us_ = 0;    // 캐시 auth.reuse_off_us — 마지막으로 끈 때(UTC µs)
  void disableNonceReuse() {
    nonce_reusable_ = false;
    nonce_off_us_ = nvr::nowUs();
  }
  int describe_count_ = 0;
  bool get_parameter_ok_ = true;
  std::string base_, aggregate_url_, track_url_, audio_url_, sdp_text_, session_id_;
  SdpMedia media_, audio_;
  int session_timeout_s_ = 60;
  bool setup_pipelining_ = true;  // 캐시가 false 라고 하거나 연달아 보낸 PLAY 가 거절되면 false
  int rtp_ch_ = 0, rtcp_ch_ = 1, audio_rtp_ch_ = 2, audio_rtcp_ch_ = 3;
  bool playing_ = false;

  std::shared_ptr<FramePool> pool_;  // depack_ 보다 먼저 선언 — depack_ 이 가리킨다
  std::optional<Depacketizer> depack_;
  int64_t rx_us_ = 0;  // 마지막 읽기(TCP) · 데이터그램(UDP) 수신 시각, monotonicUs
  std::optional<RtpClock> clock_;
  std::optional<ReceptionStats> rstats_;
  uint32_t own_ssrc_ = 0, remote_ssrc_ = 0;
  bool got_rtp_ = false, got_key_ = false;
  bool inband_ps_ = false;  // 첫 키프레임까지 RTP 로 파라미터셋을 받았다
  int64_t first_key_us_ = 0, gop_ms_ = 0;
  bool skew_warned_ = false;
  bool audio_ok_ = false;  // 오디오 SETUP 이 성공했다
  nvr::Codec audio_codec_ = nvr::Codec::Unknown;
  int aac_size_len_ = 13, aac_index_len_ = 3, aac_delta_len_ = 3;
  std::optional<RtpClock> audio_clock_;
  int64_t last_audio_ts_ = 0;
  std::vector<uint8_t> last_sps_;
  Clock::time_point last_rtp_;
  int64_t win_start_us_ = 0;
  uint64_t win_bytes_ = 0, win_frames_ = 0;
};

// ---------------------------------------------------------------- RtspClient

RtspClient::RtspClient(asio::io_context& io, RtspOptions opts)
    : io_(io), opts_(std::move(opts)), shared_(std::make_shared<Shared>()) {
  shared_->cache = opts_.cache;
}

RtspClient::~RtspClient() { stop(); }

void RtspClient::start() {
  stop();
  auto s = std::make_shared<Session>(io_, opts_, Callbacks{on_stage, on_stream_info, on_frame, on_closed, on_shared_frame, on_cache,
                                                         on_clock_skew, on_auth, on_identity_mismatch, on_challenge}, shared_);
  {
    std::lock_guard lk(shared_->mu);
    shared_->stats = {};
    session_ = s;
  }
  s->start();
}

void RtspClient::stop() {
  std::shared_ptr<Session> s;
  {
    std::lock_guard lk(shared_->mu);
    s = std::move(session_);
  }
  if (s) s->stop();
}

nlohmann::json RtspClient::cache() const {
  std::lock_guard lk(shared_->mu);
  return shared_->cache;
}

RtspClient::Stats RtspClient::stats() const {
  std::lock_guard lk(shared_->mu);
  return shared_->stats;
}

}  // namespace nvr::server::rtsp
