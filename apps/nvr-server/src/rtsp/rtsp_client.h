#pragma once
// 자체 RTSP 클라이언트(PRD R3.2 · R3.3 · R3.4, 계약 6). 연결 한 번(시도 한 번)을 맡는다 — 재연결과 백오프는 ingest 가 한다.
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include "nvrcore/types.h"
#include "rtsp/auth.h"
#include "rtsp/camera_tls.h"

namespace nvr::server::rtsp {

// Tls 는 rtsps:// 일 때만 나온다(TCP 연결 뒤 핸드셰이크 · 서버 지문 판정, V10).
enum class Stage { Resolve, TcpConnect, Tls, Options, Describe, Auth, Setup, Play, FirstRtp, FirstKeyframe, Streaming, Failed };
// "RESOLVE" … "FAILED"(PRD R3.3 의 플래그 이름, Tls 는 "TLS")
const char* stageName(Stage s);

// 서버 내부 지연을 재는 단조 시계(steady_clock, μs). rx_us 와 같은 시계로 송신 시각을 재야 한다(PRD R18).
int64_t monotonicUs();

struct StageEvent {
  Stage stage = Stage::Resolve;
  int64_t t_us = 0;  // 시도 시작부터
  bool ok = false;
  bool skipped = false;
  std::string detail;
  // network | auth | not_found | unsupported | timeout | server_error | stale_cache(fast_start 캐시가 스트림과 다르다)
  // | identity(RTSPS 서버 인증서가 신뢰 규칙에 맞지 않는다 — 지문 바뀜 · CA 검증 실패)
  // | basic_only(카메라가 Basic 만 제시하는데 allow_basic_auth 가 꺼져 있다 — 자격 증명을 보내지 않았다, R15)
  std::string failure_class;
};

struct RtspOptions {
  std::string url, username, password;  // url 은 rtsp:// 또는 rtsps://(RTSP over TLS, 기본 포트 322)
  bool tcp = true;          // false 면 RTP over UDP. rtsps:// 는 늘 interleaved(TCP)
  CameraTls tls;            // rtsps:// 의 서버 신뢰 규칙
  bool require_tls = false;  // 인증 구성: rtsp://(평문)는 연결하지 않고 실패(unsupported)한다
  AuthPolicy auth_policy;    // 받을 인증 방식(Basic 은 기본 끔 · 인증 구성은 Digest SHA-256 만)
  bool fast_start = false;  // 캐시 SDP 로 DESCRIBE 를 건너뛴다(라이브 채널만 — 정하는 것은 ingest, PRD R3.4-1)
  nlohmann::json cache;     // 앞 연결의 cache() — cameras.rtsp_cache
  // SDP 에 오디오 트랙(AAC · G.711)이 있으면 비디오 SETUP 의 Session 으로 SETUP(audio) + PLAY 를 연달아 보낸다(R3.4-2).
  // 카메라 audio_policy 로 켠다(R8.10). TCP interleaved 에서만 쓴다.
  bool want_audio = false;
  // 같은 채널의 앞 세션이 낸 마지막 비디오 ts — 새 세션의 ts 도 그보다 뒤에 둔다(R2.4 단조).
  int64_t last_ts_us = 0;
  int rtp_timeout_ms = 5000;
  int connect_timeout_ms = 5000;
  // SHA-256 소문자 hex(kcrypto). 비면 Digest 는 MD5 만 쓴다.
  std::function<std::string(std::string_view)> sha256_hex;
  // host 가 이름이면 풀린 주소마다 부른다 — 까닭을 돌려주면 연결하지 않고 실패한다(Stage::Resolve, "address_rejected").
  // 연결은 이 풀이 결과로만 하므로 검사한 주소와 붙는 주소가 같다(DNS 재바인딩 방지 — PRD R15 카메라 검색 범위).
  std::function<std::optional<std::string>(const std::string& ip)> check_address;
};

class RtspClient {
 public:
  RtspClient(asio::io_context& io, RtspOptions opts);
  ~RtspClient();  // stop
  RtspClient(const RtspClient&) = delete;
  RtspClient& operator=(const RtspClient&) = delete;

