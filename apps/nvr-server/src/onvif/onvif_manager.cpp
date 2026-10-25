#include "onvif/onvif_manager.h"

#include <algorithm>
#include <list>
#include <stdexcept>

#include <condition_variable>

#include "db/repos.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "onvif/discovery.h"
#include "onvif/parsers.h"
#include "onvif/probe.h"
#include "onvif/soap.h"

namespace nvr::server::onvif {

using nlohmann::json;

namespace {

constexpr auto kTimeOffsetInterval = std::chrono::hours(1);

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

}  // namespace

OnvifManager::OnvifManager(db::Database& db, ISecretBox* secrets, DiscoveryOptions discovery)
    : db_(db), secrets_(secrets), discovery_(std::move(discovery)) {}

OnvifManager::~OnvifManager() {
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

  std::string password;
  if (auto enc = repo.passwordEnc(id); enc && !enc->empty()) {
    auto plain = secrets_ ? secrets_->open("nvr-cred|" + id, *enc) : std::nullopt;
    if (plain)
      password.assign(plain->begin(), plain->end());
    else
      nvr::log::json({{"event", "onvif.password_unavailable"}, {"camera_id", id}});
  }
  ProbeTarget target{deviceUrl(*cam), cam->username, password};

  auto result = probeDevice(target, [&](const json& prog) {
    std::lock_guard lk(mu_);
    json p = prog;
    p["camera_id"] = id;
    p["state"] = "running";  // done 은 저장한 뒤에 알린다
    progress_[id] = std::move(p);
  });

  json cols = result;
  cols.erase("steps");
  // 재조사로 프로파일 · 펌웨어가 바뀌었을 수 있다 — 캐시 SDP 를 지워 다음 연결이 DESCRIBE 부터 하게 한다(R3.4-1 ②).
  // 조사하는 동안 수집이 캐시를 새로 썼을 수 있어 지금 값을 다시 읽는다.
  if (auto now = repo.get(id)) {
    json cache = now->rtsp_cache;
    if (dropSdp(cache)) cols["rtsp_cache"] = cache;
  }
  repo.updateFields(id, cols);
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

std::optional<int64_t> OnvifManager::measureTimeOffset(const std::string& id) {
  db::CameraRepo repo(db_);
  auto cam = repo.get(id);
  if (!cam) throw std::out_of_range("카메라가 없다: " + id);
  SoapClient soap("", "");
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
  for (const auto& c : db::CameraRepo(db_).list())
    if (!c.onvif_url.empty() && c.probe_state.empty()) probeAsync(c.id);
}

json OnvifManager::discover(int timeout_ms) {
  auto cams = db::CameraRepo(db_).list();
  json out = json::array();
  for (const auto& d : onvif::discover(timeout_ms, discovery_)) {
    json j = d;
    std::string cam_id;
    for (const auto& c : cams)
      if ((!d.endpoint_ref.empty() && c.endpoint_ref == d.endpoint_ref) || c.host == d.ip) cam_id = c.id;
    j["camera_id"] = cam_id;
    out.push_back(std::move(j));
  }
  return out;
}

// ---- 라우트 ----

namespace {

using httplib::Request;
using httplib::Response;

json body(const Request& req) { return req.body.empty() ? json::object() : json::parse(req.body); }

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

  api.route("POST", "/api/v1/discovery/scan", "camera.discover",
            [store, m](const Request& req, Response& res, const auth::Principal&) {
              int timeout_ms = std::clamp(body(req).value("timeout_ms", 3000), 500, 30000);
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
                store->jobs.emplace_back(id, std::jthread([store_raw = store.get(), m, id, timeout_ms] {
                                           json devices = m->discover(timeout_ms);
                                           std::lock_guard lk2(store_raw->mu);
                                           if (auto s = store_raw->scans.find(id); s != store_raw->scans.end()) {
                                             s->second["state"] = "done";
                                             s->second["devices"] = std::move(devices);
                                           }
                                         }));
              }
              api::sendJson(res, 202, {{"scan_id", id}, {"state", "running"}});
            });

  api.route("GET", "/api/v1/discovery/:scan_id", "camera.discover",
            [store](const Request& req, Response& res, const auth::Principal&) {
              std::lock_guard lk(store->mu);
              auto s = store->scans.find(req.path_params.at("scan_id"));
              if (s == store->scans.end()) return api::sendError(res, 404, "not_found", "검색 작업이 없다");
              api::sendJson(res, 200, s->second);
            });

  // 등록 전 조사 — 저장하지 않는다.
  api.route("POST", "/api/v1/discovery/probe", "camera.discover",
            [](const Request& req, Response& res, const auth::Principal&) {
              auto in = body(req);
              std::string host = in.value("host", "");
              std::string url = in.value("onvif_url", "");
              if (host.empty() && url.empty()) return api::sendError(res, 400, "bad_request", "host 가 필요하다");
              if (url.empty()) url = deviceServiceUrl(host, in.value("port", 80));
              api::sendJson(res, 200, probeDevice({url, in.value("username", ""), in.value("password", "")}));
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
