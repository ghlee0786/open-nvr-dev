#include <gtest/gtest.h>
#include <httplib.h>
#include <kcrypto/kcrypto.h>

#include <algorithm>
#include <atomic>
#include <optional>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <stdexcept>
#include <thread>

#include <pugixml.hpp>

#include "db/repos.h"
#include "ingest/camera_auth.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "onvif/onvif_manager.h"
#include "onvif/parsers.h"
#include "onvif/pullpoint.h"
#include "samples.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
namespace dto = nvr::dto;

namespace {

void replaceAll(std::string& s, const std::string& from, const std::string& to) {
  for (size_t p = 0; (p = s.find(from, p)) != std::string::npos; p += to.size()) s.replace(p, from.size(), to);
}

std::string fault(const std::string& subcode, const std::string& reason) {
  return "<?xml version=\"1.0\"?><env:Envelope xmlns:env=\"http://www.w3.org/2003/05/soap-envelope\" "
         "xmlns:ter=\"http://www.onvif.org/ver10/error\"><env:Body><env:Fault><env:Code><env:Value>env:Receiver</env:Value>"
         "<env:Subcode><env:Value>" +
         subcode + "</env:Value></env:Subcode></env:Code><env:Reason><env:Text xml:lang=\"en\">" + reason +
         "</env:Text></env:Reason></env:Fault></env:Body></env:Envelope>";
}

// "PT6S" · "PT1.500S" → ms
std::chrono::milliseconds duration(const std::string& s) {
  double sec = 0;
  return std::sscanf(s.c_str(), "PT%lfS", &sec) == 1 ? std::chrono::milliseconds(static_cast<int64_t>(sec * 1000)) : 0ms;
}

// 가짜 ONVIF 이벤트 서비스: data/pullpoint/<접두사>_<동작>.xml 로 답하고 요청을 적어 둔다. 구독 주소는 카메라가
// 자기 쪽 IP(192.168.1.64)로 알리는 것처럼 만든다 — 구독기가 우리가 닿은 host:port 로 바꿔 보내는지 본다.
// PullMessages 는 Timeout 까지(또는 알림이 들어올 때까지) 붙잡는다(long-poll).
class FakeEventDevice {
 public:
  struct Req {
    std::string op, path, to, subscription_id;
    std::chrono::milliseconds requested{0};  // InitialTerminationTime · Timeout
    Clock::time_point at;
  };

  FakeEventDevice() {
    svr_.Post(".*", [this](const httplib::Request& req, httplib::Response& res) { handle(req, res); });
    port_ = nvr::test::allocatePort();
    th_ = std::thread([this] { svr_.listen("127.0.0.1", port_); });
    svr_.wait_until_ready();
  }
  ~FakeEventDevice() {
    {
      std::lock_guard lk(mu_);
      closing_ = true;
    }
    cv_.notify_all();
    svr_.stop();
    th_.join();
  }
  std::string eventsUrl() const { return "http://127.0.0.1:" + std::to_string(port_) + "/onvif/Events"; }
  static std::string advertised(int n) { return "http://192.168.1.64/onvif/subscription/" + std::to_string(n); }

  std::vector<Req> requests() {
    std::lock_guard lk(mu_);
    return reqs_;
  }
  int count(const std::string& op) {
    std::lock_guard lk(mu_);
    return static_cast<int>(std::count_if(reqs_.begin(), reqs_.end(), [&](const Req& r) { return r.op == op; }));
  }
  // 비면 정상. 아니면 Create 를 그 Fault subcode 로 거절한다.
  void failCreate(std::string subcode) {
    std::lock_guard lk(mu_);
    fail_create_ = std::move(subcode);
  }
  // 자격 증명을 모두 거절한다(비밀번호가 틀린 카메라) — WS-Security 실패처럼 400 NotAuthorized, HTTP Digest 도전은 없다.
  void rejectCredentials() {
    std::lock_guard lk(mu_);
    reject_ = true;
  }
  // 카메라 계정(UsernameToken)이 실린 요청 수
  int credentialRequests() {
    std::lock_guard lk(mu_);
    return credential_requests_;
  }
  void pushMotion() {
    {
      std::lock_guard lk(mu_);
      ++pending_;
    }
    cv_.notify_all();
  }
  // 다음 PullMessages 한 번에 이 NotificationMessage 들을 순서대로 싣는다.
  void pushMessages(std::vector<std::string> msgs) {
    {
      std::lock_guard lk(mu_);
      raw_.push_back(std::move(msgs));
    }
    cv_.notify_all();
  }

