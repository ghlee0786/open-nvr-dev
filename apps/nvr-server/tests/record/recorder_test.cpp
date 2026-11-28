// Recorder 시험 — 합성 H.264 프레임으로 세그먼트 경계 · 파일 경계 · 암호화 · 인덱스 · span · 복구를 본다.
#include <gtest/gtest.h>

#include <atomic>
#include <condition_variable>
#include <fstream>
#include <map>
#include <iterator>
#include <mutex>

#include "nvrcore/log.h"
#include "nvrcore/media_protocol.h"
#include "nvrcore/time.h"
#include "nvrstore/recovery.h"
#include "playback/playback_session.h"
#include "nvrstore/event_index.h"
#include "record/recorder.h"
#include "record/volume_marker.h"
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
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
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
  auto key = env.keys->byId(files[0].key_id);
  ASSERT_TRUE(key);
  EXPECT_EQ(key->suite, 1);  // ARIA256-GCM
  EXPECT_EQ(key->camera_id, cam);
  EXPECT_EQ(key->day, nvr::dayOf(t0));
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
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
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
    EXPECT_EQ(env.keys->byId(f.key_id)->suite, 2);  // LEA256-GCM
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
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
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
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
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
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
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
    auto r = store::BlockReader::open(path, resolverOf(env));
    store::Record rec;
    while (r->nextRecord(rec) == store::ReadStatus::Ok)
      if (rec.type == store::RecordType::Frame) last_frame = rec.offset;
  }
  ASSERT_GT(last_frame, 0u);
  fs::resize_file(path, last_frame + 40);
  env.sql("UPDATE rec_files SET state='open', size=4096, end_us=start_us WHERE id IN (" + std::to_string(f.id) + "," +
          std::to_string(f2.id) + ")");
  env.sql("DELETE FROM segments WHERE file_id=" + std::to_string(f.id) + " AND seg_no>0");
  // 둘째 파일은 DEK 가 없어 복구할 수 없다 → damaged
  env.keys->shred(store::DekScope::Rec, cam2, nvr::dayOf(t0), "", store::ShredReason::Manual);

  nvr::log::init(env.tmp.path(), "info", "recover.jsonl");  // 시작 복구 요약 로그를 받는다
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
  rec.start();
  rec.stop();
  // 감사 rec.recover 배선 전까지 시작 복구의 흔적은 요약 로그다 — damaged(변조 신호)가 남아야 한다.
  nvr::log::get()->flush();
  bool summary = false;
  {
    std::ifstream in(env.tmp.path() / "recover.jsonl");
    for (std::string line; std::getline(in, line);) {
      const auto j = nlohmann::json::parse(line, nullptr, false);
      if (j.is_object() && j.value("event", "") == "rec.recover")
        summary = j.value("damaged", -1) == 1 && j.value("key_missing", -1) == 1 && j["files"].size() == 2;
    }
  }
  nvr::log::get()->sinks().clear();
  EXPECT_TRUE(summary) << "rec.recover 요약 로그가 없거나 damaged · key_missing 이 틀리다";

  auto after = segs(env, cam);
  ASSERT_EQ(after.size(), 3u);
  EXPECT_EQ(after[0].start_us, before[0].start_us);
  EXPECT_EQ(after[1].start_us, before[1].start_us);
  EXPECT_EQ(after[1].end_us, t0 + 239 * kSec / 30);  // 파일 안의 SEG_END 는 마지막 프레임 시각
  EXPECT_EQ(after[2].start_us, before[2].start_us);
  EXPECT_EQ(after[2].frames, before[2].frames - 1);  // 잘린 마지막 프레임만 잃는다
  auto row = env.index->fileById(f.id);
  ASSERT_TRUE(row);
  EXPECT_EQ(row->state, "recovered");  // PRD R2.3 — recoverFile 이 닫은 파일
  EXPECT_EQ(static_cast<uintmax_t>(row->size), fs::file_size(path));
  EXPECT_EQ(row->end_us, after[2].end_us);
  verifyFile(env, *row);
  EXPECT_EQ(env.index->fileById(f2.id)->state, "damaged");
  // 시작 복구 결과(감사 rec.recover): 두 open 행 모두 recoverFile 목록에, DEK 가 없는 쪽은 key_missing 으로도 센다.
  const auto st = rec.startupRecovery();
  EXPECT_EQ(st.recovered, 1);
  EXPECT_EQ(st.key_missing, 1);
  std::map<int64_t, std::string> listed;
  for (const auto& x : st.files) listed[x.file_id] = x.state;
  EXPECT_EQ(listed, (std::map<int64_t, std::string>{{f.id, "recovered"}, {f2.id, "damaged"}}));
}

namespace {

// 헤더 바이트 58(kdf)
int kdfOf(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::vector<char> h(store::kFileHeaderSize);
  in.read(h.data(), static_cast<std::streamsize>(h.size()));
  return static_cast<uint8_t>(h[58]);
}

}  // namespace

