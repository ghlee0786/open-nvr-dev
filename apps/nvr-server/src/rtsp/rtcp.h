#pragma once
// RTCP(RFC 3550): SR 읽기 · RR 만들기 · 수신 통계(손실 · 지터) · RTP 타임스탬프 → 녹화 시각(서버 기준, PRD R2.4).
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace nvr::server::rtsp {

struct SenderReport {
  uint32_t ssrc = 0;
  uint64_t ntp = 0;  // 상위 32비트 초(1900년 기준) · 하위 32비트 소수
  uint32_t rtp_ts = 0;
};

// 복합 RTCP 패킷에서 SR 을 찾는다. NTP 값이 0 인 SR(시계가 없는 카메라)은 없는 것으로 본다.
std::optional<SenderReport> findSenderReport(std::span<const uint8_t> compound);
int64_t ntpToUnixUs(uint64_t ntp);

// RR 보고 블록에 들어갈 수신 통계(RFC 3550 부록 A.3 · A.8)
class ReceptionStats {
 public:
  explicit ReceptionStats(uint32_t clock_rate) : clock_rate_(clock_rate) {}
  void onRtp(uint16_t seq, uint32_t rtp_ts, int64_t arrival_us);
  void onSenderReport(uint64_t ntp, int64_t arrival_us);
  // RR + SDES(CNAME). 부를 때마다 fraction lost 구간을 새로 시작한다.
  std::vector<uint8_t> buildReceiverReport(uint32_t own_ssrc, uint32_t source_ssrc, int64_t now_us);
  double jitterMs() const { return clock_rate_ ? jitter_ / 16.0 / clock_rate_ * 1000.0 : 0; }
  uint64_t lost() const;
  bool started() const { return started_; }

 private:
  static constexpr uint16_t kMaxDropout = 3000, kMaxMisorder = 100;  // RFC 3550 A.1

  uint32_t clock_rate_;
  bool started_ = false;
  bool has_bad_seq_ = false;
  uint16_t bad_seq_ = 0;
  uint16_t max_seq_ = 0;
  uint32_t cycles_ = 0, base_seq_ = 0;
  uint64_t received_ = 0, expected_prior_ = 0, received_prior_ = 0;
  int64_t origin_us_ = 0;
  uint32_t last_transit_ = 0;
  uint32_t jitter_ = 0;  // RFC 3550 처럼 16배로 들고 있다
  uint32_t lsr_ = 0;
  int64_t lsr_arrival_us_ = 0;
};

// RTP 타임스탬프 → 녹화 시각(PRD R2.4). 기준은 서버 시계다 — 카메라 시계(SR)는 녹화 시각에 쓰지 않는다.
//   ts_us = anchor_wall_us + (rtp_ext − anchor_rtp_ext) × 1,000,000 / clock_rate + slew_us
// - 앵커: 세션의 첫 AU 를 받은 순간의 nowUs() 와 그 RTP 타임스탬프. 새 세션 · 아래 불연속 때 다시 잡고 DISCONTINUITY.
// - 드리프트: d = 수신 시각 − (앵커 + RTP 경과). 10초 창의 최솟값이 앵커 직후 10초의 하한에서 ±20 ms 넘게 벗어나면
//   slew 를 미디어 시간 1초당 최대 1 ms 씩 그쪽으로 옮긴다(카메라 수정 발진기 100 ppm 을 따라간다).
// - 불연속: RTP 역행 · RTP 경과가 수신 경과(단조 시계)보다 2초 넘게 앞섬 · 10초 내내 2초 넘게 늦게 받음.
//   수신 경과를 단조 시계로 재므로 서버 시계를 고쳐도(역행 등) 세션 안에서는 불연속이 아니다 — slew 로 천천히 따라간다.
// - 단조: 새 앵커의 시각이 마지막 ts 이하이면(서버 시계 역행 · 앞 세션) 마지막 + 프레임 간격으로 이어 가고
//   clock_unsynced 를 세운 채 slew 로 서버 시각을 따라잡는다.
class RtpClock {
 public:
  // last_ts_us: 같은 채널의 앞 세션이 낸 마지막 ts(없으면 0) — 새 세션의 첫 앵커도 그보다 뒤에 둔다.
  explicit RtpClock(uint32_t clock_rate, int64_t last_ts_us = 0);
  struct Mapped {
    int64_t ts_us = 0;
    bool discontinuity = false;
    bool clock_unsynced = false;  // 앵커를 앞 시각 뒤로 밀어 이어 붙였고 아직 서버 시각에 닿지 않았다
  };
  // now_us: 받은 순간의 서버 UTC(nowUs), mono_us: 같은 순간의 단조 시계(monotonicUs)
  Mapped map(uint32_t rtp_ts, int64_t now_us, int64_t mono_us);

  // SR 을 받는다. NTP 가 0 이거나 now_us 와 24시간 넘게 다르면 버리고 false(진단에도 쓰지 않는다).
  bool onSenderReport(uint64_t ntp, uint32_t rtp_ts, int64_t now_us);
  // 마지막 SR 로 환산한 이 트랙 RTP 타임스탬프의 카메라 시각. SR 이 없으면 nullopt.
  std::optional<int64_t> cameraUs(uint32_t rtp_ts) const;
  // 카메라 시각에 해당하는 이 시계의 ts — 같은 카메라의 다른 트랙(오디오)을 이 앵커에 맞출 때. SR · 앵커가 없으면 nullopt.
  std::optional<int64_t> tsAtCameraUs(int64_t camera_us) const;
  // camera.clock_skew_ms = SR 로 환산한 카메라 시각 − ts(최근 1분 SR 표본의 중앙값). 표본이 없으면 nullopt.
  std::optional<int64_t> skewMs() const;

  static constexpr int64_t kJumpUs = 2'000'000;
  static constexpr int64_t kWindowUs = 10'000'000;
  static constexpr int64_t kDeadbandUs = 20'000;
  static constexpr int64_t kSrMaxErrorUs = 24LL * 3600 * 1'000'000;
  static constexpr int64_t kSkewWindowUs = 60'000'000;

 private:
  int64_t extend(uint32_t ts);
  int64_t nearExt(uint32_t ts) const { return last_ext_ + static_cast<int32_t>(ts - static_cast<uint32_t>(last_ext_)); }
  int64_t toUs(int64_t ticks) const { return ticks * 1'000'000 / clock_rate_; }
  int64_t tsOf(int64_t ext) const { return anchor_wall_ + toUs(ext - anchor_ext_) + slew_; }
  void anchor(int64_t ext, int64_t now_us, int64_t mono_us);

  uint32_t clock_rate_;
  bool has_ext_ = false;
  int64_t last_ext_ = 0;
  bool anchored_ = false;
  int64_t anchor_wall_ = 0, anchor_ext_ = 0, anchor_mono_ = 0;
  int64_t slew_ = 0;
  bool unsynced_ = false;
  std::deque<std::pair<int64_t, int64_t>> window_;  // (mono_us, d) — d 가 커지는 순서로 둔 10초 창 최솟값 큐
  std::optional<int64_t> floor_;                    // 앵커 직후 10초의 d 하한
  bool has_last_ = false;
  int64_t last_ts_ = 0, last_frame_ext_ = 0, last_mono_ = 0, last_dt_ = 1000;
  bool has_sr_ = false;
  int64_t sr_us_ = 0, sr_ext_ = 0;
  std::deque<std::pair<int64_t, int64_t>> skew_;  // (받은 now_us, 카메라 시각 − ts)
};

}  // namespace nvr::server::rtsp
