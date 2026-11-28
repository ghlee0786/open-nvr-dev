// CameraSessionManager 시험 — 시험 카메라(mediamtx + ffmpeg)에 녹화 · 라이브 채널로 붙어 Recorder 와 함께 녹화한다.
#include <gtest/gtest.h>

#include <asio.hpp>
#include <httplib.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <thread>

#include "../record/record_env.h"
#include "api/api_server.h"
#include "auth/auth.h"
#include "ingest/camera_session_manager.h"
#include "ingest/recording_gap.h"
#include "ingest/recording_handover.h"
#include "ingest/routes.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"
#include "onvif/pullpoint.h"
#include "record/recorder.h"

using namespace rectest;
using namespace std::chrono_literals;
using nlohmann::json;
using nvr::server::ingest::CameraSessionManager;
using nvr::server::ingest::IngestOptions;
using nvr::server::ingest::RecordingGapMeter;
using nvr::server::ingest::RecordingHandover;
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
  store::EventIndex::Query q;
  q.cameras = {cam};
  q.types = {type};
  return env.index->events().search(q).first.size();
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

  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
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
  auto r = store::BlockReader::open(fromUtf8(files[0].path), resolverOf(env));
  store::Record recd;
  ASSERT_EQ(r->readRecordAt(static_cast<uint64_t>(segs[0].keyframes.at(0).second), recd), store::ReadStatus::Ok);
  EXPECT_EQ(recd.codec, co.codec);
  EXPECT_TRUE(recd.flags & store::kFlagConfig);
}

INSTANTIATE_TEST_SUITE_P(Codecs, IngestRecord, ::testing::Values(nvr::Codec::H264, nvr::Codec::H265),
                         [](const auto& info) { return std::string(nvr::codecName(info.param)); });

// H4-1(PRD R7.5 · R20.2): 녹화가 허락되지 않은 노드(Standby)는 dual_record 카메라만 녹화 채널을 연다 — 예전에는 서버가
// 「dual_record 카메라가 하나라도 있으면 Standby 도 모두 녹화」 로 열었다. 허락되면(Active) 모두 연다. 카메라는 닿지 않는
// 주소라 연결은 실패하지만 채널은 열려(connecting · backoff) 녹화하려 한다는 것만 본다.
TEST(Ingest, StandbyRecordsOnlyDualRecordCameras) {
  Env env;
  const auto dual = env.addCamera("rtsp://127.0.0.1:1/main", "rtsp://127.0.0.1:1/sub", [](auto& c) { c.recording.dual_record = true; });
  const auto single = env.addCamera("rtsp://127.0.0.1:1/main2", "rtsp://127.0.0.1:1/sub2");
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), IngestOptions{nullptr, 1, {}});
  mgr.setRecordingAllowed(false);
  mgr.start();
  ASSERT_TRUE(waitUntil([&] { return channel(mgr, dual, "record")["state"] != "idle"; }, 10s)) << channel(mgr, dual, "record").dump();
  EXPECT_EQ(channel(mgr, single, "record")["state"], "idle");
  mgr.setRecordingAllowed(true);
  EXPECT_TRUE(waitUntil([&] { return channel(mgr, single, "record")["state"] != "idle"; }, 10s));
  mgr.setRecordingAllowed(false);  // Active 에서 내려오면 dual_record 아닌 카메라는 녹화를 닫는다
  EXPECT_TRUE(waitUntil([&] { return channel(mgr, single, "record")["state"] == "idle"; }, 10s));
  EXPECT_NE(channel(mgr, dual, "record")["state"], "idle");
  mgr.stop();
}

// H4-2: 녹화 위치 표의 reason — 지금 녹화하려는 카메라와 그 까닭. Standby 의 dual 카메라는 dual, 허락(Active 등)되면
// setRecordingAllowed 가 받은 까닭(active · switchover · failover · fenced · force — 전이 사유는 H5 가 넘긴다).
TEST(Ingest, RecordingCamerasCarryReason) {
  Env env;
  const auto dual = env.addCamera("rtsp://127.0.0.1:1/m", "rtsp://127.0.0.1:1/s", [](auto& c) { c.recording.dual_record = true; });
  const auto single = env.addCamera("rtsp://127.0.0.1:1/m2", "rtsp://127.0.0.1:1/s2");
  const auto off = env.addCamera("rtsp://127.0.0.1:1/m3", "rtsp://127.0.0.1:1/s3", [](auto& c) { c.recording.mode = "off"; });
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), IngestOptions{nullptr, 1, {}});
  mgr.setRecordingAllowed(false);
  mgr.start();
  using V = std::vector<std::pair<std::string, std::string>>;
  EXPECT_EQ(mgr.recordingCameras(), (V{{dual, "dual"}}));
  mgr.setRecordingAllowed(true, "switchover");
  auto got = mgr.recordingCameras();
  std::sort(got.begin(), got.end());
  V want{{dual, "switchover"}, {single, "switchover"}};
  std::sort(want.begin(), want.end());
  EXPECT_EQ(got, want);  // 녹화 끈 카메라(off)는 없다
  mgr.setRecordingAllowed(true);  // 까닭을 주지 않으면 active
  EXPECT_EQ(mgr.recordingCameras().front().second, "active");
  mgr.stop();
}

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

