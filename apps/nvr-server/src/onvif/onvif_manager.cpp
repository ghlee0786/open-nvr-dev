#include "onvif/onvif_manager.h"

#include "onvif/nics.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <list>
#include <stdexcept>

#include <condition_variable>
#include <ctime>
#include <set>

#include "auth/audit_log.h"
#include "db/repos.h"
#include "ingest/audio_policy.h"
#include "ingest/camera_auth.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "onvif/discovery.h"
#include "onvif/parsers.h"
#include "onvif/probe.h"
#include "onvif/soap.h"

#include <pugixml.hpp>

namespace nvr::server::onvif {

using nlohmann::json;
using std::chrono::milliseconds;

namespace {

// µs → ISO 8601 서버 현지 시각 + 오프셋("2026-11-29T07:30:00+09:00") — 조사 결과 locked_until(U-054 K6)
std::string localIso8601(int64_t us) {
  const std::time_t t = static_cast<std::time_t>(us / 1'000'000);
  std::tm lt{};
#ifdef _WIN32
  localtime_s(&lt, &t);
#else
  localtime_r(&t, &lt);
#endif
  char buf[40];
  if (std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S%z", &lt) == 0) return {};
  std::string s(buf);
  if (s.size() >= 5) s.insert(s.size() - 2, ":");  // +0900 → +09:00
  return s;
}

constexpr auto kTimeOffsetInterval = std::chrono::hours(1);
constexpr int kEprLookupMs = 1500;

// 카메라 host:3702 로 유니캐스트 WS-Discovery Probe(인증 없음). IPv4 만 — 답이 없으면 nullopt.
std::optional<std::string> defaultEprLookup(const nvr::dto::Camera& c) {
  if (c.host.empty() || c.host.find_first_not_of("0123456789.") != std::string::npos) return std::nullopt;
  DiscoveryOptions o;
  o.multicast = false;
  o.targets = {c.host};
  for (const auto& d : discover(kEprLookupMs, o))
    if (d.ip == c.host && !d.endpoint_ref.empty()) return d.endpoint_ref;
  return std::nullopt;
}

std::string deviceUrl(const nvr::dto::Camera& c) {
  return c.onvif_url.empty() ? deviceServiceUrl(c.host, c.http_port) : c.onvif_url;
}

// rtsp_cache({"record":{…},"live":{…}}) 의 채널마다 sdp 를 지운다. 지운 것이 있으면 true.
bool dropSdp(json& cache) {
  bool changed = false;
  if (cache.is_object())
    for (auto& c : cache)
      if (c.is_object()) changed = c.erase("sdp") > 0 || changed;
  return changed;
}

// capabilities.events(없거나 객체가 아니면 빈 객체)
json eventsCaps(const json& caps) {
  if (caps.is_object())
    if (auto it = caps.find("events"); it != caps.end() && it->is_object()) return *it;
  return json::object();
}

}  // namespace

OnvifManager::OnvifManager(db::Database& db, ISecretBox* secrets, DiscoveryOptions discovery)
    : db_(db), secrets_(secrets), discovery_(std::move(discovery)) {}

void OnvifManager::stopPullPoints() {
  // 구독 맞춤을 먼저 멈춰 새 구독기가 생기지 않게 한 뒤 모두 Unsubscribe 한다.
  reconciler_.request_stop();
  if (reconciler_.joinable()) reconciler_.join();
  std::map<std::string, std::unique_ptr<PullPointSubscriber>> subs;
  {
    std::lock_guard lk(pp_mu_);
    subs.swap(subscribers_);
  }
  stopSubscribers(std::move(subs));
  std::lock_guard lk(pp_mu_);
  event_sink_ = nullptr;
}

OnvifManager::~OnvifManager() {
  stopPullPoints();
  std::map<std::string, std::jthread> workers;
  {
    std::lock_guard lk(mu_);
    workers.swap(workers_);
  }
  // 소멸 때 jthread 가 join 한다(조사 스레드는 끝날 때 mu_ 를 잡으므로 잠금 밖에서).
}

json OnvifManager::probeCamera(const std::string& id) {
  db::CameraRepo repo(db_);
  auto cam = repo.get(id);
  if (!cam) throw std::out_of_range("카메라가 없다: " + id);
  // 장치 지문이 저장값과 다르다고 확인을 기다리는 카메라(device_mismatch)와 카메라 host 와 다른 호스트의 장치 주소에는
  // 자격 증명을 보내지 않는다(R15 ② ③ · 결정 P(1)). TLS 불일치(mismatch)는 연결마다 자격 증명 전에 판정한다.
  const bool trusted = cam->identity_state != "device_mismatch" && ingest::credentialHostAllowed(deviceUrl(*cam), cam->host, cam->credential_hosts);
  ProbeTarget target{deviceUrl(*cam), trusted ? cam->username : "", trusted ? password(id) : "", securityFor(*cam)};
  target.expected = {cam->endpoint_ref, cam->mac, cam->serial, cam->hardware_id};
  if (!cam->endpoint_ref.empty()) {
    auto lookup = epr_lookup_ ? epr_lookup_ : EprLookup(defaultEprLookup);
    target.lookup_epr = [lookup, c = *cam] { return lookup(c); };
  }

  auto result = probeDevice(target, [&](const json& prog) {
    std::lock_guard lk(mu_);
    json p = prog;
    p["camera_id"] = id;
    p["state"] = "running";  // done 은 저장한 뒤에 알린다
    progress_[id] = std::move(p);
  });

  // 카메라당 인증 잠금(R3.4-5) 중이면 풀리는 시각(U-054 K6 — S9 「n 시 풀림」, ISO 8601 서버 현지 시각 + 오프셋)
  if (const int64_t left = ingest::CameraAuthLock::shared().remainingMs(id); left > 0)
    result["locked_until"] = localIso8601(nvr::nowUs() + left * 1000);
  if (result.contains("uri_rejected")) {
    nvr::log::json({{"level", "warn"}, {"event", "camera.uri_rejected"}, {"camera_id", id}, {"uris", result["uri_rejected"]}});
    auth::AuditEvent e;
    e.action = "camera.uri_rejected";
    e.category = "config";
    e.target = id;
    e.result = "denied";
    e.reason = "host_mismatch";
    e.detail = {{"host", cam->host}, {"uris", result["uri_rejected"]}};
    audit(std::move(e));
  }
  if (result.contains("identity_mismatch")) {
    // 바뀐 장치의 조사 결과는 저장하지 않는다 — 관리자가 확인(교체로 처리 · 다시 등록)할 때까지 자격 증명을 보내지 않는다.
    const json& m = result["identity_mismatch"];
    markIdentityMismatch(*cam, m, true);
    std::lock_guard lk(mu_);
    auto& p = progress_[id];
    p["state"] = "done";
    p["probe_state"] = "failed";
    p["error"] = "identity_mismatch";
    return result;
  }
  json cols = result;
  cols.erase("steps");
  cols.erase("uri_rejected");
  cols.erase("auth_failed");  // 결과에만 싣는 표시(R5.2 조사 인증 상한) — cameras 열이 아니다
  for (const char* k : {"elapsed_ms", "rtsp_auth", "basic_only", "locked_until"}) cols.erase(k);  // 결과에만(U-054 K6)
  // 장치 지문은 받은 값이 비면 저장된 값을 지우지 않는다(정확성 리뷰 J2) — GetNetworkInterfaces 를 막은 사용자 등급 · 일시 오류
  // 한 번으로 지문이 지워지면 그 뒤로 R15 ③ 대조가 조용히 꺼진다.
  for (const char* k : {"mac", "serial", "hardware_id", "endpoint_ref"})
    if (cols.contains(k) && cols[k].is_string() && cols[k].get_ref<const std::string&>().empty()) cols.erase(k);
  // 재조사로 프로파일 · 펌웨어가 바뀌었을 수 있다 — 캐시 SDP 를 지워 다음 연결이 DESCRIBE 부터 하게 한다(R3.4-1 ②).
  // 조사하는 동안 수집이 캐시를 새로 썼을 수 있어 지금 값을 다시 읽는다.
  {
    std::lock_guard lk(caps_mu_);
    if (auto now = repo.get(id)) {
      json cache = now->rtsp_cache;
      if (dropSdp(cache)) cols["rtsp_cache"] = cache;
      // 조사 결과는 capabilities 를 통째로 바꾸므로 구독기가 남긴 구독 주소를 옮겨 둔다.
      if (auto old = eventsCaps(now->capabilities); old.contains("last_subscription"))
        cols["capabilities"]["events"]["last_subscription"] = old["last_subscription"];
    }
    repo.updateFields(id, cols);
  }
  nvr::log::json({{"event", "onvif.probe"},
                  {"camera_id", id},
                  {"probe_state", result["probe_state"]},
                  {"steps", result["steps"]}});
  {
    std::lock_guard lk(mu_);
    auto& p = progress_[id];
    p["state"] = "done";
    p["probe_state"] = result["probe_state"];
    p["probed_us"] = result["probed_us"];
    offset_checked_[id] = std::chrono::steady_clock::now();  // 조사 1단계가 시각을 쟀다
  }
  return result;
}

void OnvifManager::markIdentityMismatch(const nvr::dto::Camera& cam, const json& m, bool abandon) {
  nvr::log::json({{"level", "warn"}, {"event", "camera.identity_mismatch"}, {"camera_id", cam.id}, {"mismatch", m}});
  if (cam.identity_state == "device_mismatch") return;
  db::CameraRepo(db_).updateFields(cam.id, {{"identity_state", "device_mismatch"}});
  auth::AuditEvent e;
  e.action = "camera.identity_mismatch";
  e.category = "security";
  e.target = cam.id;
  e.result = "denied";
  e.reason = "device_" + m.value("field", "");
  e.detail = m;
  audit(std::move(e));
  nvr::dto::Event ev;
  ev.camera_id = cam.id;
  ev.type = "camera.identity_mismatch";
  ev.severity = 3;
  ev.data = m;
  emitEvent(ev);
  if (abandon) abandonSubscriber(cam.id);
}

void OnvifManager::emitEvent(const nvr::dto::Event& in) {
  PullPointSubscriber::EventFn sink;
  {
    std::lock_guard lk(pp_mu_);
    sink = event_sink_;
  }
  if (!sink) return;
  nvr::dto::Event ev = in;
  ev.id = nvr::Uuid::generate().str();
  ev.start_us = ev.end_us = nvr::nowUs();
  ev.source = "onvif";
  sink(ev);
}

PreCheck OnvifManager::preConnectVerdict(const std::string& id) {
  // 수집 · 구독기 스레드의 진입점이다 — 예외로 프로세스를 끝내지 않는다. 판정 · 기록이 실패하면 자격 증명을 보내지 않는 쪽
  // (false + 경고)으로 끝낸다(리뷰 ed99 A2). 조회(네트워크) 실패는 대조 쪽이 「얻지 못함」(Unverified)으로 다룬다.
  IdentityVerdict v;
  std::optional<nvr::dto::Camera> cam;
  try {
    cam = db::CameraRepo(db_).get(id);
    if (!cam || cam->identity_state == "device_mismatch") return PreCheck::Mismatch;
    v = gate_->check(id, cam->host, {cam->endpoint_ref, cam->mac});
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "warn"}, {"event", "camera.identity_check_failed"}, {"camera_id", id}, {"error", e.what()}});
    return PreCheck::Retry;
  }
  if (v.kind == IdentityVerdict::Kind::Mismatch) {
    // 수집 스레드 · 구독기 스레드에서 오므로 구독기는 여기서 소멸시키지 않는다 — device_mismatch 를 본 reconcile 이 놓는다.
    // 기록(DB · 감사 · 이벤트)이 실패해도 자격 증명은 보내지 않는다.
    try {
      markIdentityMismatch(*cam, {{"field", v.field}, {"expected", v.expected}, {"got", v.got}, {"stage", "reconnect"}}, false);
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "warn"}, {"event", "camera.identity_check_failed"}, {"camera_id", id}, {"error", e.what()}});
    }
    return PreCheck::Mismatch;
  }
  if (v.kind == IdentityVerdict::Kind::Unverified && v.report) {
    nvr::log::json({{"level", "info"}, {"event", "camera.identity_unverified"}, {"camera_id", id}});
    nvr::dto::Event ev;
    ev.camera_id = id;
    ev.type = "camera.identity_unverified";
    ev.severity = 1;
    ev.data = {{"stage", "reconnect"}};
    try {
      emitEvent(ev);
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "warn"}, {"event", "camera.identity_check_failed"}, {"camera_id", id}, {"error", e.what()}});
    }
  }
  return PreCheck::Ok;
}