 private:
  void handle(const httplib::Request& req, httplib::Response& res) {
    pugi::xml_document doc;
    doc.load_string(req.body.c_str());
    auto env = doc.document_element();
    auto op = env.child("s:Body").first_child();
    std::string name = op.name();
    auto colon = name.find(':');
    Req r;
    r.op = name.substr(colon + 1);
    r.path = req.path;
    r.to = env.child("s:Header").child_value("wsa:To");
    r.subscription_id = env.child("s:Header").child_value("dom0:SubscriptionId");
    r.at = Clock::now();
    if (r.op == "CreatePullPointSubscription") r.requested = duration(op.child_value("tev:InitialTerminationTime"));
    if (r.op == "Renew") r.requested = duration(op.child_value("wsnt:TerminationTime"));
    if (r.op == "PullMessages") r.requested = duration(op.child_value("tev:Timeout"));

    std::string file = "pullpoint/" + name.substr(0, colon) + "_" + r.op + ".xml";
    std::string inject;  // pushMessages 로 넣은 알림
    int id = 0;
    {
      std::unique_lock lk(mu_);
      if (env.child("s:Header").child("wsse:Security").child("wsse:UsernameToken")) ++credential_requests_;
      if (reject_) {
        res.status = 400;
        res.set_content(fault("ter:NotAuthorized", "Sender not Authorized"), "application/soap+xml");
        return;
      }
      reqs_.push_back(r);
      if (r.op == "CreatePullPointSubscription") {
        if (!fail_create_.empty()) {
          res.status = 500;
          res.set_content(fault(fail_create_, "Unable to create subscription"), "application/soap+xml");
          return;
        }
        id = ++created_;
        lifetime_ = r.requested;
      }
      if (r.op == "Renew") lifetime_ = r.requested;
      if (r.op == "PullMessages") {
        cv_.wait_for(lk, r.requested, [&] { return closing_ || pending_ > 0 || !raw_.empty(); });
        if (pending_ > 0) {
          --pending_;
          file = "pullpoint/tev_PullMessages_motion.xml";
        } else if (!raw_.empty()) {
          for (const auto& m : raw_.front()) inject += m;
          raw_.erase(raw_.begin());
        }
      }
    }
    std::string body = onvif_test::sample(file);
    if (!inject.empty()) replaceAll(body, "</tev:PullMessagesResponse>", inject + "</tev:PullMessagesResponse>");
    const int64_t now = nvr::nowUs();
    replaceAll(body, "{{ADDRESS}}", advertised(id));
    replaceAll(body, "{{ID}}", std::to_string(id));
    replaceAll(body, "{{CURRENT}}", nvr::isoUtc(now));
    replaceAll(body, "{{TERMINATION}}", nvr::isoUtc(now + std::chrono::microseconds(lifetime_).count()));
    replaceAll(body, "{{UTC}}", "2026-10-25T01:02:03Z");
    res.set_content(body, "application/soap+xml; charset=utf-8");
  }

  httplib::Server svr_;
  std::thread th_;
  uint16_t port_ = 0;
  std::mutex mu_;
  std::condition_variable cv_;
  bool closing_ = false;
  std::vector<Req> reqs_;
  std::string fail_create_;
  int created_ = 0, pending_ = 0, credential_requests_ = 0;
  std::vector<std::vector<std::string>> raw_;
  bool reject_ = false;
  std::chrono::milliseconds lifetime_{60000};
};

// 받은 이벤트 · 저장한 구독 주소를 모은다.
struct Sink {
  std::mutex mu;
  std::vector<dto::Event> events;
  std::vector<json> persisted;
  std::vector<dto::Event> ofType(const std::string& type) {
    std::lock_guard lk(mu);
    std::vector<dto::Event> out;
    for (const auto& e : events)
      if (e.type == type) out.push_back(e);
    return out;
  }
  onvif::PullPointSubscriber::EventFn eventFn() {
    return [this](const dto::Event& e) {
      std::lock_guard lk(mu);
      events.push_back(e);
    };
  }
  onvif::PullPointSubscriber::PersistFn persistFn() {
    return [this](const json& s) {
      std::lock_guard lk(mu);
      persisted.push_back(s);
    };
  }
};

onvif::PullPointOptions shortOptions() {
  onvif::PullPointOptions o;
  o.termination = 6s;
  o.renew_before = 3s;
  o.pull_timeout = 1s;
  o.backoff = 1500ms;
  o.reconcile_interval = 200ms;
  return o;
}

class PullPointManagerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    db_ = db::Database::open(dir_.path() / "nvr.db");
  }

  // 조사가 끝난 카메라처럼 services.events · capabilities.events 를 채워 둔다(onvif_url 을 비워 조사 · 시각 측정은 하지 않는다).
  std::string addCamera(const std::string& events_url, bool ws_pullpoint, json last_subscription = nullptr) {
    dto::Camera c;
    c.id = nvr::Uuid::generate().str();
    c.name = "cam";
    c.host = "127.0.0.1";
    c.probe_state = "ok";
    c.services = {{"events", events_url}};
    c.capabilities = {{"events", {{"ws_pullpoint", ws_pullpoint}, {"max_pullpoints", 10}}}};
    if (!last_subscription.is_null()) c.capabilities["events"]["last_subscription"] = last_subscription;
    db::CameraRepo(*db_).put(c, std::nullopt);
    return c.id;
  }
  json lastSubscription(const std::string& id) {
    auto caps = db::CameraRepo(*db_).get(id).value().capabilities;
    return caps["events"].value("last_subscription", json());
  }

  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_;
};

}  // namespace

TEST(OnvifPullPointParsers, FixedSamples) {
  auto caps = onvif::parseEventServiceCapabilities(onvif_test::sample("hikvision/tev_GetServiceCapabilities.xml"));
  ASSERT_TRUE(caps);
  EXPECT_EQ(*caps, json::parse(R"({"ws_pullpoint":true,"max_pullpoints":10})"));

  std::string create = onvif_test::sample("pullpoint/tev_CreatePullPointSubscription.xml");
  replaceAll(create, "{{ADDRESS}}", "http://192.168.1.64/onvif/subscription/3");
  replaceAll(create, "{{ID}}", "3");
  replaceAll(create, "{{CURRENT}}", "2026-10-25T09:00:00Z");
  replaceAll(create, "{{TERMINATION}}", "2026-10-25T18:01:00+09:00");  // 오프셋이 붙은 시각
  auto sub = onvif::parseCreatePullPointSubscription(create);
  ASSERT_TRUE(sub);
  EXPECT_EQ(sub->address, "http://192.168.1.64/onvif/subscription/3");
  ASSERT_TRUE(sub->current_us && sub->termination_us);
  EXPECT_EQ(*sub->termination_us - *sub->current_us, 60'000'000);
  // 참조 매개변수는 봉투의 접두사 선언을 함께 옮겨 따로 떼어도 읽힌다.
  pugi::xml_document part;
  ASSERT_TRUE(part.load_string(sub->reference_parameters.c_str())) << sub->reference_parameters;
  EXPECT_STREQ(part.document_element().name(), "dom0:SubscriptionId");
  EXPECT_STREQ(part.document_element().attribute("xmlns:dom0").value(), "http://www.axis.com/2009/event");
  EXPECT_FALSE(onvif::parseCreatePullPointSubscription(onvif_test::sample("pullpoint/wsnt_Renew.xml")));

  std::string pull = onvif_test::sample("pullpoint/tev_PullMessages_motion.xml");
  replaceAll(pull, "{{UTC}}", "2026-10-25T01:02:03.250Z");
  auto msgs = onvif::parsePullMessages(pull);
  ASSERT_TRUE(msgs);
  ASSERT_EQ(msgs->size(), 1u);
  const auto& m = (*msgs)[0];
  EXPECT_EQ(m.topic, "RuleEngine/CellMotionDetector/Motion");
  EXPECT_EQ(m.property_operation, "Changed");
  EXPECT_EQ(m.source["Rule"], "MyMotionDetectorRule");
  EXPECT_EQ(m.data["IsMotion"], "true");
  ASSERT_TRUE(m.utc_us);
  EXPECT_EQ(nvr::isoUtc(*m.utc_us), "2026-10-25T01:02:03.250000Z");
  auto empty = onvif::parsePullMessages(onvif_test::sample("pullpoint/tev_PullMessages.xml"));
  ASSERT_TRUE(empty);
  EXPECT_TRUE(empty->empty());
}

