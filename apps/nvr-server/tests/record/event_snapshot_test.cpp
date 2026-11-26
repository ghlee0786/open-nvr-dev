// 이벤트 스냅샷 저장소(PRD R6 · R8.9): 클립 DEK(scope clip, ref = 이벤트 id)로 암호화해 events/<yyyymmdd>/<id>.snap 에 쓰고
// 그 이벤트로만 복호화된다. 변조 · 다른 이벤트 자리로 옮김 · DEK 파기 · 파일 없음은 읽지 못하고(→ 404 no_snapshot),
// 마스크 카메라는 원본을 쓰지 않는다.
#include <gtest/gtest.h>

#include <fstream>
#include <iterator>

#include "record/event_snapshot.h"
#include "record_env.h"

using namespace rectest;
using nvr::server::record::readEventSnapshot;
using nvr::server::record::writeEventSnapshot;

namespace {

nvr::dto::Event event(const std::string& cam, int64_t start_us) {
  nvr::dto::Event ev;
  ev.id = nvr::Uuid::generate().str();
  ev.camera_id = cam;
  ev.type = "motion";
  ev.start_us = start_us;
  return ev;
}

std::string readAll(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

std::string u8(const fs::path& p) {
  const auto s = p.u8string();
  return {s.begin(), s.end()};
}

const std::vector<uint8_t> kJpeg = {0xFF, 0xD8, 0xFF, 0xE0, 'c', 'a', 'm', 'e', 'r', 'a', 0xFF, 0xD9};

}  // namespace

TEST(EventSnapshot, RoundTripsWithClipDekAndKeepsContentType) {
  Env env;
  auto ev = event("cam-1", nvr::dayStartUs("20261126") + 3'600'000'000);
  const auto path = writeEventSnapshot(*env.keys, env.vol, ev, kJpeg, "image/jpeg", 1, false);
  ASSERT_TRUE(path);
  EXPECT_EQ(*path, env.vol / "events" / "20261126" / (ev.id + ".snap"));  // 서버 시계 기준 이벤트 날짜
  EXPECT_EQ(readAll(*path).find("camera"), std::string::npos);            // 평문이 파일에 없다
  ev.snapshot_path = u8(*path);
  const auto got = readEventSnapshot(*env.keys, ev);
  ASSERT_TRUE(got);
  EXPECT_EQ(got->data, kJpeg);
  EXPECT_EQ(got->content_type, "image/jpeg");
  // IDR 원본도 content_type 을 그대로 돌려준다
  auto ev2 = event("cam-1", ev.start_us);
  const std::vector<uint8_t> idr = {0, 0, 0, 1, 0x65, 0x88};
  const auto p2 = writeEventSnapshot(*env.keys, env.vol, ev2, idr, "video/h264", 2, false);
  ASSERT_TRUE(p2);
  ev2.snapshot_path = u8(*p2);
  const auto got2 = readEventSnapshot(*env.keys, ev2);
  ASSERT_TRUE(got2);
  EXPECT_EQ(got2->data, idr);
  EXPECT_EQ(got2->content_type, "video/h264");
}

TEST(EventSnapshot, TamperMoveShredAndMissingAreNotReadable) {
  Env env;
  auto ev = event("cam-1", nvr::nowUs());
  const auto path = writeEventSnapshot(*env.keys, env.vol, ev, kJpeg, "image/jpeg", 1, false);
  ASSERT_TRUE(path);
  ev.snapshot_path = u8(*path);
  ASSERT_TRUE(readEventSnapshot(*env.keys, ev));

  // DEK 를 kc_aead 키로 직접 써서는 풀리지 않는다 — 파일 키는 KBKDF 로 유도한다(리뷰 ed5d M1 · PRD R2 키 분리)
  {
    const std::string b = readAll(*path);
    const size_t ct_len = static_cast<uint8_t>(b[74]), body = 75 + ct_len;
    uint64_t key_id = 0;
    for (int i = 0; i < 8; ++i) key_id |= static_cast<uint64_t>(static_cast<uint8_t>(b[6 + i])) << (8 * i);
    const auto key = env.keys->byId(static_cast<int64_t>(key_id));
    ASSERT_TRUE(key);
    const std::string aad = "nvr-snap/1/" + ev.camera_id + "/" + ev.id + "/image/jpeg";
    std::vector<uint8_t> pt(b.size() - body);
    EXPECT_NE(kc_aead_decrypt(KC_SUITE_ARIA256_GCM, key->dek.data(), reinterpret_cast<const uint8_t*>(b.data() + 46),
                              reinterpret_cast<const uint8_t*>(aad.data()), aad.size(),
                              reinterpret_cast<const uint8_t*>(b.data() + body), pt.size(), pt.data(),
                              reinterpret_cast<const uint8_t*>(b.data() + 58)),
              KC_OK);
  }

  // 다른 이벤트(같은 카메라)의 자리로 파일을 옮겨도 열리지 않는다 — DEK ref · AAD 가 이벤트에 묶여 있다
  auto other = event("cam-1", ev.start_us);
  other.snapshot_path = ev.snapshot_path;
  EXPECT_FALSE(readEventSnapshot(*env.keys, other));
  // 같은 이벤트 id 라도 카메라가 다르면 열리지 않는다
  auto moved_cam = ev;
  moved_cam.camera_id = "cam-2";
  EXPECT_FALSE(readEventSnapshot(*env.keys, moved_cam));

  // 암호문 한 바이트 변조
  std::string bytes = readAll(*path);
  bytes.back() = static_cast<char>(bytes.back() ^ 0x01);
  const fs::path tampered = path->parent_path() / "tampered.snap";
  std::ofstream(tampered, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  auto t = ev;
  t.snapshot_path = u8(tampered);
  EXPECT_FALSE(readEventSnapshot(*env.keys, t));

  // 파일 없음 · 경로 없음
  auto missing = ev;
  missing.snapshot_path = u8(path->parent_path() / "none.snap");
  EXPECT_FALSE(readEventSnapshot(*env.keys, missing));
  auto empty = ev;
  empty.snapshot_path.clear();
  EXPECT_FALSE(readEventSnapshot(*env.keys, empty));

  // clip DEK 를 파기하면(이벤트 보존 · 파기) 더는 읽지 못한다
  ASSERT_TRUE(env.keys->shred(nvr::store::DekScope::Clip, "cam-1", nvr::dayOf(ev.start_us), ev.id,
                              nvr::store::ShredReason::Retention));
  EXPECT_FALSE(readEventSnapshot(*env.keys, ev));
}

// 프라이버시 마스크가 걸린 카메라(2단계 기능)의 원본 JPEG 은 저장하지 않는다 — 마스크 전 원본이 남거나 제공되지 않게(R8.9).
TEST(EventSnapshot, MaskedCameraIsNotStored) {
  Env env;
  const auto ev = event("cam-1", nvr::nowUs());
  EXPECT_FALSE(writeEventSnapshot(*env.keys, env.vol, ev, kJpeg, "image/jpeg", 1, true));
  EXPECT_FALSE(fs::exists(env.vol / "events"));
  EXPECT_THROW(writeEventSnapshot(*env.keys, env.vol, ev, kJpeg, "image/jpeg", 3, false), std::invalid_argument);  // 평문 · 128비트 suite 없음
}
