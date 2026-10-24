#pragma once
// 시각 표기 — 표 · 목록 · 머리글의 시각은 모두 이것으로 쓴다(고정 폭 "YYYY-MM-DD HH:MM:SS").
// 서버 시각은 UTC μs(qint64). 보이는 시각은 이 PC 의 표준시(시험은 zone 을 준다).
#include <QString>
#include <QTimeZone>

namespace nvr::client::ui::kit {

enum class TimeFormat {
  DateTime,    // 2026-10-23 14:32:07
  Date,        // 2026-10-23
  Time,        // 14:32:07
  TimeMillis,  // 14:32:07.118
};

// utc_us 가 0 이하면 "—"(값 없음)
QString formatTime(qint64 utc_us, TimeFormat format = TimeFormat::DateTime,
                   const QTimeZone& zone = QTimeZone::systemTimeZone());

}  // namespace nvr::client::ui::kit
