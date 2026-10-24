#pragma once
// 지터 버퍼 · 늦은 프레임 건너뛰기 · 디코더 과부하(I-ONLY) 판단(PRD R18.1 · R18.3, 계약 9).
// 시계를 인자로 받는 순수한 계산이다 — 스레드 · 타이머가 없어 시험에서 시각을 마음대로 준다.
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>

#include "common/media_types.h"

namespace nvr::client::video {

// 라이브: 도착 간격 흔들림(미디어 ts 간격과 도착 간격의 차 D)의 EWMA 분산으로 목표 지연을 0~80 ms 에서 적응한다.
// 재생: 서버가 페이싱하므로 300 ms 고정.
// 꺼낼 시각 = ts + (최근 창에서 가장 짧았던 수신−ts) + 목표 — 일찍 온 프레임은 기다리고 늦게 온 프레임은 바로 나간다.
class JitterBuffer {
 public:
  enum class Mode { Live, Playback };
  static constexpr int kLiveMaxMs = 80;
  static constexpr int kPlaybackMs = 300;

  struct Item {
    EncodedFrame frame;
    int64_t due_us = 0;  // 디코더에 넘길 시각(클라이언트 monoUs)
  };

  explicit JitterBuffer(Mode mode = Mode::Live) : mode_(mode) {}

  Mode mode() const { return mode_; }
  // frame.timing.recv_us 가 0 이면 now_us 를 도착 시각으로 쓴다.
  // catch_up 은 버퍼를 거치지 않는다 — 바로 꺼낼 수 있고 도착 통계에도 넣지 않는다(GOP 캐시가 한꺼번에 오므로).
  void push(EncodedFrame frame, int64_t now_us);
  // 머리의 꺼낼 시각이 지났으면 꺼낸다. 순서는 도착 순 그대로다.
  std::optional<Item> pop(int64_t now_us);
  // 머리의 꺼낼 시각(비었으면 -1)
  int64_t nextDueUs() const;
  // 꺼낼 시각이 이미 지났는데 남아 있는 catch_up 아닌 프레임 수 — 디코딩이 밀린 정도
  size_t dueBacklog(int64_t now_us) const;
  size_t size() const { return q_.size(); }
  int targetMs() const;
  // 대기 프레임과 도착 통계를 모두 버린다.
  void clear();

 private:
  void observe(const EncodedFrame& f);

  Mode mode_;
  std::deque<Item> q_;
  bool have_prev_ = false;
  int64_t prev_recv_us_ = 0, prev_ts_us_ = 0;
  double mean_us_ = 0, var_us2_ = 0;
  std::deque<int64_t> transit_;  // recv − ts, 최근 kTransitWindow 개
};

// 디코딩 직후 표시해도 되는지. 꺼낼 시각보다 200 ms 넘게 늦었으면 다음 키 프레임까지 디코딩만 하고 표시를 건너뛴다.
// (지터 버퍼의 의도된 대기는 빼고 잰다 — 재생 300 ms 버퍼가 늘 건너뛰기를 일으키지 않게.)
class LateFrameGate {
 public:
  static constexpr int64_t kMaxLateUs = 200'000;

  // false 면 표시하지 않는다(skipped 증가).
  bool admit(bool key, int64_t due_us, int64_t now_us);
  // 표시 쪽이 실제 표시가 200 ms 넘게 늦었다고 알릴 때 — 다음 키 프레임까지 건너뛴다.
  void forceSkip() { skipping_ = true; }
  bool skipping() const { return skipping_; }
  uint64_t skipped() const { return skipped_; }
  void reset() { skipping_ = false, skipped_ = 0; }

 private:
  bool skipping_ = false;
  uint64_t skipped_ = 0;
};

// 디코딩이 실시간을 못 따라가면(꺼낼 시각이 지난 프레임이 kEnterBacklog 개 이상인 상태가 0.5초 이어짐) I-ONLY 로 내려가고,
// 밀림이 없고 디코딩 시간이 프레임 간격의 절반 아래인 상태가 2초 이어지면 돌아온다(T8 — 숨기지 않는다).
class OverloadGuard {
 public:
  static constexpr size_t kEnterBacklog = 3;
  static constexpr int64_t kEnterHoldUs = 500'000;
  static constexpr int64_t kLeaveHoldUs = 2'000'000;

  // 디코딩 한 번마다 부른다. I-ONLY 상태가 바뀌었으면 true.
  bool update(size_t backlog, int64_t decode_us, int64_t frame_interval_us, int64_t now_us);
  bool iOnly() const { return i_only_; }
  void reset() { *this = OverloadGuard(); }

 private:
  bool i_only_ = false;
  int64_t pile_since_us_ = -1, calm_since_us_ = -1;
  double decode_ewma_us_ = -1;
};

}  // namespace nvr::client::video
