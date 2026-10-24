#pragma once
// 이벤트 검색 · 북마크 화면의 순수 계산 — 기간 빠른 선택 · 검색 요청 경로 · 응답 해석 · 요일 거름 · 선택 구간.
// 위젯 없이 시험한다. 시각은 모두 UTC μs(qint64), 날짜 · 시각대는 보는 PC 의 표준시(zone).
#include <optional>

#include <QList>
#include <QString>
#include <QStringList>
#include <QTimeZone>
#include <nlohmann/json.hpp>

#include "timeline/timeline_model.h"

namespace nvr::client::screens::event_search {

enum class Period { Today, Yesterday, Last7Days, ThisMonth, Custom };

// 빠른 선택의 [from, to). 최근 7일 = 6일 전 0시 ~ 내일 0시(오늘 포함 7일). Custom 이면 오늘과 같다.
timeline::Window periodWindow(Period period, qint64 now_us, const QTimeZone& zone);

// 확인 상태 거름
enum class Acked { Any, Unacked, Acked };

// 이벤트 검색 조건 — GET /api/v1/events 의 인자
struct EventQuery {
  qint64 from_us = 0, to_us = 0;
  QStringList cameras;     // 비면 권한 있는 전부
  QStringList types;       // 비면 전부
  int min_severity = 0;    // 0 = 거르지 않음 · 2 = 주의 이상 · 3 = 심각만
  Acked acked = Acked::Any;
  std::optional<int> tod_from_s, tod_to_s;  // 매일 시각대(하루 중 초). 끝 < 시작이면 자정을 넘긴다.
  int dow_mask = 0x7f;     // 요일(bit0 = 월 … bit6 = 일). 서버 인자가 없어 받은 뒤 거른다.
};

// 한 번에 받는 수(서버 한도 1000)
inline constexpr int kPageSize = 200;

// "/api/v1/events?from=…&to=…&limit=…&tz_offset_min=…[&cameras=…][&types=…][&severity=…][&acked=…][&tod_from=…][&tod_to=…][&cursor=…]"
// tz_offset_min 은 zone 의 from 시각 기준 오프셋(서버가 매일 시각대를 현지 시각으로 본다).
QString eventsPath(const EventQuery& q, const QTimeZone& zone, const QString& cursor = {}, int limit = kPageSize);

struct EventItem {
  QString id, camera, type, source, acked_by;
  QString alarm;  // 연결된 알람 id(data.alarm_id). 있으면 확인에 조치 메모가 필요하다.
  int severity = 0;
  qint64 start_us = 0, end_us = 0, acked_us = 0;
  bool acked() const { return acked_us > 0; }
};

// {"events":[…], "next_cursor":"…"} → 항목 · 다음 커서. id · camera_id 가 없는 항목은 뺀다.
QList<EventItem> eventsFromJson(const nlohmann::json& body, QString* next_cursor = nullptr);

// 요일 거름(시각대가 자정을 넘기면 다음 날 새벽은 앞 날의 요일로 본다 — "요일은 시작 시각 기준")
bool matchesDow(const EventItem& ev, const EventQuery& q, const QTimeZone& zone);

// 서버 유형 id → 화면 이름(모르면 그대로)
QString eventTypeName(const QString& type);
// 유형 거름 칸 목록(서버 유형 id). "camera.*" 는 시스템 이벤트(연결 끊김 · 복구 · 인증 실패 · 시각 어긋남).
const QStringList& knownEventTypes();
// 심각도 기호 · 이름 — ◆ 심각(3 이상) · ▲ 높음(2) · ● 보통
QString severitySymbol(int severity);
QString severityName(int severity);

// 고른 이벤트들 → 의도 인자(cameras 는 처음 나온 순서, 구간은 가장 이른 시작 − 5초 ~ 가장 늦은 끝 + 10초)
inline constexpr qint64 kClipBeforeUs = 5'000'000, kClipAfterUs = 10'000'000;
struct Selection {
  QStringList cameras;
  qint64 start_us = 0, end_us = 0;
};
Selection selectionOf(const QList<EventItem>& items);

// 북마크 · 증거 보존 항목 — GET /api/v1/bookmarks 응답 {"bookmarks":[…]} 의 한 줄
struct BookmarkItem {
  QString id, camera, name, case_no, owner, node, memo;
  QString request;  // 걸린 열람 요구 번호(없으면 빈 값) — 열려 있으면 잠금을 풀 수 없다
  qint64 at_us = 0, end_us = 0, lock_until_us = 0, size_bytes = 0;
  bool locked = false;
};
QList<BookmarkItem> bookmarksFromJson(const nlohmann::json& body);

// 목록 거름 칩
enum class BookmarkFilter { All, Locked, BookmarkOnly, DueSoon, Request };
// 잠금 기한 7일 전부터 "기한 임박"
inline constexpr qint64 kDueSoonUs = 7LL * 86400 * 1'000'000;
bool dueSoon(const BookmarkItem& b, qint64 now_us);
bool matches(const BookmarkItem& b, BookmarkFilter filter, const QString& text, qint64 now_us);
// 상태 글 — "■ 잠금" · "□ 북마크만" (+ " ▲ 기한 임박" · " ◆ 열람 요구")
QString bookmarkStatus(const BookmarkItem& b, qint64 now_us);

}  // namespace nvr::client::screens::event_search