void OnvifManager::abandonSubscriber(const std::string& id) {
  std::lock_guard rl(reconcile_mu_);
  std::unique_ptr<PullPointSubscriber> sub;
  {
    std::lock_guard lk(pp_mu_);
    if (auto it = subscribers_.find(id); it != subscribers_.end()) {
      sub = std::move(it->second);
      subscribers_.erase(it);
      subscriber_keys_.erase(id);
    }
  }
  if (sub) sub->abandon();
}

void OnvifManager::audit(auth::AuditEvent e) {
  if (audit_) audit_->write(e);
}

std::optional<int64_t> OnvifManager::measureTimeOffset(const std::string& id) {
  db::CameraRepo repo(db_);
  auto cam = repo.get(id);
  if (!cam) throw std::out_of_range("카메라가 없다: " + id);
  SoapClient soap("", "");
  soap.setSecurity(securityFor(*cam));
  const int64_t t0 = nvr::nowUs();
  auto r = soap.call(deviceUrl(*cam), "<tds:GetSystemDateAndTime/>", false);
  const int64_t t1 = nvr::nowUs();
  {
    std::lock_guard lk(mu_);
    offset_checked_[id] = std::chrono::steady_clock::now();
  }
  auto camera_us = r.ok ? parseSystemDateAndTime(r.body) : std::nullopt;
  if (!camera_us) {
    nvr::log::json({{"level", "warn"}, {"event", "onvif.time_offset_failed"}, {"camera_id", id}, {"error", r.error}});
    return std::nullopt;
  }
  // 카메라는 왕복의 가운데쯤 시각을 읽었다고 본다(왕복 시간의 절반을 반영).
  const int64_t offset_ms = (*camera_us - (t0 + (t1 - t0) / 2)) / 1000;
  if (offset_ms != cam->time_offset_ms) repo.updateFields(id, {{"time_offset_ms", offset_ms}});
  return offset_ms;
}

