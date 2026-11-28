#include "live/live_hub.h"

#include <algorithm>
#include <chrono>

#include "nvrcore/time.h"

namespace nvr::server::live {

namespace {

using Clock = std::chrono::steady_clock;

constexpr auto kMaxLag = std::chrono::seconds(1);   // 이보다 밀리면 다음 IDR 까지 건너뛴다(PRD R3.4 4)
constexpr auto kHistory = std::chrono::seconds(2);  // 마지막 GOP 앞쪽으로 남기는 링 길이
constexpr size_t kHardMaxFrames = 3000;             // key 가 오지 않는 스트림에서도 링이 끝없이 크지 않게

int64_t arrivalUs(Clock::time_point t) {
  return std::chrono::duration_cast<std::chrono::microseconds>(t.time_since_epoch()).count();
}

}  // namespace

LiveHub::LiveHub(ILiveChannelControl& control, int gop_cache_max_ms)
    : control_(control), gop_cache_max_us_(int64_t{gop_cache_max_ms} * 1000) {}

LiveHub::~LiveHub() {
  std::map<uint64_t, std::unique_ptr<Sub>> subs;
  {
    std::lock_guard lk(mu_);
    for (auto& [id, s] : subs_) s->stop = true;
    cv_.notify_all();
    subs.swap(subs_);
  }
  for (auto& [id, s] : subs)
    if (s->thread.joinable()) s->thread.join();
}

LiveHub::Channel& LiveHub::channel(const std::pair<std::string, int>& key) { return channels_[key]; }

uint64_t LiveHub::subscribe(const std::string& camera_id, int stream, Consumer consumer) {
  return subscribeDelivery(camera_id, stream,
                           [c = std::move(consumer)](const Delivery& d) { return c(d.params, d.frame); });
}

std::vector<int> LiveHub::activeStreams(const std::string& camera_id) {
  std::lock_guard lk(mu_);
  std::vector<int> out;
  for (const auto& [key, ch] : channels_)
    if (key.first == camera_id && ch.subscribers > 0) out.push_back(key.second);
  return out;
}

std::shared_ptr<const nvr::Frame> LiveHub::latestKeyframe(const std::string& camera_id) {
  std::lock_guard lk(mu_);
  for (int stream : {0, 1}) {
    const auto it = channels_.find({camera_id, stream});
    if (it == channels_.end() || !it->second.gop_seq) continue;
    for (auto e = it->second.ring.rbegin(); e != it->second.ring.rend(); ++e)
      if (e->seq == it->second.gop_seq) return e->frame;
  }
  return nullptr;
}

uint64_t LiveHub::subscribeDelivery(const std::string& camera_id, int stream, DeliveryConsumer consumer) {
  auto key = std::make_pair(camera_id, stream);
  uint64_t id = 0;
  bool first = false;
  {
    std::lock_guard lk(mu_);
    Channel& ch = channel(key);
    auto s = std::make_unique<Sub>();
    s->id = id = next_id_++;
    s->key = key;
    s->consumer = std::move(consumer);
    // GOP 캐시가 있으면 그 key 부터, 없으면 다음 key 를 기다린다.
    s->cursor = ch.gop_seq ? ch.gop_seq : ch.next_seq;
    s->skipping = ch.gop_seq == 0;
    // 캐시의 마지막 프레임만 바로 보여 주고 그 앞은 따라잡기용(PRD R18 4)
    s->catch_up_until = ch.ring.empty() ? 0 : ch.ring.back().seq;
    if (ch.gop_seq) {
      const Entry& gop = ch.ring[static_cast<size_t>(ch.gop_seq - ch.ring.front().seq)];
      if (ch.ring.back().frame->ts_us - gop.frame->ts_us > gop_cache_max_us_) {
        s->catch_up_until = 0;
        s->key_only = true;
      }
    }
    s->subscribed_us = arrivalUs(Clock::now());
    first = ++ch.subscribers == 1;
    Sub* raw = s.get();
    subs_.emplace(id, std::move(s));
    raw->thread = std::thread([this, raw] { run(raw); });
  }
  // 제어 쪽이 다시 이 객체를 부를 수 있으므로 잠금 밖에서 부른다.
  if (first) control_.acquireLive(camera_id, stream);
  return id;
}

void LiveHub::unsubscribe(uint64_t id) {
  std::thread t;
  std::pair<std::string, int> key;
  bool last = false;
  {
    std::lock_guard lk(mu_);
    auto it = subs_.find(id);
    if (it == subs_.end() || it->second->stop) return;
    Sub& s = *it->second;
    s.stop = true;
    key = s.key;
    last = --channel(key).subscribers == 0;
    cv_.notify_all();
    if (s.thread.get_id() == std::this_thread::get_id()) {
      // Consumer 안에서 불렀다 — 그 스레드가 돌아가며 스스로 지운다.
      s.thread.detach();
      s.detached = true;
    } else {
      t = std::move(s.thread);
    }
  }
  if (t.joinable()) {
    t.join();
    std::lock_guard lk(mu_);
    subs_.erase(id);
  }
  if (last) control_.releaseLive(key.first, key.second);
}

void LiveHub::moveSubscribers(const std::string& camera_id, int from, int to) {
  bool first = false, last = false;
  {
    std::lock_guard lk(mu_);
    const auto fk = std::make_pair(camera_id, from), tk = std::make_pair(camera_id, to);
    Channel& dst = channel(tk);
    int moved = 0;
    for (auto& [id, s] : subs_) {
      if (s->key != fk || s->stop) continue;
      s->key = tk;
      s->cursor = dst.gop_seq ? dst.gop_seq : dst.next_seq;
      s->skipping = dst.gop_seq == 0;
      s->catch_up_until = dst.ring.empty() ? 0 : dst.ring.back().seq;
      s->key_only = false;
      s->params_version = 0;  // 새 stream 의 StreamParams 를 다시 준다
      ++moved;
    }
    if (moved == 0) return;
    Channel& src = channel(fk);
    src.subscribers -= moved;
    last = src.subscribers == 0;
    first = dst.subscribers == 0;
    dst.subscribers += moved;
    cv_.notify_all();
  }
  if (first) control_.acquireLive(camera_id, to);
  if (last) control_.releaseLive(camera_id, from);
}

void LiveHub::onStreamInfo(const std::string& camera_id, int stream, const nvr::StreamParams& params) {
  std::lock_guard lk(mu_);
  Channel& ch = channel({camera_id, stream});
  ch.params = std::make_shared<const nvr::StreamParams>(params);
  ++ch.params_version;
}

void LiveHub::onFrame(const std::string& camera_id, int stream, std::shared_ptr<const nvr::Frame> frame) {
  if (!frame) return;
  const auto now = arrivalUs(Clock::now());
  // 수집이 채운 마지막 RTP 수신 시각이 없으면 허브 도착 시각. 송신 tx_us 와 같은 단조 시계다(PRD R13.3.1).
  const int64_t rx = frame->rx_us ? frame->rx_us : nvr::monotonicUs();
  std::lock_guard lk(mu_);
  Channel& ch = channel({camera_id, stream});
  const uint64_t seq = ch.next_seq++;
  ch.ring.push_back(Entry{seq, std::move(frame), now, rx});
  if (ch.ring.back().frame->key) ch.gop_seq = seq;
  const int64_t history = std::chrono::duration_cast<std::chrono::microseconds>(kHistory).count();
  while (!ch.ring.empty() && ch.ring.front().seq < ch.gop_seq && now - ch.ring.front().arrived_us > history)
    ch.ring.pop_front();
  while (ch.ring.size() > kHardMaxFrames) ch.ring.pop_front();
  if (ch.gop_seq && ch.ring.front().seq > ch.gop_seq) ch.gop_seq = 0;
  cv_.notify_all();
}

void LiveHub::onChannelDown(const std::string& camera_id, int stream) {
  std::lock_guard lk(mu_);
  Channel& ch = channel({camera_id, stream});
  // 다시 연결되면 새 GOP 부터 보낸다. 구독자 커서는 다음 key 를 기다리게 된다.
  ch.ring.clear();
  ch.gop_seq = 0;
}

void LiveHub::run(Sub* s) {
  const int64_t max_lag = std::chrono::duration_cast<std::chrono::microseconds>(kMaxLag).count();
  std::unique_lock lk(mu_);
  while (!s->stop) {
    Channel& ch = channel(s->key);
    if (!ch.ring.empty() && s->cursor < ch.ring.front().seq) {
      // 링에서 이미 밀려났다 — 남은 것 가운데 다음 key 부터
      s->cursor = ch.ring.front().seq;
      s->skipping = true;
    }
    if (ch.ring.empty() || s->cursor > ch.ring.back().seq) {
      cv_.wait(lk);
      continue;
    }
    const Entry& e = ch.ring[static_cast<size_t>(s->cursor - ch.ring.front().seq)];
    // 밀린 정도는 도착(또는 구독) 시각부터 잰다 — 구독 직후의 GOP 캐시는 오래전에 왔어도 밀린 것이 아니다.
    const int64_t lag = arrivalUs(Clock::now()) - std::max(e.arrived_us, s->subscribed_us);
    if (lag > max_lag) s->skipping = true;
    if (s->skipping && (!e.frame->key || lag > max_lag)) {
      ++s->cursor;
      continue;
    }
    s->skipping = false;
    std::shared_ptr<const nvr::StreamParams> params;
    if (ch.params && s->params_version != ch.params_version) {
      params = ch.params;
      s->params_version = ch.params_version;
    }
    const Delivery d{params.get(), e.frame, e.rx_us, e.seq < s->catch_up_until};
    ++s->cursor;
    if (s->key_only) {
      s->key_only = false;
      s->skipping = true;
    }
    lk.unlock();
    const bool ok = s->consumer(d);
    lk.lock();
    if (!ok) s->skipping = true;
  }
  if (s->detached) subs_.erase(s->id);
}

}  // namespace nvr::server::live
