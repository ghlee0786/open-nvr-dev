// 재생 화면 순수 계산 시험 — 배속 단계 · 표기 · 배지 · J/L · 시각 직접 입력 · 하루 구간 · 달력 · 이벤트 이동 · 북마크 응답
#include <QDateTime>
#include <gtest/gtest.h>

#include "screens/playback/playback_logic.h"

using namespace nvr::client;
using namespace nvr::client::screens::playback;
using nlohmann::json;

namespace {

const QTimeZone kSeoul(QByteArrayLiteral("Asia/Seoul"));

qint64 at(QDate d, int h, int m, int s = 0, int ms = 0) {
  return QDateTime(d, QTime(h, m, s, ms), kSeoul).toMSecsSinceEpoch() * 1000;
}

const QDate kDay(2026, 10, 23);

}  // namespace

TEST(PlaybackLogic, SpeedSteps) {
  EXPECT_EQ(speedSteps(), (QList<double>{-8, -4, -1, 0.1, 0.5, 1, 2, 4, 6, 8, 16, 32}));  // 캔버스 S4-09 12개
  EXPECT_EQ(speedLabel(-8), QStringLiteral("◀8×"));
  EXPECT_EQ(speedLabel(0.1), QStringLiteral("0.1×"));
  EXPECT_EQ(speedLabel(0.25), QStringLiteral("0.25×"));
  EXPECT_EQ(speedLabel(32), QStringLiteral("32×"));
}

TEST(PlaybackLogic, ModeBadge) {
  EXPECT_EQ(modeBadge(1), QStringLiteral("전체 프레임"));
  EXPECT_EQ(modeBadge(4), QStringLiteral("전체 프레임"));
  EXPECT_EQ(modeBadge(0.25), QStringLiteral("슬로 모션"));
  EXPECT_EQ(modeBadge(6), QStringLiteral("I-frame 전용 · 최대 15장/초"));
  EXPECT_EQ(modeBadge(32), QStringLiteral("I-frame 전용 · 최대 15장/초"));
  EXPECT_EQ(modeBadge(-1), QStringLiteral("역재생 · I-frame"));
  EXPECT_FALSE(keyframeOnly(4));
  EXPECT_TRUE(keyframeOnly(6));
  EXPECT_TRUE(keyframeOnly(-1));
}

TEST(PlaybackLogic, BracketAndJkl) {
  EXPECT_EQ(speedUp(1), 2);
  EXPECT_EQ(speedUp(32), 32);
  EXPECT_EQ(speedDown(0.1), -1);
  EXPECT_EQ(speedDown(-8), -8);
  EXPECT_EQ(speedDown(0.5), 0.1);
  EXPECT_EQ(speedUp(3), 4);    // 단추에 없는 값 — 다음 단추
  EXPECT_EQ(speedDown(3), 2);  // 그 아래 단추
  // L: 멈춤 · 역방향이면 1×, 재생 중이면 한 단계씩
  EXPECT_EQ(jklForward(1, false), 1);
  EXPECT_EQ(jklForward(-4, true), 1);
  EXPECT_EQ(jklForward(0.25, true), 1);
  EXPECT_EQ(jklForward(1, true), 2);
  EXPECT_EQ(jklForward(4, true), 6);
  EXPECT_EQ(jklForward(32, true), 32);
  // J: 정방향이면 ◀1×, 역재생 중이면 ◀4 → ◀8
  EXPECT_EQ(jklReverse(2, true), -1);
  EXPECT_EQ(jklReverse(-1, true), -4);
  EXPECT_EQ(jklReverse(-4, true), -8);
  EXPECT_EQ(jklReverse(-8, true), -8);
  EXPECT_EQ(jklReverse(-4, false), -1);
}

