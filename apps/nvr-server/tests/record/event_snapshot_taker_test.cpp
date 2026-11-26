// 이벤트 스냅샷 받기(PRD R6 934 · R8.9): 카메라 이벤트 → 카메라 JPEG, 못 받으면 마지막 IDR → clip DEK 로 저장 · snapshot_path.
// 마스크 카메라 · 카메라 상태 이벤트(camera.*) · 시스템 이벤트는 받지 않고, 카메라마다 빈도 상한을 둔다.
#include <gtest/gtest.h>

#include <atomic>

#include "record/event_snapshot_taker.h"
#include "record_env.h"

using namespace rectest;
using namespace std::chrono_literals;
using nvr::server::record::EventSnapshotData;
using nvr::server::record::EventSnapshotTaker;
using nvr::server::record::EventSnapshotTakerDeps;
using nvr::server::record::readEventSnapshot;

namespace {

const std::vector<uint8_t> kJpeg = {0xFF, 0xD8, 0xFF, 0xE0, 'j', 0xFF, 0xD9};
const std::vector<uint8_t> kIdr = {0, 0, 0, 1, 0x67, 0, 0, 0, 1, 0x65, 0x88};

struct Fixture {
  Env env;
  std::string cam = env.addCamera("rtsp://127.0.0.1/a", "rtsp://127.0.0.1/b");
  std::string cam2 = env.addCamera("rtsp://127.0.0.1/c", "rtsp://127.0.0.1/d");
  std::atomic<bool> jpeg_ok{true}, masked{false};
  std::atomic<int> fetches{0};

  EventSnapshotTakerDeps deps(int64_t min_interval_us = 5'000'000) {
    EventSnapshotTakerDeps d;
    d.keys = env.keys.get();
    d.events = &env.index->events();
    d.root = env.vol;
    d.camera = [this](const std::string& id) { return db::CameraRepo(*env.nvrdb).get(id); };
    d.fetch_jpeg = [this](const nvr::dto::Camera&) -> std::optional<EventSnapshotData> {
      ++fetches;
      if (!jpeg_ok) return std::nullopt;
      return EventSnapshotData{kJpeg, "image/jpeg"};
    };
    d.latest_idr = [](const std::string&) -> std::optional<EventSnapshotData> { return EventSnapshotData{kIdr, "video/h264"}; };
    d.masked = [this](const nvr::dto::Camera&) { return masked.load(); };
    d.min_interval_us = min_interval_us;
    return d;
  }
  nvr::dto::Event event(const std::string& camera, const std::string& type = "motion") {
    nvr::dto::Event ev;
    ev.id = nvr::Uuid::generate().str();
    ev.camera_id = camera;
    ev.type = type;
    ev.start_us = nvr::nowUs();
    env.index->events().insert(ev);
    return ev;
  }
  std::optional<EventSnapshotData> stored(const std::string& id) {
    auto ev = env.index->events().byId(id);
    if (!ev || ev->snapshot_path.empty()) return std::nullopt;
    return readEventSnapshot(*env.keys, *ev);
  }
};

}  // namespace

TEST(EventSnapshotTaker, StoresCameraJpegElseLatestIdr) {
  Fixture f;
  EventSnapshotTaker t(f.deps(0));
  const auto a = f.event(f.cam);
  ASSERT_TRUE(t.take(a));
  auto s = f.stored(a.id);
  ASSERT_TRUE(s);
  EXPECT_EQ(s->data, kJpeg);
  EXPECT_EQ(s->content_type, "image/jpeg");
  // 카메라 JPEG 을 못 받으면 마지막 키프레임(IDR 원본)
  f.jpeg_ok = false;
  const auto b = f.event(f.cam);
  ASSERT_TRUE(t.take(b));
  s = f.stored(b.id);
  ASSERT_TRUE(s);
  EXPECT_EQ(s->data, kIdr);
  EXPECT_EQ(s->content_type, "video/h264");
}

TEST(EventSnapshotTaker, SkipsMaskedStatusSystemAndTooFrequent) {
  Fixture f;
  EventSnapshotTaker t(f.deps());
  // 마스크 카메라: 받지도 않고 남기지도 않는다
  f.masked = true;
  const auto m = f.event(f.cam);
  EXPECT_FALSE(t.take(m));
  EXPECT_EQ(f.fetches.load(), 0);
  EXPECT_FALSE(f.stored(m.id));
  f.masked = false;
  // 카메라 상태 이벤트 · 시스템 이벤트는 대상이 아니다
  EXPECT_FALSE(t.take(f.event(f.cam2, "camera.offline")));
  EXPECT_FALSE(t.take(f.event("", "storage.volume_full")));
  // 같은 카메라 5초 안의 두 번째 이벤트는 건너뛰고, 다른 카메라는 받는다
  const auto first = f.event(f.cam2), second = f.event(f.cam2), other = f.event(f.cam);
  EXPECT_TRUE(t.take(first));
  EXPECT_FALSE(t.take(second));
  EXPECT_FALSE(f.stored(second.id));
  EXPECT_TRUE(t.take(other));
}

// 이벤트 경로(onEvent)는 큐에 넣고 바로 돌아오며, 작업 스레드가 받아 snapshot_path 를 채운다.
TEST(EventSnapshotTaker, OnEventFillsSnapshotPathInBackground) {
  Fixture f;
  EventSnapshotTaker t(f.deps(0));
  t.start();
  const auto ev = f.event(f.cam);
  t.onEvent(ev);
  ASSERT_TRUE(waitUntil([&] { return f.stored(ev.id).has_value(); }, 10s));
  EXPECT_EQ(f.stored(ev.id)->data, kJpeg);
  t.stop();
}

