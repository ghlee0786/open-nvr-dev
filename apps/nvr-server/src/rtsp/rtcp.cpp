#include "rtsp/rtcp.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace nvr::server::rtsp {

namespace {

uint32_t be32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 | p[3];
}

void put32(std::vector<uint8_t>& out, uint32_t v) {
  for (int s = 24; s >= 0; s -= 8) out.push_back(static_cast<uint8_t>(v >> s));
}

// 1900-01-01 과 1970-01-01 사이의 초
constexpr int64_t kNtpUnixOffset = 2208988800LL;

}  // namespace

std::optional<SenderReport> findSenderReport(std::span<const uint8_t> b) {
  size_t off = 0;
  while (off + 4 <= b.size()) {
    if ((b[off] >> 6) != 2) return std::nullopt;
    const size_t len = (static_cast<size_t>(b[off + 2]) << 8 | b[off + 3]) * 4 + 4;
    if (b[off + 1] == 200 && len >= 28 && off + 28 <= b.size()) {
      SenderReport sr;
      sr.ssrc = be32(&b[off + 4]);
      sr.ntp = static_cast<uint64_t>(be32(&b[off + 8])) << 32 | be32(&b[off + 12]);
      sr.rtp_ts = be32(&b[off + 16]);
      return sr;
    }
    off += len;
  }
  return std::nullopt;
}

int64_t ntpToUnixUs(uint64_t ntp) {
  auto sec = static_cast<int64_t>(ntp >> 32);
  // NTP 초는 2036-02-07 에 감긴다. 최상위 비트가 0 이면 다음 시대(era 1)로 본다(RFC 4330 3).
  if (sec < 0x80000000LL) sec += 0x100000000LL;
  sec -= kNtpUnixOffset;
  const auto frac_us = static_cast<int64_t>(((ntp & 0xFFFFFFFFull) * 1'000'000ull) >> 32);
  return sec * 1'000'000 + frac_us;
}

// ---------------------------------------------------------------- ReceptionStats

void ReceptionStats::onRtp(uint16_t seq, uint32_t rtp_ts, int64_t arrival_us) {
  if (!started_) {
    started_ = true;
    base_seq_ = max_seq_ = seq;
    origin_us_ = arrival_us;
  }
  const auto udelta = static_cast<uint16_t>(seq - max_seq_);
  if (udelta < kMaxDropout) {  // 순서대로이거나 조금 비었다
    if (seq < max_seq_) cycles_ += 65536;
    max_seq_ = seq;
    has_bad_seq_ = false;
  } else if (udelta <= 65536 - kMaxMisorder) {
    // 크게 뛰었다. 같은 흐름이 두 번 이어지면 송신 쪽이 시퀀스를 새로 시작한 것으로 보고 다시 센다(RFC 3550 A.1).
    if (!has_bad_seq_ || seq != bad_seq_) {
      has_bad_seq_ = true;
      bad_seq_ = static_cast<uint16_t>(seq + 1);
      return;
    }
    has_bad_seq_ = false;
    base_seq_ = max_seq_ = seq;
    cycles_ = 0;
    received_ = expected_prior_ = received_prior_ = 0;
  }
  ++received_;

  // 도착 시각을 RTP 단위로(시작 기준 상대값이라 곱셈이 넘치지 않는다). 차이는 32비트 감김을 따른다.
  const auto arrival = static_cast<uint32_t>((arrival_us - origin_us_) * clock_rate_ / 1'000'000);
  const uint32_t transit = arrival - rtp_ts;
  if (received_ > 1) {
    int32_t d = static_cast<int32_t>(transit - last_transit_);
    d = std::abs(d);
    jitter_ += static_cast<uint32_t>(d) - ((jitter_ + 8) >> 4);
  }
  last_transit_ = transit;
}

void ReceptionStats::onSenderReport(uint64_t ntp, int64_t arrival_us) {
  lsr_ = static_cast<uint32_t>(ntp >> 16);
  lsr_arrival_us_ = arrival_us;
}

uint64_t ReceptionStats::lost() const {
  if (!started_) return 0;
  const uint64_t expected = static_cast<uint64_t>(cycles_) + max_seq_ - base_seq_ + 1;
  return expected > received_ ? expected - received_ : 0;
}

