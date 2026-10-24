#include "video/jitter_buffer.h"

#include <algorithm>
#include <cmath>

namespace nvr::client::video {

namespace {

// RFC 3550 의 지터 추정과 같은 1/16 — 몇 초 안에 따라가되 한두 번의 튐에는 크게 흔들리지 않는다.
constexpr double kAlpha = 1.0 / 16;
// 목표 = 2 × 표준편차(흔들림의 약 95% 를 덮는다)
constexpr double kSigmas = 2.0;
// 기준 전송 시간(가장 짧았던 수신−ts)을 찾는 창. 30 fps 에서 약 4초 — 시계 어긋남을 따라간다.
constexpr size_t kTransitWindow = 120;
// ts 간격이 이보다 크거나 거꾸로면 끊김으로 보고 통계를 새로 시작한다.
constexpr int64_t kGapUs = 1'000'000;

}  // namespace

void JitterBuffer::push(EncodedFrame frame, int64_t now_us) {
  if (frame.timing.recv_us == 0) frame.timing.recv_us = now_us;
  const int64_t recv = frame.timing.recv_us;
  int64_t due = recv;
  if (!frame.catch_up) {
    observe(frame);  // transit_ 에 이 프레임이 들어가므로 비지 않는다
    const int64_t base = *std::min_element(transit_.begin(), transit_.end());
    due = std::max(recv, frame.ts_us + base + int64_t{targetMs()} * 1000);
  }
  q_.push_back({std::move(frame), due});
}

void JitterBuffer::observe(const EncodedFrame& f) {
  const int64_t recv = f.timing.recv_us, ts = f.ts_us;
  const int64_t dts = ts - prev_ts_us_;
  if (!have_prev_ || dts <= 0 || dts > kGapUs) {
    // 첫 프레임 · 끊김 · ts 없음: 기준만 새로 잡는다(분산은 이어 간다).
    transit_.clear();
  } else {
    const double d = static_cast<double>((recv - prev_recv_us_) - dts);
    const double diff = d - mean_us_;
    const double incr = kAlpha * diff;
    mean_us_ += incr;
    var_us2_ = (1 - kAlpha) * (var_us2_ + diff * incr);
  }
  have_prev_ = true;
  prev_recv_us_ = recv;
  prev_ts_us_ = ts;
  transit_.push_back(recv - ts);
  if (transit_.size() > kTransitWindow) transit_.pop_front();
}

std::optional<JitterBuffer::Item> JitterBuffer::pop(int64_t now_us) {
  if (q_.empty() || q_.front().due_us > now_us) return std::nullopt;
  Item it = std::move(q_.front());
  q_.pop_front();
  return it;
}

int64_t JitterBuffer::nextDueUs() const { return q_.empty() ? -1 : q_.front().due_us; }

size_t JitterBuffer::dueBacklog(int64_t now_us) const {
  size_t n = 0;
  for (const auto& it : q_) {
    if (it.due_us > now_us) break;
    if (!it.frame.catch_up) ++n;
  }
  return n;
}

int JitterBuffer::targetMs() const {
  if (mode_ == Mode::Playback) return kPlaybackMs;
  const double ms = kSigmas * std::sqrt(std::max(0.0, var_us2_)) / 1000.0;
  return static_cast<int>(std::clamp(std::lround(ms), 0L, static_cast<long>(kLiveMaxMs)));
}

void JitterBuffer::clear() { *this = JitterBuffer(mode_); }

bool LateFrameGate::admit(bool key, int64_t due_us, int64_t now_us) {
  if (skipping_ && key) skipping_ = false;
  if (!skipping_ && now_us - due_us > kMaxLateUs) skipping_ = true;
  if (skipping_) ++skipped_;
  return !skipping_;
}

bool OverloadGuard::update(size_t backlog, int64_t decode_us, int64_t frame_interval_us, int64_t now_us) {
  const double d = static_cast<double>(decode_us);
  decode_ewma_us_ = decode_ewma_us_ < 0 ? d : decode_ewma_us_ + 0.25 * (d - decode_ewma_us_);
  if (!i_only_) {
    if (backlog < kEnterBacklog) {
      pile_since_us_ = -1;
      return false;
    }
    if (pile_since_us_ < 0) pile_since_us_ = now_us;
    if (now_us - pile_since_us_ < kEnterHoldUs) return false;
    i_only_ = true;
    pile_since_us_ = calm_since_us_ = -1;
    return true;
  }
  const bool calm = backlog == 0 && frame_interval_us > 0 && decode_ewma_us_ < 0.5 * static_cast<double>(frame_interval_us);
  if (!calm) {
    calm_since_us_ = -1;
    return false;
  }
  if (calm_since_us_ < 0) calm_since_us_ = now_us;
  if (now_us - calm_since_us_ < kLeaveHoldUs) return false;
  i_only_ = false;
  pile_since_us_ = calm_since_us_ = -1;
  return true;
}

}  // namespace nvr::client::video
