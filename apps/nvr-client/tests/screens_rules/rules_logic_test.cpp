// 이벤트 규칙(S19) 순수 계산 시험 — JSON 왕복 · 카메라 범위(하위 지역 · 그룹) · 일정(자정 넘김) · 검증 · 시험 이벤트 고르기 · 드라이런.
#include <QDateTime>
#include <gtest/gtest.h>

#include "screens/rules/rules_logic.h"

using namespace nvr::client::screens::rules;
using nlohmann::json;

namespace {

Directory dir() {
  return Directory::fromJson(
      json::array({{{"id", "r2"}, {"parent_id", "r1"}, {"name", "주차장"}}, {{"id", "r1"}, {"parent_id", ""}, {"name", "본관"}}}),
      json::array({{{"id", "g1"}, {"name", "정문 감시"}, {"members", {"a"}}}}),
      json::array({{{"id", "a"}, {"name", "정문 PTZ-01"}, {"region_id", "r1"}},
                   {{"id", "b"}, {"name", "주차 BulletCam7"}, {"region_id", "r2"}},
                   {{"id", "c"}, {"name", "로비 DomeCam1"}, {"region_id", ""}}}));
}

qint64 us(int y, int mo, int d, int h, int mi, const QTimeZone& z) {
  return QDateTime(QDate(y, mo, d), QTime(h, mi), z).toMSecsSinceEpoch() * 1000;
}

TestEvent ev(const QString& type, const QString& camera, qint64 at) {
  TestEvent e;
  e.type = type;
  e.camera = camera;
  e.at_us = at;
  e.real = true;
  return e;
}

Rule sample() {
  Rule r;
  r.id = QStringLiteral("r1");
  r.name = QStringLiteral("야간 주차장 침입");
  r.priority = kPriorityCritical;
  r.triggers = {QStringLiteral("camera.intrusion"), QStringLiteral("camera.offline")};
  r.scope = Scope{false, {QStringLiteral("r2")}, {QStringLiteral("g1")}, {}};
  r.schedule.always = false;
  r.schedule.days = {1, 2, 3, 4, 5};
  Action preset = defaultAction(QStringLiteral("preset"));
  preset.camera = QStringLiteral("a");
  preset.preset = QStringLiteral("2");
  r.actions = {defaultAction(QStringLiteral("alarm")), preset};
  return r;
}

}  // namespace

TEST(RulesLogic, JsonRoundTrip) {
  const Rule r = sample();
  const json j = ruleToJson(r);
  EXPECT_EQ(j["priority"], 3);
  EXPECT_EQ(j["triggers"][0]["source"], "camera");
  EXPECT_EQ(j["triggers"][0]["topic"], "tns1:RuleEngine/FieldDetector/ObjectsInside");
  EXPECT_EQ(j["triggers"][1]["source"], "server");
  EXPECT_FALSE(j["triggers"][1].contains("topic"));
  EXPECT_EQ(j["conditions"]["cameras"]["all"], false);
  EXPECT_EQ(j["conditions"]["cameras"]["include_children"], true);
  EXPECT_EQ(j["conditions"]["schedule"]["days"], json::array({1, 2, 3, 4, 5}));
  EXPECT_EQ(j["conditions"]["schedule"]["from"], "22:00");
  EXPECT_EQ(j["actions"][1], json({{"type", "preset"}, {"camera", "a"}, {"preset", "2"}}));
  EXPECT_EQ(ruleFromJson(j), r);
  // 일정이 없으면 항상 · 카메라가 없으면 전체
  const Rule bare = ruleFromJson({{"id", "x"}, {"name", "n"}, {"triggers", {"camera.motion"}}});
  EXPECT_TRUE(bare.schedule.always);
  EXPECT_TRUE(bare.scope.all);
  EXPECT_EQ(bare.triggers, QStringList{QStringLiteral("camera.motion")});
  EXPECT_EQ(rulesFromJson({{"items", json::array({j, {{"name", "id 없음"}}})}}).size(), 1);
}