// 스트림 사다리의 다른 단계(stream 2 이상 = media_profiles[stream-2])를 acquire 하면 그 프로파일로 채널을 열고 그 stream
// 번호로 프레임을 낸다. 라이브 프로파일이 녹화와 같은 카메라(main 하나 + sub)에서 sub 는 stream 3 이다 — 1 로 뭉개면
// Media 서버가 구독한 (카메라, 3) 에 프레임이 오지 않아 클라이언트 타일이 "연결 중" 에 머문다.
TEST(Ingest, LadderStepStreamOpensItsOwnProfile) {
  nvr::test::TestCamera tc(nvr::test::TestCameraOptions{});
  Env env;
  const auto cam = env.addCamera(tc.mainUrl(), tc.subUrl(), [](auto& c) {
    c.recording.mode = "off";
    c.live_profile = "main";
  });
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), IngestOptions{nullptr, 1, {}});
  CountSink sink;
  mgr.addSink(&sink);
  mgr.setRecordingAllowed(true);
  mgr.start();

  mgr.acquireLive(cam, 3);
  ASSERT_TRUE(waitUntil([&] { return sink.frames(3) >= 10; }, 30s)) << mgr.diagnostics(cam).dump(1);
  EXPECT_EQ(sink.frames(1), 0u);
  {
    std::lock_guard lk(sink.mu);
    EXPECT_EQ(sink.info[3].width, 640);
  }
  EXPECT_EQ(channel(mgr, cam, "live3")["state"], "streaming");
  EXPECT_EQ(channel(mgr, cam, "live")["state"], "idle");
  mgr.releaseLive(cam, 3);
  ASSERT_TRUE(waitUntil([&] { return channel(mgr, cam, "live3")["state"] == "idle"; }, 10s));
  mgr.stop();
}

TEST(Ingest, ReconnectsAfterPublisherRestartWithCachedSessionAndKeepsRecording) {
  nvr::test::TestCamera tc(nvr::test::TestCameraOptions{});
  Env env;
  const auto cam = env.addCamera(tc.mainUrl(), tc.subUrl());
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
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
  EXPECT_EQ(mgr.cameraState(cam), "auth_failed");  // health camera_states(총괄 U-046)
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
  EXPECT_EQ(mgr.cameraState(cam), "online");
  mgr.stop();
  EXPECT_EQ(events(env, cam, "camera.online"), 1u);
}

// 카메라 계정 잠금 방지는 카메라마다 하나(R3.4-5 · 리뷰 2fe2 MINOR): 비밀번호가 틀린 등록 카메라에 RTSP 수집과 ONVIF PullPoint
// 구독이 함께 붙어도 두 경로의 거절을 합쳐 3번이면 그 카메라에 자격 증명을 보내지 않는다(경로마다 3번씩이면 첫 1~2분에 5~9번 —
// 실 카메라는 보통 3~5번에 잠근다).
TEST(Ingest, AuthRejectionsAcrossRtspAndPullPointShareOneLimit) {
  nvr::test::TestCameraOptions co;
  co.user = "viewer";
  co.password = "right-pass";
  nvr::test::TestCamera tc(co);
  Env env;
  KeyStoreSecrets secrets(*env.ks);
  const auto cam = env.addCamera(tc.mainUrl(), tc.subUrl(), [](auto& c) { c.username = "viewer"; });
  {
    auto c = db::CameraRepo(*env.nvrdb).get(cam);
    const std::string pw = "wrong-pass";
    db::CameraRepo(*env.nvrdb).put(*c, secrets.seal("nvr-cred|" + cam, {reinterpret_cast<const uint8_t*>(pw.data()), pw.size()}));
  }
  // 같은 카메라의 ONVIF 이벤트 서비스 — 자격 증명(UsernameToken)을 모두 거절한다(400 NotAuthorized, Digest 도전 없음).
  std::atomic<int> soap_rejected{0};
  httplib::Server events;
  events.Post(".*", [&](const httplib::Request& req, httplib::Response& res) {
    if (req.body.find("wsse:UsernameToken") != std::string::npos) ++soap_rejected;
    res.status = 400;
    res.set_content("<?xml version=\"1.0\"?><env:Envelope xmlns:env=\"http://www.w3.org/2003/05/soap-envelope\" "
                    "xmlns:ter=\"http://www.onvif.org/ver10/error\"><env:Body><env:Fault><env:Code><env:Value>env:Sender"
                    "</env:Value><env:Subcode><env:Value>ter:NotAuthorized</env:Value></env:Subcode></env:Code><env:Reason>"
                    "<env:Text xml:lang=\"en\">Sender not Authorized</env:Text></env:Reason></env:Fault></env:Body>"
                    "</env:Envelope>",
                    "application/soap+xml");
  });
  const uint16_t port = nvr::test::allocatePort();
  std::thread th([&] { events.listen("127.0.0.1", port); });
  events.wait_until_ready();

  IngestOptions o{&secrets, 1, {}};
  o.backoff_scale = 0.01;  // 백오프 10ms… · 인증 잠금 5분 → 3초
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), o);
  mgr.setRecordingAllowed(true);
  mgr.start();
  nvr::server::onvif::PullPointOptions po;
  po.backoff = 200ms;
  auto sub = std::make_unique<nvr::server::onvif::PullPointSubscriber>(
      nvr::server::onvif::PullPointTarget{cam, "http://127.0.0.1:" + std::to_string(port) + "/onvif/Events", "viewer",
                                          "wrong-pass", 0, 2},
      po, nullptr, nullptr);
  auto rtsp = [&] { return static_cast<int>(channel(mgr, cam, "record")["attempts"].size()); };
  ASSERT_TRUE(waitUntil([&] { return rtsp() + soap_rejected >= 3; }, 40s));
  std::this_thread::sleep_for(1500ms);  // 잠금(3초 · 5분) 안 — 경로마다 따로 세면 그동안 더 나간다
  const int r = rtsp(), s = soap_rejected;
  EXPECT_EQ(r + s, 3) << "RTSP " << r << " · PullPoint " << s;
  sub.reset();
  mgr.stop();
  events.stop();
  th.join();
}

