#pragma once
// 리소스 값 정규화 · 사람이 읽는 단위 표기(sysmon 공용).
#include <QString>

namespace nvr::client::sysmon {

// 측정된 비율을 0~100 으로 자른다. NaN · 무한대는 측정 불가(-1).
double clampPercent(double v);
// 바이트 → "12.3 GB"(1024 단위)
QString formatBytes(double bytes);
// 초당 바이트 → "512 B/s" · "1.2 KB/s" · "3.4 MB/s"
QString formatRate(double bytes_per_s);
// 초당 비트 → "12.3 Mbps"
QString formatMbps(double bits_per_s);
// "23%" — 측정 불가면 "측정 불가"
QString formatPercent(double percent);

}  // namespace nvr::client::sysmon
