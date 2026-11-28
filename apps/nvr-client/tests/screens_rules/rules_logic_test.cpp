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

// spare 21: 서버가 실행하는 트리거 · 동작(PRD R12.2 지원 목록, E1 · E2) — 밖이면 서버가 저장을 400 으로 거절한다
TEST(RulesLogic, ServerSupportListAndRejectionText) {
  for (const char* t : {"camera.motion", "camera.io", "camera.offline", "camera.online", "camera.auth_failed", "recording.integrity"})
    EXPECT_TRUE(ruleTriggerSupported(QString::fromLatin1(t))) << t;
  for (const char* t : {"camera.intrusion", "camera.line", "camera.tamper", "storage.volume_failed", "auth.login_failed", "webhook.received",
                        "user.button"})
    EXPECT_FALSE(ruleTriggerSupported(QString::fromLatin1(t))) << t;
  EXPECT_TRUE(ruleActionSupported(QStringLiteral("audit")));
  EXPECT_TRUE(ruleActionSupported(QStringLiteral("webhook")));
  for (const char* a : {"alarm", "record", "preset", "relay", "layout", "notify"}) EXPECT_FALSE(ruleActionSupported(QString::fromLatin1(a))) << a;

  // 서버 400 글(routes_event_rules) → 사람 글: 항목 이름 · 지금 쓸 수 있는 것
  const QString t = ruleRejectionText(QStringLiteral("아직 실행하지 않는 트리거: camera.line (지원: camera.motion, camera.io)"));
  EXPECT_TRUE(t.startsWith(QStringLiteral("「라인 통과」 트리거는 서버가 아직 실행하지 않습니다"))) << t.toStdString();
  EXPECT_TRUE(t.contains(QStringLiteral("모션 감지"))) << t.toStdString();
  EXPECT_FALSE(t.contains(QStringLiteral("camera."))) << t.toStdString();
  const QString a = ruleRejectionText(QStringLiteral("아직 실행하지 않는 동작: alarm (지원: audit, webhook)"));
  EXPECT_TRUE(a.startsWith(QStringLiteral("「알람 콘솔」 동작은 서버가 아직 실행하지 않습니다"))) << a.toStdString();
  EXPECT_TRUE(a.contains(QStringLiteral("웹훅"))) << a.toStdString();
  EXPECT_TRUE(ruleRejectionText(QStringLiteral("이름이 비었다")).isEmpty());  // 다른 400 은 그대로 둔다
}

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
  EXPECT_EQ(j["actions"][1], json({{"type", "preset"}, {"camera", "a"}, {"preset", "2"}, {"home_s", 30}}));
  EXPECT_FALSE(j.contains("sop"));
  EXPECT_FALSE(j.contains("updated_us"));  // 서버가 주는 값은 보내지 않는다
  EXPECT_EQ(ruleFromJson(j), r);
  // 트리거 값(라인 방향 · IO 입력) · 공휴일 · 동작 값 · 대응 절차(받은 그대로 돌려보냄)
  Rule full = r;
  full.triggers << QStringLiteral("camera.line") << QStringLiteral("camera.io");
  full.line_direction = QStringLiteral("b_to_a");
  full.io_input = QStringLiteral("2");
  full.schedule.holidays = true;
  full.sop_json = QStringLiteral(R"([{"text":"경광등 확인"}])");
  Action relay = defaultAction(QStringLiteral("relay"));
  relay.camera = QStringLiteral("a");
  relay.output_name = QStringLiteral("경광등");
  Action hook = defaultAction(QStringLiteral("webhook"));
  hook.url = QStringLiteral("https://hub.example/nvr");
  hook.target = QStringLiteral("통합관제");
  Action mail = defaultAction(QStringLiteral("notify"));
  mail.channel = QStringLiteral("mail_sms");
  mail.to = QStringLiteral("당직자");
  mail.delay_min = 5;
  Action rec = defaultAction(QStringLiteral("record"));
  rec.clip = false;
  full.actions << relay << hook << mail << rec << defaultAction(QStringLiteral("audit"));
  const json fj = ruleToJson(full);
  EXPECT_EQ(fj["triggers"][2]["direction"], "b_to_a");
  EXPECT_EQ(fj["triggers"][3]["input"], "2");
  EXPECT_EQ(fj["conditions"]["schedule"]["holidays"], true);
  EXPECT_EQ(fj["sop"], json::array({{{"text", "경광등 확인"}}}));
  EXPECT_EQ(fj["actions"][3]["name"], "통합관제");
  EXPECT_EQ(fj["actions"][4]["channel"], "mail_sms");
  EXPECT_EQ(fj["actions"][5]["clip"], false);
  EXPECT_EQ(ruleFromJson(fj), full);
  EXPECT_EQ(full.sopCount(), 1);
  EXPECT_EQ(ruleFromJson({{"id", "x"}, {"updated_us", 77}}).updated_us, 77);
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
  EXPECT_EQ(summary(r), QStringLiteral("침입 · 끊김 → 알람 · PTZ 프리셋"));
  EXPECT_EQ(scheduleText(r.schedule), QStringLiteral("월–금 22:00 ~ 06:00"));
  Schedule holiday = r.schedule;
  holiday.holidays = true;
  EXPECT_EQ(scheduleText(holiday), QStringLiteral("월–금 22:00 ~ 06:00 · 공휴일 종일"));
  EXPECT_EQ(scheduleText(Schedule{}), QStringLiteral("항상"));
  EXPECT_EQ(actionTitle(r.actions[1], dir()), QStringLiteral("정문 PTZ-01 프리셋 2"));
  EXPECT_EQ(actionDetail(r.actions[1], dir()), QStringLiteral("30초 후 홈"));
  EXPECT_TRUE(matches(r, QStringLiteral("주차장")));
  EXPECT_TRUE(matches(r, QStringLiteral("프리셋")));
  EXPECT_FALSE(matches(r, QStringLiteral("비상벨")));
  EXPECT_TRUE(matches(r, QStringLiteral("  ")));
  EXPECT_EQ(prioritySymbol(kPriorityHigh), QStringLiteral("▲"));
  EXPECT_EQ(triggerKind(QStringLiteral("x.unknown")).label, QStringLiteral("x.unknown"));
}

