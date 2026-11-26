#pragma once
// 녹화 · 수집 시험 공용: 임시 nvr.db · recindex.db · KeyStore(반복 1000) · 카메라 행 · 합성 H.264 프레임 · 파일 검사.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <sqlite3.h>

#include "db/database.h"
#include "db/repos.h"
#include "nvrcore/encoding.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "nvrstore/block.h"
#include "nvrstore/keys.h"
#include "nvrstore/recindex.h"
#include "support/test_support.h"

namespace rectest {

namespace fs = std::filesystem;
namespace store = nvr::store;
namespace db = nvr::server::db;

struct Env {
  nvr::test::TempDir tmp;
  std::unique_ptr<db::Database> nvrdb;
  std::unique_ptr<store::RecIndex> index;
  std::unique_ptr<store::KeyStore> ks;
  std::unique_ptr<store::KeyRing> keys;
  fs::path vol;
  nvr::Uuid node = nvr::Uuid::generate();  // 이 「노드」 의 녹화기는 모두 같은 노드 uuid 로 만든다(볼륨 표식 대조)

  Env() {
    EXPECT_EQ(kc_init(), KC_OK);
    nvrdb = db::Database::open(tmp.path() / "nvr.db");
    index = store::RecIndex::open(tmp.path() / "recindex.db");
    fs::create_directories(tmp.path() / "keys");
    ks = store::KeyStore::openOrCreate(tmp.path() / "keys" / "kek.bin", "시험 패스프레이즈", 1000);
    keys = std::make_unique<store::KeyRing>(*ks);  // 서버와 같은 생성자(keys.db 만 — recindex keys 거울 표 없음)
    vol = tmp.path() / "vol0";
  }

  std::string addCamera(const std::string& main_url, const std::string& sub_url,
                        const std::function<void(nvr::dto::Camera&)>& edit = {}) {
    nvr::dto::Camera c;
    c.id = nvr::Uuid::generate().str();
    c.name = "시험 카메라";
    c.host = "127.0.0.1";
    nvr::dto::MediaProfile m, s;
    m.token = "main";
    m.rtsp_uri = main_url;
    s.token = "sub";
    s.rtsp_uri = sub_url;
    c.media_profiles = {m, s};
    c.record_profile = "main";
    c.live_profile = "sub";
    c.recording.segment_seconds = 4;
    if (edit) edit(c);
    db::CameraRepo(*nvrdb).put(c, std::nullopt);
    return c.id;
  }

  void setRecording(const std::string& id, const std::function<void(nvr::dto::RecordingSettings&)>& edit) {
    db::CameraRepo repo(*nvrdb);
    auto c = repo.get(id);
    ASSERT_TRUE(c);
    edit(c->recording);
    repo.put(*c, std::nullopt);
  }