// 토픽 → 이벤트 종류(R5.4 대응표 · TTA T7). 세그먼트 단위 앞부분이 맞으면 같은 종류, 모르는 토픽은 other.
TEST(OnvifPullPoint, TopicKindMapping) {
  for (const char* t : {"VideoAnalytics/MotionDetection", "VideoSource/MotionAlarm", "RuleEngine/MotionRegionDetector/Motion",
                        "RuleEngine/CellMotionDetector/Motion", "VideoSource/MotionAlarm/Extra"})
    EXPECT_EQ(onvif::eventKind(t), "motion") << t;
  EXPECT_EQ(onvif::eventKind("Device/Trigger/DigitalInput"), "input");
  EXPECT_EQ(onvif::eventKind("Device/Trigger/Relay"), "relay");
  for (const char* t : {"VideoSource/GlobalSceneChange/ImagingService", "VideoSource/MotionAlarmX", "Device/Trigger",
                        "RuleEngine/TamperDetector/Tamper", ""})
    EXPECT_EQ(onvif::eventKind(t), "other") << t;

  auto active = [](json data) {
    onvif::NotificationInfo n;
    n.data = std::move(data);
    return onvif::notificationActive(n);
  };
  EXPECT_EQ(active({{"State", "true"}}), true);
  EXPECT_EQ(active({{"IsMotion", "false"}}), false);
  EXPECT_EQ(active({{"LogicalState", "active"}}), true);
  EXPECT_EQ(active({{"LogicalState", "inactive"}}), false);
  EXPECT_EQ(active({{"Other", "1"}}), true);
  EXPECT_EQ(active({{"State", "x"}}), std::nullopt);
  EXPECT_EQ(active(json::object()), std::nullopt);
}

TEST(OnvifPullPoint, DefaultsArePrdValues) {
  onvif::PullPointOptions o;
  EXPECT_EQ(o.termination, 60s);
  EXPECT_EQ(o.renew_before, 20s);
  EXPECT_EQ(o.pull_timeout, 5s);
  EXPECT_EQ(o.message_limit, 100);
  EXPECT_EQ(o.backoff, 30s);
}

// PropertyOperation 이 든 알림 하나(NotificationMessage) — 소스는 같은 영상 분석 규칙
std::string notification(const std::string& topic, const std::string& op, const std::string& item, const std::string& value,
                         const std::string& utc) {
  return "<wsnt:NotificationMessage><wsnt:Topic Dialect=\"http://www.onvif.org/ver10/tev/topicExpression/ConcreteSet\">tns1:" +
         topic + "</wsnt:Topic><wsnt:Message><tt:Message UtcTime=\"" + utc + "\" PropertyOperation=\"" + op +
         "\"><tt:Source><tt:SimpleItem Name=\"VideoSourceConfigurationToken\" Value=\"VideoSourceToken\"/></tt:Source>"
         "<tt:Data><tt:SimpleItem Name=\"" + item + "\" Value=\"" + value + "\"/></tt:Data></tt:Message></wsnt:Message>"
         "</wsnt:NotificationMessage>";
}

