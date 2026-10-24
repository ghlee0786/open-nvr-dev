#include "screens/event_search/event_search_logic.h"

#include <algorithm>
#include <map>

#include <QDateTime>
#include <QUrl>

#include "common/json_util.h"

namespace nvr::client::screens::event_search {

using nlohmann::json;

namespace {

QString jstr(const json& j, const char* key) {
  auto it = j.find(key);
  return it != j.end() && it->is_string() ? qs(it->get<std::string>()) : QString();
}

qint64 ji64(const json& j, const char* key) {
  auto it = j.find(key);
  return it != j.end() && it->is_number() ? it->get<qint64>() : 0;
}

qint64 startOfDay(QDate d, const QTimeZone& zone) { return QDateTime(d, QTime(0, 0), zone).toMSecsSinceEpoch() * 1000; }

QDateTime local(qint64 utc_us, const QTimeZone& zone) {
  return QDateTime::fromMSecsSinceEpoch(utc_us / 1000, zone);
}

QString encode(const QString& s) { return QString::fromLatin1(QUrl::toPercentEncoding(s)); }

QString hhmm(int secs) {
  return QStringLiteral("%1:%2").arg(secs / 3600, 2, 10, QLatin1Char('0')).arg(secs / 60 % 60, 2, 10, QLatin1Char('0'));
}

}  // namespace

timeline::Window periodWindow(Period period, qint64 now_us, const QTimeZone& zone) {
  const QDate today = local(now_us, zone).date();
  switch (period) {
    case Period::Yesterday:
      return {startOfDay(today.addDays(-1), zone), startOfDay(today, zone)};
    case Period::Last7Days:
      return {startOfDay(today.addDays(-6), zone), startOfDay(today.addDays(1), zone)};
    case Period::ThisMonth:
      return {startOfDay(QDate(today.year(), today.month(), 1), zone), startOfDay(today.addDays(1), zone)};
    case Period::Today:
    case Period::Custom:
      break;
  }
  return {startOfDay(today, zone), startOfDay(today.addDays(1), zone)};
}

QString eventsPath(const EventQuery& q, const QTimeZone& zone, const QString& cursor, int limit) {
  const int tz_min = local(q.from_us, zone).offsetFromUtc() / 60;
  QString path = QStringLiteral("/api/v1/events?from=%1&to=%2&limit=%3&tz_offset_min=%4")
                     .arg(q.from_us)
                     .arg(q.to_us)
                     .arg(limit)
                     .arg(tz_min);
  auto list = [](const QStringList& v) {
    QStringList enc;
    for (const QString& s : v) enc << encode(s);
    return enc.join(QLatin1Char(','));
  };
  if (!q.cameras.isEmpty()) path += QStringLiteral("&cameras=") + list(q.cameras);
  if (!q.types.isEmpty()) path += QStringLiteral("&types=") + list(q.types);
  if (q.min_severity > 0) path += QStringLiteral("&severity=%1").arg(q.min_severity);
  if (q.acked != Acked::Any) path += q.acked == Acked::Acked ? QStringLiteral("&acked=true") : QStringLiteral("&acked=false");
  if (q.tod_from_s) path += QStringLiteral("&tod_from=") + hhmm(*q.tod_from_s);
  if (q.tod_to_s) path += QStringLiteral("&tod_to=") + hhmm(*q.tod_to_s);
  if (!cursor.isEmpty()) path += QStringLiteral("&cursor=") + encode(cursor);
  return path;
}

QList<EventItem> eventsFromJson(const json& body, QString* next_cursor) {
  QList<EventItem> out;
  if (next_cursor) next_cursor->clear();
  if (!body.is_object()) return out;
  if (next_cursor) *next_cursor = jstr(body, "next_cursor");
  auto list = body.find("events");
  if (list == body.end() || !list->is_array()) return out;
  for (const json& j : *list) {
    if (!j.is_object()) continue;
    EventItem ev;
    ev.id = jstr(j, "id");
    ev.camera = jstr(j, "camera_id");
    if (ev.id.isEmpty() || ev.camera.isEmpty()) continue;
    ev.type = jstr(j, "type");
    ev.source = jstr(j, "source");
    ev.severity = static_cast<int>(ji64(j, "severity"));
    ev.start_us = ji64(j, "start_us");
    ev.end_us = std::max(ji64(j, "end_us"), ev.start_us);
    ev.acked_us = ji64(j, "acked_us");
    ev.acked_by = jstr(j, "acked_by");
    if (auto d = j.find("data"); d != j.end() && d->is_object()) ev.alarm = jstr(*d, "alarm_id");
    if (ev.alarm.isEmpty()) ev.alarm = jstr(j, "alarm_id");
    out.push_back(ev);
  }
  return out;
}

bool matchesDow(const EventItem& ev, const EventQuery& q, const QTimeZone& zone) {
  if ((q.dow_mask & 0x7f) == 0x7f) return true;
  const QDateTime t = local(ev.start_us, zone);
  QDate day = t.date();
  // 22:00~06:00 처럼 자정을 넘기는 시각대의 새벽 쪽은 시작한 날(앞 날)의 요일로 센다
  if (q.tod_from_s && q.tod_to_s && *q.tod_to_s < *q.tod_from_s && t.time().msecsSinceStartOfDay() / 1000 < *q.tod_to_s)
    day = day.addDays(-1);
  return q.dow_mask & (1 << (day.dayOfWeek() - 1));
}

QString eventTypeName(const QString& type) {
  static const std::map<QString, QString> names = {
      {QStringLiteral("intrusion"), QStringLiteral("침입 감지")},
      {QStringLiteral("line_crossing"), QStringLiteral("라인 통과")},
      {QStringLiteral("motion"), QStringLiteral("모션 감지")},
      {QStringLiteral("tamper"), QStringLiteral("탬퍼링")},
      {QStringLiteral("io"), QStringLiteral("IO 입력")},
      {QStringLiteral("camera.offline"), QStringLiteral("연결 끊김")},
      {QStringLiteral("camera.online"), QStringLiteral("연결 복구")},
      {QStringLiteral("camera.auth_failed"), QStringLiteral("카메라 인증 실패")},
      {QStringLiteral("camera.clock_skew"), QStringLiteral("카메라 시각 어긋남")},
  };
  auto it = names.find(type);
  return it != names.end() ? it->second : type;
}

const QStringList& knownEventTypes() {
  // 앞 다섯은 카메라 분석 이벤트, camera.* 는 서버 수집기가 내는 시스템 이벤트
  static const QStringList types = {QStringLiteral("intrusion"),      QStringLiteral("line_crossing"),
                                    QStringLiteral("motion"),         QStringLiteral("tamper"),
                                    QStringLiteral("io"),             QStringLiteral("camera.offline"),
                                    QStringLiteral("camera.online"),  QStringLiteral("camera.auth_failed"),
                                    QStringLiteral("camera.clock_skew")};
  return types;
}

QString severitySymbol(int severity) {
  return severity >= 3 ? QStringLiteral("◆") : severity == 2 ? QStringLiteral("▲") : QStringLiteral("●");
}

QString severityName(int severity) {
  return severity >= 3 ? QStringLiteral("심각") : severity == 2 ? QStringLiteral("높음") : QStringLiteral("보통");
}

Selection selectionOf(const QList<EventItem>& items) {
  Selection s;
  for (const EventItem& ev : items) {
    if (!s.cameras.contains(ev.camera)) s.cameras << ev.camera;
    const qint64 b = ev.start_us - kClipBeforeUs, e = std::max(ev.end_us, ev.start_us) + kClipAfterUs;
    s.start_us = s.start_us == 0 ? b : std::min(s.start_us, b);
    s.end_us = std::max(s.end_us, e);
  }
  return s;
}

QList<BookmarkItem> bookmarksFromJson(const json& body) {
  QList<BookmarkItem> out;
  if (!body.is_object()) return out;
  auto list = body.find("bookmarks");
  if (list == body.end() || !list->is_array()) return out;
  for (const json& j : *list) {
    if (!j.is_object()) continue;
    BookmarkItem b;
    b.id = jstr(j, "id");
    b.at_us = ji64(j, "at_us");
    if (b.id.isEmpty() || b.at_us <= 0) continue;
    b.camera = jstr(j, "camera");
    b.name = jstr(j, "name");
    b.end_us = std::max(ji64(j, "end_us"), b.at_us);
    b.lock_until_us = ji64(j, "lock_until_us");
    b.locked = j.contains("locked") && j["locked"].is_boolean() ? j["locked"].get<bool>() : b.lock_until_us > 0;
    b.case_no = jstr(j, "case_no");
    b.owner = jstr(j, "owner");
    b.node = jstr(j, "node");
    b.memo = jstr(j, "memo");
    b.request = jstr(j, "request_id");
    b.size_bytes = ji64(j, "size_bytes");
    out.push_back(b);
  }
  return out;
}

bool dueSoon(const BookmarkItem& b, qint64 now_us) {
  return b.locked && b.lock_until_us > 0 && b.lock_until_us - now_us <= kDueSoonUs;
}

bool matches(const BookmarkItem& b, BookmarkFilter filter, const QString& text, qint64 now_us) {
  switch (filter) {
    case BookmarkFilter::Locked:
      if (!b.locked) return false;
      break;
    case BookmarkFilter::BookmarkOnly:
      if (b.locked) return false;
      break;
    case BookmarkFilter::DueSoon:
      if (!dueSoon(b, now_us)) return false;
      break;
    case BookmarkFilter::Request:
      if (b.request.isEmpty()) return false;
      break;
    case BookmarkFilter::All:
      break;
  }
  const QString t = text.trimmed();
  return t.isEmpty() || b.name.contains(t, Qt::CaseInsensitive) || b.case_no.contains(t, Qt::CaseInsensitive);
}

QString bookmarkStatus(const BookmarkItem& b, qint64 now_us) {
  QString s = b.locked ? QStringLiteral("■ 잠금") : QStringLiteral("□ 북마크만");
  if (dueSoon(b, now_us)) s += QStringLiteral(" ▲ 기한 임박");
  if (!b.request.isEmpty()) s += QStringLiteral(" ◆ 열람 요구");
  return s;
}

}  // namespace nvr::client::screens::event_search