// 녹화기는 정식 파일 키(kdf 1 = KBKDF(DEK))로 쓴다 — 옛 생성자 · compatKdk(0x80)가 아니다(감사 S1, S5 R3).
TEST(Recorder, NewFilesUseKbkdfFileKeys) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
  EXPECT_EQ(rec.writtenBytes(), 0);
  rec.start();
  rec.onStreamInfo(cam, 0, h264Params());
  feed(rec, cam, pastStartUs(120 * kSec, 6 * kSec), 6);
  rec.stop();
  const auto files = env.index->files();
  ASSERT_EQ(files.size(), 1u);
  EXPECT_GT(rec.writtenBytes(), 0);  // 노드 부하 write_mbs 의 계수기(S14b) — 파일에 쓴 프레임 바이트
  EXPECT_LE(rec.writtenBytes(), files[0].size);
  EXPECT_EQ(kdfOf(fromUtf8(files[0].path)), 1);
  EXPECT_EQ(files[0].day, nvr::dayOf(files[0].start_us));
  EXPECT_TRUE(files[0].last_seq);  // 닫을 때 FILE_END seq 를 적는다
  verifyFile(env, files[0]);
}

// 같은 번호의 파일이 이미 있으면(이전 판 사본 DB · 지운 행) 덮어쓰지 않고 다음 번호로 연다.
TEST(Recorder, ExistingFileWithTheNextNumberIsNeverOverwritten) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  const int64_t t0 = pastStartUs(120 * kSec, 6 * kSec);
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
  rec.start();  // 번호 고수위는 여기서 정해진다(볼륨이 비어 1 부터)
  const auto taken = store::recFilePath(env.vol, cam, nvr::dayOf(t0), 1);
  fs::create_directories(taken.parent_path());
  std::ofstream(taken, std::ios::binary) << "다른 녹화";
  rec.onStreamInfo(cam, 0, h264Params());
  feed(rec, cam, t0, 6);
  rec.stop();
  std::ifstream in(taken, std::ios::binary);
  EXPECT_EQ(std::string(std::istreambuf_iterator<char>(in), {}), "다른 녹화");  // 덮어쓴 바이트 0
  const auto files = env.index->files();
  ASSERT_EQ(files.size(), 1u);
  EXPECT_EQ(files[0].id, 2);
  EXPECT_EQ(files[0].start_us, t0);  // 그 자리에서 다음 번호로 열어 첫 GOP 를 잃지 않는다
  verifyFile(env, files[0]);
}

// 정전 흉내 ① 파일을 만들고 행을 커밋하기 전에 꺼졌다(행 없는 .nvb) ② 열린 파일의 행만 남았다 — 다음 시작의 reconcile 이
// ① 을 고아로 색인하고 ② 를 recoverFile 로 닫는다. 그 뒤 녹화는 그 번호들을 다시 쓰지 않는다.
TEST(Recorder, StartAfterPowerLossIndexesOrphansAndNeverReusesTheirNumbers) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  const int64_t t0 = pastStartUs(600 * kSec, 30 * kSec);
  {
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
    rec.start();
    rec.onStreamInfo(cam, 0, h264Params());
    feed(rec, cam, t0, 6);
    rec.onChannelDown(cam, 0);
    feed(rec, cam, t0 + 10 * kSec, 6);
    rec.stop();
  }
  auto files = env.index->files();
  ASSERT_EQ(files.size(), 2u);
  // ① 첫 파일의 행 · 세그먼트가 커밋되지 않은 것처럼 지운다. ② 둘째 파일은 열린 채 꺼진 것처럼.
  env.sql("DELETE FROM segments WHERE file_id=" + std::to_string(files[0].id));
  env.sql("DELETE FROM rec_files WHERE id=" + std::to_string(files[0].id));
  env.sql("UPDATE rec_files SET state='open' WHERE id=" + std::to_string(files[1].id));
  const auto orphan_bytes = fs::file_size(fromUtf8(files[0].path));
  {
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
    rec.start();
    rec.onStreamInfo(cam, 0, h264Params());
    feed(rec, cam, t0 + 20 * kSec, 6);
    rec.stop();
  }
  const auto after = env.index->files();
  ASSERT_EQ(after.size(), 3u);
  EXPECT_EQ(after[0].id, files[0].id);
  EXPECT_EQ(after[0].state, "closed");  // 고아 — FILE_END 가 정상이라 그대로 색인
  EXPECT_EQ(fs::file_size(fromUtf8(after[0].path)), orphan_bytes);
  EXPECT_EQ(after[1].state, "closed");  // 열린 행이었지만 파일은 닫혀 있었다(recoverFile 이 고치지 않음)
  EXPECT_GT(after[2].id, files[1].id);
  EXPECT_FALSE(env.index->segmentsOfFile(after[0].id).empty());
  for (const auto& f : after) verifyFile(env, f);
}

