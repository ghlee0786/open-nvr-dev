#pragma once
// 알람 콘솔(S16) 순수 계산 — 서버 응답 해석 · 대기열 정렬 · 60초 묶음 · 자동 상위 보고 표시 · 이력 필터 · 표기.
// 서버 계약(PRD R12 · R15): GET /api/v1/alarms · POST /alarms/{id}/claim · …/resolve {memo} · …/escalate {memo} · SSE alarm.
// 서버에 알람이 아직 없으면(404 · 405 · 501) 미확인 이벤트(GET /api/v1/events?acked=false)를 같은 카메라 · 유형 60초 묶음으로
// 알람처럼 보인다 — PRD 의 "노드만 있을 때 원시 이벤트(규칙 · 담당자 지정 없음)" 와 같은 모양이다.
#include <optional>
#include <utility>

#include <QList>
#include <QString>
#include <QStringList>
#include <nlohmann/json.hpp>

namespace nvr::client::screens::alarm {

constexpr qint64 kGroupWindowUs = 60LL * 1'000'000;      // 같은 카메라 · 유형 반복을 묶는 범위(S16-01)
constexpr qint64 kAutoEscalateUs = 120LL * 1'000'000;    // 서버가 미담당 2분이면 자동 상위 보고한다(state escalated)
constexpr qint64 kReplayMaxUs = 60LL * 1'000'000;        // 알람 반복 재생 구간 최대(PRD — EVENT 만 있으면 60초)
constexpr qint64 kReplayTailUs = 30LL * 1'000'000;       // 서버가 구간을 안 주면 이벤트 뒤 30초까지(SB3 사후 30초)
constexpr qint64 kReplayLeadUs = 5LL * 1'000'000;        // 알람 영상은 이벤트 5초 전부터(S16-02)
constexpr qint64 kRotationResumeUs = 30LL * 1'000'000;   // 심각 알람이 모두 닫히고 입력 없이 30초면 순환 재개(S2-06)

enum class Severity { Critical, High, Normal };

// 대응 절차(S16-03) 한 항목 — 규칙(S19)이 정한 점검 목록
struct SopItem {
  QString label;
  bool done = false;
};

struct Alarm {
  QString id;       // 서버 alarms.id(문자열 또는 숫자)
  QString number;   // 선택 필드 number · no — 사람이 읽는 알람 번호("AL-0231"). 없으면 alarmNumber() 가 만든다
  QString event_id;
  QStringList event_ids;  // 이벤트 대체 모드: 묶음에 든 이벤트 전부(종결하면 모두 확인한다)
  QString camera, type, rule;
  int severity = 0;  // 서버 값 — 3 이상 심각 · 2 높음 · 그 밖 보통
  QString state = QStringLiteral("open");  // open · claimed · escalated · resolved · false_alarm
  QString owner, memo;
  qint64 opened_us = 0, closed_us = 0;
  int count = 1;
  bool acked = false;  // 이 관제석에서 확인함(소리 · 깜빡임 멈춤)
  // 선택 필드(서버가 주면 쓴다 — 없으면 화면이 기본값을 쓴다)
  QString summary;          // 이벤트 내용 한 줄("영역 펜스 안쪽 · 사람 1")
  QList<SopItem> sop;       // sop · sop_json(규칙의 대응 절차)
  QStringList nearby;       // nearby_camera_ids(E-map 배치 · 규칙 범위의 인접 카메라)
  QStringList quick_memos;  // quick_memos(빠른 메모)
};

// 알람 행(서버 JSON). id 가 없으면 nullopt. camera_id 또는 camera, opened_us 가 없으면 start_us.
// sop · sop_json 은 [문자열 | {label, done}] 배열 또는 그 배열을 담은 JSON 문자열.
std::optional<Alarm> alarmFromJson(const nlohmann::json& j);
// 목록 응답 — 배열 · {items:[…]} · {alarms:[…]} 모두 받는다.
QList<Alarm> alarmsFromJson(const nlohmann::json& body);
// 이벤트 대체 모드: 이벤트 행(id · camera_id · type · severity · start_us · acked_us) 중 확인 안 된 것을
// 같은 카메라 · 유형이 묶음 첫 이벤트부터 60초 안이면 한 알람(×N)으로 묶는다. 알람 id = 묶음 첫 이벤트 id.
QList<Alarm> alarmsFromEvents(const nlohmann::json& events);
// {events:[…]} 의 확인된 이벤트를 처리 내역 행으로(state resolved · closed_us = acked_us · owner = acked_by).
QList<Alarm> historyFromEvents(const nlohmann::json& events);

Severity severityOf(int server_severity);
QString severitySymbol(int server_severity);  // ◆ ▲ ●
QString severityName(int server_severity);    // 심각 · 높음 · 보통
bool isClosed(const Alarm& a);
// 설계 문서 S16-01 "심각도 → 오래된 순" — 심각도(심각 → 보통) → 오래된 순 → id. 담당자는 순서에 넣지 않는다.
void sortQueue(QList<Alarm>& queue);
// 화면에 보일 알람 번호 — 서버 number · no 가 있으면 그것, id 가 숫자면 "AL-0231"(4자리), 그 밖은 id 그대로
QString alarmNumber(const Alarm& a);
// 상위 보고됨(⇧) — 서버 state escalated 만 본다. 2분 미담당 자동 상위 보고는 서버가 state 를 바꿔 알린다
// (클라이언트가 시각으로 짐작하면 서버 · 다른 관제석과 표시가 어긋난다).
bool escalated(const Alarm& a);
// "대기 1분 12초" · "대기 35초" · "대기 2시간 3분"
QString waitText(qint64 opened_us, qint64 now_us);
// 서버 유형 id → 화면 이름(모르면 그대로)
QString typeName(const QString& type);
// 종결 결과 표기 — 조치 완료 · 오경보 · 상위 보고 · 확인됨
QString resultName(const QString& state);
// 조치 메모 · 사유는 공백만이면 안 된다
bool memoValid(const QString& memo);

int countMine(const QList<Alarm>& queue, const QString& me);
// 한 번에 확인해도 되는 알람 — 정보 수준(● 보통)만(설계 결정 "정보 이벤트만 한 번에 확인").
// ◆ 심각 · ▲ 높음은 하나씩 담당해 소리 · 깜빡임을 멈춘다.
bool bulkAckable(const Alarm& a);
// 모두 확인의 영향 범위 — 확인할 것(확인 안 한 ● 보통) 수 · 한 번에 확인하지 않는 ◆ ▲ 수 · 다른 사람 담당이라 건너뛰는 수
struct AckAllImpact {
  int targets = 0, held = 0, skipped = 0;
};
AckAllImpact ackAllImpact(const QList<Alarm>& queue, const QString& me);
QString ackAllImpactText(const AckAllImpact& impact);

// 처리 내역 필터(이력) — 기간: 오늘(0시부터) · 최근 24시간 · 최근 7일.
struct HistoryFilter {
  enum class Range { Today, Day, Week } range = Range::Today;
  QString state;  // 비면 전체, resolved · false_alarm · escalated
  QString text;   // 카메라 이름 · 유형 · 메모 · 담당자에 든 글자(대소문자 무시)
};
// [from_us, to_us) — today_start_us 는 이 PC 표준시 오늘 0시(UTC μs)
std::pair<qint64, qint64> historyRange(const HistoryFilter& f, qint64 now_us, qint64 today_start_us);
bool matchesHistory(const Alarm& a, const HistoryFilter& f, const QString& camera_name);

// 빠른 메모(S16-04) — 서버가 준 quick_memos, 없으면 유형별 기본값
QStringList quickMemos(const Alarm& a);
// 빠른 메모 덧붙이기 — 비었으면 그대로, 있으면 ", " 로 잇는다
QString appendMemo(const QString& memo, const QString& add);
// 대응 절차 진행 "2/5"
QString sopProgress(const QList<bool>& checks, int total);
// 인접 카메라(S16-02) — 알람 카메라가 맨 앞, 그다음 서버의 nearby(겹침 · 빈 값 제외)
QStringList nearbyCameras(const Alarm& a);
// 알람 영상 반복 시작 시각 "HH:MM:SS.000"(이벤트 5초 전, 이 PC 표준시)
QString replayStartText(qint64 opened_us);
// 교대 인계 확인 문구
QString handoverConfirmText(int mine);
// 다음 근무자 이름 — 표시 이름 "박야간 · 관제 2조" 의 사람 이름 "박야간", 표시 이름이 없으면 사용자 id
QString personName(const QString& display_name, const QString& username);
// 반복 재생 구간 [from, to) — 이벤트 5초 전부터. 서버 구간 끝(server_to_us)이 있으면 거기까지, 없으면 이벤트 뒤 30초. 최대 60초.
std::pair<qint64, qint64> replayWindow(qint64 opened_us, qint64 server_to_us = 0);

// 순환 칩(S16-00) — 설계 S2-06 의 탭 순환 규칙.
//   꺼짐 · 멈춤(pause_on_event 이고 미처리 심각 알람이 있음) · 재개 대기(심각 알람이 모두 닫히거나 입력이 있은 뒤 30초 안)
//   · 순환 중. quiet_us = 마지막 입력 · 마지막 심각 알람이 닫힌 때 가운데 늦은 쪽부터 지금까지(없으면 음수).
enum class Rotation { Off, Held, Resuming, Running };
struct RotationChip {
  Rotation state = Rotation::Running;
  int resume_in_s = 0;  // 재개 대기면 남은 초
};
RotationChip rotationChip(bool enabled, bool pause_on_event, bool critical_open, qint64 quiet_us);
QString rotationText(const RotationChip& r);  // 순환 꺼짐 · 순환 멈춤 · 순환 재개 n초 · 순환 중

}  // namespace nvr::client::screens::alarm
