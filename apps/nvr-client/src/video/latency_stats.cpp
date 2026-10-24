#include "video/latency_stats.h"

#include <algorithm>
#include <cmath>

#include <QStringList>

namespace nvr::client::video {

double percentile(std::vector<double> v, double p) {
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  const auto rank = static_cast<size_t>(std::ceil(std::clamp(p, 0.0, 100.0) / 100.0 * static_cast<double>(v.size())));
  return v[std::clamp<size_t>(rank, 1, v.size()) - 1];
}

void LatencyWindow::add(const FrameTiming& t) {
  window_.push_back(t);
  while (window_.size() > capacity_) window_.pop_front();
}

void LatencyWindow::fill(LatencyStats& out) const {
  std::vector<double> server, client, queue, decode, present;
  auto ms = [](int64_t us) { return static_cast<double>(us) / 1000.0; };
  for (const auto& t : window_) {
    if (t.server_rx_us > 0 && t.server_tx_us >= t.server_rx_us) server.push_back(ms(t.server_tx_us - t.server_rx_us));
    client.push_back(ms(t.displayed_us - t.recv_us));
    queue.push_back(ms(t.decode_start_us - t.recv_us));
    decode.push_back(ms(t.decoded_us - t.decode_start_us));
    present.push_back(ms(t.displayed_us - t.decoded_us));
  }
  out.samples = static_cast<int>(window_.size());
  out.server_samples = static_cast<int>(server.size());
  out.server_p50_ms = percentile(server, 50), out.server_p99_ms = percentile(server, 99);
  out.client_p50_ms = percentile(client, 50), out.client_p99_ms = percentile(client, 99);
  out.queue_p50_ms = percentile(queue, 50), out.queue_p99_ms = percentile(queue, 99);
  out.decode_p50_ms = percentile(decode, 50), out.decode_p99_ms = percentile(decode, 99);
  out.present_p50_ms = percentile(present, 50), out.present_p99_ms = percentile(present, 99);
  out.fps = 0;
  if (window_.size() >= 2) {
    const int64_t span = window_.back().displayed_us - window_.front().displayed_us;
    if (span > 0) out.fps = static_cast<double>(window_.size() - 1) * 1e6 / static_cast<double>(span);
  }
}

QString formatLatencyOverlay(const LatencyStats& s) {
  auto pair = [](bool have, double p50, double p99) {
    if (!have) return QStringLiteral("—");
    return QStringLiteral("p50 %1 · p99 %2 ms").arg(p50, 0, 'f', 1).arg(p99, 0, 'f', 1);
  };
  const bool have = s.samples > 0;
  QStringList lines;
  lines << QStringLiteral("서버 내부(tx−rx)  %1").arg(pair(s.server_samples > 0, s.server_p50_ms, s.server_p99_ms))
        << QStringLiteral("수신→디코딩  %1").arg(pair(have, s.queue_p50_ms, s.queue_p99_ms))
        << QStringLiteral("디코딩  %1").arg(pair(have, s.decode_p50_ms, s.decode_p99_ms))
        << QStringLiteral("디코딩→표시  %1").arg(pair(have, s.present_p50_ms, s.present_p99_ms))
        << QStringLiteral("수신→표시  %1").arg(pair(have, s.client_p50_ms, s.client_p99_ms))
        << QStringLiteral("지터 목표  %1 ms").arg(s.jitter_target_ms)
        << QStringLiteral("디코더  %1 (%2)")
               .arg(s.decoder.isEmpty() ? QStringLiteral("—") : s.decoder,
                    s.hardware ? QStringLiteral("HW") : QStringLiteral("SW"))
        << QStringLiteral("해상도  %1×%2 · %3 fps").arg(s.width).arg(s.height).arg(s.fps, 0, 'f', 1)
        << QStringLiteral("건너뜀  %1 · 디코딩 %2 · 표시 %3").arg(s.skipped).arg(s.decoded).arg(s.displayed);
  if (s.i_only) lines << QStringLiteral("I-ONLY(디코더 과부하)");
  return lines.join(QLatin1Char('\n'));
}

QString formatLatencySummary(const LatencyStats& s) {
  const bool have = s.samples > 0;
  QStringList parts;
  parts << (have ? QStringLiteral("수신→표시 p50 %1 · p99 %2 ms").arg(s.client_p50_ms, 0, 'f', 1).arg(s.client_p99_ms, 0, 'f', 1)
                 : QStringLiteral("수신→표시 —"))
        << (have ? QStringLiteral("%1 fps").arg(std::lround(s.fps)) : QStringLiteral("— fps"))
        << (s.hardware ? QStringLiteral("HW") : QStringLiteral("SW"));
  if (s.i_only) parts << QStringLiteral("I-ONLY");
  return parts.join(QStringLiteral(" · "));
}

}  // namespace nvr::client::video