// 총괄(U-046) — health camera_states 의 카메라 상태 판정(SSE camera_state 이름). 연결을 열지 않은 카메라(시작 전 · 녹화 끔 ·
// 시청 없음)는 idle, 마지막 시도가 미지원(rtsp:// 가 아닌 주소)으로 끝나면 unsupported, 연결 거부(네트워크)는 offline.
TEST(Ingest, CameraStateNamesTheLastFailure) {
  Env env;
  const auto unsupported = env.addCamera("http://127.0.0.1:1/m", "http://127.0.0.1:1/s");
  const auto refused = env.addCamera("rtsp://127.0.0.1:1/m2", "rtsp://127.0.0.1:1/s2");
  const auto off = env.addCamera("rtsp://127.0.0.1:1/m3", "rtsp://127.0.0.1:1/s3", [](auto& c) { c.recording.mode = "off"; });
  IngestOptions o{nullptr, 1, {}};
  o.backoff_scale = 0.01;
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), o);
  EXPECT_EQ(mgr.cameraState(unsupported), "idle");  // 시작 전
  mgr.setRecordingAllowed(true);
  mgr.start();
  ASSERT_TRUE(waitUntil([&] { return mgr.cameraState(unsupported) == "unsupported"; }, 20s))
      << channel(mgr, unsupported, "record").dump(1);
  ASSERT_TRUE(waitUntil([&] { return channel(mgr, refused, "record")["attempts"].size() >= 2; }, 20s))
      << channel(mgr, refused, "record").dump(1);
  EXPECT_EQ(mgr.cameraState(refused), "offline");
  EXPECT_EQ(mgr.cameraState(off), "idle");
  mgr.stop();
}

// 카드 I 리뷰 B1 · B2(R15 · 결정 P(1)): 자격 증명은 카메라 host 와 같은 호스트의 주소로만, 장치 지문 불일치(device_mismatch)면
// 보내지 않는다. TLS 불일치(mismatch — 업그레이드 전 행 포함)는 자격 증명을 끊지 않아 녹화가 이어진다.
TEST(Ingest, CredentialsGoOnlyToCameraHostAndNotToDeviceMismatch) {
  nvr::test::TestCameraOptions co;
  co.user = "viewer";
  co.password = "right-pass";
  nvr::test::TestCamera tc(co);
  ASSERT_NE(tc.mainUrl().find("://127.0.0.1:"), std::string::npos) << tc.mainUrl();
  Env env;
  KeyStoreSecrets secrets(*env.ks);
  auto add = [&](const std::function<void(nvr::dto::Camera&)>& edit) {
    const auto id = env.addCamera(tc.mainUrl(), tc.subUrl(), [&](auto& c) {
      c.username = "viewer";
      edit(c);
    });
    auto c = db::CameraRepo(*env.nvrdb).get(id);
    const std::string pw = "right-pass";
    db::CameraRepo(*env.nvrdb).put(*c, secrets.seal("nvr-cred|" + id, {reinterpret_cast<const uint8_t*>(pw.data()), pw.size()}));
    return id;
  };
  const auto tls_mismatch = add([](auto& c) { c.identity_state = "mismatch"; });
  const auto device_mismatch = add([](auto& c) { c.identity_state = "device_mismatch"; });
  const auto other_host = add([](auto& c) { c.host = "localhost"; });  // 주소는 127.0.0.1 — 다른 호스트
  // 사용자 결정 U-006: 관리자가 허용 목록(credential_hosts)에 넣은 호스트에는 보낸다
  const auto allowed = add([](auto& c) {
    c.host = "localhost";
    c.credential_hosts = {"127.0.0.1"};
  });
  IngestOptions o{&secrets, 1, {}};
  o.backoff_scale = 0.01;
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), o);
  mgr.setRecordingAllowed(true);
  mgr.start();
  ASSERT_TRUE(waitUntil([&] { return channel(mgr, tls_mismatch, "record")["state"] == "streaming"; }, 40s))
      << channel(mgr, tls_mismatch, "record").dump(1);
  ASSERT_TRUE(waitUntil([&] { return channel(mgr, allowed, "record")["state"] == "streaming"; }, 40s))
      << channel(mgr, allowed, "record").dump(1);
  ASSERT_TRUE(waitUntil([&] { return events(env, device_mismatch, "camera.auth_failed") == 1; }, 40s))
      << channel(mgr, device_mismatch, "record").dump(1);
  // 보안 재리뷰 ②: 다른 호스트라 계정을 뺀 채널은 원인을 credential_host_mismatch 로 알린다(auth_failed 가 아니라).
  ASSERT_TRUE(waitUntil([&] { return events(env, other_host, "camera.credential_host_mismatch") == 1; }, 40s))
      << channel(mgr, other_host, "record").dump(1);
  for (const auto& cam : {device_mismatch, other_host}) EXPECT_NE(channel(mgr, cam, "record")["state"], "streaming");
  mgr.stop();
  EXPECT_EQ(events(env, other_host, "camera.auth_failed"), 0u);
  EXPECT_EQ(events(env, other_host, "camera.credential_host_mismatch"), 1u);  // 되풀이해 쌓지 않는다
}