  // recindex.db 에 직접 SQL(시험의 상태 조작용) — RecIndex 와 따로 연결을 연다(WAL 이라 바로 보인다).
  void sql(const std::string& q) {
    sqlite3* db = nullptr;
    const auto p = (tmp.path() / "recindex.db").u8string();
    ASSERT_EQ(sqlite3_open(std::string(p.begin(), p.end()).c_str(), &db), SQLITE_OK);
    sqlite3_busy_timeout(db, 5000);
    char* err = nullptr;
    const int rc = sqlite3_exec(db, q.c_str(), nullptr, nullptr, &err);
    const std::string msg = err ? err : "";
    sqlite3_free(err);
    sqlite3_close(db);
    ASSERT_EQ(rc, SQLITE_OK) << msg;
  }
};

inline fs::path fromUtf8(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

// nvrcore nal 시험의 실제 libopenh264 1280x720 파라미터셋
inline std::vector<uint8_t> h264ParamSets() {
  std::vector<uint8_t> out;
  for (const char* h : {"6742c01f8c6805005bb0101e1108d4", "68ce3c80"}) {
    out.insert(out.end(), {0, 0, 0, 1});
    auto b = *nvr::hexDecode(h);
    out.insert(out.end(), b.begin(), b.end());
  }
  return out;
}

inline nvr::StreamParams h264Params() {
  nvr::StreamParams p;
  p.codec = nvr::Codec::H264;
  p.width = 1280;
  p.height = 720;
  p.fps = 30;
  p.extradata = h264ParamSets();
  return p;
}

// key 면 SPS · PPS · IDR(5), 아니면 non-IDR(1) NAL 하나. 본문은 시각에서 만든 바이트(읽기 검사용).
inline std::shared_ptr<nvr::Frame> h264Frame(int64_t ts_us, bool key) {
  auto f = std::make_shared<nvr::Frame>();
  f->ts_us = ts_us;
  f->key = key;
  f->codec = nvr::Codec::H264;
  if (key) f->data = h264ParamSets();
  f->data.insert(f->data.end(), {0, 0, 0, 1, static_cast<uint8_t>(key ? 0x65 : 0x41)});
  for (int i = 0; i < 200; ++i) f->data.push_back(static_cast<uint8_t>((ts_us >> (i % 8)) + i));
  return f;
}

// 지금보다 back_us 이전에서 시작해 span_us 동안 녹화할 시작 시각. 그 구간이 UTC 자정을 넘으면(예: 00:04 에 5분 전부터)
// 녹화기가 날짜 경계에서 파일을 새로 열어 파일 · 세그먼트 개수가 달라지므로, 자정 1분 전에 끝나도록 앞당긴다.
// 날짜 경계 자체는 FileClosesAtUtcDayAndHourBoundariesAndUsesCipherSuite · RecordingAcrossMidnightSplitsFilesAndPlaysContinuously 가 본다.
inline int64_t pastStartUs(int64_t back_us, int64_t span_us) {
  const int64_t t = nvr::nowUs() - back_us;
  const int64_t midnight = nvr::dayStartUs(nvr::dayOf(t + span_us));
  return t < midnight ? midnight - span_us - 60'000'000 : t;
}

template <class P>
bool waitUntil(P pred, std::chrono::milliseconds timeout) {
  const auto end = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < end) {
    if (pred()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  return pred();
}

// keys.db 의 DEK 로 파일을 여는 resolver(0x80 · kdf 1 파일 모두 — 옛 리더를 쓰지 않는다)
inline store::KeyResolver resolverOf(Env& env) {
  return [&env](uint64_t id) -> std::shared_ptr<const store::DataKey> {
    auto k = env.keys->byId(static_cast<int64_t>(id));
    if (!k) return nullptr;
    auto d = std::make_shared<store::DataKey>();
    d->key_id = id;
    d->suite = static_cast<kc_suite>(k->suite);
    d->day = static_cast<uint32_t>(std::stoul(k->day));
    d->dek = std::move(k->dek);
    return d;
  };
}

// 파일의 세그먼트(인덱스)를 BlockReader 로 확인한다: SEG_BEGIN 다음 첫 FRAME 이 key, keyframes 오프셋이 key FRAME,
// 처음부터 끝까지 모든 레코드가 인증된다.
inline void verifyFile(Env& env, const store::FileRow& f) {
  SCOPED_TRACE("file " + std::to_string(f.id));
  std::unique_ptr<store::BlockReader> reader;
  ASSERT_NO_THROW(reader = store::BlockReader::open(fromUtf8(f.path), resolverOf(env)));
  auto& r = *reader;
  EXPECT_EQ(r.header().file_id, static_cast<uint64_t>(f.id));
  for (const auto& s : env.index->segments(f.camera_id, f.stream, f.start_us, INT64_MAX)) {
    if (s.file_id != f.id) continue;
    store::Record rec;
    ASSERT_EQ(r.readRecordAt(static_cast<uint64_t>(s.offset), rec), store::ReadStatus::Ok);
    EXPECT_EQ(rec.type, store::RecordType::SegBegin);
    ASSERT_EQ(r.nextRecord(rec), store::ReadStatus::Ok);
    EXPECT_EQ(rec.type, store::RecordType::Frame);
    EXPECT_TRUE(rec.flags & store::kFlagKey) << "seg " << s.seg_no;
    EXPECT_FALSE(s.keyframes.empty());
    for (const auto& [ts, off] : s.keyframes) {
      ASSERT_EQ(r.readRecordAt(off, rec), store::ReadStatus::Ok);
      EXPECT_EQ(rec.type, store::RecordType::Frame);
      EXPECT_TRUE(rec.flags & store::kFlagKey);
      EXPECT_EQ(rec.ts_us, ts);
    }
  }
  r.seek(store::kFileHeaderSize);
  store::Record rec;
  size_t n = 0;
  store::ReadStatus st;
  while ((st = r.nextRecord(rec)) == store::ReadStatus::Ok) ++n;
  EXPECT_EQ(st, store::ReadStatus::End);
  EXPECT_GT(n, 0u);
}

}  // namespace rectest