TEST(RulesLogic, ScopeIncludesChildRegionsAndGroups) {
  const Directory d = dir();
  ASSERT_EQ(d.regions.size(), 2);
  EXPECT_EQ(d.regions[0].id, QStringLiteral("r1"));  // 부모 먼저
  EXPECT_EQ(d.regions[1].depth, 1);
  const Scope building{false, {QStringLiteral("r1")}, {}, {}};
  EXPECT_EQ(camerasIn(building, d), (QSet<QString>{QStringLiteral("a"), QStringLiteral("b")}));
  EXPECT_EQ(scopeText(building, d), QStringLiteral("본관 (하위 포함 2대)"));
  const Scope mixed{false, {QStringLiteral("r2")}, {QStringLiteral("g1")}, {}};
  EXPECT_TRUE(scopeIncludes(mixed, d, QStringLiteral("a")));
  EXPECT_FALSE(scopeIncludes(mixed, d, QStringLiteral("c")));
  EXPECT_EQ(scopeText(mixed, d), QStringLiteral("주차장 외 1곳 · 2대"));
  EXPECT_EQ(scopeText(Scope{}, d), QStringLiteral("전체 카메라 3대"));
  EXPECT_TRUE(Scope({false, {}, {}, {}}).empty());
}

TEST(RulesLogic, TextsAndSearch) {
  const Rule r = sample();
  EXPECT_EQ(summary(r), QStringLiteral("침입 · 끊김 → 알람 · 프리셋"));
  EXPECT_EQ(scheduleText(r.schedule), QStringLiteral("월–금 22:00 ~ 06:00"));
  EXPECT_EQ(scheduleText(Schedule{}), QStringLiteral("항상"));
  EXPECT_EQ(actionDetail(r.actions[1], dir()), QStringLiteral("정문 PTZ-01 · 프리셋 2"));
  EXPECT_TRUE(matches(r, QStringLiteral("주차장")));
  EXPECT_TRUE(matches(r, QStringLiteral("프리셋")));
  EXPECT_FALSE(matches(r, QStringLiteral("비상벨")));
  EXPECT_TRUE(matches(r, QStringLiteral("  ")));
  EXPECT_EQ(prioritySymbol(kPriorityHigh), QStringLiteral("▲"));
  EXPECT_EQ(triggerKind(QStringLiteral("x.unknown")).label, QStringLiteral("x.unknown"));
}

TEST(RulesLogic, ValidateFindsEveryProblem) {
  EXPECT_TRUE(validate(sample(), {}).isEmpty());
  Rule bad;
  bad.name = QStringLiteral("  ");
  bad.scope = Scope{false, {}, {}, {}};
  bad.schedule.always = false;
  bad.schedule.days.clear();
  Action webhook = defaultAction(QStringLiteral("webhook"));
  webhook.url = QStringLiteral("ftp://x");
  bad.actions = {defaultAction(QStringLiteral("preset")), webhook, defaultAction(QStringLiteral("notify"))};
  QStringList fields;
  for (const Issue& i : validate(bad, {})) fields << i.field;
  EXPECT_EQ(fields, (QStringList{QStringLiteral("name"), QStringLiteral("triggers"), QStringLiteral("scope"), QStringLiteral("schedule"),
                                 QStringLiteral("action-0"), QStringLiteral("action-0"), QStringLiteral("action-1"),
                                 QStringLiteral("action-2")}));
  // 같은 이름(대소문자 무시) — 자기 자신은 빼고 본다
  Rule dup = sample();
  dup.id = QStringLiteral("r9");
  Rule other = sample();
  other.name = QStringLiteral("야간 주차장 침입");
  EXPECT_EQ(validate(dup, {other}).front().message, QStringLiteral("같은 이름의 규칙이 이미 있습니다"));
  EXPECT_TRUE(validate(other, {other}).isEmpty());
  Rule empty = sample();
  empty.actions.clear();
  EXPECT_EQ(validate(empty, {}).front().field, QStringLiteral("actions"));
}

