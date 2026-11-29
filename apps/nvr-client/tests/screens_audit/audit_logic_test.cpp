// 감사(S20) 순수 논리 시험 — 감사 행 → 탭별 표 행(감사 로그 · 열람 · 반출 · 파기 대장) · 기간 · 조회 경로 · 체인 검증 글자.
#include <gtest/gtest.h>

#include "screens/audit/audit_logic.h"
#include "screens_audit/audit_fixture.h"

using namespace nvr::client::screens::audit;
namespace fx = nvr::client::test::audit;
using nlohmann::json;

namespace {

QList<AuditRow> all() {
  json rows = fx::canvasLog();
  for (const json& r : fx::ledgerExtra()) rows.push_back(r);
  std::sort(rows.begin(), rows.end(), [](const json& a, const json& b) { return a["seq"] > b["seq"]; });
  return parseRows(rows);
}

}  // namespace

TEST(AuditLogic, ParsesServerRow) {
  const QList<AuditRow> rows = parseRows(fx::canvasLog());
  ASSERT_EQ(rows.size(), 11);
  EXPECT_EQ(rows[0].seq, 48213);
  EXPECT_EQ(rows[0].username, QStringLiteral("park.op"));
  EXPECT_EQ(rows[0].category, QStringLiteral("view"));
  EXPECT_EQ(rows[0].chain.size(), 64);
  EXPECT_TRUE(rows[0].detail.is_object());
  EXPECT_TRUE(rows[3].target.isEmpty());  // null → 빈 값
  EXPECT_TRUE(parseRows(json::object()).isEmpty());
}

// 캔버스 Audit.dc.html defs.log.data 11행 그대로(글자 하나까지)
TEST(AuditLogic, LogRowsMatchCanvasColumns) {
  const auto rows = buildRows(Tab::Log, parseRows(fx::canvasLog()), fx::seoul());
  ASSERT_EQ(rows.size(), 11);
  EXPECT_EQ(tabColumns(Tab::Log).size(), 7);
  const QList<QStringList> canvas = {
      {"10-23 14:31:02", "park.op · 10.0.1.23", "영상", "재생", "BulletCam1 · 10-23 09:00–09:20", "✕ 실패", "권한 없음 · 101호 재생 거부 규칙"},
      {"10-23 14:28:40", "kim.operator · 10.0.1.22", "반출", "내보내기 · 암호화 원본", "정문 PTZ-01 외 1 · 14:03–14:08", "✓ 성공",
       "수사 협조 공문 2026-1023-17호 · SHA-256 9f2c…a1"},
      {"10-23 14:20:13", "admin · 10.0.1.10", "설정", "세그먼트 길이 4→6초", "정문 PTZ-01", "✓ 성공", ""},
      {"10-23 14:02:55", "choi.op · 10.0.1.24", "인증", "로그인", "—", "✕ 실패", "5회째 → 계정 10분 잠금"},
      {"10-23 13:47:10", "admin · 10.0.1.10", "권한", "프로파일 변경", "정문 관제요원", "✓ 성공", "101호 재생 거부 추가 · 세션 1개 끊김"},
      {"10-23 11:15:31", "kim.operator · 10.0.1.22", "영상", "PTZ 제어", "정문 PTZ-01", "✓ 성공", "프리셋 2 · 우선순위 60"},
      {"10-23 09:00:01", "system", "시스템", "암호 모듈 자가시험", "kcrypto 1.0.0", "✓ 성공", "KAT 14 · 무결성 일치"},
      {"10-23 00:05:00", "system", "파기", "보존기간 경과 삭제", "2026-09-22 · 48대", "✓ 성공", "파일 1,152 · DEK 48 삭제"},
      {"10-22 23:58:12", "lee.sec · 10.0.1.11", "권한", "사용자 잠금 해제", "choi.op", "✓ 성공", "본인 확인 후"},
      {"10-22 18:02:40", "admin · 10.0.1.10", "설정", "오디오 녹음 잠금 해제 시도", "로비 DomeCam1", "✕ 실패", "사유 미입력"},
      {"10-11 03:12:44", "system", "시스템", "장애 조치 A→B", "epoch 6", "✓ 성공", "하트비트 3회 실패 + 증인 확인"},
  };
  for (int i = 0; i < canvas.size(); ++i) EXPECT_EQ(rows[i].cells, canvas[i]) << "row " << i;
  EXPECT_TRUE(rows[0].fail);
  EXPECT_FALSE(rows[1].fail);
  EXPECT_EQ(rows[0].seq, 48213);
  // 상세 = 캔버스처럼 열 7개 · 칸 값 그대로(빈 칸 "—"). 전체 시각 · 행위 코드 · detail 원문은 툴팁으로만.
  ASSERT_EQ(rows[0].detail.size(), 7);
  EXPECT_EQ(rows[0].detail[0], qMakePair(QStringLiteral("시각"), QStringLiteral("10-23 14:31:02")));
  EXPECT_EQ(rows[0].detail[3].second, QStringLiteral("재생"));
  EXPECT_EQ(rows[0].detail[6].first, QStringLiteral("사유 · 세부"));
  EXPECT_EQ(rows[2].detail[6].second, QStringLiteral("—"));
  EXPECT_EQ(rows[0].detail_tips[0], QStringLiteral("2026-10-23 14:31:02"));
  EXPECT_EQ(rows[0].detail_tips[3], QStringLiteral("playback.view"));
  EXPECT_TRUE(rows[0].detail_tips[6].contains(QStringLiteral("camera_name")));
  // 대장 상세도 열 7개뿐
  for (Tab t : {Tab::View, Tab::Export, Tab::Destroy})
    for (const auto& r : buildRows(t, parseRows(fx::canvasLog()), fx::seoul(), fx::nowUs())) EXPECT_EQ(r.detail.size(), 7);
  int fails = 0;
  for (const auto& r : rows) fails += r.fail ? 1 : 0;
  EXPECT_EQ(fails, 3);
}