  // 콜백은 start 전에 정한다. 모두 io_context 스레드에서 부른다.
  std::function<void(const StageEvent&)> on_stage;
  std::function<void(const nvr::StreamParams&)> on_stream_info;
  // 비디오 AU(Annex-B). key 면 파라미터셋을 포함하고 ts_us 는 UTC 다. AU 가 완성되는 즉시(마커 비트, 또는
  // 마커가 없으면 다음 타임스탬프의 첫 패킷) 부른다. nvr::Frame 에 rx_us 필드가 있으면 채운다.
  std::function<void(nvr::Frame&&)> on_frame;
  // 저지연 경로(PRD R18, 계약 밖의 추가 — DECISIONS.md). 정해 두면 on_frame 대신 이것을 부른다.
  // frame 의 data 는 버퍼 풀에서 왔고 마지막 참조가 사라질 때 풀로 돌아간다(IFrameSink::onFrame 에 그대로 넘기면 복사가 없다).
  // rx_us 는 이 AU 의 마지막 RTP 패킷을 받은 시각(monotonicUs)이다.
  std::function<void(std::shared_ptr<const nvr::Frame> frame, int64_t rx_us)> on_shared_frame;
  // cache() 가 바뀔 때마다(STREAMING · GOP 측정 · 대역 내 SPS 변경) 새 값으로 부른다 — cameras.rtsp_cache 에 저장한다.
  std::function<void(const nlohmann::json& cache)> on_cache;
  // camera.clock_skew_ms(SR 로 잰 카메라 시계 − 녹화 시각)의 절댓값이 2초를 넘게 될 때마다 한 번(R2.4 진단).
  std::function<void(int64_t skew_ms)> on_clock_skew;
  // 인증이 통했을 때(DESCRIBE 성공) 쓴 방식 — scheme "basic" | "digest", algorithm "MD5" | "SHA-256"(basic 은 "").
  std::function<void(const std::string& scheme, const std::string& algorithm)> on_auth;
  // DESCRIBE 가 401 을 받을 때마다 카메라가 내놓은 인증 방식(WWW-Authenticate) 그대로 — 조사가 자격 증명 없이 방식만 볼 때(U-054 K6).
  std::function<void(const std::vector<Challenge>& offered)> on_challenge;
  // RTSPS 서버 인증서가 신뢰 규칙에 맞지 않을 때(failure_class identity 로 끝나기 직전) 받은 지문(소문자 hex).
  std::function<void(const std::string& peer_fingerprint)> on_identity_mismatch;
  // 시도가 실패했거나 스트림이 끊겼을 때 한 번(FAILED 단계 뒤). stop 으로 끝낼 때는 부르지 않는다.
  std::function<void(const std::string& failure_class, const std::string& detail)> on_closed;

  void start();
  // 어느 스레드에서 불러도 된다. 부른 뒤로는 콜백이 오지 않는다.
  void stop();
  // 성공(STREAMING) 뒤 cameras.rtsp_cache 에 넣을 JSON. 아직 성공하지 않았으면 받은 opts.cache 그대로.
  // {auth:{scheme,realm,nonce,opaque,algorithm}|null, sdp, controls:{base,aggregate,video,audio?}, session_timeout, transport,
  //  setup_pipelining, inband_ps, codec, gop_ms?}
  nlohmann::json cache() const;

  struct Stats {
    double bitrate_kbps = 0, fps = 0;  // 최근 1초 남짓 구간
    uint64_t lost = 0;                 // 누적 RTP 손실 패킷
    double jitter_ms = 0;              // RFC 3550 도착 간격 지터
    std::optional<int64_t> clock_skew_ms;  // camera.clock_skew_ms — SR 이 없으면 비었다
    // 이 시도의 TCP 연결을 카메라가 거부했다(failure_class 는 network 그대로). 수집이 세션 한도 실측(R20.2)에 쓴다.
    bool connection_refused = false;
  };
  Stats stats() const;

 private:
  class Session;
  struct Shared;
  asio::io_context& io_;
  RtspOptions opts_;
  std::shared_ptr<Shared> shared_;
  std::shared_ptr<Session> session_;
};

}  // namespace nvr::server::rtsp
