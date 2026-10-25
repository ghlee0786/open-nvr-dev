// 이벤트 검색 · 북마크 순수 계산 시험 — 기간 빠른 선택 · 요청 경로 · 응답 해석 · 요일 거름 · 선택 구간 · 북마크 거름
#include <QDateTime>
#include <QUrlQuery>
#include <gtest/gtest.h>

#include "screens/event_search/event_search_logic.h"

using namespace nvr::client;
using namespace nvr::client::screens::event_search;
using nlohmann::json;

namespace {

const QTimeZone kSeoul(QByteArrayLiteral("Asia/Seoul"));
const QDate kToday(2026, 10, 23);  // 금요일

qint64 at(QDate d, int h, int m, int s = 0) { return QDateTime(d, QTime(h, m, s), kSeoul).toMSecsSinceEpoch() * 1000; }

const qint64 kNow = at(kToday, 15, 0);

QUrlQuery queryOf(const QString& path) { return QUrlQuery(path.mid(path.indexOf('?') + 1)); }

}  // namespace

TEST(EventSearchLogic, PeriodWindow) {
  auto w = periodWindow(Period::Today, kNow, kSeoul);
  EXPECT_EQ(w.from_us, at(kToday, 0, 0));
  EXPECT_EQ(w.to_us, at(kToday.addDays(1), 0, 0));
  w = periodWindow(Period::Yesterday, kNow, kSeoul);
  EXPECT_EQ(w.from_us, at(kToday.addDays(-1), 0, 0));
  EXPECT_EQ(w.to_us, at(kToday, 0, 0));
  w = periodWindow(Period::Last7Days, kNow, kSeoul);
  EXPECT_EQ(w.from_us, at(QDate(2026, 10, 17), 0, 0));
  EXPECT_EQ(w.to_us, at(kToday.addDays(1), 0, 0));
  w = periodWindow(Period::ThisMonth, kNow, kSeoul);
  EXPECT_EQ(w.from_us, at(QDate(2026, 10, 1), 0, 0));
  EXPECT_EQ(w.to_us, at(kToday.addDays(1), 0, 0));
}

TEST(EventSearchLogic, EventsPath) {
  EventQuery q;
  q.from_us = at(kToday, 0, 0);
  q.to_us = at(kToday.addDays(1), 0, 0);
  QString path = eventsPath(q, kSeoul);
  EXPECT_TRUE(path.startsWith(QStringLiteral("/api/v1/events?")));
  QUrlQuery u = queryOf(path);
  EXPECT_EQ(u.queryItemValue("from").toLongLong(), q.from_us);
  EXPECT_EQ(u.queryItemValue("to").toLongLong(), q.to_us);
  EXPECT_EQ(u.queryItemValue("limit").toInt(), kPageSize);
  EXPECT_EQ(u.queryItemValue("tz_offset_min").toInt(), 540);
  for (const char* k : {"cameras", "types", "severity", "acked", "tod_from", "tod_to", "cursor"}) EXPECT_FALSE(u.hasQueryItem(k)) << k;

  q.cameras = {QStringLiteral("a"), QStringLiteral("b c")};
  q.types = {QStringLiteral("motion"), QStringLiteral("camera.clock_skew")};
  q.min_severity = 3;
  q.acked = Acked::Unacked;
  q.tod_from_s = 22 * 3600;
  q.tod_to_s = 6 * 3600;
  path = eventsPath(q, kSeoul, QStringLiteral("123:id"), 50);
  u = queryOf(path);
  EXPECT_EQ(u.queryItemValue("cameras", QUrl::FullyDecoded), QStringLiteral("a,b c"));
  EXPECT_EQ(u.queryItemValue("types"), QStringLiteral("motion,camera.clock_skew"));
  EXPECT_EQ(u.queryItemValue("severity"), QStringLiteral("3"));
  EXPECT_EQ(u.queryItemValue("acked"), QStringLiteral("false"));
  EXPECT_EQ(u.queryItemValue("tod_from", QUrl::FullyDecoded), QStringLiteral("22:00"));
  EXPECT_EQ(u.queryItemValue("tod_to", QUrl::FullyDecoded), QStringLiteral("06:00"));
  EXPECT_EQ(u.queryItemValue("cursor", QUrl::FullyDecoded), QStringLiteral("123:id"));
  EXPECT_EQ(u.queryItemValue("limit").toInt(), 50);
  q.acked = Acked::Acked;
  EXPECT_EQ(queryOf(eventsPath(q, kSeoul)).queryItemValue("acked"), QStringLiteral("true"));
}