// 받을 주소는 등록 때 저장된 카메라의 snapshot_uri 뿐이다 — 이벤트 data 에 실린 주소는 쓰지 않는다(리뷰 95da 조건, 서버는
// OnvifManager::fetchSnapshot 이 그 카메라의 securityFor 를 건 SoapClient 로 받는다).
TEST(EventSnapshotTaker, FetchUsesStoredCameraNotEventData) {
  Fixture f;
  db::CameraRepo repo(*f.env.nvrdb);
  auto c = *repo.get(f.cam);
  c.media_profiles[0].snapshot_uri = "http://127.0.0.1/stored-snapshot";
  repo.put(c, std::nullopt);
  auto d = f.deps(0);
  std::string asked;
  d.fetch_jpeg = [&](const nvr::dto::Camera& cam) -> std::optional<EventSnapshotData> {
    asked = cam.media_profiles[0].snapshot_uri;
    return EventSnapshotData{kJpeg, "image/jpeg"};
  };
  EventSnapshotTaker t(std::move(d));
  auto ev = f.event(f.cam);
  ev.data = {{"snapshot_uri", "http://10.9.9.9/evil"}};
  ASSERT_TRUE(t.take(ev));
  EXPECT_EQ(asked, "http://127.0.0.1/stored-snapshot");
}

// 종료 중 들어온 이벤트(stop 뒤 · start 전)는 버린다 — 작업 스레드가 없는데 큐에 쌓이거나 받기를 시작하지 않는다(리뷰2 88be M1).
// 서버는 종료 때 OnvifManager::stopPullPoints 로 구독기를 먼저 멈춰 이 객체가 파괴된 뒤에는 싱크가 불리지 않게 한다.
TEST(EventSnapshotTaker, EventsDuringShutdownAreDropped) {
  Fixture f;
  EventSnapshotTaker t(f.deps(0));
  const auto before = f.event(f.cam);
  t.onEvent(before);  // start 전
  t.start();
  t.stop();
  const auto after = f.event(f.cam);
  t.onEvent(after);  // stop 뒤
  std::this_thread::sleep_for(200ms);
  EXPECT_FALSE(f.stored(before.id));
  EXPECT_FALSE(f.stored(after.id));
  EXPECT_EQ(f.fetches.load(), 0);
}

// 리뷰2 fffa M1 — 마스크 판정을 주지 않아도(서버 배선) 카메라의 privacy_masks.masks 가 비지 않으면 마스크 카메라다:
// 이벤트 스냅샷(.snap)을 남기지 않고(PRD R8.9 1단계 — 원본을 내보내지 않음), 마스크를 지우면 다시 남긴다.
TEST(EventSnapshotTaker, CameraWithPrivacyMasksKeepsNoSnapshot) {
  Fixture f;
  auto d = f.deps(0);
  d.masked = nullptr;  // 기본 판정(hasPrivacyMasks)
  EventSnapshotTaker t(std::move(d));
  db::CameraRepo repo(*f.env.nvrdb);
  const nlohmann::json mask = {{"id", "m1"}, {"name", "창문"}, {"kind", "rect"},
                               {"points", {{0.1, 0.1}, {0.2, 0.1}, {0.2, 0.2}, {0.1, 0.2}}}};
  repo.updateFields(f.cam, {{"privacy_masks", {{"masks", nlohmann::json::array({mask})}}}});
  const auto masked = f.event(f.cam);
  EXPECT_FALSE(t.take(masked));
  EXPECT_FALSE(f.stored(masked.id));
  EXPECT_EQ(f.fetches.load(), 0);  // 카메라에서 받지도 않는다

  repo.updateFields(f.cam, {{"privacy_masks", {{"masks", nlohmann::json::array()}}}});  // 마스크 0개 = 마스크 아님
  const auto empty = f.event(f.cam);
  EXPECT_TRUE(t.take(empty));
  EXPECT_TRUE(f.stored(empty.id));

  repo.updateFields(f.cam, {{"privacy_masks", {{"masks", nlohmann::json::array({mask})}}}});
  EXPECT_FALSE(t.take(f.event(f.cam)));
  repo.updateFields(f.cam, {{"privacy_masks", nullptr}});  // 지움 → 다시 남긴다
  const auto cleared = f.event(f.cam);
  EXPECT_TRUE(t.take(cleared));
  EXPECT_TRUE(f.stored(cleared.id));

  // 재리뷰2 MINOR — 받는 동안(카메라 JPEG ≤3초) 마스크가 걸리면 쓰기 직전에 다시 보고 남기지 않는다
  auto d2 = f.deps(0);
  d2.masked = nullptr;
  d2.fetch_jpeg = [&](const nvr::dto::Camera&) -> std::optional<EventSnapshotData> {
    repo.updateFields(f.cam, {{"privacy_masks", {{"masks", nlohmann::json::array({mask})}}}});
    return EventSnapshotData{kJpeg, "image/jpeg"};
  };
  EventSnapshotTaker t2(std::move(d2));
  const auto racing = f.event(f.cam);
  EXPECT_FALSE(t2.take(racing));
  EXPECT_FALSE(f.stored(racing.id));
}