TEST(PlaybackLogic, GotoTime) {
  const qint64 now = at(kDay, 15, 0);
  const QDate picked(2026, 10, 20);
  EXPECT_EQ(parseGotoTime(QStringLiteral("14:30"), now, picked, kSeoul), at(picked, 14, 30));
  EXPECT_EQ(parseGotoTime(QStringLiteral("14:30:05"), now, picked, kSeoul), at(picked, 14, 30, 5));
  EXPECT_EQ(parseGotoTime(QStringLiteral("14:30:05.25"), now, picked, kSeoul), at(picked, 14, 30, 5, 250));
  EXPECT_EQ(parseGotoTime(QStringLiteral("어제 14:30"), now, picked, kSeoul), at(kDay.addDays(-1), 14, 30));
  EXPECT_EQ(parseGotoTime(QStringLiteral(" 오늘  09:05 "), now, picked, kSeoul), at(kDay, 9, 5));
  EXPECT_EQ(parseGotoTime(QStringLiteral("그제 23:59:59"), now, picked, kSeoul), at(kDay.addDays(-2), 23, 59, 59));
  EXPECT_EQ(parseGotoTime(QStringLiteral("2026-10-01 08:00"), now, picked, kSeoul), at(QDate(2026, 10, 1), 8, 0));
  EXPECT_EQ(parseGotoTime(QStringLiteral("-15m"), now, picked, kSeoul), now - 15LL * 60 * 1'000'000);
  EXPECT_EQ(parseGotoTime(QStringLiteral("+30s"), now, picked, kSeoul), now + 30LL * 1'000'000);
  EXPECT_EQ(parseGotoTime(QStringLiteral("-1h30m"), now, picked, kSeoul), now - 90LL * 60 * 1'000'000);
  EXPECT_EQ(parseGotoTime(QStringLiteral("-1d"), now, picked, kSeoul), now - 86400LL * 1'000'000);
  for (const char* bad : {"", "25:00", "14:61", "내일 10:00", "abc", "-15x", "2026-13-01 10:00"})
    EXPECT_FALSE(parseGotoTime(QString::fromUtf8(bad), now, picked, kSeoul).has_value()) << bad;
}

TEST(PlaybackLogic, DayWindow) {
  const auto w = dayWindow(kDay, kSeoul);
  EXPECT_EQ(w.from_us, at(kDay, 0, 0));
  EXPECT_EQ(w.span(), 86400LL * 1'000'000);
  EXPECT_EQ(dayOf(w.from_us, kSeoul), kDay);
  EXPECT_EQ(dayOf(w.to_us - 1, kSeoul), kDay);
  EXPECT_EQ(dayOf(w.to_us, kSeoul), kDay.addDays(1));
}

TEST(PlaybackLogic, Calendar) {
  const json body{{"days",
                   {{"2026-10-01", {{"rec", true}, {"events", 3}}},
                    {"2026-10-02", {{"rec", false}, {"events", 0}}},
                    {"bad", {{"rec", true}}},
                    {"2026-10-03", "x"}}}};
  auto days = calendarDays(body);
  ASSERT_EQ(days.size(), 2);
  EXPECT_TRUE(days[QDate(2026, 10, 1)].rec);
  EXPECT_EQ(days[QDate(2026, 10, 1)].events, 3);
  EXPECT_FALSE(days[QDate(2026, 10, 2)].rec);
  EXPECT_TRUE(calendarDays(json::array()).isEmpty());

  QMap<QDate, CalendarDay> other;
  other[QDate(2026, 10, 1)] = {false, 2};
  other[QDate(2026, 10, 2)] = {true, 1};
  mergeCalendar(days, other);
  EXPECT_TRUE(days[QDate(2026, 10, 1)].rec);
  EXPECT_EQ(days[QDate(2026, 10, 1)].events, 5);
  EXPECT_TRUE(days[QDate(2026, 10, 2)].rec);
}

TEST(PlaybackLogic, EventTarget) {
  const qint64 s = 1'000'000;
  QList<timeline::Flag> flags;
  for (qint64 t : {100 * s, 200 * s, 300 * s}) flags.push_back({t, QStringLiteral("motion"), QStringLiteral("info"), {}, {}});
  EXPECT_EQ(eventTarget(flags, 0, true), 95 * s);
  EXPECT_EQ(eventTarget(flags, 95 * s, true), 195 * s);  // 방금 이동한 이벤트는 건너뛴다
  EXPECT_EQ(eventTarget(flags, 195 * s, false), 95 * s);
  EXPECT_EQ(eventTarget(flags, 250 * s, false), 195 * s);
  EXPECT_FALSE(eventTarget(flags, 295 * s, true).has_value());
  EXPECT_FALSE(eventTarget(flags, 95 * s, false).has_value());
  EXPECT_FALSE(eventTarget({}, 0, true).has_value());
}

