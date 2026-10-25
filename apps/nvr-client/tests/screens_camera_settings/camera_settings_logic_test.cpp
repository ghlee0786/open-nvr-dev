// 카메라 설정 · 프라이버시 순수 부분 시험 — 스케줄 JSON · 프로파일 표기 · 세그먼트 미리 계산 · 사용량 · 바뀐 항목 · 저장 본문
// · 마스크 · PTZ 제한 JSON.
#include <gtest/gtest.h>

#include "common/json_util.h"
#include "screens/camera_settings/camera_settings_logic.h"

using namespace nvr::client::screens::camera_settings;
using nlohmann::json;

TEST(CameraSettingsLogic, ScheduleRoundTripAndBadInput) {
  Schedule s;
  EXPECT_EQ(s.at(0, 0), kContinuous);
  s.cells[0] = kNone;
  s.cells[5 * kHours + 9] = kEvent;
  s.tz = QStringLiteral("UTC");
  const json j = scheduleToJson(s);
  ASSERT_EQ(j["week"].size(), 7u);
  EXPECT_EQ(j["week"][0].get<std::string>().substr(0, 2), "-c");
  EXPECT_EQ(j["tz"], "UTC");
  EXPECT_EQ(scheduleFromJson(j), s);

  // null · 짧은 줄 · 모르는 글자 → 연속
  EXPECT_EQ(scheduleFromJson(json()), Schedule());
  const Schedule odd = scheduleFromJson({{"week", {"x-e"}}});
  EXPECT_EQ(odd.at(0, 0), kContinuous);
  EXPECT_EQ(odd.at(0, 1), kNone);
  EXPECT_EQ(odd.at(0, 2), kEvent);
  EXPECT_EQ(odd.at(0, 3), kContinuous);
  EXPECT_EQ(odd.tz, QStringLiteral("Asia/Seoul"));
}

TEST(CameraSettingsLogic, ProfileLabelAndGop) {
  const json p = {{"token", "profile1"}, {"codec", "H.265"}, {"width", 2560}, {"height", 1440},
                  {"fps", 20.0},        {"bitrate_kbps", 4096}, {"gov", 20}};
  EXPECT_EQ(profileLabel(p), QStringLiteral("profile1 · H.265 2560×1440 · 20fps · 4,096 kbps · GOP 20"));
  EXPECT_EQ(profileLabel({{"token", "p2"}}), QStringLiteral("p2"));
  const json cam = {{"media_profiles", {p}}};
  ASSERT_NE(findProfile(cam, QStringLiteral("profile1")), nullptr);
  EXPECT_EQ(findProfile(cam, QStringLiteral("nope")), nullptr);
  EXPECT_DOUBLE_EQ(gopSeconds(findProfile(cam, QStringLiteral("profile1"))), 1.0);
  const json half = {{"gov", 15}, {"fps", 30.0}};
  EXPECT_DOUBLE_EQ(gopSeconds(&half), 0.5);
  EXPECT_DOUBLE_EQ(gopSeconds(nullptr), 1.0);
}

TEST(CameraSettingsLogic, SegmentStatsMatchCanvas) {
  // 캔버스와 같은 식: 하루 = 86400 / (길이 + GOP/2) 를 100 단위로, 인덱스 = 개수 × 70바이트
  const SegmentStats s = segmentStats(6, 1.0);
  EXPECT_DOUBLE_EQ(s.actual_min, 6.0);
  EXPECT_DOUBLE_EQ(s.actual_max, 7.0);
  EXPECT_EQ(s.per_day, 13300);
  EXPECT_NEAR(s.index_mb, 0.931, 1e-9);
  EXPECT_EQ(segmentStats(4, 1.0).per_day, 19200);
}

TEST(CameraSettingsLogic, UsageText) {
  EXPECT_EQ(bytesText(43.2), QStringLiteral("43.2 GB"));
  EXPECT_EQ(bytesText(1296), QStringLiteral("1.30 TB"));
  // 4,000 kbps = 43.2 GB/일
  EXPECT_EQ(usagePerNode(4000, 30), QStringLiteral("43.2 GB/일 · 30일 1.30 TB"));
  EXPECT_EQ(usageTotal(4000, 30, false), QStringLiteral("1.30 TB"));
  EXPECT_EQ(usageTotal(4000, 30, true), QStringLiteral("2.59 TB · 이중 녹화 ×2"));
  EXPECT_EQ(usageTotal(0, 30, true), QStringLiteral("—"));
  EXPECT_TRUE(usagePerNode(0, 30).startsWith(QStringLiteral("—")));
}