// 동작 줄 · 목록 요약 · 트리거 이름이 캔버스 글과 같은 모양
TEST(RulesLogic, CanvasTextsForActionsAndTriggers) {
  const Directory d = dir();
  Action rec = defaultAction(QStringLiteral("record"));
  EXPECT_EQ(actionTitle(rec, d), QStringLiteral("이벤트 녹화 + 클립"));
  EXPECT_EQ(actionDetail(rec, d), QStringLiteral("−5초 · +30초"));
  rec.clip = false;
  EXPECT_EQ(actionTitle(rec, d), QStringLiteral("이벤트 녹화만"));
  Action preset = defaultAction(QStringLiteral("preset"));
  preset.camera = QStringLiteral("a");
  preset.preset = QStringLiteral("3");
  preset.preset_name = QStringLiteral("경비실");
  preset.home_s = 0;
  EXPECT_EQ(actionTitle(preset, d), QStringLiteral("정문 PTZ-01 프리셋 3"));
  EXPECT_EQ(actionDetail(preset, d), QStringLiteral("경비실"));
  Action relay = defaultAction(QStringLiteral("relay"));
  relay.camera = QStringLiteral("a");
  relay.output_name = QStringLiteral("경광등");
  EXPECT_EQ(actionTitle(relay, d), QStringLiteral("릴레이 1 — 경광등"));
  EXPECT_EQ(actionDetail(relay, d), QStringLiteral("10초"));
  Action hook = defaultAction(QStringLiteral("webhook"));
  hook.url = QStringLiteral("https://hub.example/nvr");
  EXPECT_EQ(actionTitle(hook, d), QStringLiteral("웹훅 → hub.example"));
  hook.target = QStringLiteral("통합관제");
  EXPECT_EQ(actionTitle(hook, d), QStringLiteral("웹훅 → 통합관제"));
  EXPECT_EQ(actionDetail(hook, d), QStringLiteral("재시도 3회"));
  Action mail = defaultAction(QStringLiteral("notify"));
  mail.channel = QStringLiteral("mail_sms");
  mail.to = QStringLiteral("당직자");
  mail.delay_min = 5;
  EXPECT_EQ(actionTitle(mail, d), QStringLiteral("메일 · SMS 당직자"));
  EXPECT_EQ(actionDetail(mail, d), QStringLiteral("5분 미처리 시"));
  mail.delay_min = 0;
  EXPECT_EQ(actionDetail(mail, d), QStringLiteral("즉시"));
  mail.address = QStringLiteral("facility@");
  EXPECT_EQ(actionDetail(mail, d), QStringLiteral("facility@"));
  EXPECT_EQ(actionTitle(defaultAction(QStringLiteral("layout")), d), QStringLiteral("알람 모니터 화면 전환"));
  EXPECT_EQ(actionDetail(defaultAction(QStringLiteral("layout")), d), QStringLiteral("없으면 주 창 팝업"));
  EXPECT_EQ(actionTitle(defaultAction(QStringLiteral("audit")), d), QStringLiteral("감사 경보"));
  EXPECT_EQ(actionDetail(defaultAction(QStringLiteral("audit")), d), QStringLiteral("S20"));
  EXPECT_EQ(actionDetail(defaultAction(QStringLiteral("alarm")), d), QStringLiteral("S16"));

  Rule r;
  r.triggers = {QStringLiteral("auth.login_failed")};
  Action boss = defaultAction(QStringLiteral("notify"));
  boss.to = QStringLiteral("보안관리자");
  r.actions = {defaultAction(QStringLiteral("audit")), boss};
  EXPECT_EQ(summary(r), QStringLiteral("로그인 실패 → 감사 경보 · 메일 보안관리자"));
  r.triggers = {QStringLiteral("camera.motion")};
  r.actions = {rec};
  EXPECT_EQ(summary(r), QStringLiteral("모션 → 이벤트 녹화만"));
  EXPECT_EQ(triggerLabel(r, QStringLiteral("camera.line")), QStringLiteral("라인 통과 — 방향 A→B"));
  r.line_direction = QStringLiteral("both");
  EXPECT_EQ(triggerLabel(r, QStringLiteral("camera.line")), QStringLiteral("라인 통과 — 방향 양방향"));
  EXPECT_EQ(triggerLabel(r, QStringLiteral("camera.io")), QStringLiteral("IO 입력 1"));
  EXPECT_EQ(triggerLabel(r, QStringLiteral("camera.motion")), QStringLiteral("모션 감지"));
}