TEST(AuditLogic, ViewLedgerSkipsLiveViewing) {
  const auto rows = buildRows(Tab::View, all(), fx::seoul());
  ASSERT_EQ(rows.size(), 2);
  EXPECT_EQ(rows[0].cells, (QStringList{QStringLiteral("10-23 14:31:02"), QStringLiteral("park.op · 10.0.1.23"),
                                        QStringLiteral("BulletCam1"), QStringLiteral("10-23 09:00–09:20"),
                                        QStringLiteral("0초"), QStringLiteral("재생(S4)"), QStringLiteral("✕ 실패")}));
  EXPECT_EQ(rows[1].cells[4], QStringLiteral("6분 40초"));
  EXPECT_EQ(rows[1].cells[5], QStringLiteral("이벤트 재생(S4)"));
  EXPECT_EQ(rows[1].cells[6], QStringLiteral("✓ 완료"));
  EXPECT_EQ(resultColumn(Tab::View), 6);
}

TEST(AuditLogic, ExportLedgerGroupsByJob) {
  const auto rows = buildRows(Tab::Export, all(), fx::seoul(), fx::nowUs());
  ASSERT_EQ(rows.size(), 3);
  EXPECT_EQ(rows[0].cells, (QStringList{QStringLiteral("10-23 14:28:40"), QStringLiteral("EX-1023-03"), QStringLiteral("수사 협조"),
                                        QStringLiteral("kim.operator · 승인 admin"),
                                        QStringLiteral("정문 PTZ-01 외 1 · 14:03–14:08"), QStringLiteral("✓ 제공됨"),
                                        QStringLiteral("SHA-256 9f2c…a1 · 암호화 원본")}));
  EXPECT_EQ(rows[0].seqs, (QList<qint64>{48212, 48188, 48187}));
  EXPECT_EQ(rows[0].seq, 48212);
  EXPECT_EQ(rows[1].cells[2], QStringLiteral("정보주체 열람 요구"));
  EXPECT_EQ(rows[1].cells[3], QStringLiteral("lee.sec · 결재 대기"));
  EXPECT_EQ(rows[1].cells[4], QStringLiteral("로비 DomeCam1 · 10-21 18:00–18:10"));
  EXPECT_EQ(rows[1].cells[5], QStringLiteral("! 결재 대기 · D-8"));
  EXPECT_EQ(markOf(rows[1].cells[5]), Mark::Warn);
  EXPECT_EQ(rows[2].cells[5], QStringLiteral("✕ 반려"));
  EXPECT_EQ(rows[2].cells[3], QStringLiteral("kim.operator · 반려 admin"));
  EXPECT_EQ(rows[2].cells[6], QStringLiteral("공문 미첨부"));
  EXPECT_TRUE(rows[2].fail);
}