void OnvifManager::refreshTimeOffsets() {
  const auto now = std::chrono::steady_clock::now();
  for (const auto& c : db::CameraRepo(db_).list()) {
    if (c.onvif_url.empty()) continue;
    {
      std::lock_guard lk(mu_);
      auto it = offset_checked_.find(c.id);
      if (it != offset_checked_.end() && now - it->second < kTimeOffsetInterval) continue;
    }
    try {
      measureTimeOffset(c.id);
    } catch (const std::exception&) {  // 그사이 지워진 카메라
    }
  }
}

void OnvifManager::invalidateSdp(const std::string& id) {
  db::CameraRepo repo(db_);
  auto cam = repo.get(id);
  if (!cam) return;
  json cache = cam->rtsp_cache;
  if (dropSdp(cache)) repo.updateFields(id, {{"rtsp_cache", cache}});
}

void OnvifManager::invalidateSdpForDevice(const std::string& device_url) {
  const auto u = parseUrl(device_url);
  if (!u) return;
  for (const auto& c : db::CameraRepo(db_).list())
    if (auto cu = parseUrl(deviceUrl(c)); cu && cu->host == u->host && cu->port == u->port) invalidateSdp(c.id);
}

std::string OnvifManager::cameraForDevice(const std::string& device_url) {
  const auto u = parseUrl(device_url);
  if (!u) return {};
  for (const auto& c : db::CameraRepo(db_).list())
    if (auto cu = parseUrl(deviceUrl(c)); cu && cu->host == u->host && cu->port == u->port) return c.id;
  return {};
}

void OnvifManager::probeAsync(const std::string& id) {
  std::jthread old;
  {
    std::lock_guard lk(mu_);
    auto p = progress_.find(id);
    if (p != progress_.end() && p->second.value("state", "") == "running" && workers_.count(id)) return;
    if (auto w = workers_.find(id); w != workers_.end()) {
      old = std::move(w->second);
      workers_.erase(w);
    }
    progress_[id] = {{"camera_id", id}, {"state", "running"}};
    workers_[id] = std::jthread([this, id] {
      try {
        probeCamera(id);
      } catch (const std::exception& e) {
        std::lock_guard lk2(mu_);
        progress_[id] = {{"camera_id", id}, {"state", "done"}, {"probe_state", "failed"}, {"error", e.what()}};
      }
    });
  }
  // 앞 조사 스레드는 이미 끝났다(state 가 running 이 아니다) — 잠금 밖에서 거둔다.
}

json OnvifManager::probeProgress(const std::string& id) {
  {
    std::lock_guard lk(mu_);
    if (auto p = progress_.find(id); p != progress_.end()) return p->second;
  }
  auto cam = db::CameraRepo(db_).get(id);
  if (!cam) throw std::out_of_range("카메라가 없다: " + id);
  return {{"camera_id", id},
          {"state", cam->probe_state.empty() ? "idle" : "done"},
          {"probe_state", cam->probe_state},
          {"probed_us", cam->probed_us}};
}

void OnvifManager::startupCheck() {
  {
    std::lock_guard lk(mu_);
    if (!refresher_.joinable())
      refresher_ = std::jthread([this](std::stop_token st) {
        std::mutex m;
        std::condition_variable_any cv;
        std::unique_lock lk2(m);
        while (!cv.wait_for(lk2, st, kTimeOffsetInterval, [&] { return st.stop_requested(); })) refreshTimeOffsets();
      });
  }
  {
    std::lock_guard lk(mu_);
    if (!reconciler_.joinable())
      reconciler_ = std::jthread([this](std::stop_token st) {
        milliseconds interval;
        {
          std::lock_guard lk2(pp_mu_);
          interval = pp_opts_.reconcile_interval;
        }
        std::mutex m;
        std::condition_variable_any cv;
        std::unique_lock lk2(m);
        do {
          try {
            reconcileSubscriptions();
          } catch (const std::exception& e) {
            nvr::log::json({{"level", "warn"}, {"event", "onvif.pullpoint_reconcile_failed"}, {"error", e.what()}});
          }
        } while (!cv.wait_for(lk2, st, interval, [&] { return st.stop_requested(); }));
      });
  }
  for (const auto& c : db::CameraRepo(db_).list())
    if (!c.onvif_url.empty() && c.probe_state.empty()) probeAsync(c.id);
}

std::string OnvifManager::password(const std::string& id) {
  std::string out;
  if (auto enc = db::CameraRepo(db_).passwordEnc(id); enc && !enc->empty()) {
    auto plain = secrets_ ? secrets_->open("nvr-cred|" + id, *enc) : std::nullopt;
    if (plain)
      out.assign(plain->begin(), plain->end());
    else
      nvr::log::json({{"event", "onvif.password_unavailable"}, {"camera_id", id}});
  }
  return out;
}

void OnvifManager::setSecurity(bool certified, auth::AuditLog* audit) {
  certified_ = certified;
  audit_ = audit;
}

SoapSecurity OnvifManager::probeSecurity() const {
  SoapSecurity s;
  s.certified = certified_;
  // 등록 전 조사(POST /discovery/probe)도 SOAP 호출마다 이름을 다시 풀어 검사하고 그 주소로 고정한다 — 라우트의 한 번 검사
  // 뒤 TTL 0 이름이 루프백 · 메타데이터 주소로 바뀌는 SSRF(보안 재리뷰 R1)를 막는다.
  if (scope_) s.check_address = [scope = scope_](const std::string& ip) { return scope->check(ip, 0); };
  return s;
}

SoapSecurity OnvifManager::securityFor(const nvr::dto::Camera& c) {
  SoapSecurity s;
  s.certified = certified_;
  s.tls.trust = c.tls_trust;
  s.tls.fingerprint = c.tls_fingerprint;
  s.tls.ca_pem = c.tls_ca_pem;
  s.tls.on_learn = [this, id = c.id](const std::string& fp) {
    try {
      ingest::storeLearnedFingerprint(db_, id, fp);
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "warn"}, {"event", "onvif.tls_tofu_failed"}, {"camera_id", id}, {"error", e.what()}});
    }
  };
  s.on_identity_mismatch = [this, id = c.id](const std::string& fp) {
    try {
      ingest::recordIdentityMismatch(db_, audit_, id, "onvif", fp);
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "warn"}, {"event", "onvif.identity_mismatch_failed"}, {"camera_id", id}, {"error", e.what()}});
    }
  };
  if (scope_) s.check_address = [scope = scope_](const std::string& ip) { return scope->check(ip, 0); };
  return s;
}

