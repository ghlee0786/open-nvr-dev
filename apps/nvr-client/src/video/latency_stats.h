#pragma once
// 프레임별 지연(FrameTiming)을 최근 N개 창으로 모은 통계와 오버레이 문자열(PRD R18.4, 계약 9).
// 서버 값(tx−rx)과 클라이언트 값(수신→표시 등)은 서로 다른 시계라 더하거나 빼지 않고 나란히 둔다.
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

#include <QString>

#include "common/media_types.h"

namespace nvr::client::video {

struct LatencyStats {
  double server_p50_ms = 0, server_p99_ms = 0;  // tx−rx
  double client_p50_ms = 0, client_p99_ms = 0;  // recv→displayed
  double decode_p50_ms = 0;
  int jitter_target_ms = 0;
  uint64_t decoded = 0, displayed = 0, skipped = 0;

  // 오버레이용(계약 9 에 더한 항목)
  int samples = 0, server_samples = 0;          // 창 안의 표시된 프레임 수 · 그중 서버 시각이 있는 수
  double queue_p50_ms = 0, queue_p99_ms = 0;    // 수신→디코딩 시작(지터 대기 포함)
  double decode_p99_ms = 0;                     // 디코딩 시작→완료
  double present_p50_ms = 0, present_p99_ms = 0;  // 디코딩 완료→표시
  double fps = 0;                               // 창 안의 표시 간격으로 잰 값
  QString decoder;
  bool hardware = false, i_only = false;
  int width = 0, height = 0;
};

// 가장 가까운 순위(nearest-rank) 백분위. p 는 0~100, 비었으면 0.
double percentile(std::vector<double> values, double p);

// 표시까지 끝난 프레임의 FrameTiming 을 최근 capacity 개만 들고 있다가 LatencyStats 의 분포 항목을 채운다.
class LatencyWindow {
 public:
  explicit LatencyWindow(size_t capacity = 300) : capacity_(capacity) {}
  void add(const FrameTiming& t);
  // 분포 · fps · samples 만 채운다(카운터 · 디코더 · 해상도는 부르는 쪽이 넣는다).
  void fill(LatencyStats& out) const;
  void clear() { window_.clear(); }

 private:
  size_t capacity_;
  std::deque<FrameTiming> window_;
};

// 지연 오버레이 여러 줄 문자열(자세히). 표본이 없으면 값 대신 "—".
QString formatLatencyOverlay(const LatencyStats& s);
// 한 줄 요약 — "수신→표시 p50 14.0 · p99 27.5 ms · 30 fps · HW". 표본이 없으면 값 대신 "—".
QString formatLatencySummary(const LatencyStats& s);

}  // namespace nvr::client::video
