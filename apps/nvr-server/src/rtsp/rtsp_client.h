#pragma once
// 자체 RTSP 클라이언트(PRD R3.2 · R3.3 · R3.4, 계약 6). 연결 한 번(시도 한 번)을 맡는다 — 재연결과 백오프는 ingest 가 한다.
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

#include <asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include "nvrcore/types.h"

namespace nvr::server::rtsp {

enum class Stage { Resolve, TcpConnect, Options, Describe, Auth, Setup, Play, FirstRtp, FirstKeyframe, Streaming, Failed };
// "RESOLVE" … "FAILED"(PRD R3.3 의 플래그 이름)
const char* stageName(Stage s);

struct StageEvent {
  Stage stage = Stage::Resolve;
  int64_t t_us = 0;  // 시도 시작부터
  bool ok = false;
  bool skipped = false;
  std::string detail;
  std::string failure_class;  // network | auth | not_found | unsupported | timeout | server_error
};

struct RtspOptions {
  std::string url, username, password;
  bool tcp = true;          // false 면 RTP over UDP
  bool fast_start = false;  // 캐시 SDP 로 DESCRIBE 를 건너뛴다
  nlohmann::json cache;     // 앞 연결의 cache() — cameras.rtsp_cache
  int rtp_timeout_ms = 5000;
  int connect_timeout_ms = 5000;
  // SHA-256 소문자 hex(kcrypto). 비면 Digest 는 MD5 만 쓴다.
  std::function<std::string(std::string_view)> sha256_hex;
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
  // 비디오 AU(Annex-B). key 면 파라미터셋을 포함하고 ts_us 는 UTC 다.
  std::function<void(nvr::Frame&&)> on_frame;
  // 시도가 실패했거나 스트림이 끊겼을 때 한 번(FAILED 단계 뒤). stop 으로 끝낼 때는 부르지 않는다.
  std::function<void(const std::string& failure_class, const std::string& detail)> on_closed;

  void start();
  // 어느 스레드에서 불러도 된다. 부른 뒤로는 콜백이 오지 않는다.
  void stop();
  // 성공(STREAMING) 뒤 cameras.rtsp_cache 에 넣을 JSON. 아직 성공하지 않았으면 받은 opts.cache 그대로.
  // {auth:{scheme,realm,nonce,opaque,algorithm}|null, sdp, controls:{base,aggregate,video}, session_timeout, transport,
  //  setup_pipelining}
  nlohmann::json cache() const;

  struct Stats {
    double bitrate_kbps = 0, fps = 0;  // 최근 1초 남짓 구간
    uint64_t lost = 0;                 // 누적 RTP 손실 패킷
    double jitter_ms = 0;              // RFC 3550 도착 간격 지터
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
