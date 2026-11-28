#pragma once
// 재생 세션(PRD R4, R13): 카메라 최대 16대를 서버 시계 하나로 보낸다. 세션마다 자기 스레드에서 돌고,
// 결과는 인코딩된 Media 메시지(STREAM_INFO · FRAME · GAP · EOS)로 emit 에 넘긴다.
//   0.1 · 0.5 · 1 · 2 · 4   모든 프레임, 시각 × (1/배속) 간격
//   6 · 8 · 16 · 32        I-frame 만(segments.keyframes 로 바로 읽음), 초당 최대 15장
//   −1 · −2 · −4           GOP 를 뒤에서부터(REVERSE_GOP_BEGIN/END)
//   −6 이하                 I-frame 만 역순, 초당 최대 15장
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "nvrstore/block.h"
#include "nvrstore/keys.h"
#include "nvrstore/recindex.h"

namespace nvr::server::playback {

enum class Mode { Forward, KeyForward, ReverseGop, KeyReverse };

// 0 과 [−32, 32] 밖은 false
bool validSpeed(double speed);
Mode modeFor(double speed);

class CameraReader;

class PlaybackSession {
 public:
  static constexpr size_t kMaxCameras = 16;
  using Emit = std::function<void(std::vector<uint8_t> message)>;

  struct Options {
    uint32_t stream_id = 0;  // 부모 id(클라이언트 번호 1 ~ 0x00FFFFFF) — 카메라 i 의 하위 id 는 subStreamId(i)
    std::vector<std::string> cameras;
    std::vector<int64_t> floor_us;  // 카메라별 재생 하한(이보다 이른 프레임은 보내지 않는다). 비면 제한 없음
    int64_t start_us = 0;
    double speed = 1.0;
    int stream = 0;  // 녹화는 main(0)
    std::vector<int64_t> ceil_us;  // 카메라별 재생 상한(미디어 티켓의 to). 이보다 늦은 프레임에 닿으면 끝. 비면 제한 없음
    std::vector<std::string> profiles;  // 카메라별 녹화 채널의 프로파일 토큰 — STREAM_INFO profile(비면 싣지 않음, U-054 K7)
  };

  // cameras 가 비었거나 16대를 넘거나 speed 가 틀리면 std::invalid_argument.
  // writable 이 false 를 돌려주는 동안 보내기와 시계를 멈춘다(재생은 손실 없이 느려진다).
  PlaybackSession(nvr::store::RecIndex& index, nvr::store::KeyRing& keys, Options opts, Emit emit,
                  std::function<bool()> writable = {});
  ~PlaybackSession();
  PlaybackSession(const PlaybackSession&) = delete;
  PlaybackSession& operator=(const PlaybackSession&) = delete;

  void start();
  void stop();

  // CONTROL — 세션 스레드가 차례로 처리한다.
  void play();
  void pause();
  void seek(int64_t ts_us);
  void setSpeed(double speed);  // validSpeed 가 아니면 무시
  void step(int dir);           // 일시정지 상태에서 +1 다음 프레임, −1 이전 프레임(GOP 재디코딩)

  // 0x80000000 + 부모 × 16 + 순번(PRD R13.3) — 클라이언트 번호(1 ~ 0x00FFFFFF)와 겹치지 않는다.
  uint32_t subStreamId(size_t index) const { return 0x80000000u + opts_.stream_id * 16 + static_cast<uint32_t>(index); }

 private:
  struct Command {
    enum Kind { Play, Pause, Seek, Speed, Step } kind;
    int64_t ts = 0;
    double speed = 0;
    int dir = 0;
  };

  void run();
  void apply(const Command& c);
  void resetAll(int64_t ts, Mode mode);
  // 시계가 닿은 항목을 보낸다. 하나라도 보냈으면 true
  bool flushDue(int64_t now_media);
  int64_t mediaNow() const;
  void rebase(int64_t media);
  bool reverse() const { return speed_ < 0; }

  nvr::store::RecIndex& index_;
  nvr::store::KeyRing& keys_;
  Options opts_;
  Emit emit_;
  std::function<bool()> writable_;
  std::vector<std::unique_ptr<CameraReader>> readers_;

  std::mutex mu_;
  std::condition_variable cv_;
  std::deque<Command> commands_;
  bool stop_ = false;
  std::thread thread_;

  // 시계(세션 스레드만 쓴다): media = base_media_ + speed × (wall − base_wall_). 멈춘 동안은 base_media_.
  using Wall = std::chrono::steady_clock;
  int64_t base_media_ = 0;
  Wall::time_point base_wall_;
  double speed_ = 1.0;
  Mode mode_ = Mode::Forward;
  bool paused_ = false;
  bool frozen_ = false;  // 송신 큐가 가득 차 멈춤
  bool eos_sent_ = false;
};

}  // namespace nvr::server::playback
