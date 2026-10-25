// 내보내기 계산(S5 · S23) — 의도 인자 별칭 · 작업 본문(PRD R16) · 검증 · 재인코딩 판정 · 미리보기 · 작업 상태 · 거름 · 표기.
#include <QDateTime>
#include <gtest/gtest.h>

#include "screens/export/export_logic.h"

using namespace nvr::client::screens::exporting;
using nlohmann::json;

namespace {

const QTimeZone kSeoul(QByteArrayLiteral("Asia/Seoul"));
constexpr qint64 kMin = 60'000'000;
// 2026-10-23 14:03:00 KST
const qint64 kT0 = QDateTime(QDate(2026, 10, 23), QTime(14, 3), kSeoul).toMSecsSinceEpoch() * 1000;

ExportRequest sample() {
  ExportRequest r;
  r.cameras = {QStringLiteral("cam1"), QStringLiteral("cam2")};
  r.from_us = kT0;
  r.to_us = kT0 + 5 * kMin;
  r.reason = QStringLiteral("사건 제출");
  return r;
}

}  // namespace

TEST(ExportLogic, OpenArgsReadsContractAndExistingAliases) {
  OpenArgs a = openArgsFromVariant({{QStringLiteral("cameras"), QStringList{QStringLiteral("c1"), QStringLiteral("c1"), QString()}},
                                    {QStringLiteral("from_us"), qint64(10)},
                                    {QStringLiteral("to_us"), qint64(20)},
                                    {QStringLiteral("reason"), QStringLiteral("r")}});
  EXPECT_EQ(a.cameras, QStringList{QStringLiteral("c1")});
  EXPECT_EQ(a.from_us, 10);
  EXPECT_EQ(a.to_us, 20);
  EXPECT_EQ(a.reason, QStringLiteral("r"));
  // S4 · S6 · S21 은 start_us/end_us · camera · request 로 보낸다
  a = openArgsFromVariant({{QStringLiteral("camera"), QStringLiteral("c2")},
                           {QStringLiteral("start_us"), qint64(30)},
                           {QStringLiteral("end_us"), qint64(5)},
                           {QStringLiteral("request"), QStringLiteral("SR-7")}});
  EXPECT_EQ(a.cameras, QStringList{QStringLiteral("c2")});
  EXPECT_EQ(a.from_us, 5);  // 거꾸로 오면 바로잡는다
  EXPECT_EQ(a.to_us, 30);
  EXPECT_EQ(a.request, QStringLiteral("SR-7"));
}

TEST(ExportLogic, RequestBodyFollowsContract) {
  ExportRequest r = sample();
  json b = requestBody(r);
  EXPECT_EQ(b["kind"], "export");
  EXPECT_EQ(b["origin"], "playback");
  EXPECT_EQ(b["cameras"], json::array({"cam1", "cam2"}));
  EXPECT_EQ(b["from_us"], kT0);
  EXPECT_EQ(b["format"], "mp4");
  EXPECT_EQ(b["stream"], "main");
  EXPECT_EQ(b["split"]["minutes"], 60);
  EXPECT_FALSE(b["split"].contains("max_bytes"));
  EXPECT_EQ(b["split_on_gap"], true);
  EXPECT_EQ(b["watermark"], "subtitle");
  EXPECT_EQ(b["mask"], false);
  EXPECT_EQ(b["reason"], "사건 제출");
  EXPECT_FALSE(b.contains("password"));

  // 원본: 비밀번호 싣고 워터마크 · 가림은 넣지 않는다
  r.format = Format::NvbPlayer;
  r.password = QStringLiteral("Secret-123");
  r.mask = true;
  r.watermark = Watermark::BurnIn;
  b = requestBody(r);
  EXPECT_EQ(b["format"], "nvb_player");
  EXPECT_EQ(b["password"], "Secret-123");
  EXPECT_EQ(b["watermark"], "none");
  EXPECT_EQ(b["mask"], false);

  // 열람 요구: kind subject_request + 접수 번호
  r = sample();
  r.kind = Kind::SubjectRequest;
  r.subject = QStringLiteral("SR-7");
  r.split_minutes = 0;
  r.split_max_bytes = 2LL << 30;
  r.origin = QStringLiteral("download");
  b = requestBody(r);
  EXPECT_EQ(b["kind"], "subject_request");
  EXPECT_EQ(b["purpose"], "subject_request");
  EXPECT_EQ(b["subject"]["request"], "SR-7");
  EXPECT_EQ(b["origin"], "download");
  EXPECT_FALSE(b["split"].contains("minutes"));
  EXPECT_EQ(b["split"]["max_bytes"], 2LL << 30);
}

