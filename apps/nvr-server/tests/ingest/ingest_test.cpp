// CameraSessionManager 시험 — 시험 카메라(mediamtx + ffmpeg)에 녹화 · 라이브 채널로 붙어 Recorder 와 함께 녹화한다.
#include <gtest/gtest.h>

#include <condition_variable>
#include <fstream>
#include <map>
#include <mutex>

#include "../record/record_env.h"
#include "api/api_server.h"
#include "auth/auth.h"
#include "ingest/camera_session_manager.h"
#include "ingest/routes.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"
#include "record/recorder.h"

using namespace rectest;
using namespace std::chrono_literals;
using nlohmann::json;
using nvr::server::ingest::CameraSessionManager;
using nvr::server::ingest::IngestOptions;
using nvr::server::record::Recorder;
using nvr::server::record::RecorderOptions;

namespace {

// 받은 것을 채널(stream)별로 센다.
struct CountSink : nvr::server::IFrameSink {
  std::mutex mu;
  std::map<int, std::vector<int64_t>> ts;  // stream → 프레임 ts
  std::map<int, nvr::StreamParams> info;
  std::map<int, int> downs;

  void onStreamInfo(const std::string&, int stream, const nvr::StreamParams& p) override {
    std::lock_guard lk(mu);
    info[stream] = p;
  }
  void onFrame(const std::string&, int stream, std::shared_ptr<const nvr::Frame> f) override {
    std::lock_guard lk(mu);
    ts[stream].push_back(f->ts_us);
  }
  void onChannelDown(const std::string&, int stream) override {
    std::lock_guard lk(mu);
    ++downs[stream];
  }
  size_t frames(int stream) {
    std::lock_guard lk(mu);
    return ts[stream].size();
  }
  // stream 0 에서 받은 프레임 시각의 폭(초)
  double spanS(int stream) {
    std::lock_guard lk(mu);
    auto& v = ts[stream];
    return v.size() < 2 ? 0 : (v.back() - v.front()) / 1e6;
  }
  int downCount(int stream) {
    std::lock_guard lk(mu);
    return downs[stream];
  }
};

// 카메라 비밀번호를 KEK 로 감싼다(c10 의 ISecretBox 와 같은 방식).
struct KeyStoreSecrets : nvr::server::ISecretBox {
  explicit KeyStoreSecrets(store::KeyStore& ks) : ks(ks) {}
  std::vector<uint8_t> seal(std::string_view aad, std::span<const uint8_t> plain) override { return ks.wrap(aad, plain); }
  std::optional<std::vector<uint8_t>> open(std::string_view aad, std::span<const uint8_t> sealed) override {
    return ks.unwrap(aad, sealed);
  }
  store::KeyStore& ks;
};

// 로그 파일을 TempDir 에 둔다. 끝나면 싱크를 떼어 파일을 닫는다(Windows 는 열린 파일을 지울 수 없다).
struct LogFile {
  explicit LogFile(const fs::path& dir) : path(dir / "ingest.jsonl") { nvr::log::init(dir, "info", "ingest.jsonl"); }
  ~LogFile() {
    nvr::log::get()->flush();
    nvr::log::get()->sinks().clear();
  }
  std::vector<json> lines() {
    nvr::log::get()->flush();
    std::ifstream in(path);
    std::vector<json> out;
    std::string line;
    while (std::getline(in, line)) {
      auto j = json::parse(line, nullptr, false);
      if (!j.is_discarded()) out.push_back(std::move(j));
    }
    return out;
  }
  fs::path path;
};

json channel(CameraSessionManager& m, const std::string& cam, const char* ch) {
  return m.diagnostics(cam)["channels"][ch];
}

std::vector<std::string> stageNames(const json& attempt) {
  std::vector<std::string> out;
  for (const auto& s : attempt["stages"]) out.push_back(s["stage"]);
  return out;
}

const json* findStage(const json& attempt, const std::string& name) {
  for (const auto& s : attempt["stages"])
    if (s["stage"] == name) return &s;
  return nullptr;
}

size_t events(Env& env, const std::string& cam, const std::string& type) {
  store::RecIndex::EventQuery q;
  q.cameras = {cam};
  q.types = {type};
  return env.index->searchEvents(q).first.size();
}

}  // namespace

class IngestRecord : public ::testing::TestWithParam<nvr::Codec> {};

