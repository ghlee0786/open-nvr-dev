#include "playback/routes.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <limits>
#include <map>
#include <set>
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

void timeline(nvr::store::RecIndex& index, auth::PermissionEvaluator& perms, const PeerTimeline* peers, const Request& req,
              Response& res, const auth::Principal& p) {
  const auto cams = csv(req.get_param_value("cameras"));
  const auto from = param<int64_t>(req, "from"), to = param<int64_t>(req, "to");
  const auto res_ms = param<int64_t>(req, "res_ms", int64_t{0});
  if (cams.empty() || !from || !to || *from >= *to || !res_ms || *res_ms < 0)
    return api::sendError(res, 400, "bad_request", "cameras · from · to(from < to) · res_ms 가 틀렸다");
  const int64_t merge_us = *res_ms * 1000, now = nvr::nowUs();
  json out = json::array();
  std::set<std::string> down;  // 이 요청에서 닿지 않은 노드 — 카메라마다 다시 기다리지 않는다(t183 5f12 리뷰 M2)
  for (const auto& cam : cams) {
    if (!(perms.cameraPerms(p, cam) & perm::PLAYBACK)) continue;
    const int64_t lo = std::max(*from, perms.playbackFloorUs(p, cam, now));
    json spans = json::array(), events = json::array(), elsewhere = json::array(), forbidden = json::array(),
         untrusted = json::array();
    // 재생 시간 제한 밖(PRD 1655 · 1961) — 클라이언트는 공백이 아니라 「권한 밖」 으로 그린다
    if (lo > *from) forbidden.push_back({*from, std::min(lo, *to)});
    if (lo < *to) {
      // 시각 신뢰 낮음(segments.time_flags bit0, R2.5) — 맞닿거나 겹치면 하나로
      for (const auto& s : index.segments(cam, 0, lo, *to)) {
        if (!(s.time_flags & 1)) continue;
        const int64_t b = std::max(s.start_us, lo), e = std::min(s.end_us, *to);
        if (e < b) continue;
        if (!untrusted.empty() && b <= untrusted.back()[1].get<int64_t>())
          untrusted.back()[1] = std::max(untrusted.back()[1].get<int64_t>(), e);
        else
          untrusted.push_back({b, e});
      }
      std::vector<std::tuple<int64_t, int64_t, int>> raw;  // (b, e, kind) — 자기 노드 + 닿은 다른 노드
      auto add = [&](int64_t s, int64_t e, int kind) {
        const int64_t b = std::max(s, lo), x = std::min(e, *to);
        if (x >= b) raw.emplace_back(b, x, kind);
      };
      for (const auto& s : index.spans(cam, 0, lo, *to)) add(s.start_us, s.end_us, s.kind);
      // 다른 노드 구간(녹화 위치 표) — 노드마다 한 번 묻는다. 닿지 않으면 위치 표 구간 그대로 elsewhere(R7.5)
      if (peers && peers->locations) {
        std::map<std::string, std::vector<std::pair<int64_t, int64_t>>> by_node;
        for (const auto& [node, f, t] : peers->locations(cam, lo, *to))
          if (node != peers->self) by_node[node].emplace_back(f, t < 0 ? now : t);
        for (const auto& [node, rows] : by_node) {
          const auto got = peers->fetch && !down.count(node) ? peers->fetch(node, cam, lo, *to) : std::nullopt;
          if (!got) down.insert(node);
          if (got && got->is_array()) {
            for (const auto& s : *got)
              if (s.is_array() && s.size() == 3 && s[0].is_number_integer() && s[1].is_number_integer() && s[2].is_number_integer())
                add(s[0].get<int64_t>(), s[1].get<int64_t>(), s[2].get<int>());
            continue;
          }
          for (const auto& [f, t] : rows)
            if (const int64_t b = std::max(f, lo), e = std::min(t, *to); e >= b) elsewhere.push_back({b, e, node});
        }
      }
      std::sort(raw.begin(), raw.end());
      // res_ms 보다 짧은 틈은 이어 붙여 화면 해상도에 맞는 개수로 줄인다(겹치는 구간도 하나로).
      for (const auto& [b, e, kind] : raw) {
        if (!spans.empty() && spans.back()[2] == kind && b - spans.back()[1].get<int64_t>() <= merge_us)
          spans.back()[1] = std::max(spans.back()[1].get<int64_t>(), e);
        else
          spans.push_back({b, e, kind});
      }
      for (const auto& [ts, type, id, sev] : index.events().marks(cam, lo, *to)) events.push_back({ts, type, id, sev});
    }
    // max(가장 이른 녹화 시작, 재생 제한 하한) — 클라이언트는 그 앞을 장애 공백이 아니라 「녹화 전」 으로 그린다(ui 시연 결함 3).
    // 하한 앞에서 끊기고 하한 뒤 다시 시작했어도 하한이다 — 그 사이는 장애 공백이다(t183 1b1a 리뷰 정정 MAJOR 1).
    const int64_t floor = perms.playbackFloorUs(p, cam, now);
    json since;
    if (auto first = index.nextSegment(cam, 0, std::numeric_limits<int64_t>::min())) since = std::max(first->start_us, floor);
    // 다른 노드의 더 이른 녹화(전환 뒤 옛 노드 — 녹화 위치 표)도 본다 — 하한 앞에서 끝난 행도
    if (peers && peers->locations)
      for (const auto& [node, f, t] : peers->locations(cam, std::numeric_limits<int64_t>::min(), std::numeric_limits<int64_t>::max()))
        if (node != peers->self && (since.is_null() || std::max(f, floor) < since.get<int64_t>())) since = std::max(f, floor);
    out.push_back({{"id", cam},
                   {"spans", spans},
                   {"events", events},
                   {"recording_since_us", since},
                   {"elsewhere", elsewhere},
                   {"forbidden", forbidden},
                   {"untrusted", untrusted}});
  }
  if (out.empty()) return api::sendError(res, 403, "forbidden", "재생 권한이 있는 카메라가 없다");
  api::sendJson(res, 200, {{"cameras", out}});
}

