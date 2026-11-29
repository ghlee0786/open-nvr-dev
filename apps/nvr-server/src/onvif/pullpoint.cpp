#include "onvif/pullpoint.h"

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <optional>

#include "ingest/camera_auth.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "onvif/parsers.h"
#include "onvif/soap.h"

namespace nvr::server::onvif {

using nlohmann::json;
using std::chrono::milliseconds;
using Clock = std::chrono::steady_clock;

namespace {

constexpr const char* kCreateAction = "http://www.onvif.org/ver10/events/wsdl/EventPortType/CreatePullPointSubscriptionRequest";
constexpr const char* kPullAction = "http://www.onvif.org/ver10/events/wsdl/PullPointSubscription/PullMessagesRequest";
constexpr const char* kSyncAction =
    "http://www.onvif.org/ver10/events/wsdl/PullPointSubscription/SetSynchronizationPointRequest";
constexpr const char* kRenewAction = "http://docs.oasis-open.org/wsn/bw-2/SubscriptionManager/RenewRequest";
constexpr const char* kUnsubscribeAction = "http://docs.oasis-open.org/wsn/bw-2/SubscriptionManager/UnsubscribeRequest";

// 구독 주소로 보내는 요청은 WS-Addressing Action · To 와 참조 매개변수를 싣는다 — 이것으로 구독을 가리는 카메라가 있다.
// wsa 접두사는 봉투에 선언돼 있지 않아 요소마다 선언한다.
std::string addressing(const char* action, const std::string& to, const std::string& reference_parameters) {
  constexpr const char* ns = " xmlns:wsa=\"http://www.w3.org/2005/08/addressing\"";
  return std::string("<wsa:Action") + ns + ">" + action + "</wsa:Action><wsa:To" + ns + ">" + xmlEscape(to) +
         "</wsa:To>" + reference_parameters;
}

// 60000ms → "PT60S", 1500ms → "PT1.500S"
std::string isoDuration(milliseconds d) {
  const long long ms = std::max<long long>(d.count(), 1);
  if (ms % 1000 == 0) return "PT" + std::to_string(ms / 1000) + "S";
  char buf[48];
  std::snprintf(buf, sizeof buf, "PT%lld.%03lldS", ms / 1000, ms % 1000);
  return buf;
}

// 카메라는 구독 주소에 자기 쪽 IP(NAT · 다른 망)를 넣기도 한다 — host 가 events 주소와 다르면 events 주소의
// host:port 로 보낸다(우리가 실제로 닿은 HTTP 서버가 구독 관리자도 맡는다 — 자격 증명은 카메라가 알린 다른 호스트로 나가지 않는다, R15).
std::string reachable(const std::string& address, const std::string& events_url) {
  auto a = parseUrl(address);
  auto e = parseUrl(events_url);
  if (!a || !e) return address;
  if (a->host != e->host) {
    a->host = e->host;
    a->port = e->port;
  }
  return urlString(*a);
}

// 슬롯 부족(MaxPullPoints) — 카메라마다 Fault 문구가 달라 흔한 표현을 본다.
bool slotShortage(const SoapResult& r) {
  if (!r.fault) return false;
  std::string all = r.fault->subcode + " " + r.fault->reason;
  for (const char* k : {"MaxPullPoint", "MaxNotificationProducers", "TooMany", "OutOfResources"})
    if (all.find(k) != std::string::npos) return true;
  return false;
}

}  // namespace

std::string eventKind(std::string_view topic) {
  // 토픽은 세그먼트 단위로 앞부분이 맞으면 같다고 본다(뒤에 규칙 이름 등을 붙이는 카메라).
  auto under = [&](std::string_view prefix) {
    return topic.substr(0, prefix.size()) == prefix && (topic.size() == prefix.size() || topic[prefix.size()] == '/');
  };
  for (const char* t : {"VideoAnalytics/MotionDetection", "VideoSource/MotionAlarm", "RuleEngine/MotionRegionDetector/Motion",
                        "RuleEngine/CellMotionDetector/Motion"})
    if (under(t)) return "motion";
  if (under("Device/Trigger/DigitalInput")) return "input";
  if (under("Device/Trigger/Relay")) return "relay";
  return "other";
}

std::optional<bool> notificationActive(const NotificationInfo& n) {
  auto parse = [](const json& v) -> std::optional<bool> {
    if (v.is_boolean()) return v.get<bool>();
    if (!v.is_string()) return std::nullopt;
    std::string s = v.get<std::string>();
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (s == "true" || s == "1" || s == "active" || s == "on") return true;
    if (s == "false" || s == "0" || s == "inactive" || s == "off") return false;
    return std::nullopt;
  };
  if (!n.data.is_object()) return std::nullopt;
  for (const char* k : {"State", "IsMotion", "LogicalState", "Value"})
    if (auto it = n.data.find(k); it != n.data.end()) return parse(*it);
  for (const auto& [k, v] : n.data.items())
    if (auto b = parse(v)) return b;
  return std::nullopt;
}

PullPointSubscriber::PullPointSubscriber(PullPointTarget target, PullPointOptions opts, EventFn on_event,
                                         PersistFn persist)
    : target_(std::move(target)), opts_(opts), on_event_(std::move(on_event)), persist_(std::move(persist)) {
  status_ = {{"state", "starting"}, {"since_us", nvr::nowUs()}, {"notifications", 0}, {"renewals", 0}};
  thread_ = std::jthread([this](std::stop_token st) { run(st); });
}

PullPointSubscriber::~PullPointSubscriber() = default;  // thread_ 가 먼저 소멸하며 멈춤을 알리고 join 한다

json PullPointSubscriber::status() const {
  std::lock_guard lk(mu_);
  return status_;
}

void PullPointSubscriber::setState(const std::string& state, const std::string& reason, const std::string& detail,
                                   int64_t retry_at_us) {
  std::lock_guard lk(mu_);
  for (const char* k : {"reason", "detail", "retry_at_us", "address"}) status_.erase(k);
  status_["state"] = state;
  status_["since_us"] = nvr::nowUs();
  if (!reason.empty()) status_["reason"] = reason;
  if (!detail.empty()) status_["detail"] = detail;
  if (retry_at_us) status_["retry_at_us"] = retry_at_us;
}

void PullPointSubscriber::unavailable(const std::string& reason, const std::string& detail, milliseconds retry) {
  bool first;
  {
    std::lock_guard lk(mu_);
    first = !unavailable_reported_;
    unavailable_reported_ = true;
  }
  const int64_t retry_ms = (retry.count() ? retry : opts_.backoff).count();
  setState("unavailable", reason, detail, nvr::nowUs() + retry_ms * 1000);
  json data = {{"reason", reason}, {"detail", detail}, {"retry_ms", retry_ms}, {"max_pullpoints", target_.max_pullpoints}};
  nvr::log::json({{"level", "warn"}, {"event", "camera.event_unavailable"}, {"camera_id", target_.camera_id}, {"data", data}});
  // 이벤트는 사용 가능 → 불가로 바뀔 때만 낸다 — 계속 실패하는 카메라가 30초마다 이벤트를 쌓지 않게(로그는 매번).
  if (!first || !on_event_) return;
  nvr::dto::Event ev;
  ev.id = nvr::Uuid::generate().str();
  ev.camera_id = target_.camera_id;
  ev.type = "camera.event_unavailable";
  ev.severity = 2;
  ev.start_us = ev.end_us = nvr::nowUs();
  ev.source = "onvif";
  ev.data = std::move(data);
  on_event_(ev);
}

void PullPointSubscriber::run(std::stop_token st) {
  // PullMessages 는 Timeout 까지 붙잡혀 있으므로 HTTP 읽기 시한은 그보다 넉넉해야 한다.
  SoapClient soap(target_.username, target_.password, target_.time_offset_ms,
                  static_cast<int>((opts_.pull_timeout + milliseconds(10000)).count()));
  soap.setSecurity(target_.security);
  auto wait = [&](milliseconds d) {
    std::mutex m;
    std::condition_variable_any cv;
    std::unique_lock lk(m);
    cv.wait_for(lk, st, d, [] { return false; });
  };
  auto unsubscribe = [&](const std::string& address, const std::string& refs) {
    return soap.call(reachable(address, target_.events_url), "<wsnt:Unsubscribe/>", true,
                     addressing(kUnsubscribeAction, address, refs));
  };

  // 장치가 바뀌었으면 자격 증명을 보내지 않고 멈춘다(R15 ③) — 관리자가 확인할 때까지 reconcile 이 다시 띄우지 않는다.
  // true 면 보내도 된다. false 면 run 을 끝낸다(불일치 · 멈춤 요청).
  auto identityOk = [&] {
    while (!st.stop_requested()) {
      PreCheck r = PreCheck::Retry;
      std::string error = "장치 대조를 하지 못했다";
      try {  // 진입점 — 예외는 자격 증명을 보내지 않는 쪽으로(리뷰 ed99 A2)
        r = target_.pre_check ? target_.pre_check() : PreCheck::Ok;
      } catch (const std::exception& e) {
        error = e.what();
      }
      if (r == PreCheck::Ok) return true;
      if (r == PreCheck::Mismatch) {
        abandoned_ = true;
        setState("stopped", "identity_mismatch");
        return false;
      }
      nvr::log::json({{"level", "warn"}, {"event", "camera.identity_check_failed"}, {"camera_id", target_.camera_id}, {"error", error}});
      unavailable("identity_check_failed", error);
      wait(opts_.backoff);
    }
    return false;
  };
  if (!identityOk()) return;

  // 앞 프로세스가 비정상으로 끝나 남긴 구독 — 카메라 슬롯을 비우려고 한 번 해제를 시도한다(결과와 무관하게 지운다).
  if (target_.stale_subscription.is_object()) {
    auto r = unsubscribe(target_.stale_subscription.value("address", ""),
                         target_.stale_subscription.value("reference_parameters", ""));
    nvr::log::json({{"event", "onvif.pullpoint_stale_unsubscribe"}, {"camera_id", target_.camera_id}, {"ok", r.ok},
                    {"error", r.error}});
    if (persist_) persist_(nullptr);
  }

  const std::string create = "<tev:CreatePullPointSubscription><tev:InitialTerminationTime>" +
                             isoDuration(opts_.termination) +
                             "</tev:InitialTerminationTime></tev:CreatePullPointSubscription>";
  const std::string renew =
      "<wsnt:Renew><wsnt:TerminationTime>" + isoDuration(opts_.termination) + "</wsnt:TerminationTime></wsnt:Renew>";
  // 다음 Renew 시각 — 카메라가 알린 남은 시간(TerminationTime − CurrentTime, 둘 다 카메라 시계)에서 renew_before 를 뺀다.
  auto renewAt = [&](const PullPointSubscription& s) {
    milliseconds left = opts_.termination;
    if (s.current_us && s.termination_us) left = milliseconds((*s.termination_us - *s.current_us) / 1000);
    return Clock::now() + left - opts_.renew_before;
  };

  // 인증 거절(authRejected)은 카메라 잠금 하나에 센다 — RTSP 수집 · GOP 적용과 합쳐 kAuthFailLimit 번이면 kAuthLockMs 쉰다
  // (R3.4-5). 비밀번호가 틀린 카메라에 backoff 마다 자격 증명을 보내 계정을 잠그지 않게.
  auto& auth_lock = ingest::CameraAuthLock::shared();
  auto retryAfter = [&](bool locked) {
    return locked ? milliseconds(ingest::kAuthLockMs)
                  : std::max(opts_.backoff, milliseconds(auth_lock.remainingMs(target_.camera_id)));
  };

  bool first = true;
  while (!st.stop_requested()) {
    if (!first && !identityOk()) return;  // 첫 구독은 위에서 대조했다
    first = false;
    // 몫이 없으면 보내지 않는다. 잠금 중이면 알리고 남은 시간만큼, 다른 경로가 몫을 다 잡았을 뿐이면(자격 증명을 싣고 연결 중 —
    // 잠금 아님, 맞는 비밀번호 카메라의 시동) 거짓 「인증 실패」 없이 1초씩 기다린다(리뷰 ed49).
    bool begun = false;
    while (!st.stop_requested() && !(begun = auth_lock.tryBegin(target_.camera_id))) {
      if (const int64_t left = auth_lock.remainingMs(target_.camera_id); left > 0) {
        unavailable("auth_failed", "카메라 인증 잠금(RTSP · PullPoint · GOP 적용 거절 합계, R3.4-5)", milliseconds(left));
        wait(milliseconds(left));
      } else {
        wait(milliseconds(1000));
      }
    }
    if (!begun) break;
    setState("starting");
    auto r = soap.call(target_.events_url, create, true, addressing(kCreateAction, target_.events_url, ""));
    const bool auth = !r.ok && authRejected(r);
    bool locked = false;
    if (r.ok)
      auth_lock.reset(target_.camera_id);
    else
      locked = auth_lock.finish(target_.camera_id, auth, ingest::kAuthLockMs);
    auto sub = r.ok ? parseCreatePullPointSubscription(r.body) : std::nullopt;
    if (!sub) {
      const auto retry = retryAfter(locked);
      unavailable(auth ? "auth_failed" : slotShortage(r) ? "no_slot" : "subscribe_failed",
                  r.ok ? "CreatePullPointSubscription 응답을 해석하지 못했다" : r.error, retry);
      wait(retry);
      continue;
    }
    if (persist_) persist_({{"address", sub->address}, {"reference_parameters", sub->reference_parameters}});
    const std::string http = reachable(sub->address, target_.events_url);
    auto header = [&](const char* action) { return addressing(action, sub->address, sub->reference_parameters); };
    auto renew_at = renewAt(*sub);

    // 진행 중인 모션 · IO 상태를 Initialized 알림으로 다시 받는다. 못 해도 구독은 쓴다.
    if (auto s = soap.call(http, "<tev:SetSynchronizationPoint/>", true, header(kSyncAction)); !s.ok)
      nvr::log::json({{"level", "warn"}, {"event", "onvif.pullpoint_sync_failed"}, {"camera_id", target_.camera_id},
                      {"error", s.error}});
    setState("subscribed");
    {
      std::lock_guard lk(mu_);
      status_["address"] = sub->address;
      unavailable_reported_ = false;
    }
    nvr::log::json({{"event", "onvif.pullpoint_subscribed"}, {"camera_id", target_.camera_id}, {"address", sub->address}});

    std::string fail_reason, fail_detail;
    bool fail_auth = false;
    while (!st.stop_requested()) {
      const auto now = Clock::now();
      if (now >= renew_at) {
        auto rr = soap.call(http, renew, true, header(kRenewAction));
        auto rs = rr.ok ? parseRenew(rr.body) : std::nullopt;
        if (!rs) {
          fail_reason = "renew_failed";
          fail_detail = rr.ok ? "Renew 응답을 해석하지 못했다" : rr.error;
          fail_auth = !rr.ok && authRejected(rr);
          break;
        }
        renew_at = renewAt(*rs);
        std::lock_guard lk(mu_);
        status_["renewals"] = status_["renewals"].get<int>() + 1;
        continue;
      }
      // long-poll 이 Renew 시각을 넘기지 않게 Timeout 을 줄인다.
      auto t = std::min(opts_.pull_timeout, std::chrono::ceil<milliseconds>(renew_at - now));
      auto pr = soap.call(http,
                          "<tev:PullMessages><tev:Timeout>" + isoDuration(t) + "</tev:Timeout><tev:MessageLimit>" +
                              std::to_string(opts_.message_limit) + "</tev:MessageLimit></tev:PullMessages>",
                          true, header(kPullAction));
      auto msgs = pr.ok ? parsePullMessages(pr.body) : std::nullopt;
      if (!msgs) {
        fail_reason = "pull_failed";
        fail_detail = pr.ok ? "PullMessages 응답을 해석하지 못했다" : pr.error;
        fail_auth = !pr.ok && authRejected(pr);
        break;
      }
      for (const auto& n : *msgs) deliver(n);
    }
    // 멈춤이든 실패든 구독을 놓는다(실패면 카메라 슬롯을 비우려는 시도). 해제를 못 하면 주소를 남겨 다음 시작 때 다시 시도한다.
    if (abandoned_) break;
    auto u = unsubscribe(sub->address, sub->reference_parameters);
    if (u.ok && persist_) persist_(nullptr);
    if (st.stop_requested()) break;
    const auto retry = retryAfter(fail_auth && auth_lock.rejected(target_.camera_id, ingest::kAuthLockMs));
    unavailable(fail_auth ? "auth_failed" : fail_reason, fail_detail, retry);
    wait(retry);
  }
  setState("stopped");
}

void PullPointSubscriber::deliver(const NotificationInfo& n) {
  nvr::dto::Event ev;
  ev.id = nvr::Uuid::generate().str();
  ev.camera_id = target_.camera_id;
  ev.type = eventKind(n.topic);
  ev.severity = 1;
  // 이벤트 시각 = 메시지 UtcTime 을 우리 시계로 보정한 값(R5.4). 없으면 받은 시각.
  ev.start_us = ev.end_us = n.utc_us ? *n.utc_us - target_.time_offset_ms * 1000 : nvr::nowUs();
  ev.source = "onvif";
  ev.data = {{"topic", n.topic}, {"property_operation", n.property_operation}, {"source", n.source}, {"data", n.data}};
  {
    std::lock_guard lk(mu_);
    status_["notifications"] = status_["notifications"].get<int>() + 1;
    if (ev.type == "other") {
      auto& unknown = status_["unknown_topics"];
      if (!unknown.is_array()) unknown = json::array();
      if (unknown.size() < 20 && std::find(unknown.begin(), unknown.end(), n.topic) == unknown.end())
        unknown.push_back(n.topic);
    }
  }
  // Initialized = 구독 · SetSynchronizationPoint 때 카메라가 알리는 지금 상태(상태 맞춤, 새 일이 아니다) — 켜짐 · 꺼짐을 모르는
  // other 토픽은 이벤트로 내지 않는다(U-046 C4 e2e: 구독마다 두 번씩 other 이벤트가 몰려 타일 T3).
  if (ev.type == "other" && n.property_operation == "Initialized") return;
  if (ev.type != "other") {
    if (auto on = notificationActive(n)) {
      ev.data["state"] = *on ? "on" : "off";
      const std::string key = ev.type + "|" + n.source.dump();
      if (*on) {
        if (!active_.try_emplace(key, ev.start_us).second) {
          // 이미 켜져 있다: Initialized(동기화 재전송)면 처음 켜진 시각을 두고 새 이벤트를 내지 않는다.
          // Changed 면 꺼짐을 놓친 뒤의 실제 켜짐 — 새 이벤트이고, 다음 꺼짐은 이 시각부터다.
          if (n.property_operation == "Initialized") return;
          active_[key] = ev.start_us;
        }
      } else {
        auto it = active_.find(key);
        if (it == active_.end()) return;  // 켜짐 없이 온 꺼짐 — 끝낼 이벤트가 없다
        ev.start_us = std::min(it->second, ev.end_us);
        active_.erase(it);
      }
    }
  }
  if (on_event_) on_event_(ev);
}

}  // namespace nvr::server::onvif