TEST(CameraSettingsLogic, ChangedKeysAndPatch) {
  const json base = {{"id", "a"},
                     {"name", "정문"},
                     {"host", "10.0.0.1"},
                     {"vendor", "X"},
                     {"recording", {{"mode", "continuous"}, {"segment_seconds", 4}, {"retention_days", 30}}}};
  json draft = base;
  EXPECT_TRUE(changedKeys(base, draft).isEmpty());
  EXPECT_TRUE(savePatch(base, draft).empty());

  draft["password"] = "";  // 빈 비밀번호는 바뀐 것이 아니다
  EXPECT_TRUE(changedKeys(base, draft).isEmpty());
  draft["name"] = "정문 PTZ";
  draft["password"] = "secret";
  draft["recording"]["segment_seconds"] = 6;
  draft["vendor"] = "Y";  // 고칠 수 없는 필드는 보지 않는다
  EXPECT_EQ(changedKeys(base, draft),
            QStringList({QStringLiteral("name"), QStringLiteral("password"), QStringLiteral("recording.segment_seconds")}));
  const json patch = savePatch(base, draft);
  EXPECT_EQ(patch["name"], "정문 PTZ");
  EXPECT_EQ(patch["password"], "secret");
  EXPECT_FALSE(patch.contains("vendor"));
  // 녹화 설정은 통째로(서버가 최상위 키로 덮는다)
  EXPECT_EQ(patch["recording"], draft["recording"]);
  EXPECT_EQ(patch["recording"]["retention_days"], 30);
}

TEST(CameraSettingsLogic, MasksAndPtzJson) {
  const Mask r = rectMask(QStringLiteral("m1"), QStringLiteral("마스크 1"), {0.5, 0.6}, {-0.2, 1.4});
  ASSERT_EQ(r.points.size(), 4u);
  EXPECT_EQ(r.points[0], QPointF(0.0, 0.6));
  EXPECT_EQ(r.points[2], QPointF(0.5, 1.0));
  Mask poly{QStringLiteral("m2"), QStringLiteral("마스크 7 · 창문"), Mask::Kind::Polygon, {{0.1, 0.1}, {0.3, 0.1}, {0.2, 0.4}}};
  EXPECT_EQ(nextMaskNumber({}), 1);
  EXPECT_EQ(nextMaskNumber({r, poly}), 8);

  PrivacyDraft d;
  d.masks = {r, poly};
  d.exporting = true;
  d.burn_in = true;
  const json j = privacyToJson(d);
  EXPECT_EQ(j["masks"][0]["kind"], "rect");
  EXPECT_EQ(j["masks"][1]["kind"], "polygon");
  EXPECT_EQ(j["scopes"]["export"], true);
  EXPECT_EQ(privacyFromJson(j), d);
  EXPECT_FALSE(j.contains("preset"));  // 마스크를 그린 프리셋이 없으면 키도 없다
  d.preset = QStringLiteral("1");
  EXPECT_EQ(privacyToJson(d)["preset"], "1");
  EXPECT_EQ(privacyFromJson(privacyToJson(d)), d);
  // 점이 셋 미만인 마스크 · 잘못된 점은 버린다
  const PrivacyDraft bad = privacyFromJson({{"masks", {{{"id", "x"}, {"points", {{0.1, 0.1}, {"a", 1}}}}}}});
  EXPECT_TRUE(bad.masks.empty());
  EXPECT_EQ(privacyFromJson(json()), PrivacyDraft());

  PtzLimits p;
  p.pan_min = -60;
  p.pan_max = 75;
  p.home_return_s = 120;
  EXPECT_TRUE(ptzToJson(p)["presets"].is_null());  // 제한 없음
  EXPECT_EQ(ptzFromJson(ptzToJson(p)), p);
  p.home_preset = QStringLiteral("1");  // 홈 복귀 프리셋
  EXPECT_EQ(ptzToJson(p)["home_preset"], "1");
  EXPECT_EQ(ptzFromJson(ptzToJson(p)), p);
  p.restrict_presets = true;
  p.presets = {QStringLiteral("1"), QStringLiteral("3")};
  EXPECT_EQ(ptzFromJson(ptzToJson(p)), p);
  p.presets.clear();  // 빈 허용 목록 = 프리셋 이동 금지(제한 없음과 다르다)
  EXPECT_TRUE(ptzFromJson(ptzToJson(p)).restrict_presets);
  EXPECT_EQ(ptzFromJson(json()), PtzLimits());
}