TEST_P(IngestRecord, RecordsIdrAlignedEncryptedSegmentsAndLogsStages) {
  nvr::test::TestCameraOptions co;
  co.codec = GetParam();
  nvr::test::TestCamera tc(co);
  Env env;
  LogFile log(env.tmp.path() / "logs");
  const auto cam = env.addCamera(tc.mainUrl(), tc.subUrl());

  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, nvr::Uuid::generate()});
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), IngestOptions{nullptr, 1, {}});
  CountSink sink;
  mgr.addSink(&rec);
  mgr.addSink(&sink);
  rec.start();
  mgr.setRecordingAllowed(true);
  mgr.start();
  // 약 12초(받은 프레임 시각 기준). 병렬 ctest 에서 소프트웨어 인코더가 늦어질 수 있어 넉넉히 기다린다.
  ASSERT_TRUE(waitUntil([&] { return sink.spanS(0) >= 12.5; }, 45s)) << channel(mgr, cam, "record").dump(1);
  const json diag = mgr.diagnostics(cam);
  mgr.stop();
  rec.stop();

  EXPECT_EQ(sink.frames(1), 0u);  // 라이브 채널은 시청자가 없으면 열지 않는다
  EXPECT_EQ(sink.info[0].codec, co.codec);
  // diagnostics: 녹화 채널 첫 시도의 단계
  const auto& rch = diag["channels"]["record"];
  EXPECT_EQ(rch["state"], "streaming");
  ASSERT_GE(rch["attempts"].size(), 1u);
  const auto& a0 = rch["attempts"][0];
  EXPECT_EQ(a0["attempt"], 1);
  EXPECT_TRUE(a0["ok"].get<bool>());
  for (const char* st : {"PLAY", "FIRST_KEYFRAME", "STREAMING"}) {
    const json* s = findStage(a0, st);
    ASSERT_TRUE(s) << st << " " << a0.dump();
    EXPECT_TRUE((*s)["ok"].get<bool>()) << st;
    EXPECT_TRUE(s->contains("t_ms") && s->contains("skipped") && s->contains("detail"));
  }
  EXPECT_GT(rch["stats"]["fps"].get<double>(), 0.0);
  EXPECT_EQ(diag["channels"]["live"]["state"], "idle");
  // 로그 파일의 단계 줄(JSON 한 줄)
  bool play_line = false;
  for (const auto& l : log.lines()) {
    if (l.value("cam", "") != cam || !l.contains("stage")) continue;
    EXPECT_EQ(l["ch"], "record");
    for (const char* k : {"attempt", "t_ms", "ok", "detail", "ts"}) EXPECT_TRUE(l.contains(k)) << k << " " << l.dump();
    play_line = play_line || l["stage"] == "PLAY";
  }
  EXPECT_TRUE(play_line);
  // rtsp_cache 가 저장되고 camera.online 이벤트가 남는다.
  ASSERT_TRUE(waitUntil([&] { return db::CameraRepo(*env.nvrdb).get(cam)->rtsp_cache.contains("record"); }, 5s));
  EXPECT_TRUE(db::CameraRepo(*env.nvrdb).get(cam)->rtsp_cache["record"].contains("sdp"));
  EXPECT_EQ(events(env, cam, "camera.online"), 1u);

  // 세그먼트 · span · 파일
  auto segs = env.index->segments(cam, 0, 0, INT64_MAX);
  ASSERT_GE(segs.size(), 2u);
  for (size_t i = 0; i + 1 < segs.size(); ++i) {  // 마지막은 stop 으로 닫힌 조각
    EXPECT_GE(segs[i].end_us - segs[i].start_us, 4'000'000) << i;
    EXPECT_EQ(segs[i + 1].start_us, segs[i].end_us) << i;
  }
  auto spans = env.index->spans(cam, 0, 0, INT64_MAX);
  ASSERT_EQ(spans.size(), 1u);
  EXPECT_EQ(spans[0].start_us, segs.front().start_us);
  EXPECT_EQ(spans[0].end_us, segs.back().end_us);
  auto files = env.index->files();
  ASSERT_EQ(files.size(), 1u);
  EXPECT_EQ(files[0].state, "closed");
  verifyFile(env, files[0]);
  // 첫 FRAME 은 파라미터셋을 담은 IDR 이다.
  store::BlockReader r(fromUtf8(files[0].path), env.keys->byId(files[0].key_id)->aead.get());
  store::Record recd;
  ASSERT_EQ(r.readRecordAt(static_cast<uint64_t>(segs[0].keyframes.at(0).second), recd), store::ReadStatus::Ok);
  EXPECT_EQ(recd.codec, co.codec);
  EXPECT_TRUE(recd.flags & store::kFlagConfig);
}

INSTANTIATE_TEST_SUITE_P(Codecs, IngestRecord, ::testing::Values(nvr::Codec::H264, nvr::Codec::H265),
                         [](const auto& info) { return std::string(nvr::codecName(info.param)); });