// 옛 recindex.db 사본으로 바뀌어도(사본은 뒤 파일들을 모른다) 다음 녹화는 디스크의 파일을 덮어쓰지 않는다.
TEST(Recorder, OldCopyOfTheIndexNeverOverwritesFiles) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  const int64_t t0 = pastStartUs(600 * kSec, 30 * kSec);
  auto session = [&](int64_t from) {
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
    rec.start();
    rec.onStreamInfo(cam, 0, h264Params());
    feed(rec, cam, from, 6);
    rec.stop();
  };
  session(t0);
  const fs::path db = env.tmp.path() / "recindex.db", copy = env.tmp.path() / "recindex-old.db";
  env.index.reset();
  fs::copy_file(db, copy);
  env.index = store::RecIndex::open(db);
  session(t0 + 10 * kSec);
  const auto later = env.index->files();
  ASSERT_EQ(later.size(), 2u);
  std::ifstream in(fromUtf8(later[1].path), std::ios::binary);
  const std::string bytes(std::istreambuf_iterator<char>(in), {});
  env.index.reset();
  fs::copy_file(copy, db, fs::copy_options::overwrite_existing);
  fs::remove(db.string() + "-wal");
  fs::remove(db.string() + "-shm");
  env.index = store::RecIndex::open(db);
  session(t0 + 20 * kSec);
  const auto files = env.index->files();
  ASSERT_EQ(files.size(), 3u);  // 사본이 모르던 파일은 고아로 다시 색인
  std::ifstream again(fromUtf8(later[1].path), std::ios::binary);
  EXPECT_EQ(std::string(std::istreambuf_iterator<char>(again), {}), bytes);
  EXPECT_GT(files[2].id, later[1].id);
  for (const auto& f : files) verifyFile(env, f);
}

// DEK 가 파기된 고아 .nvb(행 없음)는 읽을 수 없어 recoverFile 목록 밖 — key_missing 으로 따로 센다(리뷰 54bc).
TEST(Recorder, OrphanWithShreddedKeyIsCountedAsKeyMissing) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  const int64_t t0 = pastStartUs(600 * kSec, 10 * kSec);
  {
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
    rec.start();
    rec.onStreamInfo(cam, 0, h264Params());
    feed(rec, cam, t0, 5);
    rec.stop();
  }
  const auto files = env.index->files();
  ASSERT_EQ(files.size(), 1u);
  env.sql("DELETE FROM segments WHERE file_id=" + std::to_string(files[0].id));
  env.sql("DELETE FROM rec_files WHERE id=" + std::to_string(files[0].id));
  env.keys->shred(store::DekScope::Rec, cam, nvr::dayOf(t0), "", store::ShredReason::Manual);
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
  rec.start();
  rec.stop();
  const auto st = rec.startupRecovery();
  EXPECT_EQ(st.key_missing, 1);
  EXPECT_TRUE(st.files.empty());
  ASSERT_TRUE(env.index->fileById(files[0].id));
  EXPECT_EQ(env.index->fileById(files[0].id)->state, "damaged");  // 지우지 않고 damaged 로 색인
}

// 암호 모듈이 정상인데 쓰다 실패하면(인덱스 오류 등) 버리지 않고 정상으로 닫는다 — 버리기(FILE_END 없이)는 모듈 ERROR ·
// 볼륨 장애에만(리뷰 54bc).
TEST(Recorder, WriteFailureWithApprovedModuleClosesTheFileNormally) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
  rec.start();
  rec.onStreamInfo(cam, 0, h264Params());
  const int64_t t0 = pastStartUs(600 * kSec, 10 * kSec);
  feed(rec, cam, t0, 2);
  ASSERT_TRUE(waitUntil([&] { return env.index->files().size() == 1; }, std::chrono::seconds(10)));
  env.sql("DROP TABLE segments");  // 다음 세그먼트 닫기(addSegment)가 실패한다
  feed(rec, cam, t0 + 2 * kSec, 6);
  rec.stop();
  const auto files = env.index->files();
  ASSERT_GE(files.size(), 1u);
  auto r = store::BlockReader::open(fromUtf8(files[0].path), resolverOf(env));
  EXPECT_TRUE(r->readFileEnd()) << "FILE_END 없이 버렸다";
  EXPECT_EQ(files[0].state, "closed");
}