HttpBytes OnvifManager::fetchSnapshot(const nvr::dto::Camera& c, size_t max_bytes, int timeout_ms) {
  std::string uri;
  for (const std::string* want : {&c.live_profile, &c.record_profile, static_cast<const std::string*>(nullptr)})
    for (const auto& m : c.media_profiles)
      if (uri.empty() && !m.snapshot_uri.empty() && (!want || m.token == *want)) uri = m.snapshot_uri;
  if (uri.empty()) {
    HttpBytes out;
    out.error = "snapshot_uri 가 없다";
    return out;
  }
  SoapClient soap(c.username, password(c.id), 0, timeout_ms);
  soap.setSecurity(securityFor(c));
  return soap.getBytes(uri, max_bytes);
}

std::string OnvifManager::ptzCall(const nvr::dto::Camera& c, const std::string& body_xml) {
  return serviceSoap(c, "ptz", body_xml, nullptr);
}

std::string OnvifManager::serviceSoap(const nvr::dto::Camera& c, const std::string& service, const std::string& body_xml,
                                      std::string* reply) {
  const std::string url = c.services.is_object() && c.services.contains(service) && c.services[service].is_string()
                              ? c.services[service].get<std::string>()
                              : "";
  // 실패는 까닭과 함께 서버 로그에 한 줄(U-046 — 실카메라 PTZ 502 의 까닭이 남지 않았다). 응답 · 감사에는 까닭 낱말만 간다.
  auto failed = [&](const std::string& reason, const SoapResult* r) {
    std::string op = body_xml.substr(0, body_xml.find_first_of(" />", 1));  // 동작 요소 이름(접두사 뺌)
    if (!op.empty() && op[0] == '<') op.erase(0, 1);
    if (auto colon = op.find(':'); colon != std::string::npos) op.erase(0, colon + 1);
    nlohmann::json line = {{"level", "warn"}, {"event", "onvif.call_failed"}, {"camera_id", c.id}, {"service", service},
                           {"op", op}, {"reason", reason}};
    if (r) {
      line["http_status"] = r->http_status;
      line["error"] = r->error;
      if (r->fault) {
        line["fault_code"] = r->fault->code;
        line["fault_subcode"] = r->fault->subcode;
        line["fault_reason"] = r->fault->reason;
      }
    }
    nvr::log::json(line);
    return reason;
  };
  if (url.empty()) return failed("no_" + service + "_service", nullptr);
  if (c.identity_state == "device_mismatch" || !ingest::credentialHostAllowed(url, c.host, c.credential_hosts))
    return failed("untrusted", nullptr);
  SoapClient soap(c.username, password(c.id), c.time_offset_ms);
  soap.setSecurity(securityFor(c));
  const auto r = soap.call(url, body_xml);
  if (reply) *reply = r.body;
  if (r.ok) return "";
  // 홈 위치가 정해지지 않은 카메라(ONVIF ter:NoHomePosition — real-66)는 따로 알린다(U-046 · 총괄 00:20)
  if (r.fault && r.fault->subcode.ends_with("NoHomePosition")) return failed("no_home_position", &r);
  return failed(r.fault ? "fault" : "unreachable", &r);
}

namespace {

constexpr const char* kDegreesSpace = "http://www.onvif.org/ver10/tptz/PanTiltSpaces/SphericalPositionSpaceDegrees";

std::string_view localOf(std::string_view name) {
  const auto colon = name.find(':');
  return colon == std::string_view::npos ? name : name.substr(colon + 1);
}

pugi::xml_node childNamed(pugi::xml_node n, std::string_view local) {
  for (auto c = n.first_child(); c; c = c.next_sibling())
    if (c.type() == pugi::node_element && localOf(c.name()) == local) return c;
  return {};
}

pugi::xml_node findNamed(pugi::xml_node root, std::string_view local) {
  return root.find_node([&](pugi::xml_node n) { return n.type() == pugi::node_element && localOf(n.name()) == local; });
}

struct StringWriter : pugi::xml_writer {
  std::string out;
  void write(const void* data, size_t size) override { out.append(static_cast<const char*>(data), size); }
};

std::string fixed4(double v) {
  char b[32];
  std::snprintf(b, sizeof b, "%.4f", v);
  return b;
}

}  // namespace