// 총괄 16:06(U-046 C4 · e2e s1-tile-maximize-main 16:03) — PropertyOperation="Initialized" 는 구독 · SetSynchronizationPoint 때
// 카메라가 알리는 지금 상태(ONVIF Core 상태 맞춤)라 새 일이 아니다: other 토픽의 Initialized 는 이벤트로 내지 않고, 이미 켜진
// 상태의 켜짐 재전송(구독 때 한 번 · 동기화 때 한 번)은 새 이벤트를 내지 않는다. 처음 받은 진행 중 켜짐 · Changed 는 그대로 낸다.
TEST(OnvifPullPoint, InitializedIsStateSyncNotNewEvents) {
  ASSERT_EQ(kc_init(), KC_OK);
  FakeEventDevice dev;
  Sink sink;
  auto sub = std::make_unique<onvif::PullPointSubscriber>(onvif::PullPointTarget{"cam-1", dev.eventsUrl(), "", "", 0, 10},
                                                          shortOptions(), sink.eventFn(), sink.persistFn());
  ASSERT_TRUE(nvr::test::waitUntil([&] { return dev.count("PullMessages") >= 1; }, 30s));
  const std::string motion = "RuleEngine/CellMotionDetector/Motion", tamper = "VideoSource/GlobalSceneChange/ImagingService",
                    field = "RuleEngine/FieldDetector/ObjectsInside";
  dev.pushMessages({
      notification(tamper, "Initialized", "State", "false", "2026-10-25T01:02:00Z"),
      notification(field, "Initialized", "IsInside", "false", "2026-10-25T01:02:00Z"),
      notification(motion, "Initialized", "IsMotion", "true", "2026-10-25T01:02:00Z"),  // 구독 때
      notification(tamper, "Initialized", "State", "false", "2026-10-25T01:02:01Z"),
      notification(field, "Initialized", "IsInside", "false", "2026-10-25T01:02:01Z"),
      notification(motion, "Initialized", "IsMotion", "true", "2026-10-25T01:02:01Z"),  // 동기화 때 재전송
      notification(motion, "Changed", "IsMotion", "false", "2026-10-25T01:02:05Z"),
      notification(tamper, "Changed", "State", "true", "2026-10-25T01:02:06Z"),  // other 의 실제 바뀜은 낸다
  });
  ASSERT_TRUE(nvr::test::waitUntil([&] { return !sink.ofType("other").empty(); }, 30s));
  const auto others = sink.ofType("other");
  ASSERT_EQ(others.size(), 1u) << "Initialized 가 other 이벤트로 저장됐다";
  EXPECT_EQ(others[0].data["property_operation"], "Changed");
  const auto motions = sink.ofType("motion");
  ASSERT_EQ(motions.size(), 2u) << "켜짐 재전송이 새 motion 이벤트가 됐다";
  EXPECT_EQ(motions[0].data["state"], "on");
  EXPECT_EQ(nvr::isoUtc(motions[0].start_us), "2026-10-25T01:02:00.000000Z");
  EXPECT_EQ(motions[1].data["state"], "off");
  EXPECT_EQ(nvr::isoUtc(motions[1].start_us), "2026-10-25T01:02:00.000000Z");  // 처음 켜진 시각
  EXPECT_EQ(nvr::isoUtc(motions[1].end_us), "2026-10-25T01:02:05.000000Z");
  EXPECT_EQ(sub->status()["notifications"], 8);  // 진단에는 받은 알림을 모두 센다
}

// 리뷰 5462 미리 읽기(총괄 16:19): 막는 것은 Initialized 재전송뿐 — 꺼짐을 놓친 뒤(구독 끊김 · 동기화에 꺼짐 없음) 온 실제
// Changed 켜짐은 새 이벤트이고, 그 뒤 꺼짐은 새 켜짐 시각부터다(옛 시작 시각으로 길게 잇지 않는다).
TEST(OnvifPullPoint, ChangedOnAfterMissedOffIsNewEvent) {
  ASSERT_EQ(kc_init(), KC_OK);
  FakeEventDevice dev;
  Sink sink;
  auto sub = std::make_unique<onvif::PullPointSubscriber>(onvif::PullPointTarget{"cam-1", dev.eventsUrl(), "", "", 0, 10},
                                                          shortOptions(), sink.eventFn(), sink.persistFn());
  ASSERT_TRUE(nvr::test::waitUntil([&] { return dev.count("PullMessages") >= 1; }, 30s));
  const std::string motion = "RuleEngine/CellMotionDetector/Motion";
  dev.pushMessages({
      notification(motion, "Changed", "IsMotion", "true", "2026-10-25T01:03:00Z"),
      notification(motion, "Changed", "IsMotion", "true", "2026-10-25T01:03:10Z"),  // 꺼짐을 놓쳤다
      notification(motion, "Changed", "IsMotion", "false", "2026-10-25T01:03:15Z"),
  });
  ASSERT_TRUE(nvr::test::waitUntil([&] {
    auto m = sink.ofType("motion");
    return !m.empty() && m.back().data["state"] == "off";
  }, 30s));
  const auto motions = sink.ofType("motion");
  ASSERT_EQ(motions.size(), 3u) << "꺼짐을 놓친 뒤 온 Changed 켜짐을 삼켰다";
  EXPECT_EQ(nvr::isoUtc(motions[1].start_us), "2026-10-25T01:03:10.000000Z");
  EXPECT_EQ(motions[2].data["state"], "off");
  EXPECT_EQ(nvr::isoUtc(motions[2].start_us), "2026-10-25T01:03:10.000000Z");  // 새 켜짐부터
  EXPECT_EQ(nvr::isoUtc(motions[2].end_us), "2026-10-25T01:03:15.000000Z");
}

