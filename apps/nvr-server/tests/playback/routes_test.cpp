#include <gtest/gtest.h>

#include <chrono>
#include <set>
#include <kcrypto/kcrypto.h>

#include "api/api_server.h"
#include "db/repos.h"
#include "nvrcore/time.h"
#include "playback/routes.h"
#include "playback/synth.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;
using nvr::test::kSec;
namespace dto = nvr::dto;
namespace perm = nvr::perm;

namespace {

constexpr int64_t kHour = 3600 * kSec;
constexpr const char* kPw = "Watch1!pass";
const std::string kCamA = "aaaaaaaa-0000-4000-8000-000000000001";  // 지역 B(A 의 하위) — 상속으로 허용
const std::string kCamB = "aaaaaaaa-0000-4000-8000-000000000002";  // 지역 A — 카메라 규칙으로 PLAYBACK 거부
const std::string kCamC = "aaaaaaaa-0000-4000-8000-000000000003";  // 지역 C — 규칙 없음

struct Reply {
  int status = 0;
  json body;
  std::string code() const { return body.is_object() && body.contains("error") ? body["error"].value("code", "") : ""; }
};

// 관제 프로파일: 지역 A 하위 전체 LIVE|PLAYBACK|EVENT, 카메라 B 는 PLAYBACK 거부, 재생 2시간 제한
class PlaybackRoutesTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    db_ = db::Database::open(dir_.path() / "nvr.db");
    auth_ = std::make_unique<auth::AuthService>(*db_, auth::AuthOptions{1000});
    perms_ = std::make_unique<auth::PermissionEvaluator>(*db_);
    synth_ = std::make_unique<nvr::test::SynthStore>(dir_.path());

    auth_->bootstrapAdmin("Adm1n!pass");  // users 가 비었을 때만 만든다
    db::RegionRepo regions(*db_);
    regions.put({"A", "", "본관동", 0});
    regions.put({"B", "A", "정문", 0});
    regions.put({"C", "", "별관", 0});
    db::CameraRepo cams(*db_);
    for (auto [id, region] : {std::pair{kCamA, "B"}, std::pair{kCamB, "A"}, std::pair{kCamC, "C"}}) {
      dto::Camera c;
      c.id = id;
      c.name = id;
      c.host = "10.0.0.1";
      c.region_id = region;
      cams.put(c, std::nullopt);
    }
    dto::RoleProfile role;
    role.id = "role-watch";
    role.name = "관제";
    role.camera_rules = {{"region", "A", perm::LIVE | perm::PLAYBACK | perm::EVENT, 0}, {"camera", kCamB, 0, perm::PLAYBACK}};
    role.playback_limit_hours = 2;
    db::RoleRepo(*db_).put(role);
    dto::User u;
    u.id = "u-watch";
    u.username = "watcher";
    u.roles = {"role-watch"};
    db::UserRepo(*db_).put(u, auth_->hashPassword(kPw));
    watcher_ = login("watcher", kPw);
    admin_ = login("admin", "Adm1n!pass");

    // 카메라 A: 하한(지금 − 2시간)을 가운데 두고 3분, 그리고 하루 전 1분
    now_ = nvr::nowUs();
    rec_a_ = synth_->write(kCamA, now_ - 2 * kHour - 60 * kSec, 180);
    old_a_ = synth_->write(kCamA, now_ - 26 * kHour, 60);
    synth_->write(kCamB, now_ - kHour, 60);
    synth_->write(kCamC, now_ - kHour, 60);
    event("ev-a-old", kCamA, now_ - 2 * kHour - 30 * kSec);
    event("ev-a-new", kCamA, now_ - 2 * kHour + 30 * kSec);
    event("ev-b", kCamB, now_ - kHour + 10 * kSec);
    event("ev-c", kCamC, now_ - kHour + 10 * kSec);