std::string OnvifManager::pushPtzLimits(const nvr::dto::Camera& c) {
  const json lim = c.ptz_limits.is_object() ? c.ptz_limits : json::object();
  const json pan = lim.value("pan", json{-180, 180}), tilt = lim.value("tilt", json{-90, 90});
  std::string reason, reply;
  // ① 이동에 쓰는 프로파일(record_profile, 없으면 live_profile)에 묶인 PTZ 설정 token — Media1 GetProfile, 없으면 Media2
  const std::string profile = c.record_profile.empty() ? c.live_profile : c.record_profile;
  std::string token;
  pugi::xml_document doc;
  if (serviceSoap(c, "media", "<trt:GetProfile><trt:ProfileToken>" + xmlEscape(profile) + "</trt:ProfileToken></trt:GetProfile>",
                  &reply)
          .empty() &&
      doc.load_string(reply.c_str()))
    token = childNamed(findNamed(doc, "Profile"), "PTZConfiguration").attribute("token").as_string();
  else if (serviceSoap(c, "media2",
                       "<tr2:GetProfiles><tr2:Token>" + xmlEscape(profile) + "</tr2:Token><tr2:Type>PTZ</tr2:Type></tr2:GetProfiles>",
                       &reply)
               .empty() &&
           doc.load_string(reply.c_str()))
    token = childNamed(childNamed(findNamed(doc, "Profiles"), "Configurations"), "PTZ").attribute("token").as_string();
  if (token.empty()) reason = "no_profile_configuration";
  // ② 도 단위 공간과 그 범위(GetConfigurationOptions) — 없으면 도를 카메라 범위로 옮길 수 없다
  double range[4] = {0, 0, 0, 0};
  if (reason.empty()) {
    reason = serviceSoap(c, "ptz",
                         "<tptz:GetConfigurationOptions><tptz:ConfigurationToken>" + xmlEscape(token) +
                             "</tptz:ConfigurationToken></tptz:GetConfigurationOptions>",
                         &reply);
    bool found = false;
    if (reason.empty() && doc.load_string(reply.c_str()))
      for (auto sp : doc.select_nodes("//*[local-name()='AbsolutePanTiltPositionSpace']")) {
        const auto n = sp.node();
        if (std::string(childNamed(n, "URI").text().as_string()) != kDegreesSpace) continue;
        auto edge = [&](const char* axis, const char* e) { return childNamed(childNamed(n, axis), e).text().as_double(); };
        range[0] = edge("XRange", "Min"), range[1] = edge("XRange", "Max");
        range[2] = edge("YRange", "Min"), range[3] = edge("YRange", "Max");
        found = range[0] < range[1] && range[2] < range[3];
      }
    if (reason.empty() && !found) reason = "no_degrees_space";
  }
  // ③ 받은 설정을 그대로 두고 PanTiltLimits 만 바꿔 다시 보낸다(리뷰 t17t F1)
  if (reason.empty()) reason = serviceSoap(c, "ptz",
                                           "<tptz:GetConfiguration><tptz:PTZConfigurationToken>" + xmlEscape(token) +
                                               "</tptz:PTZConfigurationToken></tptz:GetConfiguration>",
                                           &reply);
  pugi::xml_node conf;
  if (reason.empty() && doc.load_string(reply.c_str())) conf = findNamed(doc, "PTZConfiguration");
  if (reason.empty() && (!conf || std::string(conf.attribute("token").as_string()) != token)) reason = "bad_configuration";
  if (reason.empty()) {
    pugi::xml_document out;
    auto node = out.append_copy(conf);
    for (auto a = conf.parent(); a; a = a.parent())  // 받은 응답의 이름공간 선언을 옮긴다(카메라마다 접두사가 다르다)
      for (auto at : a.attributes()) {
        const std::string_view name = at.name();
        if ((name == "xmlns" || name.rfind("xmlns:", 0) == 0) && !node.attribute(at.name())) node.append_attribute(at.name()) = at.value();
      }
    const auto first = childNamed(node, "NodeToken");
    const std::string_view fname = first ? first.name() : "tt:NodeToken";
    const std::string pre(fname.substr(0, fname.find(':') == std::string_view::npos ? 0 : fname.find(':') + 1));
    auto old = childNamed(node, "PanTiltLimits");
    pugi::xml_node at = old ? old : childNamed(node, "ZoomLimits") ? childNamed(node, "ZoomLimits") : childNamed(node, "Extension");
    auto pt = at ? node.insert_child_before((pre + "PanTiltLimits").c_str(), at) : node.append_child((pre + "PanTiltLimits").c_str());
    if (old) node.remove_child(old);
    auto r = pt.append_child((pre + "Range").c_str());
    r.append_child((pre + "URI").c_str()).text().set(kDegreesSpace);
    auto clampTo = [](double v, double lo, double hi) { return std::min(hi, std::max(lo, v)); };
    auto axis = [&](const char* tag, const json& want, double lo, double hi) {
      auto x = r.append_child((pre + tag).c_str());
      x.append_child((pre + "Min").c_str()).text().set(fixed4(clampTo(want[0].get<double>(), lo, hi)).c_str());
      x.append_child((pre + "Max").c_str()).text().set(fixed4(clampTo(want[1].get<double>(), lo, hi)).c_str());
    };
    axis("XRange", pan, range[0], range[1]);
    axis("YRange", tilt, range[2], range[3]);
    StringWriter w;
    node.print(w, "", pugi::format_raw);
    reason = serviceSoap(c, "ptz",
                         "<tptz:SetConfiguration>" + w.out + "<tptz:ForcePersistence>true</tptz:ForcePersistence></tptz:SetConfiguration>",
                         nullptr);
  }
  {
    std::lock_guard lk(caps_mu_);  // capabilities 읽고-고쳐-쓰기
    db::CameraRepo repo(db_);
    if (auto cam = repo.get(c.id)) {
      json all = cam->capabilities.is_object() ? cam->capabilities : json::object();
      json ptz = all.value("ptz", json::object());
      if (!ptz.is_object()) ptz = json::object();
      if (reason.empty())
        ptz["limits_applied"] = {{"pan", pan}, {"tilt", tilt}};
      else
        ptz.erase("limits_applied");
      all["ptz"] = std::move(ptz);
      repo.updateFields(c.id, {{"capabilities", all}});
    }
  }
  if (!reason.empty())
    nvr::log::json({{"level", "warn"}, {"event", "ptz.limits_push_failed"}, {"camera_id", c.id}, {"reason", reason}});
  return reason;
}

// ---- PullPoint ----

void OnvifManager::setLeaseHolder(std::function<bool()> holds) {
  std::lock_guard lk(pp_mu_);
  lease_holder_ = std::move(holds);
}

void OnvifManager::setRecordingFilter(std::function<bool(const std::string&)> records) {
  std::lock_guard lk(pp_mu_);
  recording_filter_ = std::move(records);
}

void OnvifManager::setEventSink(PullPointSubscriber::EventFn sink) {
  std::lock_guard lk(pp_mu_);
  event_sink_ = std::move(sink);
}

void OnvifManager::setPullPointOptions(PullPointOptions opts) {
  std::lock_guard lk(pp_mu_);
  pp_opts_ = opts;
}

void OnvifManager::saveSubscription(const std::string& id, const json& sub) {
  std::lock_guard lk(caps_mu_);
  db::CameraRepo repo(db_);
  auto cam = repo.get(id);
  if (!cam) return;
  json caps = cam->capabilities.is_object() ? cam->capabilities : json::object();
  json events = eventsCaps(caps);
  if (sub.is_null()) {
    if (!events.erase("last_subscription")) return;
  } else {
    events["last_subscription"] = sub;
  }
  caps["events"] = std::move(events);
  repo.updateFields(id, {{"capabilities", caps}});
}

void OnvifManager::stopSubscribers(std::map<std::string, std::unique_ptr<PullPointSubscriber>> subs) {
  // 모두에게 먼저 알려 Unsubscribe 가 동시에 나가게 한 뒤 하나씩 거둔다.
  for (auto& [id, s] : subs) s->requestStop();
  subs.clear();
}

