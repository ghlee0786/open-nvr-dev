#include "api/volume_space.h"

#include <condition_variable>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <system_error>
#include <thread>

#include "nvrcore/time.h"

namespace nvr::server::api {

namespace {

std::string keyOf(const std::filesystem::path& p) {
  const auto u = p.lexically_normal().generic_u8string();  // 한글 경로도(generic_string 은 코드 페이지로 바꾸다 던질 수 있다)
  return std::string(u.begin(), u.end());
}

}  // namespace

struct VolumeSpace::State {
  std::mutex mu;
  std::condition_variable cv;
  bool stop = false;
  bool wake = false;
  std::vector<std::filesystem::path> volumes;
  std::map<std::string, Entry> entries;
  std::set<std::string> measuring;  // 재는 중인 볼륨(그 재기가 끝날 때까지 다시 재지 않는다)
};

VolumeSpace::VolumeSpace(std::chrono::milliseconds interval, SpaceFn fn) : state_(std::make_shared<State>()) {
  // 스레드는 상태를 shared_ptr 로 쥔다 — 이 객체가 먼저 사라져도(떼어 둔 뒤) 안전하다
  auto measure = std::make_shared<const SpaceFn>(std::move(fn));
  std::thread([st = state_, interval, measure] {
    std::unique_lock lk(st->mu);
    while (!st->stop) {
      for (const auto& v : st->volumes) {
        const std::string key = keyOf(v);
        if (!st->measuring.insert(key).second) continue;  // 아직 재는 중(막혔을 수 있다)
        try {
          std::thread([st, v, key, measure] {
            const auto space = (*measure)(v);  // 막힐 수 있다 — 잠금 밖에서, 이 볼륨만
            const int64_t now = nvr::nowUs();
            std::lock_guard g(st->mu);
            st->measuring.erase(key);
            if (st->stop) return;
            bool wanted = false;
            for (const auto& w : st->volumes) wanted = wanted || keyOf(w) == key;
            if (wanted) st->entries[key] = Entry{space, now};
          }).detach();
        } catch (const std::system_error&) {
          st->measuring.erase(key);  // 스레드를 못 만들었다 — 다음 주기에 다시
        }
      }
      st->cv.wait_for(lk, interval, [&] { return st->stop || st->wake; });
      st->wake = false;
    }
  }).detach();
}

VolumeSpace::~VolumeSpace() {
  {
    std::lock_guard g(state_->mu);
    state_->stop = true;
  }
  state_->cv.notify_all();
}

void VolumeSpace::setVolumes(std::vector<std::filesystem::path> volumes) {
  {
    std::lock_guard g(state_->mu);
    std::map<std::string, Entry> kept;
    for (const auto& v : volumes)
      if (const auto it = state_->entries.find(keyOf(v)); it != state_->entries.end()) kept.emplace(it->first, it->second);
    state_->entries = std::move(kept);
    state_->volumes = std::move(volumes);
    state_->wake = true;
  }
  state_->cv.notify_all();
}

std::optional<VolumeSpace::Entry> VolumeSpace::get(const std::filesystem::path& volume) const {
  std::lock_guard g(state_->mu);
  const auto it = state_->entries.find(keyOf(volume));
  if (it == state_->entries.end()) return std::nullopt;
  return it->second;
}

std::optional<VolumeSpace::Entry> VolumeSpace::fresh(const std::filesystem::path& volume, int64_t max_age_us) const {
  auto e = get(volume);
  if (!e || nvr::nowUs() - e->measured_us > max_age_us) return std::nullopt;
  return e;
}

std::optional<VolumeSpace::Space> VolumeSpace::diskSpace(const std::filesystem::path& volume) {
  std::error_code ec;
  const auto sp = std::filesystem::space(volume, ec);
  if (ec || sp.capacity == 0) return std::nullopt;
  return Space{sp.capacity, sp.available};
}

}  // namespace nvr::server::api
