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

TEST(AuditLogic, LogRowsMatchCanvasColumns) {
  const auto rows = buildRows(Tab::Log, parseRows(fx::canvasLog()), fx::seoul());
  ASSERT_EQ(rows.size(), 11);
  EXPECT_EQ(tabColumns(Tab::Log).size(), 7);
  EXPECT_EQ(rows[0].cells, (QStringList{QStringLiteral("10-23 14:31:02"), QStringLiteral("park.op · 10.0.1.23"),
                                        QStringLiteral("영상"), QStringLiteral("재생"),
                                        QStringLiteral("BulletCam1 · 10-23 09:00–09:20"), QStringLiteral("✕ 거부"),
                                        QStringLiteral("권한 없음 · 101호 재생 거부 규칙")}));
  EXPECT_TRUE(rows[0].fail);
  EXPECT_FALSE(rows[1].fail);
  EXPECT_EQ(rows[3].cells[4], QStringLiteral("—"));  // 대상 없음
  EXPECT_EQ(rows[3].cells[5], QStringLiteral("✕ 실패"));
  EXPECT_EQ(rows[6].cells[1], QStringLiteral("system"));
  EXPECT_EQ(rows[7].cells[6], QStringLiteral("보존기간 경과"));  // 사유 코드 → 우리말
  EXPECT_EQ(rows[0].seq, 48213);
  // 상세는 열 전체 + 세부, 시각은 공통 규칙 꼴
  EXPECT_EQ(rows[0].detail[0].second, QStringLiteral("2026-10-23 14:31:02"));
  EXPECT_EQ(rows[0].detail[3].second, QStringLiteral("재생 · playback.view"));
  EXPECT_EQ(rows[0].detail.last().first, QStringLiteral("세부"));
  int fails = 0;
  for (const auto& r : rows) fails += r.fail ? 1 : 0;
  EXPECT_EQ(fails, 3);
}

TEST(AuditLogic, ViewLedgerSkipsLiveViewing) {
  const auto rows = buildRows(Tab::View, all(), fx::seoul());
  ASSERT_EQ(rows.size(), 2);
  EXPECT_EQ(rows[0].cells, (QStringList{QStringLiteral("10-23 14:31:02"), QStringLiteral("park.op · 10.0.1.23"),
                                        QStringLiteral("BulletCam1"), QStringLiteral("10-23 09:00–09:20"),
                                        QStringLiteral("0초"), QStringLiteral("재생(S4)"), QStringLiteral("✕ 거부")}));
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
                                        QStringLiteral("48"), QStringLiteral("2"), QStringLiteral("✓ 완료"), QString()}));
  EXPECT_EQ(rows[1].cells[1], QStringLiteral("2026-09-21"));
  EXPECT_EQ(rows[1].cells[4], QStringLiteral("0"));
  EXPECT_EQ(rows[1].cells[5], QStringLiteral("✕ 실패 1건"));
  EXPECT_TRUE(rows[1].fail);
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
  EXPECT_EQ(categoryCode(QStringLiteral("시스템")), QStringLiteral("security"));
  EXPECT_EQ(categoryCode(QStringLiteral("전체")), QString());
  EXPECT_EQ(categoryLabel(QStringLiteral("retention")), QStringLiteral("파기"));
}

TEST(AuditLogic, VerifyTextsAndChainMark) {
  Verify v = parseVerify(fx::AuditServer().verify_body);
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