// 시작 맞추기에서 파일이 없는 행은 지우지 않는다 — 잠긴 행 · 잠기지 않은 행 모두 행(과 locked)은 남고 타임라인에서만 빠진다.
// 잠긴 행은 경보(recording.locked_missing). 행은 보존이 기간 뒤 지운다(리뷰 3a64 MAJOR — 전에는 둘 다 지우고 텍스트 로그 수만).
TEST(Recorder, StartKeepsRowsWhoseFileIsMissingAndAlertsForLockedOnes) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  const int64_t t0 = pastStartUs(600 * kSec, 30 * kSec);
  {
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
    rec.start();
    rec.onStreamInfo(cam, 0, h264Params());
    feed(rec, cam, t0, 5);
    rec.onChannelDown(cam, 0);
    feed(rec, cam, t0 + 10 * kSec, 5);
    rec.stop();
  }
  const auto files = env.index->files();
  ASSERT_EQ(files.size(), 2u);
  env.sql("UPDATE rec_files SET locked=1 WHERE id=" + std::to_string(files[0].id));
  for (const auto& f : files) ASSERT_TRUE(fs::remove(fromUtf8(f.path)));

  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
  rec.start();
  rec.stop();

  for (const auto& f : files) {
    const auto row = env.index->fileById(f.id);
    ASSERT_TRUE(row) << f.id;                                // 행은 남는다
    EXPECT_TRUE(env.index->segmentsOfFile(f.id).empty());  // 없는 녹화는 타임라인에서 빠진다
  }
  EXPECT_EQ(env.index->fileById(files[0].id)->locked, 1);
  EXPECT_TRUE(env.index->spans(cam, 0, 0, INT64_MAX).empty());
  store::EventIndex::Query eq;
  eq.types = {"recording.locked_missing"};
  EXPECT_EQ(env.index->events().search(eq).first.size(), 1u);
  EXPECT_EQ(rec.startupRecovery().missing.size(), 2u);
}

namespace {

std::vector<nvr::dto::Event> eventsOf(Env& env, const std::string& type) {
  store::EventIndex::Query q;
  q.types = {type};
  return env.index->events().search(q).first;
}

}  // namespace

// S5 R4 — IDR 이 오지 않은 채 320 MiB 를 넘으면 그 프레임에서 세그먼트 · 파일을 닫고 다음 IDR 까지 버린다(camera.long_gop
// {reason:size_hard}). 다음 IDR 에서 새 파일을 연다(PRD R2.1 블록 파일).
TEST(Recorder, HardSizeWithoutIdrClosesFileAndWaitsForNextIdr) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub", [](auto& c) { c.recording.segment_seconds = 60; });
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
  rec.start();
  rec.onStreamInfo(cam, 0, h264Params());
  const int64_t t0 = pastStartUs(600 * kSec, 120 * kSec);
  rec.onFrame(cam, 0, h264Frame(t0, true));
  for (int i = 1; i <= 44; ++i) {  // 8 MiB × 44 = 352 MiB, IDR 없음
    auto f = h264Frame(t0 + i * kSec, false);
    f->data.resize(8u << 20, 0x5a);
    rec.onFrame(cam, 0, f);
    ASSERT_TRUE(waitUntil([&] { return rec.queuedBytes() < (32u << 20); }, std::chrono::seconds(60)));
  }
  rec.onFrame(cam, 0, h264Frame(t0 + 50 * kSec, true));
  rec.onFrame(cam, 0, h264Frame(t0 + 51 * kSec, false));
  rec.stop();

  const auto files = env.index->files();
  ASSERT_EQ(files.size(), 2u);
  EXPECT_EQ(files[0].state, "closed");
  EXPECT_LE(files[0].size, static_cast<int64_t>(330u << 20));
  EXPECT_LE(files[0].end_us, t0 + 41 * kSec);  // 넘은 프레임에서 닫았다
  EXPECT_EQ(files[1].start_us, t0 + 50 * kSec);  // 다음 IDR — 사이 프레임은 버렸다
  const auto warn = eventsOf(env, "camera.long_gop");
  ASSERT_EQ(warn.size(), 1u);
  EXPECT_EQ(warn[0].camera_id, cam);
  EXPECT_EQ(warn[0].data["reason"], "size_hard");
  for (const auto& f : files) verifyFile(env, f);
}

// S5 R4 — GOP 가 30초를 넘으면 camera.long_gop 진단 경고를 한 번 낸다(짧아질 때까지 다시 내지 않음 · PRD R2.1 · R4).
TEST(Recorder, LongGopIsReportedOnce) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
  rec.start();
  rec.onStreamInfo(cam, 0, h264Params());
  const int64_t t0 = pastStartUs(600 * kSec, 200 * kSec);
  feed(rec, cam, t0, 20, 1, 10);              // GOP 10초 — 경고 없음
  feed(rec, cam, t0 + 20 * kSec, 100, 1, 31);  // GOP 31초 — 셋
  rec.stop();
  const auto warn = eventsOf(env, "camera.long_gop");
  ASSERT_EQ(warn.size(), 1u);
  EXPECT_EQ(warn[0].data["reason"], "gop");
  EXPECT_EQ(warn[0].data["gop_us"], 31 * kSec);
}