TEST(EventSearchLogic, EventsFromJson) {
  const json body = {{"events",
                      json::array({{{"id", "e1"},
                                    {"camera_id", "a"},
                                    {"type", "motion"},
                                    {"severity", 2},
                                    {"start_us", 100},
                                    {"end_us", 200},
                                    {"source", "ingest"},
                                    {"acked_us", 300},
                                    {"acked_by", "kim"}},
                                   {{"id", "e2"}, {"camera_id", "b"}, {"start_us", 50}, {"data", {{"alarm_id", "AL-1"}}}},
                                   {{"camera_id", "c"}},  // id 없음
                                   "틀린 항목"})},
                     {"next_cursor", "50:e2"}};
  QString next;
  const auto list = eventsFromJson(body, &next);
  ASSERT_EQ(list.size(), 2);
  EXPECT_EQ(next, QStringLiteral("50:e2"));
  EXPECT_EQ(list[0].id, QStringLiteral("e1"));
  EXPECT_EQ(list[0].camera, QStringLiteral("a"));
  EXPECT_EQ(list[0].severity, 2);
  EXPECT_EQ(list[0].end_us, 200);
  EXPECT_TRUE(list[0].acked());
  EXPECT_EQ(list[0].acked_by, QStringLiteral("kim"));
  EXPECT_EQ(list[1].alarm, QStringLiteral("AL-1"));
  EXPECT_EQ(list[1].end_us, 50);  // 끝이 없으면 시작
  EXPECT_FALSE(list[1].acked());
  EXPECT_TRUE(eventsFromJson(json::array()).isEmpty());
}

// 요일은 시작 시각 기준 — 금 22:00 ~ 토 06:00 의 토요일 새벽은 금요일로 센다.
TEST(EventSearchLogic, DowFollowsStartOfOvernightRange) {
  EventQuery q;
  q.tod_from_s = 22 * 3600;
  q.tod_to_s = 6 * 3600;
  q.dow_mask = 1 << 4;  // 금
  EventItem ev;
  ev.start_us = at(kToday, 23, 0);  // 금 23:00
  EXPECT_TRUE(matchesDow(ev, q, kSeoul));
  ev.start_us = at(kToday.addDays(1), 2, 0);  // 토 02:00 → 금요일 밤
  EXPECT_TRUE(matchesDow(ev, q, kSeoul));
  ev.start_us = at(kToday.addDays(1), 23, 0);  // 토 23:00
  EXPECT_FALSE(matchesDow(ev, q, kSeoul));
  q.dow_mask = 0x7f;
  EXPECT_TRUE(matchesDow(ev, q, kSeoul));
}

TEST(EventSearchLogic, NamesAndSeverity) {
  EXPECT_EQ(eventTypeName(QStringLiteral("intrusion")), QStringLiteral("침입 감지"));
  EXPECT_EQ(eventTypeName(QStringLiteral("unknown.x")), QStringLiteral("unknown.x"));
  EXPECT_TRUE(knownEventTypes().contains(QStringLiteral("camera.clock_skew")));
  EXPECT_EQ(severitySymbol(3), QStringLiteral("◆"));
  EXPECT_EQ(severitySymbol(2), QStringLiteral("▲"));
  EXPECT_EQ(severitySymbol(0), QStringLiteral("●"));
  EXPECT_EQ(severityName(4), QStringLiteral("심각"));
}