void OnvifManager::reconcileSubscriptions() {
  std::lock_guard rl(reconcile_mu_);
  std::function<bool()> lease;
  std::function<bool(const std::string&)> filter;
  PullPointOptions opts;
  {
    std::lock_guard lk(pp_mu_);
    lease = lease_holder_;
    filter = recording_filter_;
    opts = pp_opts_;
  }
  // 담당 노드(녹화 위치 표의 현재 노드 · 이중화면 임대를 가진 Active)만 구독한다(R5.4). Standby 는 하나도 두지 않는다.
  const bool holds = !lease || lease();
  std::map<std::string, std::pair<PullPointTarget, std::string>> want;  // id → (대상, 바뀜 판단 키)
  std::set<std::string> mismatched;
  if (holds) {
    for (const auto& c : db::CameraRepo(db_).list()) {
      if (!c.enabled || (filter && !filter(c.id))) continue;
      if (c.identity_state == "device_mismatch") {  // 관리자가 확인할 때까지 자격 증명을 보내지 않는다(R15 ③)
        mismatched.insert(c.id);
        continue;
      }
      json ev = eventsCaps(c.capabilities);
      if (!ev.value("ws_pullpoint", false)) continue;
      std::string url = c.services.is_object() ? c.services.value("events", "") : "";
      if (url.empty()) continue;
      // 카메라 host 와 다른 호스트(주소를 바꾼 뒤 남은 옛 서비스 주소 포함)로는 보내지 않는다(R15 ② · 결정 P(1)).
      if (!ingest::credentialHostAllowed(url, c.host, c.credential_hosts)) continue;
      PullPointTarget t{c.id,    url, c.username, password(c.id), c.time_offset_ms, ev.value("max_pullpoints", 0),
                        nullptr, securityFor(c)};
      t.pre_check = [this, id = c.id] { return preConnectVerdict(id); };
      // 신뢰 규칙 · 지문이 바뀌면(관리자 · tofu 학습) 새 규칙으로 다시 구독한다.
      std::string key = url + "\n" + c.username + "\n" + t.password + "\n" + c.tls_trust + "\n" + c.tls_fingerprint +
                        "\n" + c.tls_ca_pem;
      want.emplace(c.id, std::make_pair(std::move(t), std::move(key)));
    }
  }

  std::map<std::string, std::unique_ptr<PullPointSubscriber>> drop;
  {
    std::lock_guard lk(pp_mu_);
    for (auto it = subscribers_.begin(); it != subscribers_.end();) {
      auto w = want.find(it->first);
      if (w == want.end() || w->second.second != subscriber_keys_[it->first]) {
        drop.emplace(it->first, std::move(it->second));
        subscriber_keys_.erase(it->first);
        it = subscribers_.erase(it);
      } else {
        want.erase(w);  // 그대로 둔다
        ++it;
      }
    }
  }
  for (auto& [id, s] : drop)
    if (mismatched.count(id)) s->abandon();
  stopSubscribers(std::move(drop));  // Unsubscribe 하고 구독 주소를 지운 뒤에

  for (auto& [cam_id, tk] : want) {
    const std::string id = cam_id;  // 람다가 잡는다(구조화 바인딩을 잡지 못하는 컴파일러가 있다)
    auto& t = tk.first;
    const auto& key = tk.second;
    // 남은 구독 주소는 앞 구독기를 멈춘 뒤에 읽는다 — 앞 프로세스가 비정상으로 끝나 남긴 것만 남아 있다.
    if (auto cam = db::CameraRepo(db_).get(id)) t.stale_subscription = eventsCaps(cam->capabilities).value("last_subscription", json());
    auto sub = std::make_unique<PullPointSubscriber>(
        std::move(t), opts,
        [this](const nvr::dto::Event& e) {
          PullPointSubscriber::EventFn sink;
          {
            std::lock_guard lk(pp_mu_);
            sink = event_sink_;
          }
          if (sink)
            sink(e);
          else if (e.type != "camera.event_unavailable")  // 이것은 구독기가 이미 로그로 남겼다
            nvr::log::json({{"event", e.type}, {"camera_id", e.camera_id}, {"start_us", e.start_us}, {"data", e.data}});
        },
        [this, id](const json& s) { saveSubscription(id, s); });
    std::lock_guard lk(pp_mu_);
    subscriber_keys_[id] = key;
    subscribers_[id] = std::move(sub);
  }
}

json OnvifManager::eventStatus(const std::string& id) {
  std::lock_guard lk(pp_mu_);
  auto it = subscribers_.find(id);
  return it == subscribers_.end() ? json{{"state", "idle"}} : it->second->status();
}

json OnvifManager::discover(int timeout_ms, const std::string& nic) {
  DiscoveryOptions opts = discovery_;
  if (!nic.empty()) {
    for (const auto& n : listNics())
      if (n.name == nic) opts.interface_ipv4 = n.address;
    if (opts.interface_ipv4.empty()) throw std::invalid_argument("서버에 없는 NIC: " + nic);
  }
  auto cams = db::CameraRepo(db_).list();
  json out = json::array();
  for (const auto& d : onvif::discover(timeout_ms, opts)) {
    json j = d;
    json kept = json::array(), rejected = json::array();
    for (const auto& x : d.xaddrs) {
      auto u = parseUrl(x);
      (u && u->host == d.ip ? kept : rejected).push_back(x);
    }
    j["xaddrs"] = kept;
    if (!rejected.empty()) j["xaddrs_rejected"] = rejected;
    std::string cam_id;
    for (const auto& c : cams)
      if ((!d.endpoint_ref.empty() && c.endpoint_ref == d.endpoint_ref) || c.host == d.ip) cam_id = c.id;
    j["camera_id"] = cam_id;
    out.push_back(std::move(j));
  }
  return out;
}

bool isVendorDefaultCredential(const std::string& username, const std::string& password) {
  // 제조사 출하 계정(Hikvision · Dahua · Axis · Hanwha · Uniview · Bosch · Panasonic 등에서 흔한 것)
  static const std::pair<const char*, const char*> kDefaults[] = {
      {"admin", "12345"}, {"admin", "admin"}, {"admin", ""},        {"admin", "1234"}, {"admin", "123456"},
      {"admin", "password"}, {"admin", "4321"}, {"admin", "9999"}, {"admin", "888888"}, {"root", "pass"},
      {"root", "root"},  {"root", ""},       {"service", "service"}, {"Admin", "1234"}, {"admin", "meinsm"}};
  for (const auto& [u, p] : kDefaults)
    if (username == u && password == p) return true;
  return false;
}

void wirePullPoint(OnvifManager& mgr, db::Database& db, nvr::store::EventIndex& events, std::function<bool()> holds,
                   std::function<void(const nvr::dto::Event&)> after_insert) {
  mgr.setLeaseHolder(std::move(holds));
  mgr.setRecordingFilter([&db](const std::string& id) {
    auto c = db::CameraRepo(db).get(id);
    return c && c->enabled && c->recording.mode != "off";
  });
  mgr.setEventSink([&events, after_insert = std::move(after_insert)](const nvr::dto::Event& e) {
    try {
      events.insert(e);
      if (after_insert) after_insert(e);
    } catch (const std::exception& ex) {
      nvr::log::json({{"level", "warn"}, {"cam", e.camera_id}, {"msg", "이벤트 저장 실패"}, {"detail", ex.what()}});
    }
  });
}

// ---- 라우트 ----

