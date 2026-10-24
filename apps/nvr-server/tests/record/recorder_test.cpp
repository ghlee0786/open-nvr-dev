// Recorder 시험 — 합성 H.264 프레임으로 세그먼트 경계 · 파일 경계 · 암호화 · 인덱스 · span · 복구를 본다.
#include <gtest/gtest.h>

#include <mutex>

#include "nvrcore/media_protocol.h"
#include "nvrcore/time.h"
#include "nvrstore/recovery.h"
#include "playback/playback_session.h"
#include "record/recorder.h"
#include "record_env.h"

using namespace rectest;
namespace playback = nvr::server::playback;
using nvr::server::record::Recorder;
using nvr::server::record::RecorderOptions;

namespace {

constexpr int64_t kSec = 1'000'000;

// [from_us, from_us + seconds) 를 fps 로, gop 프레임마다 IDR 로 넣는다.
void feed(Recorder& rec, const std::string& cam, int64_t from_us, double seconds, int fps = 30, int gop = 30) {
  const int n = static_cast<int>(seconds * fps);
  for (int i = 0; i < n; ++i) rec.onFrame(cam, 0, h264Frame(from_us + i * kSec / fps, i % gop == 0));
}

std::vector<store::SegmentRow> segs(Env& env, const std::string& cam) {
  return env.index->segments(cam, 0, 0, INT64_MAX);
}

}  // namespace

TEST(Recorder, SegmentsCloseAtIdrAfterTargetAndNewValueAppliesToNextSegment) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, nvr::Uuid::generate()});
  rec.start();
  rec.onStreamInfo(cam, 0, h264Params());
  rec.onFrame(cam, 1, h264Frame(1, true));  // sub 채널은 녹화하지 않는다

  const int64_t t0 = pastStartUs(60 * kSec, 13 * kSec);
  // 첫 IDR 전 프레임은 버린다.
  for (int i = 1; i <= 5; ++i) rec.onFrame(cam, 0, h264Frame(t0 - i * kSec / 30, false));
  feed(rec, cam, t0, 6);
  // 4초 IDR 에서 첫 세그먼트가 닫히고 둘째 세그먼트(목표 4초)가 열린 뒤에 설정을 바꾼다.
  ASSERT_TRUE(waitUntil([&] { return segs(env, cam).size() == 1; }, std::chrono::seconds(10)));
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  env.setRecording(cam, [](auto& r) { r.segment_seconds = 2; });
  feed(rec, cam, t0 + 6 * kSec, 7);
  rec.stop();

  auto s = segs(env, cam);
  ASSERT_EQ(s.size(), 5u);
  const std::vector<int64_t> want = {4, 4, 2, 2};  // 마지막은 stop 으로 닫힌 1초
  for (size_t i = 0; i < s.size(); ++i) {
    EXPECT_EQ(s[i].start_us, t0 + static_cast<int64_t>(i < 3 ? i * 4 : 8 + (i - 2) * 2) * kSec) << i;
    if (i < want.size()) EXPECT_EQ(s[i].end_us - s[i].start_us, want[i] * kSec) << i;
    if (i > 0) EXPECT_EQ(s[i].start_us, s[i - 1].end_us) << i;  // 틈이 없다
    EXPECT_EQ(s[i].kind, 1);
    EXPECT_EQ(s[i].keyframes.size(), static_cast<size_t>(i < 2 ? 4 : (i < 4 ? 2 : 1))) << i;
  }
  EXPECT_NEAR(static_cast<double>(s.back().end_us - s.back().start_us), 1.0 * kSec, 1000.0);
  auto spans = env.index->spans(cam, 0, 0, INT64_MAX);
  ASSERT_EQ(spans.size(), 1u);
  EXPECT_EQ(spans[0].start_us, t0);
  EXPECT_EQ(spans[0].end_us, s.back().end_us);

  auto files = env.index->files();
  ASSERT_EQ(files.size(), 1u);
  EXPECT_EQ(files[0].state, "closed");
  EXPECT_EQ(files[0].start_us, t0);
  EXPECT_EQ(files[0].end_us, s.back().end_us);
  EXPECT_EQ(fromUtf8(files[0].path), store::recFilePath(env.vol, cam, nvr::dayOf(t0), files[0].id));
  EXPECT_EQ(static_cast<uintmax_t>(files[0].size), fs::file_size(fromUtf8(files[0].path)));
  auto key = env.index->keyFor(cam, nvr::dayOf(t0));
  ASSERT_TRUE(key);
  EXPECT_EQ(key->suite, 1);  // ARIA256-GCM
  EXPECT_EQ(files[0].key_id, key->id);
  auto hdr = store::BlockReader::peekHeader(fromUtf8(files[0].path));
  ASSERT_TRUE(hdr);
  EXPECT_EQ(hdr->cipher_suite, 1);
  EXPECT_EQ(hdr->stream, 0);
  verifyFile(env, files[0]);
}