TEST(ExportLogic, ValidateBlocksMissingInputs) {
  ExportRequest r = sample();
  EXPECT_TRUE(validate(r).isEmpty());
  r.reason = QStringLiteral("  ");
  EXPECT_TRUE(validate(r).contains(QStringLiteral("사유")));
  r = sample();
  r.cameras.clear();
  EXPECT_TRUE(validate(r).contains(QStringLiteral("카메라")));
  r = sample();
  r.to_us = r.from_us;
  EXPECT_TRUE(validate(r).contains(QStringLiteral("끝 시각")));
  r = sample();
  r.to_us = r.from_us + kMaxSpanUs + 1;
  EXPECT_TRUE(validate(r).contains(QStringLiteral("7일")));
  r = sample();
  r.format = Format::NvbPlayer;
  r.password = QStringLiteral("short");
  EXPECT_TRUE(validate(r).contains(QStringLiteral("비밀번호")));
  r.password = QStringLiteral("long-enough-1");
  EXPECT_TRUE(validate(r).isEmpty());
}

TEST(ExportLogic, ReencodeOnlyForMaskOrBurnInMp4) {
  ExportRequest r = sample();
  EXPECT_FALSE(needsReencode(r));
  EXPECT_EQ(processingLabel(r), QStringLiteral("✓ 리먹스 · 재인코딩 없음"));
  r.watermark = Watermark::BurnIn;
  EXPECT_TRUE(needsReencode(r));
  EXPECT_TRUE(processingLabel(r).startsWith(QStringLiteral("▲ 재인코딩 필요")));
  r.watermark = Watermark::Subtitle;
  r.mask = true;
  EXPECT_TRUE(needsReencode(r));
  r.format = Format::NvbPlayer;
  EXPECT_FALSE(needsReencode(r));
  EXPECT_TRUE(processingLabel(r).startsWith(QStringLiteral("원본 묶음")));
  // 8시간 2대 재인코딩 = 16시간 × 60 × 3/8 = 360분
  r = sample();
  r.mask = true;
  r.to_us = r.from_us + 8 * 60 * kMin;
  EXPECT_EQ(estimatedMinutes(r), 360);
}

TEST(ExportLogic, EstimateParsesBothShapesAndSummarises) {
  const json list = {{"cameras",
                      json::array({json{{"camera", "cam1"}, {"recorded_us", 280'000'000}, {"gaps", json::array({json::array({1, 2})})},
                                        {"bytes", 100}, {"files", 2}},
                                   json{{"camera", "cam2"}, {"recorded_us", 300'000'000},
                                        {"forbidden", json::array({json::array({0, 1800'000'000})})}, {"bytes", 50}, {"files", 1}}})}};
  Estimate e = estimateFromJson(list);
  ASSERT_EQ(e.cameras.size(), 2);
  EXPECT_EQ(e.bytes(), 150);
  EXPECT_EQ(e.files(), 3);
  EXPECT_EQ(e.gapCount(), 1);
  EXPECT_EQ(laneSummary(e.cameras[0]), QStringLiteral("4분 40초 · 공백 1"));
  EXPECT_EQ(laneSummary(e.cameras[1]), QStringLiteral("5분 · 권한 밖 30분"));
  EXPECT_TRUE(estimateWarning(e).contains(QStringLiteral("공백 1곳")));
  EXPECT_TRUE(estimateWarning(e).contains(QStringLiteral("권한 밖 30분")));

  e = estimateFromJson(json{{"cam9", json{{"recorded_us", 3600'000'000LL}, {"other_node", json::array({json::array({0, 60'000'000})})}}}});
  ASSERT_EQ(e.cameras.size(), 1);
  EXPECT_EQ(e.cameras[0].camera, QStringLiteral("cam9"));
  EXPECT_EQ(laneSummary(e.cameras[0]), QStringLiteral("1시간 · 다른 노드 1분"));
  EXPECT_TRUE(estimateFromJson(json()).cameras.isEmpty());
}