// 리뷰 7d6c MAJOR 1 — 끊김(채널 끊김 · discontinuity) 뒤 첫 IDR 은 GOP 를 재지 않는다: 30초 넘게 끊겼다 다시 붙어도
// camera.long_gop 이 없다(끊긴 시간은 GOP 가 아니다).
TEST(Recorder, ReconnectAfterLongOutageIsNotLongGop) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
  rec.start();
  rec.onStreamInfo(cam, 0, h264Params());
  const int64_t t0 = pastStartUs(600 * kSec, 200 * kSec);
  feed(rec, cam, t0, 5);
  rec.onChannelDown(cam, 0);
  feed(rec, cam, t0 + 60 * kSec, 5);  // 55초 끊김 뒤 다시 붙음
  auto f = h264Frame(t0 + 120 * kSec, true);
  f->discontinuity = true;  // 표시 있는 시각 뜀(55초)
  rec.onFrame(cam, 0, f);
  feed(rec, cam, t0 + 120 * kSec + kSec, 5);
  rec.stop();
  const auto warn = eventsOf(env, "camera.long_gop");
  EXPECT_TRUE(warn.empty()) << (warn.empty() ? "" : warn[0].data.dump());
  EXPECT_EQ(env.index->files().size(), 2u);  // 끊김 뒤 새 파일 · discontinuity 는 같은 파일에서 세그먼트만 끊음
}

// S5 R4 — 표시(discontinuity) 없이 시각이 뒤로 가면 파일을 닫고 다음 IDR 부터 새 파일 — 한 파일 안의 시각은 줄지 않는다.
TEST(Recorder, TimeGoingBackwardsStartsNewFileAtNextIdr) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
  rec.start();
  rec.onStreamInfo(cam, 0, h264Params());
  const int64_t t0 = pastStartUs(600 * kSec, 200 * kSec);
  feed(rec, cam, t0 + 100 * kSec, 10);
  rec.onFrame(cam, 0, h264Frame(t0 + 50 * kSec + 500'000, false));  // 뒤로 — IDR 아님(버림)
  feed(rec, cam, t0 + 51 * kSec, 10);
  rec.stop();
  const auto files = env.index->files();
  ASSERT_EQ(files.size(), 2u);
  EXPECT_EQ(files[0].start_us, t0 + 100 * kSec);
  EXPECT_LE(files[0].end_us, t0 + 111 * kSec);
  EXPECT_EQ(files[1].start_us, t0 + 51 * kSec);
  for (const auto& f : files) {
    int64_t prev = 0;
    for (const auto& sg : env.index->segmentsOfFile(f.id)) {
      EXPECT_GE(sg.start_us, prev);
      prev = sg.end_us;
    }
    verifyFile(env, f);
  }
}

// S5 R6 — 녹화 상태는 디스크에 확인된 마지막 프레임 시각(durable_us)으로 본다: 녹화해야 하는 카메라에서 now − durable_us > 10초면
// gap(까닭 camera · disk · crypto · unknown) · events.db recording.gap(심각) · 알림, 돌아오면 recording · recording.resumed.
// 녹화를 끈 카메라는 not_recording(이벤트 없음).
TEST(Recorder, RecordingStateFollowsDurableTime) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  std::atomic<int64_t> now{0};
  std::mutex mu;
  std::vector<nlohmann::json> told;
  RecorderOptions o{{env.vol}, env.node};
  o.now_us = [&] { return now.load(); };
  o.on_recording_state = [&](const nlohmann::json& j) {
    std::lock_guard lk(mu);
    told.push_back(j);
  };
  Recorder rec(*env.nvrdb, *env.index, *env.keys, o);
  rec.start();
  rec.onStreamInfo(cam, 0, h264Params());
  const int64_t t0 = pastStartUs(600 * kSec, 200 * kSec);
  feed(rec, cam, t0, 20.5);  // 세그먼트 4초 — 닫힐 때마다 fdatasync
  ASSERT_TRUE(waitUntil([&] { return rec.recordingStatus(cam)["durable_us"].get<int64_t>() >= t0 + 15 * kSec; },
                        std::chrono::seconds(10)));
  const int64_t durable = rec.recordingStatus(cam)["durable_us"];
  now = durable + 5 * kSec;
  rec.checkRecording();
  EXPECT_EQ(rec.recordingStatus(cam)["state"], "recording");
  EXPECT_TRUE(eventsOf(env, "recording.gap").empty());

  rec.onChannelDown(cam, 0);  // 카메라 끊김
  now = durable + 30 * kSec;
  rec.checkRecording();
  auto st = rec.recordingStatus(cam);
  EXPECT_EQ(st["state"], "gap");
  EXPECT_EQ(st["reason"], "camera");
  const auto gap = eventsOf(env, "recording.gap");
  ASSERT_EQ(gap.size(), 1u);
  EXPECT_EQ(gap[0].severity, 3);
  EXPECT_EQ(gap[0].data["reason"], "camera");
  rec.checkRecording();
  EXPECT_EQ(eventsOf(env, "recording.gap").size(), 1u);  // 바뀔 때만

  feed(rec, cam, t0 + 60 * kSec, 10.5);  // 돌아옴
  ASSERT_TRUE(waitUntil([&] { return rec.recordingStatus(cam)["durable_us"].get<int64_t>() >= t0 + 64 * kSec; },
                        std::chrono::seconds(10)));
  now = t0 + 66 * kSec;
  rec.checkRecording();
  EXPECT_EQ(rec.recordingStatus(cam)["state"], "recording");
  EXPECT_EQ(eventsOf(env, "recording.resumed").size(), 1u);
  {
    std::lock_guard lk(mu);
    ASSERT_EQ(told.size(), 2u);
    EXPECT_EQ(told[0]["camera"], cam);
    EXPECT_EQ(told[0]["state"], "gap");
    EXPECT_EQ(told[1]["state"], "recording");
  }

  env.setRecording(cam, [](auto& r) { r.mode = "off"; });
  now = t0 + 600 * kSec;
  rec.checkRecording();
  EXPECT_EQ(rec.recordingStatus(cam)["state"], "not_recording");
  EXPECT_EQ(eventsOf(env, "recording.gap").size(), 1u);
  rec.stop();
}