// 시험 이벤트 줄 · 마지막 저장 시각 글
TEST(RulesLogic, TestEventAndSavedAtTexts) {
  const QTimeZone z = QTimeZone::UTC;
  TestEvent e = ev(QStringLiteral("camera.intrusion"), QStringLiteral("b"), us(2026, 10, 20, 23, 10, z));
  EXPECT_EQ(testEventText(e, dir(), z), QStringLiteral("주차 BulletCam7 · 침입 · 23:10"));
  e.object = QStringLiteral("person");
  e.duration_us = 4'000'000;
  EXPECT_EQ(testEventText(e, dir(), z), QStringLiteral("주차 BulletCam7 · 침입 · 사람 · 4초 · 23:10"));
  EXPECT_EQ(savedAtText(0, us(2026, 10, 20, 15, 0, z), z), QString());
  EXPECT_EQ(savedAtText(us(2026, 10, 20, 14, 20, z), us(2026, 10, 20, 15, 0, z), z), QStringLiteral("14:20"));
  EXPECT_EQ(savedAtText(us(2026, 10, 18, 14, 20, z), us(2026, 10, 20, 15, 0, z), z), QStringLiteral("10-18 14:20"));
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

// 서버 이벤트는 motion · input 이름(onvif/pullpoint.cpp eventKind), 객체는 data.object — 서버 rule_engine 과 같게 본다
TEST(RulesLogic, PickTestEventReadsServerEventShape) {
  Rule r = sample();
  r.triggers = {QStringLiteral("camera.motion")};
  r.scope = Scope{true, {}, {}, {}};
  r.schedule.always = true;
  const json events = {{"events", json::array({
                                      {{"id", "1"}, {"type", "motion"}, {"camera_id", "b"}, {"start_us", 300},
                                       {"object", "car"}, {"data", {{"object", "person"}}}},
                                      {{"id", "2"}, {"type", "input"}, {"camera_id", "c"}, {"start_us", 400}},
                                  })}};
  TestEvent e = pickTestEvent(r, events, dir(), 5000);
  EXPECT_TRUE(e.real);
  EXPECT_EQ(e.type, QStringLiteral("camera.motion"));
  EXPECT_EQ(e.camera, QStringLiteral("b"));
  EXPECT_EQ(e.object, QStringLiteral("person"));
  const QTimeZone z = QTimeZone::UTC;
  EXPECT_TRUE(dryRun(r, e, dir(), z).steps[0].ok);
  // 객체 조건 — 윗단 object 가 아니라 data.object 로 판정한다(rule_engine evaluateRule)
  r.object = QStringLiteral("person");
  EXPECT_TRUE(dryRun(r, e, dir(), z).pass);
  r.object = QStringLiteral("car");
  EXPECT_FALSE(dryRun(r, e, dir(), z).pass);
  r.object.clear();
  // input → camera.io
  r.triggers = {QStringLiteral("camera.io")};
  e = pickTestEvent(r, events, dir(), 5000);
  EXPECT_TRUE(e.real);
  EXPECT_EQ(e.type, QStringLiteral("camera.io"));
  EXPECT_EQ(e.camera, QStringLiteral("c"));
  EXPECT_TRUE(dryRun(r, e, dir(), z).steps[0].ok);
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
