#pragma once
// RTCP(RFC 3550): SR 읽기 · RR 만들기 · 수신 통계(손실 · 지터) · RTP 타임스탬프 → UTC 변환.
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace nvr::server::rtsp {

struct SenderReport {
  uint32_t ssrc = 0;
  uint64_t ntp = 0;  // 상위 32비트 초(1900년 기준) · 하위 32비트 소수
  uint32_t rtp_ts = 0;
};

// 복합 RTCP 패킷에서 SR 을 찾는다.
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

// RTP 타임스탬프 → UTC μs. SR 이 오면 NTP↔RTP 대응으로, 그 전에는 첫 프레임 수신 시각 + RTP 차이로 잰다.
// 앞 프레임보다 뒤로 가거나 2초 넘게 뛰면 discontinuity 를 세운다.
// SR 이 기준을 2초 미만으로 고치면(수신 기준 → SR 전환, SR 사이 드리프트) 한 번에 옮기지 않고 프레임 사이 미디어 시간의
// 10% 씩 따라가게 한다 — 수십 ms 보정으로 시각이 뒤로 가 불연속이 생기는 것을 막는다.
class RtpClock {
 public:
  explicit RtpClock(uint32_t clock_rate) : clock_rate_(clock_rate) {}
  void onSenderReport(uint64_t ntp, uint32_t rtp_ts);
  struct Mapped {
    int64_t ts_us = 0;
    bool discontinuity = false;
  };
  Mapped map(uint32_t rtp_ts, int64_t arrival_us);
  bool synced() const { return has_sr_; }

  static constexpr int64_t kJumpUs = 2'000'000;

 private:
  int64_t extend(uint32_t ts);
  int64_t toUs(int64_t ticks) const { return ticks * 1'000'000 / clock_rate_; }
  int64_t raw(int64_t ext) const { return has_sr_ ? sr_us_ + toUs(ext - sr_ext_) : base_us_ + toUs(ext - base_ext_); }

  uint32_t clock_rate_;
  bool has_ext_ = false;
  int64_t last_ext_ = 0;
  bool has_base_ = false;
  int64_t base_us_ = 0, base_ext_ = 0;  // 수신 시각 기준
  bool has_sr_ = false;
  int64_t sr_us_ = 0, sr_ext_ = 0;
  bool mapping_changed_ = false;  // 마지막 프레임 뒤에 SR 로 기준이 바뀌었는지
  bool has_last_ = false;
  int64_t last_us_ = 0, last_frame_ext_ = 0;
  int64_t correction_us_ = 0;  // 남은 슬루 보정(raw 에 더한다)
};

}  // namespace nvr::server::rtsp