TEST(EventSearchLogic, SelectionSpansAllWithClip) {
  EventItem a, b, c;
  a.camera = QStringLiteral("x");
  a.start_us = a.end_us = 100'000'000;
  b.camera = QStringLiteral("y");
  b.start_us = 50'000'000;
  b.end_us = 60'000'000;
  c.camera = QStringLiteral("x");
  c.start_us = c.end_us = 200'000'000;
  const Selection s = selectionOf({a, b, c});
  EXPECT_EQ(s.cameras, (QStringList{QStringLiteral("x"), QStringLiteral("y")}));
  EXPECT_EQ(s.start_us, 50'000'000 - kClipBeforeUs);
  EXPECT_EQ(s.end_us, 200'000'000 + kClipAfterUs);
}

TEST(EventSearchLogic, BookmarksAndFilters) {
  const qint64 day = 86400LL * 1'000'000;
  const json body = {{"bookmarks",
                      json::array({{{"id", "b1"}, {"camera", "a"}, {"at_us", kNow - day}, {"name", "주차장 사고"}},
                                   {{"id", "b2"},
                                    {"camera", "b"},
                                    {"at_us", kNow - 2 * day},
                                    {"end_us", kNow - 2 * day + 60'000'000},
                                    {"locked", true},
                                    {"lock_until_us", kNow + 3 * day},
                                    {"case_no", "2026-114"},
                                    {"request_id", "12"}},
                                   {{"id", "b3"}, {"at_us", kNow}, {"lock_until_us", kNow + 90 * day}},
                                   {{"id", "bad"}}})}};
  const auto list = bookmarksFromJson(body);
  ASSERT_EQ(list.size(), 3);
  EXPECT_FALSE(list[0].locked);
  EXPECT_EQ(list[0].end_us, list[0].at_us);
  EXPECT_TRUE(list[1].locked);
  EXPECT_TRUE(list[2].locked);  // locked 가 없으면 기한으로
  EXPECT_TRUE(dueSoon(list[1], kNow));
  EXPECT_FALSE(dueSoon(list[2], kNow));
  EXPECT_EQ(bookmarkStatus(list[0], kNow), QStringLiteral("□ 북마크만"));
  EXPECT_EQ(bookmarkStatus(list[1], kNow), QStringLiteral("■ 잠금 ▲ 기한 임박 ◆ 열람 요구"));

  auto count = [&](BookmarkFilter f, const QString& text = {}) {
    return std::count_if(list.begin(), list.end(), [&](const BookmarkItem& b) { return matches(b, f, text, kNow); });
  };
  EXPECT_EQ(count(BookmarkFilter::All), 3);
  EXPECT_EQ(count(BookmarkFilter::Locked), 2);
  EXPECT_EQ(count(BookmarkFilter::BookmarkOnly), 1);
  EXPECT_EQ(count(BookmarkFilter::DueSoon), 1);
  EXPECT_EQ(count(BookmarkFilter::Request), 1);
  EXPECT_EQ(count(BookmarkFilter::All, QStringLiteral("주차장")), 1);
  EXPECT_EQ(count(BookmarkFilter::All, QStringLiteral("2026-114")), 1);
  EXPECT_EQ(count(BookmarkFilter::Locked, QStringLiteral("주차장")), 0);
}