// Create(PT6S) → SetSynchronizationPoint → PullMessages … → 종료 3초 전 Renew → 알림 전달 → 멈추면 Unsubscribe
TEST(OnvifPullPoint, SubscribeSyncPullRenewAndUnsubscribe) {
  ASSERT_EQ(kc_init(), KC_OK);
  FakeEventDevice dev;
  Sink sink;
  const int64_t offset_ms = 1500;  // 카메라 시계가 1.5초 빠르다
  auto sub = std::make_unique<onvif::PullPointSubscriber>(
      onvif::PullPointTarget{"cam-1", dev.eventsUrl(), "", "", offset_ms, 10}, shortOptions(), sink.eventFn(),
      sink.persistFn());
  ASSERT_TRUE(nvr::test::waitUntil([&] { return dev.count("Renew") >= 1; }, 30s));

  auto reqs = dev.requests();
  ASSERT_GE(reqs.size(), 3u);
  EXPECT_EQ(reqs[0].op, "CreatePullPointSubscription");
  EXPECT_EQ(reqs[0].requested, 6s);
  EXPECT_EQ(reqs[0].path, "/onvif/Events");
  EXPECT_EQ(reqs[1].op, "SetSynchronizationPoint");  // 구독 직후, 첫 Pull 전에
  EXPECT_EQ(reqs[2].op, "PullMessages");
  Clock::time_point renew_at;
  for (const auto& r : reqs) {
    if (r.op == "CreatePullPointSubscription") continue;
    // 카메라가 알린 주소(192.168.1.64)가 아니라 닿은 host:port 로 보내고, To · 참조 매개변수는 그대로 싣는다.
    EXPECT_EQ(r.path, "/onvif/subscription/1") << r.op;
    EXPECT_EQ(r.to, FakeEventDevice::advertised(1)) << r.op;
    EXPECT_EQ(r.subscription_id, "1") << r.op;
    if (r.op == "PullMessages") EXPECT_LE(r.requested, 1s);
    if (r.op == "Renew" && renew_at == Clock::time_point{}) {
      renew_at = r.at;
      EXPECT_EQ(r.requested, 6s);
    }
  }
  // 종료(6초) 3초 전 — 일찍 보내지 않고, 구독이 끝나기 전에 보낸다.
  auto since_create = std::chrono::duration_cast<std::chrono::milliseconds>(renew_at - reqs[0].at);
  EXPECT_GE(since_create, 2500ms);
  EXPECT_LT(since_create, 6s);

  dev.pushMotion();
  // 토픽 대응(R5.4 · T7): CellMotionDetector → motion, 값 true → state on
  ASSERT_TRUE(nvr::test::waitUntil([&] { return !sink.ofType("motion").empty(); }, 30s));
  auto ev = sink.ofType("motion")[0];
  EXPECT_EQ(ev.camera_id, "cam-1");
  EXPECT_EQ(ev.data["topic"], "RuleEngine/CellMotionDetector/Motion");
  EXPECT_EQ(ev.data["data"]["IsMotion"], "true");
  EXPECT_EQ(ev.data["state"], "on");
  // 메시지 UtcTime(01:02:03) 에서 카메라 시계 오차를 뺀 값
  EXPECT_EQ(nvr::isoUtc(ev.start_us + offset_ms * 1000), "2026-10-25T01:02:03.000000Z");
  EXPECT_EQ(sub->status()["state"], "subscribed");
  EXPECT_GE(sub->status()["renewals"].get<int>(), 1);

  sub.reset();  // 소멸 = 멈춤 → Unsubscribe 까지 끝낸다
  EXPECT_EQ(dev.count("Unsubscribe"), 1);
  EXPECT_EQ(dev.requests().back().path, "/onvif/subscription/1");
  std::lock_guard lk(sink.mu);
  ASSERT_EQ(sink.persisted.size(), 2u);
  EXPECT_EQ(sink.persisted[0]["address"], FakeEventDevice::advertised(1));
  EXPECT_TRUE(sink.persisted[1].is_null());
}

// 슬롯 부족 → camera.event_unavailable(바뀔 때 한 번) · backoff 뒤 다시 Create · 풀리면 구독
TEST(OnvifPullPoint, FailureEmitsUnavailableAndBacksOff) {
  ASSERT_EQ(kc_init(), KC_OK);
  FakeEventDevice dev;
  dev.failCreate("ter:MaxPullPointsReached");
  Sink sink;
  auto opts = shortOptions();
  onvif::PullPointSubscriber sub({"cam-2", dev.eventsUrl(), "", "", 0, 2}, opts, sink.eventFn(), sink.persistFn());
  // 두 번째 Create 도 거절돼 다시 backoff 에 들어갈 때까지
  ASSERT_TRUE(nvr::test::waitUntil(
      [&] { return dev.count("CreatePullPointSubscription") >= 2 && sub.status()["state"] == "unavailable"; }, 30s));

  auto reqs = dev.requests();
  EXPECT_GE(reqs[1].at - reqs[0].at, opts.backoff - 100ms);  // 다시 시도는 backoff 뒤
  auto st = sub.status();
  EXPECT_EQ(st["state"], "unavailable");
  EXPECT_EQ(st["reason"], "no_slot");
  EXPECT_GT(st["retry_at_us"].get<int64_t>(), 0);
  auto un = sink.ofType("camera.event_unavailable");
  ASSERT_EQ(un.size(), 1u);  // 두 번 실패해도 이벤트는 바뀔 때 한 번
  EXPECT_EQ(un[0].camera_id, "cam-2");
  EXPECT_EQ(un[0].data["reason"], "no_slot");
  EXPECT_EQ(un[0].data["retry_ms"], 1500);
  EXPECT_EQ(un[0].data["max_pullpoints"], 2);

  dev.failCreate("");
  ASSERT_TRUE(nvr::test::waitUntil([&] { return sub.status()["state"] == "subscribed"; }, 30s));
  EXPECT_EQ(sink.ofType("camera.event_unavailable").size(), 1u);
}

// 비밀번호가 틀린 등록 카메라 — 구독이 인증 거절로 3회 이어지면 5분 쉰다(RTSP 재연결과 같은 규칙 R3.4-5, 카메라 계정 잠금
// 방지). 30초 backoff 로 되풀이하면 시간당 자격 증명 240번이 나간다(U-053 같은 꼴).
TEST(OnvifPullPoint, AuthFailuresWaitLikeRtspReconnect) {
  ASSERT_EQ(kc_init(), KC_OK);
  FakeEventDevice dev;
  dev.rejectCredentials();
  Sink sink;
  auto opts = shortOptions();
  opts.backoff = 200ms;
  onvif::PullPointSubscriber sub({"cam-3", dev.eventsUrl(), "onvif", "wrong-password", 0, 2}, opts, sink.eventFn(),
                                 sink.persistFn());
  ASSERT_TRUE(nvr::test::waitUntil([&] { return dev.credentialRequests() >= 3; }, 30s));
  std::this_thread::sleep_for(2s);  // backoff 의 열 배 — 5분 쉬지 않으면 그동안 더 나간다
  EXPECT_EQ(dev.credentialRequests(), 3);
  auto st = sub.status();
  EXPECT_EQ(st["state"], "unavailable") << st.dump();
  EXPECT_EQ(st["reason"], "auth_failed") << st.dump();
  EXPECT_GE(st.value("retry_at_us", int64_t{0}) - nvr::nowUs(), int64_t{290'000'000}) << st.dump();  // 5분 쉼
}