TEST(Ingest, LiveChannelOpensOnAcquireAndClosesAfterLinger) {
  nvr::test::TestCamera tc(nvr::test::TestCameraOptions{});
  Env env;
  // 녹화를 끈 카메라 — 라이브 채널만 본다.
  const auto cam = env.addCamera(tc.mainUrl(), tc.subUrl(), [](auto& c) { c.recording.mode = "off"; });
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), IngestOptions{nullptr, 1, {}});
  CountSink sink;
  mgr.addSink(&sink);
  mgr.setRecordingAllowed(true);
  mgr.start();
  EXPECT_EQ(channel(mgr, cam, "record")["state"], "idle");

  mgr.acquireLive(cam, 1);
  mgr.acquireLive(cam, 1);
  ASSERT_TRUE(waitUntil([&] { return sink.frames(1) >= 10; }, 30s)) << channel(mgr, cam, "live").dump(1);
  EXPECT_EQ(sink.frames(0), 0u);
  {
    std::lock_guard lk(sink.mu);
    EXPECT_EQ(sink.info[1].width, 640);
    EXPECT_EQ(sink.info[1].height, 360);
  }
  // 참조가 남아 있으면 그대로다.
  mgr.releaseLive(cam, 1);
  std::this_thread::sleep_for(1500ms);
  EXPECT_EQ(channel(mgr, cam, "live")["state"], "streaming");
  // 마지막 release 뒤 linger(1초)가 지나면 닫힌다.
  mgr.releaseLive(cam, 1);
  EXPECT_EQ(channel(mgr, cam, "live")["state"], "streaming");
  ASSERT_TRUE(waitUntil([&] { return channel(mgr, cam, "live")["state"] == "idle"; }, 10s));
  EXPECT_EQ(sink.downCount(1), 1);
  const size_t n = sink.frames(1);
  std::this_thread::sleep_for(500ms);
  EXPECT_EQ(sink.frames(1), n);

  // stream 0 을 acquire 하면 녹화 채널(main)을 연다(녹화가 꺼져 있어도).
  mgr.acquireLive(cam, 0);
  ASSERT_TRUE(waitUntil([&] { return sink.frames(0) >= 10; }, 30s)) << channel(mgr, cam, "record").dump(1);
  {
    std::lock_guard lk(sink.mu);
    EXPECT_EQ(sink.info[0].width, 1280);
  }
  mgr.releaseLive(cam, 0);
  ASSERT_TRUE(waitUntil([&] { return channel(mgr, cam, "record")["state"] == "idle"; }, 10s));
  mgr.stop();
}

TEST(Ingest, ReconnectsAfterPublisherRestartWithCachedSessionAndKeepsRecording) {
  nvr::test::TestCamera tc(nvr::test::TestCameraOptions{});
  Env env;
  const auto cam = env.addCamera(tc.mainUrl(), tc.subUrl());
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, nvr::Uuid::generate()});
  IngestOptions o{nullptr, 1, {}};
  o.backoff_scale = 0.1;
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), o);
  CountSink sink;
  mgr.addSink(&rec);
  mgr.addSink(&sink);
  rec.start();
  mgr.setRecordingAllowed(true);
  mgr.start();
  ASSERT_TRUE(waitUntil([&] { return sink.spanS(0) >= 2.0; }, 30s)) << channel(mgr, cam, "record").dump(1);

  tc.stopPublishers();
  ASSERT_TRUE(waitUntil([&] { return channel(mgr, cam, "record")["state"] != "streaming"; }, 20s));
  const int64_t restart_us = nvr::nowUs();
  tc.startPublishers();
  auto reconnected = [&] {
    auto a = channel(mgr, cam, "record")["attempts"];
    return a.size() >= 2 && a.back()["ok"].get<bool>();
  };
  ASSERT_TRUE(waitUntil(reconnected, 30s)) << channel(mgr, cam, "record").dump(1);
  const size_t before = sink.frames(0);
  ASSERT_TRUE(waitUntil([&] { return sink.frames(0) >= before + 60; }, 30s));
  const json rch = channel(mgr, cam, "record");
  mgr.stop();
  rec.stop();

  // 두 번째 연결부터는 캐시로 OPTIONS 를 건너뛴다(R3.4-1).
  const auto& attempts = rch["attempts"];
  const json* opt = findStage(attempts.back(), "OPTIONS");
  ASSERT_TRUE(opt) << attempts.back().dump();
  EXPECT_TRUE((*opt)["skipped"].get<bool>());
  EXPECT_FALSE((*findStage(attempts[0], "OPTIONS"))["skipped"].get<bool>());
  EXPECT_EQ(stageNames(attempts.back()).back(), "STREAMING");
  EXPECT_GE(sink.downCount(0), 1);
  EXPECT_EQ(events(env, cam, "camera.offline"), 1u);
  EXPECT_EQ(events(env, cam, "camera.online"), 2u);

  // 녹화가 다시 시작되었다: 재연결 뒤 시작한 세그먼트가 있고, 끊김 앞뒤로 파일이 나뉜다.
  auto segs = env.index->segments(cam, 0, 0, INT64_MAX);
  ASSERT_GE(segs.size(), 2u);
  EXPECT_GT(segs.back().start_us, restart_us - 5'000'000);
  auto files = env.index->files();
  ASSERT_GE(files.size(), 2u);
  for (const auto& f : files) {
    EXPECT_EQ(f.state, "closed");
    verifyFile(env, f);
  }
}

