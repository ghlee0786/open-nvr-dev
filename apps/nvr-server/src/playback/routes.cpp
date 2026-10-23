#include "playback/routes.h"

#include <sqlite3.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include "nvrcore/time.h"

namespace nvr::server::playback {

using httplib::Request;
using httplib::Response;
using nlohmann::json;
namespace perm = nvr::perm;

namespace {

constexpr int64_t kDayUs = int64_t{86400} * 1000000;

std::vector<std::string> csv(const std::string& s) {
  std::vector<std::string> out;
  size_t pos = 0;
  while (pos <= s.size()) {
    const size_t comma = std::min(s.find(',', pos), s.size());
    if (comma > pos) out.push_back(s.substr(pos, comma - pos));
    pos = comma + 1;
  }
  return out;
}

template <class T>
std::optional<T> number(const std::string& s) {
  T v{};
  if (s.empty() || std::from_chars(s.data(), s.data() + s.size(), v).ptr != s.data() + s.size()) return std::nullopt;
  return v;
}

// 매개변수가 없으면 dflt, 있는데 숫자가 아니면 nullopt
template <class T>
std::optional<T> param(const Request& req, const char* name, std::optional<T> dflt = std::nullopt) {
  if (!req.has_param(name)) return dflt;
  return number<T>(req.get_param_value(name));
}

// 하루 중 시각: 초(정수) 또는 "HH:MM[:SS]"
std::optional<int> timeOfDay(const std::string& s) {
  if (auto v = number<int>(s)) return *v;
  int h = 0, m = 0, sec = 0;
  if (std::sscanf(s.c_str(), "%d:%d:%d", &h, &m, &sec) < 2) return std::nullopt;
  return h * 3600 + m * 60 + sec;
}

// R2.3 스키마는 계약이므로 RecIndex 에 없는 읽기 질의는 같은 연결(FULLMUTEX)로 직접 한다.
std::vector<std::string> column(nvr::store::RecIndex& index, const char* sql, const std::string& arg = {}) {
  std::vector<std::string> out;
  sqlite3_stmt* st = nullptr;
  if (sqlite3_prepare_v2(index.handle(), sql, -1, &st, nullptr) != SQLITE_OK) return out;
  if (!arg.empty()) sqlite3_bind_text(st, 1, arg.c_str(), static_cast<int>(arg.size()), SQLITE_TRANSIENT);
  while (sqlite3_step(st) == SQLITE_ROW)
    if (auto t = sqlite3_column_text(st, 0)) out.emplace_back(reinterpret_cast<const char*>(t));
  sqlite3_finalize(st);
  return out;
}

void timeline(nvr::store::RecIndex& index, auth::PermissionEvaluator& perms, const Request& req, Response& res,
              const auth::Principal& p) {
  const auto cams = csv(req.get_param_value("cameras"));
  const auto from = param<int64_t>(req, "from"), to = param<int64_t>(req, "to");
  const auto res_ms = param<int64_t>(req, "res_ms", int64_t{0});
  if (cams.empty() || !from || !to || *from >= *to || !res_ms || *res_ms < 0)
    return api::sendError(res, 400, "bad_request", "cameras · from · to(from < to) · res_ms 가 틀렸다");
  const int64_t merge_us = *res_ms * 1000, now = nvr::nowUs();
  json out = json::array();
  for (const auto& cam : cams) {
    if (!(perms.cameraPerms(p, cam) & perm::PLAYBACK)) continue;
    const int64_t lo = std::max(*from, perms.playbackFloorUs(p, cam, now));
    json spans = json::array(), events = json::array();
    if (lo < *to) {
      // res_ms 보다 짧은 틈은 이어 붙여 화면 해상도에 맞는 개수로 줄인다.
      for (const auto& s : index.spans(cam, 0, lo, *to)) {
        const int64_t b = std::max(s.start_us, lo), e = std::min(s.end_us, *to);
        if (e < b) continue;
        if (!spans.empty() && spans.back()[2] == s.kind && b - spans.back()[1].get<int64_t>() <= merge_us)
          spans.back()[1] = std::max(spans.back()[1].get<int64_t>(), e);
        else
          spans.push_back({b, e, s.kind});
      }
      for (const auto& [ts, type, id, sev] : index.eventMarks(cam, lo, *to)) events.push_back({ts, type, id, sev});
    }
    out.push_back({{"id", cam}, {"spans", spans}, {"events", events}});
  }
  if (out.empty()) return api::sendError(res, 403, "forbidden", "재생 권한이 있는 카메라가 없다");
  api::sendJson(res, 200, {{"cameras", out}});
}

void calendar(nvr::store::RecIndex& index, auth::PermissionEvaluator& perms, const Request& req, Response& res,
              const auth::Principal& p) {
  const std::string cam = req.get_param_value("camera"), month = req.get_param_value("month");
  const auto tz = param<int>(req, "tz_offset_min", 0);
  if (cam.empty() || !tz || month.size() != 7 || month[4] != '-' || !number<int>(month.substr(0, 4)) ||
      !number<int>(month.substr(5)))
    return api::sendError(res, 400, "bad_request", "camera 와 month(YYYY-MM) 가 필요하다");
  const int y = *number<int>(month.substr(0, 4)), m = *number<int>(month.substr(5));
  if (m < 1 || m > 12) return api::sendError(res, 400, "bad_request", "month 가 틀렸다");
  if (!(perms.cameraPerms(p, cam) & perm::PLAYBACK))
    return api::sendError(res, 403, "forbidden", "이 카메라의 재생 권한이 없다");
  const int64_t floor = perms.playbackFloorUs(p, cam, nvr::nowUs());
  json days = json::object();
  for (const auto& [key, v] : index.calendar(cam, y, m, *tz)) {
    bool rec = v.first;
    namespace chr = std::chrono;
    const chr::year_month_day ymd{chr::year{y}, chr::month{static_cast<unsigned>(m)},
                                  chr::day{static_cast<unsigned>(std::stoi(key.substr(8)))}};
    const int64_t ds = chr::duration_cast<chr::microseconds>(chr::sys_days{ymd}.time_since_epoch()).count() -
                       int64_t{*tz} * 60'000'000;
    // 재생 제한 이전은 녹화가 없는 것으로 보인다. 걸친 날은 하한 뒤에 녹화가 있는지 다시 본다.
    if (rec && ds < floor) rec = ds + kDayUs > floor && !index.spans(cam, 0, floor + 1, ds + kDayUs - 1).empty();
    days[key] = {{"rec", rec}, {"events", v.second}};
  }
  api::sendJson(res, 200, {{"days", days}});
}

void events(nvr::store::RecIndex& index, auth::PermissionEvaluator& perms, const Request& req, Response& res,
            const auth::Principal& p) {
  nvr::store::RecIndex::EventQuery q;
  const auto from = param<int64_t>(req, "from", int64_t{0});
  const auto to = param<int64_t>(req, "to", std::numeric_limits<int64_t>::max());
  const auto limit = param<int>(req, "limit", 100);
  const auto tz = param<int>(req, "tz_offset_min", 0);
  if (!from || !to || !limit || *limit < 1 || *limit > 1000 || !tz)
    return api::sendError(res, 400, "bad_request", "from · to · limit(1~1000) · tz_offset_min 이 틀렸다");
  q.from_us = *from;
  q.to_us = *to;
  q.limit = *limit;
  q.tz_offset_min = *tz;
  q.types = csv(req.get_param_value("types"));
  q.cursor = req.get_param_value("cursor");
  if (req.has_param("severity")) {
    auto sev = number<int>(req.get_param_value("severity"));
    if (!sev) return api::sendError(res, 400, "bad_request", "severity 가 틀렸다");
    q.min_severity = *sev;
  }
  if (req.has_param("acked")) {
    const auto a = req.get_param_value("acked");
    if (a != "true" && a != "false" && a != "1" && a != "0")
      return api::sendError(res, 400, "bad_request", "acked 는 true|false 이다");
    q.acked = a == "true" || a == "1";
  }
  for (const char* name : {"tod_from", "tod_to"}) {
    if (!req.has_param(name)) continue;
    auto t = timeOfDay(req.get_param_value(name));
    if (!t) return api::sendError(res, 400, "bad_request", std::string(name) + " 가 틀렸다");
    (name[4] == 'f' ? q.tod_from_s : q.tod_to_s) = *t;
  }

  const auto asked = csv(req.get_param_value("cameras"));
  const auto candidates = asked.empty() ? column(index, "SELECT DISTINCT camera_id FROM events") : asked;
  for (const auto& cam : candidates)
    if (perms.cameraPerms(p, cam) & perm::EVENT) q.cameras.push_back(cam);
  if (q.cameras.empty()) {
    if (!asked.empty()) return api::sendError(res, 403, "forbidden", "이벤트 권한이 있는 카메라가 없다");
    return api::sendJson(res, 200, {{"events", json::array()}, {"next_cursor", ""}});
  }
  try {
    auto [list, next] = index.searchEvents(q);
    api::sendJson(res, 200, {{"events", list}, {"next_cursor", next}});
  } catch (const std::invalid_argument&) {
    api::sendError(res, 400, "bad_request", "cursor 가 틀렸다");
  }
}

void ack(nvr::store::RecIndex& index, auth::PermissionEvaluator& perms, const Request& req, Response& res,
         const auth::Principal& p) {
  const std::string id = req.path_params.at("id");
  const auto cam = column(index, "SELECT camera_id FROM events WHERE id=?", id);
  if (cam.empty()) return api::sendError(res, 404, "not_found", "이벤트가 없다");
  if (!(perms.cameraPerms(p, cam[0]) & perm::EVENT))
    return api::sendError(res, 403, "forbidden", "이 카메라의 이벤트 권한이 없다");
  index.ackEvent(id, p.username, nvr::nowUs());
  api::sendJson(res, 200, {{"ok", true}});
}

}  // namespace

void registerRoutes(api::ApiServer& api, nvr::store::RecIndex& index, auth::PermissionEvaluator& perms) {
  using namespace std::placeholders;
  // 권한은 카메라마다 안에서 본다(전역 권한은 로그인만).
  api.route("GET", "/api/v1/recordings/timeline", "", std::bind(timeline, std::ref(index), std::ref(perms), _1, _2, _3));
  api.route("GET", "/api/v1/recordings/calendar", "", std::bind(calendar, std::ref(index), std::ref(perms), _1, _2, _3));
  api.route("GET", "/api/v1/events", "", std::bind(events, std::ref(index), std::ref(perms), _1, _2, _3));
  api.route("POST", "/api/v1/events/:id/ack", "", std::bind(ack, std::ref(index), std::ref(perms), _1, _2, _3));
}

}  // namespace nvr::server::playback