TEST(Recorder, FileClosesAtUtcDayAndHourBoundariesAndUsesCipherSuite) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub", [](auto& c) {
    c.recording.cipher_suite = "LEA256-GCM";
    c.recording.segment_seconds = 60;
  });
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, nvr::Uuid::generate()});
  rec.start();
  rec.onStreamInfo(cam, 0, h264Params());
  // 어제 22:59:30 부터 1fps 로 61분 — 23:59:30 의 1시간 경계와 0시의 날짜 경계를 지난다.
  const int64_t midnight = nvr::dayStartUs(nvr::dayOf(nvr::nowUs()));
  const int64_t t0 = midnight - 3600 * kSec - 30 * kSec;
  feed(rec, cam, t0, 3660, 1, 1);
  rec.stop();

  auto files = env.index->files();
  ASSERT_EQ(files.size(), 3u);
  EXPECT_EQ(files[0].start_us, t0);
  EXPECT_EQ(files[1].start_us, t0 + 3600 * kSec);  // 1시간
  EXPECT_EQ(files[2].start_us, midnight);           // UTC 날짜
  EXPECT_EQ(files[1].end_us, midnight);
  for (const auto& f : files) {
    EXPECT_EQ(f.state, "closed");
    EXPECT_EQ(nvr::dayOf(f.start_us), nvr::dayOf(f.end_us - 1));
    EXPECT_EQ(fromUtf8(f.path), store::recFilePath(env.vol, cam, nvr::dayOf(f.start_us), f.id));
    EXPECT_EQ(env.index->keyById(f.key_id)->suite, 2);  // LEA256-GCM
    verifyFile(env, f);
  }
  EXPECT_EQ(files[0].key_id, files[1].key_id);  // 같은 날 = 같은 DEK
  EXPECT_NE(files[1].key_id, files[2].key_id);
  // 세그먼트 60초 → 날짜 경계에서 짧게 끊긴 것을 빼면 모두 60초
  EXPECT_EQ(env.index->spans(cam, 0, 0, INT64_MAX).size(), 1u);
}

// 자정을 넘는 녹화는 자정의 IDR 에서 파일이 둘로 나뉘지만(날짜마다 DEK), span 은 하나이고 재생은 끊김 없이 넘어간다.
TEST(Recorder, RecordingAcrossMidnightSplitsFilesAndPlaysContinuously) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  const int64_t midnight = nvr::dayStartUs("20261021");
  const int64_t t0 = midnight - 10 * kSec;  // 300번째 프레임(IDR)이 정확히 자정
  {
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, nvr::Uuid::generate()});
    rec.start();
    rec.onStreamInfo(cam, 0, h264Params());
    feed(rec, cam, t0, 20);
    rec.stop();
  }
  auto files = env.index->files();
  ASSERT_EQ(files.size(), 2u);
  EXPECT_EQ(files[0].start_us, t0);
  EXPECT_EQ(files[0].end_us, midnight);
  EXPECT_EQ(files[1].start_us, midnight);
  EXPECT_EQ(nvr::dayOf(files[0].start_us), "20261020");
  EXPECT_EQ(nvr::dayOf(files[1].start_us), "20261021");
  EXPECT_NE(files[0].key_id, files[1].key_id);
  for (const auto& f : files) {
    EXPECT_EQ(f.state, "closed");
    verifyFile(env, f);
  }
  auto spans = env.index->spans(cam, 0, 0, INT64_MAX);
  ASSERT_EQ(spans.size(), 1u);
  EXPECT_EQ(spans[0].start_us, t0);

  // 자정 2초 전부터 1x 로 재생해 자정 1초 뒤 프레임까지 받는다 — 프레임이 하나도 빠지지 않고 GAP 도 없다.
  std::mutex mu;
  std::vector<int64_t> ts;
  bool gap = false;
  playback::PlaybackSession::Options o;
  o.stream_id = 1;
  o.cameras = {cam};
  o.start_us = midnight - 2 * kSec;
  playback::PlaybackSession s(*env.index, *env.keys, o, [&](std::vector<uint8_t> bytes) {
    nvr::media::Decoder d;
    d.feed(bytes.data(), bytes.size());
    auto m = d.next();
    if (!m) return;
    std::lock_guard lk(mu);
    if (m->header.type == nvr::media::MsgType::Gap) gap = true;
    if (m->header.type == nvr::media::MsgType::Frame)
      ts.push_back(nvr::media::decodeFrame(m->header, m->payload)->first.ts_us);
  });
  s.start();
  const bool crossed = waitUntil(
      [&] {
        std::lock_guard lk(mu);
        return !ts.empty() && ts.back() >= midnight + kSec;
      },
      std::chrono::seconds(30));
  s.stop();
  ASSERT_TRUE(crossed);
  std::lock_guard lk(mu);
  EXPECT_FALSE(gap);
  const int64_t first = ((ts.front() - t0) * 30 + kSec / 2) / kSec;  // 첫 프레임의 순번(feed 의 시각은 내림이라 반올림)
  for (size_t i = 0; i < ts.size(); ++i) EXPECT_EQ(ts[i], t0 + (first + static_cast<int64_t>(i)) * kSec / 30) << i;
}

