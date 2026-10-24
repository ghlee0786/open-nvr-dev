#pragma once
// 재생 화면의 순수 계산 — 배속 단계 · 표기 · 재생 모드 배지 · 시각 직접 입력 · 하루 구간 · 달력 응답 · 이벤트 이동.
// 위젯 없이 시험한다. 시각은 모두 UTC μs(qint64), 날짜 · 시각 표기는 보는 PC 의 표준시(zone).
#include <optional>

#include <QDate>
#include <QList>
#include <QMap>
#include <QString>
#include <QTimeZone>
#include <nlohmann/json.hpp>

#include "timeline/timeline_model.h"

namespace nvr::client::screens::playback {

// 배속 단추 순서(왼쪽 → 오른쪽). 음수 = 역방향.
const QList<double>& speedSteps();
// "◀8×" · "0.25×" · "1×"
QString speedLabel(double speed);
// 재생 모드 배지: 역재생 · I-frame / I-frame 전용 · 최대 15장/초(6배속 이상) / 슬로 모션 / 전체 프레임
QString modeBadge(double speed);
// 6배속 이상과 역재생은 I-frame 만 보인다(배지 색을 바꾼다)
bool keyframeOnly(double speed);

// [ ] — 단추 순서에서 한 칸 내림 · 올림(끝이면 그대로)
double speedDown(double speed);
double speedUp(double speed);
// L · J — 같은 방향으로 재생 중이면 그 방향으로 한 단계 빠르게, 아니면 1× · ◀1× 부터
double jklForward(double speed, bool playing);
double jklReverse(double speed, bool playing);

// 시각 직접 입력. 알아듣는 것:
//   "14:30" · "14:30:05" · "14:30:05.250"(고른 날 day 의 그 시각) · "어제 14:30" · "오늘 …" · "그제 …"
//   · "2026-10-23 14:30[:05]" · "-15m" · "+30s" · "-2h" · "-1d"(지금 now_us 에서 앞뒤로)
// 모르면 nullopt.
std::optional<qint64> parseGotoTime(const QString& text, qint64 now_us, QDate day, const QTimeZone& zone);

// zone 의 그날 0시 ~ 다음 날 0시 [from, to)
timeline::Window dayWindow(QDate day, const QTimeZone& zone);
// utc_us 가 zone 에서 어느 날인가
QDate dayOf(qint64 utc_us, const QTimeZone& zone);

// GET /recordings/calendar 응답의 하루
struct CalendarDay {
  bool rec = false;
  int events = 0;
};
// {"days":{"2026-10-01":{"rec":true,"events":3},…}} → 날짜 → 값. 모양이 틀린 항목은 뺀다.
QMap<QDate, CalendarDay> calendarDays(const nlohmann::json& body);
// 여러 카메라의 달력을 합친다(하나라도 녹화가 있으면 녹화 · 이벤트 수는 더한다).
void mergeCalendar(QMap<QDate, CalendarDay>& into, const QMap<QDate, CalendarDay>& from);

// 깃발로 이동할 때 이벤트 시각보다 이만큼 앞에서 재생한다
inline constexpr qint64 kEventLeadUs = 5'000'000;
// 지금 위치 pos_us 기준 다음(next) · 이전 이벤트의 이동 목표(이벤트 시각 − 5초). 없으면 nullopt.
// 방금 그 이벤트로 이동한 경우(pos ≈ 목표)는 같은 이벤트를 다시 고르지 않는다.
std::optional<qint64> eventTarget(const QList<timeline::Flag>& flags, qint64 pos_us, bool next);

// 북마크 목록 응답 {"bookmarks":[{"camera","at_us","end_us"?,"name"?}]} → 타임라인 북마크(cameras 에 든 것만, 비면 전부)
QList<timeline::Bookmark> bookmarksFromJson(const nlohmann::json& body, const QStringList& cameras);

}  // namespace nvr::client::screens::playback