TEST(PlaybackLogic, Bookmarks) {
  const json body{{"bookmarks",
                   {{{"camera", "a"}, {"at_us", 10}, {"name", "문 열림"}},
                    {{"camera", "b"}, {"at_us", 20}, {"end_us", 30}},
                    {{"camera", "a"}, {"name", "시각 없음"}},
                    {{"camera", "z"}, {"at_us", 40}}}}};
  const auto list = bookmarksFromJson(body, {QStringLiteral("a"), QStringLiteral("b")});
  ASSERT_EQ(list.size(), 2);
  EXPECT_EQ(list[0].s, 10);
  EXPECT_EQ(list[0].e, 10);
  EXPECT_EQ(list[0].name, QStringLiteral("문 열림"));
  EXPECT_EQ(list[1].s, 20);
  EXPECT_EQ(list[1].e, 30);
  EXPECT_EQ(bookmarksFromJson(body, {}).size(), 3);
  EXPECT_TRUE(bookmarksFromJson(json{{"x", 1}}, {}).isEmpty());
}

// 달력 응답의 allowed · purged(계약 GET /recordings/calendar) — 지워진 날 · 범위 밖은 고를 수 없다. 합칠 때는 한 카메라라도
// 고를 수 있으면 고를 수 있다.
TEST(PlaybackLogic, CalendarAllowedPurged) {
  const json a{{"days",
                {{"2026-10-01", {{"rec", false}, {"events", 0}, {"purged", true}}},
                 {"2026-10-20", {{"rec", true}, {"events", 1}, {"allowed", false}}},
                 {"2026-10-21", {{"rec", true}, {"events", 2}}}}}};
  auto days = calendarDays(a);
  EXPECT_TRUE(days[QDate(2026, 10, 1)].purged);
  EXPECT_FALSE(days[QDate(2026, 10, 1)].pickable());
  EXPECT_FALSE(days[QDate(2026, 10, 20)].allowed);
  EXPECT_FALSE(days[QDate(2026, 10, 20)].pickable());
  EXPECT_TRUE(days[QDate(2026, 10, 21)].pickable());
  const json b{{"days", {{"2026-10-01", {{"rec", true}, {"events", 3}, {"purged", false}}},
                         {"2026-10-20", {{"rec", true}, {"events", 1}, {"allowed", false}}}}}};
  mergeCalendar(days, calendarDays(b));
  EXPECT_FALSE(days[QDate(2026, 10, 1)].purged);  // 다른 카메라는 남아 있다
  EXPECT_TRUE(days[QDate(2026, 10, 1)].pickable());
  EXPECT_FALSE(days[QDate(2026, 10, 20)].pickable());  // 둘 다 범위 밖
  EXPECT_EQ(days[QDate(2026, 10, 20)].events, 2);
}

// S4-14 카드 글 · 필터 칩
TEST(PlaybackLogic, EventTypesAndFilter) {
  EXPECT_EQ(eventTypeLabel(QStringLiteral("motion")), QStringLiteral("모션 감지"));
  EXPECT_EQ(eventTypeLabel(QStringLiteral("intrusion")), QStringLiteral("침입 감지"));
  EXPECT_EQ(eventTypeLabel(QStringLiteral("line_crossing")), QStringLiteral("라인 통과"));
  EXPECT_EQ(eventTypeLabel(QStringLiteral("io")), QStringLiteral("IO 입력"));
  EXPECT_EQ(eventTypeLabel(QStringLiteral("custom")), QStringLiteral("custom"));
  EXPECT_TRUE(passesFilter(QStringLiteral("io"), EventFilter::All));
  EXPECT_TRUE(passesFilter(QStringLiteral("motion"), EventFilter::Motion));
  EXPECT_FALSE(passesFilter(QStringLiteral("motion"), EventFilter::Intrusion));
  EXPECT_TRUE(passesFilter(QStringLiteral("line_crossing"), EventFilter::Line));
  EXPECT_FALSE(passesFilter(QStringLiteral("io"), EventFilter::Line));
}

