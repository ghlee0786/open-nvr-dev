// 완료 기준 4 — 시험 카메라(H.264 · H.265) → nvr-server 프로세스 → 녹화 · 라이브 동시 연결 · 단계 로그 · diagnostics ·
// IDR 정렬 세그먼트 · span · REST(타임라인 · 달력 · 이벤트) · Media(라이브 · 재생 1x · 8x · seek · −8).
#include <gtest/gtest.h>

#include <sqlite3.h>

#include <cstdlib>
#include <cstring>
#include <fstream>

#include "nvrcore/time.h"
#include "server_env.h"

using namespace itest;

namespace {

struct Segment {
  int64_t start_us = 0, end_us = 0;
  std::vector<int64_t> key_ts;  // keyframes BLOB 의 ts
};

// recindex.db 를 읽기 전용으로 연다(서버가 WAL 로 쓰는 중이어도 읽을 수 있다).
class RecIndexReader {
 public:
  explicit RecIndexReader(const fs::path& path) {
    if (sqlite3_open_v2(nvr::test::utf8Path(path).c_str(), &db_, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK)
      ADD_FAILURE() << "recindex.db 를 열 수 없다: " << sqlite3_errmsg(db_);
    sqlite3_busy_timeout(db_, 5000);
  }
  ~RecIndexReader() { sqlite3_close(db_); }

  std::vector<Segment> segments(const std::string& cam) {
    std::vector<Segment> out;
    query("SELECT start_us, end_us, keyframes FROM segments WHERE camera_id=? AND stream=0 ORDER BY start_us", cam,
          [&](sqlite3_stmt* st) {
            Segment s{sqlite3_column_int64(st, 0), sqlite3_column_int64(st, 1), {}};
            const auto* b = static_cast<const uint8_t*>(sqlite3_column_blob(st, 2));
            const int n = sqlite3_column_bytes(st, 2);
            for (int i = 0; i + 16 <= n; i += 16) {
              int64_t ts;
              std::memcpy(&ts, b + i, 8);  // 리틀 엔디언(R2.3) — 시험 기계도 리틀 엔디언이다
              s.key_ts.push_back(ts);
            }
            out.push_back(std::move(s));
          });
    return out;
  }
  std::vector<std::pair<int64_t, int64_t>> spans(const std::string& cam) {
    std::vector<std::pair<int64_t, int64_t>> out;
    query("SELECT start_us, end_us FROM spans WHERE camera_id=? AND stream=0 ORDER BY start_us", cam,
          [&](sqlite3_stmt* st) { out.emplace_back(sqlite3_column_int64(st, 0), sqlite3_column_int64(st, 1)); });
    return out;
  }

 private:
  void query(const char* sql, const std::string& arg, const std::function<void(sqlite3_stmt*)>& row) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) {
      ADD_FAILURE() << sqlite3_errmsg(db_);
      return;
    }
    sqlite3_bind_text(st, 1, arg.c_str(), static_cast<int>(arg.size()), SQLITE_TRANSIENT);
    while (sqlite3_step(st) == SQLITE_ROW) row(st);
    sqlite3_finalize(st);
  }

  sqlite3* db_ = nullptr;
};

bool hasStage(const json& channel, const std::string& stage) {
  for (const auto& a : channel["attempts"])
    for (const auto& s : a["stages"])
      if (s["stage"] == stage && s["ok"] == true) return true;
  return false;
}

// stream_id 의 FRAME 을 n 개(또는 GAP · EOS 까지) 모은다.
std::vector<FrameInfo> collectFrames(MediaClient& mc, uint32_t sid, size_t n) {
  std::vector<FrameInfo> out;
  while (out.size() < n) {
    auto m = mc.next([sid](const proto::Message& m) {
      return isType(m, proto::MsgType::Frame, sid) || isType(m, proto::MsgType::Gap, sid) ||
             isType(m, proto::MsgType::Eos, sid);
    });
    if (!m || m->header.type != proto::MsgType::Frame) break;
    if (auto f = frameOf(*m)) out.push_back(*f);
  }
  return out;
}

}  // namespace

class EndToEnd : public ::testing::TestWithParam<nvr::Codec> {};

