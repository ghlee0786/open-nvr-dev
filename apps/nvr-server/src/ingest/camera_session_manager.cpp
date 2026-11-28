#include "ingest/camera_session_manager.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <deque>
#include <optional>
#include <random>
#include <set>

#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include <kcrypto/kcrypto.h>

#include "auth/audit_log.h"
#include "db/repos.h"
#include "ingest/audio_policy.h"
#include "ingest/camera_auth.h"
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
constexpr std::array<int64_t, 6> kBackoffMs = {1000, 2000, 4000, 8000, 16000, 30000};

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
  bool dual = false;  // recording.dual_record — 녹화가 허락되지 않은 노드(Standby)도 이 카메라는 녹화한다(R7.5)
  std::string host;  // cameras.host — 자격 증명은 이 호스트와 credential_hosts 의 주소로만 보낸다(R15 ② · 결정 U-006)
  std::vector<std::string> credential_hosts;
  std::string record_url, live_url, username, password;
  std::vector<std::string> profile_urls;  // media_profiles 순서 — stream 2 이상(스트림 사다리의 다른 단계)
  bool tcp = true;
  json cache;  // cameras.rtsp_cache = {"record":{…},"live":{…}}
  std::string audio_policy = "disabled";
  rtsp::CameraTls tls;  // rtsps:// 의 신뢰 규칙(on_learn 은 openLocked 가 붙인다)
  bool allow_basic = false;  // cameras.allow_basic_auth(R15)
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
  rtsp::CameraTls tls;
  bool allow_basic = false;
  // 카메라에 계정이 있는데 이 채널 주소의 호스트가 카메라 host 와 달라 싣지 않았다(R15 · 결정 P(1) — NAT 가 알린 주소 등).
  // 인증 실패를 camera.auth_failed 가 아니라 credential_host_mismatch 로 알린다(설정마다 한 번).
  bool creds_withheld = false, withheld_reported = false;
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
  int attempt = 0, backoff_idx = 0, auth_failures = 0;  // auth_failures: 자격 증명 없이 받은 인증 거절(채널 안에서만)
  bool auth_busy = false;  // 카메라 인증 몫(CameraAuthLock::tryBegin)을 잡은 연결이 진행 중
  bool online = false;
  // 세션 한도 실측(R20.2)용: 마지막 비디오 프레임 · STREAMING 이 된 단조 시각, 연속된 503 · 연결 거부 관찰 수
  std::atomic<int64_t> last_rx_mono{0};
  int64_t online_since_mono = 0;
  int limit_rejects = 0;
  int64_t limit_since_mono = 0;  // 녹화 채널이 세션 한도로 처음 거절된 단조 시각(0 = 아님) — 1초 재시도 창(R7.6)
  bool limit_alarmed = false;    // camera.record_session_limit 를 남겼다
  std::deque<json> attempts;
  std::string last_failure;  // 마지막으로 닫힌 시도의 failure_class(받기 시작하면 지움) — cameraState
  bool reopen = false;  // 설정이 바뀌어 다시 열어야 한다
  bool identity_checked = false;  // 이번 시도의 장치 대조를 마쳤다(다음 시도는 다시 — 5분 캐시는 대조 쪽이 한다)
  rtsp::RtspClient::Stats last_stats;
  asio::steady_timer retry_timer, linger_timer;
};

namespace {
constexpr int64_t kAliveRxUs = 1'500'000;   // 이 안에 프레임을 받은 채널만 「살아 있는 세션」 으로 센다
constexpr int64_t kSettledUs = 5'000'000;   // STREAMING 이 된 지 이만큼 지난 채널만 센다(재부팅 · 재연결 직후 제외)
constexpr int kSoftRejectRepeats = 3;       // 503 · 연결 거부는 연속 이만큼 관찰될 때만 반영(453 은 1번)
// 피어 세션: 내리기(거절)는 끊긴 노드의 세션이 카메라에 남는 Session timeout(기본 60초) 동안 세고, 올리기는 살아 있는
// 피어(하트비트 3초 안)만 센다 — 어느 쪽도 실제보다 낮게 굳지 않게.
constexpr int64_t kPeerLingerUs = 60'000'000;
constexpr int64_t kPeerFreshUs = 3'000'000;
}  // namespace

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

