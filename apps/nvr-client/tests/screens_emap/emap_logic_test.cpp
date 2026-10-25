// E-map(S17) 순수 계산 시험 — 카메라 위치 · 지도 API 해석 · 상태(이벤트 · 끊김 · 알람) · 계층 요약 · 저장 요청 · 파일 형식.
#include <gtest/gtest.h>

#include "screens/emap/emap_logic.h"

using namespace nvr::client::screens::emap;
using nlohmann::json;

namespace {

constexpr qint64 kNow = 1'800'000'000'000'000;

RegionIndex index() {
  return RegionIndex(nvr::client::screens::region_group::regionsFromJson(json::array({
      {{"id", "campus"}, {"parent_id", nullptr}, {"name", "캠퍼스"}, {"sort", 0}},
      {{"id", "f1"}, {"parent_id", "campus"}, {"name", "1층"}, {"sort", 0}},
      {{"id", "f2"}, {"parent_id", "campus"}, {"name", "2층"}, {"sort", 1}},
      {{"id", "gate"}, {"parent_id", "f1"}, {"name", "정문"}, {"sort", 0}},
  })));
}

}  // namespace

TEST(EmapLogic, CamerasKeepPositionOnlyWithMap) {
  const auto cams = mapCamerasFromJson(json::array({
      {{"id", "a"}, {"name", "A"}, {"region_id", "f1"}, {"map_id", "f1"}, {"map_x", 0.25}, {"map_y", 1.5}},
      {{"id", "b"}, {"name", ""}, {"region_id", "f1"}, {"map_id", nullptr}, {"map_x", 0.5}, {"map_y", 0.5}},
      {{"name", "id 없음"}},
  }));
  ASSERT_EQ(cams.size(), 2);
  ASSERT_TRUE(cams[0].pos.has_value());
  EXPECT_EQ(*cams[0].pos, QPointF(0.25, 1.0));  // 0~1 로 자른다
  EXPECT_FALSE(cams[1].pos.has_value());        // 지도 없이 좌표만 있으면 놓이지 않은 것
  EXPECT_EQ(cams[1].name, QStringLiteral("b"));
}

TEST(EmapLogic, PlansFromMapsApi) {
  const auto plans = plansFromJson({{"items",
                                     {{{"id", "f1"},
                                       {"image", {{"content_type", "image/png"}, {"bytes", 10}}},
                                       {"cameras", {{{"camera", "a"}, {"dir_deg", 90}, {"fov_deg", 500}, {"range", 0.2}}}},
                                       {"hotspots", {{{"region_id", "gate"}, {"x", 0.1}, {"y", 0.6}, {"w", 0.2}, {"h", 0.2}},
                                                     {{"region_id", "bad"}, {"x", 0.1}, {"y", 0.1}, {"w", 0}, {"h", 0}}}}},
                                      {{"id", "f2"}, {"image", nullptr}}}}});
  ASSERT_TRUE(plans.contains(QStringLiteral("f1")));
  const Plan& p = plans[QStringLiteral("f1")];
  EXPECT_TRUE(p.has_image);
  EXPECT_EQ(p.image_type, QStringLiteral("image/png"));
  ASSERT_TRUE(p.cones.contains(QStringLiteral("a")));
  EXPECT_DOUBLE_EQ(p.cones[QStringLiteral("a")].dir_deg, 90);
  EXPECT_DOUBLE_EQ(p.cones[QStringLiteral("a")].fov_deg, 360);  // 상한
  ASSERT_EQ(p.hotspots.size(), 1);  // 크기 0 인 핫스팟은 버린다
  EXPECT_EQ(p.hotspots[0].region, QStringLiteral("gate"));
  EXPECT_FALSE(plans[QStringLiteral("f2")].has_image);
}

