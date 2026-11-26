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
//   alarm(알람 콘솔 S16) · record(이벤트 녹화) · preset(PTZ 프리셋) · relay(릴레이 출력) · layout(알람 모니터 화면 전환, 없으면 주 창 팝업)
//   · webhook · notify(메일 · SMS) · audit(감사 경보 S20)
struct Action {
  QString type;
  int pre_s = 5, post_s = 30;  // record
  bool clip = true;            // record — 클립도 만든다(아니면 "이벤트 녹화만")
  QString camera;              // preset · relay(출력이 달린 장치)
  QString preset;              // preset 번호
  QString preset_name;         // preset 이름(예: 경비실)
  int home_s = 30;             // preset — n초 뒤 홈으로(0 = 그대로)
  QString output;              // relay 출력 번호
  QString output_name;         // relay 출력 이름(예: 경광등)
  int seconds = 10;            // relay 유지
  QString url;                 // webhook
  QString target;              // webhook 받는 곳 이름(예: 통합관제)
  int retries = 3;             // webhook 재시도
  QString channel = QStringLiteral("mail");  // notify: mail | sms | mail_sms
  QString to;                  // notify 받는 사람(예: 당직자 · 시설팀)
  QString address;             // notify 주소(메일 · 전화번호, 비면 서버의 받는 사람 목록)
  int delay_min = 0;           // notify — 알람이 n분 처리되지 않으면 보낸다(0 = 즉시)
  bool operator==(const Action& o) const = default;
};
QStringList actionTypes();
// 서버가 실행하는 트리거 · 동작(PRD R12.2 지원 목록 — E1 · E2). 밖의 것은 서버가 저장을 400 으로 거절한다(E3 에서 넓힌다)
bool ruleTriggerSupported(const QString& type);
bool ruleActionSupported(const QString& type);
// 서버 400 「아직 실행하지 않는 트리거|동작: <type> (지원: …)」 → 항목 이름과 지금 쓸 수 있는 것을 담은 사람 글. 다른 글이면 빈 값
QString ruleRejectionText(const QString& server_message);
QString actionLabel(const QString& type);  // 종류 이름 "알람 콘솔" …(고르기 · 접근 이름)
QStringList notifyChannels();               // mail · sms · mail_sms
QString channelLabel(const QString& channel);  // 메일 · SMS · 메일 · SMS
// 동작 줄 제목(캔버스 S19-04): "이벤트 녹화 + 클립" · "정문 PTZ-01 프리셋 2" · "릴레이 1 — 경광등" · "웹훅 → 통합관제" · "메일 · SMS 당직자".
// alarm 은 "알람 콘솔"(심각도는 화면이 아이콘 + 글자로 붙인다)
struct Directory;
QString actionTitle(const Action& a, const Directory& dir);
QString actionShort(const Action& a);       // 목록 요약용 "알람" · "PTZ 프리셋" · "메일 시설팀" …
QString triggerShort(const QString& type);  // 목록 요약용 "침입" · "라인" …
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
  bool holidays = false;  // 공휴일은 종일(공휴일 달력은 서버가 안다)
  bool operator==(const Schedule& o) const = default;
};

// 조건(S19-03)의 나머지 — 비어 있으면(0 · 빈 글자) 그 조건은 없다.
//   object: 카메라 분석(Profile M)이 보낸 객체 분류(person · vehicle) · min_duration_s: 지속 n초 이상 ·
//   suppress_s: 같은 카메라에서 n초 안에 반복되면 알람 하나로 묶음(×N) · armed: 관제석에서 켜는 무장 모드 이름(예: 야간 경계)
struct Rule {
  QString id;  // 비면 새 규칙(POST)
  QString name;
  bool enabled = true;
  int priority = kPriorityHigh;
  QStringList triggers;  // 트리거 type
  Scope scope;
  Schedule schedule;
  QString object;
  int min_duration_s = 0;
  int suppress_s = 0;
  QString armed;
  QList<Action> actions;
  // 트리거 값 — 라인 통과 방향(a_to_b | b_to_a | both) · IO 입력 번호. 그 트리거가 있을 때만 보낸다.
  QString line_direction = QStringLiteral("a_to_b");
  QString io_input = QStringLiteral("1");
  // 서버가 주는 값(보내지 않음): 마지막 저장 시각(updated_us, μs · 없으면 0)
  qint64 updated_us = 0;
  // 이 규칙의 대응 절차(S16-03 SOP 체크리스트) — 화면은 고치지 않고 개수만 보이며, 저장할 때 그대로 돌려보낸다(JSON 글자)
  QString sop_json;
  int sopCount() const;
  bool operator==(const Rule& o) const = default;
};
QStringList lineDirections();                   // a_to_b · b_to_a · both
QString lineDirectionLabel(const QString& dir);  // A→B · B→A · 양방향
// 트리거 줄 이름 — "라인 통과 — 방향 A→B" · "IO 입력 1" · 그 밖은 triggerKind().label
QString triggerLabel(const Rule& r, const QString& type);

