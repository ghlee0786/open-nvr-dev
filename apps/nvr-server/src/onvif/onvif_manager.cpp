#include "onvif/onvif_manager.h"

#include <algorithm>
#include <list>
#include <stdexcept>

#include "db/repos.h"
#include "nvrcore/log.h"
#include "nvrcore/uuid.h"
#include "onvif/discovery.h"
#include "onvif/probe.h"

namespace nvr::server::onvif {

using nlohmann::json;

OnvifManager::OnvifManager(db::Database& db, ISecretBox* secrets) : db_(db), secrets_(secrets) {}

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
  ProbeTarget target{cam->onvif_url.empty() ? deviceServiceUrl(cam->host, cam->http_port) : cam->onvif_url,
                     cam->username, password};

  auto result = probeDevice(target, [&](const json& prog) {
    std::lock_guard lk(mu_);
    json p = prog;
    p["camera_id"] = id;
    p["state"] = "running";  // done 은 저장한 뒤에 알린다
    progress_[id] = std::move(p);
  });

  json cols = result;
  cols.erase("steps");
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
  }
  return result;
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
  for (const auto& c : db::CameraRepo(db_).list())
    if (!c.onvif_url.empty() && c.probe_state.empty()) probeAsync(c.id);
}

json OnvifManager::discover(int timeout_ms) {
  auto cams = db::CameraRepo(db_).list();
  json out = json::array();
  for (const auto& d : onvif::discover(timeout_ms)) {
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