TEST(EmapLogic, StatusPrecedenceAndExpiry) {
  StatusBook book;
  book.setEvents(json::array({
      {{"id", "e1"}, {"camera_id", "a"}, {"type", "motion"}, {"start_us", kNow - 60'000'000}},
      {{"id", "e2"}, {"camera_id", "b"}, {"type", "motion"}, {"start_us", kNow - 60'000'000}, {"acked_us", kNow}},
      {{"id", "e3"}, {"camera_id", "c"}, {"type", "motion"}, {"start_us", kNow - kEventHoldUs - 1}},
      {{"id", "e4"}, {"camera_id", "d"}, {"type", "intrusion"}, {"start_us", kNow - 1'000'000}, {"data", {{"alarm_id", "al"}}}},
  }));
  EXPECT_EQ(book.status(QStringLiteral("a"), kNow), Status::Event);
  EXPECT_EQ(book.eventType(QStringLiteral("a"), kNow), QStringLiteral("motion"));
  EXPECT_EQ(book.eventAt(QStringLiteral("a"), kNow), kNow - 60'000'000);
  EXPECT_EQ(book.status(QStringLiteral("b"), kNow), Status::Ok);  // 확인됨
  EXPECT_EQ(book.status(QStringLiteral("c"), kNow), Status::Ok);  // 오래됨
  EXPECT_EQ(book.status(QStringLiteral("d"), kNow), Status::Alarm);

  book.applyCameraState({{"camera", "a"}, {"state", "offline"}});
  EXPECT_EQ(book.status(QStringLiteral("a"), kNow), Status::Offline);  // 끊김이 이벤트보다 앞선다
  book.applyAlarm({{"id", "x1"}, {"event_id", "e1"}, {"state", "open"}});  // 카메라는 이벤트에서 찾는다
  EXPECT_EQ(book.status(QStringLiteral("a"), kNow), Status::Alarm);  // 알람이 가장 앞선다
  book.applyAlarm({{"id", "x1"}, {"state", "resolved"}});
  EXPECT_EQ(book.status(QStringLiteral("a"), kNow), Status::Offline);
  book.applyCameraState({{"camera", "a"}, {"state", "online"}});
  EXPECT_EQ(book.status(QStringLiteral("a"), kNow), Status::Event);
  book.applyAlarm({{"id", "al"}, {"state", "false_alarm"}});  // 연결된 이벤트도 처리된 것으로
  EXPECT_EQ(book.status(QStringLiteral("d"), kNow), Status::Ok);

  book.setAlarms(json{{"items", {{{"id", "y"}, {"camera_id", "b"}, {"state", "claimed"}}}}});
  EXPECT_EQ(book.status(QStringLiteral("b"), kNow), Status::Alarm);
  EXPECT_EQ(statusId(Status::Alarm), QStringLiteral("alarm"));
}

