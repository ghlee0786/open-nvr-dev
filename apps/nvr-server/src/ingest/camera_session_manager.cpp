#include "ingest/camera_session_manager.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <deque>
#include <optional>
#include <random>
#include <set>

#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include <kcrypto/kcrypto.h>

#include "db/repos.h"
#include "nvrcore/encoding.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "rtsp/rtsp_client.h"

namespace nvr::server::ingest {

using nlohmann::json;

namespace {

constexpr size_t kMaxAttempts = 50;
constexpr int kIoThreads = 2;
constexpr int kAuthFailLimit = 3;
constexpr int64_t kAuthLockMs = 5 * 60 * 1000;
constexpr std::array<int64_t, 6> kBackoffMs = {1000, 2000, 4000, 8000, 16000, 30000};
constexpr auto kObservedWriteGap = std::chrono::minutes(1);

enum class State { Idle, Connecting, Streaming, Backoff };

const char* stateName(State s) {
  switch (s) {
    case State::Connecting: return "connecting";
    case State::Streaming: return "streaming";
    case State::Backoff: return "backoff";
    default: return "idle";
  }
}

// ±20% 지터 — 카메라 여러 대가 같은 순간에 다시 붙지 않게
int64_t jitter(int64_t ms) {
  thread_local std::mt19937 rng{std::random_device{}()};
  return static_cast<int64_t>(ms * std::uniform_real_distribution<double>(0.8, 1.2)(rng));
}

json statsJson(const rtsp::RtspClient::Stats& s) {
  json j = {{"bitrate_kbps", s.bitrate_kbps}, {"fps", s.fps}, {"lost", s.lost}, {"jitter_ms", s.jitter_ms}};
  if (s.clock_skew_ms) j["clock_skew_ms"] = *s.clock_skew_ms;
  return j;
}

}  // namespace

// DB 에서 읽은 카메라 하나의 연결 설정
struct CameraSessionManager::Target {
  bool enabled = false, record = false;
  std::string record_url, live_url, username, password;
  std::vector<std::string> profile_urls;  // media_profiles 순서 — stream 2 이상(스트림 사다리의 다른 단계)
  bool tcp = true;
  json cache;  // cameras.rtsp_cache = {"record":{…},"live":{…}}
  std::string audio_policy = "disabled";
};

struct CameraSessionManager::Channel {
  explicit Channel(asio::io_context& io) : retry_timer(io), linger_timer(io) {}
  // rtsp_cache · 로그 · diagnostics 의 채널 이름. 사다리의 다른 단계(stream 2 이상)는 "live<stream>".
  std::string name() const { return stream == 0 ? "record" : stream == 1 ? "live" : "live" + std::to_string(stream); }

