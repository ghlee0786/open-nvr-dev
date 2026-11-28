// 알람 콘솔(S16) 순수 계산 시험 — 알람 행 해석 · 목록 모양 · 이벤트 60초 묶음 · 정렬 · 자동 상위 보고 · 대기 표기
// · 모두 확인 영향 범위 · 처리 내역 필터.
#include <QDateTime>
#include <gtest/gtest.h>

#include "screens/alarm/alarm_logic.h"

using namespace nvr::client::screens::alarm;
using nlohmann::json;

namespace {

constexpr qint64 kSec = 1'000'000;

json ev(const char* id, const char* cam, const char* type, int sev, qint64 at, qint64 acked = 0) {
  return {{"id", id}, {"camera_id", cam}, {"type", type}, {"severity", sev}, {"start_us", at}, {"acked_us", acked}};
}

}  // namespace

TEST(AlarmLogic, ParsesAlarmRow) {
  const auto a = alarmFromJson({{"id", "a1"},
                                {"event_id", "e1"},
                                {"camera", "c1"},
                                {"type", "intrusion"},
                                {"rule_id", "r1"},
                                {"severity", 3},
                                {"state", "claimed"},
                                {"owner", "kim"},
                                {"opened_us", 100},
                                {"count", 3}});
  ASSERT_TRUE(a.has_value());
  EXPECT_EQ(a->camera, QStringLiteral("c1"));  // camera_id 가 없으면 camera
  EXPECT_EQ(a->event_ids, QStringList{QStringLiteral("e1")});
  EXPECT_EQ(a->state, QStringLiteral("claimed"));
  EXPECT_EQ(a->count, 3);
  EXPECT_TRUE(a->acked);  // 담당자가 있으면 누군가 확인했다
  EXPECT_FALSE(alarmFromJson({{"camera_id", "c1"}}).has_value());
  const auto b = alarmFromJson({{"id", "a2"}, {"camera_id", "c2"}, {"start_us", 7}});
  ASSERT_TRUE(b.has_value());
  EXPECT_EQ(b->opened_us, 7);
  EXPECT_EQ(b->state, QStringLiteral("open"));
  EXPECT_EQ(b->count, 1);
  EXPECT_FALSE(b->acked);
}

TEST(AlarmLogic, AcceptsListShapes) {
  const json row = {{"id", "a1"}, {"camera_id", "c1"}};
  EXPECT_EQ(alarmsFromJson(json::array({row})).size(), 1);
  EXPECT_EQ(alarmsFromJson({{"items", json::array({row, row})}}).size(), 2);
  EXPECT_EQ(alarmsFromJson({{"alarms", json::array({row})}}).size(), 1);
  EXPECT_TRUE(alarmsFromJson(json::object()).isEmpty());
}

TEST(AlarmLogic, GroupsRepeatedEventsWithinSixtySeconds) {
  const json body = {{"events", json::array({ev("e1", "c1", "motion", 2, 100 * kSec), ev("e2", "c1", "motion", 3, 130 * kSec),
                                             ev("e3", "c1", "motion", 2, 160 * kSec),  // 첫 이벤트부터 60초 — 묶음
                                             ev("e4", "c1", "motion", 2, 161 * kSec),  // 61초 — 새 묶음
                                             ev("e5", "c1", "tamper", 1, 120 * kSec),  // 유형이 다르다
                                             ev("e6", "c2", "motion", 1, 110 * kSec),  // 카메라가 다르다
                                             ev("e7", "c1", "motion", 3, 105 * kSec, 200 * kSec)})}};  // 확인됨 — 빠진다
  const QList<Alarm> out = alarmsFromEvents(body);
  ASSERT_EQ(out.size(), 4);
  EXPECT_EQ(out[0].id, QStringLiteral("e1"));
  EXPECT_EQ(out[0].count, 3);
  EXPECT_EQ(out[0].event_ids, (QStringList{QStringLiteral("e1"), QStringLiteral("e2"), QStringLiteral("e3")}));
  EXPECT_EQ(out[0].severity, 3);  // 묶음의 가장 높은 심각도
  EXPECT_EQ(out[0].opened_us, 100 * kSec);
  EXPECT_EQ(out[1].id, QStringLiteral("e6"));
  EXPECT_EQ(out[2].id, QStringLiteral("e5"));
  EXPECT_EQ(out[3].id, QStringLiteral("e4"));
  EXPECT_EQ(out[3].count, 1);
}