namespace {

store::VolumeRow volumeAt(Env& env, const fs::path& p) {
  for (const auto& v : env.index->volumes())
    if (fs::equivalent(fromUtf8(v.path), p)) return v;
  ADD_FAILURE() << "볼륨 행이 없다";
  return {};
}

std::vector<store::FileRow> filesOf(Env& env, const std::string& cam) {
  std::vector<store::FileRow> out;
  for (const auto& f : env.index->files())
    if (f.camera_id == cam) out.push_back(f);
  return out;
}

}  // namespace

// S5 R7 — 볼륨에 쓰다 디스크 오류(store::IoError)가 나면 그 볼륨을 failed 로 두고 storage.volume_failed(심각)를 한 번 낸다.
// 그 볼륨의 카메라는 다음 IDR 부터 다른 active record 볼륨 — 없으면 spare 볼륨 — 에 새 파일을 연다(PRD R2.6 장애).
// spare 는 처음 카메라를 나눠 붙일 때는 쓰지 않는다.
TEST(Recorder, WriteErrorFailsTheVolumeAndMovesItsCamerasToTheSpareAtNextIdr) {
  Env env;
  const fs::path spare = env.tmp.path() / "spare0";
  const auto a = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  const auto b = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  std::atomic<bool> broken{false};
  RecorderOptions o{{env.vol}, env.node};
  o.spare_volumes = {spare};
  o.before_write = [&](const fs::path& vol) {
    if (broken && vol == env.vol) throw store::IoError("nvrstore: 블록 파일 쓰기 실패(시험)");
  };
  Recorder rec(*env.nvrdb, *env.index, *env.keys, o);
  rec.start();
  const int64_t t0 = pastStartUs(600 * kSec, 20 * kSec);
  for (const auto& c : {a, b}) rec.onStreamInfo(c, 0, h264Params());
  for (const auto& c : {a, b}) feed(rec, c, t0, 3);
  ASSERT_TRUE(waitUntil([&] { return rec.queuedBytes() == 0 && env.index->files().size() == 2; },
                        std::chrono::seconds(10)));
  const auto vol0 = volumeAt(env, env.vol), vol1 = volumeAt(env, spare);
  EXPECT_EQ(vol1.role, "spare");
  for (const auto& f : env.index->files()) EXPECT_EQ(f.volume_id, vol0.id) << "spare 에 처음부터 붙였다";

  broken = true;
  for (const auto& c : {a, b}) feed(rec, c, t0 + 3 * kSec, 4);
  rec.stop();

  EXPECT_EQ(volumeAt(env, env.vol).state, "failed");
  const auto failed = eventsOf(env, "storage.volume_failed");
  ASSERT_EQ(failed.size(), 1u);
  EXPECT_EQ(failed[0].severity, 3);
  EXPECT_EQ(failed[0].data["volume_id"], vol0.id);
  for (const auto& c : {a, b}) {
    SCOPED_TRACE(c);
    const auto mine = filesOf(env, c);
    ASSERT_EQ(mine.size(), 2u);
    EXPECT_EQ(mine[0].volume_id, vol0.id);
    EXPECT_EQ(mine[1].volume_id, vol1.id);
    EXPECT_EQ(mine[1].start_us, t0 + 4 * kSec);  // 오류 난 IDR(t0+3s) 다음 IDR
    verifyFile(env, mine[1]);
    int64_t frames = 0;
    for (const auto& s : segs(env, c))
      if (s.file_id == mine[1].id) frames += s.frames;
    EXPECT_EQ(frames, 3 * 30);  // 넘긴 IDR 부터 빠짐없이(넘기는 동안 순서 바뀜 · 유실 없음)
  }
}

