#include "video/live_pipeline.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "common/clock.h"
#include "video/jitter_buffer.h"

namespace nvr::client::video {

namespace {
// 하드웨어 디코딩이 이만큼 연달아 실패하면 소프트웨어로 내려간다.
constexpr int kHwErrorLimit = 3;
}  // namespace

struct LivePipeline::Impl {
  LivePipeline* q;
  Mode mode;
  FrameSlot slot;

  // ---- mu 가 지킨다(GUI · 수신 · 디코더 스레드가 함께 본다)
  mutable std::mutex mu;
  std::condition_variable cv;
  bool stop = false;
  JitterBuffer jb;
  LateFrameGate gate;
  LatencyWindow window;
  StreamInfo info;
  uint64_t info_gen = 0, reset_gen = 0;
  QString decoder_name;
  bool hw = false, i_only = false, first_emitted = false, force_skip = false;
  uint64_t decoded = 0, displayed = 0;
  uint64_t pushed = 0;  // 지금까지 넣은 프레임 수 — 꺼낸 프레임의 순번을 구한다
  int width = 0, height = 0;
  const VideoFrame* last_marked = nullptr;
  int64_t last_marked_decoded_us = 0;
  HwFault fault = HwFault::None;

  std::atomic<int> decode_delay_ms{0};

  // ---- 디코더 스레드만 쓴다
  VideoDecoder dec;
  OverloadGuard guard;
  uint64_t seen_info_gen = 0, seen_reset_gen = 0;
  bool need_key = true, sw_only = false;
  int hw_errors = 0;
  int64_t last_ts = -1;
  // 디코더를 (다시) 열고 첫 프레임까지 디코딩한 시각과 그때까지 들어와 있던 프레임 순번.
  // 첫 디코딩에는 hwaccel 초기화(디코딩 표면 할당)가 들어 있어 여는 시간에 함께 친다.
  int64_t ready_us = 0;
  uint64_t ready_seq = 0;
  bool opening = false;
  double interval_us = 33'333;
  std::deque<std::pair<int64_t, FrameTiming>> inflight;  // 디코더에 넣었지만 아직 나오지 않은 프레임의 (ts, 시각)

  std::thread th;

  Impl(LivePipeline* owner, Mode m)
      : q(owner), mode(m), jb(m == Mode::Live ? JitterBuffer::Mode::Live : JitterBuffer::Mode::Playback) {
    th = std::thread([this] { run(); });
  }

  ~Impl() {
    {
      std::lock_guard lk(mu);
      stop = true;
    }
    cv.notify_all();
    th.join();
  }

  void run() {
    std::unique_lock lk(mu);
    while (!stop) {
      const int64_t now = monoUs();
      auto item = jb.pop(now);
      if (!item) {
        const int64_t due = jb.nextDueUs();
        if (due < 0) cv.wait(lk);
        else cv.wait_for(lk, std::chrono::microseconds(due - now));
        continue;
      }
      const size_t backlog = jb.dueBacklog(now);
      const uint64_t seq = pushed - jb.size();  // FIFO 라 남은 것은 마지막으로 넣은 size() 개
      const StreamInfo si = info;
      const uint64_t ig = info_gen, rg = reset_gen;
      const HwFault hf = fault;
      lk.unlock();
      process(std::move(*item), seq, backlog, si, ig, rg, hf);
      lk.lock();
    }
  }