TEST(AlarmLogic, HistoryFromAckedEvents) {
  json acked = ev("e1", "c1", "motion", 2, 100, 500);
  acked["acked_by"] = "park";
  acked["ack_memo"] = "윗단 메모";  // 서버 모양이 아니다 — 읽지 않는다
  acked["data"] = {{"ack_memo", "바람에 흔들림"}};
  const QList<Alarm> h = historyFromEvents({{"events", json::array({acked, ev("e2", "c1", "motion", 2, 100)})}});
  ASSERT_EQ(h.size(), 1);
  EXPECT_EQ(h[0].closed_us, 500);
  EXPECT_EQ(h[0].owner, QStringLiteral("park"));
  EXPECT_EQ(h[0].memo, QStringLiteral("바람에 흔들림"));  // 확인 메모는 data.ack_memo
  EXPECT_EQ(h[0].state, QStringLiteral("resolved"));
}

TEST(AlarmLogic, SortsBySeverityThenOldest) {
  auto make = [](const char* id, int sev, qint64 at) {
    Alarm a;
    a.id = QString::fromLatin1(id);
    a.severity = sev;
    a.opened_us = at;
    return a;
  };
  QList<Alarm> q{make("normal", 1, 10), make("crit-new", 3, 50), make("high", 2, 5), make("crit-old", 4, 20)};
  sortQueue(q);
  QStringList ids;
  for (const Alarm& a : q) ids << a.id;
  EXPECT_EQ(ids, (QStringList{QStringLiteral("crit-old"), QStringLiteral("crit-new"), QStringLiteral("high"), QStringLiteral("normal")}));
}

// 설계 문서 S16-01 "심각도 → 오래된 순" — 담당자(내 담당 · 미배정 · 다른 사람)는 순서를 바꾸지 않는다
TEST(AlarmLogic, OwnerDoesNotChangeOrder) {
  auto make = [](const char* id, int sev, qint64 at, const char* owner) {
    Alarm a;
    a.id = QString::fromLatin1(id);
    a.severity = sev;
    a.opened_us = at;
    a.owner = QString::fromUtf8(owner);
    return a;
  };
  QList<Alarm> q{make("a5", 1, 10, ""), make("a4", 2, 20, "김관제"), make("a3", 2, 40, ""), make("a2", 3, 50, ""),
                 make("a1", 3, 60, "me"), make("a6", 3, 30, "")};
  sortQueue(q);
  QStringList ids;
  for (const Alarm& a : q) ids << a.id;
  EXPECT_EQ(ids, (QStringList{QStringLiteral("a6"), QStringLiteral("a2"), QStringLiteral("a1"), QStringLiteral("a4"), QStringLiteral("a3"),
                              QStringLiteral("a5")}));
}

// 알람 번호 — 서버 number · no, 숫자 id 면 AL-0231, 그 밖은 id
TEST(AlarmLogic, AlarmNumberFromServerOrNumericId) {
  const auto numeric = alarmFromJson({{"id", 231}, {"camera_id", "c1"}});
  ASSERT_TRUE(numeric.has_value());
  EXPECT_EQ(numeric->id, QStringLiteral("231"));
  EXPECT_EQ(alarmNumber(*numeric), QStringLiteral("AL-0231"));
  const auto named = alarmFromJson({{"id", "9f1c"}, {"no", "AL-0007"}});
  ASSERT_TRUE(named.has_value());
  EXPECT_EQ(alarmNumber(*named), QStringLiteral("AL-0007"));
  const auto other = alarmFromJson({{"id", "9f1c"}});
  EXPECT_EQ(alarmNumber(*other), QStringLiteral("9f1c"));
  EXPECT_EQ(alarmNumber(*alarmFromJson({{"id", "12345"}})), QStringLiteral("AL-12345"));
}

// 순환 칩(S2-06) — 꺼짐 · 미처리 심각이면 멈춤 · 심각이 닫히거나 입력 뒤 30초 동안은 재개 대기 · 그 뒤 순환 중
TEST(AlarmLogic, RotationChipFollowsResumeRule) {
  EXPECT_EQ(rotationChip(false, true, true, -1).state, Rotation::Off);
  EXPECT_EQ(rotationChip(true, true, true, -1).state, Rotation::Held);
  EXPECT_EQ(rotationChip(true, false, true, -1).state, Rotation::Running);  // 알람에 멈추지 않는 순환
  EXPECT_EQ(rotationChip(true, true, false, -1).state, Rotation::Running);  // 심각이 닫힌 적도 입력도 없음
  const RotationChip just = rotationChip(true, true, false, 0);
  EXPECT_EQ(just.state, Rotation::Resuming);
  EXPECT_EQ(just.resume_in_s, 30);
  EXPECT_EQ(rotationText(just), QStringLiteral("순환 재개 30초"));
  EXPECT_EQ(rotationChip(true, true, false, 29 * kSec + 1).resume_in_s, 1);
  EXPECT_EQ(rotationChip(true, true, false, 30 * kSec).state, Rotation::Running);
  EXPECT_EQ(rotationText(rotationChip(true, true, true, 0)), QStringLiteral("순환 멈춤"));
  EXPECT_EQ(rotationText(rotationChip(false, true, true, 0)), QStringLiteral("순환 꺼짐"));
  EXPECT_EQ(rotationText(rotationChip(true, true, false, 40 * kSec)), QStringLiteral("순환 중"));
}