TEST(AuditLogic, DestroyLedgerGroupsByDay) {
  const auto rows = buildRows(Tab::Destroy, all(), fx::seoul());
  ASSERT_EQ(rows.size(), 2);
  EXPECT_EQ(rows[0].cells, (QStringList{QStringLiteral("10-23 00:04:58"), QStringLiteral("2026-09-22"), QStringLiteral("2대"),
                                        QStringLiteral("1,200"), QStringLiteral("1"), QStringLiteral("✓ 완료"), QString()}));
  EXPECT_EQ(rows[1].cells[1], QStringLiteral("2026-09-21"));
  EXPECT_EQ(rows[1].cells[4], QStringLiteral("0"));
  EXPECT_EQ(rows[1].cells[5], QStringLiteral("✕ 실패 1건"));
  EXPECT_TRUE(rows[1].fail);
}

// 서버 잠금 건너뜀 요약 rec.delete{camera, files:0, excluded_locked:n, reason:retention} 의 n 은 「그 카메라의 지금 잠금 제외 수」
// (바뀔 때만 냄 — storage_manager K9). 하루 묶음에서 더하면 부풀린다(1→2 가 3) — 카메라마다 그날 마지막 값을 쓴다(t17t K9 MINOR · 총괄).
TEST(AuditLogic, DestroyLedgerExcludedLockedIsLastValuePerCamera) {
  using fx::kst;
  const json rows = json::array({
      fx::row(9004, kst(2026, 10, 23, 0, 3, 0), "system", "", "retention", "rec.delete", "cam-01", "ok", "retention",
              {{"camera", "cam-01"}, {"files", 0}, {"excluded_locked", 2}}),
      fx::row(9003, kst(2026, 10, 23, 0, 2, 0), "system", "", "retention", "rec.delete", "cam-02", "ok", "retention",
              {{"camera", "cam-02"}, {"files", 0}, {"excluded_locked", 3}}),
      fx::row(9002, kst(2026, 10, 23, 0, 1, 0), "system", "", "retention", "rec.delete", "cam-01", "ok", "retention",
              {{"camera", "cam-01"}, {"files", 0}, {"excluded_locked", 1}}),
  });
  const auto out = buildRows(Tab::Destroy, parseRows(rows), fx::seoul());
  ASSERT_EQ(out.size(), 1);
  EXPECT_EQ(out[0].cells[6], QStringLiteral("보존 잠금 5건 제외"))
      << out[0].cells[6].toStdString();  // cam-01 의 마지막 2 + cam-02 의 3(1+2+3=6 이 아님)
}

TEST(AuditLogic, PeriodAndQuery) {
  qint64 from = 0, to = 0;
  ASSERT_TRUE(parsePeriod(QStringLiteral("2026-10-17 ~ 2026-10-23"), fx::seoul(), &from, &to));
  EXPECT_EQ(from, fx::kst(2026, 10, 17, 0, 0));
  EXPECT_EQ(to, fx::kst(2026, 10, 24, 0, 0));
  EXPECT_FALSE(parsePeriod(QStringLiteral("2026-10-23 ~ 2026-10-17"), fx::seoul(), &from, &to));
  EXPECT_FALSE(parsePeriod(QStringLiteral("어제"), fx::seoul(), &from, &to));
  EXPECT_EQ(formatPeriod(QDate(2026, 10, 17), QDate(2026, 10, 23)), QStringLiteral("2026-10-17 ~ 2026-10-23"));

  Query q;
  q.from_us = 10;
  q.to_us = 20;
  q.user = QStringLiteral("kim op");
  q.category = QStringLiteral("auth");
  EXPECT_EQ(queryPath(q), QStringLiteral("/api/v1/audit?from=10&to=20&user=kim%20op&category=auth&limit=1000"));
  q.tab = Tab::Export;  // 대장 탭은 탭이 분류를 정한다
  EXPECT_EQ(queryPath(q), QStringLiteral("/api/v1/audit?from=10&to=20&user=kim%20op&category=export&limit=1000"));
  EXPECT_EQ(exportPath(q), QStringLiteral("/api/v1/audit/export?from=10&to=20&user=kim%20op&category=export"));
  EXPECT_EQ(categoryLabels().size(), 8);

  // V4 · R8.12: 결과(쉼표 OR) · 조건 결합 · 정렬이 서버 질의 인자로 그대로 간다 — 내려받기도 같은 인자
  q.tab = Tab::Log;
  q.results = {QStringLiteral("failed"), QStringLiteral("denied")};
  q.match = QStringLiteral("any");
  q.sort = QStringLiteral("user");
  q.order = QStringLiteral("asc");
  EXPECT_EQ(queryPath(q), QStringLiteral("/api/v1/audit?from=10&to=20&user=kim%20op&category=auth&result=failed,denied&match=any&sort=user&order=asc&limit=1000"));
  EXPECT_EQ(exportPath(q), QStringLiteral("/api/v1/audit/export?from=10&to=20&user=kim%20op&category=auth&result=failed,denied&match=any&sort=user&order=asc"));
  // 감사 로그 표 열(시각 · 사용자 · 분류 · 행위 · 대상 · 결과 · 사유) → sort. 대상 · 사유 · 대장 탭은 정렬하지 않는다
  EXPECT_EQ(sortKeyOf(Tab::Log, 0), QStringLiteral("ts"));
  EXPECT_EQ(sortKeyOf(Tab::Log, 1), QStringLiteral("user"));
  EXPECT_EQ(sortKeyOf(Tab::Log, 2), QStringLiteral("category"));
  EXPECT_EQ(sortKeyOf(Tab::Log, 3), QStringLiteral("action"));
  EXPECT_EQ(sortKeyOf(Tab::Log, 4), QString());
  EXPECT_EQ(sortKeyOf(Tab::Log, 5), QStringLiteral("result"));
  EXPECT_EQ(sortKeyOf(Tab::Log, 6), QString());
  EXPECT_EQ(sortKeyOf(Tab::Export, 0), QString());
  EXPECT_EQ(categoryCode(QStringLiteral("시스템")), QStringLiteral("security"));
  EXPECT_EQ(categoryCode(QStringLiteral("전체")), QString());
  EXPECT_EQ(categoryLabel(QStringLiteral("retention")), QStringLiteral("파기"));
}

