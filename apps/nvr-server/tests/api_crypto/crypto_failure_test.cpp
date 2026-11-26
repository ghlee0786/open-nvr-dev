// 암호 모듈 실패 주입(kcrypto_testhooks) → 수동 재시험이 ERROR 로 보냄 → REST 가 503 crypto_error{state} · 녹화 정지 →
// 서버의 자동 재초기화(CryptoRecovery, PRD R1.2 · R15 — 30초 뒤 kc_init 한 번) → 관리 REST · DEK 발급 · 녹화가 돌아온다.
//
// ERROR 에서는 토큰 해시(kc_sha256) · 재인증(kc_pbkdf2)부터 거부되어 POST /system/crypto/reinit(R12.5)은 인증 단계를 지나지
// 못한다 — 자동 시도가 실패한 뒤의 관리자 복귀 경로는 아직 없다(이 시험은 그 응답을 기대값으로 두지 않는다).
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>
#include <kcrypto/kcrypto_test.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <vector>

#include "api/api_server.h"
#include "api/core_routes.h"
#include "app/crypto_recovery.h"
#include "app/crypto_reinit_command.h"
#include "db/repos.h"
#include "nvrcore/uuid.h"
#include "nvrstore/keys.h"
#include "record/recorder.h"
#include "support/test_support.h"

#include "../record/record_env.h"

using namespace nvr::server;
using nlohmann::json;

namespace {

constexpr const char* kAdminPw = "Adm1n!pass";

class MemoryKwk : public nvr::store::IKwkProvider {
 public:
  std::string name() const override { return "systemd-creds"; }
  kcrypto::SecretBytes create(const nvr::store::KwkScope&, std::string& kdf) override {
    kdf.clear();
    kc_random(kwk_.data(), kwk_.size());
    return kcrypto::SecretBytes(kwk_.data(), kwk_.size());
  }
  kcrypto::SecretBytes load(const nvr::store::KwkScope&, const std::string&) override {
    return kcrypto::SecretBytes(kwk_.data(), kwk_.size());
  }
  void destroy(const nvr::store::KwkScope&) override {}

 private:
  std::vector<uint8_t> kwk_ = std::vector<uint8_t>(32);
};

class CryptoFailureTest : public ::testing::Test {
 protected:
  void SetUp() override {
    kc_test_inject_failure(KC_INJECT_NONE);
    ASSERT_EQ(kc_init(), KC_OK);
    db_ = db::Database::open(dir_.path() / "nvr.db");
    auth::AuthOptions opts;
    opts.password_iterations = 1000;
    opts.background = false;
    auth_ = std::make_unique<auth::AuthService>(*db_, opts);
    perms_ = std::make_unique<auth::PermissionEvaluator>(*db_);
    auth::AuditOptions ao;
    ao.node_id = "node-a";
    ao.background = false;
    audit_ = auth::AuditLog::open(dir_.path() / "audit.db", std::vector<uint8_t>(32, 0x42), ao);
    auth_->bootstrapAdmin(kAdminPw);
    keys_ = nvr::store::KeyStore::open(dir_.path() / "data", kwk_, nvr::Uuid::generate().str());
    ctx_.db = db_.get();
    ctx_.auth = auth_.get();
    ctx_.perms = perms_.get();
    ctx_.audit = audit_.get();
    ctx_.keys = keys_.get();
    api_ = std::make_unique<api::ApiServer>(*auth_);
    api::registerCoreRoutes(*api_, ctx_);
    ASSERT_TRUE(api_->start("127.0.0.1", nvr::test::allocatePort()));
    std::string err;
    auto r = auth_->login("admin", kAdminPw, "127.0.0.1", &err);
    ASSERT_TRUE(r) << err;
    admin_ = r->first;
  }
  void TearDown() override {
    if (api_) api_->stop();
    kc_test_inject_failure(KC_INJECT_NONE);
    kc_init();  // 다음 시험이 APPROVED 에서 시작하게
  }

  std::pair<int, json> call(const std::string& method, const std::string& path, const json& body = nullptr) {
    httplib::Client cli("127.0.0.1", api_->port());
    cli.set_read_timeout(60);
    httplib::Headers h{{"Authorization", "Bearer " + admin_}};
    const std::string b = body.is_null() ? "" : body.dump();
    auto r = method == "GET" ? cli.Get(path, h) : cli.Post(path, h, b, "application/json");
    if (!r) return {0, nullptr};
    return {r->status, json::parse(r->body, nullptr, false)};
  }

  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::AuthService> auth_;
  std::unique_ptr<auth::PermissionEvaluator> perms_;
  std::unique_ptr<auth::AuditLog> audit_;
  MemoryKwk kwk_;
  std::unique_ptr<nvr::store::KeyStore> keys_;
  api::RouteContext ctx_;
  std::unique_ptr<api::ApiServer> api_;
  std::string admin_;
};

}  // namespace