    api_ = std::make_unique<api::ApiServer>(*auth_);
    // H4-3: 노드를 넘는 타임라인 — 녹화 위치 표 · 피어 span 은 시험이 정한다(기본은 비어 자기 노드만)
    peer_.self = "node-a";
    peer_.locations = [this](const std::string& cam, int64_t, int64_t) {
      return loc_cams_.count(cam) ? locations_ : decltype(locations_){};
    };
    peer_.fetch = [this](const std::string& node, const std::string&, int64_t, int64_t) -> std::optional<json> {
      fetched_.push_back(node);
      if (!peer_up_) return std::nullopt;
      return peer_spans_;
    };
    alarms_ = std::make_unique<api::AlarmStore>(*db_);
    playback::registerRoutes(*api_, synth_->index(), *perms_, &peer_, alarms_.get());
    ASSERT_TRUE(api_->start("127.0.0.1", nvr::test::allocatePort()));
  }
  void TearDown() override {
    if (api_) api_->stop();
  }

  std::string login(const std::string& user, const std::string& pw) {
    std::string err;
    auto r = auth_->login(user, pw, "127.0.0.1", &err);
    EXPECT_TRUE(r) << err;
    return r ? r->first : "";
  }

  void event(const std::string& id, const std::string& cam, int64_t ts) {
    dto::Event e;
    e.id = id;
    e.camera_id = cam;
    e.type = "motion";
    e.severity = 2;
    e.start_us = e.end_us = ts;
    e.source = "test";
    synth_->index().events().insert(e);
  }

  Reply call(const std::string& method, const std::string& path, const std::string& token, const json& body = nullptr) {
    httplib::Client cli("127.0.0.1", api_->port());
    cli.set_connection_timeout(5);
    cli.set_read_timeout(15);
    httplib::Headers h{{"Authorization", "Bearer " + token}};
    auto r = method == "GET" ? cli.Get(path, h) : cli.Post(path, h, body.is_null() ? "" : body.dump(), "application/json");
    Reply out;
    if (!r) return out;
    out.status = r->status;
    out.body = json::parse(r->body, nullptr, false);
    return out;
  }

  std::string timelinePath(const std::string& cams, int64_t from, int64_t to, int res_ms = 0) {
    return "/api/v1/recordings/timeline?cameras=" + cams + "&from=" + std::to_string(from) +
           "&to=" + std::to_string(to) + "&res_ms=" + std::to_string(res_ms);
  }

  static std::string month(int64_t us) {
    const auto d = nvr::dayOf(us);
    return d.substr(0, 4) + "-" + d.substr(4, 2);
  }
  static std::string dayKey(int64_t us) {
    const auto d = nvr::dayOf(us);
    return d.substr(0, 4) + "-" + d.substr(4, 2) + "-" + d.substr(6, 2);
  }

  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::AuthService> auth_;
  std::unique_ptr<auth::PermissionEvaluator> perms_;
  std::unique_ptr<nvr::test::SynthStore> synth_;
  std::unique_ptr<api::ApiServer> api_;
  std::unique_ptr<api::AlarmStore> alarms_;
  std::string watcher_, admin_;
  int64_t now_ = 0;
  nvr::test::SynthRecording rec_a_, old_a_;
  playback::PeerTimeline peer_;
  std::vector<std::tuple<std::string, int64_t, int64_t>> locations_;  // (node, from, to — -1 녹화 중)
  std::set<std::string> loc_cams_ = {kCamA};                          // locations_ 를 내는 카메라
  json peer_spans_ = json::array();
  bool peer_up_ = true;
  std::vector<std::string> fetched_;
};

}  // namespace

TEST_F(PlaybackRoutesTest, TimelineFiltersByPermissionAndTrimsToPlaybackLimit) {
  auto r = call("GET", timelinePath(kCamA + "," + kCamB + "," + kCamC, now_ - 30 * kHour, now_ + kHour), watcher_);
  ASSERT_EQ(r.status, 200) << r.body.dump();
  ASSERT_EQ(r.body["cameras"].size(), 1u);  // B 는 PLAYBACK 거부, C 는 규칙 없음
  const auto& a = r.body["cameras"][0];
  EXPECT_EQ(a["id"], kCamA);
  ASSERT_EQ(a["spans"].size(), 1u);  // 하루 전 녹화는 제한 이전이라 빠진다
  const int64_t s = a["spans"][0][0], e = a["spans"][0][1];
  EXPECT_GE(s, now_ - 2 * kHour);
  EXPECT_LT(s, now_ - 2 * kHour + 30 * kSec);
  EXPECT_EQ(e, rec_a_.end_us);
  EXPECT_EQ(a["spans"][0][2], 1);
  ASSERT_EQ(a["events"].size(), 1u);
  EXPECT_EQ(a["events"][0][2], "ev-a-new");
  EXPECT_EQ(a["events"][0][1], "motion");

  // 관리자는 제한이 없고 세 카메라 모두 본다.
  auto all = call("GET", timelinePath(kCamA + "," + kCamB + "," + kCamC, now_ - 30 * kHour, now_ + kHour), admin_);
  ASSERT_EQ(all.status, 200);
  ASSERT_EQ(all.body["cameras"].size(), 3u);
  EXPECT_EQ(all.body["cameras"][0]["spans"].size(), 2u);
  EXPECT_EQ(all.body["cameras"][0]["spans"][1][0], rec_a_.start_us);
  EXPECT_EQ(all.body["cameras"][0]["events"].size(), 2u);

  // 권한 있는 카메라가 하나도 없으면 403
  auto none = call("GET", timelinePath(kCamB + "," + kCamC, now_ - 30 * kHour, now_), watcher_);
  EXPECT_EQ(none.status, 403);
  EXPECT_EQ(none.code(), "forbidden");
  EXPECT_EQ(call("GET", "/api/v1/recordings/timeline?cameras=" + kCamA, watcher_).status, 400);
}