TEST(Recorder, ChannelDownClosesFileAndModeOffStopsRecording) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, nvr::Uuid::generate()});
  rec.start();
  rec.onStreamInfo(cam, 0, h264Params());
  const int64_t t0 = pastStartUs(120 * kSec, 22 * kSec);
  feed(rec, cam, t0, 2.5);
  rec.onChannelDown(cam, 0);
  feed(rec, cam, t0 + 10 * kSec, 2);
  ASSERT_TRUE(waitUntil([&] { return env.index->files().size() == 2; }, std::chrono::seconds(10)));
  env.setRecording(cam, [](auto& r) { r.mode = "off"; });
  rec.onChannelDown(cam, 0);
  feed(rec, cam, t0 + 20 * kSec, 2);
  rec.stop();

  auto files = env.index->files();
  ASSERT_EQ(files.size(), 2u);
  for (const auto& f : files) EXPECT_EQ(f.state, "closed");
  auto s = segs(env, cam);
  ASSERT_EQ(s.size(), 2u);
  EXPECT_EQ(s[0].start_us, t0);
  EXPECT_EQ(s[1].start_us, t0 + 10 * kSec);
  EXPECT_EQ(env.index->spans(cam, 0, 0, INT64_MAX).size(), 2u);  // 8초 틈
}

// 비정상 종료: 인덱스에는 첫 세그먼트만 있고, 파일은 state=open 이고 마지막 세그먼트 중간에서 잘렸다.
TEST(Recorder, StartRecoversTruncatedOpenFile) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  const auto cam2 = env.addCamera("rtsp://y/main", "rtsp://y/sub");
  const int64_t t0 = pastStartUs(300 * kSec, 11 * kSec);
  {
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, nvr::Uuid::generate()});
    rec.start();
    feed(rec, cam, t0, 11);
    feed(rec, cam2, t0, 5);
    rec.stop();
  }
  auto files = env.index->files();
  ASSERT_EQ(files.size(), 2u);
  const auto& f = files[0].camera_id == cam ? files[0] : files[1];
  const auto& f2 = files[0].camera_id == cam ? files[1] : files[0];
  auto before = segs(env, cam);
  ASSERT_EQ(before.size(), 3u);  // [0,4) [4,8) [8,11)
  const auto path = fromUtf8(f.path);
  // 마지막 프레임 중간까지 자른다(SEG_END 와 마지막 프레임이 사라진다).
  uint64_t last_frame = 0;
  {
    store::BlockReader r(path, env.keys->byId(f.key_id)->aead.get());
    store::Record rec;
    while (r.nextRecord(rec) == store::ReadStatus::Ok)
      if (rec.type == store::RecordType::Frame) last_frame = rec.offset;
  }
  ASSERT_GT(last_frame, 0u);
  fs::resize_file(path, last_frame + 40);
  env.sql("UPDATE rec_files SET state='open', size=4096, end_us=start_us WHERE id IN (" + std::to_string(f.id) + "," +
          std::to_string(f2.id) + ")");
  env.sql("DELETE FROM segments WHERE file_id=" + std::to_string(f.id) + " AND seg_no>0");
  // 둘째 파일은 DEK 가 없어 복구할 수 없다 → damaged
  env.keys->shred(cam2, nvr::dayOf(t0));

  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, nvr::Uuid::generate()});
  rec.start();
  rec.stop();

  auto after = segs(env, cam);
  ASSERT_EQ(after.size(), 3u);
  EXPECT_EQ(after[0].start_us, before[0].start_us);
  EXPECT_EQ(after[1].start_us, before[1].start_us);
  EXPECT_EQ(after[1].end_us, t0 + 239 * kSec / 30);  // 파일 안의 SEG_END 는 마지막 프레임 시각
  EXPECT_EQ(after[2].start_us, before[2].start_us);
  EXPECT_EQ(after[2].frames, before[2].frames - 1);  // 잘린 마지막 프레임만 잃는다
  auto row = env.index->fileById(f.id);
  ASSERT_TRUE(row);
  EXPECT_EQ(row->state, "closed");
  EXPECT_EQ(static_cast<uintmax_t>(row->size), fs::file_size(path));
  EXPECT_EQ(row->end_us, after[2].end_us);
  verifyFile(env, *row);
  EXPECT_EQ(env.index->fileById(f2.id)->state, "damaged");
}