// 맞는 비밀번호 카메라의 시동 — 같은 카메라의 RTSP 채널 셋이 자격 증명을 싣고 연결하는 중이라 인증 몫이 다 찼다(잠금은 아님).
// PullPoint 는 거짓 「인증 실패」(camera.event_unavailable auth_failed)를 내지 않고 짧게 기다렸다가 몫이 나면 바로 구독한다
// (리뷰 ed49 MINOR ① — 30초 backoff 로 물러나지 않는다).
TEST(OnvifPullPoint, BusyAuthBudgetIsNotReportedAsAuthFailure) {
  ASSERT_EQ(kc_init(), KC_OK);
  FakeEventDevice dev;
  Sink sink;
  auto& lock = nvr::server::ingest::CameraAuthLock::shared();
  const std::string cam = "cam-busy-" + nvr::Uuid::generate().str();
  for (int i = 0; i < 3; ++i) ASSERT_TRUE(lock.tryBegin(cam));  // RTSP 채널 셋이 연결 중
  auto opts = shortOptions();
  opts.backoff = 30s;  // 실 기본값 — 몫이 찼다고 여기로 물러나면 아래 5초 안에 구독하지 못한다
  onvif::PullPointSubscriber sub({cam, dev.eventsUrl(), "onvif", "right-password", 0, 2}, opts, sink.eventFn(),
                                 sink.persistFn());
  std::this_thread::sleep_for(500ms);
  EXPECT_EQ(dev.count("CreatePullPointSubscription"), 0);  // 몫이 없으면 보내지 않는다
  lock.reset(cam);  // RTSP 가 붙었다(맞는 비밀번호 — 연결 성공이 지운다)
  EXPECT_TRUE(nvr::test::waitUntil([&] { return sub.status()["state"] == "subscribed"; }, 5s)) << sub.status().dump();
  EXPECT_TRUE(sink.ofType("camera.event_unavailable").empty()) << sink.ofType("camera.event_unavailable")[0].data.dump();
}

// 앞 프로세스가 Unsubscribe 없이 끝나 구독 주소가 남아 있다 → 다시 시작하면 그 주소에 Unsubscribe 부터 하고 새로 구독한다.
// 새 주소는 capabilities.events.last_subscription 에 두고, 정상 종료(소멸)하면 Unsubscribe 하고 지운다.
TEST_F(PullPointManagerTest, RestartUnsubscribesLeftoverSubscriptionFirst) {
  FakeEventDevice dev;
  auto id = addCamera(dev.eventsUrl(), true,
                      {{"address", "http://192.168.1.64/onvif/subscription/old"},
                       {"reference_parameters",
                        "<dom0:SubscriptionId xmlns:dom0=\"http://www.axis.com/2009/event\">old</dom0:SubscriptionId>"}});
  {
    onvif::OnvifManager mgr(*db_, nullptr);
    mgr.setPullPointOptions(shortOptions());
    mgr.startupCheck();
    // 주소는 SetSynchronizationPoint 전에 저장하고, 상태는 그 뒤에 subscribed 가 된다 — 둘 다 기다린다.
    ASSERT_TRUE(nvr::test::waitUntil(
        [&] {
          auto s = lastSubscription(id);  // 남은 주소를 지운 뒤 새 주소를 쓰기 전에는 null 이다
          return s.is_object() && s.value("address", "") == FakeEventDevice::advertised(1) &&
                 mgr.eventStatus(id)["state"] == "subscribed";
        },
        30s));
    auto reqs = dev.requests();
    ASSERT_GE(reqs.size(), 2u);
    EXPECT_EQ(reqs[0].op, "Unsubscribe");
    EXPECT_EQ(reqs[0].path, "/onvif/subscription/old");
    EXPECT_EQ(reqs[0].subscription_id, "old");
    EXPECT_EQ(reqs[1].op, "CreatePullPointSubscription");
    EXPECT_EQ(mgr.eventStatus(id)["state"], "subscribed");
    EXPECT_EQ(lastSubscription(id)["reference_parameters"].get<std::string>().find("<dom0:SubscriptionId"), 0u);
  }
  EXPECT_EQ(dev.count("Unsubscribe"), 2);
  EXPECT_EQ(dev.requests().back().path, "/onvif/subscription/1");
  EXPECT_TRUE(lastSubscription(id).is_null());
  EXPECT_EQ(db::CameraRepo(*db_).get(id)->capabilities["events"]["ws_pullpoint"], true);  // 다른 키는 그대로
}

// lease 가 없으면(Standby) Create 를 보내지 않는다 · 녹화 대상 · ws_pullpoint 만 구독 · lease 를 잃으면 Unsubscribe
TEST_F(PullPointManagerTest, OnlyLeaseHolderSubscribesRecordedPullPointCameras) {
  FakeEventDevice dev;
  auto id = addCamera(dev.eventsUrl(), true);
  auto no_pp = addCamera(dev.eventsUrl(), false);
  std::atomic<bool> lease{false}, records{true};
  onvif::OnvifManager mgr(*db_, nullptr);
  auto opts = shortOptions();
  opts.reconcile_interval = 1h;  // 맞춤은 시험이 직접 부른다
  mgr.setPullPointOptions(opts);
  mgr.setLeaseHolder([&] { return lease.load(); });
  mgr.setRecordingFilter([&](const std::string& cam) { return cam != id || records.load(); });
  mgr.startupCheck();
  mgr.reconcileSubscriptions();
  EXPECT_EQ(mgr.eventStatus(id)["state"], "idle");
  EXPECT_TRUE(dev.requests().empty());  // Standby: 구독기를 만들지 않으므로 아무것도 보내지 않는다

  lease = true;
  records = false;  // 이 노드가 녹화하지 않는 카메라
  mgr.reconcileSubscriptions();
  EXPECT_EQ(mgr.eventStatus(id)["state"], "idle");
  EXPECT_TRUE(dev.requests().empty());

  records = true;
  mgr.reconcileSubscriptions();
  ASSERT_TRUE(nvr::test::waitUntil([&] { return mgr.eventStatus(id)["state"] == "subscribed"; }, 30s));
  EXPECT_EQ(mgr.eventStatus(no_pp)["state"], "idle");  // WSPullPointSupport 가 없는 카메라
  EXPECT_EQ(dev.count("CreatePullPointSubscription"), 1);

  lease = false;  // 역할 전환(Active → Standby)
  mgr.reconcileSubscriptions();
  EXPECT_EQ(dev.count("Unsubscribe"), 1);
  EXPECT_EQ(mgr.eventStatus(id)["state"], "idle");
  EXPECT_TRUE(lastSubscription(id).is_null());
}