TEST_F(CryptoFailureTest, InjectedSelftestFailureStopsUntilAutomaticReinit) {
  auto [st, c] = call("GET", "/api/v1/system/crypto");
  ASSERT_EQ(st, 200) << c.dump();
  const int64_t since = c["since_us"];

  // 수동 재시험의 KAT 를 틀리게 — 200 {ok:false} 이고 모듈은 ERROR
  kc_test_inject_failure(KC_INJECT_SELFTEST_KAT);
  std::tie(st, c) = call("POST", "/api/v1/system/crypto/selftest", {{"password", kAdminPw}});
  ASSERT_EQ(st, 200) << c.dump();
  EXPECT_FALSE(c["ok"].get<bool>());
  EXPECT_EQ(c["tests"].size(), 15u);
  ASSERT_EQ(kc_get_state(), KC_STATE_ERROR);

  // ERROR 동안: 관리 REST 는 503 crypto_error{state:ERROR}, 녹화가 쓸 DEK 도 만들 수 없다
  for (const auto& [m, path] : std::vector<std::pair<std::string, std::string>>{
           {"GET", "/api/v1/system/crypto"}, {"POST", "/api/v1/keys/backup"}}) {
    std::tie(st, c) = call(m, path, {{"password", kAdminPw}, {"reason", "복구"}});
    EXPECT_EQ(st, 503) << path << " " << c.dump();
    EXPECT_EQ(c["error"]["code"], "crypto_error") << path;
    EXPECT_EQ(c["error"]["details"]["state"], "ERROR") << path;
  }
  nvr::store::KeyRing ring(*keys_);
  EXPECT_ANY_THROW(ring.getOrCreate(nvr::store::DekScope::Rec, "cam-1", "20261027", 1));

  // 재초기화가 실패하는 동안은 ERROR 그대로
  EXPECT_NE(kc_init(), KC_OK);
  EXPECT_EQ(kc_get_state(), KC_STATE_ERROR);

  // 원인이 사라지면 서버의 자동 재초기화 한 번으로 APPROVED → REST · DEK 발급이 돌아온다(시험은 30초를 줄인다)
  kc_test_inject_failure(KC_INJECT_NONE);
  app::CryptoRecovery::Options ro;
  ro.delay = std::chrono::milliseconds(100);
  ro.poll = std::chrono::milliseconds(10);
  std::atomic<int> attempts{0};
  app::CryptoRecovery recovery(ro, {{}, [&](bool ok) { attempts += ok ? 1 : 100; }});
  recovery.start();
  ASSERT_TRUE(nvr::test::waitUntil([&] { return attempts > 0; }, std::chrono::seconds(30)));
  recovery.stop();
  EXPECT_EQ(attempts, 1);
  std::tie(st, c) = call("GET", "/api/v1/system/crypto");
  ASSERT_EQ(st, 200) << c.dump();
  EXPECT_EQ(c["state"], "APPROVED");
  EXPECT_GT(c["since_us"].get<int64_t>(), since);
  EXPECT_TRUE(c["selftest"]["ok"].get<bool>());
  std::tie(st, c) = call("POST", "/api/v1/system/crypto/reinit", {{"password", kAdminPw}, {"reason", "복구"}});
  EXPECT_EQ(st, 409);
  EXPECT_EQ(c["error"]["code"], "conflict");
  const auto dek = ring.getOrCreate(nvr::store::DekScope::Rec, "cam-1", "20261027", 1);
  EXPECT_TRUE(ring.byId(dek.key_id));
  std::tie(st, c) = call("POST", "/api/v1/keys/backup", {{"password", kAdminPw}});
  EXPECT_EQ(st, 200) << c.dump();
}