// 서버가 실제로 싣는 type 이름 그대로 나눈다(부분 일치 금지) — 타임라인 events[] 의 type 은 이벤트 저장소 그대로
// (nvr-server playback/routes.cpp:107). PullPoint eventKind = motion · input · relay · other(onvif/pullpoint.cpp:77-80),
// camera.offline(ingest/camera_session_manager.cpp:641), storage.volume_offline(record/volume_marker.cpp:52),
// 규칙 트리거 camera.line · camera.io 등(api/routes_event_rules.cpp:27-32).
TEST(PlaybackLogic, EventTypesExactServerNames) {
  // 'line' 을 품었지만 라인 통과가 아니다
  EXPECT_EQ(eventTypeLabel(QStringLiteral("camera.offline")), QStringLiteral("연결 끊김"));
  EXPECT_EQ(eventTypeLabel(QStringLiteral("storage.volume_offline")), QStringLiteral("storage.volume_offline"));
  EXPECT_FALSE(passesFilter(QStringLiteral("camera.offline"), EventFilter::Line));
  EXPECT_FALSE(passesFilter(QStringLiteral("storage.volume_offline"), EventFilter::Line));
  EXPECT_TRUE(passesFilter(QStringLiteral("camera.line"), EventFilter::Line));
  EXPECT_EQ(eventTypeLabel(QStringLiteral("camera.line")), QStringLiteral("라인 통과"));
  // PullPoint 의 DigitalInput = input → IO
  EXPECT_EQ(eventTypeLabel(QStringLiteral("input")), QStringLiteral("IO 입력"));
  EXPECT_EQ(eventTypeLabel(QStringLiteral("camera.io")), QStringLiteral("IO 입력"));
  EXPECT_EQ(eventTypeLabel(QStringLiteral("camera.motion")), QStringLiteral("모션 감지"));
  EXPECT_TRUE(passesFilter(QStringLiteral("camera.motion"), EventFilter::Motion));
  EXPECT_EQ(eventTypeLabel(QStringLiteral("camera.intrusion")), QStringLiteral("침입 감지"));
  EXPECT_EQ(eventTypeLabel(QStringLiteral("camera.tamper")), QStringLiteral("영상 가림"));
  // 모르는 type 은 이름 그대로, 다른 필터에도 걸리지 않는다
  EXPECT_EQ(eventTypeLabel(QStringLiteral("relay")), QStringLiteral("relay"));
  EXPECT_EQ(eventTypeLabel(QStringLiteral("recording.gap")), QStringLiteral("recording.gap"));
  EXPECT_FALSE(passesFilter(QStringLiteral("recording.integrity"), EventFilter::Motion));
  EXPECT_FALSE(passesFilter(QStringLiteral("motion_extra"), EventFilter::Motion));
}

// S4-13 세그먼트 정보 — 카메라 JSON 의 녹화 설정 · 녹화 프로파일
TEST(PlaybackLogic, SegmentInfo) {
  const json cam{{"record_profile", "main"},
                 {"media_profiles", {{{"token", "sub"}, {"fps", 15}, {"gov", 60}}, {{"token", "main"}, {"fps", 30}, {"gov", 30}}}},
                 {"recording", {{"segment_seconds", 4}, {"cipher_suite", "ARIA256-GCM"}}}};
  EXPECT_EQ(segmentInfo(cam), QStringLiteral("세그먼트 4초 · GOP 1초 · ARIA-256-GCM"));
  EXPECT_EQ(segmentInfo(json::object()), QStringLiteral("세그먼트 — · GOP — · —"));
  EXPECT_EQ(cipherLabel(QStringLiteral("AES256-GCM")), QStringLiteral("AES-256-GCM"));
}