std::vector<uint8_t> ReceptionStats::buildReceiverReport(uint32_t own_ssrc, uint32_t source_ssrc, int64_t now_us) {
  std::vector<uint8_t> out;
  out.reserve(56);
  // RR: V=2 · RC=1 · PT=201 · length=7(32바이트)
  out.insert(out.end(), {0x81, 201, 0, 7});
  put32(out, own_ssrc);
  put32(out, source_ssrc);
  const uint64_t expected = started_ ? static_cast<uint64_t>(cycles_) + max_seq_ - base_seq_ + 1 : 0;
  const uint64_t exp_interval = expected - expected_prior_;
  const uint64_t rcv_interval = received_ - received_prior_;
  expected_prior_ = expected;
  received_prior_ = received_;
  uint8_t fraction = 0;
  if (exp_interval > 0 && exp_interval > rcv_interval)
    fraction = static_cast<uint8_t>(((exp_interval - rcv_interval) << 8) / exp_interval);
  const auto cum = static_cast<uint32_t>(std::min<uint64_t>(lost(), 0x7FFFFF));
  put32(out, static_cast<uint32_t>(fraction) << 24 | cum);
  put32(out, cycles_ + max_seq_);
  put32(out, jitter_ >> 4);
  put32(out, lsr_);
  const uint32_t dlsr = lsr_ ? static_cast<uint32_t>((now_us - lsr_arrival_us_) * 65536 / 1'000'000) : 0;
  put32(out, dlsr);

  // SDES CNAME — 복합 RTCP 는 SDES 를 담아야 한다(RFC 3550 6.1)
  static constexpr char kCname[] = "nvr-server";
  const size_t name_len = sizeof kCname - 1;
  size_t chunk = 4 + 2 + name_len + 1;  // SSRC · CNAME 항목 · END
  chunk = (chunk + 3) / 4 * 4;
  const auto words = static_cast<uint8_t>(chunk / 4);
  out.insert(out.end(), {0x81, 202, 0, words});
  put32(out, own_ssrc);
  out.push_back(1);
  out.push_back(static_cast<uint8_t>(name_len));
  out.insert(out.end(), kCname, kCname + name_len);
  out.resize(out.size() + (chunk - 4 - 2 - name_len), 0);  // END 와 4바이트 맞춤
  return out;
}

// ---------------------------------------------------------------- RtpClock

int64_t RtpClock::extend(uint32_t ts) {
  if (!has_ext_) {
    has_ext_ = true;
    last_ext_ = ts;
    return last_ext_;
  }
  last_ext_ += static_cast<int32_t>(ts - static_cast<uint32_t>(last_ext_));
  return last_ext_;
}

void RtpClock::onSenderReport(uint64_t ntp, uint32_t rtp_ts) {
  sr_us_ = ntpToUnixUs(ntp);
  sr_ext_ = extend(rtp_ts);
  has_sr_ = true;
  mapping_changed_ = true;
  // 마지막 프레임 자리에서 새 기준과의 차이. 작으면 슬루로 메우고, 크면 바로 옮긴다(다음 map 이 불연속으로 본다).
  const int64_t delta = has_last_ ? last_us_ - raw(last_frame_ext_) : 0;
  correction_us_ = std::abs(delta) < kJumpUs ? delta : 0;
}

RtpClock::Mapped RtpClock::map(uint32_t rtp_ts, int64_t arrival_us) {
  const int64_t ext = extend(rtp_ts);
  if (!has_base_) {
    has_base_ = true;
    base_us_ = arrival_us;
    base_ext_ = ext;
  }
  if (correction_us_ != 0 && has_last_) {
    const int64_t slew = std::max<int64_t>(toUs(ext - last_frame_ext_) / 10, 0);
    correction_us_ = correction_us_ > 0 ? std::max<int64_t>(correction_us_ - slew, 0)
                                        : std::min<int64_t>(correction_us_ + slew, 0);
  }
  Mapped m;
  m.ts_us = raw(ext) + correction_us_;
  const int64_t step = m.ts_us - last_us_;
  if (has_last_ && (step < 0 || step > kJumpUs)) {
    m.discontinuity = true;
    if (!mapping_changed_ && std::abs(step) > kJumpUs) {
      // 기준은 그대로인데 RTP 타임스탬프 자체가 2초 넘게 뛰었다(카메라 재시작 등). 앞의 SR 대응은 더는 맞지 않으므로
      // 다음 SR 까지 수신 시각으로 다시 잡는다. 작은 역행(B 프레임 등)은 표시만 하고 기준은 둔다.
      has_sr_ = false;
      base_us_ = arrival_us;
      base_ext_ = ext;
      correction_us_ = 0;
      m.ts_us = arrival_us;
    }
  }
  mapping_changed_ = false;
  has_last_ = true;
  last_us_ = m.ts_us;
  last_frame_ext_ = ext;
  return m;
}

}  // namespace nvr::server::rtsp