// 디스크 오류로 버린 파일(FILE_END 없이 state open)은 그 볼륨을 받아들이면(acceptVolume) 복구한다 — 카메라는 이미 다른 볼륨으로
// 옮겨 가 그 볼륨 큐에 새 일이 오지 않아도. 복구하지 않으면 open 으로 남아 보존이 지우지 않고 마지막 세그먼트가 타임라인에 없다.
TEST(Recorder, AcceptingAFailedVolumeRecoversFilesAbandonedOnIt) {
  Env env;
  const fs::path spare = env.tmp.path() / "spare0";
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  std::atomic<bool> broken{false};
  RecorderOptions o{{env.vol}, env.node};
  o.spare_volumes = {spare};
  o.before_write = [&](const fs::path& vol) {
    if (broken && vol == env.vol) throw store::IoError("nvrstore: 블록 파일 쓰기 실패(시험)");
  };
  o.before_close = o.before_write;  // 디스크 장애 — 닫기(FILE_END)도 실패해 파일을 버린다
  Recorder rec(*env.nvrdb, *env.index, *env.keys, o);
  rec.start();
  const int64_t t0 = pastStartUs(600 * kSec, 20 * kSec);
  rec.onStreamInfo(cam, 0, h264Params());
  feed(rec, cam, t0, 3);
  ASSERT_TRUE(waitUntil([&] { return rec.queuedBytes() == 0 && env.index->files().size() == 1; }, std::chrono::seconds(10)));
  broken = true;
  feed(rec, cam, t0 + 3 * kSec, 4);  // 오류 → 버림 → 다음 IDR 부터 spare
  ASSERT_TRUE(waitUntil([&] { return rec.queuedBytes() == 0 && filesOf(env, cam).size() == 2; }, std::chrono::seconds(10)));
  const auto vol0 = volumeAt(env, env.vol);
  ASSERT_EQ(vol0.state, "failed");
  const auto abandoned = filesOf(env, cam)[0];
  ASSERT_EQ(abandoned.volume_id, vol0.id);
  ASSERT_EQ(abandoned.state, "open");

  broken = false;  // 디스크를 고쳤다
  rec.acceptVolume(vol0.id);
  EXPECT_TRUE(waitUntil([&] { return env.index->fileById(abandoned.id)->state != "open"; }, std::chrono::seconds(5)))
      << "받아들인 뒤에도 버린 파일이 open 으로 남았다";
  rec.stop();
  const auto f = env.index->fileById(abandoned.id);
  EXPECT_EQ(f->state, "recovered");
  verifyFile(env, *f);
}

// S5 R7 — 실행 중 볼륨 표식이 사라지면(offline · marker_removed) 그 볼륨의 카메라는 다음 IDR 부터 다른 active record 볼륨에 쓴다.
TEST(Recorder, MarkerRemovedMovesCamerasToAnotherRecordVolume) {
  Env env;
  const fs::path vol1 = env.tmp.path() / "vol1";
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol, vol1}, env.node});
  rec.start();
  rec.onStreamInfo(cam, 0, h264Params());
  const int64_t t0 = pastStartUs(600 * kSec, 20 * kSec);
  feed(rec, cam, t0, 2);
  ASSERT_TRUE(waitUntil([&] { return rec.queuedBytes() == 0 && env.index->files().size() == 1; },
                        std::chrono::seconds(10)));
  ASSERT_EQ(env.index->files()[0].volume_id, volumeAt(env, env.vol).id);  // 처음 본 카메라는 첫 볼륨
  fs::remove(env.vol / nvr::server::record::kVolumeMarker);
  std::this_thread::sleep_for(std::chrono::milliseconds(1100));  // 표식은 볼륨마다 1초에 한 번까지 본다
  feed(rec, cam, t0 + 2 * kSec, 4);
  rec.stop();
  EXPECT_EQ(volumeAt(env, env.vol).state, "offline");
  const auto files = filesOf(env, cam);
  ASSERT_EQ(files.size(), 2u);
  EXPECT_EQ(files[1].volume_id, volumeAt(env, vol1).id);
  EXPECT_EQ(files[1].start_us, t0 + 4 * kSec);  // 이미 연 세그먼트는 끝(4초)까지 쓰고 다음 IDR 에서 옮긴다
  verifyFile(env, files[1]);
}

