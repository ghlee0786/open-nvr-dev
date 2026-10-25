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
  EXPECT_EQ(speedSteps(), (QList<double>{-8, -4, -1, 0.1, 0.25, 0.5, 1, 2, 4, 6, 8, 16, 32}));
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
  EXPECT_EQ(speedDown(0.5), 0.25);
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