namespace {

using httplib::Request;
using httplib::Response;

json body(const Request& req) { return req.body.empty() ? json::object() : json::parse(req.body); }

// 조사(POST /discovery/probe)의 사용자당 동시 상한(R15)
constexpr int kProbesPerUser = 2;

struct ProbeSlots {
  std::mutex mu;
  std::map<std::string, int> running;  // user_id → 도는 조사 수
};

auth::AuditEvent discoveryEvent(const Request& req, const auth::Principal& p, const std::string& action,
                                const std::string& target, const std::string& result, const std::string& reason) {
  auth::AuditEvent e;
  e.action = action;
  e.category = "config";
  e.user_id = p.user_id;
  e.username = p.username;
  e.ip = req.remote_addr;
  e.target = target;
  e.result = result;
  e.reason = reason;
  return e;
}

// NTP 서버 주소(POST /discovery/ntp): IPv4 점 표기면 1, 호스트 이름(RFC 1123 — 영숫자 · '-' 라벨, 253자까지)이면 0, 아니면 -1.
int ntpServerKind(const std::string& s) {
  if (s.empty() || s.size() > 253) return -1;
  if (s.find_first_not_of("0123456789.") == std::string::npos) {
    int parts = 0;
    size_t i = 0;
    while (i <= s.size()) {
      size_t dot = std::min(s.find('.', i), s.size());
      if (dot == i || dot - i > 3 || std::stoi(s.substr(i, dot - i)) > 255) return -1;
      ++parts;
      i = dot + 1;
    }
    return parts == 4 ? 1 : -1;
  }
  size_t i = 0;
  while (i <= s.size()) {
    size_t dot = std::min(s.find('.', i), s.size());
    std::string label = s.substr(i, dot - i);
    if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') return -1;
    for (unsigned char c : label)
      if (!std::isalnum(c) && c != '-') return -1;
    i = dot + 1;
  }
  return 0;
}

// 검색 작업(scan_id → 결과). 최근 kKeep 개만 둔다.
struct ScanStore {
  static constexpr size_t kKeep = 16;
  std::mutex mu;
  std::map<std::string, json> scans;
  std::list<std::pair<std::string, std::jthread>> jobs;  // 오래된 것부터
};

}  // namespace