// S5 R7b — drain(PRD R12.5): 그 볼륨에 새 파일을 만들지 않고, 열린 파일은 다음 세그먼트 경계(IDR)에서 닫고 다른 record 볼륨에
// 새 파일을 연다. 열린 파일이 다 닫히면 drained. 받을 볼륨이 없으면 NoTargetVolume. undrain 은 active(옮긴 카메라는 그대로).
TEST(Recorder, DrainMovesCamerasAtTheNextSegmentAndEndsDrained) {
  Env env;
  const fs::path vol1 = env.tmp.path() / "vol1";
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol, vol1}, env.node});
  rec.start();
  rec.onStreamInfo(cam, 0, h264Params());
  const int64_t t0 = pastStartUs(600 * kSec, 20 * kSec);
  feed(rec, cam, t0, 2);
  ASSERT_TRUE(waitUntil([&] { return rec.queuedBytes() == 0 && env.index->files().size() == 1; },
                        std::chrono::seconds(10)));
  const int64_t v0 = volumeAt(env, env.vol).id, v1 = volumeAt(env, vol1).id;
  EXPECT_THROW(rec.drainVolume(999), std::out_of_range);
  const auto r = rec.drainVolume(v0);
  EXPECT_EQ(r.state, "draining");
  EXPECT_EQ(r.open_files, 1);
  EXPECT_EQ(volumeAt(env, env.vol).state, "draining");
  EXPECT_THROW(rec.drainVolume(v0), std::logic_error);                             // 이미 비우는 중
  EXPECT_THROW(rec.drainVolume(v1), nvr::server::record::NoTargetVolume);         // 남은 볼륨이 v0(비우는 중)뿐
  feed(rec, cam, t0 + 2 * kSec, 4);
  ASSERT_TRUE(waitUntil([&] { return volumeAt(env, env.vol).state == "drained"; }, std::chrono::seconds(10)));
  rec.undrainVolume(v0);
  EXPECT_EQ(volumeAt(env, env.vol).state, "active");
  EXPECT_THROW(rec.undrainVolume(v0), std::logic_error);  // 비우는 중이 아니다
  rec.stop();
  const auto files = filesOf(env, cam);
  ASSERT_EQ(files.size(), 2u);
  EXPECT_EQ(files[0].volume_id, v0);
  EXPECT_EQ(files[0].state, "closed");
  EXPECT_EQ(files[1].volume_id, v1);
  EXPECT_EQ(files[1].start_us, t0 + 4 * kSec);  // 열린 세그먼트(4초)를 끝까지 쓰고 다음 IDR 에서
  verifyFile(env, files[1]);
}

// 리뷰 1160 MINOR 1 — drain 이 열린 파일을 센 뒤 draining 을 세우기 전에 마지막 파일이 닫히면(쓰기 스레드는 draining 이 아니라
// checkDrained 를 부르지 않는다) 볼륨이 draining 에 갇힌다. 세기 직후의 시험 훅(after_drain_count)에서 막아 둔 쓰기 스레드를
// 풀어 그 파일을 닫게 한다 — 그래도 drained 로 끝나야 한다.
TEST(Recorder, DrainEndsDrainedWhenTheLastFileClosesWhileCounting) {
  Env env;
  const fs::path vol1 = env.tmp.path() / "vol1";
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  std::atomic<bool> hold{false};
  std::mutex gm;
  std::condition_variable gcv;
  bool go = false;
  std::function<void()> after_count;
  RecorderOptions o{{env.vol, vol1}, env.node};
  o.before_write = [&](const fs::path&) {
    if (!hold) return;
    std::unique_lock l(gm);
    gcv.wait_for(l, std::chrono::seconds(10), [&] { return go; });
  };
  o.after_drain_count = [&] {
    if (after_count) after_count();
  };
  Recorder rec(*env.nvrdb, *env.index, *env.keys, o);
  rec.start();
  rec.onStreamInfo(cam, 0, h264Params());
  const int64_t t0 = pastStartUs(600 * kSec, 20 * kSec);
  feed(rec, cam, t0, 2);
  ASSERT_TRUE(waitUntil([&] { return rec.queuedBytes() == 0 && env.index->files().size() == 1; },
                        std::chrono::seconds(10)));
  hold = true;
  rec.onFrame(cam, 0, h264Frame(t0 + 2 * kSec, false));  // 쓰기 스레드가 before_write 에서 멈춘다
  ASSERT_TRUE(waitUntil([&] { return rec.queuedBytes() == 0; }, std::chrono::seconds(10)));
  rec.onChannelDown(cam, 0);  // 풀리면 이어서 파일을 닫는다
  after_count = [&] {
    {
      std::lock_guard l(gm);
      go = true;
    }
    gcv.notify_all();
    waitUntil([&] { return env.index->files()[0].state != "open"; }, std::chrono::seconds(5));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));  // 닫은 쓰기 스레드가 draining 을 보고 지나갈 시간
  };
  const auto r = rec.drainVolume(volumeAt(env, env.vol).id);
  EXPECT_EQ(r.open_files, 1);
  EXPECT_NE(env.index->files()[0].state, "open");
  EXPECT_TRUE(waitUntil([&] { return volumeAt(env, env.vol).state == "drained"; }, std::chrono::seconds(5)))
      << "마지막 파일이 세는 동안 닫혀 draining 에 갇혔다: " << volumeAt(env, env.vol).state;
  rec.stop();
}
