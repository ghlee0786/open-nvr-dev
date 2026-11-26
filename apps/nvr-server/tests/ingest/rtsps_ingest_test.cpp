// 카메라 구간 암호화(V10) 수집 시험 — RTSPS 시험 카메라(mediamtx + 시험 PKI 인증서)에서 녹화 경로가 돌고, tofu 가 지문을
// 저장하며, 저장 지문과 다른 인증서는 거부해 identity_state=mismatch · 감사 camera.identity_mismatch 를 남긴다.
// 인증 구성(certified)은 평문 rtsp:// 카메라에 연결하지 않는다.
#include <gtest/gtest.h>

#include <nvrtls/test_pki.h>

#include "../record/record_env.h"
#include "auth/audit_log.h"
#include "ingest/camera_session_manager.h"
#include "record/recorder.h"

using namespace rectest;
using namespace std::chrono_literals;
using nlohmann::json;
using nvr::server::ingest::CameraSessionManager;
using nvr::server::ingest::IngestOptions;
using nvr::server::record::Recorder;
using nvr::server::record::RecorderOptions;
namespace tpki = nvr::tls::testing;
namespace auth = nvr::server::auth;

namespace {

struct SpanSink : nvr::server::IFrameSink {
  std::mutex mu;
  std::vector<int64_t> ts;
  void onStreamInfo(const std::string&, int, const nvr::StreamParams&) override {}
  void onFrame(const std::string&, int stream, std::shared_ptr<const nvr::Frame> f) override {
    std::lock_guard lk(mu);
    if (stream == 0) ts.push_back(f->ts_us);
  }
  void onChannelDown(const std::string&, int) override {}
  double spanS() {
    std::lock_guard lk(mu);
    return ts.size() < 2 ? 0 : (ts.back() - ts.front()) / 1e6;
  }
};

json recordChannel(CameraSessionManager& m, const std::string& cam) { return m.diagnostics(cam)["channels"]["record"]; }

size_t countEvents(Env& env, const std::string& cam, const std::string& type) {
  store::EventIndex::Query q;
  q.cameras = {cam};
  q.types = {type};
  return env.index->events().search(q).first.size();
}

}  // namespace

TEST(IngestRtsps, RecordsOverTlsLearnsFingerprintAndRejectsChangedCertificate) {
  Env env;
  auto pki = tpki::makePki(env.tmp.path() / "pki");
  nvr::test::TestCameraOptions co;
  co.tls_cert = pki.server.cert;
  co.tls_key = pki.server.key;
  nvr::test::TestCamera tc(co);
  const auto cam = env.addCamera(tc.mainUrlTls(), tc.subUrlTls());
  auth::AuditOptions ao;
  ao.node_id = "node-t";
  ao.background = false;
  auto audit = auth::AuditLog::open(env.tmp.path() / "audit.db", std::vector<uint8_t>(32, 0x42), ao);

  {
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, nvr::Uuid::generate()});
    CameraSessionManager mgr(*env.nvrdb, env.index.get(), IngestOptions{nullptr, 1, {}});
    SpanSink sink;
    mgr.addSink(&rec, true);
    mgr.addSink(&sink);
    mgr.setAudit(audit.get());
    rec.start();
    mgr.setRecordingAllowed(true);
    mgr.start();
    ASSERT_TRUE(waitUntil([&] { return sink.spanS() >= 5; }, 60s)) << recordChannel(mgr, cam).dump(1);
    const json ch = recordChannel(mgr, cam);
    mgr.stop();
    rec.stop();
    // 단계에 TLS 가 있고 성공했다.
    bool tls_ok = false;
    for (const auto& s : ch["attempts"].back()["stages"]) tls_ok = tls_ok || (s["stage"] == "TLS" && s["ok"] == true);
    EXPECT_TRUE(tls_ok) << ch.dump(1);
    // 녹화 경로: 세그먼트가 남았다.
    EXPECT_FALSE(env.index->segments(cam, 0, 0, INT64_MAX).empty());
    // tofu 가 첫 연결 지문을 저장했다.
    auto c = db::CameraRepo(*env.nvrdb).get(cam);
    EXPECT_EQ(c->tls_trust, "tofu");
    EXPECT_EQ(c->tls_fingerprint.size(), 64u);
    EXPECT_EQ(c->identity_state, "ok");
  }

  // 저장 지문을 다른 값으로 바꾼다(카메라 인증서가 바뀐 것과 같다) → 거부 · mismatch · 감사 한 번.
  const std::string stored(64, 'a');
  db::CameraRepo(*env.nvrdb).updateFields(cam, {{"tls_fingerprint", stored}});
  {
    IngestOptions o{nullptr, 1, {}};
    o.backoff_scale = 0.001;  // identity 대기(5분)를 짧게
    CameraSessionManager mgr(*env.nvrdb, env.index.get(), o);
    SpanSink sink;
    mgr.addSink(&sink);
    mgr.setAudit(audit.get());
    mgr.setRecordingAllowed(true);
    mgr.start();
    ASSERT_TRUE(waitUntil([&] { return db::CameraRepo(*env.nvrdb).get(cam)->identity_state == "mismatch"; }, 30s))
        << recordChannel(mgr, cam).dump(1);
    // 몇 번 더 시도해도 감사는 한 번(상태가 바뀔 때만)
    ASSERT_TRUE(waitUntil([&] { return recordChannel(mgr, cam)["attempts"].size() >= 2; }, 30s));
    mgr.stop();
    EXPECT_EQ(sink.spanS(), 0);
    auth::AuditQuery q;
    q.action = "camera.identity_mismatch";
    auto rows = audit->list(q);
    ASSERT_EQ(rows.size(), 1u) << rows.dump(1);
    EXPECT_EQ(rows[0]["result"], "denied");
    EXPECT_EQ(countEvents(env, cam, "camera.identity_mismatch"), 1u);
    // 저장 지문은 그대로 둔다(관리자가 확인해 고친다).
    EXPECT_EQ(db::CameraRepo(*env.nvrdb).get(cam)->tls_fingerprint, stored);
  }
}

TEST(IngestRtsps, CertifiedDoesNotConnectToPlainRtsp) {
  Env env;
  const auto cam = env.addCamera("rtsp://127.0.0.1:1/main", "rtsp://127.0.0.1:1/sub");
  IngestOptions o{nullptr, 1, {}};
  o.certified = true;
  CameraSessionManager mgr(*env.nvrdb, env.index.get(), o);
  mgr.setRecordingAllowed(true);
  mgr.start();
  ASSERT_TRUE(waitUntil([&] { return !recordChannel(mgr, cam)["attempts"].empty() &&
                                     recordChannel(mgr, cam)["attempts"][0]["stages"].size() >= 2; }, 10s));
  const json a0 = recordChannel(mgr, cam)["attempts"][0];
  mgr.stop();
  EXPECT_EQ(a0["stages"][0]["stage"], "RESOLVE");
  EXPECT_FALSE(a0["stages"][0]["ok"].get<bool>());
  EXPECT_NE(a0["stages"][0]["detail"].get<std::string>().find("rtsps://"), std::string::npos) << a0.dump();
}
