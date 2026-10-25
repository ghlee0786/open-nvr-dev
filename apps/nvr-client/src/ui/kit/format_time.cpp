#include "ui/kit/format_time.h"

#include <QDateTime>

namespace nvr::client::ui::kit {

QString formatTime(qint64 utc_us, TimeFormat format, const QTimeZone& zone) {
  if (utc_us <= 0) return QStringLiteral("—");
  // μs → ms 는 내림(음수가 아니므로 나눗셈 그대로) — 표시는 ms 까지만
  const QDateTime t = QDateTime::fromMSecsSinceEpoch(utc_us / 1000, QTimeZone::UTC).toTimeZone(zone);
  switch (format) {
    case TimeFormat::DateTime: return t.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    case TimeFormat::Date: return t.toString(QStringLiteral("yyyy-MM-dd"));
    case TimeFormat::Time: return t.toString(QStringLiteral("HH:mm:ss"));
    case TimeFormat::TimeMillis: return t.toString(QStringLiteral("HH:mm:ss.zzz"));
  }
  return {};
}

}  // namespace nvr::client::ui::kit