  std::string camera_id;
  int stream = 0;
  // 설정(loadTargets)
  bool configured = false, enabled = false, record_wanted = false;
  std::string url, username, password;
  bool tcp = true;
  json cache;
  bool want_audio = false;               // audio_policy ≠ disabled — 오디오 트랙을 SETUP 한다(R8.10)
  std::atomic<bool> record_audio{false};  // live_and_record — 오디오 프레임을 녹화기에도 넘긴다
  // 라이브 참조 계수
  int refs = 0;
  bool lingering = false;
  uint64_t linger_gen = 0;
  // 연결
  State state = State::Idle;
  std::unique_ptr<rtsp::RtspClient> client;
  // 시도를 열고 닫을 때마다 올린다. 늦게 온 콜백 · 타이머는 자기 gen 이 다르면 버린다. 프레임 경로는 잠금 없이 읽는다.
  std::atomic<uint64_t> gen{0};
  std::atomic<int64_t> last_ts{0};  // 마지막 비디오 프레임 ts — 다음 세션의 ts 도 그 뒤에 둔다(R2.4 단조)
  int attempt = 0, backoff_idx = 0, auth_failures = 0;
  bool online = false;
  std::deque<json> attempts;
  bool reopen = false;  // 설정이 바뀌어 다시 열어야 한다
  // 카메라가 세션을 거절해(session_limit) 이 단계를 열지 않는다 — 시청자는 녹화 채널(stream 0) 프레임을 이 stream
  // 번호로 받는다. 시청자가 모두 떠나면(linger 뒤) 풀리고, 다음 시청은 다시 자기 단계를 열어 본다.
  bool fanout = false;
  // stream 0 에서만 쓴다(fanout_mu): 팬아웃할 stream 과 그 stream 이 갈아탔는지, 마지막 StreamParams.
  // 프레임 경로가 mu_ 없이 읽으므로 따로 잠근다. fanout_mu 를 쥔 채 mu_ 를 잡지 않는다.
  std::mutex fanout_mu;
  std::vector<std::pair<int, bool>> fanout_to;
  std::shared_ptr<const nvr::StreamParams> params;
  rtsp::RtspClient::Stats last_stats;
  asio::steady_timer retry_timer, linger_timer;
};

struct CameraSessionManager::Closing {
  std::shared_ptr<Channel> ch;
  std::unique_ptr<rtsp::RtspClient> client;
};

CameraSessionManager::CameraSessionManager(db::Database& db, nvr::store::EventIndex* events, IngestOptions opts)
    : db_(db), events_(events), opts_(std::move(opts)) {
  if (!opts_.sha256_hex) {
    opts_.sha256_hex = [](std::string_view s) {
      uint8_t d[32];
      if (kc_sha256(reinterpret_cast<const uint8_t*>(s.data()), s.size(), d) != KC_OK) return std::string();
      return nvr::hexEncode(d);
    };
  }
}

CameraSessionManager::~CameraSessionManager() { stop(); }

void CameraSessionManager::addSink(IFrameSink* sink, bool records) {
  std::unique_lock lk(sinks_mu_);
  sinks_.push_back(sink);
  if (records) record_sinks_.push_back(sink);
}

void CameraSessionManager::setAudit(auth::AuditLog* audit) {
  std::lock_guard lk(mu_);
  audit_ = audit;
}

void CameraSessionManager::setRecordingAllowed(bool allowed) {
  bool started;
  {
    std::lock_guard lk(mu_);
    recording_allowed_ = allowed;
    started = started_;
  }
  if (started) reconcile();
}

std::vector<std::pair<std::string, CameraSessionManager::Target>> CameraSessionManager::loadTargets(
    const std::string* only_id) {
  db::CameraRepo repo(db_);
  std::vector<dto::Camera> cams;
  if (only_id) {
    if (auto c = repo.get(*only_id)) cams.push_back(std::move(*c));
  } else {
    cams = repo.list();
  }
  std::vector<std::pair<std::string, Target>> out;
  for (const auto& c : cams) {
    Target t;
    t.enabled = c.enabled;
    t.record = c.enabled && c.recording.mode != "off";
    auto uri = [&](const std::string& token) -> std::string {
      for (const auto& p : c.media_profiles)
        if (p.token == token) return p.rtsp_uri;
      return {};
    };
    t.record_url = c.record_profile.empty() && !c.media_profiles.empty() ? c.media_profiles[0].rtsp_uri
                                                                         : uri(c.record_profile);
    // 라이브 프로파일이 없으면 녹화와 같은 것(PRD R5.2 프로파일 자동 선택)
    t.live_url = uri(c.live_profile);
    if (t.live_url.empty()) t.live_url = t.record_url;
    for (const auto& p : c.media_profiles) t.profile_urls.push_back(p.rtsp_uri);
    t.username = c.username;
    if (opts_.secrets) {
      if (auto enc = repo.passwordEnc(c.id)) {
        if (auto pw = opts_.secrets->open("nvr-cred|" + c.id, *enc))
          t.password.assign(pw->begin(), pw->end());
        else
          nvr::log::json({{"level", "warn"}, {"cam", c.id}, {"msg", "카메라 비밀번호를 풀 수 없다"}});
      }
    }
    t.tcp = c.rtsp_transport != "udp";
    t.cache = c.rtsp_cache.is_object() ? c.rtsp_cache : json::object();
    t.audio_policy = c.audio_policy;
    out.emplace_back(c.id, std::move(t));
  }
  return out;
}

std::shared_ptr<CameraSessionManager::Channel> CameraSessionManager::channelLocked(const std::string& camera_id,
                                                                                   int stream) {
  auto& ch = channels_[{camera_id, stream}];
  if (!ch) {
    ch = std::make_shared<Channel>(io_);
    ch->camera_id = camera_id;
    ch->stream = stream;
  }
  return ch;
}

// 주소 · 계정 · 전송 방식이 바뀌었으면 reopen 을 세운다(applyLocked 가 닫고 다시 연다).
void CameraSessionManager::configureLocked(Channel& ch, const Target& t) {
  // stream 번호 ↔ 프로파일은 스트림 사다리(live/ladder.h)와 같다: 0 녹화 · 1 라이브 · 2+i = media_profiles[i].
  const size_t extra = static_cast<size_t>(std::max(0, ch.stream - 2));
  const std::string url = ch.stream == 0   ? t.record_url
                          : ch.stream == 1 ? t.live_url
                          : extra < t.profile_urls.size() ? t.profile_urls[extra]
                                                          : std::string();
  const bool changed = ch.configured && (ch.url != url || ch.username != t.username || ch.password != t.password ||
                                         ch.tcp != t.tcp);
  if (!ch.configured || changed) {
    // 처음이면 DB 의 캐시로 빠른 재연결을 하고, 주소 · 계정이 바뀌었으면 앞 캐시는 쓸 수 없다.
    ch.cache = changed ? json() : t.cache.value(ch.name(), json());
    ch.backoff_idx = ch.auth_failures = 0;
  } else if (ch.cache.is_object() && ch.cache.contains("sdp") && !t.cache.value(ch.name(), json()).contains("sdp")) {
    // DB 쪽에서 SDP 를 지웠다(재조사 · 인코더 설정 변경 — OnvifManager::invalidateSdp) → 다음 연결은 DESCRIBE 부터.
    ch.cache.erase("sdp");
  }
  ch.configured = true;
  ch.enabled = t.enabled;
  ch.record_wanted = ch.stream == 0 && t.record && recording_allowed_;
  ch.url = url;
  ch.username = t.username;
  ch.password = t.password;
  ch.tcp = t.tcp;
  // 오디오 정책이 바뀌면 SETUP 할 트랙이 달라지므로 다시 연다. SDP 는 그대로라 캐시는 둔다.
  const bool want_audio = t.audio_policy != "disabled";
  ch.reopen = ch.reopen || changed || ch.want_audio != want_audio;
  ch.want_audio = want_audio;
  ch.record_audio = t.audio_policy == "live_and_record";
}

bool CameraSessionManager::wantedLocked(const Channel& ch) const {
  return started_ && ch.configured && ch.enabled && !ch.url.empty() && !ch.fanout &&
         (ch.record_wanted || ch.refs > 0 || ch.lingering || (ch.stream == 0 && fanoutViewersLocked(ch.camera_id)));
}

bool CameraSessionManager::fanoutViewersLocked(const std::string& camera_id) const {
  for (auto it = channels_.lower_bound({camera_id, INT_MIN}); it != channels_.end() && it->first.first == camera_id; ++it)
    if (it->second->fanout) return true;
  return false;
}

int CameraSessionManager::openSessionsLocked(const std::string& camera_id, const Channel* except) const {
  int n = 0;
  for (auto it = channels_.lower_bound({camera_id, INT_MIN}); it != channels_.end() && it->first.first == camera_id; ++it)
    n += it->second.get() != except &&
         (it->second->state == State::Connecting || it->second->state == State::Streaming);
  return n;
}

void CameraSessionManager::syncFanoutLocked(const std::string& camera_id) {
  auto it0 = channels_.find({camera_id, 0});
  if (it0 == channels_.end()) return;
  std::vector<std::pair<int, bool>> next;
  for (auto it = channels_.lower_bound({camera_id, 1}); it != channels_.end() && it->first.first == camera_id; ++it)
    if (it->second->fanout) next.emplace_back(it->first.second, false);
  Channel& c0 = *it0->second;
  std::lock_guard fl(c0.fanout_mu);
  for (auto& [stream, started] : next)
    for (const auto& [old_stream, old_started] : c0.fanout_to)
      if (old_stream == stream) started = old_started;
  c0.fanout_to = std::move(next);
}

void CameraSessionManager::forwardFanout(Channel& ch, const std::shared_ptr<const nvr::Frame>& f) {
  std::vector<int> to, starting;
  std::shared_ptr<const nvr::StreamParams> params;
  {
    std::lock_guard fl(ch.fanout_mu);
    if (ch.fanout_to.empty()) return;
    params = ch.params;
    for (auto& [stream, started] : ch.fanout_to) {
      if (!started) {
        // 받던 단계의 GOP 와 섞이지 않게 녹화 채널의 키프레임에서 갈아탄다.
        if (!params || f->track != nvr::Track::Video || !f->key) continue;
        started = true;
        starting.push_back(stream);
      }
      to.push_back(stream);
    }
  }
  if (to.empty()) return;
  std::shared_lock lk(sinks_mu_);
  for (auto* s : sinks_) {
    // 녹화기는 stream 0 으로 이미 받았다 — 같은 프레임을 다른 stream 번호로 주지 않는다.
    if (std::find(record_sinks_.begin(), record_sinks_.end(), s) != record_sinks_.end()) continue;
    for (int st : starting) {
      s->onChannelDown(ch.camera_id, st);  // 라이브 단계의 남은 GOP 캐시를 버린다
      s->onStreamInfo(ch.camera_id, st, *params);
    }
    for (int st : to) s->onFrame(ch.camera_id, st, f);
  }
}

// 원하는 상태와 지금 상태를 맞춘다.
void CameraSessionManager::applyLocked(const std::shared_ptr<Channel>& ch, std::vector<Closing>& to_close) {
  if (ch->reopen) {
    ch->reopen = false;
    closeLocked(ch, to_close);
  }
  const bool fanout_done = ch->fanout && ch->refs == 0 && !ch->lingering;
  if (fanout_done) {
    ch->fanout = false;
    syncFanoutLocked(ch->camera_id);
  }
  const bool wanted = wantedLocked(*ch);
  if (wanted && ch->state == State::Idle)
    openLocked(ch);
  else if (!wanted)
    closeLocked(ch, to_close);
  // 팬아웃 시청자가 모두 떠났다 — 녹화를 하지 않는 카메라면 녹화 채널도 닫는다.
  if (fanout_done)
    if (auto it = channels_.find({ch->camera_id, 0}); it != channels_.end() && !wantedLocked(*it->second))
      closeLocked(it->second, to_close);
}

// 클라이언트를 떼어 to_close 로 넘긴다. RtspClient::stop 은 도는 콜백이 끝나기를 기다리므로, 그 콜백이 기다리는
// mu_ 를 쥔 채 부르면 서로 기다린다 — 그래서 멈추는 것은 finishClosing 이 잠금 밖에서 한다.
void CameraSessionManager::closeLocked(const std::shared_ptr<Channel>& ch, std::vector<Closing>& to_close) {
  if (ch->state == State::Idle) return;
  ++ch->gen;
  ch->retry_timer.cancel();
  ch->state = State::Idle;
  ch->online = false;
  if (ch->client) {
    ch->last_stats = ch->client->stats();
    to_close.push_back(Closing{ch, std::move(ch->client)});
  }
}

void CameraSessionManager::openLocked(const std::shared_ptr<Channel>& ch) {
  ch->retry_timer.cancel();
  const uint64_t gen = ++ch->gen;
  ch->state = State::Connecting;
  if (ch->stream == 0) {
    // 새 세션의 첫 키프레임에서 팬아웃 stream 도 다시 갈아탄다.
    std::lock_guard fl(ch->fanout_mu);
    for (auto& e : ch->fanout_to) e.second = false;
  }
  ch->attempts.push_back(json{{"attempt", ++ch->attempt}, {"started_us", nvr::nowUs()}, {"ok", false},
                              {"stages", json::array()}});
  while (ch->attempts.size() > kMaxAttempts) ch->attempts.pop_front();

  rtsp::RtspOptions o;
  o.url = ch->url;
  o.username = ch->username;
  o.password = ch->password;
  o.tcp = ch->tcp;
  o.cache = ch->cache;
  o.want_audio = ch->want_audio;
  // fast_start(캐시 SDP 로 DESCRIBE 생략)는 라이브 채널 · 대역 내 파라미터셋을 보내는 카메라에만 쓴다(R3.4-1).
  // 녹화 채널은 녹화 정확성이 왕복 1회보다 우선이라 캐시가 있어도 언제나 DESCRIBE 한다.
  o.fast_start = ch->stream != 0 && ch->cache.is_object() && ch->cache.contains("inband_ps") &&
                 ch->cache["inband_ps"] == true;
  o.last_ts_us = ch->last_ts;
  o.sha256_hex = opts_.sha256_hex;
  auto c = std::make_unique<rtsp::RtspClient>(io_, std::move(o));
  // 채널이 클라이언트를 가지므로 콜백은 약한 참조로 잡는다.
  std::weak_ptr<Channel> w = ch;
  c->on_stage = [this, w, gen](const rtsp::StageEvent& e) {
    auto ch = w.lock();
    if (!ch) return;
    bool came_online = false;
    {
      std::lock_guard lk(mu_);
      if (ch->gen != gen) return;
      auto& a = ch->attempts.back();
      a["stages"].push_back({{"stage", rtsp::stageName(e.stage)},
                             {"t_ms", e.t_us / 1000},
                             {"ok", e.ok},
                             {"skipped", e.skipped},
                             {"detail", e.detail}});
      nvr::log::json({{"cam", ch->camera_id},
                      {"ch", ch->name()},
                      {"attempt", a["attempt"]},
                      {"stage", rtsp::stageName(e.stage)},
                      {"t_ms", e.t_us / 1000},
                      {"ok", e.ok},
                      {"detail", e.detail}});
      if (e.stage == rtsp::Stage::Streaming && e.ok) {
        a["ok"] = true;
        ch->state = State::Streaming;
        ch->backoff_idx = ch->auth_failures = 0;
        came_online = !ch->online && ch->stream == 0;
        ch->online = true;
      }
    }
    if (came_online) event(ch->camera_id, "camera.online", 1, {{"ch", ch->name()}});
  };
  c->on_stream_info = [this, w, gen](const nvr::StreamParams& p) {
    auto ch = w.lock();
    if (!ch || ch->gen != gen) return;
    if (ch->stream == 0) {
      std::lock_guard fl(ch->fanout_mu);
      ch->params = std::make_shared<const nvr::StreamParams>(p);
      for (auto& e : ch->fanout_to) e.second = false;  // 다음 키프레임에서 새 StreamParams 를 알린다
    }
    std::shared_lock lk(sinks_mu_);
    for (auto* s : sinks_) s->onStreamInfo(ch->camera_id, ch->stream, p);
  };
  // 풀 버퍼를 쓰는 공유 프레임을 sink 에 그대로 넘긴다(복사 0회, c5 DECISIONS 9).
  c->on_shared_frame = [this, w, gen](std::shared_ptr<const nvr::Frame> f, int64_t) {
    auto ch = w.lock();
    if (!ch || ch->gen != gen) return;
    if (f->track == nvr::Track::Video) ch->last_ts = f->ts_us;
    // live_only 의 오디오는 청취(LiveHub)에만 가고 녹화기에는 가지 않는다(R8.10).
    const bool no_record = f->track == nvr::Track::Audio && !ch->record_audio;
    {
      std::shared_lock lk(sinks_mu_);
      for (auto* s : sinks_)
        if (!no_record || std::find(record_sinks_.begin(), record_sinks_.end(), s) == record_sinks_.end())
          s->onFrame(ch->camera_id, ch->stream, f);
    }
    if (ch->stream == 0) forwardFanout(*ch, f);
  };
  // 캐시가 바뀔 때마다(STREAMING · GOP 측정 · 대역 내 SPS 변경) 다음 연결에 쓰고 DB 에 남긴다.
  c->on_cache = [this, w, gen](const json& cache) {
    auto ch = w.lock();
    if (!ch) return;
    {
      std::lock_guard lk(mu_);
      if (ch->gen != gen) return;
      ch->cache = cache;
    }
    // DB 쓰기는 구독자(reconcile 등)를 부를 수 있어 RtspClient 콜백 잠금 밖(io 작업)에서 한다.
    asio::post(io_, [this, cam = ch->camera_id, name = ch->name(), cache] { saveCache(cam, name, cache); });
  };
  c->on_clock_skew = [this, w](int64_t skew_ms) {
    auto ch = w.lock();
    if (!ch) return;
    asio::post(io_, [this, cam = ch->camera_id, name = ch->name(), skew_ms] {
      event(cam, "camera.clock_skew", 2, {{"ch", name}, {"skew_ms", skew_ms}});
    });
  };
  // 콜백 안에서 클라이언트를 없애지 않도록 io 로 넘긴다.
  c->on_closed = [this, w, gen](const std::string& cls, const std::string& detail) {
    asio::post(io_, [this, w, gen, cls, detail] {
      if (auto ch = w.lock()) onClosed(ch, gen, cls, detail);
    });
  };
  ch->client = std::move(c);
  ch->client->start();
}

void CameraSessionManager::onClosed(const std::shared_ptr<Channel>& ch, uint64_t gen, const std::string& failure_class,
                                    const std::string& detail) {
  std::unique_ptr<rtsp::RtspClient> old;
  bool went_offline = false, auth_locked = false;
  int64_t delay_ms = 0;
  std::optional<json> stale;  // stale_cache 로 SDP 를 지운 캐시
  const bool limit = failure_class == "session_limit";
  bool lim = false;                 // 세션 한도로 다룬다(limit 이고 카메라가 내려간 것이 아니다)
  int observed = 0;                 // session_limit 때 남길 실측 한도
  std::vector<Closing> to_close;    // 녹화 채널에 세션을 내주려고 닫는 라이브 단계
  std::optional<Target> target;     // 녹화 채널을 아직 설정하지 않은 카메라(녹화 꺼짐)의 팬아웃용
  int peers = 0;
  if (limit) {
    // DB · 피어 조회는 mu_ 밖에서 한다.
    std::function<std::map<std::string, int>()> peer_fn;
    {
      std::lock_guard lk(mu_);
      peer_fn = peer_counts_;
    }
    if (peer_fn) {
      const auto counts = peer_fn();
      if (auto it = counts.find(ch->camera_id); it != counts.end()) peers = std::max(0, it->second);
    }
    if (ch->stream != 0)
      if (auto t = loadTargets(&ch->camera_id); !t.empty()) target = std::move(t[0].second);
  }
  {
    std::lock_guard lk(mu_);
    if (ch->gen != gen) return;
    old = std::move(ch->client);
    if (old) ch->last_stats = old->stats();
    went_offline = ch->online && ch->stream == 0;
    ch->online = false;
    // 인증 실패가 이어지면 카메라 계정이 잠기지 않게 오래 쉰다(R3.4-5).
    ch->auth_failures = failure_class == "auth" ? ch->auth_failures + 1 : 0;
    if (failure_class == "stale_cache") {
      // fast_start 캐시가 스트림과 달랐다 — 캐시 SDP 를 지우고 백오프 없이 일반 경로(DESCRIBE)로 다시 연다(R3.3).
      if (ch->cache.is_object()) ch->cache.erase("sdp");
      stale = ch->cache;
      delay_ms = 0;
    } else if (ch->auth_failures >= kAuthFailLimit) {
      auth_locked = true;
      ch->auth_failures = 0;
      delay_ms = kAuthLockMs;
    } else {
      delay_ms = jitter(kBackoffMs[std::min<size_t>(ch->backoff_idx, kBackoffMs.size() - 1)]);
      ++ch->backoff_idx;
    }
    const int open_now = openSessionsLocked(ch->camera_id, ch.get()) + peers;
    // 열린 세션이 하나도 없는데 TCP 연결이 거부되면 한도가 아니라 카메라 RTSP 서비스가 내려간 것이다(재부팅 등) —
    // 실측 한도를 1 로 깎지 않고 보통 실패처럼 다시 시도한다.
    // (RtspClient 의 실패 detail 은 "<단계>: …" 꼴이다.)
    lim = limit && !(open_now == 0 && detail.rfind("TCP_CONNECT", 0) == 0);
    if (lim) {
      // 카메라가 세션을 더 받지 않는다 — 그 순간 열려 있던 수(이 채널 빼고, 피어 포함)가 실측 한도다(R20.2).
      observed = std::max(1, open_now);
      if (ch->stream != 0) {
        // 라이브 단계는 다시 시도하지 않고 시청자를 녹화 채널 팬아웃으로 보낸다.
        ch->fanout = ch->refs > 0 || ch->lingering;
        auto c0 = channelLocked(ch->camera_id, 0);
        if (!c0->configured && target) configureLocked(*c0, *target);
        if (wantedLocked(*c0) && c0->state == State::Idle) openLocked(c0);
      } else {
        // 녹화 채널이 막혔다 — 라이브 단계를 닫아 세션을 내주고, 그 시청자를 녹화 채널 팬아웃으로 옮긴 뒤 곧 다시 연다.
        for (auto it = channels_.lower_bound({ch->camera_id, 1});
             it != channels_.end() && it->first.first == ch->camera_id; ++it) {
          auto& live = it->second;
          if (live->fanout || (live->refs == 0 && !live->lingering)) continue;
          closeLocked(live, to_close);
          live->fanout = true;
        }
        if (!to_close.empty())
          delay_ms = std::max<int64_t>(1, static_cast<int64_t>(jitter(kBackoffMs[0]) * opts_.backoff_scale));
      }
    }
    if (wantedLocked(*ch)) {
      ch->state = State::Backoff;
      scheduleRetry(ch, delay_ms);
    } else {
      ch->state = State::Idle;
    }
  }
  old.reset();
  finishClosing(std::move(to_close));
  if (stale) saveCache(ch->camera_id, ch->name(), *stale);
  if (lim) {
    saveObservedMax(ch->camera_id, observed);
    nvr::log::json({{"level", "warn"}, {"cam", ch->camera_id}, {"ch", ch->name()}, {"msg", "카메라 세션 한도"},
                    {"observed_max_sessions", observed}, {"detail", detail}});
  }
  {
    std::shared_lock lk(sinks_mu_);
    for (auto* s : sinks_) s->onChannelDown(ch->camera_id, ch->stream);
  }
  // 팬아웃 전달은 끊김을 알린 뒤에 건다 — 먼저 걸면 갈아탄 키프레임을 위 onChannelDown 이 지운다.
  if (lim) {
    std::lock_guard lk(mu_);
    syncFanoutLocked(ch->camera_id);
  }
  if (went_offline)
    event(ch->camera_id, "camera.offline", 2, {{"ch", ch->name()}, {"failure_class", failure_class}, {"detail", detail}});
  if (auth_locked) {
    nvr::log::json({{"level", "warn"}, {"cam", ch->camera_id}, {"ch", ch->name()}, {"msg", "인증 실패 3회 — 재연결 보류"},
                    {"wait_ms", delay_ms}});
    event(ch->camera_id, "camera.auth_failed", 3, {{"ch", ch->name()}, {"detail", detail}, {"wait_ms", delay_ms}});
  }
}

void CameraSessionManager::scheduleRetry(const std::shared_ptr<Channel>& ch, int64_t delay_ms) {
  ch->retry_timer.expires_after(std::chrono::milliseconds(delay_ms));
  std::weak_ptr<Channel> w = ch;
  const uint64_t gen = ch->gen;
  ch->retry_timer.async_wait([this, w, gen](const std::error_code& ec) {
    if (ec) return;
    auto ch = w.lock();
    if (!ch) return;
    std::lock_guard lk(mu_);
    if (ch->gen != gen || ch->state != State::Backoff) return;
    if (wantedLocked(*ch))
      openLocked(ch);
    else
      ch->state = State::Idle;
  });
}

void CameraSessionManager::finishClosing(std::vector<Closing> list) {
  for (auto& c : list) {
    c.client->stop();
    c.client.reset();
    std::shared_lock lk(sinks_mu_);
    for (auto* s : sinks_) s->onChannelDown(c.ch->camera_id, c.ch->stream);
  }
}

void CameraSessionManager::saveCache(const std::string& camera_id, const std::string& channel, const json& cache) {
  // 녹화 · 라이브 채널은 URL 이 달라 SDP · control 도 다르므로 rtsp_cache 를 채널 이름으로 나눠 둔다.
  std::lock_guard lk(cache_mu_);
  try {
    db::CameraRepo repo(db_);
    if (auto cam = repo.get(camera_id)) {
      json all = cam->rtsp_cache.is_object() ? cam->rtsp_cache : json::object();
      if (all.value(channel, json()) == cache) return;
      all[channel] = cache;
      repo.updateFields(camera_id, {{"rtsp_cache", all}});
    }
  } catch (const std::exception& ex) {
    nvr::log::json({{"level", "warn"}, {"cam", camera_id}, {"msg", "rtsp_cache 저장 실패"}, {"detail", ex.what()}});
  }
}

void CameraSessionManager::saveObservedMax(const std::string& camera_id, int sessions) {
  std::lock_guard lk(cache_mu_);
  try {
    db::CameraRepo repo(db_);
    auto cam = repo.get(camera_id);
    if (!cam) return;
    json all = cam->rtsp_cache.is_object() ? cam->rtsp_cache : json::object();
    if (all.value("observed_max_sessions", json()) == sessions) return;
    const auto now = std::chrono::steady_clock::now();
    auto it = observed_saved_.find(camera_id);
    if (it != observed_saved_.end() && now - it->second < kObservedWriteGap) return;
    all["observed_max_sessions"] = sessions;
    repo.updateFields(camera_id, {{"rtsp_cache", all}});
    observed_saved_[camera_id] = now;
  } catch (const std::exception& ex) {
    nvr::log::json({{"level", "warn"}, {"cam", camera_id}, {"msg", "observed_max_sessions 저장 실패"}, {"detail", ex.what()}});
  }
}

std::map<std::string, int> CameraSessionManager::sessionCounts() const {
  std::lock_guard lk(mu_);
  std::map<std::string, int> out;
  for (const auto& [key, ch] : channels_)
    if (ch->state == State::Connecting || ch->state == State::Streaming) ++out[key.first];
  return out;
}

void CameraSessionManager::setPeerSessionCounts(std::function<std::map<std::string, int>()> fn) {
  std::lock_guard lk(mu_);
  peer_counts_ = std::move(fn);
}

void CameraSessionManager::invalidateSdp(const std::string& camera_id) {
  {
    std::lock_guard lk(mu_);
    for (auto& [key, ch] : channels_)
      if (key.first == camera_id && ch->cache.is_object()) ch->cache.erase("sdp");
  }
  std::lock_guard lk(cache_mu_);
  try {
    db::CameraRepo repo(db_);
    if (auto cam = repo.get(camera_id); cam && cam->rtsp_cache.is_object()) {
      json all = cam->rtsp_cache;
      bool changed = false;
      for (auto& c : all)
        if (c.is_object()) changed = c.erase("sdp") > 0 || changed;
      if (changed) repo.updateFields(camera_id, {{"rtsp_cache", all}});
    }
  } catch (const std::exception& ex) {
    nvr::log::json({{"level", "warn"}, {"cam", camera_id}, {"msg", "rtsp_cache SDP 무효화 실패"}, {"detail", ex.what()}});
  }
}

void CameraSessionManager::reconcile() {
  auto targets = loadTargets(nullptr);
  std::vector<Closing> to_close;
  {
    std::lock_guard lk(mu_);
    std::set<std::string> seen;
    for (const auto& [id, t] : targets) {
      seen.insert(id);
      // 녹화 채널은 필요하면 만들고, 그 밖의 채널은 이미 있는 것(라이브 시청 중)만 설정을 고친다.
      if (t.record && recording_allowed_) channelLocked(id, 0);
      for (auto& [key, ch] : channels_)
        if (key.first == id) configureLocked(*ch, t);
    }
    for (auto& [key, ch] : channels_) {
      if (!seen.count(key.first)) ch->configured = ch->enabled = ch->record_wanted = false;
      applyLocked(ch, to_close);
    }
  }
  finishClosing(std::move(to_close));
}

void CameraSessionManager::start() {
  {
    std::lock_guard lk(mu_);
    if (started_) return;
    started_ = true;
    io_.restart();
    work_ = std::make_unique<asio::executor_work_guard<asio::io_context::executor_type>>(io_.get_executor());
    for (int i = 0; i < kIoThreads; ++i) threads_.emplace_back([this] { io_.run(); });
  }
  reconcile();
}

void CameraSessionManager::stop() {
  std::vector<Closing> to_close;
  {
    std::lock_guard lk(mu_);
    if (!started_) return;
    started_ = false;
    for (auto& [key, ch] : channels_) {
      ++ch->linger_gen;
      ch->lingering = false;
      ch->linger_timer.cancel();
      closeLocked(ch, to_close);
    }
  }
  finishClosing(std::move(to_close));
  work_.reset();
  io_.stop();
  for (auto& t : threads_) t.join();
  threads_.clear();
}

void CameraSessionManager::acquireLive(const std::string& camera_id, int stream) {
  auto targets = loadTargets(&camera_id);
  std::vector<Closing> to_close;
  {
    std::lock_guard lk(mu_);
    auto ch = channelLocked(camera_id, stream);
    if (!ch->configured && !targets.empty()) configureLocked(*ch, targets[0].second);
    ++ch->refs;
    ++ch->linger_gen;
    ch->lingering = false;
    ch->linger_timer.cancel();
    applyLocked(ch, to_close);
  }
  finishClosing(std::move(to_close));
}

void CameraSessionManager::releaseLive(const std::string& camera_id, int stream) {
  std::lock_guard lk(mu_);
  auto it = channels_.find({camera_id, stream});
  if (it == channels_.end() || it->second->refs == 0) return;
  auto ch = it->second;
  if (--ch->refs > 0) return;
  // 마지막 시청자가 떠나도 live_linger_s 동안 열어 둔다 — 곧 돌아오는 시청자(화면 전환)에게 재연결 지연이 없게.
  ch->lingering = true;
  const uint64_t lg = ++ch->linger_gen;
  ch->linger_timer.expires_after(std::chrono::seconds(opts_.live_linger_s));
  std::weak_ptr<Channel> w = ch;
  ch->linger_timer.async_wait([this, w, lg](const std::error_code& ec) {
    if (ec) return;
    if (auto ch = w.lock()) lingerExpired(ch, lg);
  });
}

void CameraSessionManager::lingerExpired(const std::shared_ptr<Channel>& ch, uint64_t linger_gen) {
  std::vector<Closing> to_close;
  {
    std::lock_guard lk(mu_);
    if (ch->linger_gen != linger_gen || !ch->lingering) return;
    ch->lingering = false;
    applyLocked(ch, to_close);
  }
  finishClosing(std::move(to_close));
}

json CameraSessionManager::diagnostics(const std::string& camera_id) {
  const bool known = db::CameraRepo(db_).get(camera_id).has_value();
  std::lock_guard lk(mu_);
  json chans = json::object();
  bool any = false;
  for (const char* name : {"record", "live"})
    chans[name] = {{"state", "idle"}, {"attempts", json::array()}, {"stats", statsJson({})}};
  for (const auto& [key, chp] : channels_) {
    if (key.first != camera_id) continue;
    any = true;
    const auto& ch = *chp;
    chans[ch.name()] = {{"state", stateName(ch.state)},
                   {"attempts", json(ch.attempts)},
                   {"stats", statsJson(ch.client ? ch.client->stats() : ch.last_stats)}};
    if (ch.fanout) chans[ch.name()]["fanout"] = true;  // 세션 한도로 녹화 채널 팬아웃 중(R20.2)
  }
  if (!known && !any) return nullptr;
  return {{"camera_id", camera_id}, {"channels", std::move(chans)}};
}

void CameraSessionManager::event(const std::string& camera_id, const std::string& type, int severity, json data) {
  if (!events_) return;
  nvr::dto::Event ev;
  ev.id = nvr::Uuid::generate().str();
  ev.camera_id = camera_id;
  ev.type = type;
  ev.severity = severity;
  ev.start_us = ev.end_us = nvr::nowUs();
  ev.source = "ingest";
  ev.data = std::move(data);
  try {
    events_->insert(ev);
  } catch (const std::exception& ex) {
    nvr::log::json({{"level", "warn"}, {"cam", camera_id}, {"msg", "이벤트 저장 실패"}, {"detail", ex.what()}});
  }
}

}  // namespace nvr::server::ingest
