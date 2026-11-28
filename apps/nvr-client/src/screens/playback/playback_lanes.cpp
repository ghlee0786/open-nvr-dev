#include "screens/playback/playback_lanes.h"

#include <algorithm>
#include <optional>

#include <QDateTime>

#include "ui/kit/format_time.h"

namespace nvr::client::screens::playback {

using nlohmann::json;

namespace {

constexpr qint64 kSecUs = 1'000'000;
constexpr qint64 kMinUs = 60 * kSecUs;
constexpr qint64 kHourUs = 60 * kMinUs;

qint64 num(const json& j) { return j.is_number() ? j.get<qint64>() : 0; }
QString str(const json& j) { return j.is_string() ? QString::fromStdString(j.get<std::string>()) : QString(); }
const json& field(const json& j, const char* key) {
  static const json kNull;
  return j.is_object() && j.contains(key) ? j[key] : kNull;
}

struct Range {
  qint64 s = 0, e = 0;
  int kind = 0;
  QString why;
};

QList<Range> ranges(const json& arr, bool with_kind, bool with_why) {
  QList<Range> out;
  if (!arr.is_array()) return out;
  for (const json& r : arr) {
    if (!r.is_array() || r.size() < 2 || num(r[1]) <= num(r[0])) continue;
    Range x{num(r[0]), num(r[1]), 0, {}};
    if (with_kind && r.size() >= 3) x.kind = static_cast<int>(num(r[2]));
    if (with_why && r.size() >= 3) x.why = r[2].is_string() ? str(r[2]) : QString::number(num(r[2]));
    out.push_back(x);
  }
  return out;
}

const Range* covering(const QList<Range>& list, qint64 t) {
  for (const Range& r : list)
    if (t >= r.s && t < r.e) return &r;
  return nullptr;
}

qint64 localHour(QDate day, int h, const QTimeZone& zone) {
  return h >= 24 ? QDateTime(day.addDays(1), QTime(0, 0), zone).toMSecsSinceEpoch() * 1000
                 : QDateTime(day, QTime(h, 0), zone).toMSecsSinceEpoch() * 1000;
}

}  // namespace

QList<Scale> allScales() {
  return {Scale::H24, Scale::H12, Scale::H6, Scale::H4, Scale::H1, Scale::M30, Scale::M10, Scale::M5, Scale::M1};
}

QString scaleName(Scale scale) {
  switch (scale) {
    case Scale::H24: return QStringLiteral("24h");
    case Scale::H12: return QStringLiteral("12h");
    case Scale::H6: return QStringLiteral("6h");
    case Scale::H4: return QStringLiteral("4h");
    case Scale::H1: return QStringLiteral("1h");
    case Scale::M30: return QStringLiteral("30m");
    case Scale::M10: return QStringLiteral("10m");
    case Scale::M5: return QStringLiteral("5m");
    case Scale::M1: return QStringLiteral("1m");
  }
  return {};
}

qint64 scaleSpanUs(Scale scale) {
  switch (scale) {
    case Scale::H24: return 24 * kHourUs;
    case Scale::H12: return 12 * kHourUs;
    case Scale::H6: return 6 * kHourUs;
    case Scale::H4: return 4 * kHourUs;
    case Scale::H1: return kHourUs;
    case Scale::M30: return 30 * kMinUs;
    case Scale::M10: return 10 * kMinUs;
    case Scale::M5: return 5 * kMinUs;
    case Scale::M1: return kMinUs;
  }
  return 24 * kHourUs;
}

qint64 tickStepUs(Scale scale) {
  switch (scale) {
    case Scale::H24: return 2 * kHourUs;
    case Scale::H12: return kHourUs;
    case Scale::H6:
    case Scale::H4: return 30 * kMinUs;
    case Scale::H1:
    case Scale::M30: return 5 * kMinUs;
    case Scale::M10: return kMinUs;
    case Scale::M5: return 30 * kSecUs;
    case Scale::M1: return 10 * kSecUs;
  }
  return kHourUs;
}

Scale zoomed(Scale scale, bool in) {
  const auto all = allScales();
  const int i = static_cast<int>(all.indexOf(scale));
  return all[std::clamp(i + (in ? 1 : -1), 0, static_cast<int>(all.size()) - 1)];
}

timeline::Window visibleWindow(Scale scale, qint64 range_from, qint64 range_to, qint64 playhead) {
  const qint64 span = scaleSpanUs(scale);
  if (range_to <= range_from || span >= range_to - range_from) return {range_from, range_to};
  const qint64 center =
      (playhead >= range_from && playhead <= range_to) ? playhead : range_from + (range_to - range_from) / 2;
  const qint64 from = std::clamp(center - span / 2, range_from, range_to - span);
  return {from, from + span};
}

QList<timeline::Tick> scaleTicks(const timeline::Window& w, Scale scale, const QTimeZone& zone) {
  QList<timeline::Tick> out;
  const qint64 step = tickStepUs(scale);
  if (w.span() <= 0 || step <= 0) return out;
  const qint64 off = qint64{zone.offsetFromUtc(QDateTime::fromMSecsSinceEpoch(w.from_us / 1000, QTimeZone::UTC))} * kSecUs;
  const qint64 local = w.from_us + off;
  qint64 first = (local / step) * step;
  if (first < local) first += step;
  const bool seconds = w.span() <= 10 * kMinUs;
  for (qint64 t = first - off; t <= w.to_us; t += step) {
    QString label = ui::kit::formatTime(t, ui::kit::TimeFormat::Time, zone);
    if (!seconds) label.truncate(5);
    // 끝 눈금이 다음 날 0시면 "24:00"(캔버스 축 끝)
    if (t == w.to_us && t > w.from_us && label.startsWith(QLatin1String("00:00")))
      label.replace(0, 2, QStringLiteral("24"));
    out.push_back({t, label});
  }
  return out;
}

QString spanKindName(SpanKind kind) {
  switch (kind) {
    case SpanKind::Continuous: return QStringLiteral("연속 녹화");
    case SpanKind::Event: return QStringLiteral("이벤트 녹화");
    case SpanKind::Fail: return QStringLiteral("장애 공백");
    case SpanKind::Schedule: return QStringLiteral("스케줄 외");
    case SpanKind::Denied: return QStringLiteral("권한 밖");
    case SpanKind::Elsewhere: return QStringLiteral("다른 노드");
  }
  return {};
}

QString spanKindId(SpanKind kind) {
  switch (kind) {
    case SpanKind::Continuous: return QStringLiteral("continuous");
    case SpanKind::Event: return QStringLiteral("event");
    case SpanKind::Fail: return QStringLiteral("fail");
    case SpanKind::Schedule: return QStringLiteral("schedule");
    case SpanKind::Denied: return QStringLiteral("denied");
    case SpanKind::Elsewhere: return QStringLiteral("elsewhere");
  }
  return {};
}

bool spanKindLabeled(SpanKind kind) { return kind != SpanKind::Continuous && kind != SpanKind::Event; }

double minBarWidth(SpanKind kind) { return kind == SpanKind::Continuous || kind == SpanKind::Event ? 3.0 : 1.0; }

QString dayPlan(const json& camera, QDate day) {
  const json& rec = field(camera, "recording");
  const QString mode = str(field(rec, "mode"));
  if (mode == QLatin1String("event")) return QString(24, QLatin1Char('e'));
  if (mode == QLatin1String("off")) return QString(24, QLatin1Char('-'));
  if (mode == QLatin1String("schedule")) {
    const json& week = field(field(rec, "schedule"), "week");
    const int d = day.isValid() ? day.dayOfWeek() - 1 : 0;  // 월요일 0(설정 화면 S10 과 같은 순서)
    if (week.is_array() && d < static_cast<int>(week.size()) && week[d].is_string()) {
      QString row = str(week[d]).left(24);
      while (row.size() < 24) row += QLatin1Char('c');
      for (QChar& ch : row)
        if (ch != QLatin1Char('e') && ch != QLatin1Char('-')) ch = QLatin1Char('c');
      return row;
    }
  }
  return QString(24, QLatin1Char('c'));
}

QString recordingModeLabel(const json& camera, QDate day) {
  const QString mode = str(field(field(camera, "recording"), "mode"));
  if (mode == QLatin1String("continuous")) return QStringLiteral("연속");
  if (mode == QLatin1String("event")) return QStringLiteral("이벤트");
  if (mode == QLatin1String("off")) return QStringLiteral("녹화 안 함");
  if (mode != QLatin1String("schedule")) return {};
  const QString plan = dayPlan(camera, day);
  int a = -1, b = -1;
  for (int h = 0; h < 24; ++h)
    if (plan[h] != QLatin1Char('-')) {
      if (a < 0) a = h;
      b = h;
    }
  if (a < 0) return QStringLiteral("스케줄 · 이 날 쉼");
  const auto hh = [](int h) { return QStringLiteral("%1:00").arg(h, 2, 10, QLatin1Char('0')); };
  return b == 23 ? QStringLiteral("스케줄 %1~").arg(hh(a)) : QStringLiteral("스케줄 %1~%2").arg(hh(a), hh(b + 1));
}

QList<Span> laneSpans(const json& entry, qint64 from_us, qint64 until_us, const QString& plan, QDate day,
                      const QTimeZone& zone) {
  QList<Span> out;
  if (until_us <= from_us) return out;
  const QList<Range> rec = ranges(field(entry, "spans"), true, false);
  const QList<Range> denied = ranges(field(entry, "forbidden"), false, false);
  const QList<Range> other = ranges(field(entry, "elsewhere"), false, true);
  const QList<Range> reasons = ranges(field(entry, "gap_reason"), false, true);
  // 가장 이른 녹화 시작(서버 recording_since_us) — 그 앞은 녹화 전이라 장애 공백이 아니다. 없거나 null 이면 모른다(지금처럼)
  const json& since_j = field(entry, "recording_since_us");
  const std::optional<qint64> since = since_j.is_number_integer() ? std::optional(since_j.get<qint64>()) : std::nullopt;

  QList<qint64> cuts{from_us, until_us};
  if (since && *since > from_us && *since < until_us) cuts << *since;
  for (const QList<Range>* list : {&rec, &denied, &other})
    for (const Range& r : *list) cuts << r.s << r.e;
  QList<qint64> hours;
  for (int h = 0; h <= 24; ++h) hours << localHour(day, h, zone);
  cuts << hours;
  std::sort(cuts.begin(), cuts.end());
  cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());