void calendar(nvr::store::RecIndex& index, auth::PermissionEvaluator& perms,
              const std::function<int(const std::string&)>& retention_days, const Request& req, Response& res,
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
  const int64_t now = nvr::nowUs(), floor = perms.playbackFloorUs(p, cam, now);
  // 보존 기간이 지나 녹화가 지워진 날(정리 기준과 같다 — storage_manager: end < now − 보존일). 그 날 녹화가 남았으면(만료 미룸 ·
  // 떨어진 볼륨 · 증거 잠금) purged 가 아니다 — 달력에서 고를 수 있게(리뷰 a881 MINOR 1)
  const int keep = retention_days ? retention_days(cam) : nvr::dto::RecordingSettings{}.retention_days;
  json days = json::object();
  auto counts = index.events().calendar(cam, y, m, *tz);
  for (const auto& [key, has_rec] : index.calendar(cam, y, m, *tz)) {
    bool rec = has_rec;
    namespace chr = std::chrono;
    const chr::year_month_day ymd{chr::year{y}, chr::month{static_cast<unsigned>(m)},
                                  chr::day{static_cast<unsigned>(std::stoi(key.substr(8)))}};
    const int64_t ds = chr::duration_cast<chr::microseconds>(chr::sys_days{ymd}.time_since_epoch()).count() -
                       int64_t{*tz} * 60'000'000;
    // 재생 제한 이전은 녹화가 없는 것으로 보인다. 걸친 날은 하한 뒤에 녹화가 있는지 다시 본다.
    if (rec && ds < floor) rec = ds + kDayUs > floor && !index.spans(cam, 0, floor + 1, ds + kDayUs - 1).empty();
    days[key] = {{"rec", rec},
                 {"events", counts[key]},
                 {"allowed", ds + kDayUs > floor},  // 재생 시간 제한 안에 걸친 날
                 {"purged", !has_rec && keep > 0 && ds + kDayUs <= now - int64_t{keep} * kDayUs}};
  }
  api::sendJson(res, 200, {{"days", days}});
}

