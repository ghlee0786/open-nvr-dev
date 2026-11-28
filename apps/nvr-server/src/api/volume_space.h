#pragma once
// 볼륨 남은 공간 캐시. fs::space 는 끊긴 네트워크 볼륨에서 오래 막힐 수 있다 — 재기는 이 객체의 작업 스레드만 하고, 주 루프(SSE
// storage) · 요청 스레드(GET /system/health)는 get 으로 캐시만 읽는다(막히지 않는다). 하트비트 · 임대를 맡은 주 루프가 볼륨
// 하나 때문에 늦어 거짓 장애 조치로 가지 않게(t17t bbdf MINOR 1 · 총괄).
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace nvr::server::api {

class VolumeSpace {
 public:
  struct Space {
    uint64_t total = 0, free = 0;
  };
  struct Entry {
    std::optional<Space> space;  // 못 쟀으면 없음
    int64_t measured_us = 0;     // 마지막으로 잰(또는 재다 실패한) 벽시계 시각
  };
  using SpaceFn = std::function<std::optional<Space>(const std::filesystem::path&)>;

  // interval 마다 setVolumes 의 경로를 볼륨마다 따로(떼어 둔 스레드) 잰다 — 끊긴 볼륨 하나가 막혀도 다른 볼륨은 계속 잰다.
  // 막힌 볼륨은 그 재기가 끝날 때까지 다시 재지 않는다(볼륨당 한 번에 하나 — 막힌 재기가 쌓이지 않게).
  explicit VolumeSpace(std::chrono::milliseconds interval, SpaceFn fn = diskSpace);
  // 재는 중이어도 기다리지 않는다 — 스레드를 떼어 두고, 그 스레드는 막힘이 풀리면 조용히 끝난다(종료가 끊긴 볼륨에 묶이지 않게).
  ~VolumeSpace();
  VolumeSpace(const VolumeSpace&) = delete;
  VolumeSpace& operator=(const VolumeSpace&) = delete;

  // 잴 경로(곧바로 한 번 깨운다). 빠진 경로의 캐시는 지운다.
  void setVolumes(std::vector<std::filesystem::path> volumes);
  // 그 경로를 잰 적이 없으면 nullopt. 기다리지 않는다.
  std::optional<Entry> get(const std::filesystem::path& volume) const;
  // max_age_us 안에 잰 것만(오래됐거나 잰 적 없으면 nullopt = 모름) — 주 루프의 저장 정리 · 감시가 쓴다.
  std::optional<Entry> fresh(const std::filesystem::path& volume, int64_t max_age_us) const;

  static std::optional<Space> diskSpace(const std::filesystem::path& volume);

 private:
  struct State;
  std::shared_ptr<State> state_;
};

}  // namespace nvr::server::api