  for (int i = 0; i + 1 < cuts.size(); ++i) {
    const qint64 a = std::max(cuts[i], from_us), b = std::min(cuts[i + 1], until_us);
    if (b <= a) continue;
    Span s{a, b, SpanKind::Continuous, {}};
    if (covering(denied, a)) {
      s.kind = SpanKind::Denied;
      s.why = QStringLiteral("역할 재생 범위 밖 · 영상을 요청하지 않음");
    } else if (const Range* r = covering(rec, a)) {
      s.kind = r->kind == 3 ? SpanKind::Event : SpanKind::Continuous;
    } else if (const Range* o = covering(other, a)) {
      s.kind = SpanKind::Elsewhere;
      s.why = o->why.isEmpty() ? QStringLiteral("다른 노드가 녹화 · 지금 접근 불가")
                               : QStringLiteral("%1 가 녹화 · 지금 접근 불가").arg(o->why);
    } else if (since && a < *since) {
      continue;  // 녹화 전 — 원인 없는 '없음'(U-046 시연 결함 3)
    } else {
      int h = 0;
      while (h < 23 && a >= hours[h + 1]) ++h;
      const QChar c = plan.size() == 24 && a >= hours[0] && a < hours[24] ? plan[h] : QLatin1Char('c');
      if (c == QLatin1Char('e')) continue;  // 이벤트만 녹화하는 시간 — 빈 곳은 원인 없는 '없음'
      s.kind = c == QLatin1Char('-') ? SpanKind::Schedule : SpanKind::Fail;
      if (s.kind == SpanKind::Schedule) s.why = QStringLiteral("녹화 스케줄 밖");
      else if (const Range* why = covering(reasons, a)) s.why = why->why;
    }
    if (!out.isEmpty() && out.back().e == s.s && out.back().kind == s.kind && out.back().why == s.why)
      out.back().e = s.e;
    else
      out.push_back(s);
  }
  return out;
}

QList<Lane> lanesFromTimeline(const json& body, const QStringList& cameras, qint64 from_us, qint64 until_us, QDate day,
                              const QTimeZone& zone, const std::function<json(const QString&)>& camera_json) {
  QList<Lane> out;
  const json& list = field(body, "cameras");
  for (const QString& cam : cameras) {
    const json cj = camera_json ? camera_json(cam) : json();
    Lane lane{cam, {}, recordingModeLabel(cj, day), {}};
    if (list.is_array())
      for (const json& c : list)
        if (str(field(c, "id")) == cam) {
          lane.spans = laneSpans(c, from_us, until_us, dayPlan(cj, day), day, zone);
          break;
        }
    out.push_back(lane);
  }
  return out;
}

bool hasRecording(const QList<Lane>& lanes) {
  for (const Lane& l : lanes)
    for (const Span& s : l.spans)
      if (s.kind == SpanKind::Continuous || s.kind == SpanKind::Event) return true;
  return false;
}

}  // namespace nvr::client::screens::playback
