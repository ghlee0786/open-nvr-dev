#pragma once
// 노드 부하(U-019 S14b · PRD R7.9 cluster/status): CPU 사용률 · 카메라 수신 · 녹화 쓰기를 앞 표본과의 차이로 초당 값으로 낸다.
// 하트비트(1초) · status 가 부를 때 표본을 뜬다 — 앞 표본에서 1초가 안 지났으면 앞 값을 그대로 준다(짧은 간격으로 튀지 않게).
#include <cstdint>
#include <functional>
#include <mutex>

#include <nlohmann/json.hpp>

namespace nvr::server::app {

// 시스템 전체 CPU 시간(단위는 플랫폼 그대로 — 비율만 쓴다). 읽지 못하면 {0, 0}.
struct CpuTimes {
  uint64_t idle = 0, total = 0;
};
CpuTimes systemCpuTimes();

class NodeLoadMeter {
 public:
  // rx_bytes · written_bytes: 늘기만 하는 누적 바이트(수집 수신 · 녹화 쓰기). now_us: 단조 시계.
  NodeLoadMeter(std::function<int64_t()> rx_bytes, std::function<int64_t()> written_bytes,
                std::function<CpuTimes()> cpu = systemCpuTimes, std::function<int64_t()> now_us = {});

  // {cpu_pct, rx_mbps(Mbit/s), write_mbs(MB/s, 10^6)} — 첫 표본은 빈 객체. 계수기가 뒤로 가면 그 값은 0, CPU 표본이 뒤로
  // 가거나 늘지 않았으면 cpu_pct 를 뺀다.
  nlohmann::json sample();

 private:
  std::function<int64_t()> rx_, written_;
  std::function<CpuTimes()> cpu_;
  std::function<int64_t()> now_;
  std::mutex mu_;
  bool has_prev_ = false;
  int64_t prev_us_ = 0, prev_rx_ = 0, prev_written_ = 0;
  CpuTimes prev_cpu_;
  nlohmann::json last_ = nlohmann::json::object();
};

}  // namespace nvr::server::app