// 서버 조립 배선(wirePullPoint, 작업 목록 N4): Standby(임대 없음)는 구독하지 않고, Active 는 녹화 대상 카메라만 구독해
// 받은 알림을 events.db(GET /events 가 읽는 EventIndex)에 둔다.
TEST_F(PullPointManagerTest, ServerWiringStoresEventsOnlyOnActiveForRecordedCameras) {
  FakeEventDevice dev;
  auto id = addCamera(dev.eventsUrl(), true);
  auto not_recorded = addCamera(dev.eventsUrl(), true);
  {
    auto c = db::CameraRepo(*db_).get(not_recorded).value();
    c.recording.mode = "off";
    db::CameraRepo(*db_).put(c, std::nullopt);
  }
  auto events = nvr::store::EventIndex::open(dir_.path() / "events.db");
  std::atomic<bool> active{false};
  onvif::OnvifManager mgr(*db_, nullptr);
  auto opts = shortOptions();
  opts.reconcile_interval = 1h;  // 맞춤은 시험이 직접 부른다
  mgr.setPullPointOptions(opts);
  onvif::wirePullPoint(mgr, *db_, *events, [&] { return active.load(); });
  mgr.startupCheck();
  mgr.reconcileSubscriptions();
  EXPECT_EQ(mgr.eventStatus(id)["state"], "idle");
  EXPECT_TRUE(dev.requests().empty());  // Standby

  active = true;
  mgr.reconcileSubscriptions();
  ASSERT_TRUE(nvr::test::waitUntil([&] { return mgr.eventStatus(id)["state"] == "subscribed"; }, 30s));
  EXPECT_EQ(mgr.eventStatus(not_recorded)["state"], "idle");  // recording.mode off
  EXPECT_EQ(dev.count("CreatePullPointSubscription"), 1);

  dev.pushMotion();
  nvr::store::EventIndex::Query q;
  q.cameras = {id};
  q.types = {"motion"};
  std::vector<dto::Event> found;
  ASSERT_TRUE(nvr::test::waitUntil([&] { return !(found = events->search(q).first).empty(); }, 30s));
  EXPECT_EQ(found[0].source, "onvif");
  EXPECT_EQ(found[0].data["state"], "on");
}

// R15 ③: identity_state=device_mismatch(장치 지문) 카메라에는 관리자가 확인할 때까지 구독(자격 증명이 실린다)을 하지 않는다 — 걸려 있던 구독도
// Unsubscribe 없이 놓는다(바뀐 장치로 자격 증명이 나가지 않게). 확인하면 다시 구독한다.
TEST_F(PullPointManagerTest, IdentityMismatchStopsSubscriptionWithoutContactingDevice) {
  FakeEventDevice dev;
  auto id = addCamera(dev.eventsUrl(), true);
  onvif::OnvifManager mgr(*db_, nullptr);
  auto opts = shortOptions();
  opts.reconcile_interval = 1h;
  mgr.setPullPointOptions(opts);
  mgr.startupCheck();
  ASSERT_TRUE(nvr::test::waitUntil([&] { return mgr.eventStatus(id)["state"] == "subscribed"; }, 30s));
  db::CameraRepo(*db_).updateFields(id, {{"identity_state", "device_mismatch"}});
  mgr.reconcileSubscriptions();
  EXPECT_EQ(mgr.eventStatus(id)["state"], "idle");
  EXPECT_EQ(dev.count("Unsubscribe"), 0);
  const auto n = dev.requests().size();
  mgr.reconcileSubscriptions();
  EXPECT_EQ(dev.requests().size(), n);

  db::CameraRepo(*db_).updateFields(id, {{"identity_state", "ok"}});
  mgr.reconcileSubscriptions();
  EXPECT_TRUE(nvr::test::waitUntil([&] { return mgr.eventStatus(id)["state"] == "subscribed"; }, 30s));
}

// R15 ② ④: 저장된 events 주소의 호스트가 지금 카메라 호스트와 다르면(주소를 바꾼 뒤 남은 옛 주소) 구독하지 않는다.
TEST_F(PullPointManagerTest, EventsAddressOnOtherHostIsNotUsed) {
  FakeEventDevice dev;
  auto id = addCamera(dev.eventsUrl(), true);
  db::CameraRepo(*db_).updateFields(id, {{"host", "192.0.2.10"}});
  onvif::OnvifManager mgr(*db_, nullptr);
  auto opts = shortOptions();
  opts.reconcile_interval = 1h;
  mgr.setPullPointOptions(opts);
  mgr.startupCheck();
  mgr.reconcileSubscriptions();
  EXPECT_EQ(mgr.eventStatus(id)["state"], "idle");
  EXPECT_TRUE(dev.requests().empty());
}

// 리뷰 B1: onvif_url 이 옛 호스트로 남아 있어도(클라이언트는 host 만 바꾼다) events 주소는 카메라 host 와 견준다 — 옛 onvif_url 과
// 견주면 새 비밀번호가 옛 호스트로 간다.
TEST_F(PullPointManagerTest, EventsAddressIsComparedWithCameraHostNotOldOnvifUrl) {
  FakeEventDevice dev;
  auto id = addCamera(dev.eventsUrl(), true);
  db::CameraRepo(*db_).updateFields(id, {{"host", "192.0.2.10"}, {"onvif_url", dev.eventsUrl()}});
  onvif::OnvifManager mgr(*db_, nullptr);
  auto opts = shortOptions();
  opts.reconcile_interval = 1h;
  mgr.setPullPointOptions(opts);
  mgr.startupCheck();
  mgr.reconcileSubscriptions();
  EXPECT_EQ(mgr.eventStatus(id)["state"], "idle");
  EXPECT_TRUE(dev.requests().empty());
}