TEST(ExportLogic, JobParsesStateFilesAndExclusions) {
  const json j = {{"id", "ex1"},
                  {"kind", "subject_request"},
                  {"origin", "download"},
                  {"state", "partial"},
                  {"progress", 1.5},
                  {"created_by", "op1"},
                  {"excluded", json::array({json{{"camera", "cam2"}, {"why", "forbidden"}, {"ranges", json::array({json::array({1, 2})})}}})},
                  {"files", json::array({json{{"n", 0}, {"name", "a.mp4"}, {"bytes", 10}, {"sha256", "ABCD"}, {"ready", true}}})},
                  {"error", {{"code", "x"}, {"message", "가림 실패"}}},
                  {"ledger_state", "open"},
                  {"cameras", json::array({"cam1"})},
                  {"subject", {{"due_us", 99}}}};
  const ExportJob job = jobFromJson(j);
  EXPECT_EQ(job.id, QStringLiteral("ex1"));
  EXPECT_DOUBLE_EQ(job.progress, 1.0);
  ASSERT_EQ(job.files.size(), 1);
  EXPECT_EQ(job.files[0].sha256, QStringLiteral("abcd"));
  EXPECT_TRUE(job.files[0].ready);
  ASSERT_EQ(job.excluded.size(), 1);
  EXPECT_EQ(job.excluded[0].why, QStringLiteral("forbidden"));
  EXPECT_EQ(job.error, QStringLiteral("가림 실패"));
  EXPECT_EQ(job.due_us, 99);
  EXPECT_EQ(jobsFromJson({{"items", {j, j}}}).size(), 2);
  EXPECT_EQ(jobsFromJson(json::array({j})).size(), 1);
}

TEST(ExportLogic, StatesStepsAndFilters) {
  EXPECT_TRUE(isFinal(QStringLiteral("ready")));
  EXPECT_FALSE(isFinal(QStringLiteral("preparing")));
  EXPECT_TRUE(isActive(QStringLiteral("awaiting_approval")));
  EXPECT_EQ(stateLabel(QStringLiteral("preparing"), 0.62), QStringLiteral("◔ 준비 62%"));
  EXPECT_EQ(stateLabel(QStringLiteral("failed")), QStringLiteral("✕ 실패"));

  ExportJob j;
  EXPECT_EQ(stepNames(true).size(), 4);
  EXPECT_EQ(stepNames(false).size(), 2);
  j.state = QStringLiteral("awaiting_approval");
  EXPECT_EQ(currentStep(j, true, false), 1);
  j.state = QStringLiteral("preparing");
  EXPECT_EQ(currentStep(j, true, false), 2);
  EXPECT_EQ(currentStep(j, false, false), 0);
  j.state = QStringLiteral("ready");
  EXPECT_EQ(currentStep(j, false, false), 1);
  EXPECT_EQ(currentStep(j, false, true), 2);  // 다 끝남

  ExportJob w;
  w.state = QStringLiteral("awaiting_approval");
  ExportJob s;
  s.kind = QStringLiteral("subject_request");
  s.ledger_state = QStringLiteral("closed");
  EXPECT_TRUE(matches(w, RequestFilter::Waiting));
  EXPECT_FALSE(matches(s, RequestFilter::Waiting));
  EXPECT_TRUE(matches(s, RequestFilter::Subject));
  EXPECT_TRUE(matches(s, RequestFilter::Closed));
  EXPECT_FALSE(matches(w, RequestFilter::Closed));
  EXPECT_TRUE(matches(w, RequestFilter::All));
}

TEST(ExportLogic, DueAndFormatting) {
  const qint64 day = 86400LL * 1'000'000;
  EXPECT_EQ(dueLabel(kT0 + 3 * day, kT0), QStringLiteral("D-3"));
  EXPECT_EQ(dueLabel(kT0 + day / 2, kT0), QStringLiteral("D-1"));
  EXPECT_EQ(dueLabel(kT0, kT0), QStringLiteral("D-day"));
  EXPECT_EQ(dueLabel(kT0 - 2 * day, kT0), QStringLiteral("D+2"));
  EXPECT_TRUE(dueLabel(0, kT0).isEmpty());
  EXPECT_EQ(durationLabel(280'000'000), QStringLiteral("4분 40초"));
  EXPECT_EQ(durationLabel(8 * 3600'000'000LL), QStringLiteral("8시간"));
  EXPECT_EQ(durationLabel(0), QStringLiteral("0초"));
  EXPECT_EQ(sizeLabel(0), QStringLiteral("—"));
  EXPECT_EQ(rangeLabel(kT0, kT0 + 5 * kMin, kSeoul), QStringLiteral("2026-10-23 14:03:00 ~ 14:08:00"));
  EXPECT_EQ(fileNamePreview(QStringLiteral("정문 PTZ-01"), kT0, kT0 + 5 * kMin, Format::Mp4, kSeoul),
            QStringLiteral("정문PTZ-01_20261023_140300-140800.mp4"));
  EXPECT_TRUE(fileNamePreview(QStringLiteral("x"), kT0, kT0, Format::NvbPlayer, kSeoul).startsWith(QStringLiteral("NVRExport_20261023_")));
}

