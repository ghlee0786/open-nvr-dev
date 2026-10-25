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
  EXPECT_EQ(summary(r), QStringLiteral("침입 감지 · 카메라 끊김 → 알람 콘솔 · PTZ 프리셋"));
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
    return dryRun(r, TestEvent{QStringLiteral("camera.intrusion"), QStringLiteral("a"), at, true}, dir(), z).pass;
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
  const TestResult ok = dryRun(r, {QStringLiteral("camera.intrusion"), QStringLiteral("b"), us(2026, 10, 20, 23, 0, z), true}, dir(), z);
  ASSERT_EQ(ok.steps.size(), 3);
  EXPECT_TRUE(ok.pass);
  EXPECT_EQ(ok.steps[0].note, QStringLiteral("침입 감지"));
  EXPECT_EQ(ok.steps[2].note, QStringLiteral("화 23:00 · 항상"));
  const TestResult out = dryRun(r, {QStringLiteral("camera.intrusion"), QStringLiteral("c"), 0, true}, dir(), z);
  EXPECT_FALSE(out.pass);
  EXPECT_TRUE(out.steps[0].ok);
  EXPECT_FALSE(out.steps[1].ok);
  EXPECT_FALSE(dryRun(r, {QStringLiteral("camera.motion"), QStringLiteral("a"), 0, true}, dir(), z).steps[0].ok);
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