// N2(R3.4-1): fast_start 는 라이브 채널 · inband_ps 카메라에만 쓴다. 캐시(H.264)가 카메라(H.265)와 다르면 stale_cache →
// 캐시 SDP 를 지우고 백오프 없이 일반 경로(DESCRIBE)로 다시 붙는다. 녹화 채널은 캐시가 있어도 언제나 DESCRIBE 한다.
TEST(Ingest, FastStartOnlyForLiveAndStaleCacheFallsBackWithoutBackoff) {
  nvr::test::TestCameraOptions co;
  co.codec = nvr::Codec::H265;
  nvr::test::TestCamera tc(co);
  Env env;
  const auto cam = env.addCamera(tc.mainUrl(), tc.subUrl());
  auto dbCache = [&] { return db::CameraRepo(*env.nvrdb).get(cam)->rtsp_cache; };
  auto hasSdp = [&](const char* ch) {
    auto c = dbCache();
    return c.contains(ch) && c[ch].contains("sdp");
  };
  // 백오프를 10배로 — 일반 실패였다면 다음 시도까지 10초 넘게 걸린다.
  IngestOptions o{nullptr, 1, {}};
  o.backoff_scale = 10;

  // 1) 한 번 붙어 두 채널의 실제 캐시(control URL 등)를 얻는다.
  {
    CameraSessionManager mgr(*env.nvrdb, env.index.get(), o);
    mgr.setRecordingAllowed(true);
    mgr.start();
    mgr.acquireLive(cam, 1);
    ASSERT_TRUE(waitUntil([&] { return hasSdp("record") && hasSdp("live"); }, 45s)) << dbCache().dump(1);
    mgr.stop();
  }
  // 2) 라이브 캐시를 H.264 SDP 로 바꾸고(카메라는 H.265) 두 채널 모두 inband_ps=true 로 둔다.
  json all = dbCache();
  all["live"]["sdp"] =
      "v=0\r\no=- 0 0 IN IP4 127.0.0.1\r\ns=x\r\nt=0 0\r\nm=video 0 RTP/AVP 96\r\na=control:trackID=0\r\n"
      "a=rtpmap:96 H264/90000\r\na=fmtp:96 packetization-mode=1; sprop-parameter-sets=Z0LAH4xoBQBbsBAeEQjU,aM48gA==\r\n";
  all["live"]["inband_ps"] = true;
  all["record"]["inband_ps"] = true;
  db::CameraRepo(*env.nvrdb).updateFields(cam, {{"rtsp_cache", all}});

  CountSink sink;
  {
    CameraSessionManager mgr(*env.nvrdb, env.index.get(), o);
    mgr.addSink(&sink);
    mgr.setRecordingAllowed(true);
    mgr.start();
    mgr.acquireLive(cam, 1);
    auto live_ok = [&] {
      auto a = channel(mgr, cam, "live")["attempts"];
      return a.size() >= 2 && a.back()["ok"].get<bool>() && sink.frames(1) >= 10;
    };
    ASSERT_TRUE(waitUntil(live_ok, 45s)) << channel(mgr, cam, "live").dump(1);
    ASSERT_TRUE(waitUntil([&] { return sink.frames(0) >= 10; }, 45s)) << channel(mgr, cam, "record").dump(1);
    const json live = channel(mgr, cam, "live"), rec = channel(mgr, cam, "record");
    mgr.stop();

    // 녹화 채널: inband_ps 캐시가 있어도 DESCRIBE(OPTIONS 만 건너뜀)
    const json* rd = findStage(rec["attempts"][0], "DESCRIBE");
    ASSERT_TRUE(rd) << rec.dump(1);
    EXPECT_FALSE((*rd)["skipped"].get<bool>());
    // 라이브 채널: 첫 시도는 fast_start(DESCRIBE 건너뜀) → stale_cache 로 실패
    const auto& a0 = live["attempts"][0];
    EXPECT_TRUE((*findStage(a0, "DESCRIBE"))["skipped"].get<bool>()) << a0.dump(1);
    const json* failed = findStage(a0, "FAILED");
    ASSERT_TRUE(failed) << a0.dump(1);
    EXPECT_NE((*failed)["detail"].get<std::string>().find("fast_start"), std::string::npos) << a0.dump(1);
    // 다음 시도는 백오프 없이(2초 안) 일반 경로
    const auto& a1 = live["attempts"][1];
    const int64_t failed_us = a0["started_us"].get<int64_t>() + (*failed)["t_ms"].get<int64_t>() * 1000;
    EXPECT_LT(a1["started_us"].get<int64_t>() - failed_us, 2'000'000) << live.dump(1);
    EXPECT_FALSE((*findStage(a1, "DESCRIBE"))["skipped"].get<bool>()) << a1.dump(1);
    EXPECT_TRUE(a1["ok"].get<bool>());
    std::lock_guard lk(sink.mu);
    EXPECT_EQ(sink.info[1].codec, nvr::Codec::H265);
    EXPECT_EQ(sink.info[0].codec, nvr::Codec::H265);
  }
  // 새 캐시는 다시 H.265 SDP 를 담는다.
  ASSERT_TRUE(waitUntil([&] { return dbCache()["live"].value("codec", "") == "h265" && hasSdp("live"); }, 10s))
      << dbCache().dump(1);

  // 3) inband_ps=false 인 카메라는 라이브 채널이라도 fast_start 하지 않는다.
  all = dbCache();
  all["live"]["inband_ps"] = false;
  db::CameraRepo(*env.nvrdb).updateFields(cam, {{"rtsp_cache", all}});
  {
    CameraSessionManager mgr(*env.nvrdb, env.index.get(), o);
    mgr.setRecordingAllowed(true);
    mgr.start();
    mgr.acquireLive(cam, 1);
    ASSERT_TRUE(waitUntil([&] { return channel(mgr, cam, "live")["state"] == "streaming"; }, 45s))
        << channel(mgr, cam, "live").dump(1);
    const json live = channel(mgr, cam, "live");
    mgr.stop();
    const auto& a0 = live["attempts"][0];
    EXPECT_FALSE((*findStage(a0, "DESCRIBE"))["skipped"].get<bool>()) << a0.dump(1);
    EXPECT_TRUE(a0["ok"].get<bool>());
  }
}

// invalidateSdp 는 메모리 · DB 캐시의 SDP 를 모두 지운다(다른 항목은 남긴다).
TEST(Ingest, InvalidateSdpDropsCachedSdp) {
  Env env;
  const auto cam = env.addCamera("rtsp://127.0.0.1:1/main", "rtsp://127.0.0.1:1/sub");
  db::CameraRepo(*env.nvrdb)
      .updateFields(cam, {{"rtsp_cache",
                           {{"record", {{"sdp", "v=0"}, {"inband_ps", true}}}, {"live", {{"sdp", "v=0"}, {"codec", "h264"}}}}}});
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), IngestOptions{});
  mgr.invalidateSdp(cam);
  const json c = db::CameraRepo(*env.nvrdb).get(cam)->rtsp_cache;
  EXPECT_FALSE(c["record"].contains("sdp"));
  EXPECT_FALSE(c["live"].contains("sdp"));
  EXPECT_EQ(c["record"]["inband_ps"], true);
  EXPECT_EQ(c["live"]["codec"], "h264");
}