void registerRoutes(api::ApiServer& api, OnvifManager& mgr) {
  auto store = std::make_shared<ScanStore>();
  OnvifManager* m = &mgr;

  // 멀티캐스트 검색은 카메라 대역이 비어도 허용한다(R15).
  api.route("POST", "/api/v1/discovery/scan", "camera.discover",
            [store, m](const Request& req, Response& res, const auth::Principal& p) {
              const json in = body(req);
              int timeout_ms = std::clamp(in.value("timeout_ms", 3000), 500, 30000);
              // 검색 위치(S8-03): 서버 NIC 이름 — 없는 이름은 400(조용히 기본 경로로 보내지 않는다)
              const std::string nic = in.value("nic", "");
              if (!nic.empty()) {
                const auto nics = listNics();
                if (std::none_of(nics.begin(), nics.end(), [&](const Nic& n) { return n.name == nic; }))
                  return api::sendError(res, 400, "bad_request", "서버에 없는 NIC 이다: " + nic);
              }
              m->audit(discoveryEvent(req, p, "discovery.scan", nic.empty() ? "multicast" : "multicast " + nic, "ok", {}));
              std::string id = nvr::Uuid::generate().str();
              std::jthread old;
              {
                std::lock_guard lk(store->mu);
                if (store->jobs.size() >= ScanStore::kKeep) {
                  store->scans.erase(store->jobs.front().first);
                  old = std::move(store->jobs.front().second);
                  store->jobs.pop_front();
                }
                store->scans[id] = {{"scan_id", id}, {"state", "running"}, {"devices", json::array()}};
                store->jobs.emplace_back(id, std::jthread([store_raw = store.get(), m, id, timeout_ms, nic] {
                                           json devices = json::array();
                                           try {
                                             devices = m->discover(timeout_ms, nic);
                                           } catch (const std::invalid_argument&) {  // 그사이 NIC 이 사라졌다
                                           }
                                           std::lock_guard lk2(store_raw->mu);
                                           if (auto s = store_raw->scans.find(id); s != store_raw->scans.end()) {
                                             s->second["state"] = "done";
                                             s->second["devices"] = std::move(devices);
                                           }
                                         }));
              }
              api::sendJson(res, 202, {{"scan_id", id}, {"state", "running"}});
            });

  // 서버 NIC · 카메라 대역(S8-03 검색 위치) — {nics:[{name, address, cidr}], camera_subnets:[CIDR…]}
  api.route("GET", "/api/v1/system/nics", "camera.discover",
            [m](const Request&, Response& res, const auth::Principal&) {
              json nics = json::array();
              for (const auto& n : listNics()) nics.push_back({{"name", n.name}, {"address", n.address}, {"cidr", n.cidr}});
              api::sendJson(res, 200, {{"nics", nics}, {"camera_subnets", loadCameraSubnets(m->database()).subnets}});
            });

  api.route("GET", "/api/v1/discovery/:scan_id", "camera.discover",
            [store](const Request& req, Response& res, const auth::Principal&) {
              std::lock_guard lk(store->mu);
              auto s = store->scans.find(req.path_params.at("scan_id"));
              if (s == store->scans.end()) return api::sendError(res, 404, "not_found", "검색 작업이 없다");
              api::sendJson(res, 200, s->second);
            });

  // 등록 전 조사 — 저장하지 않는다. 대상(onvif_url 이 있으면 그 host:port)은 카메라 검색 범위 안이어야 한다(R15 — SSRF).
  auto slots = std::make_shared<ProbeSlots>();
  api.route("POST", "/api/v1/discovery/probe", "camera.discover",
            [m, slots](const Request& req, Response& res, const auth::Principal& p) {
              auto in = body(req);
              std::string host = in.value("host", "");
              std::string url = in.value("onvif_url", "");
              if (host.empty() && url.empty()) return api::sendError(res, 400, "bad_request", "host 가 필요하다");
              if (url.empty()) url = deviceServiceUrl(host, in.value("port", 80));
              if (const CameraScope* scope = m->cameraScope()) {
                if (auto why = scope->checkUrl(url)) {
                  m->audit(discoveryEvent(req, p, "discovery.probe", url, "denied", "out_of_camera_subnet"));
                  return api::sendError(res, 400, "out_of_camera_subnet", *why, {{"host", host.empty() ? url : host}});
                }
              }
              bool limited = false;
              {
                std::lock_guard lk(slots->mu);
                if (slots->running[p.user_id] >= kProbesPerUser)
                  limited = true;
                else
                  ++slots->running[p.user_id];
              }
              if (limited) {
                m->audit(discoveryEvent(req, p, "discovery.probe", url, "denied", "rate_limited"));
                return api::sendError(res, 429, "rate_limited", "사용자당 동시 조사는 2개까지다", {{"retry_after_s", 5}});
              }
              struct Release {
                ProbeSlots& s;
                std::string user;
                ~Release() {
                  std::lock_guard lk(s.mu);
                  if (--s.running[user] <= 0) s.running.erase(user);
                }
              } release{*slots, p.user_id};
              auto result = probeDevice({url, in.value("username", ""), in.value("password", ""), m->probeSecurity()});
              // 기본 비밀번호 의심(S8-05) — 넣은 계정이 제조사 기본 계정이고 카메라가 받았으면 플래그만 싣는다(비밀번호는 싣지 않는다).
              // 카메라가 그 계정을 받았는지는 인증이 드는 device 단계(GetDeviceInformation)가 ok 인지로 본다.
              const bool accepted = result.contains("steps") && result["steps"].size() > 1 &&
                                    result["steps"][1].value("status", "") == "ok";
              result["default_password"] = accepted && isVendorDefaultCredential(in.value("username", ""), in.value("password", ""));
              m->audit(discoveryEvent(req, p, "discovery.probe", url, result.value("probe_state", "") == "failed" ? "failed" : "ok",
                                      result.contains("uri_rejected") ? "host_mismatch" : ""));
              api::sendJson(res, 200, result);
            });

  // 조사 화면의 시각 권고 적용(S9-04) — 카메라 NTP 를 바꾸는 쓰기라 camera.manage. 대상은 조사와 같은 검색 범위 규칙.
  // 카메라 응답(Fault 글)은 그대로 내보내지 않고 사유 코드만(502 camera_failed{reason}). 성공 · 실패 모두 감사.
  api.route("POST", "/api/v1/discovery/ntp", "camera.manage", [m](const Request& req, Response& res, const auth::Principal& p) {
    auto in = body(req);
    std::string host = in.value("host", "");
    std::string url = in.value("onvif_url", "");
    const std::string server = in.value("ntp_server", "");
    if (host.empty() && url.empty()) return api::sendError(res, 400, "bad_request", "host 가 필요하다");
    const int kind = ntpServerKind(server);
    if (kind < 0) return api::sendError(res, 400, "bad_request", "ntp_server 는 IPv4 주소나 호스트 이름이어야 한다");
    if (url.empty()) url = deviceServiceUrl(host, in.value("port", 80));
    json detail{{"ntp_server", server}};
    auto event = [&](const std::string& result, const std::string& reason) {
      auto e = discoveryEvent(req, p, "discovery.ntp", url, result, reason);
      e.detail = detail;
      m->audit(std::move(e));
    };
    if (const CameraScope* scope = m->cameraScope()) {
      if (auto why = scope->checkUrl(url)) {
        event("denied", "out_of_camera_subnet");
        return api::sendError(res, 400, "out_of_camera_subnet", *why, {{"host", host.empty() ? url : host}});
      }
    }
    auto r = setCameraNtp({url, in.value("username", ""), in.value("password", ""), m->probeSecurity()}, server, kind == 1);
    if (r.error.empty()) detail["verified"] = r.verified;
    event(r.error.empty() ? "ok" : "failed", r.error);
    if (!r.error.empty()) {
      const char* msg = r.error == "auth"          ? "카메라가 계정을 거부했다"
                        : r.error == "unreachable" ? "카메라에 연결하지 못했다"
                        : r.error == "not_applied" ? "카메라가 NTP 설정을 받고도 반영하지 않았다"
                                                   : "카메라가 NTP 설정을 받지 않았다";
      return api::sendError(res, 502, "camera_failed", msg, {{"reason", r.error}});
    }
    api::sendJson(res, 200, {{"ntp_server", server},
                             {"offset_ms", r.offset_ms},
                             {"date_time_type", r.date_time_type},
                             {"verified", r.verified}});
  });

  // 조사 화면의 GOP 권고 적용 · 되돌리기(S9-04) — /discovery/ntp 와 같은 규칙(camera.manage · 검색 범위 · 감사 · 사유 코드만).
  api.route("POST", "/api/v1/discovery/encoder", "camera.manage", [m](const Request& req, Response& res, const auth::Principal& p) {
    auto in = body(req);
    std::string host = in.value("host", "");
    std::string url = in.value("onvif_url", "");
    const std::string profile = in.value("profile", "");
    if (host.empty() && url.empty()) return api::sendError(res, 400, "bad_request", "host 가 필요하다");
    const auto g = in.find("gov");
    if (profile.empty() || profile.size() > 64 || g == in.end() || !g->is_number_integer() || g->get<int64_t>() < 1 ||
        g->get<int64_t>() > 1000)
      return api::sendError(res, 400, "bad_request", "profile(64자까지)과 gov(1~1000 정수)가 필요하다");
    const int gov = g->get<int>();
    if (url.empty()) url = deviceServiceUrl(host, in.value("port", 80));
    auto event = [&](const std::string& result, const std::string& reason) {
      auto e = discoveryEvent(req, p, "discovery.encoder", url, result, reason);
      e.detail = {{"profile", profile}, {"gov", gov}};
      m->audit(std::move(e));
    };
    if (const CameraScope* scope = m->cameraScope()) {
      if (auto why = scope->checkUrl(url)) {
        event("denied", "out_of_camera_subnet");
        return api::sendError(res, 400, "out_of_camera_subnet", *why, {{"host", host.empty() ? url : host}});
      }
    }
    // 등록된 장치면 카메라 인증 잠금을 수집 · PullPoint 와 함께 센다(R3.4-5) — 잠금 중 · 몫이 없으면 카메라에 보내지 않는다.
    auto& auth_lock = ingest::CameraAuthLock::shared();
    const std::string cam_id = m->cameraForDevice(url);
    std::string error = "auth_locked";  // 몫이 없다 — 요청 계정이 아니라 등록 카메라의 잠금(또는 다른 연결이 확인 중)
    if (auth_lock.tryBegin(cam_id)) {
      error = setCameraGov({url, in.value("username", ""), in.value("password", ""), m->probeSecurity()}, profile, gov);
      if (error.empty())
        auth_lock.reset(cam_id);
      else
        auth_lock.finish(cam_id, error == "auth", ingest::kAuthLockMs);
    }
    event(error.empty() ? "ok" : "failed", error);
    if (error == "auth_locked")
      return api::sendError(res, 502, "camera_failed",
                            "카메라 계정 잠금을 막으려고 보내지 않았다 — 이 카메라의 인증 거절이 이어졌거나 다른 연결이 계정을 확인하는 중",
                            {{"reason", error}, {"retry_ms", std::max<int64_t>(1000, auth_lock.remainingMs(cam_id))}});
    if (!error.empty()) {
      const char* msg = error == "auth"          ? "카메라가 계정을 거부했다"
                        : error == "unreachable" ? "카메라에 연결하지 못했다"
                                                 : "카메라가 인코더 설정을 받지 않았다";
      return api::sendError(res, 502, "camera_failed", msg, {{"reason", error}});
    }
    m->invalidateSdpForDevice(url);  // R3.4-1 ① — 다음 RTSP 연결은 DESCRIBE 로 새 SDP 를 받는다
    api::sendJson(res, 200, {{"profile", profile}, {"gov", gov}});
  });

  api.route("POST", "/api/v1/cameras/:id/probe", "camera.manage",
            [m](const Request& req, Response& res, const auth::Principal&) {
              auto id = req.path_params.at("id");
              try {
                m->probeProgress(id);  // 카메라가 있는지 본다
              } catch (const std::out_of_range&) {
                return api::sendError(res, 404, "not_found", "카메라가 없다");
              }
              m->probeAsync(id);
              api::sendJson(res, 202, m->probeProgress(id));
            });

  api.route("GET", "/api/v1/cameras/:id/probe", "camera.manage",
            [m](const Request& req, Response& res, const auth::Principal&) {
              try {
                api::sendJson(res, 200, m->probeProgress(req.path_params.at("id")));
              } catch (const std::out_of_range&) {
                api::sendError(res, 404, "not_found", "카메라가 없다");
              }
            });
}

}  // namespace nvr::server::onvif