TEST(AlarmLogic, SeverityAndNames) {
  EXPECT_EQ(severitySymbol(3), QStringLiteral("◆"));
  EXPECT_EQ(severitySymbol(2), QStringLiteral("▲"));
  EXPECT_EQ(severitySymbol(0), QStringLiteral("●"));
  EXPECT_EQ(severityName(5), QStringLiteral("심각"));
  EXPECT_EQ(typeName(QStringLiteral("camera.online")), QStringLiteral("카메라 연결"));
  EXPECT_EQ(typeName(QStringLiteral("x.unknown")), QStringLiteral("x.unknown"));
  EXPECT_EQ(resultName(QStringLiteral("false_alarm")), QStringLiteral("오경보"));
  EXPECT_FALSE(memoValid(QStringLiteral("   ")));
  EXPECT_TRUE(memoValid(QStringLiteral(" 조치 ")));
}

// ⇧ 상위 보고는 서버 state 만 — 캔버스 AL-0224(보통 · 미배정 9분 18초)에는 ⇧ 가 없다
TEST(AlarmLogic, EscalationFollowsServerStateAndWaitText) {
  Alarm a;
  a.opened_us = 1000 * kSec;
  EXPECT_FALSE(escalated(a));  // 미배정이 오래되어도 서버가 상위 보고하기 전에는 표시하지 않는다
  a.owner = QStringLiteral("kim");
  a.state = QStringLiteral("claimed");
  EXPECT_FALSE(escalated(a));
  a.state = QStringLiteral("escalated");
  EXPECT_TRUE(escalated(a));
  EXPECT_EQ(waitText(0, 35 * kSec), QStringLiteral("대기 35초"));
  EXPECT_EQ(waitText(0, 72 * kSec), QStringLiteral("대기 1분 12초"));
  EXPECT_EQ(waitText(0, 7380 * kSec), QStringLiteral("대기 2시간 3분"));
}

TEST(AlarmLogic, AckAllImpact) {
  auto make = [](int sev, const char* owner, bool acked) {
    Alarm a;
    a.severity = sev;
    a.owner = QString::fromLatin1(owner);
    a.acked = acked;
    return a;
  };
  // 정보 수준(● 보통)만 한 번에 — ◆ 심각 2 · ▲ 높음 1 은 하나씩(설계 결정 "정보 이벤트만 한 번에 확인")
  const QList<Alarm> q{make(3, "", false), make(3, "", false), make(2, "", false), make(2, "kim", true),
                       make(1, "me", true), make(1, "", false), make(0, "", false)};
  const AckAllImpact i = ackAllImpact(q, QStringLiteral("me"));
  EXPECT_EQ(i.targets, 2);
  EXPECT_EQ(i.held, 3);
  EXPECT_EQ(i.skipped, 1);
  EXPECT_FALSE(bulkAckable(q[0]));
  EXPECT_FALSE(bulkAckable(q[2]));
  EXPECT_TRUE(bulkAckable(q[5]));
  EXPECT_EQ(countMine(q, QStringLiteral("me")), 1);
  const QString text = ackAllImpactText(i);
  EXPECT_TRUE(text.contains(QStringLiteral("● 보통(정보) 알람 2건"))) << text.toStdString();
  EXPECT_TRUE(text.contains(QStringLiteral("◆ 심각 · ▲ 높음 3건은 한 번에 확인하지 않습니다"))) << text.toStdString();
  EXPECT_TRUE(text.contains(QStringLiteral("다른 사람 담당 1건"))) << text.toStdString();
}

