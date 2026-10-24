#include "timeline/timeline_model.h"

#include <algorithm>
#include <cmath>

#include <QDateTime>

#include "ui/kit/format_time.h"

namespace nvr::client::timeline {

namespace {

constexpr qint64 kSecUs = 1'000'000;
constexpr qint64 kMinUs = 60 * kSecUs;
constexpr qint64 kHourUs = 60 * kMinUs;

}  // namespace

QList<Scale> allScales() {
  return {Scale::H24, Scale::H12, Scale::H6, Scale::H1, Scale::M30, Scale::M10, Scale::M1};
}

QString scaleName(Scale scale) {
  switch (scale) {
    case Scale::H24: return QStringLiteral("24h");
    case Scale::H12: return QStringLiteral("12h");
    case Scale::H6: return QStringLiteral("6h");
    case Scale::H1: return QStringLiteral("1h");
    case Scale::M30: return QStringLiteral("30m");
    case Scale::M10: return QStringLiteral("10m");
    case Scale::M1: return QStringLiteral("1m");
  }
  return {};
}

qint64 scaleSpanUs(Scale scale) {
  switch (scale) {
    case Scale::H24: return 24 * kHourUs;
    case Scale::H12: return 12 * kHourUs;
    case Scale::H6: return 6 * kHourUs;
    case Scale::H1: return kHourUs;
    case Scale::M30: return 30 * kMinUs;
    case Scale::M10: return 10 * kMinUs;
    case Scale::M1: return kMinUs;
  }
  return 24 * kHourUs;
}

// 와이어프레임 캔버스의 간격표 그대로(4h · 5m 은 이 위젯에 없다)
qint64 tickStepUs(Scale scale) {
  switch (scale) {
    case Scale::H24: return 2 * kHourUs;
    case Scale::H12: return kHourUs;
    case Scale::H6: return 30 * kMinUs;
    case Scale::H1: return 5 * kMinUs;
    case Scale::M30: return 5 * kMinUs;
    case Scale::M10: return kMinUs;
    case Scale::M1: return 10 * kSecUs;
  }
  return kHourUs;
}

Scale zoomed(Scale scale, bool in) {
  const auto all = allScales();
  const int i = static_cast<int>(all.indexOf(scale));
  return all[std::clamp(i + (in ? 1 : -1), 0, static_cast<int>(all.size()) - 1)];
}

Window visibleWindow(Scale scale, qint64 range_from, qint64 range_to, qint64 playhead) {
  const qint64 span = scaleSpanUs(scale);
  if (range_to <= range_from || span >= range_to - range_from) return {range_from, range_to};
  const qint64 center = (playhead >= range_from && playhead <= range_to) ? playhead : range_from + (range_to - range_from) / 2;
  const qint64 from = std::clamp(center - span / 2, range_from, range_to - span);
  return {from, from + span};
}

double timeToX(qint64 t, const Window& w, double x0, double width) {
  if (w.span() <= 0) return x0;
  return x0 + static_cast<double>(t - w.from_us) * width / static_cast<double>(w.span());
}

qint64 xToTime(double x, const Window& w, double x0, double width) {
  if (width <= 0) return w.from_us;
  return w.from_us + std::llround((x - x0) * static_cast<double>(w.span()) / width);
}

QList<Tick> ticks(const Window& w, Scale scale, const QTimeZone& zone) {
  QList<Tick> out;
  const qint64 step = tickStepUs(scale);
  if (w.span() <= 0 || step <= 0) return out;
  // 현지 자정 · 정시에 눈금이 서게 표준시 차이만큼 밀어 배수를 잡는다(구간 시작의 차이 하나를 쓴다).
  const qint64 off = qint64{zone.offsetFromUtc(QDateTime::fromMSecsSinceEpoch(w.from_us / 1000, QTimeZone::UTC))} * kSecUs;
  const qint64 local = w.from_us + off;
  qint64 first = (local / step) * step;
  if (first < local) first += step;
  const bool seconds = w.span() <= 10 * kMinUs;
  for (qint64 t = first - off; t <= w.to_us; t += step) {
    QString label = ui::kit::formatTime(t, ui::kit::TimeFormat::Time, zone);
    if (!seconds) label.truncate(5);
    out.push_back({t, label});
  }
  return out;
}

int severityRank(const QString& severity) {
  if (severity == QLatin1String("critical")) return 3;
  if (severity == QLatin1String("warning")) return 2;
  return 1;
}

QString severitySymbol(const QString& severity) {
  switch (severityRank(severity)) {
    case 3: return QStringLiteral("◆");
    case 2: return QStringLiteral("▲");
    default: return QStringLiteral("●");
  }
}

QList<FlagCluster> clusterFlags(const QList<Flag>& flags, const Window& w, double x0, double width,
                                double min_gap_px) {
  QList<Flag> sorted;
  for (const auto& f : flags)
    if (f.at_us >= w.from_us && f.at_us <= w.to_us) sorted.push_back(f);
  std::stable_sort(sorted.begin(), sorted.end(), [](const Flag& a, const Flag& b) { return a.at_us < b.at_us; });
  QList<FlagCluster> out;
  for (const auto& f : sorted) {
    const double x = timeToX(f.at_us, w, x0, width);
    if (!out.isEmpty() && x - out.back().x < min_gap_px) {
      auto& c = out.back();
      c.flags.push_back(f);
      if (severityRank(f.severity) > severityRank(c.severity)) c.severity = f.severity;
    } else {
      out.push_back({x, f.severity, {f}});
    }
  }
  return out;
}

}  // namespace nvr::client::timeline
