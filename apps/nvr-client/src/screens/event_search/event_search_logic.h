#pragma once
// 이벤트 검색 · 북마크 화면의 순수 계산 — 기간 빠른 선택 · 검색 요청 경로 · 응답 해석 · 요일 거름 · 선택 구간.
// 위젯 없이 시험한다. 시각은 모두 UTC μs(qint64), 날짜 · 시각대는 보는 PC 의 표준시(zone).
#include <optional>

#include <QList>
#include <QMap>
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
  int dow_mask = 0x7f;     // 요일(bit0 = 월 … bit6 = 일). 서버 인자 dow 로 보내고, 서버가 거르지 않아도 받은 뒤 다시 거른다.
  bool facets = false;     // 첫 묶음에 facets=hour,type(시각대별 · 유형별 건수)를 함께 달라고 한다
};

// 한 번에 받는 수(서버 한도 1000)
inline constexpr int kPageSize = 200;

// "/api/v1/events?from=…&to=…&limit=…&tz_offset_min=…[&cameras=…][&types=…][&severity=…][&acked=…][&tod_from=…][&tod_to=…]
//  [&dow=1-5][&facets=hour,type][&cursor=…]"
// tz_offset_min 은 zone 의 from 시각 기준 오프셋(서버가 매일 시각대를 현지 시각으로 본다). facets 는 커서가 없을 때만.
QString eventsPath(const EventQuery& q, const QTimeZone& zone, const QString& cursor = {}, int limit = kPageSize);
// 요일 마스크 → 서버 인자 "1-5" · "1,3,5" · "6-7"(1 = 월). 전부(0x7f) 또는 0 이면 빈 값.
QString dowParam(int mask);

// 검색 응답의 머리 정보(계약: GET /events 의 facets · total · excluded_cameras). 서버가 주지 않으면 비어 있다.
struct EventFacets {
  QList<int> hour;                // 24칸(0시 … 23시) — 비면 서버가 주지 않았다
  QMap<QString, int> type_count;  // 유형 id → 건수
  QMap<QString, int> type_severity;  // 유형 id → 규칙 우선순위(있을 때만)
  qint64 total = -1;              // 조건 전체 건수(-1 = 모름)
  int excluded_cameras = 0;       // 권한 밖이라 빠진 카메라 수
  bool hasHour() const { return hour.size() == 24; }
};
EventFacets facetsFromJson(const nlohmann::json& body);
// 유형의 기본 우선순위(규칙 S19 가 정하기 전의 값) — 서버 facets 의 severity 가 있으면 그것을 쓴다
int defaultTypeSeverity(const QString& type);

struct EventItem {
  QString id, camera, type, source, acked_by;
  QString alarm;  // 연결된 알람 id(data.alarm_id). 있으면 확인에 조치 메모가 필요하다.
  QString alarm_state;  // data.alarm_state — open · claimed · resolved · false_alarm · escalated(없으면 모름)
  QString alarm_owner;  // data.alarm_owner — 처리 중인 담당자(사용자 id 또는 이름)
  int severity = 0;
  qint64 start_us = 0, end_us = 0, acked_us = 0;
  bool acked() const { return acked_us > 0; }
};

// 알람 칸의 뒤 글(S6-10) — "처리 중(나)" · "처리 중(김관제)" · "처리 완료" · "미처리". me 는 지금 로그인한 사용자 id · 이름.
QString alarmHandlerText(const EventItem& ev, const QStringList& me);

// 유형 거름 칸(S6-05) — 와이어프레임 6줄. 한 줄이 서버 유형 여러 개를 묶을 수 있다(연결 끊김 · 녹화 실패 = 시스템 이벤트).
struct TypeRow {
  QString id;     // 칸 id(objectName S6-05-<id>)
  QString label;  // 화면 이름
  QStringList types;  // 서버 유형 id
};
const QList<TypeRow>& typeRows();
// 그 줄의 건수(facets type 의 합) — 서버가 그 줄의 유형을 하나도 주지 않으면 -1
int typeRowCount(const TypeRow& row, const EventFacets& f);
// 그 줄의 심각도(facets severity 또는 기본 우선순위 중 가장 높은 것)
int typeRowSeverity(const TypeRow& row, const EventFacets& f);