TEST(AuditLogic, VerifyTextsAndChainMark) {
  Verify v = parseVerify(fx::AuditServer().verifyBody(0, 0));
  EXPECT_EQ(v.kind, Verify::Kind::Ok);
  v.at = QStringLiteral("방금 검증");
  EXPECT_EQ(verifyTexts(v).first, QStringLiteral("✓ 체인 검증 통과"));
  EXPECT_EQ(verifyTexts(v).second, QStringLiteral("48,215행 · 방금 검증"));
  EXPECT_EQ(chainMark(48213, v).first, QStringLiteral("✓ 일치"));

  const Verify last = verifyFromRow(parseRow(fx::lastVerifyRow()), fx::seoul());
  EXPECT_EQ(last.kind, Verify::Kind::Ok);
  EXPECT_EQ(verifyTexts(last).second, QStringLiteral("48,213행 · 14:30 검증"));

  const Verify broken = parseVerify({{"ok", false}, {"rows", 200}, {"first_seq", 48000}, {"last_seq", 48200}, {"first_bad_seq", 48200}});
  EXPECT_EQ(broken.kind, Verify::Kind::Broken);
  EXPECT_TRUE(verifyTexts(broken).second.startsWith(QStringLiteral("처음 어긋난 행 #48,200")));
  EXPECT_EQ(chainMark(48213, broken).second, Mark::Bad);
  EXPECT_EQ(chainMark(48100, broken).first, QStringLiteral("✓ 일치"));

  const Verify anchor = parseVerify({{"ok", true}, {"rows", 5}, {"anchor", {{"seq", 9}, {"ok", false}, {"source", "syslog"}}}});
  EXPECT_EQ(anchor.kind, Verify::Kind::AnchorBad);
  EXPECT_EQ(verifyTexts(anchor).first, QStringLiteral("✕ 앵커 불일치"));

  Verify running;
  running.kind = Verify::Kind::Running;
  EXPECT_EQ(verifyTexts(running).first, QStringLiteral("○ 검증 중…"));
  EXPECT_EQ(verifyTexts(Verify{}).first, QStringLiteral("검증 기록 없음"));
  EXPECT_EQ(chainMark(5, Verify{}).first, QStringLiteral("— 검증 전"));

  // 사유만 있는 옛 검증 행
  AuditRow old;
  old.action = QStringLiteral("audit.verify");
  old.result = QStringLiteral("failed");
  old.reason = QStringLiteral("first_bad_seq=77");
  old.ts_us = fx::kst(2026, 10, 23, 13, 0);
  const Verify o = verifyFromRow(old, fx::seoul());
  EXPECT_EQ(o.kind, Verify::Kind::Broken);
  EXPECT_EQ(o.first_bad_seq, 77);
}