// 요일 인자(1 = 월) · facets 는 첫 묶음에만.
TEST(EventSearchLogic, DowParamAndFacetsPath) {
  EXPECT_EQ(dowParam(0x7f), QString());
  EXPECT_EQ(dowParam(0), QString());
  EXPECT_EQ(dowParam(0b0011111), QStringLiteral("1-5"));
  EXPECT_EQ(dowParam(0b1101111), QStringLiteral("1-4,6,7"));
  EXPECT_EQ(dowParam(0b0010101), QStringLiteral("1,3,5"));
  EventQuery q;
  q.from_us = at(kToday, 0, 0);
  q.to_us = at(kToday.addDays(1), 0, 0);
  q.dow_mask = 0b0011111;
  q.facets = true;
  QUrlQuery u = queryOf(eventsPath(q, kSeoul));
  EXPECT_EQ(u.queryItemValue("dow"), QStringLiteral("1-5"));
  EXPECT_EQ(u.queryItemValue("facets"), QStringLiteral("hour,type"));
  u = queryOf(eventsPath(q, kSeoul, QStringLiteral("c1")));
  EXPECT_FALSE(u.hasQueryItem("facets"));
}

// facets · total · excluded_cameras — 숫자형 · {count, severity} 둘 다 받는다. 24칸이 아니면 분포 없음.
TEST(EventSearchLogic, FacetsFromJson) {
  json hours = json::array();
  for (int h = 0; h < 24; ++h) hours.push_back(h * 2);
  const json body = {{"total", 1284},
                     {"excluded_cameras", 2},
                     {"facets", {{"hour", hours}, {"type", {{"motion", 384}, {"intrusion", {{"count", 212}, {"severity", 3}}}}}}}};
  const EventFacets f = facetsFromJson(body);
  EXPECT_TRUE(f.hasHour());
  EXPECT_EQ(f.hour[3], 6);
  EXPECT_EQ(f.total, 1284);
  EXPECT_EQ(f.excluded_cameras, 2);
  EXPECT_EQ(f.type_count.value("motion"), 384);
  EXPECT_EQ(f.type_count.value("intrusion"), 212);
  EXPECT_EQ(f.type_severity.value("intrusion"), 3);
  EXPECT_FALSE(f.type_severity.contains("motion"));
  const EventFacets none = facetsFromJson({{"events", json::array()}, {"facets", {{"hour", json::array({1, 2})}}}});
  EXPECT_FALSE(none.hasHour());
  EXPECT_EQ(none.total, -1);
  EXPECT_EQ(defaultTypeSeverity("intrusion"), 3);
  EXPECT_EQ(defaultTypeSeverity("모름"), 1);
}

// 열람 요구 단계 · 잠금 해제를 막는 것 · 기한 지남 거름 · 남은 날.
TEST(EventSearchLogic, RequestStepsAndUnlockBlocker) {
  EXPECT_EQ(requestSteps().size(), 6);
  EXPECT_EQ(requestStepIndex("received"), 0);
  EXPECT_EQ(requestStepIndex("approval"), 4);
  EXPECT_EQ(requestStepIndex("provide"), 5);
  EXPECT_EQ(requestStepIndex("closed"), 6);
  EXPECT_EQ(requestStepIndex(""), -1);
  BookmarkItem b;
  b.locked = true;
  b.lock_until_us = kNow - 1;
  EXPECT_TRUE(lockExpired(b, kNow));
  EXPECT_TRUE(matches(b, BookmarkFilter::Expired, {}, kNow));
  b.lock_until_us = kNow + 86400LL * 1'000'000 * 3 + 1;
  EXPECT_FALSE(matches(b, BookmarkFilter::Expired, {}, kNow));
  EXPECT_EQ(daysLeft(b.lock_until_us, kNow), 4);
  EXPECT_EQ(unlockBlocker(b), QString());
  b.pending_export = "EX-1";
  EXPECT_EQ(unlockBlocker(b), QStringLiteral("결재 대기 반출 EX-1"));
  b.request = "12";
  b.request_step = "approval";
  EXPECT_EQ(unlockBlocker(b), QStringLiteral("열린 열람 요구 #12"));
  b.request_step = "closed";
  b.pending_export.clear();
  EXPECT_EQ(unlockBlocker(b), QString());  // 종결된 요구는 막지 않는다
}