TEST_F(PlaybackRoutesTest, TimelineMergesSpansByResolution) {
  const std::string cam = "aaaaaaaa-0000-4000-8000-000000000009";
  dto::Camera c;
  c.id = cam;
  c.name = "gap";
  c.host = "h";
  db::CameraRepo(*db_).put(c, std::nullopt);
  const int64_t t0 = now_ - 5 * kHour;
  synth_->write(cam, t0, 60, 20, 8);  // 20~28초 공백
  auto fine = call("GET", timelinePath(cam, t0 - kSec, t0 + 120 * kSec, 0), admin_);
  ASSERT_EQ(fine.status, 200);
  EXPECT_EQ(fine.body["cameras"][0]["spans"].size(), 2u);
  auto coarse = call("GET", timelinePath(cam, t0 - kSec, t0 + 120 * kSec, 10'000), admin_);
  ASSERT_EQ(coarse.body["cameras"][0]["spans"].size(), 1u);
  EXPECT_EQ(coarse.body["cameras"][0]["spans"][0][0], t0);
}

// ui 시연 결함 3: 카메라마다 recording_since_us(가장 이른 녹화 구간 시작, μs) — 클라이언트는 그 앞을 장애 공백이 아니라
// 「녹화 전」 으로 그린다. 물은 구간 밖이어도 낸다 · 재생 제한이 있으면 max(가장 이른 녹화, 하한) · 녹화가 없으면 null.
TEST_F(PlaybackRoutesTest, TimelineCarriesRecordingSince) {
  auto all = call("GET", timelinePath(kCamA, now_ - kHour, now_ + kHour), admin_);
  ASSERT_EQ(all.status, 200) << all.body.dump();
  EXPECT_EQ(all.body["cameras"][0]["recording_since_us"], old_a_.start_us);  // 하루 전 녹화 — 물은 구간 밖
  auto w = call("GET", timelinePath(kCamA, now_ - 30 * kHour, now_ + kHour), watcher_);
  ASSERT_EQ(w.status, 200);
  EXPECT_EQ(w.body["cameras"][0]["recording_since_us"], w.body["cameras"][0]["spans"][0][0]);  // 제한 이전은 안 보인다
  const std::string cam = "aaaaaaaa-0000-4000-8000-00000000000a";
  dto::Camera c;
  c.id = cam;
  c.name = "new";
  c.host = "h";
  db::CameraRepo(*db_).put(c, std::nullopt);
  auto none = call("GET", timelinePath(cam, now_ - kHour, now_), admin_);
  ASSERT_EQ(none.status, 200);
  EXPECT_TRUE(none.body["cameras"][0]["recording_since_us"].is_null());
}

// t183 1b1a 리뷰 정정 MAJOR 1(results/U-046-review2-ea45.md M1): 하한 앞에서 녹화가 끊기고 하한 뒤에 다시 시작한 카메라 — 하한에
// 걸친 세그먼트가 없어도 since 는 하한이다(하한 ~ 다시 시작 사이는 「녹화 전」 이 아니라 장애 공백). 하한 앞에서 끝난 다른
// 노드 위치 행도 같다.
TEST_F(PlaybackRoutesTest, RecordingSinceIsFloorWhenRecordingStoppedBeforeIt) {
  const std::string cam = "aaaaaaaa-0000-4000-8000-00000000000b";
  dto::Camera c;
  c.id = cam;
  c.name = "gap";
  c.host = "h";
  c.region_id = "B";  // watcher 의 재생 권한(지역 A 상속) · 제한 2시간
  db::CameraRepo(*db_).put(c, std::nullopt);
  synth_->write(cam, now_ - 5 * kHour, 60);                // 하한 앞에서 끊김
  const auto again = synth_->write(cam, now_ - kHour, 60);  // 하한 뒤 다시 시작
  auto w = call("GET", timelinePath(cam, now_ - 3 * kHour, now_), watcher_);
  ASSERT_EQ(w.status, 200) << w.body.dump();
  const json& since = w.body["cameras"][0]["recording_since_us"];
  ASSERT_TRUE(since.is_number_integer()) << w.body.dump();
  EXPECT_LT(since.get<int64_t>(), again.start_us);  // 다시 시작한 때가 아니다
  EXPECT_GE(since.get<int64_t>(), now_ - 2 * kHour);  // 하한(부른 때 − 2시간) — 그 앞은 보이지 않는다
  EXPECT_LE(since.get<int64_t>(), nvr::nowUs() - 2 * kHour);
  auto a = call("GET", timelinePath(cam, now_ - 3 * kHour, now_), admin_);  // 제한 없으면 가장 이른 녹화
  EXPECT_EQ(a.body["cameras"][0]["recording_since_us"], now_ - 5 * kHour);

  // 하한 앞 녹화가 다른 노드(위치 행)에만 있는 카메라 — 자기 녹화는 하한 뒤에만
  const std::string cam2 = "aaaaaaaa-0000-4000-8000-00000000000c";
  c.id = cam2;
  db::CameraRepo(*db_).put(c, std::nullopt);
  const auto mine = synth_->write(cam2, now_ - kHour, 60);
  loc_cams_ = {cam2};
  locations_ = {{"node-b", now_ - 5 * kHour, now_ - 4 * kHour}};
  auto pw = call("GET", timelinePath(cam2, now_ - 3 * kHour, now_), watcher_);
  ASSERT_EQ(pw.status, 200) << pw.body.dump();
  const json& ps = pw.body["cameras"][0]["recording_since_us"];
  ASSERT_TRUE(ps.is_number_integer()) << pw.body.dump();
  EXPECT_LT(ps.get<int64_t>(), mine.start_us);
  EXPECT_LE(ps.get<int64_t>(), nvr::nowUs() - 2 * kHour);
}

// H4-3(PRD R7.5): 녹화 위치 표에 다른 노드(node-b) 구간이 있으면 그 노드에서 span 을 받아 합친다 — 닿으면 spans 에, 닿지
// 않으면 elsewhere:[[s,e,node_id]](녹화 중인 행은 지금까지). recording_since_us 도 다른 노드의 더 이른 녹화를 본다(1b1a MINOR 1).
TEST_F(PlaybackRoutesTest, TimelineMergesPeerSpansFromLocationTable) {
  const int64_t b0 = now_ - 5 * kHour, b1 = now_ - 4 * kHour;
  locations_ = {{"node-b", b0, b1}};
  peer_spans_ = json::array({json::array({b0, b1, 1})});
  auto r = call("GET", timelinePath(kCamA, now_ - 6 * kHour, now_), admin_);
  ASSERT_EQ(r.status, 200) << r.body.dump();
  const auto& c = r.body["cameras"][0];
  ASSERT_EQ(c["spans"].size(), 2u) << c.dump();
  EXPECT_EQ(c["spans"][0], json::array({b0, b1, 1}));  // 다른 노드 구간이 시각순으로 앞에
  EXPECT_EQ(c["spans"][1][0], rec_a_.start_us);
  EXPECT_TRUE(c["elsewhere"].empty());
  EXPECT_EQ(fetched_, (std::vector<std::string>{"node-b"}));

  peer_up_ = false;  // 닿지 않으면 위치 표 그대로 elsewhere — 녹화 중(to -1)인 행은 지금까지
  locations_ = {{"node-b", b0, b1}, {"node-c", now_ - 3 * kHour, -1}};
  auto down = call("GET", timelinePath(kCamA, now_ - 6 * kHour, now_ - kHour), admin_);
  ASSERT_EQ(down.status, 200);
  const auto& d = down.body["cameras"][0];
  ASSERT_EQ(d["spans"].size(), 1u);  // 자기 녹화만
  ASSERT_EQ(d["elsewhere"].size(), 2u) << d.dump();
  EXPECT_EQ(d["elsewhere"][0], json::array({b0, b1, "node-b"}));
  EXPECT_EQ(d["elsewhere"][1], json::array({now_ - 3 * kHour, now_ - kHour, "node-c"}));  // 물은 끝에서 자름

  locations_ = {{"node-b", now_ - 40 * kHour, now_ - 39 * kHour}};  // 옛 노드의 더 이른 녹화
  auto since = call("GET", timelinePath(kCamA, now_ - kHour, now_), admin_);
  EXPECT_EQ(since.body["cameras"][0]["recording_since_us"], now_ - 40 * kHour);
}

// t183 5f12 리뷰 M2: 장애 조치 뒤 옛 노드가 꺼져 있으면 위치 표의 모든 카메라에 그 노드 행이 있다 — 한 요청 안에서 닿지 않은
// 노드는 다시 묻지 않고(카메라마다 0.5~2.5초 기다리지 않게) 남은 카메라는 바로 elsewhere 로 낸다.
TEST_F(PlaybackRoutesTest, TimelineAsksUnreachableNodeOncePerRequest) {
  const int64_t b0 = now_ - 5 * kHour, b1 = now_ - 4 * kHour;
  loc_cams_ = {kCamA, kCamB, kCamC};
  locations_ = {{"node-b", b0, b1}};
  peer_up_ = false;
  auto r = call("GET", timelinePath(kCamA + "," + kCamB + "," + kCamC, now_ - 6 * kHour, now_), admin_);
  ASSERT_EQ(r.status, 200) << r.body.dump();
  ASSERT_EQ(r.body["cameras"].size(), 3u);
  EXPECT_EQ(fetched_, (std::vector<std::string>{"node-b"}));  // 카메라 셋에 한 번
  for (const auto& c : r.body["cameras"]) EXPECT_EQ(c["elsewhere"], json::array({json::array({b0, b1, "node-b"})})) << c.dump();
  // 닿는 노드는 카메라마다 묻는다(그 카메라의 span)
  fetched_.clear();
  peer_up_ = true;
  peer_spans_ = json::array({json::array({b0, b1, 1})});
  auto up = call("GET", timelinePath(kCamA + "," + kCamB, now_ - 6 * kHour, now_), admin_);
  ASSERT_EQ(up.status, 200);
  EXPECT_EQ(fetched_.size(), 2u);
}

// 노드 간 GET /cluster/spans 가 내는 것 — 이 노드의 span [[s,e,kind]](권한은 피어 인증서 · 재생 제한은 묻는 노드가 건다)
TEST_F(PlaybackRoutesTest, LocalSpansForPeer) {
  const json got = playback::localSpans(synth_->index(), kCamA, rec_a_.start_us, rec_a_.end_us);
  ASSERT_EQ(got.size(), 1u) << got.dump();
  EXPECT_EQ(got[0][0], rec_a_.start_us);
  EXPECT_EQ(got[0][2], 1);
  EXPECT_TRUE(playback::localSpans(synth_->index(), kCamA, now_ + kHour, now_ + 2 * kHour).empty());
}

TEST_F(PlaybackRoutesTest, CalendarHidesDaysBeforePlaybackLimit) {
  const std::string old_day = dayKey(old_a_.start_us);
  auto w = call("GET", "/api/v1/recordings/calendar?camera=" + kCamA + "&month=" + month(old_a_.start_us), watcher_);
  ASSERT_EQ(w.status, 200) << w.body.dump();
  EXPECT_FALSE(w.body["days"][old_day]["rec"].get<bool>());
  auto a = call("GET", "/api/v1/recordings/calendar?camera=" + kCamA + "&month=" + month(old_a_.start_us), admin_);
  ASSERT_EQ(a.status, 200);
  EXPECT_TRUE(a.body["days"][old_day]["rec"].get<bool>());

  // 제한에 걸친 날은 하한 뒤 녹화가 있으므로 그대로 보인다.
  auto cur = call("GET", "/api/v1/recordings/calendar?camera=" + kCamA + "&month=" + month(now_ - 2 * kHour), watcher_);
  ASSERT_EQ(cur.status, 200);
  EXPECT_TRUE(cur.body["days"][dayKey(now_ - 2 * kHour)]["rec"].get<bool>());
  EXPECT_GE(cur.body["days"][dayKey(now_ - 2 * kHour + 30 * kSec)]["events"].get<int>(), 1);

  EXPECT_EQ(call("GET", "/api/v1/recordings/calendar?camera=" + kCamB + "&month=2026-10", watcher_).status, 403);
  EXPECT_EQ(call("GET", "/api/v1/recordings/calendar?camera=" + kCamA + "&month=2026-13", watcher_).status, 400);
}

TEST_F(PlaybackRoutesTest, EventsSearchOnlyEventCamerasWithCursor) {
  auto r = call("GET", "/api/v1/events", watcher_);
  ASSERT_EQ(r.status, 200) << r.body.dump();
  std::vector<std::string> ids;
  for (const auto& e : r.body["events"]) ids.push_back(e["id"]);
  // B 는 PLAYBACK 만 거부라 EVENT 는 남는다. C 는 권한 없음. 최신 것부터.
  EXPECT_EQ(ids, (std::vector<std::string>{"ev-b", "ev-a-new", "ev-a-old"}));

  auto p1 = call("GET", "/api/v1/events?limit=2", watcher_);
  ASSERT_EQ(p1.body["events"].size(), 2u);
  const std::string cursor = p1.body["next_cursor"];
  ASSERT_FALSE(cursor.empty());
  auto p2 = call("GET", "/api/v1/events?limit=2&cursor=" + cursor, watcher_);
  ASSERT_EQ(p2.body["events"].size(), 1u);
  EXPECT_EQ(p2.body["events"][0]["id"], "ev-a-old");
  EXPECT_EQ(p2.body["next_cursor"], "");

  auto only_c = call("GET", "/api/v1/events?cameras=" + kCamC, watcher_);
  EXPECT_EQ(only_c.status, 403);
  auto admin = call("GET", "/api/v1/events?cameras=" + kCamC, admin_);
  ASSERT_EQ(admin.status, 200);
  EXPECT_EQ(admin.body["events"].size(), 1u);
}

// U-054 K8 S1(PRD 1655 · 1961): 타임라인은 재생 시간 제한 밖을 forbidden:[[s,e]] 로, 시각 신뢰 낮은 녹화(segments.time_flags
// bit0)를 untrusted:[[s,e]] 로 낸다. 제한 없는 관리자는 forbidden 이 빈 배열.
TEST_F(PlaybackRoutesTest, TimelineMarksForbiddenAndUntrusted) {
  const int64_t from = now_ - 3 * kHour, to = now_;
  auto segs = synth_->index().segments(kCamA, 0, rec_a_.start_us, rec_a_.end_us);
  ASSERT_FALSE(segs.empty());
  auto bad = segs.back();  // 하한 뒤의 마지막 세그먼트를 시각 신뢰 낮음으로
  bad.id = 0;
  bad.seg_no += 1000;
  bad.time_flags = 1;
  synth_->index().addSegment(bad);

  auto r = call("GET", timelinePath(kCamA, from, to), watcher_);
  ASSERT_EQ(r.status, 200) << r.body.dump();
  const auto& cam = r.body["cameras"][0];
  ASSERT_TRUE(cam.contains("forbidden") && cam["forbidden"].is_array()) << cam.dump();
  ASSERT_EQ(cam["forbidden"].size(), 1u) << cam.dump();
  EXPECT_EQ(cam["forbidden"][0][0], from);
  const int64_t floor_end = cam["forbidden"][0][1];
  EXPECT_GE(floor_end, now_ - 2 * kHour);  // 하한 = 요청 때의 지금 − 2시간
  EXPECT_LE(floor_end, now_ - 2 * kHour + 60 * kSec);
  ASSERT_TRUE(cam.contains("untrusted") && cam["untrusted"].is_array()) << cam.dump();
  ASSERT_EQ(cam["untrusted"].size(), 1u) << cam.dump();
  EXPECT_EQ(cam["untrusted"][0][0], bad.start_us);
  EXPECT_EQ(cam["untrusted"][0][1], bad.end_us);

  auto a = call("GET", timelinePath(kCamA, from, to), admin_);
  ASSERT_EQ(a.status, 200);
  EXPECT_TRUE(a.body["cameras"][0]["forbidden"].is_array() && a.body["cameras"][0]["forbidden"].empty()) << a.body.dump();
}

// U-054 K8 S1(PRD 1656 · 1961): 달력 날짜마다 allowed(재생 시간 제한 안에 걸친 날) · purged(보존 기간 — 카메라 retention_days,
// 기본 30일 — 이 지나 녹화가 지워졌을 날).
TEST_F(PlaybackRoutesTest, CalendarMarksAllowedAndPurged) {
  auto w = call("GET", "/api/v1/recordings/calendar?camera=" + kCamA + "&month=" + month(now_), watcher_);
  ASSERT_EQ(w.status, 200) << w.body.dump();
  const auto& today = w.body["days"][dayKey(now_)];
  EXPECT_EQ(today.value("allowed", false), true) << today.dump();
  EXPECT_EQ(today.value("purged", true), false) << today.dump();
  // 하루 전(old_a_ 녹화가 있는 날)은 재생 제한 2시간 밖 — 달이 바뀌는 날에도 재도록 그 날의 달을 따로 묻는다(리뷰 a881 MINOR 4)
  auto o = call("GET", "/api/v1/recordings/calendar?camera=" + kCamA + "&month=" + month(now_ - 26 * kHour), watcher_);
  ASSERT_EQ(o.status, 200) << o.body.dump();
  ASSERT_TRUE(o.body["days"].contains(dayKey(now_ - 26 * kHour))) << o.body.dump();
  const auto& old = o.body["days"][dayKey(now_ - 26 * kHour)];
  EXPECT_EQ(old.value("allowed", true), false) << old.dump();
  const int64_t gone = now_ - 40 * 24 * kHour;  // 기본 보존 30일 밖
  auto a = call("GET", "/api/v1/recordings/calendar?camera=" + kCamA + "&month=" + month(gone), admin_);
  ASSERT_EQ(a.status, 200) << a.body.dump();
  const auto& g = a.body["days"][dayKey(gone)];
  EXPECT_EQ(g.value("purged", false), true) << g.dump();
  EXPECT_EQ(g.value("allowed", false), true) << g.dump();  // 관리자는 재생 제한 없음
}

// 리뷰 a881 MINOR 1(총괄 13:3x): purged 는 보존 기간 밖 ∧ 그 날 녹화가 남지 않은 날만 — 만료를 미룬 날(시계 이상 · 격리) ·
// 떨어진 볼륨 · 증거 잠금으로 파일이 남은 날은 rec true · purged false 라 달력에서 고를 수 있다.
TEST_F(PlaybackRoutesTest, CalendarPurgedOnlyWhenNoRecordingLeft) {
  const int64_t kept = now_ - 40 * 24 * kHour, gone = kept - 2 * 24 * kHour;  // 둘 다 기본 보존 30일 밖
  synth_->write(kCamA, kept, 60);  // 정리되지 않고 남은 녹화
  auto day = [&](int64_t ts) {
    auto r = call("GET", "/api/v1/recordings/calendar?camera=" + kCamA + "&month=" + month(ts), admin_);
    EXPECT_EQ(r.status, 200) << r.body.dump();
    return r.body["days"][dayKey(ts)];
  };
  const auto k = day(kept);
  EXPECT_EQ(k.value("rec", false), true) << k.dump();
  EXPECT_EQ(k.value("purged", true), false) << k.dump();
  const auto g = day(gone);
  EXPECT_EQ(g.value("rec", true), false) << g.dump();
  EXPECT_EQ(g.value("purged", false), true) << g.dump();
}

// U-054 K8 S2(PRD 1657 · 1960): dow(1=월 … 7=일, 범위 · 목록)를 서버가 거르고, facets=hour,type 이면 거른 결과 전체(쪽 아님)의
// total · facets.hour[24](현지 시각) · facets.type{유형: 건수}.
TEST_F(PlaybackRoutesTest, EventsFilterByDowAndCountFacets) {
  namespace chr = std::chrono;
  auto at = [](int y, unsigned m, unsigned d, int h, int min) {
    return chr::duration_cast<chr::microseconds>(
               (chr::sys_days{chr::year{y} / m / d} + chr::hours{h} + chr::minutes{min}).time_since_epoch())
        .count();
  };
  auto put = [&](const std::string& id, const std::string& type, int64_t ts) {
    dto::Event e;
    e.id = id;
    e.camera_id = kCamC;
    e.type = type;
    e.severity = 1;
    e.start_us = e.end_us = ts;
    e.source = "test";
    synth_->index().events().insert(e);
  };
  put("dow-mon", "motion", at(2026, 11, 23, 10, 5));     // 월
  put("dow-wed", "intrusion", at(2026, 11, 25, 22, 30));  // 수
  put("dow-wed2", "motion", at(2026, 11, 25, 10, 40));    // 수
  put("dow-sun", "motion", at(2026, 11, 29, 3, 15));      // 일
  const std::string base = "/api/v1/events?cameras=" + kCamC + "&from=" + std::to_string(at(2026, 11, 23, 0, 0)) +
                           "&to=" + std::to_string(at(2026, 11, 30, 0, 0));
  auto r = call("GET", base + "&dow=1-5&facets=hour,type&limit=2", admin_);
  ASSERT_EQ(r.status, 200) << r.body.dump();
  std::set<std::string> ids;
  for (const auto& e : r.body["events"]) ids.insert(e["id"]);
  EXPECT_EQ(ids.count("dow-sun"), 0u) << r.body.dump();
  EXPECT_EQ(r.body["events"].size(), 2u);
  EXPECT_EQ(r.body.value("total", -1), 3) << r.body.dump();  // 쪽(limit 2)이 아니라 거른 전체
  ASSERT_TRUE(r.body.contains("facets")) << r.body.dump();
  const auto& hour = r.body["facets"]["hour"];
  ASSERT_TRUE(hour.is_array() && hour.size() == 24) << r.body.dump();
  EXPECT_EQ(hour[10], 2);
  EXPECT_EQ(hour[22], 1);
  EXPECT_EQ(hour[3], 0);
  EXPECT_EQ(r.body["facets"]["type"], (json{{"motion", 2}, {"intrusion", 1}})) << r.body.dump();
  // 현지 시각(tz_offset_min) — +540 이면 일요일 03:15 UTC 는 일요일 12:15, 수요일 22:30 UTC 는 목요일 07:30
  auto k = call("GET", base + "&dow=4&tz_offset_min=540", admin_);
  ASSERT_EQ(k.status, 200);
  ASSERT_EQ(k.body["events"].size(), 1u) << k.body.dump();
  EXPECT_EQ(k.body["events"][0]["id"], "dow-wed");
  EXPECT_EQ(call("GET", base + "&dow=8", admin_).status, 400);
  EXPECT_EQ(call("GET", base + "&dow=x", admin_).status, 400);

  // 리뷰 a881 MINOR 3 — facets.hour 도 현지 시각(+540: 월 10:05 → 19:05 · 수 10:40 → 19:40 · 수 22:30 → 목 07:30)
  // 범위는 23~25일(월 · 수만) — 고정물의 ev-c(지금 − 1시간)가 들지 않게
  const std::string early = "/api/v1/events?cameras=" + kCamC + "&from=" + std::to_string(at(2026, 11, 23, 0, 0)) +
                            "&to=" + std::to_string(at(2026, 11, 26, 0, 0));
  auto h = call("GET", early + "&facets=hour&tz_offset_min=540", admin_);
  ASSERT_EQ(h.status, 200) << h.body.dump();
  const auto& lh = h.body["facets"]["hour"];
  ASSERT_TRUE(lh.is_array() && lh.size() == 24) << h.body.dump();
  EXPECT_EQ(lh[19], 2) << h.body.dump();
  EXPECT_EQ(lh[7], 1) << h.body.dump();
  EXPECT_EQ(lh[10], 0) << h.body.dump();  // UTC 시각이면 여기 2
  EXPECT_EQ(lh[22], 0) << h.body.dump();
  EXPECT_EQ(h.body.value("total", -1), 3);
  // 음수 tz(-600): 일 03:15 UTC 는 토 17:15 → dow=6 이면 그것만, dow=7 이면 없다
  auto ids_of = [&](const std::string& q) {
    auto r = call("GET", base + q, admin_);  // 응답을 먼저 잡는다(임시 값 안을 돌면 반복 전에 사라진다)
    EXPECT_EQ(r.status, 200) << q << " " << r.body.dump();
    std::set<std::string> out;
    for (const auto& e : r.body["events"])
      if (e["id"] != "ev-c") out.insert(e["id"]);  // 고정물(지금 − 1시간)은 요일이 날마다 다르다
    return out;
  };
  EXPECT_EQ(ids_of("&dow=6&tz_offset_min=-600"), (std::set<std::string>{"dow-sun"}));
  EXPECT_TRUE(ids_of("&dow=7&tz_offset_min=-600").empty());
  // 목록 꼴 — 1,3 · 1-2,7(UTC)
  EXPECT_EQ(ids_of("&dow=1,3"), (std::set<std::string>{"dow-mon", "dow-wed", "dow-wed2"}));
  EXPECT_EQ(ids_of("&dow=1-2,7"), (std::set<std::string>{"dow-mon", "dow-sun"}));
}

// 리뷰 a881 MINOR 2 — 이벤트 권한 있는 카메라가 0 인 빈 200 도 facets 를 물었으면 total 0 · facets 빈 값(응답 모양이 같다).
TEST_F(PlaybackRoutesTest, EventsFacetsShapeWithNoEventCameras) {
  dto::RoleProfile role;
  role.id = "role-live";
  role.name = "라이브만";
  role.camera_rules = {{"region", "A", perm::LIVE, 0}};
  db::RoleRepo(*db_).put(role);
  dto::User u;
  u.id = "u-live";
  u.username = "liveonly";
  u.roles = {"role-live"};
  db::UserRepo(*db_).put(u, auth_->hashPassword(kPw));
  const std::string live = login("liveonly", kPw);
  auto r = call("GET", "/api/v1/events?facets=hour,type", live);
  ASSERT_EQ(r.status, 200) << r.body.dump();
  EXPECT_TRUE(r.body["events"].empty()) << r.body.dump();
  EXPECT_EQ(r.body.value("total", -1), 0) << r.body.dump();
  ASSERT_TRUE(r.body.contains("facets")) << r.body.dump();
  EXPECT_EQ(r.body["facets"]["hour"], json(std::vector<int>(24, 0))) << r.body.dump();
  EXPECT_EQ(r.body["facets"]["type"], json::object()) << r.body.dump();
  // facets 를 묻지 않으면 예전 모양 그대로
  auto plain = call("GET", "/api/v1/events", live);
  ASSERT_EQ(plain.status, 200);
  EXPECT_FALSE(plain.body.contains("facets")) << plain.body.dump();
}

TEST_F(PlaybackRoutesTest, AckRequiresEventPermission) {
  const json memo{{"memo", "현장 확인"}};
  EXPECT_EQ(call("POST", "/api/v1/events/ev-c/ack", watcher_, memo).status, 403);
  EXPECT_EQ(call("POST", "/api/v1/events/nope/ack", watcher_, memo).status, 404);
  ASSERT_EQ(call("POST", "/api/v1/events/ev-a-new/ack", watcher_, memo).status, 200);
  auto acked = call("GET", "/api/v1/events?acked=true", watcher_);
  ASSERT_EQ(acked.status, 200);
  ASSERT_EQ(acked.body["events"].size(), 1u);
  EXPECT_EQ(acked.body["events"][0]["id"], "ev-a-new");
  EXPECT_EQ(acked.body["events"][0]["acked_by"], "watcher");
}

// U-054 K4 ⑪(PRD 1659 · 디자인 T3, 총괄 07:5x (나)): 알람에 묶이지 않은 정보 이벤트는 메모 없이 확인한다(main 클라이언트의 라이브
// 패널 · 이벤트 검색이 보내는 {} 그대로 200). 메모가 있으면 data.ack_memo 로 남긴다.
TEST_F(PlaybackRoutesTest, AckOfPlainEventNeedsNoMemo) {
  ASSERT_EQ(call("POST", "/api/v1/events/ev-a-new/ack", watcher_, json::object()).status, 200);
  ASSERT_EQ(call("POST", "/api/v1/events/ev-a-old/ack", watcher_, {{"memo", "현장 확인"}}).status, 200);
  auto acked = call("GET", "/api/v1/events?acked=true", watcher_);
  ASSERT_EQ(acked.body["events"].size(), 2u);
  for (const auto& e : acked.body["events"])
    EXPECT_EQ(e["data"].is_object() ? e["data"].value("ack_memo", "") : "", e["id"] == "ev-a-old" ? "현장 확인" : "") << e.dump();
}

// 알람에 묶인 이벤트 · 심각(severity 3) 이벤트도 확인 메모는 선택이다(총괄 08:3x (다) — 리뷰 75eb 재리뷰 M1: 라이브 패널은 SSE 로
// 알람 연결을 모르고 이벤트 검색은 시스템 이벤트를 {} 로 확인한다). 조치 메모 필수는 알람 처리(POST /alarms/{id}/resolve —
// SseTest.AlarmRestClaimResolveEscalateWithMemoAndAudit 의 memo_required)에만. 메모를 실으면 data.ack_memo.
TEST_F(PlaybackRoutesTest, AckMemoIsOptionalForAlarmAndCriticalEvents) {
  dto::Event linked;
  linked.id = "ev-a-alarm";
  linked.camera_id = kCamA;
  linked.type = "intrusion";
  linked.severity = 2;
  linked.start_us = linked.end_us = now_ - 2 * kHour + 40 * kSec;
  linked.source = "test";
  synth_->index().events().insert(linked);
  ASSERT_TRUE(alarms_->onEvent(linked));
  event("ev-a-crit", kCamA, now_ - 2 * kHour + 50 * kSec);
  auto crit = synth_->index().events().byId("ev-a-crit");
  crit->severity = 3;
  synth_->index().events().insert(*crit);
  ASSERT_EQ(call("POST", "/api/v1/events/ev-a-alarm/ack", watcher_, json::object()).status, 200);  // 라이브 패널 꼴
  ASSERT_EQ(call("POST", "/api/v1/events/ev-a-crit/ack", watcher_, {{"memo", "   "}}).status, 200);
  for (const char* id : {"ev-a-alarm", "ev-a-crit"}) {
    const auto ev = synth_->index().events().byId(id);
    EXPECT_GT(ev->acked_us, 0) << id;
    EXPECT_FALSE(ev->data.is_object() && ev->data.contains("ack_memo")) << id;  // 빈 메모는 남기지 않는다
  }
  ASSERT_EQ(call("POST", "/api/v1/events/ev-a-alarm/ack", watcher_, {{"memo", "오작동 — 거미줄"}}).status, 200);
  EXPECT_EQ(synth_->index().events().byId("ev-a-alarm")->data.value("ack_memo", ""), "오작동 — 거미줄");
}

// U-054 K4 덧: 지워진(없는) 이벤트 확인의 404 는 details.reason no_event — 클라이언트가 「라우트 없음(서버 준비 중)」 404 와 가른다.
TEST_F(PlaybackRoutesTest, AckOfMissingEventSaysNoEvent) {
  auto r = call("POST", "/api/v1/events/nope/ack", watcher_, {{"memo", "x"}});
  EXPECT_EQ(r.status, 404);
  EXPECT_EQ(r.code(), "not_found");
  EXPECT_EQ(r.body["error"]["details"].value("reason", ""), "no_event") << r.body.dump();
}