// 저장한 필터(S6-01) — 계정 레이아웃(GET /api/v1/me/layout)의 saved_filters 한 칸
//   {"id","name","shared":bool,"period":"today|yesterday|7d|month","tod_from":"22:00","tod_to":"06:00","dow":"1-5",
//    "cameras":[…],"types":[…],"acked":"any|unacked|acked"}
struct SavedFilter {
  QString id, name;
  bool shared = false;
  std::optional<Period> period;
  std::optional<int> tod_from_s, tod_to_s;
  int dow_mask = 0x7f;
  QStringList cameras, types;
  Acked acked = Acked::Any;
};
// layout 이 객체가 아니거나 saved_filters 가 배열이 아닌 값이면 nullopt(서버 준비 중), 칸이 없거나 null 이면 빈 목록
// (새 사용자의 GET /me/layout 은 {"version":0}), 배열이면 그 목록
std::optional<QList<SavedFilter>> savedFiltersFromLayout(const nlohmann::json& layout);
// SavedFilter → saved_filters 한 칸(savedFiltersFromLayout 이 다시 읽는 모양)
nlohmann::json savedFilterToJson(const SavedFilter& f);
// "1-5" · "1,3,5" · "6-7" → 요일 마스크(bit0 = 월). 비거나 잘못되면 0x7f.
int dowMaskFromParam(const QString& param);

// 지역 경로 — GET /api/v1/regions [{id, parent_id, name}] → id → "주차장 › 지상 A구역"
QMap<QString, QString> regionPaths(const nlohmann::json& regions);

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
  QStringList cameras;  // 그 구간의 카메라 전부(cameras 배열, 없으면 camera 하나). camera = 첫 카메라.
  int retention_days = 0;  // 그 카메라의 보존기간(일) — 잠금 해제 영향 문장에 쓴다(0 = 모름)
  qint64 updated_us = 0;   // 메모 등을 마지막으로 저장한 시각
  QString request;  // 걸린 열람 요구 번호(없으면 빈 값) — 열려 있으면 잠금을 풀 수 없다
  QString request_step;    // 열람 요구 단계 id(requestSteps 의 id) — 비면 모름
  QString request_note;    // 접수 요약(접수일 · 접수자 · 가림 조건)
  QString request_export;  // 열람 요구 반출 작업 id(제공 · 종결 = POST /exports/{id}/close)
  QString pending_export;  // 결재 대기 반출 id — 있으면 잠금을 풀 수 없다
  QString links;           // 연결(알람 · 반출 · 열람 요구) 요약
  qint64 at_us = 0, end_us = 0, lock_until_us = 0, size_bytes = 0, request_due_us = 0;
  bool locked = false;
};
QList<BookmarkItem> bookmarksFromJson(const nlohmann::json& body);

// 열람 요구 처리 단계(S21-05) — 접수 → 구간 찾기 → 잠금 → 가림 내보내기 → 결재 → 제공 · 종결
struct RequestStep {
  const char* id;
  const char* label;
};
const QList<RequestStep>& requestSteps();
// 단계 id → 순번(0 … 5), "closed" 는 6(모두 끝남), 모르면 -1
int requestStepIndex(const QString& step);

// 목록 거름 칩
enum class BookmarkFilter { All, Locked, BookmarkOnly, DueSoon, Request, Expired };
// 잠금 기한 7일 전부터 "기한 임박"
inline constexpr qint64 kDueSoonUs = 7LL * 86400 * 1'000'000;
bool dueSoon(const BookmarkItem& b, qint64 now_us);
// 잠금 기한이 지났다(자동으로 풀지 않는다 — 연장 또는 해제 필요)
bool lockExpired(const BookmarkItem& b, qint64 now_us);
bool matches(const BookmarkItem& b, BookmarkFilter filter, const QString& text, qint64 now_us);
// 상태 글 — "■ 잠금" · "□ 북마크만" (+ " ▲ 기한 임박" · " ◆ 열람 요구")
QString bookmarkStatus(const BookmarkItem& b, qint64 now_us);
// 잠금 해제를 막는 것 — "열린 열람 요구 #12" · "결재 대기 반출 EX-…" (없으면 빈 값)
QString unlockBlocker(const BookmarkItem& b);
// 남은 날(올림) — 기한이 지났으면 0 이하
int daysLeft(qint64 until_us, qint64 now_us);
// 잠금 해제의 영향(S21-04) — 보존기간으로 언제 지워지는지. 보존기간을 모르면 일반 문장.
//   "보존기간(30일)이 11-14 에 끝나므로, 해제하면 11-14 정리 때 지워지고 그날의 키도 파기됩니다."
//   "보존기간(30일)이 이미 지났으므로, 해제하면 다음 정리 때 바로 지워지고 그날의 키도 파기됩니다."
QString unlockEffect(const BookmarkItem& b, qint64 now_us, const QTimeZone& zone);
// 표의 카메라 짧은 글 — "주차 BulletCam7 외 2"
QString camerasShort(const QStringList& names);

}  // namespace nvr::client::screens::event_search