TEST(EmapLogic, HierarchySummaryAndSiblings) {
  const RegionIndex idx = index();
  const auto cams = mapCamerasFromJson(json::array({
      {{"id", "a"}, {"name", "A"}, {"region_id", "gate"}},
      {{"id", "b"}, {"name", "B"}, {"region_id", "f1"}, {"map_id", "f1"}, {"map_x", 0.1}, {"map_y", 0.1}},
      {{"id", "c"}, {"name", "C"}, {"region_id", "f2"}, {"map_id", "f1"}, {"map_x", 0.2}, {"map_y", 0.2}},
      {{"id", "d"}, {"name", "D"}, {"region_id", "f1"}, {"map_id", "f2"}, {"map_x", 0.3}, {"map_y", 0.3}},
  }));
  StatusBook book;
  book.addEvent({{"id", "e"}, {"camera_id", "a"}, {"start_us", kNow}});
  const MapSummary f1 = summarize(idx, cams, book, QStringLiteral("f1"), kNow);
  EXPECT_EQ(f1.cameras, 4);  // a(하위) · b · c(이 지도에 놓임) · d(이 지역)
  EXPECT_EQ(f1.events, 1);

  const auto on = camerasOf(cams, QStringLiteral("f1"));
  QStringList ids;
  for (const auto& c : on) ids << c.id;
  EXPECT_EQ(ids, (QStringList{QStringLiteral("b"), QStringLiteral("c")}));  // d 는 f2 에 놓였다
  EXPECT_EQ(siblingMaps(idx, QStringLiteral("f1")),
            (QStringList{QStringLiteral("campus"), QStringLiteral("f1"), QStringLiteral("f2")}));
  // 최상위(캠퍼스 보기)도 층 단추가 있다: 최상위 지도들 + 자기 하위(캔버스 캠퍼스 · 1층 · 2층 · B1)
  EXPECT_EQ(siblingMaps(idx, QStringLiteral("campus")),
            (QStringList{QStringLiteral("campus"), QStringLiteral("f1"), QStringLiteral("f2")}));
  EXPECT_EQ(siblingMaps(idx, QStringLiteral("gate")), (QStringList{QStringLiteral("f1"), QStringLiteral("gate")}));
  // 짧은 이벤트 이름(이름표 · 목록) — 끝의 " 감지" 만 뗀다
  EXPECT_EQ(shortEventName(QStringLiteral("모션 감지")), QStringLiteral("모션"));
  EXPECT_EQ(shortEventName(QStringLiteral("라인 통과")), QStringLiteral("라인 통과"));
  EXPECT_EQ(shortEventName(QStringLiteral(" 감지")), QStringLiteral(" 감지"));
  // 설치 자리(PRD cameras.description)는 목록 오른쪽 글
  EXPECT_EQ(mapCamerasFromJson(json::array({{{"id", "x"}, {"description", " 101호 "}}}))[0].description, QStringLiteral("101호"));
  EXPECT_EQ(statusIconName(Status::Event), QStringLiteral("flag-fill"));
  const auto boxes = autoHotspots({QStringLiteral("f1"), QStringLiteral("f2"), QStringLiteral("x"), QStringLiteral("y")});
  ASSERT_EQ(boxes.size(), 4);
  for (const auto& b : boxes) EXPECT_TRUE(QRectF(0, 0, 1, 1).contains(b.rect));
  EXPECT_FALSE(boxes[0].rect.intersects(boxes[1].rect));
  // 놓인 카메라가 없는 캠퍼스 보기: 판 전체 — 위 줄 2개 · 아래 줄 넓은 1개(캔버스 본관동 · 별관동 / 주차장)
  const auto full = autoHotspots({QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c")}, true);
  ASSERT_EQ(full.size(), 3);
  for (const auto& b : full) EXPECT_TRUE(QRectF(0, 0, 1, 1).contains(b.rect));
  EXPECT_DOUBLE_EQ(full[0].rect.top(), full[1].rect.top());
  EXPECT_GT(full[2].rect.top(), full[0].rect.bottom());
  EXPECT_GT(full[2].rect.width(), full[0].rect.width());
  EXPECT_FALSE(full[0].rect.intersects(full[1].rect));
  EXPECT_FALSE(full[1].rect.intersects(full[2].rect));
}

TEST(EmapLogic, DrawnHotspotsOverrideServerOnes) {
  Plan plan;
  plan.id = QStringLiteral("f1");
  plan.hotspots = {Hotspot{QStringLiteral("gate"), QRectF(0.1, 0.1, 0.2, 0.2)},
                   Hotspot{QStringLiteral("dock"), QRectF(0.5, 0.5, 0.2, 0.2)}};
  Draft d;
  d.hotspots.insert(QStringLiteral("gate"), QRectF(0.3, 0.3, 0.1, 0.1));
  d.hotspots.insert(QStringLiteral("yard"), QRectF(0.7, 0.1, 0.1, 0.1));
  EXPECT_EQ(d.count(), 2);
  const auto merged = mergedHotspots(&plan, d);
  ASSERT_EQ(merged.size(), 3);
  EXPECT_EQ(merged[0].region, QStringLiteral("dock"));  // 서버 것(초안에 없는 것) 먼저
  EXPECT_EQ(merged[1].rect, QRectF(0.3, 0.3, 0.1, 0.1));
  // 핫스팟만 바꿔도 PUT /maps/{id} 하나 — 부채꼴은 서버 값 그대로 함께 보낸다
  plan.cones.insert(QStringLiteral("c1"), Cone{90, 60, 0.2});
  const auto ops = saveOps(QStringLiteral("f1"), d, &plan);
  ASSERT_EQ(ops.size(), 1);
  EXPECT_EQ(ops[0].path, QStringLiteral("/api/v1/maps/f1"));
  EXPECT_EQ(ops[0].body["hotspots"].size(), 3u);
  EXPECT_EQ(ops[0].body["cameras"].size(), 1u);
}

TEST(EmapLogic, SaveOpsOrderAndBodies) {
  Plan plan;
  plan.id = QStringLiteral("f1");
  plan.cones.insert(QStringLiteral("old"), Cone{10, 50, 0.1});
  plan.hotspots << Hotspot{QStringLiteral("gate"), QRectF(0.1, 0.2, 0.3, 0.4)};
  Draft d;
  EXPECT_TRUE(d.empty());
  d.moved.insert(QStringLiteral("a"), QPointF(0.5, 0.25));
  d.cones.insert(QStringLiteral("a"), Cone{180, 90, 0.2});
  d.image = QByteArray("png!");
  d.image_type = QStringLiteral("image/png");
  EXPECT_EQ(d.count(), 3);
  const auto ops = saveOps(QStringLiteral("f1"), d, &plan);
  ASSERT_EQ(ops.size(), 3);
  EXPECT_EQ(ops[0].path, QStringLiteral("/api/v1/maps/f1/image"));
  EXPECT_EQ(ops[0].body["data_base64"], QByteArray("png!").toBase64().toStdString());
  EXPECT_EQ(ops[1].method, QByteArray("PUT"));
  EXPECT_EQ(ops[1].path, QStringLiteral("/api/v1/cameras/a"));
  EXPECT_EQ(ops[1].body, (json{{"map_id", "f1"}, {"map_x", 0.5}, {"map_y", 0.25}}));
  EXPECT_EQ(ops[2].path, QStringLiteral("/api/v1/maps/f1"));
  EXPECT_EQ(ops[2].body["cameras"].size(), 2u);  // 기존 부채꼴 + 새 것
  EXPECT_EQ(ops[2].body["hotspots"][0]["region_id"], "gate");
  EXPECT_TRUE(saveOps(QStringLiteral("f1"), Draft{}, &plan).isEmpty());
}

TEST(EmapLogic, PlanFileType) {
  EXPECT_EQ(planType(QStringLiteral("a.png"), QByteArray("\x89PNG\r\n\x1a\n....", 12)), QStringLiteral("image/png"));
  EXPECT_EQ(planType(QStringLiteral("A.SVG"), QByteArray("<?xml?><svg ")), QStringLiteral("image/svg+xml"));
  EXPECT_TRUE(planType(QStringLiteral("a.jpg"), QByteArray("\xff\xd8\xff")).isEmpty());
  EXPECT_TRUE(planType(QStringLiteral("a.svg"), QByteArray("not svg")).isEmpty());
  EXPECT_EQ(megabytes(21LL * 1024 * 1024), QStringLiteral("21.0 MB"));
}