// P3a(R15 ③): 구독(자격 증명이 실린다) 앞마다 인증 없는 EPR 을 저장값과 견준다. 장치가 바뀌었으면 장치에 아무것도 보내지 않고
// device_mismatch · 이벤트 · 감사 — 조사 경로와 같은 처리. EPR 을 얻지 못하면 구독하고 「확인 못함」 을 한 번 남긴다.
TEST_F(PullPointManagerTest, ReconnectChecksEndpointRefBeforeSendingCredentials) {
  FakeEventDevice dev;
  auto changed = addCamera(dev.eventsUrl(), true);
  db::CameraRepo(*db_).updateFields(changed, {{"endpoint_ref", "urn:uuid:old"}});
  onvif::OnvifManager mgr(*db_, nullptr);
  Sink sink;
  mgr.setEventSink(sink.eventFn());
  std::optional<std::string> reply = "urn:uuid:new";
  mgr.setIdentityGateOptions({.lookup = [&](const std::string&, const onvif::StoredIdentity&) {
    return onvif::ObservedIdentity{reply, std::nullopt};
  }});
  auto opts = shortOptions();
  opts.reconcile_interval = 1h;
  mgr.setPullPointOptions(opts);
  mgr.startupCheck();
  mgr.reconcileSubscriptions();
  ASSERT_TRUE(nvr::test::waitUntil([&] { return !sink.ofType("camera.identity_mismatch").empty(); }, 10s));
  EXPECT_EQ(db::CameraRepo(*db_).get(changed)->identity_state, "device_mismatch");
  EXPECT_EQ(sink.ofType("camera.identity_mismatch")[0].data["got"], "urn:uuid:new");
  EXPECT_TRUE(dev.requests().empty());  // 자격 증명이 실린 요청 0

  // EPR 무응답 → 구독은 하고 camera.identity_unverified 1
  FakeEventDevice dev2;
  auto silent = addCamera(dev2.eventsUrl(), true);
  db::CameraRepo(*db_).updateFields(silent, {{"endpoint_ref", "urn:uuid:silent"}});
  reply = std::nullopt;
  mgr.reconcileSubscriptions();
  ASSERT_TRUE(nvr::test::waitUntil([&] { return mgr.eventStatus(silent)["state"] == "subscribed"; }, 30s));
  ASSERT_EQ(sink.ofType("camera.identity_unverified").size(), 1u);
  EXPECT_EQ(sink.ofType("camera.identity_unverified")[0].camera_id, silent);
}

// 리뷰 ed99 A2: 불일치 기록(감사 · 이벤트)이 던져도 구독기 스레드가 프로세스를 끝내지 않고 자격 증명도 보내지 않는다.
TEST_F(PullPointManagerTest, MismatchRecordingFailureStillWithholdsCredentials) {
  FakeEventDevice dev;
  auto id = addCamera(dev.eventsUrl(), true);
  db::CameraRepo(*db_).updateFields(id, {{"endpoint_ref", "urn:uuid:old"}});
  onvif::OnvifManager mgr(*db_, nullptr);
  std::atomic<int> sink_calls{0};
  mgr.setEventSink([&](const dto::Event&) {
    ++sink_calls;
    throw std::runtime_error("events.db 쓰기 실패");
  });
  mgr.setIdentityGateOptions({.lookup = [](const std::string&, const onvif::StoredIdentity&) {
    return onvif::ObservedIdentity{"urn:uuid:new", std::nullopt};
  }});
  auto opts = shortOptions();
  opts.reconcile_interval = 1h;
  mgr.setPullPointOptions(opts);
  mgr.startupCheck();
  mgr.reconcileSubscriptions();
  ASSERT_TRUE(nvr::test::waitUntil([&] { return sink_calls >= 1; }, 10s));
  EXPECT_FALSE(mgr.preConnectCheck(id));  // 이미 device_mismatch
  EXPECT_EQ(db::CameraRepo(*db_).get(id)->identity_state, "device_mismatch");
  EXPECT_TRUE(dev.requests().empty());
}

// 리뷰 ed99-b(MINOR, 총괄 예외로 같이): 대조를 하지 못하면(예외 · DB 읽기 실패) 멈추지 않고 camera.event_unavailable
// (identity_check_failed) 뒤 backoff 만큼 물러났다 다시 묻는다 — 알람이 프로세스 재시작까지 끊기지 않게. 그동안 요청 0.
TEST(OnvifPullPoint, IdentityCheckFailureBacksOffAndRetries) {
  ASSERT_EQ(kc_init(), KC_OK);
  FakeEventDevice dev;
  Sink sink;
  std::atomic<int> calls{0};
  onvif::PullPointTarget t{"cam-r", dev.eventsUrl(), "", "", 0, 10};
  t.pre_check = [&]() -> onvif::PreCheck {
    if (++calls <= 2) throw std::runtime_error("nvr.db 읽기 실패");
    return onvif::PreCheck::Ok;
  };
  auto opts = shortOptions();
  onvif::PullPointSubscriber sub(std::move(t), opts, sink.eventFn(), sink.persistFn());
  ASSERT_TRUE(nvr::test::waitUntil([&] { return sub.status()["reason"] == "identity_check_failed"; }, 10s));
  EXPECT_TRUE(dev.requests().empty());
  ASSERT_TRUE(nvr::test::waitUntil([&] { return sub.status()["state"] == "subscribed"; }, 30s));
  EXPECT_GE(calls.load(), 3);
  ASSERT_EQ(sink.ofType("camera.event_unavailable").size(), 1u);
  EXPECT_EQ(sink.ofType("camera.event_unavailable")[0].data["reason"], "identity_check_failed");
}