void CameraSessionManager::setRecordingAllowed(bool allowed, std::string reason) {
  bool started;
  {
    std::lock_guard lk(mu_);
    recording_allowed_ = allowed;
    recording_reason_ = std::move(reason);
    started = started_;
  }
  if (started) reconcile();
}

void CameraSessionManager::setRecordingKeep(std::set<std::string> cameras) {
  bool started;
  {
    std::lock_guard lk(mu_);
    if (recording_keep_ == cameras) return;
    recording_keep_ = std::move(cameras);
    started = started_;
  }
  if (started) reconcile();
}

std::set<std::string> CameraSessionManager::recordingDigest() const {
  std::set<std::string> out;
  std::lock_guard lk(mu_);
  for (const auto& [key, ch] : channels_)
    if (key.second == 0 && ch->online && ch->record_wanted) out.insert(key.first);
  return out;
}

std::set<std::string> CameraSessionManager::recordBlocked() const {
  std::set<std::string> out;
  std::lock_guard lk(mu_);
  for (const auto& [key, ch] : channels_)
    if (key.second == 0 && ch->record_wanted && ch->limit_since_mono != 0 && ch->state != State::Streaming)
      out.insert(key.first);
  return out;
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
    t.dual = c.recording.dual_record;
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
    // 장치 지문이 저장값과 다른 카메라(identity_state=device_mismatch)에는 관리자가 확인할 때까지 자격 증명을 보내지 않는다(R15 ③).
    // TLS 불일치(mismatch)는 막지 않는다 — 연결마다 핸드셰이크 직후 · 자격 증명 전에 판정하므로(R3.2) 맞는 인증서가 돌아오면
    // 관리자 조치 없이도 녹화가 이어진다. 업그레이드 전 행의 mismatch 도 이 뜻이라 업그레이드로 끊기지 않는다.
    const bool send_credentials = c.identity_state != "device_mismatch";
    t.host = c.host;
    t.credential_hosts = c.credential_hosts;
    if (send_credentials) t.username = c.username;
    if (opts_.secrets && send_credentials) {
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
    t.tls.trust = c.tls_trust;
    t.tls.fingerprint = c.tls_fingerprint;
    t.tls.ca_pem = c.tls_ca_pem;
    t.allow_basic = c.allow_basic_auth;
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
  // 카메라 host 와 다른 호스트의 주소(NAT 가 알린 주소 · 옛 행 · 손으로 넣은 주소)에는 자격 증명을 보내지 않는다(R15 · 결정 P(1)).
  const bool creds = ingest::credentialHostAllowed(url, t.host, t.credential_hosts);
  const std::string& username = creds ? t.username : std::string();
  const std::string& password = creds ? t.password : std::string();
  // tofu 가 다른 채널에서 배워 DB 에 넣은 지문(빈 값 → 지문)은 받아들이기만 하고 다시 열지 않는다. 관리자가 지문을
  // 바꾸거나 지워(다시 tofu) 바뀐 것은 다시 연다.
  const bool tls_changed = ch.tls.trust != t.tls.trust || ch.tls.ca_pem != t.tls.ca_pem ||
                           (ch.tls.fingerprint != t.tls.fingerprint && !ch.tls.fingerprint.empty());
  const bool changed = ch.configured && (ch.url != url || ch.username != username || ch.password != password ||
                                         ch.tcp != t.tcp || tls_changed || ch.allow_basic != t.allow_basic);
  if (!ch.configured || changed) {
    // 처음이면 DB 의 캐시로 빠른 재연결을 하고, 주소 · 계정이 바뀌었으면 앞 캐시는 쓸 수 없다.
    ch.cache = changed ? json() : t.cache.value(ch.name(), json());
    ch.backoff_idx = ch.auth_failures = 0;
    if (changed) CameraAuthLock::shared().reset(ch.camera_id);  // 계정 · 주소가 바뀌었다 — 앞 거절은 새 계정과 상관없다
  } else if (ch.cache.is_object() && ch.cache.contains("sdp") && !t.cache.value(ch.name(), json()).contains("sdp")) {
    // DB 쪽에서 SDP 를 지웠다(재조사 · 인코더 설정 변경 — OnvifManager::invalidateSdp) → 다음 연결은 DESCRIBE 부터.
    ch.cache.erase("sdp");
  }
  ch.configured = true;
  ch.enabled = t.enabled;
  ch.record_wanted = ch.stream == 0 && recordsLocked(ch.camera_id, t);
  ch.url = url;
  ch.username = username;
  ch.password = password;
  const bool withheld = !creds && (!t.username.empty() || !t.password.empty());
  if (withheld != ch.creds_withheld || changed) ch.withheld_reported = false;
  ch.creds_withheld = withheld;
  ch.tcp = t.tcp;
  ch.tls = t.tls;
  ch.allow_basic = t.allow_basic;
  // 오디오 정책이 바뀌면 SETUP 할 트랙이 달라지므로 다시 연다. SDP 는 그대로라 캐시는 둔다.
  const bool want_audio = t.audio_policy != "disabled";
  ch.reopen = ch.reopen || changed || ch.want_audio != want_audio;
  ch.want_audio = want_audio;
  ch.record_audio = t.audio_policy == "live_and_record";
}

bool CameraSessionManager::recordsLocked(const std::string& camera_id, const Target& t) const {
  return t.record && (recording_allowed_ || t.dual || recording_keep_.count(camera_id) > 0);
}

bool CameraSessionManager::wantedLocked(const Channel& ch) const {
  return started_ && ch.configured && ch.enabled && !ch.url.empty() &&
         (ch.record_wanted || ch.refs > 0 || ch.lingering);
}

// 원하는 상태와 지금 상태를 맞춘다.
void CameraSessionManager::applyLocked(const std::shared_ptr<Channel>& ch, std::vector<Closing>& to_close) {
  if (ch->reopen) {
    ch->reopen = false;
    closeLocked(ch, to_close);
  }
  const bool wanted = wantedLocked(*ch);
  if (wanted && ch->state == State::Idle)
    openLocked(ch);
  else if (!wanted)
    closeLocked(ch, to_close);
}

// 클라이언트를 떼어 to_close 로 넘긴다. RtspClient::stop 은 도는 콜백이 끝나기를 기다리므로, 그 콜백이 기다리는
// mu_ 를 쥔 채 부르면 서로 기다린다 — 그래서 멈추는 것은 finishClosing 이 잠금 밖에서 한다.
void CameraSessionManager::closeLocked(const std::shared_ptr<Channel>& ch, std::vector<Closing>& to_close) {
  if (ch->state == State::Idle) return;
  ++ch->gen;
  ch->retry_timer.cancel();
  ch->state = State::Idle;
  ch->online = false;
  if (ch->auth_busy) {  // 결과 없이 닫는다 — 잡은 몫을 놓는다
    ch->auth_busy = false;
    CameraAuthLock::shared().finish(ch->camera_id, false, 0);
  }
  if (ch->client) {
    ch->last_stats = ch->client->stats();
    to_close.push_back(Closing{ch, std::move(ch->client)});
  }
}

void CameraSessionManager::startIdentityCheckLocked(const std::shared_ptr<Channel>& ch) {
  ch->retry_timer.cancel();
  const uint64_t gen = ++ch->gen;
  ch->state = State::Connecting;
  identity_checks_.remove_if([](const IdentityCheck& c) { return c.done->load(); });  // 끝난 것은 join 이 바로 끝난다
  auto done = std::make_shared<std::atomic<bool>>(false);
  std::weak_ptr<Channel> w = ch;
  identity_checks_.push_back({done, std::jthread([this, w, gen, done, cam = ch->camera_id] {
                                // 진입점 — 예외는 자격 증명을 보내지 않는 쪽으로(프로세스를 끝내지 않는다, 리뷰 ed99 A2)
                                bool ok = false;
                                try {
                                  ok = opts_.pre_connect_check(cam);
                                } catch (const std::exception& e) {
                                  nvr::log::json({{"level", "warn"}, {"event", "camera.identity_check_failed"}, {"cam", cam}, {"error", e.what()}});
                                }
                                asio::post(io_, [this, w, gen, ok] {
                                  auto ch = w.lock();
                                  if (!ch) return;
                                  {
                                    std::lock_guard lk(mu_);
                                    if (!started_ || ch->gen != gen || ch->state != State::Connecting || ch->client) return;
                                    if (!wantedLocked(*ch)) {
                                      ch->state = State::Idle;
                                    } else if (ok) {
                                      ch->identity_checked = true;
                                      openLocked(ch);
                                    } else {
                                      // 장치가 바뀌었다 — 자격 증명을 보내지 않는다. 설정을 다시 읽으면 device_mismatch 라 자격 증명
                                      // 없는 Target 으로 다시 연다(reopen). 그 전에는 짧게 되풀이하지 않는다.
                                      ch->state = State::Backoff;
                                      scheduleRetry(ch, std::max<int64_t>(1, static_cast<int64_t>(kAuthLockMs * opts_.backoff_scale)));
                                    }
                                  }
                                  if (!ok) reconcile();
                                });
                                done->store(true);
                              })});
}

void CameraSessionManager::openLocked(const std::shared_ptr<Channel>& ch) {
  // 자격 증명을 보내는 연결 앞에 장치 대조(R15 ③ · P3a) — 네트워크라 별도 스레드에서 하고 끝나면 여기로 돌아온다.
  if (opts_.pre_connect_check && !ch->username.empty() && !ch->identity_checked) return startIdentityCheckLocked(ch);
  ch->identity_checked = false;
  // 자격 증명을 실을 연결은 카메라 인증 몫을 먼저 잡는다(R3.4-5 — 다른 채널 · PullPoint · GOP 적용과 합쳐 거절 3번까지, 진행 중인
  // 시도도 센다). 잠금 중이거나 몫이 없으면 보내지 않고 기다린다.
  if (ch->auth_busy) {
    ch->auth_busy = false;
    CameraAuthLock::shared().finish(ch->camera_id, false, 0);
  }
  if (!ch->username.empty()) {
    if (!CameraAuthLock::shared().tryBegin(ch->camera_id)) {
      const int64_t left = CameraAuthLock::shared().remainingMs(ch->camera_id);
      ch->state = State::Backoff;
      scheduleRetry(ch, left > 0 ? left : std::max<int64_t>(1, static_cast<int64_t>(1000 * opts_.backoff_scale)));
      return;
    }
    ch->auth_busy = true;
  }
  ch->retry_timer.cancel();
  const uint64_t gen = ++ch->gen;
  ch->state = State::Connecting;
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
  o.tls = ch->tls;
  o.tls.on_learn = [this, cam = ch->camera_id](const std::string& fp) { learnFingerprint(cam, fp); };
  o.require_tls = opts_.certified;
  o.check_address = opts_.check_address;
  o.auth_policy.md5 = !opts_.certified;
  o.auth_policy.basic = !opts_.certified && ch->allow_basic;  // Basic 은 카메라별 allow_basic_auth 를 켠 때만(R15)
  auto c = std::make_unique<rtsp::RtspClient>(io_, std::move(o));
  // 채널이 클라이언트를 가지므로 콜백은 약한 참조로 잡는다.
  std::weak_ptr<Channel> w = ch;
  c->on_auth = [this, cam = ch->camera_id, name = ch->name()](const std::string& scheme, const std::string& algorithm) {
    if (scheme == "digest" && algorithm == "MD5")
      asio::post(io_, [this, cam, name, algorithm] { weakAuth(cam, name, algorithm); });
  };
  c->on_identity_mismatch = [this, cam = ch->camera_id, name = ch->name()](const std::string& fp) {
    asio::post(io_, [this, cam, name, fp] { identityMismatch(cam, name, fp); });
  };
  c->on_stage = [this, w, gen](const rtsp::StageEvent& e) {
    auto ch = w.lock();
    if (!ch) return;
    bool came_online = false;
    int concurrent = 0;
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
        ch->last_failure.clear();
        ch->backoff_idx = ch->auth_failures = 0;
        ch->auth_busy = false;
        CameraAuthLock::shared().reset(ch->camera_id);
        came_online = !ch->online && ch->stream == 0;
        ch->online = true;
        ch->online_since_mono = nvr::monotonicUs();
        ch->limit_rejects = 0;
        ch->limit_since_mono = 0;
        ch->limit_alarmed = false;
        // 동시에 n 개가 받고 있으면 한도는 n 이상이다 — 실측 값이 그보다 낮으면 올린다(R20.2, 리뷰 dc0b F1)
        const int64_t now = nvr::monotonicUs();
        concurrent = 1 + (peer_sessions_ ? peer_sessions_(ch->camera_id, kPeerFreshUs) : 0);
        for (const auto& [key, other] : channels_)
          if (key.first == ch->camera_id && other != ch && other->online && now - other->last_rx_mono <= kAliveRxUs)
            ++concurrent;
      }
    }
    if (came_online) event(ch->camera_id, "camera.online", 1, {{"ch", ch->name()}});
    if (concurrent > 1)
      asio::post(io_, [this, cam = ch->camera_id, n = concurrent] { saveObservedMaxSessions(cam, n, true); });
  };
  c->on_stream_info = [this, w, gen](const nvr::StreamParams& p) {
    auto ch = w.lock();
    if (!ch || ch->gen != gen) return;
    std::shared_lock lk(sinks_mu_);
    for (auto* s : sinks_) s->onStreamInfo(ch->camera_id, ch->stream, p);
  };
  // 풀 버퍼를 쓰는 공유 프레임을 sink 에 그대로 넘긴다(복사 0회, c5 DECISIONS 9).
  c->on_shared_frame = [this, w, gen](std::shared_ptr<const nvr::Frame> f, int64_t) {
    auto ch = w.lock();
    if (!ch || ch->gen != gen) return;
    rx_bytes_ += static_cast<int64_t>(f->data.size());
    if (f->track == nvr::Track::Video) {
      ch->last_ts = f->ts_us;
      ch->last_rx_mono = nvr::monotonicUs();
    }
    // live_only 의 오디오는 청취(LiveHub)에만 가고 녹화기에는 가지 않는다(R8.10).
    const bool no_record = f->track == nvr::Track::Audio && !ch->record_audio;
    std::shared_lock lk(sinks_mu_);
    for (auto* s : sinks_)
      if (!no_record || std::find(record_sinks_.begin(), record_sinks_.end(), s) == record_sinks_.end())
        s->onFrame(ch->camera_id, ch->stream, f);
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

void CameraSessionManager::onClosed(const std::shared_ptr<Channel>& ch, uint64_t gen, std::string failure_class,
                                    const std::string& detail) {
  std::unique_ptr<rtsp::RtspClient> old;
  bool went_offline = false, auth_locked = false, withheld_event = false;
  int64_t delay_ms = 0;
  std::optional<json> stale;  // stale_cache 로 SDP 를 지운 캐시
  int observed = 0;           // 세션 한도 실측 — 거절될 때 이 카메라에 열려 있던 세션 수(R20.2)
  std::vector<int> preempt;   // 녹화를 위해 비울 라이브 단계(R20.2 우선순위)
  bool limit_alarm = false;
  {
    std::lock_guard lk(mu_);
    if (ch->gen != gen) return;
    old = std::move(ch->client);
    if (old) ch->last_stats = old->stats();
    // 카메라가 453 · 503 · 연결 거부로 거절했을 때 같은 카메라에 살아 있는 세션(자리 잡은 뒤 최근 프레임을 받는 채널)이
    // 있으면 그 수가 카메라의 세션 한도다. 없으면(카메라가 꺼졌거나 재부팅 중 · 다른 곳이 다 쓰는 중) 실측하지 않는다.
    // 453(대역 · 세션 한도의 명시)은 한 번으로, 503 · 연결 거부(바쁨 · 재시작일 수도 있다)는 연속으로 되풀이될 때만 반영한다.
    const bool refused = old && ch->last_stats.connection_refused;
    if (failure_class == "session_limit" || refused) {
      const int64_t now = nvr::monotonicUs();
      // 다른 노드가 연 세션(장애 조치 겹침 · 이중 녹화)도 카메라의 세션이다(R20.2 — 모든 노드의 합, 리뷰 dc0b MINOR 2).
      int alive = peer_sessions_ ? peer_sessions_(ch->camera_id, kPeerLingerUs) : 0;
      for (const auto& [key, other] : channels_)
        if (key.first == ch->camera_id && other != ch && other->online && now - other->online_since_mono >= kSettledUs &&
            now - other->last_rx_mono <= kAliveRxUs)
          ++alive;
      if (alive > 0) {
        failure_class = "session_limit";
        const bool explicit_limit = detail.rfind("453 ", 0) == 0;
        if (explicit_limit || ++ch->limit_rejects >= kSoftRejectRepeats) observed = alive;
      } else {
        ch->limit_rejects = 0;
      }
    } else {
      ch->limit_rejects = 0;
    }
    went_offline = ch->online && ch->stream == 0;
    ch->online = false;
    // 계정을 싣지 않은 채널(카메라 host 와 다른 호스트)의 인증 실패는 자격 증명 오류가 아니라 주소 문제다 — 원인을 따로 알린다.
    if (failure_class == "auth" && ch->creds_withheld) {
      failure_class = "credential_host_mismatch";
      withheld_event = !ch->withheld_reported;
      ch->withheld_reported = true;
    }
    ch->last_failure = failure_class;
    // 인증 실패가 이어지면 카메라 계정이 잠기지 않게 오래 쉰다(R3.4-5) — 횟수는 카메라마다 하나(채널 · PullPoint · GOP 적용 합계).
    if (ch->auth_busy) {
      ch->auth_busy = false;
      auth_locked = CameraAuthLock::shared().finish(
          ch->camera_id, failure_class == "auth", std::max<int64_t>(1, static_cast<int64_t>(kAuthLockMs * opts_.backoff_scale)));
    } else {
      // 자격 증명을 싣지 않은 연결(device_mismatch 등)의 인증 거절은 카메라 계정과 상관없다 — 채널 안에서만 센다.
      ch->auth_failures = failure_class == "auth" ? ch->auth_failures + 1 : 0;
      if (ch->auth_failures >= kAuthFailLimit) {
        auth_locked = true;
        ch->auth_failures = 0;
      }
    }
    if (failure_class == "stale_cache") {
      // fast_start 캐시가 스트림과 달랐다 — 캐시 SDP 를 지우고 백오프 없이 일반 경로(DESCRIBE)로 다시 연다(R3.3).
      if (ch->cache.is_object()) ch->cache.erase("sdp");
      stale = ch->cache;
      delay_ms = 0;
    } else if (failure_class == "identity" || failure_class == "basic_only" || failure_class == "credential_host_mismatch") {
      // 서버 인증서가 신뢰 규칙에 맞지 않는다 · Basic 만 받는 카메라인데 Basic 이 꺼져 있다 — 관리자가 지문 · 신뢰 규칙 ·
      // allow_basic_auth 를 고칠 때까지(그러면 reconcile 이 다시 연다) 짧게 되풀이하지 않는다.
      delay_ms = kAuthLockMs;
    } else if (auth_locked) {
      delay_ms = kAuthLockMs;
    } else if (const bool record_limit = failure_class == "session_limit" && ch->stream == 0 && ch->record_wanted;
               record_limit && (ch->limit_since_mono == 0 ||
                                nvr::monotonicUs() - ch->limit_since_mono < opts_.session_limit_retry_window_ms * 1000)) {
      // 녹화(주)가 세션 한도에 걸렸다(R7.6 예외 — 끊긴 노드의 세션이 Session timeout 동안 남음 · 겹침). 라이브 단계를 비우고
      // 늘지 않는 1초 간격으로 다시 시도한다.
      if (ch->limit_since_mono == 0) ch->limit_since_mono = nvr::monotonicUs();
      delay_ms = 1000;
      for (const auto& [key, other] : channels_)
        if (key.first == ch->camera_id && key.second > 0 && other->state != State::Idle) preempt.push_back(key.second);
    } else {
      delay_ms = jitter(kBackoffMs[std::min<size_t>(ch->backoff_idx, kBackoffMs.size() - 1)]);
      ++ch->backoff_idx;
      if (record_limit && !ch->limit_alarmed) limit_alarm = ch->limit_alarmed = true;
    }
    delay_ms = std::max<int64_t>(1, static_cast<int64_t>(delay_ms * opts_.backoff_scale));
    if (failure_class == "auth") delay_ms = std::max(delay_ms, CameraAuthLock::shared().remainingMs(ch->camera_id));
    if (wantedLocked(*ch)) {
      ch->state = State::Backoff;
      scheduleRetry(ch, delay_ms);
    } else {
      ch->state = State::Idle;
    }
  }
  old.reset();
  if (stale) saveCache(ch->camera_id, ch->name(), *stale);
  if (observed > 0) {
    nvr::log::json({{"level", "warn"}, {"cam", ch->camera_id}, {"ch", ch->name()}, {"event", "camera.session_limit"},
                    {"open_sessions", observed}, {"detail", detail}});
    saveObservedMaxSessions(ch->camera_id, observed, false);
  }
  {
    std::shared_lock lk(sinks_mu_);
    for (auto* s : sinks_) s->onChannelDown(ch->camera_id, ch->stream);
  }
  if (went_offline)
    event(ch->camera_id, "camera.offline", 2, {{"ch", ch->name()}, {"failure_class", failure_class}, {"detail", detail}});
  if (withheld_event) {
    nvr::log::json({{"level", "warn"}, {"cam", ch->camera_id}, {"ch", ch->name()}, {"event", "camera.credential_host_mismatch"},
                    {"msg", "채널 주소의 호스트가 카메라 host 와 달라 자격 증명을 보내지 않았다 — rtsp_uri 또는 host 를 고치거나, "
                     "그 호스트를 카메라의 credential_hosts(허용 목록)에 넣으면 풀린다"}});
    event(ch->camera_id, "camera.credential_host_mismatch", 3,
          {{"ch", ch->name()}, {"failure_class", failure_class}, {"detail", detail}, {"wait_ms", delay_ms},
           {"hint", "credential_hosts"}});
  }
  if (limit_alarm) {
    nvr::log::json({{"level", "warn"}, {"cam", ch->camera_id}, {"event", "camera.record_session_limit"}, {"detail", detail}});
    event(ch->camera_id, "camera.record_session_limit", 3,
          {{"ch", ch->name()}, {"detail", detail}, {"window_ms", opts_.session_limit_retry_window_ms}});
  }
  if (!preempt.empty()) preemptLive(ch->camera_id, preempt);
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

json CameraSessionManager::sessionCounts() const {
  json out = json::object();
  std::lock_guard lk(mu_);
  for (const auto& [key, ch] : channels_)
    if (ch->online) out[key.first] = out.value(key.first, 0) + 1;
  return out;
}

json CameraSessionManager::channelCounts() const {
  std::set<std::string> rec, live;
  std::lock_guard lk(mu_);
  for (const auto& [key, ch] : channels_)
    if (ch->online) (key.second == 0 ? rec : live).insert(key.first);
  return {{"cameras", rec.size()}, {"live_relay", live.size()}};
}

void CameraSessionManager::saveObservedMaxSessions(const std::string& camera_id, int open_sessions, bool raise) {
  std::lock_guard lk(cache_mu_);
  try {
    db::CameraRepo repo(db_);
    if (auto cam = repo.get(camera_id)) {
      json all = cam->rtsp_cache.is_object() ? cam->rtsp_cache : json::object();
      const auto it = all.find("observed_max_sessions");
      const bool has = it != all.end() && it->is_number_integer() && it->get<int64_t>() >= 1;
      // 내리기: 없거나 더 클 때만. 올리기: 이미 있고 더 작을 때만(실측이 없으면 기본 3 을 쓰므로 새로 만들지 않는다).
      if (raise ? !has || it->get<int64_t>() >= open_sessions : has && it->get<int64_t>() <= open_sessions) return;
      all["observed_max_sessions"] = open_sessions;
      repo.updateFields(camera_id, {{"rtsp_cache", all}});
    }
  } catch (const std::exception& ex) {
    nvr::log::json({{"level", "warn"}, {"cam", camera_id}, {"msg", "observed_max_sessions 저장 실패"}, {"detail", ex.what()}});
  }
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

std::vector<std::pair<std::string, std::string>> CameraSessionManager::recordingCameras() {
  auto targets = loadTargets(nullptr);
  std::lock_guard lk(mu_);
  std::vector<std::pair<std::string, std::string>> out;
  for (const auto& [id, t] : targets)
    if (recordsLocked(id, t)) out.emplace_back(id, recording_allowed_ ? recording_reason_ : t.dual ? "dual" : "handover");
  return out;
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
      if (recordsLocked(id, t)) channelLocked(id, 0);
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
  std::list<IdentityCheck> checks;
  {
    std::lock_guard lk(mu_);
    checks.swap(identity_checks_);
  }
  checks.clear();  // 대조 스레드를 기다린다(길어야 조회 한 번) — 남긴 io 작업은 gen · state 가 달라 버린다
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

void CameraSessionManager::preemptLive(const std::string& camera_id, const std::vector<int>& streams) {
  for (int s : streams) {
    nvr::log::json({{"level", "warn"}, {"cam", camera_id}, {"event", "camera.live_preempted"}, {"stream", s}});
    if (live_preempt_) live_preempt_(camera_id, s);  // 잠금 밖 — 받는 쪽이 releaseLive 를 부른다
  }
  std::vector<Closing> to_close;
  {
    std::lock_guard lk(mu_);
    for (int s : streams) {
      auto it = channels_.find({camera_id, s});
      if (it == channels_.end() || it->second->refs > 0) continue;  // 아직 시청자가 있다 — 두고 녹화는 다시 시도한다
      it->second->lingering = false;
      ++it->second->linger_gen;
      applyLocked(it->second, to_close);
    }
  }
  finishClosing(std::move(to_close));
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
  }
  if (!known && !any) return nullptr;
  return {{"camera_id", camera_id}, {"channels", std::move(chans)}};
}

std::string CameraSessionManager::cameraState(const std::string& camera_id) const {
  std::lock_guard lk(mu_);
  const Channel* failed = nullptr;
  for (const auto& [key, chp] : channels_) {
    if (key.first != camera_id || chp->state == State::Idle) continue;
    if (chp->state == State::Streaming) return "online";
    if (!failed || key.second == 0) failed = chp.get();  // 녹화 채널(stream 0)의 실패를 앞세운다
  }
  if (!failed) return "idle";
  if (failed->last_failure == "auth") return "auth_failed";
  if (failed->last_failure == "unsupported" || failed->last_failure == "basic_only") return "unsupported";
  return "offline";
}

void CameraSessionManager::audit(auth::AuditEvent e) {
  auth::AuditLog* a;
  {
    std::lock_guard lk(mu_);
    a = audit_;
  }
  if (!a) return;
  try {
    a->write(e);
  } catch (const std::exception& ex) {
    nvr::log::json({{"level", "warn"}, {"cam", e.target}, {"msg", "감사 기록 실패"}, {"action", e.action}, {"detail", ex.what()}});
  }
}

// DB 를 먼저 쓴다 — 그사이 reconcile 이 읽어도 "빈 값 → 지문" 은 다시 열지 않는다(configureLocked).
void CameraSessionManager::learnFingerprint(const std::string& camera_id, const std::string& fingerprint) {
  try {
    storeLearnedFingerprint(db_, camera_id, fingerprint);
  } catch (const std::exception& ex) {
    nvr::log::json({{"level", "warn"}, {"cam", camera_id}, {"msg", "tls_fingerprint 저장 실패"}, {"detail", ex.what()}});
  }
  {
    std::lock_guard lk(mu_);
    for (auto& [key, ch] : channels_)
      if (key.first == camera_id && ch->tls.trust == "tofu" && ch->tls.fingerprint.empty()) ch->tls.fingerprint = fingerprint;
  }
}

void CameraSessionManager::identityMismatch(const std::string& camera_id, const std::string& channel,
                                            const std::string& peer_fingerprint) {
  auth::AuditLog* a;
  {
    std::lock_guard lk(mu_);
    a = audit_;
  }
  try {
    if (recordIdentityMismatch(db_, a, camera_id, channel, peer_fingerprint))
      event(camera_id, "camera.identity_mismatch", 3, {{"ch", channel}});
  } catch (const std::exception& ex) {
    nvr::log::json({{"level", "warn"}, {"cam", camera_id}, {"msg", "identity_mismatch 기록 실패"}, {"detail", ex.what()}});
  }
}

void CameraSessionManager::weakAuth(const std::string& camera_id, const std::string& channel, const std::string& algorithm) {
  {
    std::lock_guard lk(mu_);
    if (!weak_auth_audited_.insert(camera_id).second) return;
  }
  nvr::log::json({{"level", "warn"}, {"event", "camera.weak_auth"}, {"cam", camera_id}, {"ch", channel},
                  {"msg", "RTSP Digest " + algorithm + " 로 붙었다 — 인증 구성에서는 거부된다(SHA-256 필요)"}});
  auth::AuditEvent e;
  e.action = "camera.weak_auth";
  e.category = "security";
  e.target = camera_id;
  e.reason = "digest_" + algorithm;
  e.detail = {{"channel", channel}, {"scheme", "digest"}, {"algorithm", algorithm}};
  audit(std::move(e));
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