TEST(RulesLogic, OvernightScheduleBelongsToStartDay) {
  const QTimeZone z = QTimeZone::UTC;
  Rule r = sample();
  r.scope = Scope{};
  r.triggers = {QStringLiteral("camera.intrusion")};
  auto pass = [&](qint64 at) {
    return dryRun(r, ev(QStringLiteral("camera.intrusion"), QStringLiteral("a"), at), dir(), z).pass;
  };
  // 2026-10-20 = 화요일 · 24 = 토요일 · 26 = 월요일
  EXPECT_TRUE(pass(us(2026, 10, 20, 23, 0, z)));
  EXPECT_TRUE(pass(us(2026, 10, 24, 2, 0, z)));   // 금요일 밤
  EXPECT_FALSE(pass(us(2026, 10, 24, 23, 0, z)));  // 토요일 밤
  EXPECT_FALSE(pass(us(2026, 10, 26, 2, 0, z)));   // 일요일 밤
  EXPECT_FALSE(pass(us(2026, 10, 20, 12, 0, z)));
  r.schedule.from_min = r.schedule.to_min = 0;  // 종일
  EXPECT_TRUE(pass(us(2026, 10, 20, 12, 0, z)));
}

TEST(RulesLogic, DryRunReportsEachCondition) {
  const QTimeZone z = QTimeZone::UTC;
  Rule r = sample();
  r.schedule = Schedule{};
  const TestResult ok = dryRun(r, ev(QStringLiteral("camera.intrusion"), QStringLiteral("b"), us(2026, 10, 20, 23, 0, z)), dir(), z);
  ASSERT_EQ(ok.steps.size(), 3);
  EXPECT_TRUE(ok.pass);
  EXPECT_EQ(ok.steps[0].note, QStringLiteral("침입 감지"));
  EXPECT_EQ(ok.steps[2].note, QStringLiteral("화 23:00 · 항상"));
  const TestResult out = dryRun(r, ev(QStringLiteral("camera.intrusion"), QStringLiteral("c"), 0), dir(), z);
  EXPECT_FALSE(out.pass);
  EXPECT_TRUE(out.steps[0].ok);
  EXPECT_FALSE(out.steps[1].ok);
  EXPECT_FALSE(dryRun(r, ev(QStringLiteral("camera.motion"), QStringLiteral("a"), 0), dir(), z).steps[0].ok);
}

// 조건 칸의 객체 · 지속 · 억제 · 무장(S19-03) — JSON 왕복 · 글 · 드라이런(무장은 ▲ 시험에서만 통과)
TEST(RulesLogic, ExtraConditionsRoundTripAndDryRun) {
  const QTimeZone z = QTimeZone::UTC;
  Rule r = sample();
  r.schedule = Schedule{};
  for (const QString& k : extraConditions()) EXPECT_FALSE(hasExtra(r, k)) << k.toStdString();
  for (const QString& k : extraConditions()) addExtra(r, k);
  EXPECT_EQ(extraText(r, QStringLiteral("object")), QStringLiteral("사람"));
  EXPECT_EQ(extraText(r, QStringLiteral("duration")), QStringLiteral("3초 이상"));
  EXPECT_EQ(extraText(r, QStringLiteral("suppress")), QStringLiteral("같은 카메라 60초 묶음"));
  EXPECT_EQ(extraText(r, QStringLiteral("armed")), QStringLiteral("야간 경계 모드일 때"));
  const json j = ruleToJson(r);
  EXPECT_EQ(j["conditions"]["object"], "person");
  EXPECT_EQ(j["conditions"]["min_duration_s"], 3);
  EXPECT_EQ(j["conditions"]["suppress_s"], 60);
  EXPECT_EQ(j["conditions"]["armed"], "야간 경계");
  EXPECT_EQ(ruleFromJson(j), r);
  EXPECT_FALSE(ruleToJson(sample())["conditions"].contains("armed"));  // 없는 조건은 보내지 않는다

  TestResult res = dryRun(r, ev(QStringLiteral("camera.intrusion"), QStringLiteral("b"), us(2026, 10, 20, 23, 0, z)), dir(), z);
  ASSERT_EQ(res.steps.size(), 7);  // 트리거 · 카메라 · 시간 · 객체 · 지속 · 억제 · 무장
  EXPECT_EQ(res.steps[0].label, QStringLiteral("트리거 일치"));
  EXPECT_EQ(res.steps[2].label, QStringLiteral("시간"));
  EXPECT_TRUE(res.pass);
  EXPECT_TRUE(res.warned);
  EXPECT_TRUE(res.steps[6].warn);
  EXPECT_EQ(res.steps[6].note, QStringLiteral("지금 꺼짐 · 시험에서만 통과"));
  // 실제 이벤트의 객체 · 지속이 다르면 그 조건에서 떨어진다
  TestEvent car = ev(QStringLiteral("camera.intrusion"), QStringLiteral("b"), us(2026, 10, 20, 23, 0, z));
  car.object = QStringLiteral("vehicle");
  car.duration_us = 1'000'000;
  res = dryRun(r, car, dir(), z);
  EXPECT_FALSE(res.pass);
  EXPECT_FALSE(res.warned);
  EXPECT_FALSE(res.steps[3].ok);
  EXPECT_EQ(res.steps[3].note, QStringLiteral("사람 · 이벤트 차량"));
  EXPECT_FALSE(res.steps[4].ok);
  clearExtra(r, QStringLiteral("armed"));
  EXPECT_FALSE(hasExtra(r, QStringLiteral("armed")));
}

