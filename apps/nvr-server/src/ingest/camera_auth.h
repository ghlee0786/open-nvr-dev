#pragma once
// 카메라 계정 잠금 방지(PRD R3.4-5) — 카메라마다 자격 증명 거절을 경로(RTSP 수집 채널 · ONVIF PullPoint 구독 · GOP 적용)를
// 합쳐 센다. 이어진 거절이 kAuthFailLimit 번이면 그 카메라에 잠금 시간 동안 자격 증명을 보내지 않는다 — 경로마다 따로 세면
// 틀린 비밀번호로 등록된 카메라에 첫 1~2분에 5~9번이 나가 실 카메라(보통 3~5번에 잠금) 계정이 잠긴다(리뷰 2fe2).
// 보내기 전에 몫을 잡는다(tryBegin) — 진행 중인 시도도 세야 한 경로가 잠그는 동안 다른 경로의 요청이 더 나가지 않는다.
#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>

namespace nvr::server::ingest {

inline constexpr int kAuthFailLimit = 3;
inline constexpr int64_t kAuthLockMs = 5 * 60 * 1000;
// 결과를 알리지 않은 몫(연결이 사라짐)은 이만큼 뒤 버린다.
inline constexpr int64_t kAuthAttemptMaxMs = 60 * 1000;

class CameraAuthLock {
 public:
  // 프로세스에 하나 — 수집 · PullPoint · 조사 라우트가 같이 쓴다.
  static CameraAuthLock& shared();

  // 자격 증명을 실은 요청을 보내도 되나. 잠금 중이거나 이어진 거절 + 진행 중인 시도가 kAuthFailLimit 이면 false.
  // true 면 몫 하나를 잡았다 — finish 또는 reset 으로 놓는다. camera_id 가 비면 세지 않고 true.
  bool tryBegin(const std::string& camera_id);
  // 잡은 몫의 결과. rejected 면 거절로 세고 이어진 거절이 kAuthFailLimit 이 되면 lock_ms 잠그고 true.
  bool finish(const std::string& camera_id, bool rejected, int64_t lock_ms);
  // 몫 없이 보낸 요청(구독 중 Renew · PullMessages)이 거절됐다 — finish 와 같이 센다.
  bool rejected(const std::string& camera_id, int64_t lock_ms);
  // 받아들여졌다(연결 · 구독 성공) · 계정이 바뀌었다 — 횟수 · 몫 · 잠금을 지운다.
  void reset(const std::string& camera_id);
  // 잠금이 남은 시간(ms). 0 이면 잠기지 않았다.
  int64_t remainingMs(const std::string& camera_id);

 private:
  using Clock = std::chrono::steady_clock;
  struct Entry {
    int failures = 0;                     // 이어진 거절
    std::deque<Clock::time_point> busy;   // 진행 중인 시도(잡은 시각)
    Clock::time_point until{};
  };
  bool countLocked(Entry& e, int64_t lock_ms);
  std::mutex mu_;
  std::map<std::string, Entry> cams_;
};

}  // namespace nvr::server::ingest