TEST(Ingest, DiagnosticsRouteRequiresCameraManage) {
  Env env;
  const auto cam = env.addCamera("rtsp://127.0.0.1:1/main", "rtsp://127.0.0.1:1/sub");
  nvr::server::auth::AuthService auth(*env.nvrdb, nvr::server::auth::AuthOptions{1000});
  auth.bootstrapAdmin("Adm1n!pass");
  nvr::server::api::ApiServer api(auth);
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), IngestOptions{});
  nvr::server::ingest::registerRoutes(api, mgr, {}, {}, env.index.get());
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
  EXPECT_TRUE(j["channels"]["record"]["last_segment_us"].is_null());  // 녹화 조각이 아직 없다
  // S10: 녹화 색인의 마지막 조각(stream 0) 끝 시각. 다른 카메라 · 다른 stream 의 조각은 보지 않는다.
  auto addSeg = [&](const std::string& camera, int stream, int64_t start, int64_t end) {
    nvr::store::FileRow f;
    f.camera_id = camera;
    f.stream = stream;
    f.path = "x" + std::to_string(start) + "_" + std::to_string(stream) + camera.substr(0, 4);
    f.start_us = start;
    f.end_us = end;
    f.state = "closed";
    nvr::store::SegmentRow s;
    s.camera_id = camera;
    s.stream = stream;
    s.file_id = env.index->createFile(f);
    s.start_us = start;
    s.end_us = end;
    s.length = 1;
    s.frames = 1;
    env.index->addSegment(s);
  };
  addSeg(cam, 0, 1'000'000, 5'000'000);
  addSeg(cam, 0, 5'000'000, 9'000'000);
  addSeg(cam, 1, 9'000'000, 99'000'000);
  addSeg(nvr::Uuid::generate().str(), 0, 9'000'000, 77'000'000);
  r = cli.Get("/api/v1/cameras/" + cam + "/diagnostics", h);
  ASSERT_TRUE(r);
  EXPECT_EQ(json::parse(r->body)["channels"]["record"]["last_segment_us"], 9'000'000);
  auto nf = cli.Get("/api/v1/cameras/" + nvr::Uuid::generate().str() + "/diagnostics", h);
  ASSERT_TRUE(nf);
  EXPECT_EQ(nf->status, 404);
  auto unauth = cli.Get("/api/v1/cameras/" + cam + "/diagnostics");
  ASSERT_TRUE(unauth);
  EXPECT_EQ(unauth->status, 401);
  api.stop();
}

// PRD R18.4 · S7-06 — 진단 응답에 그 카메라의 서버 내부 지연 분포(server_latency)를 싣는다. 값은 Media 가 준다(훅).
TEST(Ingest, DiagnosticsRouteCarriesServerLatency) {
  Env env;
  const auto cam = env.addCamera("rtsp://127.0.0.1:1/main", "rtsp://127.0.0.1:1/sub");
  nvr::server::auth::AuthService auth(*env.nvrdb, nvr::server::auth::AuthOptions{1000});
  auth.bootstrapAdmin("Adm1n!pass");
  nvr::server::api::ApiServer api(auth);
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), IngestOptions{});
  std::string asked;
  nvr::server::ingest::registerRoutes(
      api, mgr,
      [&asked](const std::string& id) {
        asked = id;
        return json{{"count", 3}, {"p50_us", 1000}, {"p95_us", 2000}, {"p99_us", 3000}, {"max_us", 4000}};
      },
      [](const std::string&) { return json{{"warm", {{"count", 5}}}, {"cold", {{"count", 1}}}}; });
  ASSERT_TRUE(api.start("127.0.0.1", nvr::test::allocatePort()));
  auto token = auth.login("admin", "Adm1n!pass", "127.0.0.1", nullptr);
  ASSERT_TRUE(token);
  httplib::Client cli("127.0.0.1", api.port());
  httplib::Headers h{{"Authorization", "Bearer " + token->first}};
  auto r = cli.Get("/api/v1/cameras/" + cam + "/diagnostics", h);
  ASSERT_TRUE(r);
  ASSERT_EQ(r->status, 200);
  auto j = json::parse(r->body);
  EXPECT_EQ(asked, cam);
  EXPECT_EQ(j["server_latency"]["count"], 3);
  EXPECT_EQ(j["server_latency"]["p95_us"], 2000);
  EXPECT_EQ(j["server_latency"]["max_us"], 4000);
  EXPECT_EQ(j["server_live_start"]["warm"]["count"], 5);  // 라이브 시작 표본(S7 둘째 장)
  EXPECT_EQ(j["server_live_start"]["cold"]["count"], 1);
  EXPECT_EQ(j["channels"]["record"]["state"], "idle");
  // 없는 카메라는 여전히 404(지연 훅을 부르지 않는다)
  asked.clear();
  auto nf = cli.Get("/api/v1/cameras/" + nvr::Uuid::generate().str() + "/diagnostics", h);
  ASSERT_TRUE(nf);
  EXPECT_EQ(nf->status, 404);
  EXPECT_TRUE(asked.empty());
  api.stop();
}

namespace {
// 요청마다 Digest 401 로 답하고 받은 요청이 Authorization 을 실었는지 센다(자격 증명이 나갔는지 보는 가짜 RTSP 서버).
class AuthCountingRtsp {
 public:
  AuthCountingRtsp() : acc_(io_, {asio::ip::make_address_v4("127.0.0.1"), 0}) {
    accept();
    thread_ = std::thread([this] { io_.run(); });
  }
  ~AuthCountingRtsp() {
    io_.stop();
    thread_.join();
  }
  std::string url() const { return "rtsp://127.0.0.1:" + std::to_string(acc_.local_endpoint().port()) + "/main"; }
  int requests() const { return requests_; }
  int withAuth() const { return with_auth_; }