TEST_P(EndToEnd, RecordsLiveAndPlaysBackThroughServerProcess) {
  const nvr::Codec codec = GetParam();
  nvr::test::TestCameraOptions co;
  co.codec = codec;
  nvr::test::TestCamera camera(co);
  nvr::test::TempDir tmp;
  ServerProcess srv(tmp.path() / "srv");
  ASSERT_NO_THROW(srv.start());
  const uint16_t port = srv.apiPort();
  const std::string token = srv.login(kAdminUser, kAdminPw);
  ASSERT_FALSE(token.empty()) << srv.output();

  json body = {{"name", "시험 카메라"},
               {"host", "127.0.0.1"},
               {"media_profiles",
                {{{"token", "main"}, {"rtsp_uri", camera.mainUrl()}}, {{"token", "sub"}, {"rtsp_uri", camera.subUrl()}}}},
               {"record_profile", "main"},
               {"live_profile", "sub"},
               {"recording", {{"segment_seconds", 4}}}};
  auto created = http(port, "POST", "/api/v1/cameras", token, body);
  ASSERT_EQ(created.status, 201) << created.body.dump();
  const std::string id = created.body["id"];
  auto diag = [&] { return http(port, "GET", "/api/v1/cameras/" + id + "/diagnostics", token).body; };

  // ---- 녹화 채널: diagnostics STREAMING · 로그 파일의 JSON 단계 줄
  ASSERT_TRUE(waitUntil([&] { return diag()["channels"]["record"]["state"] == "streaming"; }, 30s))
      << diag().dump(1) << "\n" << srv.output();
  const auto streaming_since = std::chrono::steady_clock::now();
  EXPECT_TRUE(hasStage(diag()["channels"]["record"], "STREAMING")) << diag().dump(1);

  // ---- 라이브 채널(sub): key 로 시작하는 FRAME → 녹화 · 라이브 동시 연결
  {
    MediaClient mc(srv.mediaPort());
    ASSERT_TRUE(mc.hello(token));
    mc.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", id}, {"stream", "sub"}});
    auto info = mc.next(
        [](const proto::Message& m) {
          return isType(m, proto::MsgType::StreamInfo, 1) || m.header.type == proto::MsgType::Error;
        },
        30s);
    ASSERT_TRUE(info);
    ASSERT_EQ(info->header.type, proto::MsgType::StreamInfo) << info->json().dump();
    EXPECT_EQ(info->json()["codec"], nvr::codecName(codec));
    EXPECT_EQ(info->json()["width"], 640);
    auto first = mc.next([](const proto::Message& m) { return isType(m, proto::MsgType::Frame, 1); }, 30s);
    ASSERT_TRUE(first);
    auto f = frameOf(*first);
    ASSERT_TRUE(f);
    EXPECT_TRUE(f->key());
    EXPECT_EQ(f->codec, codec);
    ASSERT_TRUE(waitUntil(
        [&] {
          auto d = diag();
          return d["channels"]["live"]["state"] == "streaming" && d["channels"]["record"]["state"] == "streaming";
        },
        10s))
        << diag().dump(1);
    EXPECT_TRUE(hasStage(diag()["channels"]["live"], "STREAMING")) << diag().dump(1);
    mc.send(proto::MsgType::Close, {{"stream_id", 1}});
  }
  // 로그는 주 루프가 0.2초마다 파일로 내보낸다.
  ASSERT_TRUE(waitUntil(
      [&] {
        bool record = false, live = false;
        for (const auto& l : srv.logLines()) {
          if (l.value("cam", "") != id || !l.contains("stage")) continue;
          for (const char* k : {"attempt", "t_ms", "ok", "detail", "ts"})
            if (!l.contains(k)) return false;
          record = record || (l["ch"] == "record" && l["stage"] == "STREAMING");
          live = live || (l["ch"] == "live" && l["stage"] == "STREAMING");
        }
        return record && live;
      },
      5s));

  // ---- 약 14초 녹화 → recindex.db: IDR 정렬 · 4초 이상 세그먼트 · span 하나
  RecIndexReader rx(srv.dataDir() / "recindex.db");
  std::vector<Segment> segs;
  ASSERT_TRUE(waitUntil(
      [&] {
        segs = rx.segments(id);
        return std::chrono::steady_clock::now() - streaming_since >= 14s && segs.size() >= 2;
      },
      45s))
      << "segments=" << segs.size() << " " << diag().dump(1);
  for (size_t i = 0; i < segs.size(); ++i) {
    ASSERT_FALSE(segs[i].key_ts.empty()) << i;
    EXPECT_EQ(segs[i].key_ts.front(), segs[i].start_us) << i;  // 세그먼트는 IDR 에서 시작한다
    EXPECT_GE(segs[i].end_us - segs[i].start_us, 4 * kSec) << i;
    if (i + 1 < segs.size()) EXPECT_EQ(segs[i + 1].start_us, segs[i].end_us) << i;
  }
  const int64_t rec_from = segs.front().start_us, rec_to = segs.back().end_us;
  auto spans = rx.spans(id);
  ASSERT_EQ(spans.size(), 1u);
  EXPECT_EQ(spans[0].first, rec_from);
  EXPECT_GE(spans[0].second, rec_to);

  // ---- REST: 타임라인 · 달력 · 이벤트 검색
  auto tl = http(port, "GET",
                 "/api/v1/recordings/timeline?cameras=" + id + "&from=" + std::to_string(rec_from - 60 * kSec) +
                     "&to=" + std::to_string(nvr::nowUs() + 60 * kSec),
                 token);
  ASSERT_EQ(tl.status, 200) << tl.body.dump();
  ASSERT_EQ(tl.body["cameras"].size(), 1u);
  const json& tspans = tl.body["cameras"][0]["spans"];
  ASSERT_EQ(tspans.size(), 1u) << tl.body.dump();
  EXPECT_EQ(tspans[0][0], rec_from);
  EXPECT_GE(tspans[0][1].get<int64_t>(), rec_to);

  const std::string day = nvr::dayOf(rec_from);  // yyyymmdd
  auto cal = http(port, "GET",
                  "/api/v1/recordings/calendar?camera=" + id + "&month=" + day.substr(0, 4) + "-" + day.substr(4, 2),
                  token);
  ASSERT_EQ(cal.status, 200) << cal.body.dump();
  const std::string key = day.substr(0, 4) + "-" + day.substr(4, 2) + "-" + day.substr(6, 2);
  EXPECT_EQ(cal.body["days"][key]["rec"], true) << cal.body.dump();

  auto ev = http(port, "GET", "/api/v1/events?cameras=" + id + "&types=camera.online", token);
  ASSERT_EQ(ev.status, 200) << ev.body.dump();
  ASSERT_GE(ev.body["events"].size(), 1u) << ev.body.dump();
  EXPECT_EQ(ev.body["events"][0]["type"], "camera.online");
  EXPECT_EQ(ev.body["events"][0]["camera_id"], id);

  // ---- Media 재생
  MediaClient mc(srv.mediaPort());
  ASSERT_TRUE(mc.hello(token));

  // 1x: 모든 프레임(키가 아닌 것도)이 시각 순으로 온다.
  mc.send(proto::MsgType::OpenPlayback, {{"stream_id", 2}, {"cameras", {id}}, {"start_us", rec_from + kSec}, {"speed", 1.0}});
  auto info = mc.next([](const proto::Message& m) {
    return isType(m, proto::MsgType::StreamInfo, playbackSubId(2)) || m.header.type == proto::MsgType::Error;
  });
  ASSERT_TRUE(info);
  ASSERT_EQ(info->header.type, proto::MsgType::StreamInfo) << info->json().dump();
  EXPECT_EQ(info->json()["codec"], nvr::codecName(codec));
  auto normal = collectFrames(mc, playbackSubId(2), 20);
  ASSERT_EQ(normal.size(), 20u);
  EXPECT_TRUE(normal.front().key());
  EXPECT_LE(normal.front().ts_us, rec_from + kSec);
  size_t non_key = 0;
  for (size_t i = 0; i < normal.size(); ++i) {
    non_key += normal[i].key() ? 0 : 1;
    if (i) EXPECT_GT(normal[i].ts_us, normal[i - 1].ts_us);
  }
  EXPECT_GT(non_key, 0u);

  // seek: 그 시각을 덮는 key 부터 보내고, STREAM_INFO 에 display_from_us 를 싣는다.
  const int64_t seek_to = rec_from + 5 * kSec + kSec / 2;
  mc.send(proto::MsgType::Control, {{"stream_id", 2}, {"op", "seek"}, {"value", seek_to}});
  auto sinfo = mc.next([&](const proto::Message& m) {
    return isType(m, proto::MsgType::StreamInfo, playbackSubId(2)) && m.json().value("display_from_us", int64_t{0}) == seek_to;
  });
  ASSERT_TRUE(sinfo);
  auto after_seek = collectFrames(mc, playbackSubId(2), 1);
  ASSERT_EQ(after_seek.size(), 1u);
  EXPECT_TRUE(after_seek[0].key());
  EXPECT_LE(after_seek[0].ts_us, seek_to);
  EXPECT_GT(after_seek[0].ts_us, seek_to - 2 * kSec);  // GOP 1초
  mc.send(proto::MsgType::Close, {{"stream_id", 2}});

  // 8x: I-frame 만
  mc.send(proto::MsgType::OpenPlayback, {{"stream_id", 3}, {"cameras", {id}}, {"start_us", rec_from}, {"speed", 8.0}});
  auto fast = collectFrames(mc, playbackSubId(3), 6);
  ASSERT_GE(fast.size(), 3u);
  for (size_t i = 0; i < fast.size(); ++i) {
    EXPECT_TRUE(fast[i].key()) << i;
    if (i) EXPECT_GT(fast[i].ts_us, fast[i - 1].ts_us);
  }
  mc.send(proto::MsgType::Close, {{"stream_id", 3}});

  // −8: I-frame 만 시각 내림차순
  mc.send(proto::MsgType::OpenPlayback,
          {{"stream_id", 4}, {"cameras", {id}}, {"start_us", rec_to - kSec}, {"speed", -8.0}});
  auto back = collectFrames(mc, playbackSubId(4), 6);
  ASSERT_GE(back.size(), 3u);
  for (size_t i = 0; i < back.size(); ++i) {
    EXPECT_TRUE(back[i].key()) << i;
    if (i) EXPECT_LT(back[i].ts_us, back[i - 1].ts_us);
  }
  mc.send(proto::MsgType::Close, {{"stream_id", 4}});

  auto health = http(port, "GET", "/api/v1/system/health", token);
  ASSERT_EQ(health.status, 200);
  EXPECT_EQ(health.body["kcrypto_state"], "APPROVED");
  EXPECT_EQ(health.body["cameras"], 1);
  EXPECT_EQ(health.body["recording"], 1);
  EXPECT_EQ(health.body["role"], "active");
}

