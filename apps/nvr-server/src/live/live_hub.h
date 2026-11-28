#pragma once
// LiveHub(계약 8, PRD R3.4 3·4): 카메라 × stream 마다 마지막 GOP 캐시와 StreamParams 를 두고 구독자에게 팬아웃한다.
// 채널마다 링 버퍼 하나, 구독자마다 커서와 전달 스레드 하나를 둔다 — 느린 구독자가 수집 스레드나 다른 구독자를
// 막지 않게 하려는 것이다(녹화 경로는 절대 막히지 않는다).
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "common/common/interfaces.h"

namespace nvr::server::live {

class LiveHub : public IFrameSink {
 public:
  // params 는 구독자가 아직 받지 않은 새 StreamParams 가 있을 때만 non-null 이고, 그 뒤에 오는 frame 과 함께 준다.
  // false 를 돌려주면 느린 소비자로 보고 다음 IDR 까지 건너뛴다.
  using Consumer = std::function<bool(const nvr::StreamParams*, std::shared_ptr<const nvr::Frame>)>;

  // 계약 밖 확장(PRD R18): 수신 시각(rx_us — Frame::rx_us, 없으면 허브 도착. nvr::monotonicUs)과 catch_up(구독 때 GOP 캐시에서 꺼낸 오래된 프레임 —
  // 클라이언트는 디코딩만 하고 표시하지 않는다)을 함께 준다. 캐시의 가장 새 프레임은 catch_up 이 아니다.
  struct Delivery {
    const nvr::StreamParams* params;
    std::shared_ptr<const nvr::Frame> frame;
    int64_t rx_us;
    bool catch_up;
  };
  using DeliveryConsumer = std::function<bool(const Delivery&)>;

  // gop_cache_max_ms: 캐시된 GOP(key ~ 가장 새 프레임, ts_us 기준)가 이보다 길면 새 구독에는 그 key 하나만
  // 표시용(catch_up 아님)으로 주고 그 뒤는 다음 key 부터 준다 — 장GOP 를 다 따라잡느라 시작이 늦어지지 않게.
  explicit LiveHub(ILiveChannelControl& control, int gop_cache_max_ms = 2000);
  ~LiveHub() override;
  LiveHub(const LiveHub&) = delete;
  LiveHub& operator=(const LiveHub&) = delete;

  // 캐시된 GOP 를 곧바로 보내기 시작한다. 채널의 첫 구독이면 acquireLive 를 부른다.
  uint64_t subscribe(const std::string& camera_id, int stream, Consumer consumer);
  uint64_t subscribeDelivery(const std::string& camera_id, int stream, DeliveryConsumer consumer);
  // 돌아온 뒤에는 Consumer 가 더 불리지 않는다(Consumer 안에서 부르면 그 호출이 마지막이다).
  // 채널의 마지막 구독이면 releaseLive 를 부른다.
  void unsubscribe(uint64_t id);

  // from 의 구독자를 모두 to 로 옮긴다 — to 의 다음 key 부터 그 StreamParams 와 함께 받는다(R20.2 녹화 채널 팬아웃으로 옮김).
  // from 의 마지막 release · to 의 첫 acquire 를 잠금 밖에서 부른다.
  void moveSubscribers(const std::string& camera_id, int from, int to);
  // 구독자가 있는 stream 들(스트림 사다리의 세션 한도 판정용)
  std::vector<int> activeStreams(const std::string& camera_id);
  // 링에 남은 가장 새 키프레임(파라미터셋 포함 IDR — 이벤트 스냅샷의 대체, R6). stream 0(녹화) 먼저, 없으면 1. 없으면 nullptr.
  std::shared_ptr<const nvr::Frame> latestKeyframe(const std::string& camera_id);

  void onStreamInfo(const std::string& camera_id, int stream, const nvr::StreamParams& params) override;
  void onFrame(const std::string& camera_id, int stream, std::shared_ptr<const nvr::Frame> frame) override;
  void onChannelDown(const std::string& camera_id, int stream) override;

 private:
  struct Entry {
    uint64_t seq;
    std::shared_ptr<const nvr::Frame> frame;
    int64_t arrived_us;  // steady_clock
    int64_t rx_us;       // nvr::monotonicUs
  };
  struct Channel {
    std::deque<Entry> ring;  // seq 오름차순. 마지막 GOP 는 언제나 남긴다
    uint64_t next_seq = 1;
    uint64_t gop_seq = 0;  // 마지막 key 의 seq(0 = 링에 key 없음)
    std::shared_ptr<const nvr::StreamParams> params;
    uint64_t params_version = 0;
    int subscribers = 0;
  };
  struct Sub {
    uint64_t id;
    std::pair<std::string, int> key;
    DeliveryConsumer consumer;
    uint64_t cursor = 0;    // 다음에 보낼 seq
    uint64_t catch_up_until = 0;  // 이보다 작은 seq 는 catch_up
    bool skipping = false;  // 다음 key 까지 건너뛰는 중
    bool key_only = false;  // 캐시된 GOP 가 길다 — 첫 key 하나만 주고 다음 key 까지 건너뛴다
    uint64_t params_version = 0;
    int64_t subscribed_us = 0;  // steady_clock
    bool stop = false;
    bool detached = false;
    std::thread thread;
  };

  void run(Sub* s);
  Channel& channel(const std::pair<std::string, int>& key);

  ILiveChannelControl& control_;
  const int64_t gop_cache_max_us_;
  std::mutex mu_;
  std::condition_variable cv_;
  std::map<std::pair<std::string, int>, Channel> channels_;
  std::map<uint64_t, std::unique_ptr<Sub>> subs_;
  uint64_t next_id_ = 1;
};

}  // namespace nvr::server::live