// 녹화: ERROR 동안 새 프레임을 쓰지 않고(평문 0), 자동 재초기화 뒤 다음 IDR 부터 새 파일로 이어 간다(PRD R1.2 · R15).
TEST_F(CryptoFailureTest, RecordingStopsInErrorAndResumesAfterAutomaticReinit) {
  using namespace rectest;
  constexpr int64_t kSec = 1'000'000;
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  record::Recorder rec(*env.nvrdb, *env.index, *env.keys, record::RecorderOptions{{env.vol}, nvr::Uuid::generate()});
  rec.start();
  rec.onStreamInfo(cam, 0, h264Params());
  // 큐에 넣은 프레임 — 쓰기 스레드가 처리하고 놓으면 풀린다(녹화기는 비동기다).
  std::vector<std::weak_ptr<nvr::Frame>> fed;
  auto feed = [&](int64_t from, int seconds) {
    for (int i = 0; i < seconds * 30; ++i) {
      auto f = h264Frame(from + i * kSec / 30, i % 30 == 0);
      fed.push_back(f);
      rec.onFrame(cam, 0, std::move(f));
    }
  };
  auto processed = [&] {
    return waitUntil([&] { return std::all_of(fed.begin(), fed.end(), [](const auto& w) { return w.expired(); }); },
                     std::chrono::seconds(10));
  };
  auto segments = [&] { return env.index->segments(cam, 0, 0, INT64_MAX); };
  const int64_t t0 = pastStartUs(120 * kSec, 60 * kSec);
  feed(t0, 6);
  ASSERT_TRUE(waitUntil([&] { return segments().size() >= 1; }, std::chrono::seconds(10)));

  kc_test_inject_failure(KC_INJECT_SELFTEST_KAT);
  EXPECT_NE(kc_selftest(), KC_OK);
  ASSERT_EQ(kc_get_state(), KC_STATE_ERROR);
  feed(t0 + 10 * kSec, 6);
  // 쓰던 파일은 손상으로 닫히고, 그 뒤의 프레임은 어디에도 쓰이지 않는다(머리만 남은 파일은 있을 수 있다 — 프레임은 없다).
  ASSERT_TRUE(waitUntil([&] { return env.index->files().at(0).state == "damaged"; }, std::chrono::seconds(10)));
  const size_t before_segments = segments().size();
  const auto first_size = fs::file_size(fromUtf8(env.index->files().at(0).path));
  feed(t0 + 20 * kSec, 6);
  ASSERT_TRUE(processed());  // ERROR 동안의 프레임을 모두 처리한 뒤에 복귀시킨다

  kc_test_inject_failure(KC_INJECT_NONE);
  app::CryptoRecovery::Options ro;
  ro.delay = std::chrono::milliseconds(100);
  ro.poll = std::chrono::milliseconds(10);
  app::CryptoRecovery recovery(ro, {});
  recovery.start();
  ASSERT_TRUE(waitUntil([] { return kc_get_state() == KC_STATE_APPROVED; }, std::chrono::seconds(30)));
  feed(t0 + 30 * kSec, 10);
  rec.stop();

  const auto files = env.index->files();
  const auto& last = files.back();
  EXPECT_EQ(last.state, "closed");
  EXPECT_GE(last.start_us, t0 + 30 * kSec);
  verifyFile(env, last);
  EXPECT_GT(segments().size(), before_segments);
  // ERROR 동안의 프레임은 어느 파일에도 없다 — 첫 파일은 그대로이고, 사이에 생긴 파일은 머리뿐이다.
  EXPECT_EQ(fs::file_size(fromUtf8(files.front().path)), first_size);
  for (size_t i = 1; i + 1 < files.size(); ++i) {
    const auto path = fromUtf8(files[i].path);
    if (fs::exists(path)) EXPECT_LE(fs::file_size(path), store::kFileHeaderSize) << path;
  }
  for (const auto& s : segments()) EXPECT_TRUE(s.start_us < t0 + 10 * kSec || s.start_us >= t0 + 30 * kSec) << s.start_us;
}

// 로컬 콘솔 재초기화(결정 I): REST 재인증을 쓸 수 없는 ERROR 에서 nvr.db 로컬 값에 남긴 요청을 서버 감시가 1초 주기로 보고
// 바로 kc_init() — 자동 30초를 기다리지 않는다. 결과는 nvr.db 로컬 값에 남아 명령이 읽는다. 한 번 꺼낸 요청은 다시 처리하지 않는다.
TEST_F(CryptoFailureTest, ConsoleReinitRequestRecoversWithinASecondPoll) {
  kc_test_inject_failure(KC_INJECT_SELFTEST_KAT);
  EXPECT_NE(kc_selftest(), KC_OK);
  ASSERT_EQ(kc_get_state(), KC_STATE_ERROR);
  kc_test_inject_failure(KC_INJECT_NONE);

  app::CryptoRecovery::Options ro;  // 자동 재초기화는 30초 — 이 시험에서는 오지 않는다
  ro.take_request = [this] { return app::takeReinitRequest(*db_); };
  std::vector<std::string> results;
  std::mutex mu;
  app::CryptoRecovery recovery(ro, {nullptr, nullptr, [&](const std::string& r, const json& req) {
                                      app::writeReinitResult(*db_, {{"requested_us", req.value("requested_us", int64_t{0})},
                                                                    {"result", r}});
                                      std::lock_guard lk(mu);
                                      results.push_back(r);
                                    }});
  recovery.start();
  const auto t0 = std::chrono::steady_clock::now();
  app::writeReinitRequest(*db_, {{"reason", "콘솔 복구"}, {"requested_us", 7}, {"os_user", "op"}});
  ASSERT_TRUE(nvr::test::waitUntil([] { return kc_get_state() == KC_STATE_APPROVED; }, std::chrono::seconds(10)));
  EXPECT_LT(std::chrono::steady_clock::now() - t0, std::chrono::seconds(5));  // 30초 자동이 아니다
  ASSERT_TRUE(nvr::test::waitUntil([&] { return !db_->localGet(app::kReinitResultKey).empty(); }, std::chrono::seconds(5)));
  const auto res = json::parse(db_->localGet(app::kReinitResultKey));
  EXPECT_EQ(res["requested_us"], 7);
  EXPECT_EQ(res["result"], "ok");
  EXPECT_EQ(db_->localGet(app::kReinitRequestKey), "");  // 꺼냈다
  EXPECT_FALSE(app::takeReinitRequest(*db_));
  recovery.stop();
  std::lock_guard lk(mu);
  EXPECT_EQ(results, std::vector<std::string>{"ok"});
}