// 나눠 검증(진행 "n / N") — 구간 · 합치기 · 검증 행에서 마지막 전체 검증 찾기
TEST(AuditLogic, VerifyChunksMergeAndProgress) {
  using Range = QPair<qint64, qint64>;
  EXPECT_EQ(verifyChunks(48213, 20000), (QList<Range>{{0, 20000}, {20001, 40000}, {40001, 0}}));
  EXPECT_EQ(verifyChunks(0, 20000), (QList<Range>{{0, 0}}));
  EXPECT_EQ(verifyChunks(500, 20000), (QList<Range>{{0, 0}}));

  fx::AuditServer srv;
  Verify acc;
  for (const auto& [from, to] : verifyChunks(48213, 20000)) acc = mergeVerify(acc, parseVerify(srv.verifyBody(from, to)));
  EXPECT_EQ(acc.kind, Verify::Kind::Ok);
  EXPECT_EQ(acc.rows, 48215);
  EXPECT_EQ(acc.first_seq, 1);
  EXPECT_EQ(acc.last_seq, 48215);

  srv.verify_bad = 30000;
  Verify broken;
  broken = mergeVerify(broken, parseVerify(srv.verifyBody(0, 20000)));
  broken = mergeVerify(broken, parseVerify(srv.verifyBody(20001, 40000)));
  EXPECT_EQ(broken.kind, Verify::Kind::Broken);
  EXPECT_EQ(broken.first_bad_seq, 30000);
  EXPECT_EQ(broken.rows, 30000);

  Verify running;
  running.kind = Verify::Kind::Running;
  running.done = 31200;
  running.total = 48213;
  EXPECT_EQ(verifyTexts(running).second, QStringLiteral("31,200 / 48,213"));  // 캔버스 그대로
  running.total = 0;
  EXPECT_EQ(verifyTexts(running).second, QString());

  // 나눠 한 검증 행 3개(최근 것부터 "40001-" · "20001-40000" · "0-20000")를 합쳐 본다
  auto vrow = [&](qint64 seq, const char* target, qint64 from, qint64 to, int minute) {
    AuditRow r = parseRow(fx::row(seq, fx::kst(2026, 10, 23, 14, minute), "jung.audit", "10.0.1.30", "audit", "audit.verify",
                                  target, "ok", "", srv.verifyBody(from, to)));
    return r;
  };
  srv.verify_bad = 0;
  const QList<AuditRow> split = {vrow(48300, "40001-", 40001, 0, 42), vrow(48299, "20001-40000", 20001, 40000, 41),
                                 vrow(48298, "0-20000", 0, 20000, 40)};
  const Verify merged = verifyFromRows(split, fx::seoul());
  EXPECT_EQ(merged.kind, Verify::Kind::Ok);
  EXPECT_EQ(merged.rows, 48215);
  EXPECT_EQ(verifyTexts(merged).second, QStringLiteral("48,215행 · 14:42 검증"));
  // 전체 검증 "0-" 이 있으면 그것, 이어지지 않으면 가장 최근 행
  EXPECT_EQ(verifyFromRows({parseRow(fx::lastVerifyRow())}, fx::seoul()).rows, 48213);
  EXPECT_EQ(verifyFromRows({split[0]}, fx::seoul()).rows, 8215);
}

TEST(AuditLogic, LogTextsFromDetail) {
  AuditRow r;
  r.action = QStringLiteral("camera.update");
  r.result = QStringLiteral("ok");
  r.detail = {{"field", "retention_days"}, {"from", 30}, {"to", 60}};
  EXPECT_EQ(logActionText(r), QStringLiteral("보존 기간 30→60일"));
  r.detail = nullptr;
  EXPECT_EQ(logActionText(r), QStringLiteral("카메라 설정 변경"));
  r.action = QStringLiteral("audio.policy");
  r.detail = {{"from", "non_public"}, {"to", "disabled"}};
  EXPECT_EQ(logActionText(r), QStringLiteral("오디오 녹음 잠금"));
  r.action = QStringLiteral("rec.delete");
  r.reason = QStringLiteral("capacity");
  r.detail = {{"files", 24}};
  EXPECT_EQ(logReasonText(r), QStringLiteral("용량 부족 선삭제 · 파일 24 삭제"));
  r.detail = nullptr;
  EXPECT_EQ(logReasonText(r), QStringLiteral("용량 부족 선삭제"));
}