  void process(JitterBuffer::Item item, uint64_t seq, size_t backlog, const StreamInfo& si, uint64_t ig, uint64_t rg,
               HwFault hf) {
    EncodedFrame& f = item.frame;
    if (rg != seen_reset_gen) {
      seen_reset_gen = rg;
      dec.close();
      guard.reset();
      need_key = true;
      hw_errors = 0;
      last_ts = -1;
      inflight.clear();
    }
    if (ig != seen_info_gen) {
      seen_info_gen = ig;
      dec.close();
      need_key = true;
    }
    if (f.codec == nvr::Codec::Unknown) f.codec = si.codec;
    if (last_ts >= 0 && f.ts_us > last_ts && f.ts_us - last_ts < 1'000'000)
      interval_us += 0.125 * (static_cast<double>(f.ts_us - last_ts) - interval_us);
    last_ts = f.ts_us;

    // 키 프레임을 기다리는 중이거나 I-ONLY 면 P 프레임은 디코딩하지 않는다(참조가 없거나 시간이 없다).
    if (!f.key && (need_key || guard.iOnly())) return;
    if (!f.data || f.data->empty()) return;
    if (!dec.isOpen()) {
      QString err;
      dec.setHwFault(hf);
      if (!dec.open(f.codec, si.extradata, !sw_only, &err)) {
        emit q->decodeError(err);
        return;
      }
      opening = true;
      publishDecoder();
    }

    f.timing.decode_start_us = monoUs();
    if (const int ms = decode_delay_ms.load(); ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    std::vector<std::shared_ptr<VideoFrame>> out;
    QString err;
    const bool hw_before = dec.hardware();
    if (!dec.decode(f.data->data(), f.data->size(), f.ts_us, out, &err)) {
      need_key = true;
      if (hw_before && ++hw_errors >= kHwErrorLimit) {
        // 하드웨어가 디코딩 오류를 되풀이한다 — 소프트웨어로 다시 열고 다음 키 프레임부터 이어 간다.
        sw_only = true;
        dec.close();
        QString open_err;
        if (dec.open(f.codec, si.extradata, false, &open_err)) {
          opening = true;
          publishDecoder();
        } else {
          err = open_err;
        }
      }
      emit q->decodeError(err);
      return;
    }
    hw_errors = 0;
    need_key = false;
    f.timing.decoded_us = monoUs();
    if (std::exchange(opening, false)) markReady();
    if (dec.hardware() != hw_before) publishDecoder();  // get_format 이 소프트웨어를 골랐다
    inflight.emplace_back(f.ts_us, f.timing);

    for (auto& vf : out) {
      // 출력은 ts 로 입력과 짝짓는다(LOW_DELAY 라 보통 방금 넣은 프레임이다).
      while (inflight.size() > 1 && inflight.front().first != vf->ts_us) inflight.pop_front();
      vf->timing = inflight.front().second;
      inflight.pop_front();
      // 디코더를 여는 동안(D3D11 장치 생성 등) 기다린 프레임은 그 시간을 늦음으로 치지 않는다 — 첫 GOP 를 통째로 건너뛰지 않게.
      present(std::move(vf), f, seq <= ready_seq ? std::max(item.due_us, ready_us) : item.due_us, rg);
    }
    while (inflight.size() > 16) inflight.pop_front();

    if (guard.update(backlog, f.timing.decoded_us - f.timing.decode_start_us, static_cast<int64_t>(interval_us),
                     f.timing.decoded_us)) {
      const bool io = guard.iOnly();
      if (!io) need_key = true;  // 돌아온 뒤 P 프레임은 다음 키 프레임부터
      {
        std::lock_guard lk(mu);
        i_only = io;
      }
      emit q->overloadChanged(io);
    }
  }

  void markReady() {
    ready_us = monoUs();
    std::lock_guard lk(mu);
    ready_seq = pushed;
  }

  // 디코딩된 프레임을 표시할지 정하고 슬롯에 넣는다.
  void present(std::shared_ptr<VideoFrame> vf, const EncodedFrame& f, int64_t due_us, uint64_t rg) {
    bool ready = false, first = false;
    {
      std::lock_guard lk(mu);
      if (rg != reset_gen) return;  // 디코딩하는 사이 reset 됐다
      ++decoded;
      // catch_up 은 디코딩만 한다. 단 I-ONLY 타일은 catch_up 이 달린 키 프레임도 표시한다(R18.3-3).
      const bool show = !f.catch_up || (guard.iOnly() && f.key);
      if (show) {
        if (force_skip) {
          force_skip = false;
          gate.forceSkip();
        }
        if (gate.admit(f.key, due_us, monoUs())) {
          width = vf->width, height = vf->height;
          slot.put(std::move(vf));
          ready = true;
          first = !first_emitted;
          first_emitted = true;
        }
      }
    }
    if (first) emit q->firstFrame();
    if (ready) emit q->frameReady();
  }

  void publishDecoder() {
    const QString name = dec.name();
    const bool h = dec.hardware();
    {
      std::lock_guard lk(mu);
      if (name == decoder_name && h == hw) return;
      decoder_name = name;
      hw = h;
    }
    emit q->decoderChanged(name, h);
  }
};

LivePipeline::LivePipeline(Mode mode, QObject* parent) : QObject(parent), d_(std::make_unique<Impl>(this, mode)) {}

LivePipeline::~LivePipeline() = default;

LivePipeline::Mode LivePipeline::mode() const { return d_->mode; }

void LivePipeline::setStreamInfo(const StreamInfo& info) {
  std::lock_guard lk(d_->mu);
  if (info.codec != d_->info.codec || info.extradata != d_->info.extradata) ++d_->info_gen;
  d_->info = info;
}

void LivePipeline::pushFrame(const EncodedFrame& frame) {
  {
    std::lock_guard lk(d_->mu);
    d_->jb.push(frame, monoUs());
    ++d_->pushed;
  }
  d_->cv.notify_one();
}

void LivePipeline::reset() {
  bool was_i_only;
  {
    std::lock_guard lk(d_->mu);
    d_->jb.clear();
    d_->gate.reset();
    d_->window.clear();
    ++d_->reset_gen;
    d_->decoded = d_->displayed = 0;
    d_->width = d_->height = 0;
    d_->first_emitted = d_->force_skip = false;
    d_->last_marked = nullptr;
    was_i_only = std::exchange(d_->i_only, false);
    d_->slot.put(nullptr);
  }
  d_->cv.notify_one();
  if (was_i_only) emit overloadChanged(false);
}

FrameSlot* LivePipeline::slot() { return &d_->slot; }

bool LivePipeline::hardwareActive() const {
  std::lock_guard lk(d_->mu);
  return d_->hw;
}

QString LivePipeline::decoderName() const {
  std::lock_guard lk(d_->mu);
  return d_->decoder_name;
}

bool LivePipeline::iOnly() const {
  std::lock_guard lk(d_->mu);
  return d_->i_only;
}

LatencyStats LivePipeline::latency() const {
  std::lock_guard lk(d_->mu);
  LatencyStats s;
  d_->window.fill(s);
  s.jitter_target_ms = d_->jb.targetMs();
  s.decoded = d_->decoded;
  s.displayed = d_->displayed;
  s.skipped = d_->gate.skipped();
  s.decoder = d_->decoder_name;
  s.hardware = d_->hw;
  s.i_only = d_->i_only;
  s.width = d_->width;
  s.height = d_->height;
  return s;
}

void LivePipeline::markDisplayed(const VideoFrame& frame) {
  FrameTiming t = frame.timing;
  t.displayed_us = monoUs();
  std::lock_guard lk(d_->mu);
  // 주소만 보면 해제 뒤 같은 주소에 새 프레임이 올 수 있어 디코딩 시각도 함께 본다.
  if (d_->last_marked == &frame && d_->last_marked_decoded_us == frame.timing.decoded_us) return;
  d_->last_marked = &frame;
  d_->last_marked_decoded_us = frame.timing.decoded_us;
  ++d_->displayed;
  d_->window.add(t);
  // 표시 자체가 200 ms 넘게 밀렸으면(GUI 스레드 정체) 다음 키 프레임까지 표시를 건너뛴다.
  if (t.decoded_us > 0 && t.displayed_us - t.decoded_us > LateFrameGate::kMaxLateUs) d_->force_skip = true;
}

void LivePipeline::setDecodeDelayForTest(int ms) { d_->decode_delay_ms = ms; }

void LivePipeline::setHwFaultForTest(HwFault fault) {
  std::lock_guard lk(d_->mu);
  d_->fault = fault;
}

}  // namespace nvr::client::video