 private:
  struct Conn {
    explicit Conn(asio::io_context& io) : sock(io) {}
    asio::ip::tcp::socket sock;
    asio::streambuf buf;
  };
  void accept() {
    auto c = std::make_shared<Conn>(io_);
    acc_.async_accept(c->sock, [this, c](std::error_code e) {
      if (e) return;
      read(c);
      accept();
    });
  }
  void read(std::shared_ptr<Conn> c) {
    asio::async_read_until(c->sock, c->buf, "\r\n\r\n", [this, c](std::error_code e, size_t n) {
      if (e) return;
      std::string req(asio::buffers_begin(c->buf.data()), asio::buffers_begin(c->buf.data()) + n);
      c->buf.consume(n);
      ++requests_;
      if (req.find("\nAuthorization:") != std::string::npos) ++with_auth_;
      std::string cseq = "1";
      if (auto p = req.find("CSeq:"); p != std::string::npos) cseq = req.substr(p + 5, req.find('\r', p) - p - 5);
      auto reply = std::make_shared<std::string>("RTSP/1.0 401 Unauthorized\r\nCSeq:" + cseq +
                                                 "\r\nWWW-Authenticate: Digest realm=\"t\", nonce=\"n1\"\r\n\r\n");
      asio::async_write(c->sock, asio::buffer(*reply), [this, c, reply](std::error_code e, size_t) {
        if (!e) read(c);
      });
    });
  }
  asio::io_context io_;
  asio::ip::tcp::acceptor acc_;
  std::atomic<int> requests_{0}, with_auth_{0};
  std::thread thread_;
};
}  // namespace

// P3a(R15 ③): 자격 증명을 보내는 연결 시도 앞마다 장치 대조(pre_connect_check)를 io 스레드 밖에서 부르고, 거부하면 그 시도는
// 카메라에 아무것도 보내지 않는다. 통과하면 자격 증명을 실어 붙는다.
TEST(Ingest, PreConnectCheckGatesEveryCredentialedAttempt) {
  AuthCountingRtsp cam_srv;
  Env env;
  const auto cam = env.addCamera(cam_srv.url(), cam_srv.url(), [](nvr::dto::Camera& c) { c.username = "viewer"; });
  std::atomic<bool> allow{false};
  std::atomic<int> checks{0};
  IngestOptions o{nullptr, 1, {}};
  o.backoff_scale = 0.01;
  o.pre_connect_check = [&](const std::string& id) {
    EXPECT_EQ(id, cam);
    ++checks;
    return allow.load();
  };
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), o);
  mgr.setRecordingAllowed(true);
  mgr.start();
  ASSERT_TRUE(waitUntil([&] { return checks >= 2; }, 20s));  // 거부 뒤에도 다음 시도에서 다시 묻는다
  EXPECT_EQ(cam_srv.requests(), 0);  // 거부한 시도는 연결조차 하지 않는다 — 자격 증명 0 바이트

  allow = true;
  ASSERT_TRUE(waitUntil([&] { return cam_srv.withAuth() >= 1; }, 30s)) << channel(mgr, cam, "record").dump(1);
  mgr.stop();
}

// 리뷰 ed99 A2: 대조가 던져도(감사 · sqlite 오류) 수집 스레드가 프로세스를 끝내지 않고 그 시도는 자격 증명 없이 멈춘다.
TEST(Ingest, PreConnectCheckExceptionWithholdsCredentials) {
  AuthCountingRtsp cam_srv;
  Env env;
  env.addCamera(cam_srv.url(), cam_srv.url(), [](nvr::dto::Camera& c) { c.username = "viewer"; });
  std::atomic<int> checks{0};
  IngestOptions o{nullptr, 1, {}};
  o.backoff_scale = 0.01;
  o.pre_connect_check = [&](const std::string&) -> bool {
    ++checks;
    throw std::runtime_error("audit.db: 쓰기 실패");
  };
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), o);
  mgr.setRecordingAllowed(true);
  mgr.start();
  ASSERT_TRUE(waitUntil([&] { return checks >= 2; }, 20s));
  EXPECT_EQ(cam_srv.withAuth(), 0);
  EXPECT_EQ(cam_srv.requests(), 0);
  mgr.stop();
}

// H5-1(PRD R7.3 · R7.5 make-before-break): Active 에서 내려간 노드는 녹화하던 카메라를 새 Active 하트비트 recording_digest 에서
// 녹화 중임을 본 뒤 겹침(overlap) 만큼 더 녹화하고 멈춘다. 새 Active 를 볼 수 없으면 계속 녹화한다.
TEST(RecordingHandover, KeepsUntilActiveConfirmsThenStopsAfterOverlap) {
  using S = std::set<std::string>;
  RecordingHandover h(30'000'000);
  h.begin(S{"c1", "c2"});
  EXPECT_EQ(h.keep(), (S{"c1", "c2"}));
  EXPECT_EQ(h.tick(std::nullopt, 60'000'000), (S{"c1", "c2"}));  // 새 Active 가 보이지 않는다 — 계속
  EXPECT_EQ(h.tick(S{"c1"}, 61'000'000), (S{"c1", "c2"}));       // c1 확인 — 여기서부터 30초 겹침
  EXPECT_EQ(h.tick(S{"c1"}, 90'999'999), (S{"c1", "c2"}));
  EXPECT_EQ(h.tick(S{"c1"}, 91'000'000), (S{"c2"}));             // c1 은 멈추고 확인 못 한 c2 는 계속
  EXPECT_EQ(h.tick(S{"c1", "c2"}, 92'000'000), (S{"c2"}));       // 멈춘 c1 은 다시 들어오지 않는다
  EXPECT_EQ(h.tick(S{"c1", "c2"}, 122'000'000), S{});
}