INSTANTIATE_TEST_SUITE_P(Codecs, EndToEnd, ::testing::Values(nvr::Codec::H264, nvr::Codec::H265),
                         [](const auto& info) { return std::string(nvr::codecName(info.param)); });

// 녹화기 v2(S5 R3) 왕복 — 시험 카메라로 오래(기본 600초, NVR_LONG_RECORD_S) 녹화 → 연속성(span 하나 · 틈 없는 세그먼트) →
// 재생(앞 · 가운데 · 끝 근처 seek) → nvr-export 로 전체를 MP4 로 내보내 프레임 수를 잰다. 평소 검사에는 들지 않는다:
//   nvr_server_integration_test --gtest_also_run_disabled_tests --gtest_filter=*DISABLED_LongRecording*
TEST(EndToEndLong, DISABLED_LongRecordingPlaysBackAndExportsWithKbkdfFiles) {
  const char* env = std::getenv("NVR_LONG_RECORD_S");
  const int seconds = env && *env ? std::atoi(env) : 600;
  nvr::test::TestCameraOptions co;
  nvr::test::TestCamera camera(co);
  nvr::test::TempDir tmp;
  ServerProcess srv(tmp.path() / "srv");
  ASSERT_NO_THROW(srv.start()) << srv.output();
  const uint16_t port = srv.apiPort();
  std::string token = srv.login(kAdminUser, kAdminPw);
  ASSERT_FALSE(token.empty()) << srv.output();
  json body = {{"name", "긴 녹화"},
               {"host", "127.0.0.1"},
               {"media_profiles",
                {{{"token", "main"}, {"rtsp_uri", camera.mainUrl()}}, {{"token", "sub"}, {"rtsp_uri", camera.subUrl()}}}},
               {"record_profile", "main"},
               {"live_profile", "sub"}};
  auto created = http(port, "POST", "/api/v1/cameras", token, body);
  ASSERT_EQ(created.status, 201) << created.body.dump();
  const std::string id = created.body["id"];
  auto diag = [&] { return http(port, "GET", "/api/v1/cameras/" + id + "/diagnostics", token).body; };
  ASSERT_TRUE(waitUntil([&] { return diag()["channels"]["record"]["state"] == "streaming"; }, 30s)) << srv.output();
  const auto since = std::chrono::steady_clock::now();

  RecIndexReader rx(srv.dataDir() / "recindex.db");
  std::vector<Segment> segs;
  ASSERT_TRUE(waitUntil(
      [&] {
        segs = rx.segments(id);
        return std::chrono::steady_clock::now() - since >= std::chrono::seconds(seconds) && segs.size() >= 2;
      },
      std::chrono::seconds(seconds + 120)))
      << diag().dump(1);
  const int64_t rec_from = segs.front().start_us, rec_to = segs.back().end_us;
  EXPECT_GE(rec_to - rec_from, int64_t{seconds - 15} * kSec);
  for (size_t i = 0; i + 1 < segs.size(); ++i) EXPECT_EQ(segs[i + 1].start_us, segs[i].end_us) << "틈 " << i;
  EXPECT_EQ(rx.spans(id).size(), 1u);

  // 기다리는 동안 API 를 부르지 않아 세션은 유휴 잠금(기본 600초)에 걸렸다 — 재생 · 설정은 새로 로그인해서.
  token = srv.login(kAdminUser, kAdminPw);
  ASSERT_FALSE(token.empty()) << srv.output();

  // 재생: 앞 · 가운데 · 끝 근처에서 키 프레임부터 이어진 프레임이 온다.
  MediaClient mc(srv.mediaPort());
  ASSERT_TRUE(mc.hello(token));
  uint32_t sid = 10;
  for (const int64_t at : {rec_from + kSec, (rec_from + rec_to) / 2, rec_to - 5 * kSec}) {
    mc.send(proto::MsgType::OpenPlayback, {{"stream_id", sid}, {"cameras", {id}}, {"start_us", at}, {"speed", 1.0}});
    auto frames = collectFrames(mc, playbackSubId(sid), 10);
    ASSERT_EQ(frames.size(), 10u) << "at " << at;
    EXPECT_TRUE(frames.front().key());
    EXPECT_LE(frames.front().ts_us, at);
    EXPECT_GT(frames.front().ts_us, at - 2 * kSec) << "at " << at;  // GOP 1초 — start_us 를 무시하고 처음부터 보내면 실패
    mc.send(proto::MsgType::Close, {{"stream_id", sid}});
    ++sid;
  }
  // 녹화를 꺼 열린 파일을 닫는다(내보내기는 닫힌 파일 전부). 녹화기는 다음 IDR 에서 설정을 읽어 닫는다.
  auto cam = http(port, "GET", "/api/v1/cameras/" + id, token).body;
  cam["recording"]["mode"] = "off";
  ASSERT_EQ(http(port, "PUT", "/api/v1/cameras/" + id, token, cam).status, 200);
  auto openFiles = [&] {
    sqlite3* db = nullptr;
    sqlite3_open_v2(nvr::test::utf8Path(srv.dataDir() / "recindex.db").c_str(), &db, SQLITE_OPEN_READONLY, nullptr);
    sqlite3_busy_timeout(db, 5000);
    sqlite3_stmt* st = nullptr;
    int n = -1;
    if (sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM rec_files WHERE state='open'", -1, &st, nullptr) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW)
      n = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    sqlite3_close(db);
    return n;
  };
  ASSERT_TRUE(waitUntil([&] { return openFiles() == 0; }, 30s)) << diag().dump(1);

  // 내보내기: 녹화 파일 전부(kdf 1) → MP4 하나. 프레임 수 ≈ 녹화 길이 × fps.
  std::vector<std::string> args = {"--data-dir", nvr::test::utf8Path(srv.dataDir()), "-o",
                                   nvr::test::utf8Path(tmp.path() / "all.mp4"), "--report",
                                   nvr::test::utf8Path(tmp.path() / "report.json"), "--reason", "왕복 시험"};
  size_t nvb = 0;
  for (const auto& e : fs::recursive_directory_iterator(srv.dataDir()))
    if (e.is_regular_file() && e.path().extension() == ".nvb") {
      std::ifstream in(e.path(), std::ios::binary);
      char h[64];
      in.read(h, sizeof h);
      EXPECT_EQ(static_cast<uint8_t>(h[58]), 1) << nvr::test::utf8Path(e.path());  // 정식 KBKDF 파일
      args.push_back(nvr::test::utf8Path(e.path()));
      ++nvb;
    }
  ASSERT_GT(nvb, 0u);
  nvr::test::Process exp(fs::path(NVR_EXPORT_EXE), args, tmp.path() / "export.log");
  const auto rc = exp.wait(600000);
  std::ifstream lg(tmp.path() / "export.log");
  const std::string log((std::istreambuf_iterator<char>(lg)), {});
  ASSERT_TRUE(rc) << log;
  ASSERT_EQ(*rc, 0) << log;
  std::ifstream rp(tmp.path() / "report.json");
  const json report = json::parse(rp);
  EXPECT_EQ(report["ok"], true);
  EXPECT_EQ(report["integrity"]["verdict"], "ok");
  const double want = static_cast<double>(rec_to - rec_from) / kSec * co.fps;
  EXPECT_NEAR(report["frames"].get<double>(), want, want * 0.03) << report.dump(1);
}