TEST(Ingest, AuthFailuresBackOffWithEventThenFixedPasswordReconnects) {
  nvr::test::TestCameraOptions co;
  co.user = "viewer";
  co.password = "right-pass";
  nvr::test::TestCamera tc(co);
  Env env;
  KeyStoreSecrets secrets(*env.ks);
  auto put = [&](const std::string& id, const std::string& pw) {
    auto c = db::CameraRepo(*env.nvrdb).get(id);
    db::CameraRepo(*env.nvrdb).put(*c, secrets.seal("nvr-cred|" + id, {reinterpret_cast<const uint8_t*>(pw.data()), pw.size()}));
  };
  const auto cam = env.addCamera(tc.mainUrl(), tc.subUrl(), [](auto& c) { c.username = "viewer"; });
  put(cam, "wrong-pass");
  IngestOptions o{&secrets, 1, {}};
  o.backoff_scale = 0.01;  // 백오프 10ms… · 인증 실패 대기 5분 → 3초
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), o);
  mgr.setRecordingAllowed(true);
  mgr.start();
  ASSERT_TRUE(waitUntil([&] { return events(env, cam, "camera.auth_failed") == 1; }, 40s))
      << channel(mgr, cam, "record").dump(1);
  auto rch = channel(mgr, cam, "record");
  EXPECT_EQ(rch["state"], "backoff");
  const size_t tries = rch["attempts"].size();
  EXPECT_EQ(tries, 3u);
  for (const auto& a : rch["attempts"]) EXPECT_FALSE(a["ok"].get<bool>());
  // 긴 대기 중에는 다시 시도하지 않는다.
  std::this_thread::sleep_for(1s);
  EXPECT_EQ(channel(mgr, cam, "record")["attempts"].size(), tries);

  // 비밀번호를 고치고 reconcile 하면 곧바로 새 설정으로 붙는다.
  put(cam, "right-pass");
  mgr.reconcile();
  ASSERT_TRUE(waitUntil([&] { return channel(mgr, cam, "record")["state"] == "streaming"; }, 30s))
      << channel(mgr, cam, "record").dump(1);
  mgr.stop();
  EXPECT_EQ(events(env, cam, "camera.online"), 1u);
}

TEST(Ingest, DiagnosticsRouteRequiresCameraManage) {
  Env env;
  const auto cam = env.addCamera("rtsp://127.0.0.1:1/main", "rtsp://127.0.0.1:1/sub");
  nvr::server::auth::AuthService auth(*env.nvrdb, nvr::server::auth::AuthOptions{1000});
  auth.bootstrapAdmin("Adm1n!pass");
  nvr::server::api::ApiServer api(auth);
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), IngestOptions{});
  nvr::server::ingest::registerRoutes(api, mgr);
  ASSERT_TRUE(api.start("127.0.0.1", nvr::test::allocatePort()));
  auto token = auth.login("admin", "Adm1n!pass", "127.0.0.1", nullptr);
  ASSERT_TRUE(token);
  httplib::Client cli("127.0.0.1", api.port());
  httplib::Headers h{{"Authorization", "Bearer " + token->first}};
  auto r = cli.Get("/api/v1/cameras/" + cam + "/diagnostics", h);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->status, 200);
  auto j = json::parse(r->body);
  EXPECT_EQ(j["camera_id"], cam);
  EXPECT_EQ(j["channels"]["record"]["state"], "idle");
  EXPECT_TRUE(j["channels"]["live"]["attempts"].is_array());
  auto nf = cli.Get("/api/v1/cameras/" + nvr::Uuid::generate().str() + "/diagnostics", h);
  ASSERT_TRUE(nf);
  EXPECT_EQ(nf->status, 404);
  auto unauth = cli.Get("/api/v1/cameras/" + cam + "/diagnostics");
  ASSERT_TRUE(unauth);
  EXPECT_EQ(unauth->status, 401);
  api.stop();
}