// H5-4(PRD R7.5 예외): 새 Active 가 넘겨주기 카메라의 녹화가 세션 한도로 막혔다고(하트비트 record_blocked) 두 번 연속 알리면
// 옛 노드는 그 카메라를 넘겨줄 목록에서 빼(녹화를 멈춰 세션을 돌려줌) 양보 감사 detail 을 돌려준다. 같은 하트비트를 두 번 세지
// 않고, 한 번이라도 빠지면 처음부터 센다. 막히지 않은 카메라는 그대로 make-before-break.
TEST(RecordingHandover, YieldsOnlyAfterTwoConsecutiveBlockedHeartbeats) {
  using S = std::set<std::string>;
  RecordingHandover h(30'000'000);
  h.begin(S{"c1", "c2"});
  EXPECT_TRUE(h.yieldBlocked(S{"c1"}, 1).empty());
  EXPECT_TRUE(h.yieldBlocked(S{"c1"}, 1).empty());  // 같은 하트비트 — 한 번만 센다
  EXPECT_TRUE(h.yieldBlocked(S{}, 2).empty());      // 끊겼다 — 처음부터
  EXPECT_TRUE(h.yieldBlocked(S{"c1"}, 3).empty());
  EXPECT_TRUE(h.yieldBlocked(std::nullopt, 4).empty());  // 새 Active 가 보이지 않음 — 처음부터
  EXPECT_TRUE(h.yieldBlocked(S{"c1"}, 5).empty());
  const auto y = h.yieldBlocked(S{"c1"}, 6);
  ASSERT_EQ(y.size(), 1u);
  EXPECT_EQ(y[0]["camera"], "c1");
  EXPECT_EQ(y[0]["reason"], "session_limit");
  EXPECT_EQ(h.keep(), S{"c2"});                          // c1 만 양보, c2 는 그대로 넘겨주기
  EXPECT_TRUE(h.yieldBlocked(S{"c1"}, 7).empty());       // 양보한 카메라는 다시 내지 않는다
  EXPECT_EQ(h.tick(S{"c2"}, 1'000'000), S{"c2"});        // c2 는 make-before-break 그대로(겹침 30초)
  EXPECT_EQ(h.tick(S{"c2"}, 31'000'000), S{});
}

// 확인이 끊기면(새 Active digest 에서 빠지거나 새 Active 가 보이지 않음) 겹침을 처음부터 다시 센다.
TEST(RecordingHandover, LostConfirmationRestartsOverlap) {
  using S = std::set<std::string>;
  RecordingHandover h(30'000'000);
  h.begin(S{"c1"});
  EXPECT_EQ(h.tick(S{"c1"}, 1'000'000), S{"c1"});
  EXPECT_EQ(h.tick(S{}, 20'000'000), S{"c1"});
  EXPECT_EQ(h.tick(std::nullopt, 40'000'000), S{"c1"});
  EXPECT_EQ(h.tick(S{"c1"}, 41'000'000), S{"c1"});
  EXPECT_EQ(h.tick(S{"c1"}, 70'999'999), S{"c1"});  // 1초에 본 것은 세지 않는다
  EXPECT_EQ(h.tick(S{"c1"}, 71'000'000), S{});
}

// 다시 내려가면(넘겨주는 중 또 begin) 더하고, 녹화가 다시 허락되면(clear) 넘겨줄 것이 없다.
TEST(RecordingHandover, BeginMergesAndClearDrops) {
  using S = std::set<std::string>;
  RecordingHandover h(30'000'000);
  h.begin(S{"c1"});
  h.begin(S{"c2"});
  EXPECT_EQ(h.keep(), (S{"c1", "c2"}));
  h.clear();
  EXPECT_EQ(h.tick(std::nullopt, 1'000'000), S{});
}

// 세션 관리자: 녹화가 허락되지 않아도(Standby) 넘겨주는 카메라(setRecordingKeep)는 녹화 채널을 계속 연다 — 위치 표 reason
// handover. 목록에서 빼면 닫는다. 카메라는 닿지 않는 주소라 채널이 열렸는지(idle 아님)만 본다.
TEST(Ingest, StandbyKeepsHandoverCamerasUntilReleased) {
  Env env;
  const auto kept = env.addCamera("rtsp://127.0.0.1:1/hk", "rtsp://127.0.0.1:1/hks");
  const auto other = env.addCamera("rtsp://127.0.0.1:1/ho", "rtsp://127.0.0.1:1/hos");
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), IngestOptions{nullptr, 1, {}});
  mgr.setRecordingAllowed(true);
  mgr.start();
  ASSERT_TRUE(waitUntil([&] { return channel(mgr, kept, "record")["state"] != "idle" && channel(mgr, other, "record")["state"] != "idle"; }, 10s));
  mgr.setRecordingKeep({kept});  // 내려가기 전에 넘겨줄 카메라를 정한다
  mgr.setRecordingAllowed(false);
  ASSERT_TRUE(waitUntil([&] { return channel(mgr, other, "record")["state"] == "idle"; }, 10s));
  EXPECT_NE(channel(mgr, kept, "record")["state"], "idle");
  using V = std::vector<std::pair<std::string, std::string>>;
  EXPECT_EQ(mgr.recordingCameras(), (V{{kept, "handover"}}));
  mgr.setRecordingKeep({});
  EXPECT_TRUE(waitUntil([&] { return channel(mgr, kept, "record")["state"] == "idle"; }, 10s));
  EXPECT_TRUE(mgr.recordingCameras().empty());
  mgr.stop();
}