TEST(AlarmLogic, HistoryFilter) {
  const qint64 now = 10 * 24 * 3600 * kSec, today = now - 3600 * kSec;
  HistoryFilter f;
  EXPECT_EQ(historyRange(f, now, today).first, today);
  f.range = HistoryFilter::Range::Day;
  EXPECT_EQ(historyRange(f, now, today).first, now - 24 * 3600 * kSec);
  f.range = HistoryFilter::Range::Week;
  EXPECT_EQ(historyRange(f, now, today).first, now - 7 * 24 * 3600 * kSec);
  EXPECT_GT(historyRange(f, now, today).second, now);

  Alarm a;
  a.camera = QStringLiteral("c9");
  a.type = QStringLiteral("camera.offline");
  a.state = QStringLiteral("false_alarm");
  a.memo = QStringLiteral("바람에 흔들림");
  HistoryFilter g;
  EXPECT_TRUE(matchesHistory(a, g, QStringLiteral("후문 BulletCam9")));
  g.state = QStringLiteral("resolved");
  EXPECT_FALSE(matchesHistory(a, g, QStringLiteral("후문 BulletCam9")));
  g.state = QStringLiteral("false_alarm");
  g.text = QStringLiteral("bulletcam9");
  EXPECT_TRUE(matchesHistory(a, g, QStringLiteral("후문 BulletCam9")));  // 대소문자 무시
  g.text = QStringLiteral("연결 끊김");
  EXPECT_TRUE(matchesHistory(a, g, QString()));  // 유형 이름
  g.text = QStringLiteral("흔들림");
  EXPECT_TRUE(matchesHistory(a, g, QString()));  // 메모
  g.text = QStringLiteral("정문");
  EXPECT_FALSE(matchesHistory(a, g, QStringLiteral("후문 BulletCam9")));
}

TEST(AlarmLogic, ParsesOptionalSopNearbyQuickMemos) {
  const auto a = alarmFromJson({{"id", "a1"},
                                {"camera_id", "c1"},
                                {"type", "intrusion"},
                                {"summary", "사람 1"},
                                {"sop", json::array({"하나", {{"label", "둘"}, {"done", true}}, 3})},
                                {"nearby_camera_ids", json::array({"c2", "", "c1", "c3"})},
                                {"quick_memos", json::array({"순찰"})}});
  ASSERT_TRUE(a);
  EXPECT_EQ(a->summary, QStringLiteral("사람 1"));
  ASSERT_EQ(a->sop.size(), 2);
  EXPECT_EQ(a->sop[0].label, QStringLiteral("하나"));
  EXPECT_FALSE(a->sop[0].done);
  EXPECT_TRUE(a->sop[1].done);
  // 인접 카메라 — 알람 카메라가 맨 앞, 겹침 · 빈 값은 빠진다
  EXPECT_EQ(nearbyCameras(*a), (QStringList{QStringLiteral("c1"), QStringLiteral("c2"), QStringLiteral("c3")}));
  EXPECT_EQ(quickMemos(*a), QStringList{QStringLiteral("순찰")});
  // sop_json 은 JSON 문자열이어도 받는다
  const auto b = alarmFromJson({{"id", "b"}, {"type", "tamper"}, {"sop_json", R"(["가림 확인","각도 복구"])"}});
  ASSERT_TRUE(b);
  EXPECT_EQ(b->sop.size(), 2);
  EXPECT_EQ(quickMemos(*b), (QStringList{QStringLiteral("순찰조 각도 복구"), QStringLiteral("이물 제거")}));
  EXPECT_TRUE(nearbyCameras(*b).isEmpty());
}

TEST(AlarmLogic, MemoSopAndHandoverTexts) {
  EXPECT_EQ(appendMemo(QString(), QStringLiteral("순찰조 출동")), QStringLiteral("순찰조 출동"));
  EXPECT_EQ(appendMemo(QStringLiteral("  "), QStringLiteral("가")), QStringLiteral("가"));
  EXPECT_EQ(appendMemo(QStringLiteral("가"), QStringLiteral("나")), QStringLiteral("가, 나"));
  EXPECT_EQ(sopProgress({true, true, false, false, false}, 5), QStringLiteral("2/5"));
  EXPECT_EQ(sopProgress({}, 3), QStringLiteral("0/3"));
  EXPECT_EQ(handoverConfirmText(2), QStringLiteral("내 담당 2건이 넘어가고 이 관제석은 조작 잠금됩니다."));
  // 반복 재생 시작 = 이벤트 5초 전, 밀리초까지
  const qint64 at = QDateTime(QDate(2026, 10, 24), QTime(2, 41, 18)).toMSecsSinceEpoch() * 1000;
  EXPECT_EQ(replayStartText(at), QStringLiteral("02:41:13.000"));
  // 반복 구간 — 서버 끝이 없으면 이벤트 뒤 30초, 있으면 그 끝, 어느 쪽이든 최대 60초
  EXPECT_EQ(replayWindow(100 * kSec), std::make_pair(95 * kSec, 130 * kSec));
  EXPECT_EQ(replayWindow(100 * kSec, 110 * kSec), std::make_pair(95 * kSec, 110 * kSec));
  EXPECT_EQ(replayWindow(100 * kSec, 400 * kSec), std::make_pair(95 * kSec, 155 * kSec));
  // 다음 근무자 이름 — 표시 이름의 사람 이름
  EXPECT_EQ(personName(QStringLiteral("박야간 · 관제 2조"), QStringLiteral("park")), QStringLiteral("박야간"));
  EXPECT_EQ(personName(QString(), QStringLiteral("park")), QStringLiteral("park"));
}
