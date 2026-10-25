#pragma once
// 이벤트 규칙(S19) 화면의 순수 계산 — 서버 JSON ↔ 편집본, 트리거 · 동작 목록(이름 · ONVIF 토픽), 카메라 범위 풀기(지역 하위 포함 · 그룹),
// 목록 요약 · 검색, 저장 전 검증, 시험 실행(드라이런: 가상 이벤트 하나에 조건을 차례로 판정하고 동작은 보내지 않는다).
// 서버 계약(PRD R15 · REST 표): GET/POST/PUT/DELETE /api/v1/event-rules[/{id}] —
//   event_rules(id, name, enabled, priority, triggers_json, conditions_json, actions_json). 본문의 triggers · conditions · actions 가
//   그 세 JSON 열이다. 모양은 이 파일의 ruleToJson 이 정한다(DECISIONS 2).
#include <QHash>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimeZone>
#include <nlohmann/json.hpp>

namespace nvr::client::screens::rules {

// 우선순위 = 알람으로 올릴 때의 심각도(서버 이벤트 severity 와 같은 수: 3 심각 · 2 높음 · 1 보통)
constexpr int kPriorityCritical = 3, kPriorityHigh = 2, kPriorityNormal = 1;
QString prioritySymbol(int priority);  // ◆ ▲ ●
QString priorityLabel(int priority);   // "◆ 심각" …
QString priorityId(int priority);      // critical | high | normal (QSS · E2E 속성)

// 트리거 — 카메라(ONVIF 이벤트 토픽) 또는 서버가 직접 만드는 이벤트. type 은 서버 이벤트 type 과 같은 이름이다.
struct TriggerKind {
  QString type, label, topic;  // topic 이 비면 서버 트리거
  bool camera() const { return !topic.isEmpty(); }
};
const QList<TriggerKind>& triggerCatalog();
// 모르는 type 이면 label = type
TriggerKind triggerKind(const QString& type);

// 동작 — 위에서부터 차례로 실행(서버). 필드는 종류마다 쓰는 것만 의미가 있다.
struct Action {
  QString type;  // alarm | record | preset | relay | webhook | notify
  int pre_s = 5, post_s = 30;  // record
  QString camera;              // preset · relay
  QString preset;              // preset
  QString output;              // relay
  int seconds = 10;            // relay
  QString url;                 // webhook
  QString to;                  // notify(메일 · SMS 받는 사람)
  bool operator==(const Action& o) const = default;
};
QStringList actionTypes();
QString actionLabel(const QString& type);  // "알람 콘솔" …
Action defaultAction(const QString& type);

struct Scope {
  bool all = true;  // 전체 카메라(아래 목록은 무시)
  QStringList regions, groups, cameras;
  bool operator==(const Scope& o) const = default;
  bool empty() const { return !all && regions.isEmpty() && groups.isEmpty() && cameras.isEmpty(); }
};

struct Schedule {
  bool always = true;
  QSet<int> days = {1, 2, 3, 4, 5, 6, 7};  // 1 월 … 7 일(Qt::DayOfWeek)
  int from_min = 22 * 60, to_min = 6 * 60;  // 자정을 넘으면 다음 날 to 까지
  bool operator==(const Schedule& o) const = default;
};

struct Rule {
  QString id;  // 비면 새 규칙(POST)
  QString name;
  bool enabled = true;
  int priority = kPriorityHigh;
  QStringList triggers;  // 트리거 type
  Scope scope;
  Schedule schedule;
  QList<Action> actions;
  bool operator==(const Rule& o) const = default;
};

Rule ruleFromJson(const nlohmann::json& j);
nlohmann::json ruleToJson(const Rule& r);
QList<Rule> rulesFromJson(const nlohmann::json& body);  // 배열 또는 {items|rules:[…]}
Rule newRule();

// 카메라 범위 계산에 쓰는 서버 목록 — regions[{id,parent_id,name}] · groups[{id,name,members}] · cameras[{id,name,region_id}]
struct Directory {
  struct Item {
    QString id, name, parent;  // parent: 지역 = 상위 지역, 카메라 = 지역
    int depth = 0;             // 지역 트리 깊이
  };
  QList<Item> regions;  // 트리 순서(부모 다음에 자식)
  QList<Item> groups;
  QList<Item> cameras;
  QHash<QString, QStringList> members;  // 그룹 → 카메라

  static Directory fromJson(const nlohmann::json& regions, const nlohmann::json& groups, const nlohmann::json& cameras);
  QString cameraName(const QString& id) const;
  QString regionName(const QString& id) const;
  QString groupName(const QString& id) const;
  // 지역과 그 하위 지역 id 모두
  QSet<QString> regionWithChildren(const QString& id) const;
};

// 범위에 드는 카메라(하위 지역 포함 · 그룹 구성원 · 카메라 직접)
QSet<QString> camerasIn(const Scope& s, const Directory& dir);
bool scopeIncludes(const Scope& s, const Directory& dir, const QString& camera);
// "전체 카메라 n대" · "주차장 (하위 포함 14대)" · "주차장 외 2곳 · 9대"
QString scopeText(const Scope& s, const Directory& dir);
// "항상" · "월–금 22:00 ~ 06:00" · "매일 종일"
QString scheduleText(const Schedule& s);
QString actionDetail(const Action& a, const Directory& dir);
// 목록 둘째 줄: "모션 감지 · IO 입력 → 알람 콘솔 · 프리셋"
QString summary(const Rule& r);
// 이름 · 요약에 글자(대소문자 무시)가 있나. 빈 글자는 늘 참.
bool matches(const Rule& r, const QString& text);

// 저장 전 검증 — 칸(field)과 사람이 읽는 이유. 비면 저장할 수 있다.
//   field: name · triggers · scope · schedule · actions · action-<n>(0부터)
struct Issue {
  QString field, message;
};
QList<Issue> validate(const Rule& r, const QList<Rule>& others);

// 시험 실행(드라이런)
struct TestEvent {
  QString type, camera;
  qint64 at_us = 0;
  bool real = false;  // 서버에 실제로 있던 이벤트인가(아니면 만든 가상 이벤트)
};
// 최근 이벤트(GET /events 응답) 중 규칙의 트리거 · 범위에 맞는 가장 최근 것 → 트리거만 맞는 것 → 만든 가상 이벤트(첫 트리거 ·
// 범위의 첫 카메라 · now_us) 순으로 고른다. 실제 이벤트를 쓰면 조건 판정이 현장 값으로 나온다.
TestEvent pickTestEvent(const Rule& r, const nlohmann::json& events, const Directory& dir, qint64 now_us);
struct TestStep {
  QString label, note;
  bool ok = false;
};
struct TestResult {
  QList<TestStep> steps;  // 트리거 · 카메라 · 일정 순
  bool pass = false;
};
TestResult dryRun(const Rule& r, const TestEvent& ev, const Directory& dir, const QTimeZone& zone);

}  // namespace nvr::client::screens::rules