TEST(AuditLogic, HashAndNumbers) {
  EXPECT_EQ(shortHash(QStringLiteral("fb18abcdef0130")), QStringLiteral("fb18…30"));
  EXPECT_EQ(shortHash(QString()), QStringLiteral("—"));
  EXPECT_EQ(groupNumber(48213), QStringLiteral("48,213"));
  EXPECT_EQ(groupNumber(1152), QStringLiteral("1,152"));
  EXPECT_EQ(groupNumber(7), QStringLiteral("7"));
  EXPECT_EQ(actionLabel(QStringLiteral("auth.login")), QStringLiteral("로그인"));
  EXPECT_EQ(actionLabel(QStringLiteral("x.unknown")), QStringLiteral("x.unknown"));
  EXPECT_EQ(resultLabel(QStringLiteral("ok")), QStringLiteral("✓ 성공"));
}

// 서버가 실제로 쓰는 detail(U-054 K5 R1): audio.policy 는 {before:{site_type, audio_policy, audio_basis}, after:{…}}
// (ingest/audio_policy.cpp cameraSecurityAudits), policy.change 는 target = 정책 키 · {before, after}(routes_security.cpp).
TEST(AuditLogic, LogTextsFromServerDetail) {
  AuditRow r;
  r.action = QStringLiteral("audio.policy");
  r.result = QStringLiteral("ok");
  r.detail = json::parse(R"({"before":{"site_type":"non_public","audio_policy":"live_and_record","audio_basis":null},
                             "after":{"site_type":"public","audio_policy":"disabled","audio_basis":null}})");
  EXPECT_EQ(logActionText(r), QStringLiteral("오디오 녹음 잠금"));
  r.detail = json::parse(R"({"before":{"site_type":"non_public","audio_policy":"disabled","audio_basis":null},
                             "after":{"site_type":"non_public","audio_policy":"live_only","audio_basis":{"reason":"민원 대응"}}})");
  EXPECT_EQ(logActionText(r), QStringLiteral("오디오 녹음 잠금 해제"));
  r.result = QStringLiteral("denied");
  EXPECT_EQ(logActionText(r), QStringLiteral("오디오 녹음 잠금 해제 시도"));

  r = AuditRow{};
  r.action = QStringLiteral("policy.change");
  r.result = QStringLiteral("ok");
  r.target = QStringLiteral("work_idle_s");
  r.detail = {{"before", 900}, {"after", 600}};
  EXPECT_EQ(logActionText(r), QStringLiteral("보안 정책 변경 · work_idle_s 900→600"));
  r.target = QStringLiteral("lock_mode");
  r.detail = {{"before", "screen"}, {"after", "input"}};
  EXPECT_EQ(logActionText(r), QStringLiteral("보안 정책 변경 · lock_mode screen→input"));
}

// 서버는 site_type · audio_policy · audio_basis 중 하나만 바뀌어도 audio.policy 를 남긴다 — audio_policy 가 그대로면
// 「잠금/해제」 가 아니라 바뀐 것(장소 공개/비공개 · 근거)을 보인다(U-054 K5 t183 MINOR · 총괄).
TEST(AuditLogic, AudioPolicyRowShowsWhatChangedWhenPolicyIsSame) {
  AuditRow r;
  r.action = QStringLiteral("audio.policy");
  r.result = QStringLiteral("ok");
  r.detail = json::parse(R"({"before":{"site_type":"non_public","audio_policy":"live_only","audio_basis":null},
                             "after":{"site_type":"non_public","audio_policy":"live_only","audio_basis":{"reason":"민원 대응"}}})");
  EXPECT_EQ(logActionText(r), QStringLiteral("오디오 녹음 정책 · 근거 변경"));
  r.detail = json::parse(R"({"before":{"site_type":"public","audio_policy":"disabled","audio_basis":null},
                             "after":{"site_type":"non_public","audio_policy":"disabled","audio_basis":null}})");
  EXPECT_EQ(logActionText(r), QStringLiteral("오디오 녹음 정책 · 장소 공개→비공개"));
  r.result = QStringLiteral("denied");
  r.detail = json::parse(R"({"before":{"site_type":"public","audio_policy":"disabled","audio_basis":null},
                             "after":{"site_type":"non_public","audio_policy":"disabled","audio_basis":{"reason":"보안 점검"}}})");
  EXPECT_EQ(logActionText(r), QStringLiteral("오디오 녹음 정책 · 장소 공개→비공개 · 근거 변경 시도"));
}