// 하트비트 recording_digest 의 원본: 녹화 채널이 실제로 받고 있는(STREAMING) 카메라만 — 열려 있지만 받지 못하는 카메라는 넣지 않는다.
TEST(Ingest, RecordingDigestListsStreamingRecordChannelsOnly) {
  nvr::test::TestCamera tc(nvr::test::TestCameraOptions{});
  Env env;
  const auto cam = env.addCamera(tc.mainUrl(), tc.subUrl());
  const auto dead = env.addCamera("rtsp://127.0.0.1:1/dm", "rtsp://127.0.0.1:1/ds");
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), IngestOptions{nullptr, 1, {}});
  EXPECT_TRUE(mgr.recordingDigest().empty());
  mgr.setRecordingAllowed(true);
  mgr.start();
  ASSERT_TRUE(waitUntil([&] { return mgr.recordingDigest() == std::set<std::string>{cam}; }, 45s)) << channel(mgr, cam, "record").dump();
  EXPECT_NE(channel(mgr, dead, "record")["state"], "idle");
  mgr.stop();
}

// H5-2(PRD R7.6 「실제 공백은 카메라마다 잰다」): 새 Active 는 옛 Active 가 녹화하던 카메라(그 노드 하트비트 digest 에서 마지막으로
// 본 시각)가 자기 digest 에 처음 나타날 때 공백을 잰다 — 모두 재면 감사 cluster.failover detail 을 한 번 낸다.
TEST(RecordingGapMeter, FailoverGapIsFirstOwnRecordingMinusOldLastSeen) {
  using S = std::set<std::string>;
  const std::map<std::string, int64_t> old{{"c1", 95'000'000}, {"c2", 94'000'000}, {"gone", 10'000'000}};
  RecordingGapMeter g;
  g.begin("failover", "node-a", 2, 100'000'000);
  EXPECT_TRUE(g.active());
  EXPECT_EQ(g.from(), "node-a");
  EXPECT_EQ(g.tick(S{}, old, 101'000'000), std::nullopt);
  EXPECT_EQ(g.tick(S{"c1"}, old, 103'000'000), std::nullopt);  // c2 는 아직
  const auto d = g.tick(S{"c1", "c2"}, old, 104'000'000);
  ASSERT_TRUE(d.has_value());
  EXPECT_EQ((*d)["reason"], "failover");
  EXPECT_EQ((*d)["from"], "node-a");
  EXPECT_EQ((*d)["epoch"], 2);
  EXPECT_EQ((*d)["gaps"], (json{{"c1", 8000}, {"c2", 10000}}));  // 오래전에 본 카메라(gone)는 옛 Active 의 녹화가 아니다
  EXPECT_EQ((*d)["unmeasured"], json::array());
  EXPECT_EQ((*d)["max_gap_ms"], 10000);
  EXPECT_FALSE(g.active());
  EXPECT_EQ(g.tick(S{"c1", "c2"}, old, 105'000'000), std::nullopt);  // 한 번만
}

// 수동 전환(make-before-break): 새 노드가 녹화를 시작할 때 옛 노드가 아직 녹화 중으로 보이면 공백 0.
TEST(RecordingGapMeter, SwitchoverOverlapIsZero) {
  RecordingGapMeter g;
  g.begin("switchover", "node-a", 3, 100'000'000);
  const auto d = g.tick({"c1"}, {{"c1", 100'500'000}}, 101'000'000);
  ASSERT_TRUE(d.has_value());
  EXPECT_EQ((*d)["gaps"], (json{{"c1", 0}}));
  EXPECT_EQ((*d)["reason"], "switchover");
}

// 새 노드가 끝내 녹화하지 못한 카메라(세션 한도 등)는 시간이 지나면 unmeasured 로 낸다. 옛 Active 가 녹화하던 카메라가
// 없으면 곧바로 빈 공백으로 낸다.
TEST(RecordingGapMeter, TimeoutReportsUnmeasuredAndEmptyIsImmediate) {
  using S = std::set<std::string>;
  const std::map<std::string, int64_t> old{{"c1", 99'000'000}, {"c2", 99'000'000}};
  RecordingGapMeter g;
  g.begin("failover", "node-a", 2, 100'000'000);
  EXPECT_EQ(g.tick(S{"c1"}, old, 102'000'000), std::nullopt);
  EXPECT_EQ(g.tick(S{"c1"}, old, 159'999'999), std::nullopt);
  const auto d = g.tick(S{"c1"}, old, 160'000'000);
  ASSERT_TRUE(d.has_value());
  EXPECT_EQ((*d)["gaps"], (json{{"c1", 3000}}));
  EXPECT_EQ((*d)["unmeasured"], json::array({"c2"}));
  RecordingGapMeter e;
  e.begin("failover", "node-a", 2, 100'000'000);
  const auto de = e.tick(S{}, {}, 100'500'000);
  ASSERT_TRUE(de.has_value());
  EXPECT_EQ((*de)["gaps"], json::object());
  EXPECT_FALSE(g.active());
}

// SSE cluster 전환 이벤트의 max_gap_ms(ui 배너 「녹화 공백 최대 n초」): 잰 카메라가 있으면 그 최대(ms), 하나도 못 쟀으면 null.
TEST(RecordingGapMeter, SseMaxGapIsNullWhenNothingMeasured) {
  RecordingGapMeter g;
  g.begin("failover", "node-a", 2, 100'000'000);
  const auto d = g.tick({"c1"}, {{"c1", 92'000'000}, {"c2", 92'000'000}}, 160'000'000);  // c2 는 끝내 못 잼
  ASSERT_TRUE(d.has_value());
  EXPECT_EQ(nvr::server::ingest::sseMaxGapMs(*d), json(68000));
  RecordingGapMeter n;
  n.begin("failover", "node-a", 2, 100'000'000);
  const auto dn = n.tick({}, {{"c1", 99'000'000}}, 160'000'000);
  ASSERT_TRUE(dn.has_value());
  EXPECT_TRUE(nvr::server::ingest::sseMaxGapMs(*dn).is_null());
}