void events(nvr::store::RecIndex& index, auth::PermissionEvaluator& perms, const api::AlarmStore* alarms,
            const Request& req, Response& res, const auth::Principal& p) {
  auto& store = index.events();
  nvr::store::EventIndex::Query q;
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
  // dow — 1=월 … 7=일, 「1-5」 · 「1,3」 · 「1-3,6」(PRD 1960)
  if (req.has_param("dow")) {
    int mask = 0;
    for (const auto& part : csv(req.get_param_value("dow"))) {
      const size_t dash = part.find('-');
      const auto a = number<int>(part.substr(0, dash));
      const auto b = dash == std::string::npos ? a : number<int>(part.substr(dash + 1));
      if (!a || !b || *a < 1 || *b > 7 || *a > *b) return api::sendError(res, 400, "bad_request", "dow 가 틀렸다(1=월 … 7=일)");
      for (int d = *a; d <= *b; ++d) mask |= 1 << (d - 1);
    }
    if (mask == 0) return api::sendError(res, 400, "bad_request", "dow 가 틀렸다(1=월 … 7=일)");
    q.dow_mask = mask;
  }
  const auto facet_names = csv(req.get_param_value("facets"));
  for (const auto& f : facet_names)
    if (f != "hour" && f != "type") return api::sendError(res, 400, "bad_request", "facets 는 hour · type 이다");

  const auto asked = csv(req.get_param_value("cameras"));
  const auto candidates = asked.empty() ? store.cameras() : asked;
  for (const auto& cam : candidates)
    if (perms.cameraPerms(p, cam) & perm::EVENT) q.cameras.push_back(cam);
  if (q.cameras.empty()) {
    if (!asked.empty()) return api::sendError(res, 403, "forbidden", "이벤트 권한이 있는 카메라가 없다");
    json body = {{"events", json::array()}, {"next_cursor", ""}};
    if (!facet_names.empty()) {  // 응답 모양은 facets 를 물으면 늘 같다(리뷰 a881 MINOR 2)
      body["total"] = 0;
      json fc = json::object();
      for (const auto& name : facet_names) {
        if (name == "hour") fc["hour"] = std::vector<int64_t>(24, 0);
        if (name == "type") fc["type"] = json::object();
      }
      body["facets"] = std::move(fc);
    }
    return api::sendJson(res, 200, body);
  }
  try {
    auto [list, next] = store.search(q);
    json out = json::array();
    for (const auto& ev : list) {
      json e = ev;
      if (alarms) alarms->annotate(e);
      out.push_back(std::move(e));
    }
    json body = {{"events", std::move(out)}, {"next_cursor", next}};
    if (!facet_names.empty()) {
      // 거른 결과 전체(쪽 아님)의 건수 · 분포(PRD 1960)
      const auto f = store.facets(q);
      body["total"] = f.total;
      json fc = json::object();
      for (const auto& name : facet_names) {
        if (name == "hour") fc["hour"] = f.hour;
        if (name == "type") fc["type"] = f.type;
      }
      body["facets"] = std::move(fc);
    }
    api::sendJson(res, 200, body);
  } catch (const std::invalid_argument&) {
    api::sendError(res, 400, "bad_request", "cursor 가 틀렸다");
  }
}

void ack(nvr::store::RecIndex& index, auth::PermissionEvaluator& perms, const Request& req, Response& res,
         const auth::Principal& p) {
  const std::string id = req.path_params.at("id");
  auto& store = index.events();
  const auto ev = store.byId(id);
  // 지워진 이벤트 — 라우트 없음(서버 준비 중) 404 와 가르게 reason(U-054 K4)
  if (!ev) return api::sendError(res, 404, "not_found", "이벤트가 없다", {{"reason", "no_event"}});
  if (!(perms.cameraPerms(p, ev->camera_id) & perm::EVENT))
    return api::sendError(res, 403, "forbidden", "이 카메라의 이벤트 권한이 없다");
  // 확인은 메모 필수(PRD 1659) — 본문 없음 · 빈 값 · 공백만 · 문자열 아님은 400, 확인하지 않는다
  const json body = json::parse(req.body, nullptr, false);
  const json* m = body.is_object() && body.contains("memo") ? &body["memo"] : nullptr;
  const std::string memo = m && m->is_string() ? m->get<std::string>() : "";
  if (memo.find_first_not_of(" \t\r\n") == std::string::npos)
    return api::sendError(res, 400, "bad_request", "확인 메모가 필요하다", {{"field", "memo"}});
  store.ack(id, p.username, nvr::nowUs(), memo);
  api::sendJson(res, 200, {{"ok", true}});
}

}  // namespace

json localSpans(nvr::store::RecIndex& index, const std::string& camera, int64_t from, int64_t to) {
  json out = json::array();
  for (const auto& s : index.spans(camera, 0, from, to)) out.push_back({s.start_us, s.end_us, s.kind});
  return out;
}

void registerRoutes(api::ApiServer& api, nvr::store::RecIndex& index, auth::PermissionEvaluator& perms,
                    const PeerTimeline* peers, const api::AlarmStore* alarms,
                    std::function<int(const std::string& camera_id)> retention_days) {
  using namespace std::placeholders;
  // 권한은 카메라마다 안에서 본다(전역 권한은 로그인만).
  api.route("GET", "/api/v1/recordings/timeline", "",
            std::bind(timeline, std::ref(index), std::ref(perms), peers, _1, _2, _3));
  api.route("GET", "/api/v1/recordings/calendar", "",
            std::bind(calendar, std::ref(index), std::ref(perms), std::move(retention_days), _1, _2, _3));
  api.route("GET", "/api/v1/events", "", std::bind(events, std::ref(index), std::ref(perms), alarms, _1, _2, _3));
  api.route("POST", "/api/v1/events/:id/ack", "", std::bind(ack, std::ref(index), std::ref(perms), _1, _2, _3));
}

}  // namespace nvr::server::playback