// 덧붙이는 조건의 키(조건 칸 순서) — object · duration · suppress · armed
QStringList extraConditions();
QString extraLabel(const QString& key);  // 객체 · 지속 · 억제 · 무장
bool hasExtra(const Rule& r, const QString& key);
void clearExtra(Rule& r, const QString& key);
void addExtra(Rule& r, const QString& key);  // 기본값으로 켠다(사람 · 3초 · 60초 · 야간 경계)
QString extraText(const Rule& r, const QString& key);  // "사람" · "3초 이상" · "같은 카메라 60초 묶음" · "야간 경계 모드일 때"
QStringList objectKinds();                // person · vehicle
QString objectLabel(const QString& kind);  // 사람 · 차량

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
// "항상" · "월–금 22:00 ~ 06:00" · "매일 종일" · "매일 22:00 ~ 06:00 · 공휴일 종일"
QString scheduleText(const Schedule& s);
// 동작 줄 오른쪽(캔버스 S19-04): "S16" · "−5초 · +30초" · "30초 후 홈" · "10초" · "재시도 3회" · "5분 미처리 시" · "즉시"
QString actionDetail(const Action& a, const Directory& dir);
// 목록 둘째 줄: "침입 · 라인 → 알람 · 녹화 · PTZ 프리셋" · "IO 입력 1 → …" · "로그인 실패 → 감사 경보 · 메일 보안관리자"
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
  QString object;           // 객체 분류(있으면)
  qint64 at_us = 0;
  qint64 duration_us = -1;  // 모르면 -1
  bool real = false;  // 서버에 실제로 있던 이벤트인가(아니면 만든 가상 이벤트)
};
// 최근 이벤트(GET /events 응답) 중 규칙의 트리거 · 범위에 맞는 가장 최근 것 → 트리거만 맞는 것 → 만든 가상 이벤트(첫 트리거 ·
// 범위의 첫 카메라 · now_us) 순으로 고른다. 실제 이벤트를 쓰면 조건 판정이 현장 값으로 나온다.
TestEvent pickTestEvent(const Rule& r, const nlohmann::json& events, const Directory& dir, qint64 now_us);
// 시험 패널의 이벤트 줄(캔버스 "주차 BulletCam7 · 침입 · 사람 · 4초 · 23:10") — 카메라 · 트리거 · 객체 · 지속(알면) · 시각
QString testEventText(const TestEvent& ev, const Directory& dir, const QTimeZone& zone);
// 마지막 저장 시각 글 — 오늘이면 "14:20", 아니면 "10-24 14:20"(now_us 기준, 0 이면 빈 글자)
QString savedAtText(qint64 at_us, qint64 now_us, const QTimeZone& zone);
struct TestStep {
  QString label, note;
  bool ok = false;
  bool warn = false;  // 시험에서만 통과로 본 조건(무장 — 지금 상태를 클라이언트가 모른다)
};
struct TestResult {
  QList<TestStep> steps;  // 트리거 · 카메라 · 시간 · (객체 · 지속 · 억제 · 무장) 순
  bool pass = false;
  bool warned = false;  // 통과지만 시험에서만 통과로 본 조건이 있다 → "통과(무장 조건 제외)"
};

// 최근 7일 실행 통계(S19-06) — GET /alarms 의 알람 행(rule_id · count · state)에서 센다.
//   fired = 발동(묶음 count 의 합) · alarms = 콘솔에 올라간 알람 수 · falses = 오경보로 닫은 수
struct RuleStats {
  int fired = 0, alarms = 0, falses = 0;
  int falseRate() const { return alarms > 0 ? (falses * 100 + alarms / 2) / alarms : 0; }
  bool warn() const { return falseRate() > 30; }
};
QHash<QString, RuleStats> statsFromAlarms(const nlohmann::json& body, qint64 from_us);
TestResult dryRun(const Rule& r, const TestEvent& ev, const Directory& dir, const QTimeZone& zone);

}  // namespace nvr::client::screens::rules