TEST(ExportLogic, CamerasReadExportBit) {
  const json j = json::array({{{"id", "c1"}, {"name", "정문"}, {"region_id", "r1"}, {"effective_perms", 1023}},
                              {{"id", "c2"}, {"name", "후문"}, {"effective_perms", 3}, {"recording", {{"dual_record", true}}}},
                              {{"id", "c3"}},
                              {{"name", "id 없음"}}});
  const QList<CameraInfo> cams = camerasFromJson(j);
  ASSERT_EQ(cams.size(), 3);
  EXPECT_TRUE(cams[0].can_export);
  EXPECT_EQ(cams[0].region, QStringLiteral("r1"));
  EXPECT_FALSE(cams[1].can_export);
  EXPECT_TRUE(cams[1].dual);
  EXPECT_TRUE(cams[2].can_export);  // 권한 값이 없으면 서버가 거른 목록으로 본다
  EXPECT_EQ(cams[2].name, QStringLiteral("c3"));
}

TEST(ExportLogic, RequestCardLabels) {
  json j = {{"id", "SR-12"}, {"kind", "subject_request"}, {"state", "awaiting_approval"}, {"format", "mp4"}, {"mask", true},
            {"watermark", "subtitle"}, {"cameras", json::array({"a", "b"})}, {"from_us", kT0}, {"to_us", kT0 + 5 * kMin},
            {"purpose", "subject_request"}};
  ExportJob e = jobFromJson(j);
  EXPECT_TRUE(isSubject(e));
  EXPECT_EQ(purposeLabel(e), QStringLiteral("열람 요구"));
  EXPECT_EQ(jobFormatLabel(e), QStringLiteral("MP4 · 가림 · 재인코딩"));
  EXPECT_EQ(requestStateLabel(e), QStringLiteral("◔ 결재 대기"));
  EXPECT_EQ(shortRange(e.from_us, e.to_us, kSeoul), QStringLiteral("10-23 14:03 – 14:08"));
  EXPECT_EQ(camerasSummary({QStringLiteral("정문 PTZ-01"), QStringLiteral("BulletCam1")}), QStringLiteral("정문 PTZ-01 외 1"));
  EXPECT_EQ(jobTitle(e, QStringLiteral("로비"), kSeoul), QStringLiteral("로비 외 1 10-23 14:03 · 가림 MP4"));
  e.state = QStringLiteral("queued");
  EXPECT_EQ(requestStateLabel(e, QStringLiteral("이보안")), QStringLiteral("✓ 승인 · 이보안"));
  e.approved_by = QStringLiteral("김결재");
  EXPECT_EQ(requestStateLabel(e), QStringLiteral("✓ 승인 · 김결재"));
  e.ledger_state = QStringLiteral("closed");
  EXPECT_EQ(requestStateLabel(e), QStringLiteral("■ 종결"));
  e.ledger_state.clear();
  e.state = QStringLiteral("rejected");
  EXPECT_EQ(requestStateLabel(e), QStringLiteral("✕ 반려"));
  ExportJob g = jobFromJson({{"purpose", "investigation"}, {"format", "nvb_player"}});
  EXPECT_EQ(purposeLabel(g), QStringLiteral("수사기관 제공"));
  EXPECT_EQ(jobFormatLabel(g), QStringLiteral("원본 + 재생기"));
  EXPECT_EQ(purposeLabel(jobFromJson(json::object())), QStringLiteral("일반 반출"));
}

TEST(ExportLogic, ProcessingHeadSubSummary) {
  ExportRequest r = sample();
  EXPECT_EQ(processingHead(r), QStringLiteral("✓ 리먹스 · 재인코딩 없음"));
  EXPECT_TRUE(processingSub(r).startsWith(QStringLiteral("원본 화질")));
  EXPECT_TRUE(processingSummary(r).startsWith(QStringLiteral("리먹스")));
  r.mask = true;
  EXPECT_EQ(processingHead(r), QStringLiteral("▲ 재인코딩 필요"));
  EXPECT_TRUE(processingSub(r).endsWith(QStringLiteral("화질 약간 저하")));
  EXPECT_TRUE(processingSummary(r).startsWith(QStringLiteral("재인코딩")));
  r.format = Format::NvbPlayer;
  EXPECT_EQ(processingHead(r), QStringLiteral("원본 묶음"));
  EXPECT_EQ(processingSummary(r), QStringLiteral("원본 묶음"));
}