// 최근 7일 통계(S19-06) — 알람 행의 count 합 = 발동, 행 수 = 알람, false_alarm = 오경보, 30% 넘으면 warn
TEST(RulesLogic, StatsFromAlarms) {
  const json body = json::array({{{"rule_id", "r1"}, {"count", 3}, {"state", "false_alarm"}, {"opened_us", 2000}},
                                 {{"rule_id", "r1"}, {"count", 2}, {"state", "resolved"}, {"opened_us", 2000}},
                                 {{"rule_id", "r1"}, {"state", "open"}, {"opened_us", 2000}},
                                 {{"rule_id", "r1"}, {"count", 9}, {"state", "false_alarm"}, {"opened_us", 10}},  // 7일 밖
                                 {{"rule_id", "r2"}, {"count", 1}, {"state", "resolved"}, {"opened_us", 2000}},
                                 {{"count", 1}}});
  const auto s = statsFromAlarms(body, 1000);
  EXPECT_EQ(s.size(), 2);
  EXPECT_EQ(s.value(QStringLiteral("r1")).fired, 6);
  EXPECT_EQ(s.value(QStringLiteral("r1")).alarms, 3);
  EXPECT_EQ(s.value(QStringLiteral("r1")).falses, 1);
  EXPECT_EQ(s.value(QStringLiteral("r1")).falseRate(), 33);
  EXPECT_TRUE(s.value(QStringLiteral("r1")).warn());
  EXPECT_FALSE(s.value(QStringLiteral("r2")).warn());
  EXPECT_EQ(statsFromAlarms({{"alarms", body}}, 1000).size(), 2);
}

TEST(RulesLogic, PickTestEventPrefersMatchingRecentEvent) {
  Rule r = sample();
  const json events = {{"events", json::array({
                                      {{"id", "1"}, {"type", "camera.intrusion"}, {"camera_id", "c"}, {"start_us", 900}},
                                      {{"id", "2"}, {"type", "camera.intrusion"}, {"camera_id", "b"}, {"start_us", 100}},
                                      {{"id", "3"}, {"type", "camera.intrusion"}, {"camera_id", "b"}, {"start_us", 300}},
                                      {{"id", "4"}, {"type", "camera.motion"}, {"camera_id", "b"}, {"start_us", 999}},
                                  })}};
  TestEvent e = pickTestEvent(r, events, dir(), 5000);
  EXPECT_TRUE(e.real);
  EXPECT_EQ(e.camera, QStringLiteral("b"));
  EXPECT_EQ(e.at_us, 300);
  // 범위에 맞는 것이 없으면 트리거만 맞는 것
  r.scope = Scope{false, {}, {}, {QStringLiteral("a")}};
  e = pickTestEvent(r, events, dir(), 5000);
  EXPECT_TRUE(e.real);
  EXPECT_EQ(e.camera, QStringLiteral("c"));
  // 하나도 없으면 첫 트리거 · 범위의 첫 카메라 · 지금
  e = pickTestEvent(r, json(), dir(), 5000);
  EXPECT_FALSE(e.real);
  EXPECT_EQ(e.type, QStringLiteral("camera.intrusion"));
  EXPECT_EQ(e.camera, QStringLiteral("a"));
  EXPECT_EQ(e.at_us, 5000);
}
